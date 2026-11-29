// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#include "../../PianoRollComponent.h"
#include <algorithm>
#include <map>
#include "../../../Domain/PitchMacroScope.h"
#include "../../../Utils/Core/AppLogger.h"
#include "../../../Undo/AmplitudeAction.h"
#include "../../../Undo/InspectorEditAction.h"
#include "../../../Utils/Core/BasePitchCurve.h"
#include "../../../Utils/Core/CurveResampler.h"
#include "../../../Utils/Core/Constants.h"
#include "../../../Utils/Core/Localization.h"
#include "../../../Utils/UI/TimecodeFont.h"
#include "../../../Utils/UI/Theme.h"
#include "../../../Domain/PitchCurveProcessor.h"
#include "../../../Domain/ScaleUtils.h"
#include "../../../Domain/NotePitch.h"
#include "../../../Domain/HarmonyUtils.h"
#include "../../../Domain/TimingRegionUtils.h"
#include "../../../Utils/Core/TimingQuantize.h"
#include "../../../Undo/TimingAction.h"
#include "../../../Undo/ResetNoteEditsAction.h"
#include "../../../Undo/TrackDragAction.h"
#include "../../../Undo/NoteMuteAction.h"
#include "../../../Undo/NoteDeleteAction.h"
#include "../PianoRollViewHelpers.h"
#include "../TimelineGridSnap.h"
#include "../../Components/AppFont.h"
#include "../VisualWaveformEnvelope.h"
#include "../RegionNoteStyle.h"
#include "../States/LoopDragHandler.h"
#include "../States/SelectHandler.h"
#include "../States/SplitHandler.h"
#include "../States/PitchDrawingHandler.h"
#include "../States/TimingHandler.h"
#include "../../../Models/NoteEditState.h"
#include "../PitchDrawingConfirmationPanel.h"
#include "../../Components/PitchPopupMenu.h"
#include "../../Components/CanvasPopupMenu.h"
#include "../../EngineColours.h"
#include "BinaryData.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace
{
  using pianoRollView::getScaleAccentColour;
  using pianoRollView::isBlackKey;
  using pianoRollView::ScaleToneState;
  using pianoRollView::getScaleToneState;
  using pianoRollView::isMultipleOf;
  using pianoRollEditState::NoteEditState;
  using pianoRollEditState::hasPitchEdits;
  using pianoRollEditState::hasFormantEdits;
  using pianoRollEditState::hasAmplitudeEdits;
  using pianoRollEditState::hasTimingEdits;
}


void PianoRollComponent::setDocumentNoteContext(
    DocumentNoteIndexPtr index,
    std::shared_ptr<DocumentNoteSelection> selection)
{
  documentNoteIndex = std::move(index);
  documentNoteSelection = std::move(selection);
}

bool PianoRollComponent::selectAllDocumentNotes()
{
  if (documentNoteIndex == nullptr || documentNoteSelection == nullptr)
    return false;
  documentNoteSelection->selectAll(*documentNoteIndex);
  applyDocumentSelection();
  return true;
}

void PianoRollComponent::applyDocumentSelection()
{
  // Only a live document may derive the flags: without an index the set holds
  // pointers of a previous publication and must not touch this item's notes.
  if (documentSelectionAvailable())
    documentNoteSelection->applyToNotes();
  updatePitchToolHandlesFromSelection();
  updatePreviewButtonBounds();
  repaint();
}

void PianoRollComponent::selectOnlyNote(Project *owner, Note *note)
{
  // N9 (D-349): every "this note becomes the selection" gesture lands here. In
  // track mode the document set is the target (and the rest of the document is
  // released); in clip mode the item's own flags are.
  if (owner == nullptr || note == nullptr)
    return;
  if (documentSelectionAvailable())
  {
    documentNoteSelection->setFromPairs({{owner, note}}, *documentNoteIndex);
    applyDocumentSelection();
    return;
  }
  owner->deselectAllNotes();
  DocumentNoteSelection::setNoteSelected(*owner, *note, true);
}

void PianoRollComponent::toggleNoteSelection(Project *owner, Note *note)
{
  if (owner == nullptr || note == nullptr)
    return;
  if (documentSelectionAvailable())
  {
    documentNoteSelection->toggle(owner, note, *documentNoteIndex);
    applyDocumentSelection();
    return;
  }
  DocumentNoteSelection::setNoteSelected(*owner, *note, !note->isSelected());
}

void PianoRollComponent::clearNoteSelection()
{
  // The whole document when it is published, the active item otherwise.
  if (documentSelectionAvailable())
  {
    documentNoteSelection->clear();
    applyDocumentSelection();
    return;
  }
  if (project != nullptr)
    project->deselectAllNotes();
}

void PianoRollComponent::applyItemBoxSelection(const std::vector<Note *> &notes)
{
  if (project == nullptr)
    return;
  if (documentSelectionAvailable())
  {
    std::vector<std::pair<Project *, Note *>> pairs;
    pairs.reserve(notes.size());
    for (auto *note : notes)
      if (note != nullptr)
        pairs.push_back({project, note});
    documentNoteSelection->setFromPairs(pairs, *documentNoteIndex);
    applyDocumentSelection();
    return;
  }
  project->deselectAllNotes();
  for (auto *note : notes)
    if (note != nullptr)
      DocumentNoteSelection::setNoteSelected(*project, *note, true);
}

std::vector<Note *> PianoRollComponent::getSelectedNotes() const
{
  if (!project)
    return {};

  std::vector<Note *> selected;
  for (auto &note : project->getNotes())
  {
    if (note.isDeleted())
      continue;
    if (note.isSelected())
      selected.push_back(&note);
  }
  return selected;
}

bool PianoRollComponent::hasDocumentSelection() const
{
  return documentSelectionAvailable() && !documentNoteSelection->isEmpty();
}
