// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// D-489/D-529: the host transport query shared with the engine lock. It lives
// in its own translation unit because MainComponent.h is over the size ratchet.
// The snapshot carries the heartbeat as well as the latched play state: a host
// that pauses without a final stopped block (REAPER) leaves the latch true.

#include "../MainComponent.h"

#include <utility>

void MainComponent::setOnQueryHostPlaying(
    std::function<HostTransportSnapshot()> callback)
{
  onQueryHostPlaying = std::move(callback);
}

bool MainComponent::queryHostPlaying() const
{
  return onQueryHostPlaying ? onQueryHostPlaying().playing : false;
}
