// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "../../JuceHeader.h"

#include <limits>
#include <vector>

// Persistent per-region resampler state so the interpolator survives across
// audio blocks (avoids block-boundary clicks when a region's rate differs from
// the host rate). Mirrors VocalNet's ResamplingState.
struct AraResamplingState {
  std::vector<juce::LagrangeInterpolator> interpolators;
  juce::int64 nextSourceSample = 0;
  juce::int64 lastRenderedOutputEnd = std::numeric_limits<juce::int64>::lowest();
  double ratio = 1.0;
  bool initialised = false;
};

#if JucePlugin_Enable_ARA

bool readPlaybackRegionIntoBlock(
    juce::ARAPlaybackRegion *region, juce::ARAAudioSourceReader &reader,
    double outputSampleRate, juce::int64 blockStartSample,
    juce::AudioBuffer<float> &buffer, AraResamplingState *state = nullptr);

bool mixProcessedRegionAudio(juce::AudioBuffer<float> &buffer,
                             const juce::ARAPlaybackRegion &region,
                             const juce::AudioBuffer<float> &processed,
                             double processedRate,
                             juce::int64 processedStartInModification,
                             double modificationSampleRate,
                             double outputSampleRate,
                             juce::int64 blockStartSample,
                             AraResamplingState *state = nullptr);

#endif // JucePlugin_Enable_ARA

