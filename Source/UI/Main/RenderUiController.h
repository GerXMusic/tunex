// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"
#include "../ParameterPanel.h"

class MainComponent;

// Render state on the UI side: marking dirty, servicing and rescuing the edit
// render, the Play flush chain and its completion. Moved out of
// MainComponent.cpp; the state (RenderState, queue, revisions) stays in
// MainComponent and no render decision changed.
class RenderUiController
{
public:
  explicit RenderUiController(MainComponent &owner) : owner(owner) {}

  void resynthesizeIncremental();
  void markRenderDirty();
  void serviceEditRender();
  void rescueStalledRender();
  void catchUpStaleAudio();
  void pushSweepState();
  void flushDirtyBlocks();
  bool flushDirtyBlocksForHostPlay();
  void rerenderEditedNotes();
  void showRenderStatus(ParameterPanel::RenderStatus status);
  // Defined in RenderCompletion.cpp: the backend render's closing path.
  void finishBackendRender(bool success);

private:
  MainComponent &owner;

  JUCE_DECLARE_NON_COPYABLE(RenderUiController)
};
