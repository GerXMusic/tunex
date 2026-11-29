// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V3 (D-403): callback ARA sin esperas ni allocations de SRC.
//
// Mide el mecanismo que sustituye al lock compartido del baseline V1:
//   - publicacion inmutable: el camino de audio es una carga atomica, sin
//     lock, sin reintento y sin ceder el hilo; medido con heap delta y tiempos;
//   - reclamacion diferida: un snapshot cargado antes de un swap sigue vivo
//     mientras el bloque que lo usa termina; la destruccion ocurre en el hilo
//     escritor, nunca en el lector;
//   - archivo separado del audio: copiar el archivo no toca la publicacion;
//   - SRC 44,1 <-> 48 kHz en primer bloque, avance, seek y loop: cero
//     allocaciones y salida bit a bit igual a la implementacion anterior
//     (que si reservaba por bloque), con estados preasignados;
//   - regiones que no solapan se descartan con la funcion pura del camino real.
#include "../Source/Plugin/Ara/AraResampleCore.h"
#include "../Source/Plugin/Ara/AudioPublication.h"
#include "TestAssert.h"
#include "V1Probes.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

namespace {

// ------------------------------------------------------- publicacion inmutable

struct Payload {
  static constexpr int kMagic = 0x5a17;
  explicit Payload(int idIn) : id(idIn), blob(40000, 0.125f) { ++alive; }
  ~Payload() { --alive; }

  int id = 0;
  int magic = kMagic;
  std::vector<float> blob;
  static std::atomic<int> alive;
};
std::atomic<int> Payload::alive{0};

void publicationRetainsAndReclaims() {
  {
    ara_publication::SnapshotSlot<Payload> slot;
    CHECK(slot.loadForAudio() == nullptr);

    slot.publish(std::make_shared<const Payload>(1));
    CHECK(slot.loadForAudio() != nullptr && slot.loadForAudio()->id == 1);
    CHECK(slot.acquire() != nullptr && slot.acquire()->id == 1);
    CHECK(Payload::alive.load() == 1);

    slot.publish(std::make_shared<const Payload>(2));
    CHECK(slot.loadForAudio()->id == 2);
    CHECK(Payload::alive.load() == 2); // el anterior sigue retenido

    // Un lector que cargo el puntero justo antes del swap lo usa durante su
    // bloque: el payload tiene que seguir vivo.
    const auto *held = slot.loadForAudio();
    slot.publish(std::make_shared<const Payload>(3));
    CHECK(held->magic == Payload::kMagic);
    CHECK(held->blob.size() == 40000);
    CHECK(held->blob.front() == 0.125f);

    // Publicacion + tres retenidas: la primera se libera en la quinta.
    slot.publish(std::make_shared<const Payload>(4));
    CHECK(Payload::alive.load() == 4);
    slot.publish(std::make_shared<const Payload>(5));
    CHECK(Payload::alive.load() == 4);

    slot.publish(nullptr);
    CHECK(slot.loadForAudio() == nullptr);
  }
  // El slot libera todo lo retenido en su destructor (hilo propietario).
  std::printf("V3 publicacion: retencion y reclamacion OK (vivos=%d)\n",
              Payload::alive.load());
  CHECK(Payload::alive.load() == 0);
}

// Lector concurrente: nunca debe ver un payload a medias ni ceder/esperar.
void publicationConcurrentReader() {
  ara_publication::SnapshotSlot<Payload> slot;
  slot.publish(std::make_shared<const Payload>(0));

  std::atomic<bool> stop{false};
  std::atomic<int> bad{0};
  std::atomic<int> reads{0};
  std::vector<double> latencies;
  latencies.reserve(400000);

  std::thread reader([&] {
    while (!stop.load(std::memory_order_relaxed)) {
      const double t0 = juce::Time::getMillisecondCounterHiRes();
      const auto *payload = slot.loadForAudio();
      const double t1 = juce::Time::getMillisecondCounterHiRes();
      latencies.push_back(t1 - t0);
      if (payload == nullptr || payload->magic != Payload::kMagic ||
          payload->blob.size() != 40000)
        bad.fetch_add(1, std::memory_order_relaxed);
      reads.fetch_add(1, std::memory_order_relaxed);
    }
  });

  while (reads.load(std::memory_order_relaxed) < 1000)
    std::this_thread::yield();
  for (int i = 1; i <= 120; ++i)
    slot.publish(std::make_shared<const Payload>(i));
  stop.store(true, std::memory_order_relaxed);
  reader.join();

  CHECK(bad.load() == 0);
  CHECK(reads.load() > 1000);
  std::sort(latencies.begin(), latencies.end());
  const double p999 = latencies[static_cast<size_t>(
      std::min<size_t>(latencies.size() - 1, latencies.size() * 999 / 1000))];
  const double maxMs = latencies.back();
  std::printf("V3 publicacion: lecturas=%d p99.9=%.6f ms max=%.6f ms\n",
              reads.load(), p999, maxMs);
  // Un lock contendido del baseline esperaba hasta 5 ms. Una carga atomica
  // solo puede costar un salto de planificacion, no una espera del escritor.
  CHECK(maxMs < 5.0);

  // Sin publicaciones concurrentes, leer no reserva memoria.
  const auto *payload = slot.loadForAudio();
  const auto before = v1probe::sampleHeap();
  long long sink = 0;
  for (int i = 0; i < 200000; ++i)
    sink += payload->id;
  const auto after = v1probe::sampleHeap();
  const auto delta = v1probe::between(before, after);
  v1probe::printHeapDelta("V3 lectura de publicacion 200k", delta);
  CHECK(delta.bytes <= 0);
  CHECK(sink >= 0);
}

// El archivo tiene su propio lock: copiarlo mientras el audio publica no
// comparte seccion con la lectura RT.
void archiveIsIndependentOfAudio() {
  ara_publication::SnapshotSlot<Payload> slot;
  ara_publication::ProjectArchiveSlot archive;
  slot.publish(std::make_shared<const Payload>(1));

  std::vector<char> expected(262144, 0x5a);
  for (size_t i = 0; i < expected.size(); ++i)
    expected[i] = static_cast<char>(i & 0xff);
  archive.set(expected.data(), expected.size());
  CHECK(archive.hasValue());

  std::atomic<bool> stop{false};
  std::atomic<int> bad{0};
  std::thread audio([&] {
    while (!stop.load(std::memory_order_relaxed)) {
      const auto *payload = slot.loadForAudio();
      if (payload == nullptr || payload->magic != Payload::kMagic)
        bad.fetch_add(1, std::memory_order_relaxed);
    }
  });

  for (int i = 0; i < 20; ++i) {
    juce::MemoryBlock copy;
    CHECK(archive.copyTo(copy));
    CHECK(copy.getSize() == expected.size());
    CHECK(std::memcmp(copy.getData(), expected.data(), expected.size()) == 0);
    slot.publish(std::make_shared<const Payload>(i + 2));
  }
  stop.store(true, std::memory_order_relaxed);
  audio.join();
  CHECK(bad.load() == 0);
  std::printf("V3 archivo: copia independiente del audio OK\n");
}

// ------------------------------------------------------------------ regiones

void nonIntersectingRegionsAreDiscarded() {
  ara_src::OutputWindow window;
  // Region [10, 11) s contra un bloque en 20 s.
  CHECK(!ara_src::outputWindowForRegion(10.0, 11.0, 44100.0, 20 * 44100,
                                        64, window));
  // Region [0, 1) contra el bloque en 20 s y contra el bloque que la contiene.
  CHECK(!ara_src::outputWindowForRegion(0.0, 1.0, 44100.0, 20 * 44100, 64,
                                        window));
  CHECK(ara_src::outputWindowForRegion(0.0, 1.0, 44100.0, 0, 64, window));
  CHECK(window.outputStart == 0 && window.outputLength == 64);
  // Region que empieza a mitad de bloque: 32 muestras dentro.
  CHECK(ara_src::outputWindowForRegion(32.0 / 44100.0, 1.0, 44100.0, 0, 64,
                                       window));
  CHECK(window.outputStart == 32);
  CHECK(window.outputLength == 32);
  std::printf("V3 regiones: descarte sin solape OK\n");
}

// ---------------------------------------------------------------------- SRC

struct ReferenceState {
  std::vector<juce::LagrangeInterpolator> interpolators;
  juce::int64 nextSourceSample = 0;
  juce::int64 lastRenderedOutputEnd = std::numeric_limits<juce::int64>::lowest();
  double ratio = 1.0;
  bool initialised = false;
};

// Copia de la implementacion anterior (AraRenderHelpers.cpp de V2): vector de
// interpoladores recreado en cada seek y actualizacion identica de la fase.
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

double sourceSampleAt(double seconds, double rate, int numSamples) {
  // Senal determinista con dos parciales y envolvente lenta.
  const double t = seconds;
  const double envelope = 0.5 + 0.5 * std::sin(t * 3.1);
  const double value = envelope * (0.6 * std::sin(2.0 * 3.14159265358979 * 220.0 * t) +
                                   0.4 * std::sin(2.0 * 3.14159265358979 * 337.0 * t));
  juce::ignoreUnused(rate, numSamples);
  return value;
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
              ? static_cast<float>(sourceSampleAt(
                    static_cast<double>(pos) / rate, rate, sourceTotalSamples))
              : 0.0f;
      source.setSample(ch, i, value);
    }
  }
}

struct SrcRunResult {
  long long differingSamples = 0;
  float maxDifference = 0.0f;
  int blocks = 0;
  int resets = 0;
};

// Ejecuta el camino nuevo (estado preasignado) y la referencia de V2 con las
// mismas entradas y los mismos saltos de playhead.
SrcRunResult compareSrcRuns(double sourceRate, double outputRate,
                            int blockLength, int channels, int blocks,
                            int seekBlock, int seekToOutputSample,
                            int loopBlock) {
  const int sourceTotalSamples = static_cast<int>(sourceRate * 20.0);
  const int sourceSamples = ara_src::sourceSamplesForWindow(
      blockLength, sourceRate / outputRate);

  AraResamplingState state;
  ara_src::prepareResamplingState(state, channels, sourceSamples, blockLength);
  ReferenceState reference;

  juce::AudioBuffer<float> output(channels, blockLength);
  juce::AudioBuffer<float> referenceOutput(channels, blockLength);

  SrcRunResult result;
  juce::int64 outputStartSample = 0;
  juce::int64 lastAbsoluteOut = std::numeric_limits<juce::int64>::lowest();

  for (int block = 0; block < blocks; ++block) {
    if (block == seekBlock)
      outputStartSample = seekToOutputSample;
    if (block == loopBlock)
      outputStartSample = 0; // vuelta al inicio: salto hacia atras

    const juce::int64 blockStart = outputStartSample;
    const juce::int64 sourceStart = static_cast<juce::int64>(std::llround(
        (static_cast<double>(blockStart) / outputRate) * sourceRate));
    const juce::int64 absoluteOut = blockStart;

    const double ratio = sourceRate / outputRate;
    const bool expectReset =
        !state.initialised || !juce::approximatelyEqual(state.ratio, ratio) ||
        state.lastRenderedOutputEnd != absoluteOut;
    const juce::int64 readStart = ara_src::beginWindow(
        state, ratio, sourceStart, absoluteOut, false);
    const juce::int64 referenceRead = referenceBegin(
        reference, ratio, sourceStart, absoluteOut, channels);
    if (expectReset)
      ++result.resets;
    CHECK(readStart == referenceRead);

    fillSourceWindow(state.sourceScratch, channels, readStart, sourceSamples,
                     sourceRate, sourceTotalSamples);
    // La referencia lee exactamente la misma ventana.
    juce::AudioBuffer<float> referenceSource(channels, sourceSamples);
    referenceSource.makeCopyOf(state.sourceScratch);

    output.clear();
    referenceOutput.clear();
    CHECK(ara_src::finishWindow(state, ratio, sourceSamples,
                                output, 0, blockLength, absoluteOut));
    referenceFinish(reference, ratio, referenceSource,
                    sourceSamples, referenceOutput, 0, blockLength,
                    absoluteOut);

    for (int ch = 0; ch < channels; ++ch) {
      for (int i = 0; i < blockLength; ++i) {
        const float a = output.getSample(ch, i);
        const float b = referenceOutput.getSample(ch, i);
        if (a != b) {
          ++result.differingSamples;
          result.maxDifference =
              std::max(result.maxDifference, std::abs(a - b));
        }
      }
    }
    ++result.blocks;
    outputStartSample += blockLength;
    lastAbsoluteOut = absoluteOut;
  }
  juce::ignoreUnused(lastAbsoluteOut);
  return result;
}

void srcIsAllocationFreeAndEquivalent() {
  struct Case {
    double sourceRate;
    double outputRate;
    int block;
    int channels;
    const char *label;
  };
  const Case cases[] = {
      {48000.0, 44100.0, 64, 2, "48k->44.1k blq64"},
      {44100.0, 48000.0, 64, 2, "44.1k->48k blq64"},
      {48000.0, 44100.0, 128, 1, "48k->44.1k blq128 mono"},
  };

  for (const auto &c : cases) {
    const auto compared = compareSrcRuns(c.sourceRate, c.outputRate, c.block,
                                         c.channels, 160, 70, 150000, 120);
    std::printf(
        "V3 SRC equivalencia %-22s bloques=%d muestras_distintas=%lld "
        "dif_max=%.9g\n",
        c.label, compared.blocks, compared.differingSamples,
        compared.maxDifference);
    CHECK(compared.differingSamples == 0);
    CHECK(compared.maxDifference == 0.0f);
    CHECK(compared.resets >= 2); // primer bloque + seek + loop
  }

  // Cero allocaciones en el camino caliente (sin seeks) con estado preasignado.
  for (const auto &c : cases) {
    const int sourceSamples = ara_src::sourceSamplesForWindow(
        c.block, c.sourceRate / c.outputRate);
    AraResamplingState state;
    ara_src::prepareResamplingState(state, c.channels, sourceSamples, c.block);
    juce::AudioBuffer<float> output(c.channels, c.block);
    const int sourceTotalSamples = static_cast<int>(c.sourceRate * 20.0);

    juce::int64 outputStartSample = 0;
    auto runBlocks = [&](int count) {
      for (int block = 0; block < count; ++block) {
        const double ratio = c.sourceRate / c.outputRate;
        const juce::int64 sourceStart = static_cast<juce::int64>(std::llround(
            (static_cast<double>(outputStartSample) / c.outputRate) *
            c.sourceRate));
        const juce::int64 readStart = ara_src::beginWindow(
            state, ratio, sourceStart, outputStartSample, false);
        fillSourceWindow(state.sourceScratch, c.channels, readStart,
                         sourceSamples, c.sourceRate, sourceTotalSamples);
        output.clear();
        CHECK(ara_src::finishWindow(state, ratio, sourceSamples, output, 0,
                                    c.block, outputStartSample));
        outputStartSample += c.block;
      }
    };
    runBlocks(8); // calentar el estado del interpolador

    const auto before = v1probe::sampleHeap();
    runBlocks(64);
    const auto after = v1probe::sampleHeap();
    const auto delta = v1probe::between(before, after);
    char label[80];
    std::snprintf(label, sizeof(label), "V3 SRC %s 64 blq", c.label);
    v1probe::printHeapDelta(label, delta);
    CHECK(delta.blocks == 0);
    CHECK(delta.bytes == 0);
  }

  // Primer bloque, seek y loop con estado preasignado: cero allocaciones.
  {
    const double sourceRate = 48000.0;
    const double outputRate = 44100.0;
    const int block = 64;
    const int sourceSamples =
        ara_src::sourceSamplesForWindow(block, sourceRate / outputRate);
    const int sourceTotalSamples = static_cast<int>(sourceRate * 20.0);
    AraResamplingState state;
    ara_src::prepareResamplingState(state, 2, sourceSamples, block);
    juce::AudioBuffer<float> output(2, block);

    auto playOne = [&](juce::int64 outputStartSample) {
      const double ratio = sourceRate / outputRate;
      const juce::int64 sourceStart = static_cast<juce::int64>(std::llround(
          (static_cast<double>(outputStartSample) / outputRate) * sourceRate));
      const juce::int64 readStart = ara_src::beginWindow(
          state, ratio, sourceStart, outputStartSample, false);
      fillSourceWindow(state.sourceScratch, 2, readStart, sourceSamples,
                       sourceRate, sourceTotalSamples);
      output.clear();
      CHECK(ara_src::finishWindow(state, ratio, sourceSamples, output, 0,
                                  block, outputStartSample));
    };

    const auto beforeFirst = v1probe::sampleHeap();
    playOne(0);
    const auto afterFirst = v1probe::sampleHeap();
    v1probe::printHeapDelta("V3 SRC primer bloque",
                            v1probe::between(beforeFirst, afterFirst));
    CHECK(v1probe::between(beforeFirst, afterFirst).blocks == 0);
    CHECK(v1probe::between(beforeFirst, afterFirst).bytes == 0);

    juce::int64 position = block;
    for (int i = 0; i < 8; ++i, position += block)
      playOne(position);

    const auto before = v1probe::sampleHeap();
    for (int i = 0; i < 32; ++i, position += block) {
      if (i == 8)
        position = 300000; // seek hacia adelante
      if (i == 20)
        position = 0; // loop al inicio (salto hacia atras)
      playOne(position);
    }
    const auto after = v1probe::sampleHeap();
    v1probe::printHeapDelta("V3 SRC seek/loop 32 blq",
                            v1probe::between(before, after));
    CHECK(v1probe::between(before, after).blocks == 0);
    CHECK(v1probe::between(before, after).bytes == 0);
  }

  // Tiempo por bloque (maximo y p99.9) en el peor caso medido.
  {
    const double sourceRate = 48000.0;
    const double outputRate = 44100.0;
    const int block = 128;
    const int sourceSamples =
        ara_src::sourceSamplesForWindow(block, sourceRate / outputRate);
    AraResamplingState state;
    ara_src::prepareResamplingState(state, 2, sourceSamples, block);
    juce::AudioBuffer<float> output(2, block);
    const int sourceTotalSamples = static_cast<int>(sourceRate * 20.0);
    std::vector<double> times;
    times.reserve(4000);
    juce::int64 outputStartSample = 0;
    for (int i = 0; i < 2000; ++i) {
      const double ratio = sourceRate / outputRate;
      const juce::int64 sourceStart = static_cast<juce::int64>(std::llround(
          (static_cast<double>(outputStartSample) / outputRate) * sourceRate));
      const auto t0 = juce::Time::getMillisecondCounterHiRes();
      const juce::int64 readStart = ara_src::beginWindow(
          state, ratio, sourceStart, outputStartSample, false);
      fillSourceWindow(state.sourceScratch, 2, readStart, sourceSamples,
                       sourceRate, sourceTotalSamples);
      output.clear();
      CHECK(ara_src::finishWindow(state, ratio, sourceSamples, output, 0,
                                  block, outputStartSample));
      const auto t1 = juce::Time::getMillisecondCounterHiRes();
      times.push_back(t1 - t0);
      outputStartSample += block;
    }
    std::sort(times.begin(), times.end());
    const double p999 = times[static_cast<size_t>(times.size() * 999 / 1000)];
    std::printf("V3 SRC tiempo por bloque: p99.9=%.5f ms max=%.5f ms\n", p999,
                times.back());
    CHECK(times.back() < 5.0);
  }
}

} // namespace

int main() {
  publicationRetainsAndReclaims();
  publicationConcurrentReader();
  archiveIsIndependentOfAudio();
  nonIntersectingRegionsAreDiscarded();
  srcIsAllocationFreeAndEquivalent();
  std::printf("V3 ARA callback characterization passed\n");
  return 0;
}
