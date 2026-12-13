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

// D-529: when the editor follows the host. `hostPlaying` is already false when
// the heartbeat is stale, so it can only turn the UI off, never on. A fresh
// host is authoritative in both directions; a fresh "stopped" corrects the UI
// immediately. A stale heartbeat only corrects a UI left on "playing", and only
// after the confirmation window, so a momentary stall cannot stop the UI or
// unlock the selector in the middle of real playback. `transportBusy` (a
// Play/flush chain) always wins over the stale path.
inline bool shouldReconcileToHost(bool uiPlaying, bool hostPlaying,
                                  bool heartbeatFresh, bool transportBusy,
                                  double staleMs,
                                  double confirmMs = kEngineUnlockConfirmMs)
{
    if (hostPlaying)
        return heartbeatFresh && !uiPlaying;
    if (!uiPlaying)
        return false;
    if (transportBusy)
        return false;
    if (heartbeatFresh)
        return true;
    if (staleMs < 0.0 || confirmMs < 0.0)
        return false;
    return staleMs >= confirmMs;
}
} // namespace pitchnet
