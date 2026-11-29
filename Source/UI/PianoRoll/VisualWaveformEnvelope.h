#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

// A2 (D-411): envolvente de amplitud para dibujar la waveform DENTRO de cada
// nota. Hasta A2 se construia un prefijo de sumas de cuadrados del tamano de
// las muestras de la nota (+ la ventana), asi que el coste de pintar una nota
// dependia de su duracion: con la cancion entera en pantalla eran cientos de
// MB y ~120 ms por frame. Ahora cada punto mide una ventana muestreada con
// stride y un tope fijo de muestras, de modo que el coste depende de los
// pixeles (puntos) y no de la longitud de la nota. La forma no cambia: misma
// ventana, mismo factor 1,75, mismo rechazo de picos y mismo ataque/relajacion.
namespace VisualWaveformEnvelope
{
struct GainRegion
{
  int startSample;
  int endSample;
  float gain;
};

// Tope de muestras leidas por punto. 256 muestras por punto bastan para que el
// RMS de una ventana de 12 ms sea estable (la ventana minima ya tiene 576
// muestras a 48 kHz) y el coste de una nota queda acotado por sus pixeles.
inline constexpr int kMaxSamplesPerPoint = 256;

// Por debajo de este ancho la envolvente no se ve (la nota son 3-5 px): se
// pinta una barra plana con el nivel de la nota y se ahorra el resto.
inline constexpr float kFlatBarWidthPixels = 5.0f;

// RMS de [startSample, endSample) leyendo una de cada `stride` muestras. El
// sesgo es nulo para una senal estacionaria y despreciable para la ventana de
// 12 ms que se usa aqui; a cambio, el numero de lecturas no depende de la
// longitud de la ventana.
inline float sampledRms(const float *samples, int startSample, int endSample,
                        int stride, float gain,
                        const std::vector<GainRegion> &gainRegions)
{
  if (endSample <= startSample)
    return 0.0f;

  const int step = std::max(1, stride);
  double totalSquares = 0.0;
  int count = 0;
  if (gainRegions.empty())
  {
    for (int sample = startSample; sample < endSample; sample += step)
    {
      const double value = static_cast<double>(samples[sample]) * gain;
      totalSquares += value * value;
      ++count;
    }
  }
  else
  {
    for (int sample = startSample; sample < endSample; sample += step)
    {
      double value = static_cast<double>(samples[sample]) * gain;
      for (const auto &region : gainRegions)
        if (sample >= region.startSample && sample < region.endSample)
          value *= region.gain;
      totalSquares += value * value;
      ++count;
    }
  }

  if (count == 0)
    return 0.0f;

  return static_cast<float>(std::sqrt(totalSquares / count));
}

// Buffers de trabajo reutilizados por el llamador (por pase de pintura) para no
// asignar dos vectores por nota y por frame.

// Version que no asigna: deja el resultado en `values` (conserva su capacidad)
// y usa `scratch` para el filtro de picos.
inline void rejectSinglePointSpikes(std::vector<float> &values,
                                    std::vector<float> &scratch)
{
  if (values.size() < 5)
    return;

  scratch.assign(values.begin(), values.end());
  for (size_t i = 2; i + 2 < values.size(); ++i)
  {
    float window[5] = {values[i - 2], values[i - 1], values[i],
                       values[i + 1], values[i + 2]};
    std::sort(std::begin(window), std::end(window));
    scratch[i] = window[2];
  }

  values.swap(scratch);
}

inline void rejectSinglePointSpikes(std::vector<float> &values)
{
  std::vector<float> scratch;
  rejectSinglePointSpikes(values, scratch);
}

inline void smoothAttackRelease(std::vector<float> &values)
{
  if (values.size() < 2)
    return;

  constexpr float attack = 0.7f;
  constexpr float release = 0.32f;

  float envelope = values.front();
  for (auto &value : values)
  {
    const float coefficient = value > envelope ? attack : release;
    envelope += (value - envelope) * coefficient;
    value = envelope;
  }

  envelope = values.back();
  for (auto it = values.rbegin(); it != values.rend(); ++it)
  {
    const float coefficient = *it > envelope ? attack : release;
    envelope += (*it - envelope) * coefficient;
    *it = (*it + envelope) * 0.5f;
  }
}

// Envolvente completa. `values` se reutiliza entre notas y frames; solo crece
// hasta el numero de puntos del caso peor. `maxSamplesPerPoint` es el tope de
// lecturas por punto (el valor de produccion es kMaxSamplesPerPoint); los tests
// lo suben para obtener la referencia exacta sin escribir otra regla de ventana.
inline void buildInto(std::vector<float> &values,
                      std::vector<float> &spikeScratch, const float *samples,
                      int totalSamples, int startSample, int endSample,
                      int pointCount, float displayWidthPixels,
                      double sampleRate, float pixelsPerSecond,
                      bool adaptWindowToPixels = true, float gain = 1.0f,
                      const std::vector<GainRegion> &gainRegions = {},
                      int maxSamplesPerPoint = kMaxSamplesPerPoint)
{
  values.assign(static_cast<size_t>(std::max(0, pointCount)), 0.0f);
  if (!samples || totalSamples <= 0 || pointCount <= 0 ||
      endSample <= startSample || displayWidthPixels <= 0.0f ||
      sampleRate <= 0.0 || pixelsPerSecond <= 0.0f)
    return;

  startSample = std::max(0, std::min(startSample, totalSamples - 1));
  endSample = std::max(startSample + 1, std::min(endSample, totalSamples));

  // Barra plana: a 5 px o menos la forma no se distingue. Un unico nivel, el de
  // la nota (su RMS muestreado con el mismo tope), y se ahorra el resto.
  if (displayWidthPixels < kFlatBarWidthPixels)
  {
    const int stride = std::max(
        1, (endSample - startSample) / std::max(1, maxSamplesPerPoint));
    const float level = std::min(
        1.0f, sampledRms(samples, startSample, endSample, stride, gain,
                         gainRegions) *
                  1.75f);
    std::fill(values.begin(), values.end(), level);
    return;
  }

  const double samplesPerPixel =
      static_cast<double>(endSample - startSample) / displayWidthPixels;
  const int windowSamples = std::max(
      1, static_cast<int>(std::round(
             adaptWindowToPixels
                 ? std::max(sampleRate * 0.012, samplesPerPixel * 10.0)
                 : sampleRate * 0.012)));
  const int halfWindowSamples = windowSamples / 2;
  const int prefixStartSample = std::max(0, startSample - halfWindowSamples - 1);
  const int prefixEndSample = std::min(totalSamples, endSample + halfWindowSamples + 1);
  const int stride = std::max(1, windowSamples / std::max(1, maxSamplesPerPoint));

  const float denominator = static_cast<float>(std::max(1, pointCount - 1));
  for (int point = 0; point < pointCount; ++point)
  {
    const double samplePosition =
        startSample +
        (static_cast<double>(point) / denominator) * (endSample - startSample);
    const int centerSample = static_cast<int>(std::round(samplePosition));
    const int windowStart =
        std::max(prefixStartSample, centerSample - halfWindowSamples);
    const int windowEnd =
        std::min(prefixEndSample, centerSample + halfWindowSamples + 1);

    values[static_cast<size_t>(point)] =
        std::min(1.0f, sampledRms(samples, windowStart, windowEnd, stride, gain,
                                  gainRegions) *
                           1.75f);
  }

  rejectSinglePointSpikes(values, spikeScratch);
  smoothAttackRelease(values);
}

// Version comodidad (asigna su propio vector). Los tests y el codigo que no
// pinta en bucle pueden seguir usandola.
inline std::vector<float> build(const float *samples, int totalSamples,
                                int startSample, int endSample, int pointCount,
                                float displayWidthPixels, double sampleRate,
                                float pixelsPerSecond,
                                bool adaptWindowToPixels = true,
                                float gain = 1.0f,
                                const std::vector<GainRegion> &gainRegions = {})
{
  std::vector<float> values;
  std::vector<float> spikeScratch;
  buildInto(values, spikeScratch, samples, totalSamples, startSample,
            endSample, pointCount, displayWidthPixels, sampleRate,
            pixelsPerSecond, adaptWindowToPixels, gain, gainRegions);
  return values;
}
} // namespace VisualWaveformEnvelope
