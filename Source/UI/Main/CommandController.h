// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"

class MainComponent;

// ApplicationCommandTarget commands and the keyboard entry point. Moved out of
// MainComponent.cpp without changing a single command, shortcut or action.
class CommandController
{
public:
  explicit CommandController(MainComponent &owner) : owner(owner) {}

  void getAllCommands(juce::Array<juce::CommandID> &commands);
  void getCommandInfo(juce::CommandID commandID,
                      juce::ApplicationCommandInfo &result);
  bool perform(const juce::ApplicationCommandTarget::InvocationInfo &info);
  bool keyPressed(const juce::KeyPress &key, juce::Component *originating);

private:
  MainComponent &owner;

  JUCE_DECLARE_NON_COPYABLE(CommandController)
};
