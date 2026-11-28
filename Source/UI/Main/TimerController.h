// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"

class MainComponent;

// The editor's 60 Hz tick, extracted from MainComponent.cpp. It only
// orchestrates: latency traces, the MCP poll, the render chain, the pending
// cursor and the loading/progress messages all stay in MainComponent, and
// the order of work and the early returns are unchanged.
class TimerController
{
public:
  explicit TimerController(MainComponent &owner) : owner(owner) {}

  void tick();

private:
  MainComponent &owner;

  JUCE_DECLARE_NON_COPYABLE(TimerController)
};
