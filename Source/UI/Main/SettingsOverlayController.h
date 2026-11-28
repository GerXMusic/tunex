// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"

class MainComponent;

// The settings overlay and the inference/device refresh it drives. Moved out
// of MainComponent.cpp without changing a setting, a callback or a default.
class SettingsOverlayController
{
public:
  explicit SettingsOverlayController(MainComponent &owner) : owner(owner) {}

  void showSettings();
  void reloadInferenceModels(bool async = false);
  void refreshRenderDeviceOptions();

private:
  MainComponent &owner;

  JUCE_DECLARE_NON_COPYABLE(SettingsOverlayController)
};
