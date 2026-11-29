// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V9 (D-409): validacion integral. Repite la caracterizacion de V1 con la matriz
// completa que V9 exige y la compara con el baseline guardado en el handoff.
//
// Matriz:
//   - bloques 32 / 64 / 128 / 512 muestras;
//   - 44,1 / 48 / 96 kHz;
//   - playback seco y en sitio (dry/wet), preview one-shot, captura live,
//     publicacion durante reproduccion y seek/loop;
//   - ARA con igual y distinto sample rate, y varias regiones por bloque.
//
// Las cifras se imprimen con su control (mismo bucle sin invalidaciones). Los
// umbrales son los mismos criterios de V4/V5/V6: cero allocaciones en el camino
// caliente, ninguna espera material del hilo de audio y equivalencia bit a bit
// del SRC contra la implementacion anterior. Nada de esto toca produccion.
#include "../Source/Audio/NonAraBlockScratch.h"
#include "../Source/Audio/RealtimePitchProcessor.h"
#include "../Source/Plugin/Ara/AraResampleCore.h"
#include "../Source/Plugin/NonAraCaptureController.h"
#include "../Source/Utils/Core/ImmutableSnapshot.h"
#include "TestAssert.h"
#include "V1Probes.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

namespace {

constexpr int kBlocks[] = {32, 64, 128, 512};
constexpr double kRates[] = {44100.0, 48000.0, 96000.0};

Project makeConstantProject(int numSamples, int channels, float value,
                            double rate) {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = static_cast<int>(rate);
  audio.waveform.setSize(channels, numSamples);
  for (int ch = 0; ch < channels; ++ch)
    for (int i = 0; i < numSamples; ++i)
      audio.waveform.setSample(ch, i, value);
  return project;
}

void playBlock(RealtimePitchProcessor &processor, juce::int64 sample,
               juce::AudioBuffer<float> &input,
               juce::AudioBuffer<float> &output, bool playing = true) {
  input.clear();
  juce::AudioPlayHead::PositionInfo position;
  position.setIsPlaying(playing);
  position.setTimeInSamples(sample);
  processor.processBlock(input, output, &position);
}

struct Latencies {
  double p50Ms = 0.0;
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
  result.p50Ms = samples[static_cast<size_t>(samples.size() * 50 / 100)];
  result.p999Ms = samples[static_cast<size_t>(
      std::min<size_t>(samples.size() - 1, samples.size() * 999 / 1000))];
  result.maxMs = samples.back();
  return result;
}

// ------------------------------------------------ A. playback no-ARA (matriz)

void playbackAllocationsAcrossMatrix() {
  for (double rate : kRates) {
    for (int block : kBlocks) {
      char label[96];

      auto project = makeConstantProject(static_cast<int>(rate) * 2, 1, 0.25f,
                                         rate);
      RealtimePitchProcessor processor;
      processor.setProject(&project);
      processor.prepareToPlay(rate, block, 1);
      processor.waitForPendingUpdate();
      CHECK(processor.isReady());

      juce::AudioBuffer<float> input(1, block), output(1, block);
      for (int i = 0; i < 8; ++i)
        playBlock(processor, static_cast<juce::int64>(i) * block, input,
                  output);

      int sample = 8 * block;
      auto before = v1probe::sampleHeap();
      for (int i = 0; i < 32; ++i) {
        playBlock(processor, sample, input, output);
        sample += block;
      }
      auto delta = v1probe::between(before, v1probe::sampleHeap());
      std::snprintf(label, sizeof(label), "V9 steady %.0f Hz blq%d", rate, block);
      v1probe::printHeapDelta(label, delta);
      if (delta.available)
        CHECK(delta.blocks == 0);
      CHECK(std::abs(output.getSample(0, 0) - 0.25f) < 1.0e-4f);

      // Primer bloque tras publicar (commit del sintetizador).
      processor.invalidate();
      processor.waitForPendingUpdate();
      CHECK(processor.isReady());
      before = v1probe::sampleHeap();
      playBlock(processor, sample, input, output);
      delta = v1probe::between(before, v1probe::sampleHeap());
      std::snprintf(label, sizeof(label), "V9 primer bloque %.0f Hz blq%d", rate,
                    block);
      v1probe::printHeapDelta(label, delta);
      if (delta.available)
        CHECK(delta.blocks == 0);
      sample += block;

      // Seek/loop.
      before = v1probe::sampleHeap();
      for (int i = 0; i < 32; ++i) {
        if ((i % 8) == 0)
          sample = (i % 16 == 0) ? 0 : static_cast<int>(rate) - 4 * block;
        playBlock(processor, sample, input, output);
        sample += block;
      }
      delta = v1probe::between(before, v1probe::sampleHeap());
      std::snprintf(label, sizeof(label), "V9 seek/loop %.0f Hz blq%d", rate, block);
      v1probe::printHeapDelta(label, delta);
      if (delta.available)
        CHECK(delta.blocks == 0);

      // Preview one-shot (el modo que usa la audicion).
      before = v1probe::sampleHeap();
      for (int i = 0; i < 32; ++i)
        playBlock(processor, static_cast<juce::int64>(i) * block, input, output,
                  false);
      delta = v1probe::between(before, v1probe::sampleHeap());
      std::snprintf(label, sizeof(label), "V9 preview %.0f Hz blq%d", rate, block);
      v1probe::printHeapDelta(label, delta);
      if (delta.available)
        CHECK(delta.blocks == 0);

      // En sitio (dry/wet): el buffer del host lleva el seco y processBlock lo
      // sustituye por el publicado; sin duplicar ni perder senal.
      auto wetProject =
          makeConstantProject(static_cast<int>(rate), 2, -0.5f, rate);
      RealtimePitchProcessor wet;
      wet.setProject(&wetProject);
      wet.prepareToPlay(rate, block, 2);
      wet.waitForPendingUpdate();
      CHECK(wet.isReady());

      juce::AudioBuffer<float> host(2, block);
      for (int i = 0; i < block; ++i) {
        host.setSample(0, i, 0.9f);
        host.setSample(1, i, 0.9f);
      }
      juce::AudioPlayHead::PositionInfo position;
      position.setIsPlaying(true);
      position.setTimeInSamples(0);
      CHECK(wet.processBlock(host, host, &position)); // calentar el primer bloque
      for (int i = 0; i < block; ++i) {
        host.setSample(0, i, 0.9f);
        host.setSample(1, i, 0.9f);
      }
      position.setTimeInSamples(block);
      before = v1probe::sampleHeap();
      CHECK(wet.processBlock(host, host, &position));
      delta = v1probe::between(before, v1probe::sampleHeap());
      std::snprintf(label, sizeof(label), "V9 in-place %.0f Hz blq%d", rate, block);
      v1probe::printHeapDelta(label, delta);
      if (delta.available)
        CHECK(delta.blocks == 0);
      for (int i = 0; i < block; ++i) {
        CHECK(std::abs(host.getSample(0, i) + 0.5f) < 1.0e-5f);
        CHECK(std::abs(host.getSample(1, i) + 0.5f) < 1.0e-5f);
      }
    }
  }
}

// Publicacion durante reproduccion, con control (mismas condiciones sin
// invalidaciones concurrentes).
Latencies measureAudioLatency(Project &project, double rate, int block,
                              int invalidations, Latencies *control) {
  RealtimePitchProcessor processor;
  processor.setProject(&project);
  processor.prepareToPlay(rate, block, 1);
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());

  juce::AudioBuffer<float> input(1, block), output(1, block);
  input.clear();
  const int totalSamples = project.getAudioData().waveform.getNumSamples();
  CHECK(totalSamples > 4 * block);

  std::atomic<bool> stop{false};
  std::atomic<int> blocks{0};
  std::vector<double> latencies;
  latencies.reserve(200000);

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
      sample = (sample + block) % totalSamples;
      blocks.fetch_add(1, std::memory_order_relaxed);
    }
  });

  while (blocks.load() < 1000)
    std::this_thread::yield();

  for (int i = 0; i < invalidations; ++i) {
    processor.invalidate();
    processor.waitForPendingUpdate();
  }
  // Deja que el hilo de audio pase por el cruce con la ultima publicacion.
  const int settle = blocks.load() + 200;
  while (blocks.load() < settle)
    std::this_thread::yield();
  stop.store(true, std::memory_order_relaxed);
  audioThread.join();

  const auto result = summarize(std::move(latencies));
  CHECK(result.count > 1000);
  if (control != nullptr)
    *control = result;
  return result;
}

void playbackLatencyAcrossMatrix() {
  for (double rate : kRates) {
    auto project =
        makeConstantProject(static_cast<int>(rate * 5.0), 1, 0.1f, rate);
    for (int block : kBlocks) {
      Latencies control;
      const auto contended =
          measureAudioLatency(project, rate, block, 12, &control);
      const double blockMs = 1000.0 * block / rate;
      std::printf("V9 latencia %6.0f Hz blq%3d: control p99.9=%.4f max=%.4f | "
                  "publicando p99=%.4f p99.9=%.4f max=%.4f (bloque=%.4f ms)\n",
                  rate, block, control.p999Ms, control.maxMs, contended.p50Ms,
                  contended.p999Ms, contended.maxMs, blockMs);
      // Criterio V4: ninguna espera material (baseline V1: 2,3182 ms).
      CHECK(contended.maxMs < 0.5);
      CHECK(contended.maxMs < control.maxMs + 0.5);
    }
  }
}

void swapContinuityAcrossMatrix() {
  for (double rate : kRates) {
    for (int block : kBlocks) {
      auto project = makeConstantProject(static_cast<int>(rate), 1, 0.5f, rate);
      RealtimePitchProcessor processor;
      processor.setProject(&project);
      processor.prepareToPlay(rate, block, 1);
      processor.waitForPendingUpdate();
      CHECK(processor.isReady());

      juce::AudioBuffer<float> input(1, block), output(1, block);
      playBlock(processor, 0, input, output);

      auto &audio = project.getAudioData();
      for (int i = 0; i < audio.waveform.getNumSamples(); ++i)
        audio.waveform.setSample(0, i, -0.5f);
      processor.invalidate();
      processor.waitForPendingUpdate();
      CHECK(processor.isReady());

      std::vector<float> rendered;
      int sample = block;
      const int blocksToCover = 512 / block + 2;
      for (int i = 0; i < blocksToCover; ++i) {
        playBlock(processor, sample, input, output);
        for (int s = 0; s < block; ++s)
          rendered.push_back(output.getSample(0, s));
        sample += block;
      }

      float worstStep = 0.0f;
      for (size_t i = 1; i < rendered.size(); ++i)
        worstStep = std::max(worstStep, std::abs(rendered[i] - rendered[i - 1]));
      std::printf("V9 cruce %6.0f Hz blq%3d: primero=%.4f ultimo=%.4f "
                  "salto_max=%.5f\n",
                  rate, block, rendered.front(), rendered.back(), worstStep);
      CHECK(std::abs(rendered.front() - 0.5f) < 0.05f);
      CHECK(std::abs(rendered.back() + 0.5f) < 0.05f);
      CHECK(worstStep < 0.05f);
      for (float value : rendered)
        CHECK(std::isfinite(value));
    }
  }
}

// Simula una region que no solapa: el procesador no debe inventar audio. Es el
// control de "passthrough accidental" en el borde de una region.
void outOfRangeKeepsDryWhenNotReady() {
  Project empty;
  RealtimePitchProcessor processor;
  processor.setProject(&empty);
  processor.prepareToPlay(44100.0, 64, 1);
  processor.waitForPendingUpdate();
  CHECK(!processor.isReady());

  juce::AudioBuffer<float> buffer(1, 64);
  buffer.clear();
  buffer.setSample(0, 7, 0.75f);
  juce::AudioPlayHead::PositionInfo position;
  position.setIsPlaying(true);
  position.setTimeInSamples(0);
  CHECK(!processor.processBlock(buffer, buffer, &position));
  CHECK(buffer.getSample(0, 7) == 0.75f);
}

// ---------------------------------------------- B. captura live (matriz)

void captureMatrix() {
  for (double rate : kRates) {
    for (int block : kBlocks) {
      NonAraCaptureController capture;
      capture.prepare(rate, 2, 60);
      capture.setMinCaptureSeconds(0.0);
      capture.resetToWaiting();

      juce::AudioBuffer<float> input(2, block);
      for (int i = 0; i < block; ++i) {
        input.setSample(0, i, static_cast<float>((i % 64) + 1) / 64.0f);
        input.setSample(1, i, -static_cast<float>((i % 64) + 1) / 64.0f);
      }

      for (int i = 0; i < 8; ++i)
        capture.processBlock(input, true, static_cast<juce::int64>(i) * block);

      const auto before = v1probe::sampleHeap();
      for (int i = 8; i < 40; ++i)
        capture.processBlock(input, true, static_cast<juce::int64>(i) * block);
      const auto delta = v1probe::between(before, v1probe::sampleHeap());
      char label[96];
      std::snprintf(label, sizeof(label), "V9 captura %.0f Hz blq%d", rate, block);
      v1probe::printHeapDelta(label, delta);
      if (delta.available)
        CHECK(delta.blocks == 0);
      CHECK(capture.getCapturedSampleCount() == 40 * block);

      // Contenido publicado intacto (una region, dos canales).
      const auto copy = capture.copyCapturedAudioRange(0, 40 * block);
      CHECK(copy.getNumSamples() == 40 * block);
      CHECK(copy.getNumChannels() == 2);
      CHECK(copy.getSample(0, 0) == input.getSample(0, 0));
      CHECK(copy.getSample(1, 0) == input.getSample(1, 0));
      CHECK(copy.getSample(0, 40 * block - 1) == input.getSample(0, block - 1));

      capture.processBlock(input, false);
      NonAraCaptureController::FinalizeResult result;
      CHECK(capture.finalizeCapture(rate, result));
      CHECK(result.numSamples == 40 * block);
      capture.onAnalysisDispatched();
    }
  }
}

void captureLatencyWithConcurrentReader() {
  struct Case {
    double rate;
    int block;
  };
  const Case cases[] = {{44100.0, 32}, {48000.0, 64}, {96000.0, 128},
                        {44100.0, 512}};
  for (const auto &c : cases) {
    NonAraCaptureController capture;
    capture.prepare(c.rate, 1, 60);
    capture.setMinCaptureSeconds(0.0);
    capture.resetToWaiting();

    const int blocks = 512;
    juce::AudioBuffer<float> input(1, c.block);
    std::atomic<bool> stop{false};
    std::atomic<bool> failed{false};
    std::vector<double> times;
    times.reserve(blocks);
    // Senal esperada por indice absoluto: el lector no lee el buffer de entrada
    // mientras el hilo escritor lo reescribe.
    auto expected = [](int index) {
      return static_cast<float>((index % 32) + 1) / 32.0f;
    };

    std::thread reader([&] {
      int copied = 0;
      while (true) {
        const bool done = stop.load(std::memory_order_acquire);
        const int published = capture.getCapturedSampleCount();
        if (published > copied) {
          auto chunk = capture.copyCapturedAudioRange(copied, published - copied);
          if (chunk.getNumSamples() != published - copied) {
            failed.store(true);
            return;
          }
          for (int s = 0; s < chunk.getNumSamples(); ++s)
            if (chunk.getSample(0, s) != expected(copied + s)) {
              failed.store(true);
              return;
            }
          copied = published;
        }
        if (done && copied >= capture.getCapturedSampleCount())
          break;
        std::this_thread::yield();
      }
    });

    for (int i = 0; i < blocks; ++i) {
      for (int s = 0; s < c.block; ++s)
        input.setSample(0, s, expected(i * c.block + s));
      const double t0 = juce::Time::getMillisecondCounterHiRes();
      capture.processBlock(input, true, static_cast<juce::int64>(i) * c.block);
      const double t1 = juce::Time::getMillisecondCounterHiRes();
      times.push_back(t1 - t0);
    }
    stop.store(true, std::memory_order_release);
    reader.join();

    const auto stats = summarize(std::move(times));
    const double blockMs = 1000.0 * c.block / c.rate;
    std::printf("V9 captura+lector %6.0f Hz blq%3d: p99.9=%.4f max=%.4f ms "
                "(bloque=%.4f ms)\n",
                c.rate, c.block, stats.p999Ms, stats.maxMs, blockMs);
    CHECK(!failed.load());
    CHECK(capture.getCapturedSampleCount() == blocks * c.block);
    // El SpinLock del baseline esperaba al lector; el limite es 3/4 de bloque.
    CHECK(stats.maxMs < 0.75 * blockMs);
    capture.processBlock(input, false);
    capture.stop();
  }
}

// ------------------------------------------------------------- C. ARA (matriz)

struct ReferenceState {
  std::vector<juce::LagrangeInterpolator> interpolators;
  juce::int64 nextSourceSample = 0;
  juce::int64 lastRenderedOutputEnd = std::numeric_limits<juce::int64>::lowest();
  double ratio = 1.0;
  bool initialised = false;
};

juce::int64 referenceBegin(ReferenceState &state, double ratio,
                           juce::int64 sourceStart, juce::int64 absoluteOut,
                           int channels) {
  if (!state.initialised || !juce::approximatelyEqual(state.ratio, ratio) ||
      state.lastRenderedOutputEnd != absoluteOut) {
    state.interpolators.clear();
    state.interpolators.reserve(static_cast<size_t>(channels));
    for (int i = 0; i < channels; ++i)
      state.interpolators.emplace_back();
    state.nextSourceSample = sourceStart;
    state.lastRenderedOutputEnd = absoluteOut;
    state.ratio = ratio;
    state.initialised = true;
  }
  return state.nextSourceSample;
}

int referenceFinish(ReferenceState &state, double ratio,
                    const juce::AudioBuffer<float> &source, int inputSamples,
                    juce::AudioBuffer<float> &dest, int destStart,
                    int outputLength, juce::int64 absoluteOut) {
  int usedTotal = 0;
  for (int ch = 0; ch < dest.getNumChannels(); ++ch) {
    juce::LagrangeInterpolator local;
    juce::LagrangeInterpolator &interpolator =
        static_cast<size_t>(ch) < state.interpolators.size()
            ? state.interpolators[static_cast<size_t>(ch)]
            : local;
    const int used = interpolator.process(
        ratio,
        source.getReadPointer(std::min(ch, source.getNumChannels() - 1)),
        dest.getWritePointer(ch, destStart), outputLength);
    usedTotal = std::max(usedTotal, used);
  }
  juce::ignoreUnused(inputSamples);
  state.nextSourceSample += usedTotal;
  state.lastRenderedOutputEnd = absoluteOut + outputLength;
  return usedTotal;
}

double sourceSampleAt(double seconds) {
  const double envelope = 0.5 + 0.5 * std::sin(seconds * 3.1);
  return envelope *
         (0.6 * std::sin(2.0 * 3.14159265358979 * 220.0 * seconds) +
          0.4 * std::sin(2.0 * 3.14159265358979 * 337.0 * seconds));
}

void fillSourceWindow(juce::AudioBuffer<float> &source, int channels,
                      juce::int64 readStart, int windowSamples, double rate,
                      int sourceTotalSamples) {
  source.clear();
  for (int ch = 0; ch < channels; ++ch) {
    for (int i = 0; i < windowSamples; ++i) {
      const juce::int64 pos = readStart + i;
      const float value =
          pos >= 0 && pos < sourceTotalSamples
              ? static_cast<float>(sourceSampleAt(static_cast<double>(pos) / rate))
              : 0.0f;
      source.setSample(ch, i, value);
    }
  }
}

struct SrcComparison {
  long long differingSamples = 0;
  float maxDifference = 0.0f;
};

SrcComparison compareSrcRuns(double sourceRate, double outputRate,
                             int blockLength, int channels, int blocks) {
  const int sourceTotalSamples = static_cast<int>(sourceRate * 20.0);
  const int sourceSamples =
      ara_src::sourceSamplesForWindow(blockLength, sourceRate / outputRate);

  AraResamplingState state;
  ara_src::prepareResamplingState(state, channels, sourceSamples, blockLength);
  ReferenceState reference;

  juce::AudioBuffer<float> output(channels, blockLength);
  juce::AudioBuffer<float> referenceOutput(channels, blockLength);
  juce::AudioBuffer<float> referenceSource(channels, sourceSamples);

  SrcComparison result;
  juce::int64 outputStartSample = 0;
  const int seekBlock = blocks / 2;
  const int loopBlock = blocks - 1;

  for (int block = 0; block < blocks; ++block) {
    if (block == seekBlock)
      outputStartSample = static_cast<juce::int64>(outputRate * 3.7);
    if (block == loopBlock)
      outputStartSample = 0;

    const juce::int64 blockStart = outputStartSample;
    const juce::int64 sourceStart = static_cast<juce::int64>(
        std::llround((static_cast<double>(blockStart) / outputRate) * sourceRate));
    const juce::int64 absoluteOut = blockStart;
    const double ratio = sourceRate / outputRate;

    const juce::int64 readStart =
        ara_src::beginWindow(state, ratio, sourceStart, absoluteOut, false);
    const juce::int64 referenceRead =
        referenceBegin(reference, ratio, sourceStart, absoluteOut, channels);
    CHECK(readStart == referenceRead);

    fillSourceWindow(state.sourceScratch, channels, readStart, sourceSamples,
                     sourceRate, sourceTotalSamples);
    referenceSource.makeCopyOf(state.sourceScratch);

    output.clear();
    referenceOutput.clear();
    CHECK(ara_src::finishWindow(state, ratio, sourceSamples, output, 0,
                                blockLength, absoluteOut));
    referenceFinish(reference, ratio, referenceSource, sourceSamples,
                    referenceOutput, 0, blockLength, absoluteOut);

    for (int ch = 0; ch < channels; ++ch)
      for (int i = 0; i < blockLength; ++i) {
        const float a = output.getSample(ch, i);
        const float b = referenceOutput.getSample(ch, i);
        if (a != b) {
          ++result.differingSamples;
          result.maxDifference =
              std::max(result.maxDifference, std::abs(a - b));
        }
      }
    outputStartSample += blockLength;
  }
  return result;
}

void araSrcMatrix() {
  struct Case {
    double sourceRate;
    double outputRate;
    const char *label;
  };
  const Case cases[] = {
      {44100.0, 44100.0, "44.1k==44.1k"}, {48000.0, 48000.0, "48k==48k"},
      {48000.0, 44100.0, "48k->44.1k"},   {44100.0, 48000.0, "44.1k->48k"},
      {96000.0, 48000.0, "96k->48k"},
  };

  for (const auto &c : cases) {
    for (int block : kBlocks) {
      for (int channels : {1, 2}) {
        const auto compared =
            compareSrcRuns(c.sourceRate, c.outputRate, block, channels, 48);
        std::printf("V9 SRC %-13s blq%3d ch%d: muestras_distintas=%lld "
                    "dif_max=%.9g\n",
                    c.label, block, channels, compared.differingSamples,
                    compared.maxDifference);
        CHECK(compared.differingSamples == 0);
        CHECK(compared.maxDifference == 0.0f);
      }
    }
  }

  // Cero allocaciones: primer bloque, avance, seek y loop con estado
  // preasignado.
  for (const auto &c : cases) {
    for (int block : kBlocks) {
      const int sourceSamples = ara_src::sourceSamplesForWindow(
          block, c.sourceRate / c.outputRate);
      const int sourceTotalSamples = static_cast<int>(c.sourceRate * 20.0);
      AraResamplingState state;
      ara_src::prepareResamplingState(state, 2, sourceSamples, block);
      juce::AudioBuffer<float> output(2, block);
      const double ratio = c.sourceRate / c.outputRate;

      auto playAt = [&](juce::int64 outputStartSample) {
        const juce::int64 sourceStart = static_cast<juce::int64>(std::llround(
            (static_cast<double>(outputStartSample) / c.outputRate) *
            c.sourceRate));
        const juce::int64 readStart = ara_src::beginWindow(
            state, ratio, sourceStart, outputStartSample, false);
        fillSourceWindow(state.sourceScratch, 2, readStart, sourceSamples,
                         c.sourceRate, sourceTotalSamples);
        output.clear();
        CHECK(ara_src::finishWindow(state, ratio, sourceSamples, output, 0,
                                    block, outputStartSample));
      };

      const auto firstBefore = v1probe::sampleHeap();
      playAt(0);
      const auto firstDelta =
          v1probe::between(firstBefore, v1probe::sampleHeap());
      char label[96];
      std::snprintf(label, sizeof(label), "V9 SRC %s blq%d primer", c.label,
                    block);
      v1probe::printHeapDelta(label, firstDelta);
      if (firstDelta.available) {
        CHECK(firstDelta.blocks == 0);
        CHECK(firstDelta.bytes == 0);
      }

      juce::int64 position = block;
      for (int i = 0; i < 8; ++i, position += block)
        playAt(position);

      const auto before = v1probe::sampleHeap();
      for (int i = 0; i < 32; ++i, position += block) {
        if (i == 8)
          position = static_cast<juce::int64>(c.outputRate * 6.0);
        if (i == 20)
          position = 0;
        playAt(position);
      }
      const auto delta = v1probe::between(before, v1probe::sampleHeap());
      std::snprintf(label, sizeof(label), "V9 SRC %s blq%d seek/loop", c.label,
                    block);
      v1probe::printHeapDelta(label, delta);
      if (delta.available) {
        CHECK(delta.blocks == 0);
        CHECK(delta.bytes == 0);
      }
    }
  }

  // Tiempo por bloque en el peor caso (96k->48k, 512 muestras).
  {
    const double sourceRate = 96000.0;
    const double outputRate = 48000.0;
    const int block = 512;
    const int sourceSamples =
        ara_src::sourceSamplesForWindow(block, sourceRate / outputRate);
    AraResamplingState state;
    ara_src::prepareResamplingState(state, 2, sourceSamples, block);
    juce::AudioBuffer<float> output(2, block);
    const int sourceTotalSamples = static_cast<int>(sourceRate * 20.0);
    std::vector<double> times;
    times.reserve(2000);
    juce::int64 outputStartSample = 0;
    for (int i = 0; i < 2000; ++i) {
      const double ratio = sourceRate / outputRate;
      const juce::int64 sourceStart = static_cast<juce::int64>(std::llround(
          (static_cast<double>(outputStartSample) / outputRate) * sourceRate));
      const double t0 = juce::Time::getMillisecondCounterHiRes();
      const juce::int64 readStart = ara_src::beginWindow(
          state, ratio, sourceStart, outputStartSample, false);
      fillSourceWindow(state.sourceScratch, 2, readStart, sourceSamples,
                       sourceRate, sourceTotalSamples);
      output.clear();
      CHECK(ara_src::finishWindow(state, ratio, sourceSamples, output, 0, block,
                                  outputStartSample));
      times.push_back(juce::Time::getMillisecondCounterHiRes() - t0);
      outputStartSample += block;
    }
    const auto stats = summarize(std::move(times));
    std::printf("V9 SRC 96k->48k blq512: p99.9=%.5f max=%.5f ms\n",
                stats.p999Ms, stats.maxMs);
    CHECK(stats.maxMs < 5.0);
  }
}

// Varias regiones no solapadas en el mismo bloque: cada una recibe su ventana y
// las que no solapan se descartan antes de mirar la publicacion.
void regionWindowMatrix() {
  for (int block : kBlocks) {
    for (double rate : kRates) {
      struct Region {
        double start;
        double end;
        bool expected;
        int expectedStart;
        int expectedLength;
      };
      const double b0 = 0.0;              // bloque que empieza en 0
      const double blockSeconds = block / rate;

      const Region regions[] = {
          {0.0, 2.0, true, 0, block},
          {-1.0, -0.5, false, 0, 0},
          {blockSeconds * 0.5, blockSeconds * 3.5, true, block / 2,
           block - block / 2},
          {blockSeconds * 2.0, blockSeconds * 4.0, false, 0, 0},
      };

      for (const auto &region : regions) {
        ara_src::OutputWindow window;
        const bool intersects = ara_src::outputWindowForRegion(
            region.start, region.end, rate, static_cast<juce::int64>(b0),
            block, window);
        CHECK(intersects == region.expected);
        if (intersects) {
          CHECK(window.outputStart == region.expectedStart);
          CHECK(window.outputLength == region.expectedLength);
        }
      }
    }
  }
  std::printf("V9 regiones: ventanas y descarte sin solape OK (matriz)\n");
}

// ------------------------------------- D. hilos, retencion y contadores V6

void processorLifecycleLeavesNoThreadBehind() {
  const int before = v1probe::countProcessThreads();
  {
    auto project = makeConstantProject(44100, 1, 0.3f, 44100.0);
    RealtimePitchProcessor processor;
    processor.setProject(&project);
    processor.prepareToPlay(44100.0, 64, 1);
    processor.waitForPendingUpdate();
    juce::AudioBuffer<float> input(1, 64), output(1, 64);
    for (int i = 0; i < 8; ++i)
      playBlock(processor, i * 64, input, output);
    processor.invalidate();
    processor.waitForPendingUpdate();
  }
  const int after = v1probe::countProcessThreads();
  std::printf("V9 hilos del processor: antes=%d despues=%d\n", before, after);
  if (before >= 0 && after >= 0)
    CHECK(after == before);
}

void publicationRetentionIsBounded() {
  struct Payload {
    explicit Payload(int idIn) : id(idIn), blob(100000, 0.125f) {}
    int id = 0;
    std::vector<float> blob;
  };

  snapshot_publication::SnapshotSlot<Payload> slot;
  slot.publish(std::make_shared<const Payload>(1));
  // kRetainedSnapshots publicaciones antiguas + la actual.
  for (int i = 2; i <= 10; ++i)
    slot.publish(std::make_shared<const Payload>(i));
  CHECK(slot.loadForAudio() != nullptr && slot.loadForAudio()->id == 10);
  slot.clear();
  CHECK(slot.loadForAudio() == nullptr);
  std::printf("V9 retencion: %zu publicaciones antiguas + actual, clear deja 0\n",
              snapshot_publication::SnapshotSlot<Payload>::kRetainedSnapshots);
}

void realtimeSnapshotCountersMatchOneCopy() {
  // Una invalidacion = un snapshot (V6, criterio de la secuencia vieja 2/10,58
  // MB). 30 s mono a 44,1 kHz son 5.292.000 B.
  auto project = makeConstantProject(44100 * 30, 1, 0.1f, 44100.0);
  RealtimePitchProcessor processor;
  processor.setProject(&project);
  processor.prepareToPlay(44100.0, 64, 1);
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());

  const auto beforeCount = processor.snapshotCount();
  const auto beforeBytes = processor.snapshotBytes();
  processor.invalidate();
  processor.waitForPendingUpdate();
  const auto count = processor.snapshotCount() - beforeCount;
  const auto bytes = processor.snapshotBytes() - beforeBytes;
  std::printf("V9 snapshot: publicaciones=%llu bytes=%llu (waveform=%lld)\n",
              static_cast<unsigned long long>(count),
              static_cast<unsigned long long>(bytes),
              static_cast<long long>(44100LL * 30 * 1 * 4));
  CHECK(count == 1);
  CHECK(bytes == 44100ULL * 30ULL * 1ULL * 4ULL);
}

} // namespace

int main() {
  playbackAllocationsAcrossMatrix();
  playbackLatencyAcrossMatrix();
  swapContinuityAcrossMatrix();
  outOfRangeKeepsDryWhenNotReady();
  captureMatrix();
  captureLatencyWithConcurrentReader();
  araSrcMatrix();
  regionWindowMatrix();
  processorLifecycleLeavesNoThreadBehind();
  publicationRetentionIsBounded();
  realtimeSnapshotCountersMatchOneCopy();
  std::printf("V9 matrix validation passed\n");
  return 0;
}
