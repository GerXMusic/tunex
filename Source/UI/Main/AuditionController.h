// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"

class MainComponent;
class Note;

// Region preview, dragged-note and piano-key auditions. Moved out of
// MainComponent.cpp; everything still sounds through AuditionOutput and the
// state lives in MainComponent, so no audition path is duplicated.
class AuditionController
{
public:
  explicit AuditionController(MainComponent &owner) : owner(owner) {}

  void previewNoteRegion(int startFrame, int endFrame);
  void finishPreviewRegion(bool restorePosition);
  void auditionDraggedNote(const Note &note);
  void dispatchPendingDragAudition(bool force = false);
  void abandonDragAudition(bool stopSound);
  void finishDraggedNoteAudition();
  void cancelDraggedNoteAudition();
  void auditionPianoKey(int midiNote);
  void finishPianoKeyAudition();
  // 0.4.0 (V2): an explicit single-note selection with the transport stopped
  // plays one short vocal pass of that note's edited audio (source slice as the
  // explicit fallback). Cancels any previous selection preview.
  void auditionSelectedNote(const Note &note);
  void cancelSelectionAudition();

private:
  MainComponent &owner;

  JUCE_DECLARE_NON_COPYABLE(AuditionController)
};
