// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// D-489: the host transport query shared with the engine lock. It lives in its
// own translation unit because MainComponent.h is at the 1.000-line limit.

#include "../MainComponent.h"

#include <utility>

void MainComponent::setOnQueryHostPlaying(std::function<bool()> callback)
{
  onQueryHostPlaying = std::move(callback);
}

bool MainComponent::queryHostPlaying() const
{
  return onQueryHostPlaying ? onQueryHostPlaying() : false;
}
