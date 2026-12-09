#pragma once

// D-489: the engine lock follows the transport, and the host is the authority.
// The panel is locked while the UI thinks the transport is running or while the
// host says it is running; it is released only after BOTH have been stopped for
// a confirmation window, so a lost notification cannot leave the selector
// disabled forever and a Play optimista cannot unlock it either.
//
// Pure rule: no JUCE, no state, no clocks. The caller supplies the elapsed
// silent time and the confirmation window.

namespace pitchnet
{
inline constexpr double kEngineUnlockConfirmMs = 500.0;

inline bool shouldReleaseEngineLock(bool uiPlaying, bool hostPlaying,
                                    double silentMs,
                                    double confirmMs = kEngineUnlockConfirmMs)
{
    if (uiPlaying || hostPlaying)
        return false;
    if (silentMs < 0.0 || confirmMs < 0.0)
        return false;
    return silentMs >= confirmMs;
}
} // namespace pitchnet
