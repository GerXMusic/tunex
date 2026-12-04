// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

// 0.3.0 (V3): the four parameter tools drag through the inspector pipeline.
//
// One vertical drag on a note edits exactly one parameter:
//   Formante   -> InspectorParam::Formant      (semitones, -12..+12)
//   Amplitud   -> InspectorParam::Volume       (dB, -24..+12, 0 = own level)
//   Modulacion -> InspectorParam::FlattenCurve (%, -500..+500, +100 normal)
//   Inclinacion-> InspectorParam::Tilt         (semitones, -2..+2)
//
// beginInspectorEdit()/setInspectorEditValue()/endInspectorEdit() are the same
// calls the inspector's sliders make, so gesture and slider always agree and
// the whole drag is ONE undo step. The pitch gesture (the body drag) is not
// reachable in these tools because this handler returns before the note
// handlers.

#include "../../PianoRollComponent.h"
#include "../../../Utils/Core/Localization.h"

namespace
{
using Param = PianoRollComponent::InspectorParam;

bool toolNeedsParam(EditorTool tool)
{
  return tool == EditorTool::Formant || tool == EditorTool::Amplitude ||
         tool == EditorTool::PitchModulation || tool == EditorTool::PitchTilt;
}

Param paramForTool(EditorTool tool)
{
  switch (tool)
  {
  case EditorTool::Formant:         return Param::Formant;
  case EditorTool::Amplitude:       return Param::Volume;
  case EditorTool::PitchModulation: return Param::FlattenCurve;
  case EditorTool::PitchTilt:       return Param::Tilt;
  default:                          return Param::Formant;
  }
}

float clampValueForTool(EditorTool tool, float value)
{
  switch (tool)
  {
  case EditorTool::Formant:
    return juce::jlimit(-12.0f, 12.0f, value);
  case EditorTool::Amplitude:
    // 0.3.0 (V3): the edit range. Old projects keep their stored values; the
    // limit only applies to a new edit.
    return juce::jlimit(-24.0f, 12.0f, value);
  case EditorTool::PitchModulation:
    return juce::jlimit(-500.0f, 500.0f, value);
  case EditorTool::PitchTilt:
    return juce::jlimit(-2.0f, 2.0f, value);
  default:
    return value;
  }
}

float sensitivityForTool(EditorTool tool)
{
  // Units per pixel of vertical drag.
  switch (tool)
  {
  case EditorTool::Formant:         return 0.05f; // st
  case EditorTool::Amplitude:       return 0.05f; // dB
  case EditorTool::PitchModulation: return 1.0f;  // %
  case EditorTool::PitchTilt:       return 0.01f; // st
  default:                          return 0.05f;
  }
}

PianoRollComponent::ParamGesture gestureForTool(EditorTool tool)
{
  switch (tool)
  {
  case EditorTool::Formant:         return PianoRollComponent::ParamGesture::Formant;
  case EditorTool::Amplitude:       return PianoRollComponent::ParamGesture::Volume;
  case EditorTool::PitchModulation: return PianoRollComponent::ParamGesture::Modulation;
  case EditorTool::PitchTilt:       return PianoRollComponent::ParamGesture::Tilt;
  default:                          return PianoRollComponent::ParamGesture::None;
  }
}
} // namespace

bool PianoRollComponent::beginParamGestureAt(float worldX, float worldY)
{
  if (!toolNeedsParam(currentEditorTool) || project == nullptr)
    return false;
  // 0.3.7 (V3): Formant starts only on the visible strip (which may be far
  // outside the note body). The other tools keep the note-body target.
  Note *note = currentEditorTool == EditorTool::Formant
                   ? findFormantHandleNoteAt(worldX, worldY)
                   : findNoteAt(worldX, worldY);
  if (note == nullptr || note->isRest() || note->isDeleted())
    return false;

  // The clicked note becomes the selection when it was not part of it, the
  // same rule the context menu and the inspector follow.
  auto selected = getSelectedNotes();
  if (std::find(selected.begin(), selected.end(), note) == selected.end())
  {
    selectOnlyNote(project, note);
    updatePitchToolHandlesFromSelection();
  }

  const Param param = paramForTool(currentEditorTool);
  beginInspectorEdit(param);
  const auto current = getInspectorValue(param);
  if (!current.has_value())
  {
    endInspectorEdit();
    return false;
  }
  paramGesture = gestureForTool(currentEditorTool);
  paramGestureStartY = worldY;
  paramGestureBaseValue = *current;
  paramGestureUsesPixelDrag = true;

  if (currentEditorTool == EditorTool::Formant)
    setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
  else if (currentEditorTool == EditorTool::Amplitude)
    setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
  else
    setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
  repaint();
  return true;
}

void PianoRollComponent::updateParamGestureAt(float worldY)
{
  if (paramGesture == ParamGesture::None || !paramGestureUsesPixelDrag)
    return;
  const float deltaY = paramGestureStartY - worldY; // up = increase
  // V3: the formant drag uses the same scale as the piano-roll rows, so one
  // row of vertical movement is exactly one semitone (and matches the
  // handle's displacement). The other tools keep their own sensitivities.
  float sensitivity = sensitivityForTool(currentEditorTool);
  if (currentEditorTool == EditorTool::Formant)
    sensitivity = pixelsPerSemitone > 0.0f ? 1.0f / pixelsPerSemitone : 0.05f;
  const float value = clampValueForTool(
      currentEditorTool,
      paramGestureBaseValue + deltaY * sensitivity);
  setInspectorEditValue(value);
  repaint();
}

void PianoRollComponent::endParamGesture()
{
  if (paramGesture == ParamGesture::None)
    return;
  paramGesture = ParamGesture::None;
  paramGestureUsesPixelDrag = false;
  endInspectorEdit();
  updateMouseCursorForEditMode();
  repaint();
}
