// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "../../JuceHeader.h"
#include "AraResamplingState.h"
#include "AraResampleCore.h"

#include <limits>
#include <vector>

#if JucePlugin_Enable_ARA

// Both helpers below run on the render thread. They never allocate, never take
// a blockable lock and never wait: the resampling scratch lives in the
// per-region AraResamplingState prepared on the model thread (see
// prepareResamplingState), and a window that does not fit simply returns false
// so the caller keeps the last valid audio.
//
// `state` may be null only for legacy callers that have no per-region slot
// (today the preview preparation). Those are not the render callback and use a
// thread-local state: the first call sizes it, later calls reuse it.
//
// `allowGrow` is the explicit offline policy: host offline rendering (bounce)
// may size the state's scratch on demand, because it is not the realtime
// callback. The live render path always passes false.
bool readPlaybackRegionIntoBlock(
    juce::ARAPlaybackRegion *region, juce::ARAAudioSourceReader &reader,
    double outputSampleRate, juce::int64 blockStartSample,
    juce::AudioBuffer<float> &buffer, AraResamplingState *state = nullptr,
    bool allowGrow = false);

bool mixProcessedRegionAudio(juce::AudioBuffer<float> &buffer,
                             const juce::ARAPlaybackRegion &region,
                             const juce::AudioBuffer<float> &processed,
                             double processedRate,
                             juce::int64 processedStartInModification,
                             double modificationSampleRate,
                             double outputSampleRate,
                             juce::int64 blockStartSample,
                             AraResamplingState *state = nullptr,
                             bool allowGrow = false);

#endif // JucePlugin_Enable_ARA
