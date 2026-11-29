// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "../../JuceHeader.h"

#include <limits>
#include <vector>

// Persistent per-region resampler state so the interpolator phase survives
// across audio blocks (avoids block-boundary clicks when a region's rate
// differs from the host rate). It also owns the scratch windows the RT path
// reuses, so a resample never allocates.
//
// OFF LINE POLICY (V3): only prepareResamplingState() grows the interpolator
// vector or the scratch buffers, and it is called from prepareToPlay() and from
// region assignment (both model thread). The render callback never calls
// setSize/resize/push_back: if a window does not fit the preallocated
// capacity, the render path declines that window instead of allocating.
struct AraResamplingState {
  std::vector<juce::LagrangeInterpolator> interpolators;
  // Input window (source-rate samples) and output window (host-rate samples),
  // both sized offline by prepareResamplingState().
  juce::AudioBuffer<float> sourceScratch;
  juce::AudioBuffer<float> resampledScratch;
  juce::int64 nextSourceSample = 0;
  juce::int64 lastRenderedOutputEnd = std::numeric_limits<juce::int64>::lowest();
  double ratio = 1.0;
  bool initialised = false;
};
