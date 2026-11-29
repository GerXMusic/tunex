// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V1 (baseline, sin corregir produccion): camino RT de playback no-ARA.
//
// Que mide y por que:
//   - Allocations por bloque en `RealtimePitchProcessor::processBlock()` en el
//     estado estable, en el primer bloque tras publicar, en seek/loop y en el
//     modo one-shot que usa el preview.
//   - Allocations por bloque de la captura live
//     (`NonAraCaptureController::processBlock()`).
//   - Espera del hilo de audio: en el baseline `processBlock()` tomaba
//     `bufferLock` e `invalidate()` copiaba el waveform entero bajo ese mismo
//     lock. Se mide el maximo/p99.9 del bloque con y sin invalidaciones
//     concurrentes. El control es el mismo bucle sin invalidaciones. Desde V4
//     (D-404) el cache es una publicacion inmutable y el numero queda como
//     control de regresion.
//   - Continuidad del cruce al publicar un nuevo cache (swap fade de 512
//     muestras) y que el audio previo se conserva hasta el handover.
//
// Nada de esto cambia produccion: son instrumentos. Los numeros se imprimen y
// se guardan en el handoff como baseline de V1.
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

// ---------------------------------------------------------------- allocations

void reportAllocationsForSteadyPlayback() {
  auto project = makeConstantProject(44100, 1, 0.25f);
  RealtimePitchProcessor processor;
  processor.setProject(&project);
  processor.prepareToPlay(kRate, kBlock);
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());

  juce::AudioBuffer<float> input(1, kBlock), output(1, kBlock);
  for (int i = 0; i < 8; ++i) // calentar: primera publicacion, buffers, etc.
    playBlock(processor, i * kBlock, input, output);

  int sample = 8 * kBlock;
  const auto before = v1probe::sampleHeap();
  for (int i = 0; i < 32; ++i) {
    playBlock(processor, sample, input, output);
    sample += kBlock;
  }
  const auto after = v1probe::sampleHeap();
  v1probe::printHeapDelta("realtime playback 32 bloques",
                          v1probe::between(before, after));

  // El audio sigue siendo el publicado (no passthrough).
  CHECK(std::abs(output.getSample(0, 0) - 0.25f) < 1.0e-4f);
  CHECK(output.getMagnitude(0, kBlock) > 0.0f);
}

void reportAllocationsForFirstBlockAfterPublish() {
  auto project = makeConstantProject(44100, 2, 0.5f);
  RealtimePitchProcessor processor;
  processor.prepareToPlay(kRate, kBlock);
  processor.setProject(&project);
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());

  // Un bloque ya servido, para que el cache exista y el fade no intervenga.
  juce::AudioBuffer<float> input(2, kBlock), output(2, kBlock);
  playBlock(processor, 0, input, output);

  // Nueva publicacion (como un commit del sintetizador).
  processor.invalidate();
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());

  const auto before = v1probe::sampleHeap();
  playBlock(processor, kBlock, input, output);
  const auto after = v1probe::sampleHeap();
  v1probe::printHeapDelta("primer bloque tras publicar",
                          v1probe::between(before, after));
}

void reportAllocationsForSeekAndLoop() {
  auto project = makeConstantProject(44100 * 4, 1, 0.3f);
  RealtimePitchProcessor processor;
  processor.setProject(&project);
  processor.prepareToPlay(kRate, kBlock);
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());

  juce::AudioBuffer<float> input(1, kBlock), output(1, kBlock);
  for (int i = 0; i < 8; ++i)
    playBlock(processor, i * kBlock, input, output);

  const auto before = v1probe::sampleHeap();
  int sample = 100000;
  for (int i = 0; i < 32; ++i) {
    // Alterna un salto hacia atras grande (loop) con avance contiguo.
    if ((i % 8) == 0)
      sample = (i % 16 == 0) ? 2000 : 150000;
    playBlock(processor, sample, input, output);
    sample += kBlock;
  }
  const auto after = v1probe::sampleHeap();
  v1probe::printHeapDelta("seek/loop 32 bloques",
                          v1probe::between(before, after));
}

void reportAllocationsForOneShotPreviewMode() {
  auto project = makeConstantProject(44100, 1, 0.4f);
  RealtimePitchProcessor processor;
  processor.setProject(&project);
  processor.prepareToPlay(kRate, kBlock);
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());

  juce::AudioBuffer<float> input(1, kBlock), output(1, kBlock);
  for (int i = 0; i < 8; ++i)
    playBlock(processor, i * kBlock, input, output, false);

  const auto before = v1probe::sampleHeap();
  for (int i = 0; i < 32; ++i)
    playBlock(processor, 1000 + i * kBlock, input, output, false);
  const auto after = v1probe::sampleHeap();
  v1probe::printHeapDelta("preview one-shot 32 bloques",
                          v1probe::between(before, after));
}

void reportAllocationsForCapture() {
  NonAraCaptureController capture;
  capture.setMinCaptureSeconds(0.0);
  capture.prepare(48000.0, 2, 1);
  capture.resetToWaiting();

  juce::AudioBuffer<float> input(2, kBlock);
  for (int i = 0; i < kBlock; ++i) {
    input.setSample(0, i, 0.2f);
    input.setSample(1, i, -0.2f);
  }

  for (int i = 0; i < 8; ++i)
    capture.processBlock(input, true, i * kBlock);

  const auto before = v1probe::sampleHeap();
  for (int i = 8; i < 40; ++i)
    capture.processBlock(input, true, i * kBlock);
  const auto after = v1probe::sampleHeap();
  v1probe::printHeapDelta("captura live 32 bloques",
                          v1probe::between(before, after));
  CHECK(capture.getCapturedSampleCount() == 40 * kBlock);
}

// -------------------------------------------------------------- espera (lock)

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

struct LatencyRun {
  Latencies audio;
  int invalidations = 0;
  long long bytesPerInvalidation = 0;
};

// `concurrentInvalidations` = 0 es el control: mismo bucle de audio, sin nadie
// tomando bufferLock desde fuera.
LatencyRun measureAudioLatency(Project &project, int invalidations) {
  RealtimePitchProcessor processor;
  processor.setProject(&project);
  processor.prepareToPlay(kRate, kBlock);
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
  std::atomic<int> done{0};

  std::thread audioThread([&] {
    juce::AudioPlayHead::PositionInfo position;
    position.setIsPlaying(true);
    int sample = 0;
    while (!stop.load(std::memory_order_relaxed)) {
      position.setTimeInSamples(sample);
      const double t0 = juce::Time::getMillisecondCounterHiRes();
      const bool ok = processor.processBlock(input, output, &position);
      const double t1 = juce::Time::getMillisecondCounterHiRes();
      latencies.push_back(t1 - t0);
      if (ok)
        done.fetch_add(1, std::memory_order_relaxed);
      sample = (sample + kBlock) % totalSamples;
      blocks.fetch_add(1, std::memory_order_relaxed);
    }
  });

  // Deja arrancar el hilo de audio antes de tocar los locks.
  while (blocks.load() < 1000)
    std::this_thread::yield();

  for (int i = 0; i < invalidations; ++i) {
    processor.invalidate();
    processor.waitForPendingUpdate();
  }
  stop.store(true, std::memory_order_relaxed);
  audioThread.join();

  LatencyRun run;
  run.audio = summarize(std::move(latencies));
  run.invalidations = invalidations;
  const auto &audio = project.getAudioData();
  run.bytesPerInvalidation = static_cast<long long>(audio.waveform.getNumSamples()) *
                             audio.waveform.getNumChannels() * sizeof(float);
  CHECK(run.audio.count > 1000);
  return run;
}

void reportAudioThreadWait() {
  // 30 s a 44,1 kHz: la copia que hace invalidate() son ~5,3 MB. En el baseline
  // esa copia ocurria bajo bufferLock; V4 la saca de cualquier lock.
  auto project = makeConstantProject(44100 * 30, 1, 0.1f);
  const auto control = measureAudioLatency(project, 0);
  const auto contended = measureAudioLatency(project, 12);

  std::printf("procesoBlock control   : p50=%.4f ms p99.9=%.4f ms max=%.4f ms "
              "(n=%d)\n",
              control.audio.p50Ms, control.audio.p999Ms, control.audio.maxMs,
              control.audio.count);
  std::printf("processBlock contended : p50=%.4f ms p99.9=%.4f ms max=%.4f ms "
              "(n=%d, invalidaciones=%d)\n",
              contended.audio.p50Ms, contended.audio.p999Ms,
              contended.audio.maxMs, contended.audio.count,
              contended.invalidations);
  std::printf("copiado por invalidacion: %lld bytes (baseline: bajo bufferLock; "
              "V4 ya no toma lock en processBlock)\n",
              contended.bytesPerInvalidation);

  // La espera existe si el maximo crece de forma material por encima del
  // control. Se deja como medida, no como umbral de producto.
  const double ratio = control.audio.maxMs > 0.0
                           ? contended.audio.maxMs / control.audio.maxMs
                           : 0.0;
  std::printf("max contended / max control = %.1fx\n", ratio);
  CHECK(contended.audio.count > 1000);
}

// --------------------------------------------------------------- continuidad

void reportSwapContinuity() {
  auto project = makeConstantProject(44100, 1, 0.5f);
  RealtimePitchProcessor processor;
  processor.setProject(&project);
  processor.prepareToPlay(kRate, kBlock);
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());

  juce::AudioBuffer<float> input(1, kBlock), output(1, kBlock);
  playBlock(processor, 0, input, output);
  CHECK(std::abs(output.getSample(0, 0) - 0.5f) < 1.0e-4f);

  // El proyecto cambia a -0,5 y se republica: processBlock debe cruzar del
  // cache viejo al nuevo, no cortar al seco.
  auto &audio = project.getAudioData();
  for (int i = 0; i < audio.waveform.getNumSamples(); ++i)
    audio.waveform.setSample(0, i, -0.5f);
  processor.invalidate();
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());

  std::vector<float> rendered;
  int sample = kBlock;
  for (int i = 0; i < 16; ++i) { // 1024 muestras: cubre el fade de 512
    playBlock(processor, sample, input, output);
    for (int s = 0; s < kBlock; ++s)
      rendered.push_back(output.getSample(0, s));
    sample += kBlock;
  }

  float worstStep = 0.0f;
  for (size_t i = 1; i < rendered.size(); ++i)
    worstStep = std::max(worstStep, std::abs(rendered[i] - rendered[i - 1]));

  std::printf("cruce de cache: primero=%.4f ultimo=%.4f salto maximo=%.5f\n",
              rendered.front(), rendered.back(), worstStep);

  // Extremos del handover y continuidad: sin hueco, sin escalon de escala
  // completa (1,0 seria un corte).
  CHECK(std::abs(rendered.front() - 0.5f) < 0.05f);
  CHECK(std::abs(rendered.back() + 0.5f) < 0.05f);
  CHECK(worstStep < 0.05f);
  // El audio sigue siendo finito en todo el cruce.
  for (float value : rendered)
    CHECK(std::isfinite(value));
}

void reportFadeEndRetention() {
  // Al terminar el cruce, `processBlock` llama a
  // previousProcessedBuffer.setSize(0, 0, false, false, true). Con
  // `avoidReallocating=true` JUCE NO libera: conserva `allocatedBytes` y solo
  // pone size=0. Se mide que el fin del fade no libera (delta 0) -> la memoria
  // queda retenida hasta la siguiente publicacion.
  auto project = makeConstantProject(44100, 1, 0.5f);
  RealtimePitchProcessor processor;
  processor.setProject(&project);
  processor.prepareToPlay(kRate, kBlock);
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());

  juce::AudioBuffer<float> input(1, kBlock), output(1, kBlock);
  playBlock(processor, 0, input, output);

  auto &audio = project.getAudioData();
  for (int i = 0; i < audio.waveform.getNumSamples(); ++i)
    audio.waveform.setSample(0, i, -0.5f);
  processor.invalidate();
  processor.waitForPendingUpdate();
  CHECK(processor.isReady());

  // swapFadeRemaining = 512 y cada bloque consume 64: el 8. bloque lo cierra.
  for (int i = 0; i < 7; ++i)
    playBlock(processor, kBlock * (i + 1), input, output);

  const auto before = v1probe::sampleHeap();
  playBlock(processor, kBlock * 8, input, output);
  const auto after = v1probe::sampleHeap();
  const auto delta = v1probe::between(before, after);
  v1probe::printHeapDelta("fin del fade (bloque 8)", delta);
  std::printf("fin del fade: delta bloques=%+lld (0 o mas = no se libero el "
              "cache anterior)\n",
              delta.blocks);
  CHECK(std::isfinite(output.getSample(0, 0)));
}

void reportNoDataPassthrough() {
  // Control del "ultimo audio valido": con proyecto vacio el procesador no
  // inventa audio, devuelve el seco. Se documenta, no se juzga aqui.
  Project empty;
  RealtimePitchProcessor processor;
  processor.setProject(&empty);
  processor.prepareToPlay(kRate, kBlock);
  processor.waitForPendingUpdate();
  CHECK(!processor.isReady());

  juce::AudioBuffer<float> input(1, kBlock), output(1, kBlock);
  input.clear();
  input.setSample(0, 3, 0.75f);
  juce::AudioPlayHead::PositionInfo position;
  position.setIsPlaying(true);
  position.setTimeInSamples(0);
  const bool processed = processor.processBlock(input, output, &position);
  CHECK(!processed);
  CHECK(output.getSample(0, 3) == 0.75f);
  std::printf("sin datos: passthrough seco (processed=%d)\n", (int)processed);
}

} // namespace

int main() {
  reportAllocationsForSteadyPlayback();
  reportAllocationsForFirstBlockAfterPublish();
  reportAllocationsForSeekAndLoop();
  reportAllocationsForOneShotPreviewMode();
  reportAllocationsForCapture();
  reportSwapContinuity();
  reportFadeEndRetention();
  reportNoDataPassthrough();
  reportAudioThreadWait(); // al final: es el mas largo
  std::printf("V1 audio path characterization passed\n");
  return 0;
}
