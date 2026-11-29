// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "AraRenderHelpers.h"

#include <algorithm>
#include <cmath>

#if JucePlugin_Enable_ARA

namespace {

// Only reached by callers that pass no state (legacy preview preparation).
// A thread-local slot reuses its scratch after the first call; each call resets
// the interpolator phase, which is exactly what the previous freshly-created
// interpolator did, so the audio is unchanged.
AraResamplingState &legacyResamplingState() {
  static thread_local AraResamplingState state;
  return state;
}

// RT: true when the preallocated windows cover this call. `allowGrow` is true
// only on the legacy (non-render) path; the render callback never resizes.
bool ensureWindowCapacity(AraResamplingState &state, int channels,
                          int sourceSamples, int outputSamples,
                          bool allowGrow) {
  const bool fits =
      state.sourceScratch.getNumChannels() >= channels &&
      state.sourceScratch.getNumSamples() >= sourceSamples &&
      state.resampledScratch.getNumChannels() >= channels &&
      state.resampledScratch.getNumSamples() >= outputSamples &&
      state.interpolators.size() >= static_cast<size_t>(channels);
  if (fits)
    return true;
  if (!allowGrow)
    return false;
  ara_src::prepareResamplingState(state, channels, sourceSamples, outputSamples);
  return true;
}

} // namespace

bool readPlaybackRegionIntoBlock(
    juce::ARAPlaybackRegion *region, juce::ARAAudioSourceReader &reader,
    double outputSampleRate, juce::int64 blockStartSample,
    juce::AudioBuffer<float> &buffer, AraResamplingState *state,
    bool allowGrow) {
  if (!region || !region->getAudioModification() || outputSampleRate <= 0.0)
    return false;

  auto *source = region->getAudioModification()->getAudioSource();
  if (!source || source->getSampleRate() <= 0.0)
    return false;

  ara_src::OutputWindow window;
  if (!ara_src::outputWindowForRegion(
          region->getStartInPlaybackTime(), region->getEndInPlaybackTime(),
          outputSampleRate, blockStartSample, buffer.getNumSamples(), window))
    return false;
  const int outputStart = window.outputStart;
  const int outputLength = window.outputLength;

  const double sourceRate = source->getSampleRate();
  const auto sourceStart = region->getStartInAudioModificationSamples() +
      static_cast<juce::int64>(std::llround(
          (window.startSeconds - region->getStartInPlaybackTime()) *
          sourceRate));

  const int sourceChannels = source->getChannelCount();
  if (juce::approximatelyEqual(sourceRate, outputSampleRate))
    return reader.read(&buffer, outputStart, outputLength, sourceStart, true,
                       sourceChannels > 1);

  const double ratio = sourceRate / outputSampleRate;
  const int channels = std::max(1, buffer.getNumChannels());
  const int sourceLength = ara_src::sourceSamplesForWindow(outputLength, ratio);

  const bool legacy = state == nullptr;
  AraResamplingState &resampling =
      legacy ? legacyResamplingState() : *state;
  if (!ensureWindowCapacity(resampling, channels, sourceLength, outputLength,
                            legacy || allowGrow))
    return false;

  const auto absoluteOutputStart = blockStartSample + outputStart;
  const juce::int64 readStart =
      ara_src::beginWindow(resampling, ratio, sourceStart, absoluteOutputStart,
                           legacy);

  auto &sourceBuffer = resampling.sourceScratch;
  sourceBuffer.clear(0, sourceLength);
  if (!reader.read(&sourceBuffer, 0, sourceLength, readStart, true,
                   sourceChannels > 1))
    return false;

  return ara_src::finishWindow(resampling, ratio, sourceLength, buffer,
                               outputStart, outputLength,
                               absoluteOutputStart);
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
                                    AraResamplingState *state,
                                    bool allowGrow) {
  if (processedRate <= 0.0 || outputSampleRate <= 0.0 ||
      processed.getNumSamples() <= 0)
    return false;

  ara_src::OutputWindow window;
  if (!ara_src::outputWindowForRegion(
          region.getStartInPlaybackTime(), region.getEndInPlaybackTime(),
          outputSampleRate, blockStartSample, buffer.getNumSamples(), window))
    return false;
  const int outputStart = window.outputStart;
  const int outputLength = window.outputLength;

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
      ((window.startSeconds - region.getStartInPlaybackTime()) +
       modificationOffsetSeconds) *
      processedRate));
  if (sourceStart < 0 || sourceStart >= processed.getNumSamples())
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
  const int channels = std::max(1, buffer.getNumChannels());
  const int sourceLength = ara_src::sourceSamplesForWindow(outputLength, ratio);

  const bool legacy = state == nullptr;
  AraResamplingState &resampling =
      legacy ? legacyResamplingState() : *state;
  if (!ensureWindowCapacity(resampling, channels, sourceLength, outputLength,
                            legacy || allowGrow))
    return false;

  const auto absoluteOutputStart = blockStartSample + outputStart;
  const juce::int64 readStart =
      ara_src::beginWindow(resampling, ratio, sourceStart, absoluteOutputStart,
                           legacy);
  if (readStart < 0 || readStart >= processed.getNumSamples())
    return false;

  const int copyLen = std::min(
      sourceLength, processed.getNumSamples() - static_cast<int>(readStart));
  if (copyLen <= 0)
    return false;

  auto &sourceBuffer = resampling.sourceScratch;
  sourceBuffer.clear(0, sourceLength);
  for (int ch = 0; ch < sourceBuffer.getNumChannels(); ++ch)
    sourceBuffer.copyFrom(ch, 0, processed,
                          std::min(ch, processed.getNumChannels() - 1),
                          static_cast<int>(readStart), copyLen);

  auto &resampled = resampling.resampledScratch;
  if (!ara_src::finishWindow(resampling, ratio, sourceLength, resampled, 0,
                             outputLength, absoluteOutputStart))
    return false;

  const int channelsToAdd =
      std::min(buffer.getNumChannels(), resampled.getNumChannels());
  for (int ch = 0; ch < channelsToAdd; ++ch)
    buffer.addFrom(ch, outputStart, resampled, ch, 0, outputLength);
  return channelsToAdd > 0;
}

#endif // JucePlugin_Enable_ARA
