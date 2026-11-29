// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V4 (D-404): the ARA editor preview, render half.
//
// Before V4 the render callback rendered the preview itself: it allocated a
// buffer, read the host audio source through an ARA reader, resampled with a
// per-block interpolator and built a second input buffer. The preparation now
// runs on the model thread and publishes an immutable payload; the callback
// only adopts it and copies numSamples. These checks pin that contract without
// linking the plug-in:
//   - the render half performs zero heap allocations;
//   - a freshly published preview costs the same as a preview already playing
//     (the first block is not the expensive one any more);
//   - a preview plays once, sample for sample, with no duplicated audio;
//   - a generation without a publication stays silent;
//   - a new generation restarts the cursor.
#include "../Source/Plugin/Ara/AraPreviewPlayer.h"
#include "TestAssert.h"
#include "V1Probes.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

std::shared_ptr<juce::AudioBuffer<float>> makeRamp(int channels, int samples,
                                                    float scale = 1.0f) {
  auto buffer = std::make_shared<juce::AudioBuffer<float>>(channels, samples);
  for (int ch = 0; ch < channels; ++ch)
    for (int i = 0; i < samples; ++i)
      buffer->setSample(ch, i, scale * static_cast<float>(i % 1000) / 1000.0f);
  return buffer;
}

void renderIsAllocationFree() {
  ara_preview::Player player;
  player.publish(1, makeRamp(2, 8192));

  juce::AudioBuffer<float> block(2, 64);
  CHECK(player.tryAdopt(1));
  CHECK(player.render(block)); // warm: buffers and shared_ptr settled

  const auto before = v1probe::sampleHeap();
  for (int i = 0; i < 64; ++i)
    player.render(block);
  const auto after = v1probe::sampleHeap();
  const auto delta = v1probe::between(before, after);
  v1probe::printHeapDelta("V4 preview render 64 bloques", delta);
  if (delta.available)
    CHECK(delta.blocks == 0);

  // A new generation adopts without allocating either.
  player.publish(2, makeRamp(2, 8192, 0.5f));
  const auto adoptBefore = v1probe::sampleHeap();
  CHECK(player.tryAdopt(2));
  player.render(block);
  const auto adoptAfter = v1probe::sampleHeap();
  const auto adoptDelta = v1probe::between(adoptBefore, adoptAfter);
  v1probe::printHeapDelta("V4 preview nueva", adoptDelta);
  if (adoptDelta.available)
    CHECK(adoptDelta.blocks == 0);
}

void newPreviewCostsLikePreviewInProgress() {
  constexpr int kRuns = 400;
  constexpr int kSteadyBlocks = 64;

  // Measure both in one pass so machine load affects both equally.
  ara_preview::Player player;
  juce::AudioBuffer<float> block(2, 64);
  double firstMax = 0.0, firstTotal = 0.0;
  double steadyMax = 0.0, steadyTotal = 0.0;
  int steadyCount = 0;

  for (int run = 0; run < kRuns; ++run) {
    player.publish(static_cast<std::uint32_t>(run + 1), makeRamp(2, 4096));

    const double t0 = juce::Time::getMillisecondCounterHiRes();
    player.tryAdopt(static_cast<std::uint32_t>(run + 1));
    player.render(block);
    const double t1 = juce::Time::getMillisecondCounterHiRes();
    firstMax = std::max(firstMax, t1 - t0);
    firstTotal += t1 - t0;

    for (int i = 0; i < kSteadyBlocks; ++i) {
      const double s0 = juce::Time::getMillisecondCounterHiRes();
      player.tryAdopt(static_cast<std::uint32_t>(run + 1));
      player.render(block);
      const double s1 = juce::Time::getMillisecondCounterHiRes();
      steadyMax = std::max(steadyMax, s1 - s0);
      steadyTotal += s1 - s0;
      ++steadyCount;
    }
  }

  const double firstMean = firstTotal / kRuns;
  const double steadyMean = steadyTotal / steadyCount;
  std::printf("V4 preview coste: primer bloque max=%.4f ms media=%.4f ms; en "
              "curso max=%.4f ms media=%.4f ms\n",
              firstMax, firstMean, steadyMax, steadyMean);

  // The first block only differs by adopting one shared_ptr; it must not be
  // the expensive block it was when it rendered the source. Measurements are
  // noisy, so the bound is generous while still rejecting a rendered preview
  // (which reads the source and resamples: tens of times slower).
  CHECK(firstMax <= steadyMax * 4.0 + 0.05);
  CHECK(firstMean <= steadyMean * 4.0 + 0.02);
}

void playsOnceWithoutDuplication() {
  ara_preview::Player player;
  constexpr int kLength = 200;
  auto source = std::make_shared<juce::AudioBuffer<float>>(1, kLength);
  for (int i = 0; i < kLength; ++i)
    source->setSample(0, i, static_cast<float>(i) / 100.0f);
  player.publish(3, source);
  CHECK(player.tryAdopt(3));

  juce::AudioBuffer<float> block(2, 64);
  std::vector<float> rendered;
  for (int i = 0; i < 6; ++i) {
    player.render(block);
    for (int s = 0; s < block.getNumSamples(); ++s)
      rendered.push_back(block.getSample(0, s));
  }

  CHECK(static_cast<int>(rendered.size()) == 6 * 64);
  for (int i = 0; i < kLength; ++i)
    CHECK(std::abs(rendered[static_cast<size_t>(i)] -
                   static_cast<float>(i) / 100.0f) < 1.0e-6f);
  for (int i = kLength; i < 6 * 64; ++i)
    CHECK(rendered[static_cast<size_t>(i)] == 0.0f);
}

void unpreparedGenerationStaysSilent() {
  ara_preview::Player player;
  juce::AudioBuffer<float> block(2, 64);
  for (int i = 0; i < block.getNumSamples(); ++i) {
    block.setSample(0, i, 0.5f);
    block.setSample(1, i, 0.5f);
  }

  CHECK(!player.tryAdopt(7));
  CHECK(!player.render(block));
  CHECK(block.getSample(0, 0) == 0.0f);
  CHECK(block.getSample(1, 63) == 0.0f);
}

void newGenerationRestartsTheCursor() {
  ara_preview::Player player;
  player.publish(1, makeRamp(1, 4096));
  CHECK(player.tryAdopt(1));

  juce::AudioBuffer<float> block(1, 64);
  CHECK(player.render(block)); // cursor moves to 64

  player.publish(2, makeRamp(1, 4096, 0.25f));
  CHECK(player.tryAdopt(2));
  CHECK(player.render(block));
  // Restarted: the first sample of generation 2, not the 65th of generation 1.
  CHECK(std::abs(block.getSample(0, 0) - 0.0f) < 1.0e-7f);
  CHECK(std::abs(block.getSample(0, 1) - (0.25f / 1000.0f)) < 1.0e-7f);
}

} // namespace

int main() {
  renderIsAllocationFree();
  newPreviewCostsLikePreviewInProgress();
  playsOnceWithoutDuplication();
  unpreparedGenerationStaysSilent();
  newGenerationRestartsTheCursor();
  std::printf("V4 preview publication passed\n");
  return 0;
}
