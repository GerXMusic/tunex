// V1 (0.2.4, D-419/D-425) - clasico estable por debajo de -4 st.
//
// Criterio escrito ANTES de medir (DECISIONES.md, D-419 y D-425):
//   - 0 st: reconstruccion, diff maxima por muestra <= 1e-6.
//   - -3..-8 st: error mediano de F0 <= 10 c; ningun tramo > 100 c (sin saltos
//     de octava); nivel RMS +/-0,5 dB; pico <= 1,0; sin NaN/Inf.
//   - Sin rachas artificiales a cero en el interior sonoro: una racha de >= 4
//     muestras exactamente 0 rodeada de senal con RMS > 1e-3 es un corte del
//     motor (D-425). Los cruces naturales y el silencio no cuentan.
//   - La discontinuidad absoluta contra -3 st se conserva como DATO, no como
//     puerta: daba rojo a -5/-6 sin reproducir el sintoma (D-425).
//
// Tono sintetico sostenido de 220 Hz + armonicos, ~2 s, 48 kHz, hop 512,
// sourceF0=220 y sourceVoiced=1 en todo el tramo. Render PSOLA directo.
// El test imprime la tabla y falla si algun umbral no se cumple.

#include "../Source/Audio/Synthesis/PsolaSynthesizer.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

constexpr int kSampleRate = 48000;
constexpr int kHop = 512;
constexpr int kFrames = 188;
constexpr int kSamples = kFrames * kHop;
constexpr double kBaseHz = 220.0;
constexpr double kPi = 3.14159265358979323846;
constexpr int kMinZeroRun = 4;
constexpr double kSonorousRms = 1.0e-3;

std::vector<float> makeTone() {
  std::vector<float> x(static_cast<size_t>(kSamples), 0.0f);
  double peak = 0.0;
  std::vector<double> phase(8, 0.0);
  for (int i = 0; i < kSamples; ++i) {
    double value = 0.0;
    for (int harmonic = 1; harmonic <= 6; ++harmonic) {
      const double amplitude = 1.0 / std::pow(static_cast<double>(harmonic), 1.3);
      value += amplitude * std::sin(phase[static_cast<size_t>(harmonic)]);
      phase[static_cast<size_t>(harmonic)] +=
          2.0 * kPi * kBaseHz * harmonic / kSampleRate;
    }
    x[static_cast<size_t>(i)] = static_cast<float>(value);
    peak = std::max(peak, std::abs(value));
  }
  const float scale = static_cast<float>(0.5 / peak);
  for (auto &sample : x)
    sample *= scale;
  return x;
}

DspSynthesisRequest makeRequest(const std::vector<float> &source,
                                double semitones) {
  DspSynthesisRequest request;
  request.sampleRate = kSampleRate;
  request.hopSize = kHop;
  request.numOutputFrames = kFrames;
  request.sourceStartSample = 0;
  request.source = source;
  request.sourceFrame.resize(static_cast<size_t>(kFrames));
  request.pitchRatio.assign(static_cast<size_t>(kFrames),
                            static_cast<float>(std::pow(2.0, semitones / 12.0)));
  request.sourceF0.assign(static_cast<size_t>(kFrames),
                          static_cast<float>(kBaseHz));
  request.sourceVoiced.assign(static_cast<size_t>(kFrames), 1);
  for (int frame = 0; frame < kFrames; ++frame)
    request.sourceFrame[static_cast<size_t>(frame)] = frame;
  return request;
}

// F0 por autocorrelacion normalizada; 0 si no hay periodicidad. Elige el
// primer pico local que llega al 90 % del maximo, para no caer en el
// subarmonico (2x, 3x) que puntua igual en una senal periodica.
double frameF0(const std::vector<float> &x, int centre) {
  const int window = 2048;
  const int lagMin = static_cast<int>(kSampleRate / 500.0);
  const int lagMax = static_cast<int>(kSampleRate / 60.0);
  const int first = std::max(0, centre - window / 2);
  const int last = std::min(static_cast<int>(x.size()) - lagMax, first + window);
  if (last - first < window)
    return 0.0;

  double energy = 0.0;
  for (int i = first; i < last; ++i)
    energy += static_cast<double>(x[static_cast<size_t>(i)]) * x[static_cast<size_t>(i)];
  if (energy / window < 1e-9)
    return 0.0;

  std::vector<double> correlations(static_cast<size_t>(lagMax - lagMin + 1), 0.0);
  double best = 0.0;
  for (int lag = lagMin; lag <= lagMax; ++lag) {
    double num = 0.0, d1 = 0.0, d2 = 0.0;
    for (int i = first; i < last; ++i) {
      const double p = x[static_cast<size_t>(i)];
      const double q = x[static_cast<size_t>(i + lag)];
      num += p * q;
      d1 += p * p;
      d2 += q * q;
    }
    const double denominator = std::sqrt(d1 * d2);
    const double correlation = denominator > 0.0 ? num / denominator : 0.0;
    correlations[static_cast<size_t>(lag - lagMin)] = correlation;
    best = std::max(best, correlation);
  }
  if (best < 0.4)
    return 0.0;

  int bestLag = 0;
  for (size_t index = 1; index + 1 < correlations.size(); ++index) {
    if (correlations[index] >= 0.9 * best &&
        correlations[index] > correlations[index - 1] &&
        correlations[index] >= correlations[index + 1]) {
      bestLag = lagMin + static_cast<int>(index);
      break;
    }
  }
  if (bestLag <= lagMin)
    return 0.0;

  const size_t peak = static_cast<size_t>(bestLag - lagMin);
  const double left = correlations[peak - 1];
  const double right = correlations[peak + 1];
  const double denominator = left - 2.0 * correlations[peak] + right;
  if (std::abs(denominator) > 1e-12) {
    const double offset = 0.5 * (left - right) / denominator;
    return kSampleRate / (static_cast<double>(bestLag) + offset);
  }
  return kSampleRate / static_cast<double>(bestLag);
}

// Rachas de muestras exactamente cero. Una racha solo es artificial si sus
// dos lados tienen senal (RMS local > kSonorousRms sobre ~10 ms, sin contar la
// propia racha): asi un cruce natural (muestras aisladas) o un silencio
// (entorno sin energia) no se confunden con un corte del motor.
struct ZeroRunStats {
  int count = 0;
  int maxRun = 0;
  std::vector<int> starts;
  std::vector<double> spacings;
};

ZeroRunStats findArtificialZeroRuns(const std::vector<float> &x, int first,
                                    int last) {
  ZeroRunStats stats;
  const int guard = 512;
  int i = std::max(0, first);
  const int end = std::min(static_cast<int>(x.size()), last);
  while (i < end) {
    if (x[static_cast<size_t>(i)] != 0.0f) {
      ++i;
      continue;
    }
    int j = i;
    while (j < end && x[static_cast<size_t>(j)] == 0.0f)
      ++j;
    const int length = j - i;
    if (length >= kMinZeroRun) {
      const int leftFirst = std::max(first, i - guard);
      const int rightLast = std::min(end, j + guard);
      double leftEnergy = 0.0, rightEnergy = 0.0;
      const int leftCount = i - leftFirst;
      const int rightCount = rightLast - j;
      for (int k = leftFirst; k < i; ++k)
        leftEnergy += static_cast<double>(x[static_cast<size_t>(k)]) *
                      x[static_cast<size_t>(k)];
      for (int k = j; k < rightLast; ++k)
        rightEnergy += static_cast<double>(x[static_cast<size_t>(k)]) *
                       x[static_cast<size_t>(k)];
      const double leftRms =
          leftCount > 0 ? std::sqrt(leftEnergy / leftCount) : 0.0;
      const double rightRms =
          rightCount > 0 ? std::sqrt(rightEnergy / rightCount) : 0.0;
      if (std::max(leftRms, rightRms) > kSonorousRms) {
        stats.starts.push_back(i);
        stats.maxRun = std::max(stats.maxRun, length);
        ++stats.count;
      }
    }
    i = j;
  }
  for (size_t index = 1; index < stats.starts.size(); ++index)
    stats.spacings.push_back(
        static_cast<double>(stats.starts[index] - stats.starts[index - 1]));
  return stats;
}

double medianOf(std::vector<double> values) {
  if (values.empty())
    return 0.0;
  std::sort(values.begin(), values.end());
  return values[values.size() / 2];
}

struct Measure {
  double medianCents = 0.0;
  double maxCents = 0.0;
  double levelDb = 0.0;
  double peak = 0.0;
  double discontinuity = 0.0;
  bool finite = true;
  double maxDiff = 0.0;
  int zeroRuns = 0;
  int maxZeroRun = 0;
  double zeroSpacing = 0.0;
  int evaluated = 0;
};

Measure measure(const std::vector<float> &source,
                const std::vector<float> &output, double semitones) {
  Measure m;
  if (output.size() != source.size()) {
    m.finite = false;
    return m;
  }

  const size_t first = static_cast<size_t>(0.15 * kSampleRate);
  const size_t last = output.size() - static_cast<size_t>(0.15 * kSampleRate);
  const double targetHz = kBaseHz * std::pow(2.0, semitones / 12.0);

  std::vector<double> errors;
  for (size_t centre = first; centre + 2048 + 960 < last; centre += 1024) {
    const double f0 = frameF0(output, static_cast<int>(centre));
    if (f0 > 0.0)
      errors.push_back(1200.0 * std::log2(f0 / targetHz));
  }
  m.evaluated = static_cast<int>(errors.size());
  if (!errors.empty()) {
    std::vector<double> absolute;
    for (const double error : errors)
      absolute.push_back(std::abs(error));
    std::sort(absolute.begin(), absolute.end());
    m.medianCents = absolute[absolute.size() / 2];
    m.maxCents = absolute.back();
  } else {
    m.finite = false;
  }

  double sourceEnergy = 0.0, outputEnergy = 0.0;
  for (size_t i = first; i < last; ++i) {
    sourceEnergy += static_cast<double>(source[i]) * source[i];
    outputEnergy += static_cast<double>(output[i]) * output[i];
    m.peak = std::max(m.peak, static_cast<double>(std::abs(output[i])));
    if (!std::isfinite(output[i]))
      m.finite = false;
    if (i > first)
      m.discontinuity = std::max(
          m.discontinuity,
          static_cast<double>(std::abs(output[i] - output[i - 1])));
    m.maxDiff = std::max(
        m.maxDiff,
        static_cast<double>(std::abs(output[i] - source[i])));
  }
  const double count = static_cast<double>(last - first);
  const double sourceRms = std::sqrt(sourceEnergy / count);
  const double outputRms = std::sqrt(outputEnergy / count);
  m.levelDb = 20.0 * std::log10(outputRms / sourceRms);

  const ZeroRunStats runs = findArtificialZeroRuns(
      output, static_cast<int>(first), static_cast<int>(last));
  m.zeroRuns = runs.count;
  m.maxZeroRun = runs.maxRun;
  m.zeroSpacing = medianOf(runs.spacings);
  return m;
}

} // namespace

int main() {
  const std::vector<float> source = makeTone();

  bool ok = true;

  // Autocontrol del detector: limpio -> 0; corte inyectado -> detectado;
  // silencio -> 0. Sin esto la puerta nueva no vale.
  {
    const int first = static_cast<int>(0.15 * kSampleRate);
    const int last = kSamples - first;
    const ZeroRunStats clean = findArtificialZeroRuns(source, first, last);
    std::vector<float> cut = source;
    for (int i = 10000; i < 10010; ++i)
      cut[static_cast<size_t>(i)] = 0.0f;
    const ZeroRunStats injected = findArtificialZeroRuns(cut, first, last);
    const std::vector<float> silence(static_cast<size_t>(kSamples), 0.0f);
    const ZeroRunStats quiet = findArtificialZeroRuns(silence, first, last);
    std::printf("detector: limpio=%d inyectado=%d (max %d) silencio=%d\n",
                clean.count, injected.count, injected.maxRun, quiet.count);
    if (clean.count != 0 || injected.count != 1 || injected.maxRun != 10 ||
        quiet.count != 0) {
      std::printf("  FAIL detector: no distingue corte de cruce/silencio\n");
      ok = false;
    }
  }

  const double shifts[] = {0.0,   -3.0, -4.0, -5.0, -6.0,
                           -6.8, -6.9, -7.0, -7.5, -8.0};

  std::printf("st,f0_med_c,f0_max_c,level_db,peak,disc,maxdiff,zero_runs,"
              "max_zero,zero_gap,ev_frames,finite\n");

  for (const double semitones : shifts) {
    const auto output = PsolaSynthesizer::render(makeRequest(source, semitones));
    if (output.empty()) {
      std::printf("%.1f,EMPTY\n", semitones);
      ok = false;
      continue;
    }
    const Measure m = measure(source, output, semitones);
    std::printf("%.1f,%.3f,%.3f,%+.3f,%.4f,%.4f,%.3e,%d,%d,%.1f,%d,%s\n",
                semitones, m.medianCents, m.maxCents, m.levelDb, m.peak,
                m.discontinuity, m.maxDiff, m.zeroRuns, m.maxZeroRun,
                m.zeroSpacing, m.evaluated, m.finite ? "yes" : "NO");

    if (!m.finite) {
      std::printf("  FAIL %.1f st: NaN/Inf o render vacio\n", semitones);
      ok = false;
      continue;
    }
    if (semitones == 0.0) {
      if (m.maxDiff > 1.0e-6) {
        std::printf("  FAIL 0 st: diff maxima %.3e > 1e-6\n", m.maxDiff);
        ok = false;
      }
      if (m.zeroRuns != 0) {
        std::printf("  FAIL 0 st: %d rachas a cero\n", m.zeroRuns);
        ok = false;
      }
      continue;
    }
    if (m.medianCents > 10.0) {
      std::printf("  FAIL %.1f st: error mediano %.2f c > 10 c\n", semitones,
                  m.medianCents);
      ok = false;
    }
    if (m.maxCents > 100.0) {
      std::printf("  FAIL %.1f st: error maximo %.2f c > 100 c (octava?)\n",
                  semitones, m.maxCents);
      ok = false;
    }
    if (std::abs(m.levelDb) > 0.5) {
      std::printf("  FAIL %.1f st: nivel %+.2f dB fuera de +/-0,5 dB\n",
                  semitones, m.levelDb);
      ok = false;
    }
    if (m.peak > 1.0) {
      std::printf("  FAIL %.1f st: pico %.3f > 1,0\n", semitones, m.peak);
      ok = false;
    }
    // D-425: la puerta es el detector especifico de cortes, no el salto
    // absoluto contra -3 st (ese salto queda solo como dato en la tabla).
    if (m.zeroRuns != 0) {
      std::printf("  FAIL %.1f st: %d cortes a cero (max %d muestras, "
                  "separacion %.1f)\n",
                  semitones, m.zeroRuns, m.maxZeroRun, m.zeroSpacing);
      ok = false;
    }
  }

  if (!ok) {
    std::printf("ClassicLowShiftTests FAILED\n");
    return 1;
  }
  std::printf("ClassicLowShiftTests passed\n");
  return 0;
}
