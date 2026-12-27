#include "../Source/UI/PianoRoll/VisualWaveformEnvelope.h"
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

  std::cout << "Visual waveform tests passed\n";
  return 0;
}
