// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "AraRenderHelpers.h"

#include <algorithm>
#include <cmath>

#if JucePlugin_Enable_ARA

bool readPlaybackRegionIntoBlock(
    juce::ARAPlaybackRegion *region, juce::ARAAudioSourceReader &reader,
    double outputSampleRate, juce::int64 blockStartSample,
    juce::AudioBuffer<float> &buffer, AraResamplingState *state) {
  if (!region || !region->getAudioModification() || outputSampleRate <= 0.0)
    return false;

  auto *source = region->getAudioModification()->getAudioSource();
  if (!source || source->getSampleRate() <= 0.0)
    return false;

  const juce::Range<double> blockRange(
      static_cast<double>(blockStartSample) / outputSampleRate,
      static_cast<double>(blockStartSample + buffer.getNumSamples()) /
          outputSampleRate);
  const auto intersection =
      juce::Range<double>(region->getStartInPlaybackTime(),
                          region->getEndInPlaybackTime())
          .getIntersectionWith(blockRange);
  if (intersection.isEmpty())
    return false;

  const double sourceRate = source->getSampleRate();
  const auto sourceStart = region->getStartInAudioModificationSamples() +
      static_cast<juce::int64>(std::llround(
          (intersection.getStart() - region->getStartInPlaybackTime()) *
          sourceRate));
  const int outputStart = static_cast<int>(std::llround(
      (intersection.getStart() - blockRange.getStart()) * outputSampleRate));
  const int outputLength = std::min(
      buffer.getNumSamples() - outputStart,
      static_cast<int>(std::llround(intersection.getLength() *
                                    outputSampleRate)));
  if (outputStart < 0 || outputLength <= 0)
    return false;

  const int sourceChannels = source->getChannelCount();
  if (juce::approximatelyEqual(sourceRate, outputSampleRate))
    return reader.read(&buffer, outputStart, outputLength, sourceStart, true,
                       sourceChannels > 1);

  const double ratio = sourceRate / outputSampleRate;

  // Persistent resampler: continue reading from state.nextSourceSample and keep
  // interpolator phase across blocks; reset only on ratio change or a playhead
  // jump. Falls back to a fresh interpolator per call when state is null.
  juce::int64 readStart = sourceStart;
  if (state != nullptr) {
    const auto absoluteOutputStart = blockStartSample + outputStart;
    if (!state->initialised || !juce::approximatelyEqual(state->ratio, ratio) ||
        state->lastRenderedOutputEnd != absoluteOutputStart) {
      state->interpolators.clear();
      state->interpolators.reserve(
          static_cast<size_t>(std::max(1, buffer.getNumChannels())));
      for (int i = 0; i < std::max(1, buffer.getNumChannels()); ++i)
        state->interpolators.emplace_back();
      state->nextSourceSample = sourceStart;
      state->lastRenderedOutputEnd = absoluteOutputStart;
      state->ratio = ratio;
      state->initialised = true;
    }
    readStart = state->nextSourceSample;
  }

  const int sourceLength =
      std::max(1, static_cast<int>(std::ceil(outputLength * ratio)) + 16);
  juce::AudioBuffer<float> sourceBuffer(buffer.getNumChannels(), sourceLength);
  sourceBuffer.clear();
  if (!reader.read(&sourceBuffer, 0, sourceLength, readStart, true,
                   sourceChannels > 1))
    return false;

  int inputSamplesUsed = 0;
  for (int ch = 0; ch < buffer.getNumChannels(); ++ch) {
    juce::LagrangeInterpolator localInterpolator;
    juce::LagrangeInterpolator &interpolator =
        state != nullptr ? state->interpolators[static_cast<size_t>(ch)]
                         : localInterpolator;
    const int used = interpolator.process(
        ratio,
        sourceBuffer.getReadPointer(
            std::min(ch, sourceBuffer.getNumChannels() - 1)),
        buffer.getWritePointer(ch, outputStart), outputLength);
    inputSamplesUsed = std::max(inputSamplesUsed, used);
  }
  if (state != nullptr) {
    state->nextSourceSample += inputSamplesUsed;
    state->lastRenderedOutputEnd = blockStartSample + outputStart + outputLength;
  }
  return true;
}

// Mix a region's pre-rendered PROCESSED audio into the output at its timeline
// position. Mirrors readPlaybackRegionIntoBlock but sources from an in-memory
// buffer and adds into the output so multiple regions sum. processed[0]
// corresponds to modification sample processedStartInModification (the
// region's start in its modification when the audio was rendered); if the
// region has since been trimmed or shifted within its modification, the read
// position is offset so the processed audio stays aligned with the source
// material instead of anchoring blindly to the region's current start (which
// played the wrong part of the take after a trim). Ranges the processed audio
// does not cover return false so the caller falls back to the raw source.
// Returns true if anything was mixed.
bool mixProcessedRegionAudio(juce::AudioBuffer<float> &buffer,
                                    const juce::ARAPlaybackRegion &region,
                                    const juce::AudioBuffer<float> &processed,
                                    double processedRate,
                                    juce::int64 processedStartInModification,
                                    double modificationSampleRate,
                                    double outputSampleRate,
                                    juce::int64 blockStartSample,
                                    AraResamplingState *state) {
  if (processedRate <= 0.0 || outputSampleRate <= 0.0 ||
      processed.getNumSamples() <= 0)
    return false;

  const juce::Range<double> blockRange(
      static_cast<double>(blockStartSample) / outputSampleRate,
      static_cast<double>(blockStartSample + buffer.getNumSamples()) /
          outputSampleRate);
  const auto intersection =
      juce::Range<double>(region.getStartInPlaybackTime(),
                          region.getEndInPlaybackTime())
          .getIntersectionWith(blockRange);
  if (intersection.isEmpty())
    return false;

  // Seconds (in modification time) between the region's current start and the
  // start the processed audio was rendered for. Positive when the region's
  // left edge was trimmed later into the take.
  const double modificationOffsetSeconds =
      modificationSampleRate > 0.0
          ? static_cast<double>(region.getStartInAudioModificationSamples() -
                                processedStartInModification) /
                modificationSampleRate
          : 0.0;

  const auto sourceStart = static_cast<juce::int64>(std::llround(
      ((intersection.getStart() - region.getStartInPlaybackTime()) +
       modificationOffsetSeconds) *
      processedRate));
  const int outputStart = static_cast<int>(std::llround(
      (intersection.getStart() - blockRange.getStart()) * outputSampleRate));
  const int outputLength = std::min(
      buffer.getNumSamples() - outputStart,
      static_cast<int>(std::llround(intersection.getLength() * outputSampleRate)));
  if (outputStart < 0 || outputLength <= 0 || sourceStart < 0 ||
      sourceStart >= processed.getNumSamples())
    return false;

  if (juce::approximatelyEqual(processedRate, outputSampleRate)) {
    const int samplesToCopy =
        std::min(outputLength,
                 processed.getNumSamples() - static_cast<int>(sourceStart));
    if (samplesToCopy <= 0)
      return false;
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
      buffer.addFrom(ch, outputStart, processed,
                     std::min(ch, processed.getNumChannels() - 1),
                     static_cast<int>(sourceStart), samplesToCopy);
    return true;
  }

  const double ratio = processedRate / outputSampleRate;

  // Persistent resampler: continue from state.nextSourceSample and keep phase
  // across blocks; reset on ratio change or playhead jump. Fresh per call when
  // state is null.
  juce::int64 readStart = sourceStart;
  if (state != nullptr) {
    const auto absoluteOutputStart = blockStartSample + outputStart;
    if (!state->initialised || !juce::approximatelyEqual(state->ratio, ratio) ||
        state->lastRenderedOutputEnd != absoluteOutputStart) {
      state->interpolators.clear();
      state->interpolators.reserve(
          static_cast<size_t>(std::max(1, buffer.getNumChannels())));
      for (int i = 0; i < std::max(1, buffer.getNumChannels()); ++i)
        state->interpolators.emplace_back();
      state->nextSourceSample = sourceStart;
      state->lastRenderedOutputEnd = absoluteOutputStart;
      state->ratio = ratio;
      state->initialised = true;
    }
    readStart = state->nextSourceSample;
  }
  if (readStart < 0 || readStart >= processed.getNumSamples())
    return false;

  const int sourceLength =
      std::max(1, static_cast<int>(std::ceil(outputLength * ratio)) + 16);
  const int copyLen = std::min(
      sourceLength, processed.getNumSamples() - static_cast<int>(readStart));
  if (copyLen <= 0)
    return false;

  juce::AudioBuffer<float> sourceBuffer(std::max(1, processed.getNumChannels()),
                                        sourceLength);
  sourceBuffer.clear();
  for (int ch = 0; ch < sourceBuffer.getNumChannels(); ++ch)
    sourceBuffer.copyFrom(ch, 0, processed,
                          std::min(ch, processed.getNumChannels() - 1),
                          static_cast<int>(readStart), copyLen);

  juce::AudioBuffer<float> resampled(buffer.getNumChannels(), outputLength);
  resampled.clear();
  int inputSamplesUsed = 0;
  for (int ch = 0; ch < buffer.getNumChannels(); ++ch) {
    juce::LagrangeInterpolator localInterpolator;
    juce::LagrangeInterpolator &interpolator =
        state != nullptr ? state->interpolators[static_cast<size_t>(ch)]
                         : localInterpolator;
    const int used = interpolator.process(
        ratio,
        sourceBuffer.getReadPointer(
            std::min(ch, sourceBuffer.getNumChannels() - 1)),
        resampled.getWritePointer(ch), outputLength);
    inputSamplesUsed = std::max(inputSamplesUsed, used);
  }
  for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
    buffer.addFrom(ch, outputStart, resampled, ch, 0, outputLength);
  if (state != nullptr) {
    state->nextSourceSample += inputSamplesUsed;
    state->lastRenderedOutputEnd = blockStartSample + outputStart + outputLength;
  }
  return true;
}

#endif // JucePlugin_Enable_ARA

