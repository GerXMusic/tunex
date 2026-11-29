// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#include "AraResampleCore.h"

#include <algorithm>
#include <cmath>

namespace ara_src {

int sourceSamplesForWindow(int outputLength, double ratio) noexcept {
  return std::max(1, static_cast<int>(std::ceil(outputLength * ratio)) + 16);
}

bool outputWindowForRegion(double regionStartSeconds,
                           double regionEndSeconds, double outputRate,
                           juce::int64 blockStartSample, int blockLength,
                           OutputWindow &out) noexcept {
  if (outputRate <= 0.0 || blockLength <= 0)
    return false;

  const juce::Range<double> blockRange(
      static_cast<double>(blockStartSample) / outputRate,
      static_cast<double>(blockStartSample + blockLength) / outputRate);
  const auto intersection =
      juce::Range<double>(regionStartSeconds, regionEndSeconds)
          .getIntersectionWith(blockRange);
  if (intersection.isEmpty())
    return false;

  const int outputStart = static_cast<int>(std::llround(
      (intersection.getStart() - blockRange.getStart()) * outputRate));
  const int outputLength = std::min(
      blockLength - outputStart,
      static_cast<int>(
          std::llround(intersection.getLength() * outputRate)));
  if (outputStart < 0 || outputLength <= 0)
    return false;

  out.outputStart = outputStart;
  out.outputLength = outputLength;
  out.startSeconds = intersection.getStart();
  return true;
}

void prepareResamplingState(AraResamplingState &state, int channels,
                            int sourceSamples, int outputSamples) {
  const int channelCount = std::max(1, channels);
  state.interpolators.resize(static_cast<size_t>(channelCount));
  for (auto &interpolator : state.interpolators)
    interpolator.reset();
  state.sourceScratch.setSize(channelCount, std::max(1, sourceSamples));
  state.sourceScratch.clear();
  state.resampledScratch.setSize(channelCount, std::max(1, outputSamples));
  state.resampledScratch.clear();
  state.initialised = false;
}

juce::int64 beginWindow(AraResamplingState &state, double ratio,
                        juce::int64 sourceStart,
                        juce::int64 absoluteOutputStart,
                        bool forceRestart) noexcept {
  if (forceRestart || !state.initialised ||
      !juce::approximatelyEqual(state.ratio, ratio) ||
      state.lastRenderedOutputEnd != absoluteOutputStart) {
    // Reuse the preallocated interpolators: a seek resets their phase but must
    // not destroy and recreate them (that allocated on the audio thread).
    for (auto &interpolator : state.interpolators)
      interpolator.reset();
    state.nextSourceSample = sourceStart;
    state.lastRenderedOutputEnd = absoluteOutputStart;
    state.ratio = ratio;
    state.initialised = true;
  }
  return state.nextSourceSample;
}

bool finishWindow(AraResamplingState &state, double ratio, int inputSamples,
                  juce::AudioBuffer<float> &dest, int destStart,
                  int outputLength,
                  juce::int64 absoluteOutputStart) noexcept {
  if (outputLength <= 0 || destStart < 0 ||
      destStart + outputLength > dest.getNumSamples())
    return false;

  const auto &source = state.sourceScratch;
  if (source.getNumSamples() < inputSamples || source.getNumChannels() <= 0)
    return false;

  int inputSamplesUsed = 0;
  for (int ch = 0; ch < dest.getNumChannels(); ++ch) {
    juce::LagrangeInterpolator localInterpolator;
    juce::LagrangeInterpolator &interpolator =
        static_cast<size_t>(ch) < state.interpolators.size()
            ? state.interpolators[static_cast<size_t>(ch)]
            : localInterpolator;
    const int used = interpolator.process(
        ratio,
        source.getReadPointer(std::min(ch, source.getNumChannels() - 1)),
        dest.getWritePointer(ch, destStart), outputLength);
    inputSamplesUsed = std::max(inputSamplesUsed, used);
  }

  state.nextSourceSample += inputSamplesUsed;
  state.lastRenderedOutputEnd = absoluteOutputStart + outputLength;
  return true;
}

} // namespace ara_src
