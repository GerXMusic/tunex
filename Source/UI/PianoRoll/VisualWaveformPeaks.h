#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

// D-452 (0.4.7): faithful note waveform. Each point is the minimum and maximum
// of the real samples it covers (like a DAW waveform), with one global visual
// gain. There is no per-note RMS envelope, no normalisation, no silence gate
// and no sibilant style: the shape is the audio.
namespace VisualWaveformPeaks
{
struct Peaks
{
  std::vector<float> minima;
  std::vector<float> maxima;
};

inline Peaks build(const float *samples, int totalSamples, int startSample,
                   int endSample, int pointCount, float gain = 1.0f)
{
  Peaks peaks;
  const int count = std::max(0, pointCount);
  peaks.minima.assign(static_cast<size_t>(count), 0.0f);
  peaks.maxima.assign(static_cast<size_t>(count), 0.0f);
  if (!samples || totalSamples <= 0 || count <= 0 || endSample <= startSample)
    return peaks;

  startSample = std::max(0, std::min(startSample, totalSamples - 1));
  endSample = std::max(startSample + 1, std::min(endSample, totalSamples));

  const double samplesPerPoint =
      static_cast<double>(endSample - startSample) / static_cast<double>(count);
  for (int point = 0; point < count; ++point)
  {
    const int first = std::max(
        startSample,
        static_cast<int>(std::floor(startSample + point * samplesPerPoint)));
    int last = std::min(
        endSample - 1,
        static_cast<int>(std::ceil(startSample + (point + 1) * samplesPerPoint)) -
            1);
    if (last < first)
      last = first;

    float minimum = samples[first] * gain;
    float maximum = minimum;
    for (int sample = first + 1; sample <= last; ++sample)
    {
      const float value = samples[sample] * gain;
      minimum = std::min(minimum, value);
      maximum = std::max(maximum, value);
    }
    peaks.minima[static_cast<size_t>(point)] =
        std::max(-1.0f, std::min(1.0f, minimum));
    peaks.maxima[static_cast<size_t>(point)] =
        std::max(-1.0f, std::min(1.0f, maximum));
  }
  return peaks;
}
} // namespace VisualWaveformPeaks
