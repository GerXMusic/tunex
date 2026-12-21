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
#include "../../../Domain/NoteTransitionJoin.h"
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


std::vector<Note *> PianoRollComponent::getInspectorTargets() const
{
  // N8 (D-348): in track mode the inspector speaks in document terms. The
  // objective is the document selection when there is one, otherwise every
  // visible note of the published index. Both point at the real Notes; this
  // function copies neither the notes nor their edits. It never follows the
  // project a hover left active.
  if (documentSelectionAvailable())
  {
    std::vector<Note *> targets;
    if (!documentNoteSelection->isEmpty())
    {
      targets.reserve(static_cast<size_t>(documentNoteSelection->size()));
      for (const auto &entry : documentNoteSelection->entries())
        if (entry.note != nullptr && !entry.note->isRest() &&
            !entry.note->isDeleted())
          targets.push_back(entry.note);
    }
    else
    {
      targets.reserve(documentNoteIndex->notes.size());
      for (const auto &ref : documentNoteIndex->notes)
        if (ref.note != nullptr && !ref.note->isRest() && !ref.note->isDeleted())
          targets.push_back(ref.note);
    }
    return targets;
  }

  std::vector<Note *> selected, all;
  if (project == nullptr)
    return all;
  for (auto &note : project->getNotes())
  {
    if (note.isRest())
      continue;
    all.push_back(&note);
    if (note.isSelected())
      selected.push_back(&note);
  }
  return selected.empty() ? all : selected;
}

std::vector<Project *> PianoRollComponent::inspectorTargetProjects() const
{
  // N8 (D-348): same order as getInspectorTargets(), same pointers. Needed so
  // Correct Pitch reads each note's own scale instead of the active item's.
  if (documentSelectionAvailable())
  {
    std::vector<Project *> owners;
    if (!documentNoteSelection->isEmpty())
    {
      owners.reserve(static_cast<size_t>(documentNoteSelection->size()));
      for (const auto &entry : documentNoteSelection->entries())
        if (entry.note != nullptr && !entry.note->isRest() &&
            !entry.note->isDeleted())
          owners.push_back(entry.project);
    }
    else
    {
      owners.reserve(documentNoteIndex->notes.size());
      for (const auto &ref : documentNoteIndex->notes)
        if (ref.note != nullptr && !ref.note->isRest() && !ref.note->isDeleted())
          owners.push_back(ref.project);
    }
    return owners;
  }
  return std::vector<Project *>(getInspectorTargets().size(), project);
}

int PianoRollComponent::getInspectorTargetCount() const
{
  return static_cast<int>(getInspectorTargets().size());
}

int PianoRollComponent::getInspectorTargetItemCount() const
{
  // N8 (D-348): "items" are the windows the objective is shown in, the same
  // unit the batch notice uses: three contiguous cuts of one take are three
  // items and one Project.
  if (!documentSelectionAvailable())
    return getInspectorTargets().empty() ? 0 : 1;

  std::vector<juce::String> keys;
  const auto addKey = [&keys](const juce::String &key)
  {
    if (std::find(keys.begin(), keys.end(), key) == keys.end())
      keys.push_back(key);
  };
  if (!documentNoteSelection->isEmpty())
  {
    for (const auto &entry : documentNoteSelection->entries())
      if (entry.note != nullptr && !entry.note->isRest() && !entry.note->isDeleted())
        addKey(entry.regionKey);
  }
  else
  {
    for (const auto &ref : documentNoteIndex->notes)
    {
      if (ref.note == nullptr || ref.note->isRest() || ref.note->isDeleted())
        continue;
      if (ref.regionIndex < 0 || ref.regionIndex >= documentNoteIndex->regionCount())
        continue;
      addKey(documentNoteIndex->regions[static_cast<size_t>(ref.regionIndex)].key);
    }
  }
  return static_cast<int>(keys.size());
}

bool PianoRollComponent::inspectorTargetsAreSelection() const
{
  // N8 (D-348): a non-empty document selection is a selection; the
  // "all visible notes" fallback never is, however many items it reaches.
  if (documentSelectionAvailable())
    return !documentNoteSelection->isEmpty();
  const auto targets = getInspectorTargets();
  return !targets.empty() && targets.front()->isSelected();
}

bool PianoRollComponent::inspectorBatchApplies() const
{
  // N8 (D-348): the objective may be the whole document with nothing selected.
  // Then a gesture needs the batch path as soon as the index has notes outside
  // the active item; with the selection it is the N3 rule (another item).
  if (!documentSelectionAvailable())
    return false;
  if (!documentNoteSelection->isEmpty())
    return documentBatchApplies();
  for (const auto &ref : documentNoteIndex->notes)
    if (ref.project != nullptr && ref.project != project)
      return true;
  return false;
}

float PianoRollComponent::correctionTargetFor(float sourceMidi) const
{
  if (project != nullptr)
    return ScaleUtils::correctionTargetFor(*project, sourceMidi, pitchReferenceHz);
  return ScaleUtils::snapMidiToSemitone(sourceMidi, pitchReferenceHz);
}

float PianoRollComponent::correctionTargetFor(const Project &owner,
                                              float sourceMidi) const
{
  return ScaleUtils::correctionTargetFor(owner, sourceMidi, pitchReferenceHz);
}

std::optional<float> PianoRollComponent::inspectorValueForTarget(
    InspectorParam param, const Note &note, const Project *owner) const
{
  switch (param)
  {
    case InspectorParam::CorrectPitch:
    {
      // Share of the original deviation from the target pitch that has been
      // removed: 0% = as sung, 100% = exactly on the semitone/scale tone. A
      // pitch outside 0-100% shows 0%, which is where a gesture starts from
      // (beginInspectorEdit re-anchors it), so the slider never jumps.
      // N8 (D-348): the reference is the note's own item; a document target may
      // belong to any item of the track.
      const Project *scaleOwner = owner != nullptr ? owner : project;
      if (scaleOwner == nullptr)
        return 0.0f;
      const auto share = ScaleUtils::correctionShare(
          *scaleOwner, note.getLastNonMacroMidiNote(), note.getMidiNote(),
          pitchReferenceHz);
      return share ? *share * 100.0f : 0.0f;
    }
    case InspectorParam::FlattenCurve:
      // 0.3.0 (V1): the percent is the multiplier itself. +100 % is the
      // original contour, 0 % flattens it, -100 % inverts it and +-500 % is
      // 5x with the sign shown. The model keeps the same multiplier (D-225).
      return juce::jlimit(-500.0f, 500.0f, note.getVibrato() * 100.0f);
    case InspectorParam::PitchDrift:
      return juce::jlimit(0.0f, 100.0f, (1.0f - note.getPitchDrift()) * 100.0f);
    case InspectorParam::Formant:
      return note.getFormantShift();
    case InspectorParam::Volume:
      return note.getVolumeDb();
    case InspectorParam::Transition:
      // D-225: Transition requires a selection. With nothing selected the
      // slider shows no value (and is disabled); it never falls back to "all
      // segments" like the other sliders.
      // 0.3.9: the control is 0..100 %, 100 % = kMaxTransitionOutMs (350 ms).
      if (!note.isSelected())
        return std::nullopt;
      return juce::jlimit(
          0.0f, 100.0f,
          static_cast<float>(note.getTransitionOutMs()) * 100.0f /
              static_cast<float>(Note::kMaxTransitionOutMs));
    case InspectorParam::TiltLeft:
      return note.getTiltFineLeft();
    case InspectorParam::TiltRight:
      return note.getTiltFineRight();
    case InspectorParam::Tilt:
      // D-308: the general layer. The body is the centre and the fines are
      // separate controls, so this no longer folds in a "common" part.
      return note.getTilt();
  }
  return std::nullopt;
}

std::optional<float>
PianoRollComponent::getInspectorValue(InspectorParam param) const
{
  const auto targets = getInspectorTargets();
  if (targets.empty())
    return std::nullopt;
  const auto owners = inspectorTargetProjects();
  const Project *owner = owners.empty() ? project : owners.front();
  return inspectorValueForTarget(param, *targets.front(), owner);
}

bool PianoRollComponent::inspectorValueIsMixed(InspectorParam param) const
{
  // N8 (D-348): the row says "—" when the objective's notes disagree. Without
  // this, the first note of the document order would pass for all of them.
  const auto targets = getInspectorTargets();
  if (targets.size() < 2)
    return false;
  const auto owners = inspectorTargetProjects();
  const Project *firstOwner = owners.empty() ? project : owners.front();
  const auto first = inspectorValueForTarget(param, *targets.front(), firstOwner);
  if (!first)
    return false;
  for (size_t i = 1; i < targets.size(); ++i)
  {
    const Project *owner = i < owners.size() ? owners[i] : project;
    const auto value =
        inspectorValueForTarget(param, *targets[i], owner);
    if (value && std::abs(*value - *first) > 1.0e-4f)
      return true;
  }
  return false;
}

void PianoRollComponent::beginInspectorEdit(InspectorParam param)
{
  if (inspectorEditActive)
    endInspectorEdit();
  // N3: Volume needs the active item itself and is applied to that item's
  // audio on release. Transition now supports the same multi-item batch as
  // the other inspector controls (0.5.20).
  // N8 (D-348): the objective may be the whole document, so the item-bound
  // refusal follows the same test as the batch routing below.
  if (inspectorBatchApplies() && param == InspectorParam::Volume)
  {
    if (onBatchNotice)
      onBatchNotice(TR("notice.batch_item_bound"));
    return;
  }
  // D-225: Transition requires an explicit selection; without one it must
  // not fall back to "every segment" (or every visible note in track view).
  if (param == InspectorParam::Transition && !inspectorTargetsAreSelection())
    return;
  inspectorEditProjects.clear();
  inspectorEditNotes.clear();
  inspectorBatchBefore.clear();
  if (inspectorBatchApplies())
  {
    // One gesture over the whole document objective: every note with its own
    // item, in (region, note) order. With no selection that objective is every
    // visible note of the index (D-348), not just the active item.
    for (const auto &target : documentBatchTargets())
      if (target.project != nullptr && target.note != nullptr &&
          !target.note->isRest() && !target.note->isDeleted() &&
          (param != InspectorParam::Transition ||
           noteTransitionJoin::outgoingJoinNote(*target.project,
                                                *target.note) != nullptr))
      {
        inspectorEditNotes.push_back(target.note);
        inspectorEditProjects.push_back(target.project);
      }
    if (inspectorEditNotes.empty())
      return;
    // N4: the exact values before the gesture, per item, for the single undo
    // step. Captured before the Correct Pitch reference is re-anchored below.
    std::vector<Project *> owners;
    for (auto *owner : inspectorEditProjects)
      if (std::find(owners.begin(), owners.end(), owner) == owners.end())
        owners.push_back(owner);
    // N5 (D-345): the gesture is refused before it writes when one of its items
    // cannot ask for its render yet: applied mute it would be worse than not
    // applied (D-247).
    if (!batchRenderPathAvailable(owners))
    {
      inspectorEditNotes.clear();
      inspectorEditProjects.clear();
      inspectorBatchBefore.clear();
      if (onBatchNotice)
        onBatchNotice(TR("notice.batch_render_pending"));
      return;
    }
    inspectorBatchBefore = documentNoteBatch::captureStates(owners);
  }
  else
  {
    inspectorEditNotes = getInspectorTargets();
    if (param == InspectorParam::Transition)
    {
      std::vector<Note *> joinTargets;
      for (auto *note : inspectorEditNotes)
        if (note != nullptr && project != nullptr &&
            noteTransitionJoin::outgoingJoinNote(*project, *note) != nullptr)
          joinTargets.push_back(note);
      inspectorEditNotes = std::move(joinTargets);
    } 
  }
  if (inspectorEditNotes.empty())
    return;
  inspectorEditActive = true;
  inspectorEditParam = param;
  inspectorEditOldParams.clear();
  inspectorEditSourceMidi.clear();
  for (size_t i = 0; i < inspectorEditNotes.size(); ++i)
  {
    auto *note = inspectorEditNotes[i];
    const Project &owner = inspectorOwner(i);
    inspectorEditOldParams.push_back(TransformParams::fromNote(*note));
    // A pitch that is not a 0-100% correction of its reference (older
    // projects, pitch drawing) starts over from where it is, so the slider
    // never jumps. The undo step restores the old reference.
    if (param == InspectorParam::CorrectPitch &&
        !ScaleUtils::correctionShare(owner, note->getLastNonMacroMidiNote(),
                                     note->getMidiNote(), pitchReferenceHz))
      NotePitch::setCorrectionSource(*note, note->getMidiNote());
    inspectorEditSourceMidi.push_back(note->getLastNonMacroMidiNote());
  }
}

void PianoRollComponent::setInspectorEditValue(float value)
{
  if (!inspectorEditActive)
    return;
  const bool batch = !inspectorEditProjects.empty();
  if (!batch && project == nullptr)
    return;

  int minFrame = std::numeric_limits<int>::max();
  int maxFrame = std::numeric_limits<int>::min();
  for (size_t i = 0; i < inspectorEditNotes.size(); ++i)
  {
    auto *note = inspectorEditNotes[i];
    // N3: each note is edited against its own item, so one gesture can span
    // the whole document selection.
    const Project &owner = inspectorOwner(i);
    switch (inspectorEditParam)
    {
      case InspectorParam::CorrectPitch:
      {
        const float source = inspectorEditSourceMidi[i];
        const float target = correctionTargetFor(owner, source);
        NotePitch::applyCorrection(
            *note, target + (source - target) * (1.0f - value / 100.0f));
        break;
      }
      case InspectorParam::FlattenCurve:
        // 0.3.0 (V1): percent/100 is the modulation multiplier.
        note->setVibrato(value / 100.0f);
        break;
      case InspectorParam::PitchDrift:
        note->setPitchDrift(1.0f - value / 100.0f);
        break;
      case InspectorParam::Formant:
        note->setFormantShift(value);
        break;
      case InspectorParam::Volume:
        // Gain is applied to the audio once, on release (AmplitudeAction).
        note->setVolumeDb(value);
        break;
      case InspectorParam::Transition:
      {
        if (noteTransitionJoin::outgoingJoinNote(owner, *note) == nullptr)
          continue;
        // 0.3.9: the UI value is a percentage; the model keeps milliseconds.
        const int ms = juce::roundToInt(
            juce::jlimit(0.0f, 100.0f, value) * 0.01f *
            static_cast<float>(Note::kMaxTransitionOutMs));
        note->setTransitionOutMs(ms);
        // 0.3.0 (V5): a transition edited now uses the more marked share;
        // clearing it drops back to the legacy law. Projects that were only
        // opened keep mix 0 and therefore their exact old sound.
        note->setTransitionMix(ms > 0 ? Note::kNewTransitionBlendShare : 0.0f);
        break;
      }
      case InspectorParam::TiltLeft:
        // D-308: each control writes only its own layer. The left fine moves
        // the edge->centre half; the right half is untouched.
        note->setTiltFineLeft(value);
        break;
      case InspectorParam::TiltRight:
        note->setTiltFineRight(value);
        break;
      case InspectorParam::Tilt:
        // D-308: the general layer (left = centre + value, right = centre -
        // value). The body and the fines stay where they are.
        note->setTilt(value);
        break;
    }
    note->markDirty();
    minFrame = std::min(minFrame, note->getStartFrame());
    maxFrame = std::max(maxFrame, note->getEndFrame());
  }

  if (inspectorEditParam == InspectorParam::Transition)
  {
    // D-225/0.5.20: the transition belongs to the union with the NEXT note.
    // Both sides must be rebuilt from their source contour before the join
    // smoother runs; rebuilding only the left note would leave the right
    // note's old smoothing baked in. In a batch each owner project is rebuilt
    // with its own left and right notes, including unselected right sides.
    std::vector<Project *> owners;
    std::vector<std::vector<Note *>> groups;
    for (size_t i = 0; i < inspectorEditNotes.size(); ++i)
    {
      Note *note = inspectorEditNotes[i];
      if (note == nullptr)
        continue;
      Project *owner = i < inspectorEditProjects.size()
                           ? inspectorEditProjects[i]
                           : project;
      if (owner == nullptr)
        continue;
      auto found = std::find(owners.begin(), owners.end(), owner);
      if (found == owners.end())
      {
        owners.push_back(owner);
        groups.push_back({});
        found = owners.end() - 1;
      }
      auto &affected = groups[static_cast<size_t>(found - owners.begin())];
      if (std::find(affected.begin(), affected.end(), note) == affected.end())
        affected.push_back(note);
      if (auto *right = noteTransitionJoin::outgoingJoinNote(*owner, *note))
        if (std::find(affected.begin(), affected.end(), right) ==
            affected.end())
          affected.push_back(right);
    }
    bool activeTouched = false;
    for (size_t group = 0; group < owners.size(); ++group)
    {
      Project *owner = owners[group];
      auto &affected = groups[group];
      int first = std::numeric_limits<int>::max();
      int last = std::numeric_limits<int>::min();
      for (auto *note : affected)
      {
        note->markDirty();
        first = std::min(first, note->getStartFrame());
        last = std::max(last, note->getEndFrame());
      }
      if (first < last)
      {
        PitchCurveProcessor::rebuildDeltaForNotes(*owner, affected);
        owner->markNoteEditDirtyRange(first, last);
      }
      if (owner == project)
        activeTouched = true;
    }
    invalidateBasePitchCache();
    if (activeTouched && onPitchEdited)
      onPitchEdited();
  }
  else if (inspectorEditParam != InspectorParam::Volume)
  {
    // D-308: the base no longer depends on the tilt (the body is the centre
    // and the three layers live in the delta), so every pitch preview is a
    // delta rebuild. In a batch every item rebuilds its own notes.
    if (batch)
    {
      std::vector<Project *> owners;
      std::vector<std::vector<Note *>> groups;
      for (size_t i = 0; i < inspectorEditNotes.size(); ++i)
      {
        auto *owner = inspectorEditProjects[i];
        auto found = std::find(owners.begin(), owners.end(), owner);
        if (found == owners.end())
        {
          owners.push_back(owner);
          groups.push_back({});
          found = owners.end() - 1;
        }
        groups[static_cast<size_t>(found - owners.begin())]
            .push_back(inspectorEditNotes[i]);
      }
      for (size_t group = 0; group < owners.size(); ++group)
      {
        int first = std::numeric_limits<int>::max();
        int last = std::numeric_limits<int>::min();
        for (auto *note : groups[group])
        {
          first = std::min(first, note->getStartFrame());
          last = std::max(last, note->getEndFrame());
        }
        PitchCurveProcessor::rebuildDeltaForNotes(*owners[group], groups[group]);
        owners[group]->markNoteEditDirtyRange(first, last);
      }
    }
    else
    {
      PitchCurveProcessor::rebuildDeltaForNotes(*project, inspectorEditNotes);
      project->markNoteEditDirtyRange(minFrame, maxFrame);
    }
    invalidateBasePitchCache();
    if (onPitchEdited)
      onPitchEdited();
  }
  repaint();
}

void PianoRollComponent::endInspectorEdit()
{
  if (!inspectorEditActive)
    return;
  inspectorEditActive = false;
  auto notes = std::move(inspectorEditNotes);
  auto projects = std::move(inspectorEditProjects);
  auto oldParams = std::move(inspectorEditOldParams);
  inspectorEditSourceMidi.clear();
  inspectorEditNotes.clear();
  inspectorEditProjects.clear();
  // N3: a gesture over the document selection carries one item per note; the
  // classic one carries none and everything belongs to the active project.
  const bool batch = !projects.empty();
  if (notes.empty() || (!batch && project == nullptr))
  {
    inspectorBatchBefore.clear();
    return;
  }
  // References as they were before the gesture (beginInspectorEdit may have
  // re-anchored them).
  std::vector<float> oldSource;
  for (const auto &params : oldParams)
    oldSource.push_back(params.correctionSource);

  if (inspectorEditParam == InspectorParam::Volume)
  {
    if (batch)
      return; // refused at begin: it needs the active item
    std::vector<float> before, after;
    for (size_t i = 0; i < notes.size(); ++i)
    {
      before.push_back(oldParams[i].volumeDb);
      after.push_back(notes[i]->getVolumeDb());
    }
    if (before == after)
      return;
    auto action = std::make_unique<AmplitudeAction>(
        *project, notes, before, after, pitchToolController->onAmplitudeEdited,
        "Change Volume");
    action->redo();
    if (undoManager)
      undoManager->addAction(std::move(action));
    return;
  }

  std::vector<TransformParams> newParams;
  std::vector<float> newSource;
  bool changed = false;
  for (size_t i = 0; i < notes.size(); ++i)
  {
    newParams.push_back(TransformParams::fromNote(*notes[i]));
    newSource.push_back(notes[i]->getLastNonMacroMidiNote());
    // A re-anchored reference alone is not an edit.
    auto compared = newParams.back();
    compared.correctionSource = oldParams[i].correctionSource;
    changed |= !(compared == oldParams[i]);
  }
  if (!changed)
  {
    for (size_t i = 0; i < notes.size(); ++i)
      NotePitch::setCorrectionSource(*notes[i], oldParams[i].correctionSource);
    inspectorBatchBefore.clear();
    return;
  }

  std::vector<Project *> owners;
  if (batch)
  {
    const bool transition =
        inspectorEditParam == InspectorParam::Transition;
    for (size_t i = 0; i < notes.size(); ++i)
    {
      auto *owner = projects[i];
      if (std::find(owners.begin(), owners.end(), owner) == owners.end())
        owners.push_back(owner);
      notes[i]->markSynthDirty();
      if (transition && owner != nullptr)
        if (auto *right = noteTransitionJoin::outgoingJoinNote(*owner, *notes[i]))
          right->markSynthDirty();
    }
    for (auto *owner : owners)
    {
      std::vector<Note *> group;
      int first = std::numeric_limits<int>::max();
      int last = std::numeric_limits<int>::min();
      for (size_t i = 0; i < notes.size(); ++i)
        if (projects[i] == owner)
        {
          group.push_back(notes[i]);
          first = std::min(first, notes[i]->getStartFrame());
          last = std::max(last, notes[i]->getEndFrame());
          if (transition && owner != nullptr)
            if (auto *right =
                    noteTransitionJoin::outgoingJoinNote(*owner, *notes[i]))
              last = std::max(last, right->getEndFrame());
        }
      PitchCurveProcessor::rebuildBaseFromNotes(*owner);
      owner->markNoteEditDirtyRange(first, last);
    }
  }
  else
  {
    const bool transition =
        inspectorEditParam == InspectorParam::Transition;
    int minFrame = std::numeric_limits<int>::max();
    int maxFrame = std::numeric_limits<int>::min();
    for (auto *note : notes)
    {
      note->markSynthDirty();
      minFrame = std::min(minFrame, note->getStartFrame());
      maxFrame = std::max(maxFrame, note->getEndFrame());
      if (transition && project != nullptr)
        if (auto *right =
                noteTransitionJoin::outgoingJoinNote(*project, *note))
        {
          right->markSynthDirty();
          maxFrame = std::max(maxFrame, right->getEndFrame());
        }
    }
    PitchCurveProcessor::rebuildBaseFromNotes(*project);
    project->markNoteEditDirtyRange(minFrame, maxFrame);
  }
  invalidateBasePitchCache();

  // Indexed by InspectorParam: every new parameter must get its name here, or
  // the cast below reads past the table and the undo action is built from a
  // garbage pointer (crash on slider release). The static_assert keeps the two
  // lists in sync at compile time.
  static const char *names[] = {"Correct Pitch", "Flatten Curve", "Pitch Drift",
                                "Shift Formant", "Change Volume", "Transition",
                                "Tilt Left", "Tilt Right", "Tilt"};
  static_assert(sizeof(names) / sizeof(names[0]) ==
                    static_cast<size_t>(InspectorParam::Tilt) + 1,
                "undo name table out of sync with InspectorParam");
  // N4 (D-344): a gesture that crossed items is ONE document-level undo step:
  // the record captured at beginInspectorEdit holds the values of every note of
  // every item, so one Ctrl+Z puts all of them back and Ctrl+Y redoes it. The
  // single-item gesture keeps its own InspectorEditAction (same values, one
  // project).
  if (!batch && undoManager)
    undoManager->addAction(std::make_unique<InspectorEditAction>(
        project, notes, oldParams, newParams, oldSource, newSource,
        names[static_cast<int>(inspectorEditParam)]));

  if (batch)
  {
    auto changes = documentNoteBatch::changedSince(inspectorBatchBefore);
    inspectorBatchBefore.clear();
    if (!changes.empty() && undoManager)
    {
      auto safe = juce::Component::SafePointer<PianoRollComponent>(this);
      auto notifyLater = [safe](const std::vector<Project *> &touched)
      {
        if (!safe)
          return;
        safe->notifyBatchProjects(touched);
        safe->repaint();
      };
      undoManager->addAction(
          std::make_unique<documentNoteBatch::DocumentBatchAction>(
              std::move(changes), std::move(notifyLater),
              names[static_cast<int>(inspectorEditParam)]));
    }
    notifyBatchProjects(owners);
    repaint();
    announceBatchApplied(static_cast<int>(notes.size()),
                         documentBatchItemCount(documentBatchTargets()));
    return;
  }

  if (onPitchEdited)
    onPitchEdited();
  if (onPitchEditFinished)
    onPitchEditFinished();
  repaint();
}
