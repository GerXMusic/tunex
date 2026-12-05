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
#include "../States/NoteEditState.h"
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


std::vector<Note *> PianoRollComponent::getResetTargetNotes(Note &note) const
{
  std::vector<Note *> targets{&note};
  if (!project || editMode != EditMode::Select)
    return targets;

  std::vector<Note *> selected;
  for (auto &candidate : project->getNotes())
    if (!candidate.isRest() && candidate.isSelected())
      selected.push_back(&candidate);
  return note.isSelected() && selected.size() > 1 ? selected : targets;
}

bool PianoRollComponent::canGlueTarget(bool next) const
{
  if (!project)
    return false;
  // N3: gluing is a structural edit of one item (it joins a note with its
  // contiguous neighbour of the same item); over a selection that reaches other
  // items it is not offered as a batch.
  if (documentBatchApplies())
    return false;
  // Glue is a per-note structural edit: unlike the sliders it never falls
  // back to "all segments" when there is no selection.
  for (auto *note : getSelectedNotes())
    if (note != nullptr && !note->isRest() &&
        findContiguousNeighbour(*note, next) != nullptr)
      return true;
  return false;
}

bool PianoRollComponent::glueTargetNote(bool next)
{
  if (documentBatchApplies())
  {
    if (onBatchNotice)
      onBatchNotice(TR("notice.batch_item_bound"));
    return false;
  }
  if (!project || !noteSplitter)
    return false;

  for (auto *note : getSelectedNotes())
  {
    if (note == nullptr || note->isRest())
      continue;
    auto *neighbour = findContiguousNeighbour(*note, next);
    if (neighbour == nullptr)
      continue;
    const bool changed = next ? noteSplitter->mergeNotes(note, neighbour)
                              : noteSplitter->mergeNotes(neighbour, note);
    // mergeNotes rebuilds the note list; pointers into it are no longer safe.
    dropTransientNotePointers();
    repaint();
    return changed;
  }
  return false;
}

void PianoRollComponent::resetSelection(NoteRestoreMode mode)
{
  // N3: the resets are one undoable action over one item's notes; over a
  // selection that reaches other items they are refused with a notice instead
  // of restoring a part of it.
  if (documentBatchApplies())
  {
    if (onBatchNotice)
      onBatchNotice(TR("notice.batch_item_bound"));
    return;
  }
  auto selected = getSelectedNotes();
  if (selected.empty())
    return;
  if (mode == NoteRestoreMode::Timing)
  {
    // Timing has its own action (createResetTimingAction); resetNoteTiming
    // also expands the first note to the whole selection.
    resetNoteTiming(*selected.front());
    return;
  }
  // resetNoteEdits expands a note to the whole selection, so the first one is
  // enough and every target receives the same restore.
  resetNoteEdits(*selected.front(), mode);
}

bool PianoRollComponent::mergeSelectedNotes()
{
  // Melodyne disables Merge Notes unless exactly one note is selected.
  auto selected = getSelectedNotes();
  if (selected.size() != 1)
    return false;
  return glueTargetNote(true);
}

bool PianoRollComponent::resetNoteToOriginal(int index)
{
  if (!project)
    return false;
  auto &notes = project->getNotes();
  if (index < 0 || index >= static_cast<int>(notes.size()))
    return false;
  auto &note = notes[static_cast<size_t>(index)];
  if (note.isRest())
    return false;
  resetNoteEdits(note, NoteRestoreMode::All);
  return true;
}

void PianoRollComponent::resetNoteEdits(Note &note, NoteRestoreMode mode)
{  if (!project)
    return;

  const auto targets = getResetTargetNotes(note);
  if (mode == NoteRestoreMode::Amplitude)
  {
    // 0.3.13: a fade is amplitude too. With fades present the reset must
    // re-synthesize the note (the envelope lives in the audio), so it goes
    // through NoteEditState instead of the direct gain multiply.
    const bool hasFades =
        std::any_of(targets.begin(), targets.end(), [](const Note* target) {
          return target != nullptr && target->hasFadeEdits();
        });
    const bool anyAmplitude =
        std::any_of(targets.begin(), targets.end(), [](const Note* target) {
          return target != nullptr &&
                 (target->getVolumeDb() != 0.0f || target->hasFadeEdits());
        });
    if (!anyAmplitude)
      return;
    if (hasFades)
    {
      applyRestoreAction(std::make_unique<ResetNoteEditsAction>(
          *project, targets, /*pitch=*/false, /*formant=*/false,
          /*amplitude=*/true, "Restore Amplitude"));
      return;
    }
    std::vector<float> before, after(targets.size(), 0.0f);
    for (const auto* target : targets) before.push_back(target->getVolumeDb());
    if (before == after) return;
    applyRestoreAction(std::make_unique<AmplitudeAction>(
        *project, targets, before, after, pitchToolController->onAmplitudeEdited,
        "Restore Amplitude"));
    return;
  }

  const bool all = mode == NoteRestoreMode::All;
  applyRestoreAction(std::make_unique<ResetNoteEditsAction>(
      *project, targets, all || mode == NoteRestoreMode::Pitch,
      all || mode == NoteRestoreMode::Formant, all,
      all ? "Restore All Edits" : mode == NoteRestoreMode::Formant
          ? "Restore Formant" : "Restore Pitch",
      all ? createResetTimingAction(note) : nullptr));
}

void PianoRollComponent::applyRestoreAction(std::unique_ptr<UndoableAction> action)
{
  if (!action)
    return;

  // Same order as MainComponent::undo(): drop any transient drawing preview,
  // change the data, record history, then let the shared post-history path
  // refresh the UI and trigger the render.
  cancelPitchDrawingPreview();
  const bool requiresResynthesis = action->requiresAudioResynthesis();
  LOG("history: apply " + action->getName());
  action->redo();
  if (undoManager)
    undoManager->addAction(std::move(action));

  updatePitchToolHandlesFromSelection();
  updatePreviewButtonBounds();

  if (onHistoryActionApplied)
  {
    onHistoryActionApplied(requiresResynthesis);
    return;
  }

  // No host wiring (e.g. a bare component): keep the old behaviour.
  invalidateBasePitchCache();
  if (onPitchEdited)
    onPitchEdited();
  if (requiresResynthesis && onPitchEditFinished)
    onPitchEditFinished();
  repaint();
}

std::unique_ptr<UndoableAction> PianoRollComponent::createResetTimingAction(Note &note)
{
  if (!project)
    return {};

  auto& notes = project->getNotes();
  const auto targets = getResetTargetNotes(note);
  std::unordered_set<Note*> targetSet(targets.begin(), targets.end());
  std::unordered_map<Note*, NoteTimingState> desired;
  auto ensureDesired = [&](Note* candidate) -> NoteTimingState&
  {
    auto [it, inserted] = desired.emplace(
        candidate, NoteTimingState::capture(*candidate));
    juce::ignoreUnused(inserted);
    return it->second;
  };

  // Selected notes restore their own immutable ranges. Shared-boundary
  // companions outside the selection follow the restored selected edge.
  for (auto* target : targets)
  {
    if (!target)
      continue;

    Note* previous = nullptr;
    Note* next = nullptr;
    for (auto& candidate : notes)
    {
      if (&candidate == target || candidate.isRest())
        continue;
      if (candidate.getEndFrame() <= target->getStartFrame() &&
          (!previous || candidate.getEndFrame() > previous->getEndFrame()))
        previous = &candidate;
      if (candidate.getStartFrame() >= target->getEndFrame() &&
          (!next || candidate.getStartFrame() < next->getStartFrame()))
        next = &candidate;
    }

    const bool sharesLeftBoundary =
        previous && previous->getEndFrame() == target->getStartFrame();
    const bool sharesRightBoundary =
        next && next->getStartFrame() == target->getEndFrame();

    auto& targetState = ensureDesired(target);
    targetState.startFrame = target->getSrcStartFrame();
    targetState.endFrame = target->getSrcEndFrame();
    if (sharesLeftBoundary && targetSet.count(previous) == 0)
      ensureDesired(previous).endFrame = targetState.startFrame;
    if (sharesRightBoundary && targetSet.count(next) == 0)
      ensureDesired(next).startFrame = targetState.endFrame;
  }

  std::vector<NoteTimingState> before;
  std::vector<NoteTimingState> after;
  before.reserve(desired.size());
  after.reserve(desired.size());
  for (const auto& [affectedNote, targetState] : desired)
  {
    before.push_back(NoteTimingState::capture(*affectedNote));
    after.push_back(targetState);
  }

  return std::make_unique<TimingAction>(
      *project, std::move(before), std::move(after), "Restore Timing");
}

void PianoRollComponent::resetNoteTiming(Note &note)
{
  applyRestoreAction(createResetTimingAction(note));
}
