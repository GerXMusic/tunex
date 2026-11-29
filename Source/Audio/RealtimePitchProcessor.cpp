#include "RealtimePitchProcessor.h"
#include "../Utils/Core/AudioResampler.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

RealtimePitchProcessor::RealtimePitchProcessor() = default;

RealtimePitchProcessor::~RealtimePitchProcessor() {
  invalidateGeneration.fetch_add(1);
  waitForPendingUpdate();
}

void RealtimePitchProcessor::waitForPendingUpdate() {
  const juce::ScopedLock sl(computeThreadLock);
  if (computeThread && computeThread->joinable())
    computeThread->join();
  computeThread.reset();
}

void RealtimePitchProcessor::setProject(Project *proj) {
  project = proj;
  invalidate();
}

void RealtimePitchProcessor::prepareToPlay(double sr, int, int numChannels) {
  const bool sampleRateChanged = !juce::approximatelyEqual(sampleRate, sr);
  const bool hasProject = project != nullptr;
  const int channels = std::max(1, numChannels);

  // The ramp scratch is the only buffer the render path touches, and it is
  // sized here so processBlock() never allocates one. prepareToPlay() runs with
  // the audio stopped, which is also why it may reset render-only state.
  if (fadeScratch.getNumChannels() != channels ||
      fadeScratch.getNumSamples() != kBufferSwapFadeSamples) {
    fadeScratch.setSize(channels, kBufferSwapFadeSamples);
    fadeScratch.clear();
  }
  if (sampleRateChanged) {
    // A cache at the previous host rate cannot be played or crossfaded with
    // its replacement: their sample indices describe different times.
    publishNothing();
    activeSerial = 0;
    fadeSamples = 0;
    fadeChannels = 0;
  }
  sampleRate = sr;
  position.store(0.0);
  readPosition = 0;
  readPositionValid = false;

  // A project may be attached before the host reveals its actual sample rate.
  // Rebuild the cache so its sample positions match the new host timeline.
  if (sampleRateChanged && hasProject)
    invalidate();
}

bool RealtimePitchProcessor::processBlock(
    juce::AudioBuffer<float> &input, juce::AudioBuffer<float> &output,
    const juce::AudioPlayHead::PositionInfo *posInfo) {
  // Resolve the host playback position as an exact integer sample index.
  // Do NOT round-trip through seconds (samples -> seconds -> samples): the
  // float truncation that introduces makes the read pointer advance by
  // blockSize +/- 1 at a large fraction of block boundaries, producing a
  // one-sample skip or repeat each time, i.e. an audible click train.
  juce::int64 hostPos = 0;
  bool haveHostPos = false;
  if (posInfo) {
    if (auto time = posInfo->getTimeInSamples()) {
      hostPos = *time;
      haveHostPos = true;
    } else if (auto seconds = posInfo->getTimeInSeconds()) {
      hostPos = static_cast<juce::int64>(std::llround(*seconds * sampleRate));
      haveHostPos = true;
    }
  }
  position.store(haveHostPos ? static_cast<double>(hostPos) / sampleRate : 0.0);

  // One atomic acquire load is the whole handover. Before V4 this took
  // `bufferLock`, which invalidate() held while copying the entire project.
  const auto *publication = publications.loadForAudio();

  // Passthrough if not ready
  if (publication == nullptr || publication->audio == nullptr) {
    if (&output != &input)
      output.makeCopyOf(input);
    readPositionValid = false; // resync to host when playback resumes
    return false;
  }

  // The continuous read cursor below is only meaningful for streaming playback
  // (contiguous blocks advancing through the timeline). One-shot renders such
  // as note preview call processBlock with isPlaying == false and an output
  // buffer sized to the whole requested range; they must read from exactly the
  // requested position and must not consult or advance the streaming cursor.
  const bool hostPlaying = posInfo && posInfo->getIsPlaying();

  const int numSamples = output.getNumSamples();
  const int numChannels = output.getNumChannels();

  juce::int64 posSamples;
  if (!hostPlaying) {
    // One-shot render (e.g. preview): honor the exact requested position and
    // do not disturb the streaming cursor. Invalidate it so streaming resyncs
    // cleanly when real playback resumes.
    posSamples = haveHostPos ? hostPos : (readPositionValid ? readPosition : 0);
    readPositionValid = false;
  } else {
    // Follow the host position contiguously. During normal playback the host
    // advances by exactly numSamples per block, so we keep our own integer read
    // cursor and only resync to the host on a genuine jump (seek/loop). This
    // keeps the read pointer sample-accurate and free of boundary clicks even
    // if the host's reported time has sub-sample jitter.
    const juce::int64 resyncTolerance = 1;
    if (!haveHostPos) {
      posSamples = readPositionValid ? readPosition : 0;
    } else if (!readPositionValid ||
               std::llabs(hostPos - readPosition) > resyncTolerance) {
      posSamples = hostPos; // first block, seek, or loop
    } else {
      posSamples = readPosition; // contiguous playback: ignore host jitter
    }
    readPosition = posSamples + numSamples;
    readPositionValid = true;
  }

  const auto &cache = publication->audio->audio;
  if (cache.getNumSamples() == 0) {
    if (&output != &input)
      output.makeCopyOf(input);
    return false;
  }

  int available = cache.getNumSamples() - static_cast<int>(posSamples);
  if (posSamples < 0 || available <= 0) {
    if (&output != &input)
      output.makeCopyOf(input);
    return false;
  }

  // A new publication is adopted for this whole block. The outgoing cache is
  // copied into the preallocated scratch, so the ramp never keeps a pointer to
  // a retired payload and never frees one.
  if (publication->serial != activeSerial) {
    startFade(*publication, posSamples);
    activeSerial = publication->serial;
  }

  const int toCopy = std::min(numSamples, available);
  const int channelsToCopy =
      std::min(numChannels, cache.getNumChannels());

  for (int ch = 0; ch < channelsToCopy; ++ch) {
    output.copyFrom(ch, 0, cache, ch, static_cast<int>(posSamples), toCopy);
    if (toCopy < numSamples)
      output.clear(ch, toCopy, numSamples - toCopy);
  }

  for (int ch = channelsToCopy; ch < numChannels; ++ch)
    output.clear(ch, 0, numSamples);

  // Ramp out of the cache this render replaced. Both caches describe the same
  // timeline and are identical outside the re-rendered region, so the ramp is
  // linear (smoothstep-weighted) and leaves untouched audio bit-exact; an
  // equal-power fade would sum to sqrt(2) on correlated content and add an
  // audible level bump at every commit.
  applyFade(output, channelsToCopy, toCopy, posSamples);

  return true;
}

void RealtimePitchProcessor::startFade(const Publication &publication,
                                       juce::int64 posSamples) {
  fadeSamples = 0;
  fadeChannels = 0;

  const auto *outgoing = publication.outgoing.get();
  if (outgoing == nullptr || posSamples < 0)
    return;

  const int available =
      outgoing->audio.getNumSamples() - static_cast<int>(posSamples);
  if (available <= 0)
    return;

  const int count = std::min(available, kBufferSwapFadeSamples);
  const int channels =
      std::min(outgoing->audio.getNumChannels(), fadeScratch.getNumChannels());
  if (count <= 0 || channels <= 0)
    return;

  for (int ch = 0; ch < channels; ++ch)
    fadeScratch.copyFrom(ch, 0, outgoing->audio, ch,
                         static_cast<int>(posSamples), count);

  fadeOrigin = posSamples;
  fadeSamples = count;
  fadeChannels = channels;
}

void RealtimePitchProcessor::applyFade(juce::AudioBuffer<float> &output,
                                       int channelsToCopy, int toCopy,
                                       juce::int64 posSamples) {
  if (fadeSamples <= 0)
    return;

  const juce::int64 blockStart = posSamples;
  const juce::int64 fadeEnd = fadeOrigin + fadeSamples;
  if (blockStart < fadeOrigin || blockStart >= fadeEnd || blockStart < 0) {
    // A seek left the ramp window: drop it instead of blending unrelated audio.
    fadeSamples = 0;
    return;
  }

  // Offset from the ORIGINAL fade start: the ramp weight must keep advancing
  // across blocks, not restart at every block.
  const int offset = static_cast<int>(blockStart - fadeOrigin);
  const int count = std::min(fadeSamples - offset, toCopy);
  if (count <= 0) {
    fadeSamples = 0;
    fadeChannels = 0;
    return;
  }
  const float fadeTotal = static_cast<float>(kBufferSwapFadeSamples);

  for (int ch = 0; ch < fadeChannels && ch < channelsToCopy; ++ch) {
    const float *outgoing = fadeScratch.getReadPointer(ch);
    float *blended = output.getWritePointer(ch);
    for (int sample = 0; sample < count; ++sample) {
      const float t = juce::jlimit(
          0.0f, 1.0f,
          static_cast<float>(offset + sample) / fadeTotal);
      const float weight = t * t * (3.0f - 2.0f * t);
      blended[sample] =
          outgoing[offset + sample] +
          weight * (blended[sample] - outgoing[offset + sample]);
    }
  }

  if (offset + count >= fadeSamples)
    fadeChannels = 0;
}

void RealtimePitchProcessor::publishCache(
    std::shared_ptr<const Cache> next, bool crossfade) {
  const auto previous = publications.acquire();

  auto publication = std::make_shared<Publication>();
  publication->serial = publishSerial.fetch_add(1) + 1;
  const bool hasAudio = next != nullptr && next->audio.getNumSamples() > 0;
  if (hasAudio && crossfade && previous != nullptr &&
      previous->audio != nullptr && previous->audio->audio.getNumSamples() > 0)
    publication->outgoing = previous->audio;
  publication->audio = hasAudio ? std::move(next) : nullptr;
  ready.store(publication->audio != nullptr);
  publications.publish(std::move(publication));
}

void RealtimePitchProcessor::publishNothing() { publishCache(nullptr, false); }

void RealtimePitchProcessor::invalidate() {
  const juce::ScopedLock workerLock(computeThreadLock);
  // Deliberately does NOT drop the current cache until its replacement is
  // ready. Keep serving the existing audio until the new one is built, then
  // hand over with a ramp in processBlock(). Dropping to passthrough here means
  // every resynthesis commit that lands during playback cuts to the dry input
  // and back.
  const auto generation = invalidateGeneration.fetch_add(1) + 1;

  // Message thread only. The project is not read from the render path, so
  // there is no shared section: the snapshot below is private to the worker.
  Project *proj = project;
  std::shared_ptr<Cache> snapshot;
  int srcSampleRate = 0;
  if (proj != nullptr) {
    auto &audioData = proj->getAudioData();
    if (audioData.waveform.getNumSamples() > 0 &&
        audioData.waveform.getNumChannels() > 0) {
      snapshot = std::make_shared<Cache>();
      snapshot->audio.makeCopyOf(audioData.waveform);
      snapshotsBuilt.fetch_add(1, std::memory_order_relaxed);
      snapshotsBytesCopied.fetch_add(
          static_cast<std::uint64_t>(audioData.waveform.getNumSamples()) *
              static_cast<std::uint64_t>(audioData.waveform.getNumChannels()) *
              sizeof(float),
          std::memory_order_relaxed);
      srcSampleRate = audioData.sampleRate;
    }
  }

  if (snapshot == nullptr) {
    publishNothing();
    return;
  }

  const int dstSampleRate = static_cast<int>(sampleRate);
  if (srcSampleRate == dstSampleRate || srcSampleRate <= 0) {
    // No resampling needed.
    publishCache(std::move(snapshot), true);
    return;
  }

  // Build the host-rate cache in the background. Chaining ownership of the
  // previous worker keeps destruction safe without blocking the caller.
  auto previousWorker = std::move(computeThread);
  computeThread = std::make_unique<std::thread>(
      [this, generation, cache = std::move(snapshot), srcSampleRate,
       dstSampleRate, previous = std::move(previousWorker)]() mutable {
        if (previous && previous->joinable())
          previous->join();
        if (invalidateGeneration.load() != generation)
          return;

        // r8brain's one-shot converter provides band-limited SRC without
        // adding variable-output streaming state to processBlock().
        auto resampled = std::make_shared<Cache>();
        resampled->audio = AudioResampler::resample(
            cache->audio, srcSampleRate, dstSampleRate);
        if (invalidateGeneration.load() != generation)
          return;
        publishCache(std::move(resampled), true);
      });
}
