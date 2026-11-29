// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "AraResamplingState.h"

// Window mapping and interpolation mechanics shared by both ARA source paths
// (raw ARA reader and the pre-rendered processed buffer). Kept free of ARA
// types so the RT behaviour can be measured without linking the plug-in.
//
// Contract for every function here: after on-time preparation, the render path
// performs no allocation, takes no lock and never waits. The only calls that
// grow memory are prepareResamplingState() and, for the legacy callers that
// still pass no state, the thread-local fallback inside the wrappers.
namespace ara_src {

// Region window mapped onto the output block. `outputStart` is the first output
// sample this block renders for the region and `outputLength` how many.
struct OutputWindow {
  int outputStart = 0;
  int outputLength = 0;
  // Absolute start of the intersection, in output time (seconds).
  double startSeconds = 0.0;
};

// Number of source-rate samples needed to produce `outputLength` output
// samples. +16 covers the interpolator's look-ahead, same margin as before.
int sourceSamplesForWindow(int outputLength, double ratio) noexcept;

// True when [regionStart, regionEnd) intersects the block, and on success fills
// the output window. Regions that do not intersect must be discarded before
// looking at any shared publication: this is the cheap test the render loop runs
// first.
bool outputWindowForRegion(double regionStartSeconds,
                           double regionEndSeconds, double outputRate,
                           juce::int64 blockStartSample, int blockLength,
                           OutputWindow &out) noexcept;

// Offline. Sizes interpolator slots and both scratch windows.
void prepareResamplingState(AraResamplingState &state, int channels,
                            int sourceSamples, int outputSamples);

// RT. Resets the interpolator phase when the ratio changes or the playhead
// jumps to a non-contiguous output position (seek/loop). Returns the source
// sample this block must read from. Never allocates.
juce::int64 beginWindow(AraResamplingState &state, double ratio,
                        juce::int64 sourceStart,
                        juce::int64 absoluteOutputStart,
                        bool forceRestart) noexcept;

// RT. Resamples `inputSamples` from state.sourceScratch into
// dest[destStart .. destStart+outputLength). Returns false, without allocating,
// when the window does not fit the preallocated scratch.
bool finishWindow(AraResamplingState &state, double ratio, int inputSamples,
                  juce::AudioBuffer<float> &dest, int destStart,
                  int outputLength,
                  juce::int64 absoluteOutputStart) noexcept;

} // namespace ara_src
