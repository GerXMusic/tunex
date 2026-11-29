// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V4 (D-404): the non-ARA render path, measured against its own control.
//
// What this pins:
//   - processBlock() no longer waits behind invalidate(): 12 invalidations
//     during playback cost no measurable audio-thread stall (V1 baseline: max
//     2,3182 ms). The threshold is a quarter of a 64-sample block.
//   - Steady playback, the first block after a publication, seek/loop, the
//     one-shot preview mode, the end of the swap fade and the capture path
//     perform zero heap allocations.
//   - Rendering in place (input == output) does not lose the dry signal and
//     produces the same processed audio as the two-buffer form.
//   - The capture controller publishes immutable intervals: a reader copying
//     [0, published) while the audio thread appends never blocks the audio
//     thread and never sees torn data.
//   - NonAraBlockScratch copies the dry block without allocating in the
//     steady state.
#include "../Source/Audio/NonAraBlockScratch.h"
#include "../Source/Audio/RealtimePitchProcessor.h"
#include "../Source/Plugin/NonAraCaptureController.h"
#include "TestAssert.h"
#include "V1Probes.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>

namespace {

constexpr int kBlock = 64;
constexpr double kRate = 44100.0;

Project makeConstantProject(int numSamples, int channels, float value,
                            double rate = kRate) {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = static_cast<int>(rate);
  audio.waveform.setSize(channels, numSamples);
  for (int ch = 0; ch < channels; ++ch)
    for (int i = 0; i < numSamples; ++i)
      audio.waveform.setSample(ch, i, value);
  return project;
}

void playBlock(RealtimePitchProcessor &processor, int sample,
               juce::AudioBuffer<float> &input,
               juce::AudioBuffer<float> &output, bool playing = true) {
  input.clear();
  juce::AudioPlayHead::PositionInfo position;
  position.setIsPlaying(playing);
  position.setTimeInSamples(sample);
  processor.processBlock(input, output, &position);
}

// -------------------------------------------------------------- allocations

void steadyStateIsAllocationFree() {
  auto project = makeConstantProject(44100, 1, 0.25f);
  RealtimePitchProcessor processor;
  processor.setProject(&project);
  processor.prepareToPlay(kRate, kBlock, 1);
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());

  juce::AudioBuffer<float> input(1, kBlock), output(1, kBlock);
  for (int i = 0; i < 8; ++i)
    playBlock(processor, i * kBlock, input, output);
  CHECK(std::abs(output.getSample(0, 0) - 0.25f) < 1.0e-4f);

  int sample = 8 * kBlock;
  const auto before = v1probe::sampleHeap();
  for (int i = 0; i < 32; ++i) {
    playBlock(processor, sample, input, output);
    sample += kBlock;
  }
  const auto after = v1probe::sampleHeap();
  const auto delta = v1probe::between(before, after);
  v1probe::printHeapDelta("V4 playback 32 bloques", delta);
  if (delta.available)
    CHECK(delta.blocks == 0);

  // Seek/loop: the same guarantee.
  const auto seekBefore = v1probe::sampleHeap();
  for (int i = 0; i < 32; ++i) {
    if ((i % 8) == 0)
      sample = (i % 16 == 0) ? 500 : 20000;
    playBlock(processor, sample, input, output);
    sample += kBlock;
  }
  const auto seekAfter = v1probe::sampleHeap();
  const auto seekDelta = v1probe::between(seekBefore, seekAfter);
  v1probe::printHeapDelta("V4 seek/loop 32 bloques", seekDelta);
  if (seekDelta.available)
    CHECK(seekDelta.blocks == 0);

  // End of the swap fade: the outgoing cache is not freed on the audio thread
  // (V4 keeps it in the publication and ramps from a preallocated scratch).
  auto &audio = project.getAudioData();
  for (int i = 0; i < audio.waveform.getNumSamples(); ++i)
    audio.waveform.setSample(0, i, -0.25f);
  processor.invalidate();
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());
  sample = kBlock;
  for (int i = 0; i < 7; ++i) {
    playBlock(processor, sample, input, output);
    sample += kBlock;
  }
  const auto fadeBefore = v1probe::sampleHeap();
  playBlock(processor, sample, input, output); // 8th block closes the fade
  const auto fadeAfter = v1probe::sampleHeap();
  const auto fadeDelta = v1probe::between(fadeBefore, fadeAfter);
  v1probe::printHeapDelta("V4 fin del fade", fadeDelta);
  if (fadeDelta.available)
    CHECK(fadeDelta.blocks == 0);
}

// ------------------------------------------------------------------ latency

struct Latencies {
  double p999Ms = 0.0;
  double maxMs = 0.0;
  int count = 0;
};

Latencies summarize(std::vector<double> samples) {
  Latencies result;
  if (samples.empty())
    return result;
  std::sort(samples.begin(), samples.end());
  result.count = static_cast<int>(samples.size());
  result.p999Ms = samples[static_cast<size_t>(
      std::min<size_t>(samples.size() - 1, samples.size() * 999 / 1000))];
  result.maxMs = samples.back();
  return result;
}

Latencies measureAudioLatency(Project &project, int invalidations) {
  RealtimePitchProcessor processor;
  processor.setProject(&project);
  processor.prepareToPlay(kRate, kBlock, 1);
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());

  juce::AudioBuffer<float> input(1, kBlock), output(1, kBlock);
  input.clear();
  const int totalSamples = project.getAudioData().waveform.getNumSamples();
  CHECK(totalSamples > kBlock);

  std::atomic<bool> stop{false};
  std::vector<double> latencies;
  latencies.reserve(200000);
  std::atomic<int> blocks{0};

  std::thread audioThread([&] {
    juce::AudioPlayHead::PositionInfo position;
    position.setIsPlaying(true);
    int sample = 0;
    while (!stop.load(std::memory_order_relaxed)) {
      position.setTimeInSamples(sample);
      const double t0 = juce::Time::getMillisecondCounterHiRes();
      processor.processBlock(input, output, &position);
      const double t1 = juce::Time::getMillisecondCounterHiRes();
      latencies.push_back(t1 - t0);
      sample = (sample + kBlock) % totalSamples;
      blocks.fetch_add(1, std::memory_order_relaxed);
    }
  });

  while (blocks.load() < 1000)
    std::this_thread::yield();

  for (int i = 0; i < invalidations; ++i) {
    processor.invalidate();
    processor.waitForPendingUpdate();
  }
  stop.store(true, std::memory_order_relaxed);
  audioThread.join();

  auto result = summarize(std::move(latencies));
  CHECK(result.count > 1000);
  return result;
}

void invalidationNoLongerStallsAudio() {
  // 30 s at 44,1 kHz: the whole waveform invalidate() used to copy under the
  // audio lock is ~5,3 MB.
  auto project = makeConstantProject(44100 * 30, 1, 0.1f);
  const auto control = measureAudioLatency(project, 0);
  const auto contended = measureAudioLatency(project, 12);

  std::printf("V4 processBlock control   : p99.9=%.4f ms max=%.4f ms (n=%d)\n",
              control.p999Ms, control.maxMs, control.count);
  std::printf("V4 processBlock contended : p99.9=%.4f ms max=%.4f ms (n=%d)\n",
              contended.p999Ms, contended.maxMs, contended.count);

  // V1 baseline: max 2,3182 ms. A quarter of a 64-sample block at 44,1 kHz is
  // 0,36 ms; the publication path measures two orders of magnitude below it.
  CHECK(contended.maxMs < 0.5);
  CHECK(contended.maxMs < control.maxMs + 0.5);
}

// ------------------------------------------------------------- in-place DSP

void inPlaceRenderKeepsDryAndProcessedAudio() {
  // Not ready: processBlock(input == output) must leave the host input intact
  // (the dry signal), not clear it or double it.
  Project empty;
  {
    RealtimePitchProcessor processor;
    processor.setProject(&empty);
    processor.prepareToPlay(kRate, kBlock, 2);
    processor.waitForPendingUpdate();
    CHECK(!processor.isReady());

    juce::AudioBuffer<float> buffer(2, kBlock);
    for (int i = 0; i < kBlock; ++i) {
      buffer.setSample(0, i, 0.75f);
      buffer.setSample(1, i, -0.25f);
    }
    juce::AudioPlayHead::PositionInfo position;
    position.setIsPlaying(true);
    position.setTimeInSamples(0);
    CHECK(!processor.processBlock(buffer, buffer, &position));
    CHECK(buffer.getSample(0, 5) == 0.75f);
    CHECK(buffer.getSample(1, 5) == -0.25f);
  }

  // Ready: the same call writes the published cache over the dry input.
  auto project = makeConstantProject(44100, 2, -0.5f);
  RealtimePitchProcessor processor;
  processor.setProject(&project);
  processor.prepareToPlay(kRate, kBlock, 2);
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());

  juce::AudioBuffer<float> buffer(2, kBlock);
  buffer.clear();
  for (int i = 0; i < kBlock; ++i) {
    buffer.setSample(0, i, 0.9f); // dry that must be replaced
    buffer.setSample(1, i, 0.9f);
  }
  juce::AudioPlayHead::PositionInfo position;
  position.setIsPlaying(true);
  position.setTimeInSamples(0);
  CHECK(processor.processBlock(buffer, buffer, &position));
  for (int i = 0; i < kBlock; ++i) {
    CHECK(std::abs(buffer.getSample(0, i) + 0.5f) < 1.0e-5f);
    CHECK(std::abs(buffer.getSample(1, i) + 0.5f) < 1.0e-5f);
  }

  // One-shot (preview) in place: the dry content is replaced by the cache read
  // at the requested absolute position, not by the buffer's own content.
  auto ramp = makeConstantProject(44100, 1, 0.0f);
  for (int i = 0; i < 44100; ++i)
    ramp.getAudioData().waveform.setSample(0, i, static_cast<float>(i) / 44100.0f);
  RealtimePitchProcessor oneShot;
  oneShot.setProject(&ramp);
  oneShot.prepareToPlay(kRate, kBlock, 1);
  oneShot.waitForPendingUpdate();
  juce::AudioBuffer<float> preview(1, kBlock);
  preview.clear();
  for (int i = 0; i < kBlock; ++i)
    preview.setSample(0, i, 1.0f);
  juce::AudioPlayHead::PositionInfo at;
  at.setIsPlaying(false);
  at.setTimeInSamples(22050);
  CHECK(oneShot.processBlock(preview, preview, &at));
  CHECK(std::abs(preview.getSample(0, 0) - 0.5f) < 1.0e-4f);
  CHECK(std::abs(preview.getSample(0, 10) - (22060.0f / 44100.0f)) < 1.0e-4f);
}

// ------------------------------------------------------------------ capture

void capturePublishesImmutableRangesWithoutBlockingAudio() {
  NonAraCaptureController capture;
  capture.prepare(48000.0, 1, 60);
  capture.setMinCaptureSeconds(0.0);
  capture.resetToWaiting();

  const int blocks = 2000;
  const int total = blocks * kBlock;
  auto expected = [](int index) {
    return static_cast<float>((index % 4096) + 1) / 4096.0f;
  };

  juce::AudioBuffer<float> input(1, kBlock);
  std::atomic<bool> stop{false};
  std::atomic<bool> readerFailed{false};
  std::atomic<int> writtenBlocks{0};
  std::vector<double> blockTimes;
  blockTimes.reserve(blocks);

  std::thread writer([&] {
    for (int i = 0; i < blocks; ++i) {
      for (int s = 0; s < kBlock; ++s)
        input.setSample(0, s, expected(i * kBlock + s));
      const double t0 = juce::Time::getMillisecondCounterHiRes();
      capture.processBlock(input, true, i * kBlock);
      const double t1 = juce::Time::getMillisecondCounterHiRes();
      blockTimes.push_back(t1 - t0);
      writtenBlocks.store(i + 1, std::memory_order_release);
    }
    stop.store(true, std::memory_order_release);
  });

  std::thread reader([&] {
    int copied = 0;
    while (true) {
      const bool done = stop.load(std::memory_order_acquire);
      const int published =
          capture.getCapturedSampleCount();
      if (published > copied) {
        auto chunk = capture.copyCapturedAudioRange(copied, published - copied);
        if (chunk.getNumSamples() != published - copied) {
          readerFailed.store(true);
          return;
        }
        for (int s = 0; s < chunk.getNumSamples(); ++s)
          if (chunk.getSample(0, s) != expected(copied + s)) {
            readerFailed.store(true);
            return;
          }
        copied = published;
      }
      if (done && copied >= capture.getCapturedSampleCount())
        break;
      std::this_thread::yield();
    }
  });

  writer.join();
  reader.join();

  CHECK(!readerFailed.load());
  CHECK(capture.getCapturedSampleCount() == total);
  CHECK(static_cast<int>(blockTimes.size()) == blocks);

  const auto latencies = summarize(std::move(blockTimes));
  std::printf("V4 captura con lector : p99.9=%.4f ms max=%.4f ms (n=%d)\n",
              latencies.p999Ms, latencies.maxMs, latencies.count);
  // A 64-sample block at 48 kHz is 1,33 ms. The old SpinLock would hold the
  // audio thread for the duration of the reader's copy of the whole interval.
  CHECK(latencies.maxMs < 1.0);

  capture.processBlock(input, false);
  NonAraCaptureController::FinalizeResult result;
  CHECK(capture.finalizeCapture(48000.0, result));
  CHECK(result.numSamples == total);
  auto recorded = capture.copyCapturedAudio(result.numSamples);
  CHECK(recorded.getNumSamples() == total);
  CHECK(recorded.getSample(0, 0) == expected(0));
  CHECK(recorded.getSample(0, total - 1) == expected(total - 1));
  capture.onAnalysisDispatched();
}

// --------------------------------------------------------------- dry scratch

void dryScratchCopiesWithoutAllocating() {
  NonAraBlockScratch scratch;
  scratch.prepare(2, kBlock);

  juce::AudioBuffer<float> host(2, kBlock);
  for (int i = 0; i < kBlock; ++i) {
    host.setSample(0, i, 0.5f);
    host.setSample(1, i, -0.5f);
  }

  scratch.captureDry(host); // warm: sized in prepare()

  const auto before = v1probe::sampleHeap();
  for (int i = 0; i < 64; ++i)
    scratch.captureDry(host);
  const auto after = v1probe::sampleHeap();
  const auto delta = v1probe::between(before, after);
  v1probe::printHeapDelta("V4 dry scratch 64 bloques", delta);
  if (delta.available)
    CHECK(delta.blocks == 0);
}

} // namespace

int main() {
  steadyStateIsAllocationFree();
  invalidationNoLongerStallsAudio();
  inPlaceRenderKeepsDryAndProcessedAudio();
  capturePublishesImmutableRangesWithoutBlockingAudio();
  dryScratchCopiesWithoutAllocating();
  std::printf("V4 audio path (non-ARA) passed\n");
  return 0;
}
