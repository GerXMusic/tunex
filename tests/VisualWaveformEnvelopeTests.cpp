#include "../Source/UI/PianoRoll/VisualWaveformEnvelope.h"
#include "TestAssert.h"

#include <cmath>
#include <iostream>
#include <vector>

namespace
{
constexpr double kSampleRate = 44100.0;

std::vector<float> tone(int samples, double hz, float amplitude)
{
  std::vector<float> values(static_cast<size_t>(samples), 0.0f);
  for (int i = 0; i < samples; ++i)
    values[static_cast<size_t>(i)] =
        amplitude * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * hz *
                                               static_cast<double>(i) / kSampleRate));
  return values;
}

std::vector<float> silence(int samples)
{
  return std::vector<float>(static_cast<size_t>(samples), 0.0f);
}
} // namespace

int main()
{
  using namespace VisualWaveformEnvelope;

  // --- Existing behaviour (gain, regions, saturation) -----------------------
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

  // --- D-450: absolute and relative silence gate ---------------------------
  {
    std::vector<float> values{0.0f, 0.004f, 0.02f, 0.5f};
    applySilenceGate(values, kSilenceAbsoluteFloor, kSilenceRelativeFloor);
    CHECK(values[0] == 0.0f);
    CHECK(values[1] == 0.0f);
    CHECK(values[2] == 0.0f); // 0.02 < 0.20 * 0.5
    CHECK(values[3] == 0.5f);

    // Absolute floor alone: 0.02 survives a disabled relative gate.
    values = {0.0f, 0.004f, 0.02f, 0.5f};
    applySilenceGate(values, kSilenceAbsoluteFloor, 0.0f);
    CHECK(values[1] == 0.0f);
    CHECK(values[2] == 0.02f);
  }

  // --- D-450: a real low-energy tail is zero, the body is not -------------
  {
    const int total = 44100;
    auto tail = tone(total / 2, 220.0, 0.4f);
    const auto quiet = tone(total / 2, 220.0, 0.02f);
    tail.insert(tail.end(), quiet.begin(), quiet.end());

    const SilenceGate gate{kSilenceAbsoluteFloor, kSilenceRelativeFloor};
    const auto gated =
        build(tail.data(), total, 0, total, 500, 500.0f, kSampleRate, 500.0f,
              true, 1.0f, {}, gate);
    const auto control =
        build(tail.data(), total, 0, total, 500, 500.0f, kSampleRate, 500.0f);
    CHECK(control[470] > 0.01f); // the tail existed before the gate
    for (size_t i = 420; i < gated.size(); ++i)
      CHECK(gated[i] == 0.0f);
    CHECK(gated[250] > 0.2f); // the body survives
  }

  // --- D-450: digital silence stays at zero --------------------------------
  {
    const auto silent = silence(44100);
    const SilenceGate gate{kSilenceAbsoluteFloor, kSilenceRelativeFloor};
    const auto values = build(silent.data(), 44100, 0, 44100, 300, 300.0f,
                              kSampleRate, 300.0f, true, 1.0f, {}, gate);
    for (const float value : values)
      CHECK(value == 0.0f);
  }

  // --- D-450: a steady voiced note is untouched by the gate ----------------
  {
    const auto voiced = tone(44100, 220.0, 0.2f);
    const SilenceGate gate{kSilenceAbsoluteFloor, kSilenceRelativeFloor};
    const auto withGate =
        build(voiced.data(), 44100, 0, 44100, 400, 400.0f, kSampleRate, 400.0f,
              true, 1.0f, {}, gate);
    const auto withoutGate =
        build(voiced.data(), 44100, 0, 44100, 400, 400.0f, kSampleRate, 400.0f);
    for (size_t i = 0; i < withGate.size(); ++i)
      CHECK(std::abs(withGate[i] - withoutGate[i]) < 1e-6f);
  }

  // --- D-450: zero-crossing rate of the analysed window --------------------
  {
    std::vector<float> alternating(4410);
    for (size_t i = 0; i < alternating.size(); ++i)
      alternating[i] = (i % 2 == 0) ? 0.5f : -0.5f;
    std::vector<float> zcr;
    build(alternating.data(), static_cast<int>(alternating.size()), 0,
          static_cast<int>(alternating.size()), 40, 40.0f, kSampleRate, 40.0f,
          true, 1.0f, {}, {}, &zcr, nullptr);
    CHECK(!zcr.empty());
    CHECK(zcr[20] > 0.9f);

    const auto steady = silence(4410);
    zcr.clear();
    build(steady.data(), 4410, 0, 4410, 20, 20.0f, kSampleRate, 20.0f, true,
          1.0f, {}, {}, &zcr, nullptr);
    for (const float value : zcr)
      CHECK(value == 0.0f);
  }

  // --- D-450: sibilant classification and vertical-band geometry ----------
  {
    // Unvoiced, very high ZCR, quiet next to the vowel: still a sibilant.
    CHECK(classifyPoint(false, 0.376f, 0.043f, kSilenceAbsoluteFloor,
                        kSilenceRelativeFloor, 0.5f) == PointClass::Sibilant);
    // A low-ZCR tail is silence, not a sibilant.
    CHECK(classifyPoint(false, 0.014f, 0.007f, kSilenceAbsoluteFloor,
                        kSilenceRelativeFloor, 0.5f) == PointClass::Silent);
    // Voiced body: unchanged.
    CHECK(classifyPoint(true, 0.02f, 0.4f, kSilenceAbsoluteFloor,
                        kSilenceRelativeFloor, 0.5f) == PointClass::Normal);
    // Voiced but below the absolute floor: silence.
    CHECK(classifyPoint(true, 0.02f, 0.001f, kSilenceAbsoluteFloor,
                        kSilenceRelativeFloor, 0.5f) == PointClass::Silent);
    // Voiced sibilant-like ZCR keeps the normal envelope (the rule needs
    // voicedMask == false).
    CHECK(classifyPoint(true, 0.4f, 0.4f, kSilenceAbsoluteFloor,
                        kSilenceRelativeFloor, 0.5f) == PointClass::Normal);

    // D-451: the gate tapers into the zero run instead of cutting a wall.
    std::vector<float> shaped{0.5f, 0.5f, 0.5f, 0.0f, 0.0f, 0.0f, 0.5f,
                              0.5f, 0.5f};
    taperSilenceEdges(shaped, 2);
    CHECK(shaped[0] == 0.5f);
    CHECK(shaped[1] < 0.5f);
    CHECK(shaped[2] < shaped[1]);
    CHECK(shaped[3] == 0.0f);
    CHECK(shaped[6] < shaped[7]);
    CHECK(shaped[7] < shaped[8]);
    CHECK(shaped[8] == 0.5f);

    std::vector<float> allSilent(8, 0.0f);
    taperSilenceEdges(allSilent, 4);
    for (const float value : allSilent)
      CHECK(value == 0.0f);
  }

  std::cout << "Visual waveform envelope tests passed\n";
  return 0;
}
