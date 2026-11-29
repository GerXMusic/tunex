// A2 (D-411) - la envolvente de waveform de una nota cuesta lo que mide en
// pixeles, no lo que dura la nota.
//
// Criterio escrito ANTES de medir:
//   - El coste de VisualWaveformEnvelope::build no puede depender de la
//     longitud de la nota en muestras: una nota de 300 s a 200 px tiene que
//     construirse tan rapido y con tanta memoria como una de 1 s a 200 px.
//     Se mide el heap real (operador new del ejecutable) y el tiempo de un
//     lote de construcciones, con la misma ventana de pixeles en los dos
//     casos: el unico cambio es la duracion.
//   - Por debajo de ~5 px de ancho la envolvente no se ve: la forma debe ser
//     una barra plana (todos los puntos iguales) y no una onda de ruido.
//   - La forma tiene que seguir a la senal: un escalon de amplitud sube la
//     mitad derecha y no inventa picos en la izquierda.
//   - La rampa de ganancia sigue siendo lineal (el oraculo de
//     VisualWaveformEnvelopeTests no se toca).
//
// Baseline medido el 2026-11-29 (antes del arreglo): nota de 300 s a 200 px
// -> 2 allocations y ~105 MB por construccion, ~26 ms cada una. La nota de
// 1 s -> 2 allocations y ~0,35 MB. Es decir, el coste crecia con la nota.

#include "../Source/UI/PianoRoll/VisualWaveformEnvelope.h"
#include "TestAssert.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <vector>

// --- Medida de heap: el operador new de este ejecutable -------------------
namespace {
std::atomic<long long> gAllocCount{0};
std::atomic<long long> gAllocBytes{0};
std::atomic<bool> gCounting{false};

struct CountingScope {
  CountingScope() {
    gAllocCount.store(0, std::memory_order_relaxed);
    gAllocBytes.store(0, std::memory_order_relaxed);
    gCounting.store(true, std::memory_order_relaxed);
  }
  ~CountingScope() { gCounting.store(false, std::memory_order_relaxed); }
};
} // namespace

void *operator new(std::size_t size) {
  if (gCounting.load(std::memory_order_relaxed)) {
    gAllocCount.fetch_add(1, std::memory_order_relaxed);
    gAllocBytes.fetch_add(static_cast<long long>(size),
                          std::memory_order_relaxed);
  }
  void *p = std::malloc(size == 0 ? 1 : size);
  if (p == nullptr)
    throw std::bad_alloc();
  return p;
}
void *operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void operator delete[](void *p, std::size_t) noexcept { std::free(p); }

namespace {

constexpr double kSampleRate = 44100.0;

// Senal con envolvente lenta (AM) y tres armonicos: la envolvente de RMS
// tiene forma y no es una constante, que es lo que distingue "forma" de
// "barra plana".
std::vector<float> makeSignal(int totalSamples) {
  std::vector<float> samples(static_cast<size_t>(totalSamples), 0.0f);
  for (int i = 0; i < totalSamples; ++i) {
    const double t = static_cast<double>(i) / kSampleRate;
    const double am = 0.35 + 0.25 * std::sin(2.0 * 3.14159265358979323846 *
                                              1.5 * t);
    const double carrier =
        std::sin(2.0 * 3.14159265358979323846 * 180.0 * t) +
        0.5 * std::sin(2.0 * 3.14159265358979323846 * 360.0 * t) +
        0.25 * std::sin(2.0 * 3.14159265358979323846 * 540.0 * t);
    samples[static_cast<size_t>(i)] =
        static_cast<float>(am * carrier * 0.4);
  }
  return samples;
}

double nowMs() {
  return static_cast<double>(
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count()) /
         1000.0;
}

} // namespace

int main() {
  using namespace VisualWaveformEnvelope;

  // Calentamiento: el primer printf y las paginas del heap no cuentan.
  std::printf("A2: coste de la envolvente de waveform\n");

  constexpr int kPoints = 201; // 200 px de nota
  constexpr float kWidth = 200.0f;
  constexpr float kPps = 200.0f;

  // --- 1. Una nota de 1 s -------------------------------------------------
  const int shortSamples = static_cast<int>(kSampleRate * 1.0);
  const auto shortSignal = makeSignal(shortSamples);

  long long shortBytes = 0;
  long long shortAllocs = 0;
  {
    CountingScope scope;
    const auto values = build(shortSignal.data(), shortSamples, 0, shortSamples,
                             kPoints, kWidth, kSampleRate, kPps, true, 1.0f);
    shortBytes = gAllocBytes.load();
    shortAllocs = gAllocCount.load();
    CHECK(values.size() == static_cast<size_t>(kPoints));
  }

  // --- 2. Una nota de 300 s a los MISMOS pixeles --------------------------
  // Es el caso del zoom-out: la nota ocupa lo mismo en pantalla pero dura 300
  // veces mas. Un prefijo del tamano de la nota son ~105 MB por construccion.
  const int longSamples = static_cast<int>(kSampleRate * 300.0);
  const auto longSignal = makeSignal(longSamples);

  long long longBytes = 0;
  long long longAllocs = 0;
  {
    CountingScope scope;
    const auto values = build(longSignal.data(), longSamples, 0, longSamples,
                             kPoints, kWidth, kSampleRate, kPps, true, 1.0f);
    longBytes = gAllocBytes.load();
    longAllocs = gAllocCount.load();
    CHECK(values.size() == static_cast<size_t>(kPoints));
  }

  // Tiempo de un lote, con el mismo control en los dos casos.
  constexpr int kIterations = 8;
  double sink = 0.0;
  auto timeBuilds = [&](const std::vector<float> &signal) {
    const int total = static_cast<int>(signal.size());
    const double start = nowMs();
    for (int i = 0; i < kIterations; ++i) {
      const auto values = build(signal.data(), total, 0, total, kPoints, kWidth,
                                kSampleRate, kPps, true, 1.0f);
      sink += values[static_cast<size_t>(i % kPoints)];
    }
    return (nowMs() - start) / static_cast<double>(kIterations);
  };
  const double shortMs = timeBuilds(shortSignal);
  const double longMs = timeBuilds(longSignal);

  std::printf("A2 1 s   : %lld allocs, %lld B/build, %.3f ms/build\n",
              shortAllocs, shortBytes, shortMs);
  std::printf("A2 300 s : %lld allocs, %lld B/build, %.3f ms/build\n",
              longAllocs, longBytes, longMs);

  // La nota larga no puede costar mas memoria que la corta: el tope es la
  // ventana muestreada por punto, no la longitud de la nota.
  CHECK(longBytes <= 64 * 1024);
  CHECK(longAllocs <= 4);
  CHECK(longMs <= 5.0);

  // --- 3. Barra plana por debajo de ~5 px ---------------------------------
  {
    const int samples = static_cast<int>(kSampleRate * 2.0);
    const auto signal = makeSignal(samples);
    const auto flat = build(signal.data(), samples, 0, samples, 4, 4.0f,
                            kSampleRate, kPps, true, 1.0f);
    CHECK(flat.size() == 4);
    const float first = flat.front();
    CHECK(first > 0.0f);
    for (float value : flat)
      CHECK(std::abs(value - first) < 1e-6f);
    std::printf("A2 barra plana 4 px: valor %.4f\n", first);

    // A 200 px la misma senal tiene forma: la barra plana no es un atajo que
    // se coma la envolvente.
    const auto shaped = build(signal.data(), samples, 0, samples, kPoints,
                              kWidth, kSampleRate, kPps, true, 1.0f);
    float minValue = shaped.front(), maxValue = shaped.front();
    for (float value : shaped) {
      minValue = std::min(minValue, value);
      maxValue = std::max(maxValue, value);
    }
    CHECK(maxValue - minValue > 0.02f);
    std::printf("A2 200 px: min %.4f max %.4f\n", minValue, maxValue);
  }

  // --- 4. La forma sigue a la senal (escalon de amplitud) -----------------
  {
    const int samples = static_cast<int>(kSampleRate * 4.0);
    std::vector<float> signal(static_cast<size_t>(samples), 0.0f);
    for (int i = 0; i < samples; ++i) {
      const double t = static_cast<double>(i) / kSampleRate;
      const double amplitude = (i < samples / 2) ? 0.08 : 0.6;
      signal[static_cast<size_t>(i)] = static_cast<float>(
          amplitude *
          std::sin(2.0 * 3.14159265358979323846 * 220.0 * t));
    }
    const auto values = build(signal.data(), samples, 0, samples, 400, 400.0f,
                              kSampleRate, 400.0f, true, 1.0f);
    CHECK(values.size() == 400);
    double quiet = 0.0, loud = 0.0;
    for (size_t i = 0; i < values.size(); ++i) {
      if (i < values.size() / 10)
        quiet += values[i];
      if (i + values.size() / 10 > values.size())
        loud += values[i];
    }
    quiet /= static_cast<double>(values.size() / 10);
    loud /= static_cast<double>(values.size() / 10);
    CHECK(loud > quiet * 2.0);
    std::printf("A2 escalon: izquierda %.4f derecha %.4f\n", quiet, loud);
  }

  // --- 5. Ganancia lineal (mismo criterio que el oraculo existente) -------
  {
    const int samples = static_cast<int>(kSampleRate * 1.0);
    const auto signal = makeSignal(samples);
    const auto unity = build(signal.data(), samples, 0, samples, kPoints,
                             kWidth, kSampleRate, kPps, true, 1.0f);
    const auto half = build(signal.data(), samples, 0, samples, kPoints, kWidth,
                            kSampleRate, kPps, true, 0.5f);
    for (size_t i = 0; i < unity.size(); ++i)
      CHECK(std::abs(half[i] - 0.5f * unity[i]) < 1e-4f);
  }

  // --- 6. La forma no cambia al muestrear la ventana ----------------------
  // Referencia exacta: mismo codigo con el tope de muestras por punto subido,
  // es decir stride 1 (la regla de ventana es la misma, no se reescribe aqui).
  {
    const int samples = static_cast<int>(kSampleRate * 3.0);
    const auto signal = makeSignal(samples);
    std::vector<float> spikeScratch;
    std::vector<float> production;
    std::vector<float> exact;
    buildInto(production, spikeScratch, signal.data(), samples, 0, samples,
              kPoints, kWidth, kSampleRate, kPps);
    buildInto(exact, spikeScratch, signal.data(), samples, 0, samples, kPoints,
              kWidth, kSampleRate, kPps, true, 1.0f, {}, 1 << 24);
    double maxDiff = 0.0, sumDiff = 0.0;
    for (size_t i = 0; i < production.size(); ++i) {
      const double diff = std::abs(
          static_cast<double>(production[i]) - static_cast<double>(exact[i]));
      maxDiff = std::max(maxDiff, diff);
      sumDiff += diff;
    }
    const double meanDiff = sumDiff / static_cast<double>(production.size());
    std::printf("A2 muestreo vs exacto: max |diff| %.5f, media %.6f\n",
                maxDiff, meanDiff);
    CHECK(maxDiff <= 0.02);
    CHECK(meanDiff <= 0.002);
  }

  std::printf("A2: WaveformEnvelopeCostTests en verde (sink=%.6f)\n", sink);
  return 0;
}
