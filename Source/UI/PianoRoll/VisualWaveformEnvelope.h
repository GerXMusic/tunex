#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace VisualWaveformEnvelope
{
struct GainRegion
{
  int startSample;
  int endSample;
  float gain;
};

// D-450 (0.4.5). Drawing-only rules for the note waveform: level gating and the
// sibilant style. They are pure so the tests can measure them without a
// Graphics context.
struct SilenceGate
{
  float absoluteFloor = 0.0f; // envelope units (RMS * 1.75), <= 0 disables
  float relativeFloor = 0.0f; // fraction of the note peak, <= 0 disables
  int taperPoints = 0;        // short linear ramp at each silence edge
  bool isActive() const
  {
    return absoluteFloor > 0.0f || relativeFloor > 0.0f;
  }
};

constexpr float kSilenceAbsoluteFloor = 0.005f;
constexpr float kSilenceRelativeFloor = 0.20f;
// The gate must not end in a vertical wall: the last non-zero points before a
// silent run (and the first ones after it) get a short linear ramp.
constexpr int kSilenceTaperPoints = 6;
constexpr float kSibilantZcrThreshold = 0.18f;
// D-454: no separate sibilant height. The strokes use the same envelope and
// the same global scale as the note body; only the drawing style changes.
// Short fade of the normal body where it meets a sibilant run, so the style
// change has no vertical wall.
constexpr int kSibilantBoundaryTaperPoints = 5;

enum class PointClass
{
  Normal,
  Silent,
  Sibilant
};

inline float peakOf(const std::vector<float> &values)
{
  if (values.empty())
    return 0.0f;
  return *std::max_element(values.begin(), values.end());
}

inline float silenceThreshold(float absoluteFloor, float relativeFloor,
                              float peak)
{
  return std::max(absoluteFloor, relativeFloor * peak);
}

// Ramps the edges that touch a zeroed run, so the silence gate never leaves a
// vertical wall. Purely a drawing aid: it multiplies the neighbouring points by
// k/(taperPoints+1), approaching zero at the gap.
inline void taperSilenceEdges(std::vector<float> &values, int taperPoints)
{
  if (taperPoints <= 0 || values.size() < 3)
    return;

  const int count = static_cast<int>(values.size());
  int index = 0;
  while (index < count)
  {
    if (values[static_cast<size_t>(index)] != 0.0f)
    {
      ++index;
      continue;
    }

    const int zeroStart = index;
    while (index < count && values[static_cast<size_t>(index)] == 0.0f)
      ++index;
    const int zeroEnd = index - 1;

    for (int step = 1; step <= taperPoints; ++step)
    {
      const float factor = static_cast<float>(step) /
                           static_cast<float>(taperPoints + 1);
      const int before = zeroStart - step;
      const int after = zeroEnd + step;
      if (before >= 0 && values[static_cast<size_t>(before)] != 0.0f)
        values[static_cast<size_t>(before)] *= factor;
      if (after < count && values[static_cast<size_t>(after)] != 0.0f)
        values[static_cast<size_t>(after)] *= factor;
    }
  }
}

// Zeroes every point below the gate. Applied before and after the attack/
// release smoothing, and again after per-note normalisation, so a release tail
// can never be lifted back over the floor.
inline void applySilenceGate(std::vector<float> &values, float absoluteFloor,
                             float relativeFloor, int taperPoints = 0)
{
  if (values.empty() || (absoluteFloor <= 0.0f && relativeFloor <= 0.0f))
    return;

  const float threshold =
      silenceThreshold(absoluteFloor, relativeFloor, peakOf(values));
  if (threshold <= 0.0f)
    return;

  for (auto &value : values)
    if (value < threshold)
      value = 0.0f;

  taperSilenceEdges(values, taperPoints);
}

// D-456: a sibilant run is extended a few points into its normal neighbours
// (never into digital silence), so the hatch covers the whole sibilant and not
// only the strongest ZCR frames.
inline void dilateSibilantClasses(std::vector<PointClass> &classes,
                                  int points)
{
  if (points <= 0 || classes.empty())
    return;

  const std::vector<PointClass> source = classes;
  for (size_t i = 0; i < source.size(); ++i)
  {
    if (source[i] != PointClass::Sibilant)
      continue;
    for (int d = 1; d <= points; ++d)
    {
      const int left = static_cast<int>(i) - d;
      const int right = static_cast<int>(i) + d;
      if (left >= 0 && source[static_cast<size_t>(left)] == PointClass::Normal)
        classes[static_cast<size_t>(left)] = PointClass::Sibilant;
      if (right < static_cast<int>(source.size()) &&
          source[static_cast<size_t>(right)] == PointClass::Normal)
        classes[static_cast<size_t>(right)] = PointClass::Sibilant;
    }
  }
}

// A sibilant is unvoiced high-frequency noise: the detector did not find F0
// and the window crosses zero often. It overrides the relative floor (an "s"
// inside a loud note is quiet next to the vowel) but never the absolute one.
// Everything else below the floor is silence for the drawing.
inline PointClass classifyPoint(bool voiced, float zeroCrossingRate,
                                float amplitude, float absoluteFloor,
                                float relativeFloor, float notePeak)
{
  if (amplitude <= 0.0f)
    return PointClass::Silent;
  if (!voiced && zeroCrossingRate >= kSibilantZcrThreshold &&
      amplitude >= absoluteFloor)
    return PointClass::Sibilant;

  return amplitude < silenceThreshold(absoluteFloor, relativeFloor, notePeak)
             ? PointClass::Silent
             : PointClass::Normal;
}

inline float calculateRms(const std::vector<double> &sumSquares,
                          int prefixStartSample, int startSample,
                          int endSample)
{
  const int localStart = startSample - prefixStartSample;
  const int localEnd = endSample - prefixStartSample;
  const double totalSquares =
      sumSquares[static_cast<size_t>(localEnd)] -
      sumSquares[static_cast<size_t>(localStart)];
  const int sampleCount = std::max(1, endSample - startSample);

  return static_cast<float>(std::sqrt(totalSquares / sampleCount));
}

inline void rejectSinglePointSpikes(std::vector<float> &values)
{
  if (values.size() < 5)
    return;

  std::vector<float> filtered(values);
  for (size_t i = 2; i + 2 < values.size(); ++i)
  {
    float window[5] = {values[i - 2], values[i - 1], values[i],
                       values[i + 1], values[i + 2]};
    std::sort(std::begin(window), std::end(window));
    filtered[i] = window[2];
  }

  values.swap(filtered);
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

inline std::vector<float> build(const float *samples, int totalSamples,
                                int startSample, int endSample, int pointCount,
                                float displayWidthPixels, double sampleRate,
                                float pixelsPerSecond,
                                bool adaptWindowToPixels = true,
                                float gain = 1.0f,
                                const std::vector<GainRegion>& gainRegions = {},
                                SilenceGate gate = {},
                                std::vector<float>* zeroCrossingsOut = nullptr,
                                std::vector<float>* rawEnvelopeOut = nullptr)
{
  std::vector<float> values(static_cast<size_t>(std::max(0, pointCount)), 0.0f);
  if (rawEnvelopeOut != nullptr)
    rawEnvelopeOut->assign(values.size(), 0.0f);
  if (zeroCrossingsOut != nullptr)
    zeroCrossingsOut->assign(values.size(), 0.0f);
  if (!samples || totalSamples <= 0 || pointCount <= 0 || endSample <= startSample ||
      displayWidthPixels <= 0.0f || sampleRate <= 0.0 || pixelsPerSecond <= 0.0f)
    return values;

  startSample = std::max(0, std::min(startSample, totalSamples - 1));
  endSample = std::max(startSample + 1, std::min(endSample, totalSamples));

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

  std::vector<double> sumSquares(
      static_cast<size_t>(prefixEndSample - prefixStartSample + 1), 0.0);
  std::vector<int> signChanges;
  if (zeroCrossingsOut != nullptr)
  {
    signChanges.assign(static_cast<size_t>(prefixEndSample -
                                           prefixStartSample + 1),
                       0);
    zeroCrossingsOut->assign(static_cast<size_t>(pointCount), 0.0f);
  }
  for (int sample = prefixStartSample; sample < prefixEndSample; ++sample)
  {
    double value = static_cast<double>(samples[sample]) * gain;
    for (const auto& region : gainRegions)
      if (sample >= region.startSample && sample < region.endSample)
        value *= region.gain;
    const auto localIndex = static_cast<size_t>(sample - prefixStartSample + 1);
    sumSquares[localIndex] = sumSquares[localIndex - 1] + value * value;
    if (!signChanges.empty())
    {
      int changes = signChanges[localIndex - 1];
      if (sample > prefixStartSample &&
          std::signbit(samples[sample - 1]) != std::signbit(samples[sample]))
        ++changes;
      signChanges[localIndex] = changes;
    }
  }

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
        std::min(1.0f, calculateRms(sumSquares, prefixStartSample, windowStart,
                                    windowEnd) *
                           1.75f);
    if (zeroCrossingsOut != nullptr)
    {
      const int localStart = windowStart - prefixStartSample;
      const int localEnd = windowEnd - prefixStartSample;
      const int changes =
          signChanges[static_cast<size_t>(localEnd)] -
          signChanges[static_cast<size_t>(localStart)];
      const int comparisons = std::max(1, windowEnd - windowStart - 1);
      (*zeroCrossingsOut)[static_cast<size_t>(point)] =
          static_cast<float>(changes) / static_cast<float>(comparisons);
    }
  }

  if (rawEnvelopeOut != nullptr)
    *rawEnvelopeOut = values;

  if (gate.isActive())
    applySilenceGate(values, gate.absoluteFloor, gate.relativeFloor);

  rejectSinglePointSpikes(values);
  smoothAttackRelease(values);

  // The taper goes only on the last gate: applying it before and after the
  // smoothing (and again after normalisation) would compound the ramp into
  // another hard step.
  if (gate.isActive())
    applySilenceGate(values, gate.absoluteFloor, gate.relativeFloor,
                     gate.taperPoints);

  return values;
}
} // namespace VisualWaveformEnvelope
