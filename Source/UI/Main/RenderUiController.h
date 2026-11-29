// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"
#include "../ParameterPanel.h"
#include "RenderUiState.h"

class MainComponent;

// Render state on the UI side: marking dirty, servicing and rescuing the edit
// render, the Play flush chain and its completion.
//
// V7 (D-407): the controller is a persistent member of MainComponent and owns
// the pipeline state (RenderUiState): flags, queue, revisions, snapshots and
// counters. MainComponent keeps the composition and the small facades; the
// timer, the local channel and the tests read a value snapshot. The order of
// every decision is unchanged (D-261/D-266/D-285/D-290/D-292/D-297).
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
  // Toolbar Play: render the dirty blocks first and only then start (P1b).
  void startPlaybackWithFlush();
  void rerenderEditedNotes();
  void showRenderStatus(ParameterPanel::RenderStatus status);
  // Defined in RenderCompletion.cpp: the backend render's closing path.
  void finishBackendRender(bool success);

  // The state this controller coordinates. Mutable access is for the code that
  // owns a pipeline transition (the save request, the bypass); everything else
  // reads snapshot().
  RenderUiState &state() { return pipeline; }
  const RenderUiState &state() const { return pipeline; }

  // Read-only value copy for the timer, the local channel and the tests.
  // Message thread only.
  RenderUiSnapshot snapshot() const;

  // The bypass has no notes dirty on its own: the queued blocks and the
  // scheduled edit render are dropped so the derived state does not stay Dirty
  // and the ARA region is not muted waiting for a render nobody needs.
  void clearQueuedRenderMarks();

private:
  MainComponent &owner;
  // Declared before any other member so the state exists as soon as the view
  // does; the controller itself only stores the owner reference.
  RenderUiState pipeline;

  JUCE_DECLARE_NON_COPYABLE(RenderUiController)
};
