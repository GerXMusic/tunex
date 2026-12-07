#include "../Source/UI/PianoRoll/VisualWaveformEnvelope.h"
#include "../Source/UI/PianoRoll/VisualWaveformPeaks.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <vector>

namespace
{
constexpr double kSampleRate = 48000.0;

std::vector<float> tone(int samples, double hz, float amplitude)
{
  std::vector<float> values(static_cast<size_t>(samples), 0.0f);
  for (int i = 0; i < samples; ++i)
    values[static_cast<size_t>(i)] =
        amplitude * static_cast<float>(
                       std::sin(2.0 * 3.14159265358979323846 * hz *
                                static_cast<double>(i) / kSampleRate));
  return values;
}
} // namespace

int main()
{
  using namespace VisualWaveformEnvelope;

  // --- Background waveform envelope (unchanged) ----------------------------
  std::vector<float> samples(48000, 0.1f);
  const auto envelope = [&](float gain, const std::vector<GainRegion> &regions = {})
  {
    return build(samples.data(), static_cast<int>(samples.size()), 0, 48000, 1000,
                 1000.0f, 48000.0, 1000.0f, true, gain, regions);
  };
  const auto unity = envelope(1.0f);
  const auto louder = envelope(2.0f);
  const auto quieter = envelope(0.5f);
  const auto muted = envelope(0.0f);
  for (size_t i = 0; i < unity.size(); ++i)
  {
    CHECK(std::abs(louder[i] - 2.0f * unity[i]) < 1e-5f);
    CHECK(std::abs(quieter[i] - 0.5f * unity[i]) < 1e-5f);
    CHECK(muted[i] == 0.0f);
  }
  const auto regional = envelope(1.0f, {{12000, 24000, 2.0f}});
  CHECK(std::abs(regional[375] - louder[375]) < 1e-5f);
  CHECK(std::abs(regional[100] - unity[100]) < 1e-5f);
  CHECK(std::abs(regional[800] - unity[800]) < 1e-5f);
  std::fill(samples.begin(), samples.end(), 1.0f);
  const auto reduced = envelope(0.1f);
  CHECK(std::abs(reduced[500] - 0.175f) < 1e-5f);

  // --- D-458: the silhouette may exceed its row at high «Altura de onda» ----
  // 0.4.12 capped the envelope at 1.0, so 400 % drew exactly the same as
  // 100 % on a loud note and the wave could never spill into the next rows.
  {
    std::vector<float> loud = tone(48000, 220.0, 0.5f);
    const auto atUnity = build(loud.data(), 48000, 0, 48000, 1000, 1000.0f,
                               48000.0, 1000.0f, true, 1.0f);
    const auto atFour = build(loud.data(), 48000, 0, 48000, 1000, 1000.0f,
                              48000.0, 1000.0f, true, 4.0f);
    const float peakUnity = peakOf(atUnity);
    const float peakFour = peakOf(atFour);
    std::printf("onda: pico 100%% %.4f | pico 400%% %.4f (sin tope)\n",
                peakUnity, peakFour);
    CHECK(peakUnity > 0.6f);
    CHECK(peakUnity < 1.0f);
    CHECK(std::abs(peakFour - 4.0f * peakUnity) < 1e-4f);
    CHECK(peakFour > 1.0f);
  }

  // --- D-452: faithful sample peaks, one gain, no normalisation ------------
  {
    const int total = 48000;
    const auto waveform = tone(total, 10.0, 0.5f);
    const auto peaks = VisualWaveformPeaks::build(waveform.data(), total, 0,
                                                  total, 1000, 1.0f);
    CHECK(peaks.maxima.size() == 1000);
    const float top = *std::max_element(peaks.maxima.begin(), peaks.maxima.end());
    const float bottom =
        *std::min_element(peaks.minima.begin(), peaks.minima.end());
    CHECK(std::abs(top - 0.5f) < 0.02f);
    CHECK(std::abs(bottom + 0.5f) < 0.02f);

    // The visual gain scales the real samples; it never renormalises a note.
    const auto half = VisualWaveformPeaks::build(waveform.data(), total, 0,
                                                 total, 1000, 0.5f);
    CHECK(std::abs(*std::max_element(half.maxima.begin(), half.maxima.end()) -
                   0.25f) < 0.01f);

    // A quiet tail stays quiet: 0.02 against a 0.4 body is 5 % of the height.
    auto tail = tone(total / 2, 10.0, 0.4f);
    const auto quiet = tone(total / 2, 10.0, 0.02f);
    tail.insert(tail.end(), quiet.begin(), quiet.end());
    const auto withTail = VisualWaveformPeaks::build(tail.data(), total, 0,
                                                     total, 1000, 1.0f);
    const float body = *std::max_element(withTail.maxima.begin(),
                                         withTail.maxima.begin() + 400);
    const float end = *std::max_element(withTail.maxima.begin() + 600,
                                        withTail.maxima.end());
    CHECK(std::abs(body - 0.4f) < 0.02f);
    CHECK(end < 0.03f);
    CHECK(end < body * 0.1f);

    // Digital silence is a flat line.
    const std::vector<float> silent(static_cast<size_t>(total), 0.0f);
    const auto flat = VisualWaveformPeaks::build(silent.data(), total, 0,
                                                 total, 500, 1.0f);
    for (size_t i = 0; i < flat.maxima.size(); ++i)
    {
      CHECK(flat.maxima[i] == 0.0f);
      CHECK(flat.minima[i] == 0.0f);
    }
  }

  std::cout << "Visual waveform tests passed\n";
  return 0;
}
