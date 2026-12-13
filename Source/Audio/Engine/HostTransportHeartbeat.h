// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include <juce_core/juce_core.h>

// D-529: the host transport is only "live" while the audio thread keeps
// publishing blocks. REAPER stops calling processBlock when the transport is
// paused (or stopped) and does not send a final `isPlaying == false` block, so
// the last atomic value can stay latched on "playing" forever: the editor then
// believes the project is still playing and the engine selector never unlocks
// (measured on 0.5.17 with GetPlayStateEx() == 0 and host_playing == true).
//
// A state without a recent block is not "playing now". 500 ms is far above any
// normal block period (5-45 ms) and matches the engine-lock confirmation
// window, so a pause releases the selector in about half a second.
//
// Pure rule: no state, no clocks. The caller supplies the last callback time.

namespace pitchnet
{
inline constexpr double kHostTransportHeartbeatMs = 500.0;

inline bool isHostTransportHeartbeatFresh(
    double lastCallbackMs, double nowMs,
    double maxAgeMs = kHostTransportHeartbeatMs)
{
    if (lastCallbackMs <= 0.0 || maxAgeMs < 0.0)
        return false;
    const double ageMs = nowMs - lastCallbackMs;
    return ageMs >= 0.0 && ageMs <= maxAgeMs;
}
} // namespace pitchnet
