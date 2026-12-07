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


bool PianoRollComponent::nudgeSelectedNotesBySemitones(int semitoneDelta)
{
  if (semitoneDelta == 0)
    return false;

  if (documentBatchApplies())
    return applyDocumentBatch(
        "Nudge Pitch",
        [semitoneDelta](const std::vector<documentNoteBatch::Target> &targets)
        {
          return documentNoteBatch::shiftPitch(
              targets, [semitoneDelta](const Project &, const Note &)
              { return std::optional<float>(static_cast<float>(semitoneDelta)); });
        });

  if (project == nullptr)
    return false;

  return shiftNotesBySemitones(
      project->getSelectedNotes(), [semitoneDelta](const Note &)
      { return std::optional<float>(static_cast<float>(semitoneDelta)); });
}

bool PianoRollComponent::nudgeSelectedNotesToNextPitch(int direction)
{
  if (direction == 0)
    return false;

  const float reference = ScaleUtils::getReferenceOffsetSemitones(pitchReferenceHz);
  const auto shiftFor = [=](const Project &owner, const Note &note)
      -> std::optional<float>
  {
    const ScaleMode mode = owner.getPreferredScaleMode();
    const int root = owner.getScaleRootNote();
    const bool useScale = owner.getDragSnapMode() == DragSnapMode::Scale &&
                          mode != ScaleMode::None && mode != ScaleMode::Chromatic &&
                          root >= 0;
    // Absolute: step from the nearest semitone (or scale tone) so the
    // segment lands exactly on the next one.
    const float adjusted = note.getAdjustedMidiNote();
    int target = static_cast<int>(std::round(adjusted - reference)) + direction;
    if (useScale)
      for (int guard = 0;
           guard < 12 && !ScaleUtils::isPitchClassInScale(mode, target, root);
           ++guard)
        target += direction;
    return std::optional<float>(static_cast<float>(target) + reference - adjusted);
  };

  // N3: the batch reads the scale of each note's own item, not the active one.
  // N4: the whole batch is one undo step.
  if (documentBatchApplies())
    return applyDocumentBatch(
        "Nudge Pitch",
        [&shiftFor](const std::vector<documentNoteBatch::Target> &targets)
        { return documentNoteBatch::shiftPitch(targets, shiftFor); });

  if (project == nullptr)
    return false;

  Project *const owner = project;
  return shiftNotesBySemitones(
      project->getSelectedNotes(),
      [&shiftFor, owner](const Note &note)
      { return shiftFor(*owner, note); });
}

bool PianoRollComponent::nudgeSelectedNotesByCents(int cents)
{
  if (cents == 0)
    return false;

  if (documentBatchApplies())
    return applyDocumentBatch(
        "Nudge Pitch",
        [cents](const std::vector<documentNoteBatch::Target> &targets)
        {
          return documentNoteBatch::shiftPitch(
              targets, [cents](const Project &, const Note &)
              { return std::optional<float>(static_cast<float>(cents) / 100.0f); });
        });

  if (project == nullptr)
    return false;

  return shiftNotesBySemitones(
      project->getSelectedNotes(), [cents](const Note &)
      { return std::optional<float>(static_cast<float>(cents) / 100.0f); });
}

bool PianoRollComponent::quantizeTimeSelection(int strengthPercent)
{
  // The visible grid is the reference: tempo, beat signature and subdivision
  // already come from the host (updateHostTimelineState).
  const double gridSeconds = getTimelineGridSeconds();

  // N3: with a selection that reaches other items, every item is quantized
  // against the same host grid (its phase comes from the window offset), and
  // the whole operation is refused if any item's plan is unsafe.
  // N4: one Ctrl+Z undoes the whole quantize, neighbours included.
  if (documentBatchApplies())
  {
    if (gridSeconds <= 1.0e-9)
      return false;
    return applyDocumentBatch(
        "Quantize Time",
        [gridSeconds, strengthPercent](
            const std::vector<documentNoteBatch::Target> &targets)
        {
          return documentNoteBatch::quantize(targets, gridSeconds,
                                             strengthPercent);
        });
  }

  if (project == nullptr)
    return false;

  if (gridSeconds <= 1.0e-9)
    return false;

  // An empty selection means "every note", the same convention the harmony
  // macros use.
  auto selected = getSelectedNotes();
  std::unordered_set<const Note *> selectedSet(selected.begin(), selected.end());

  auto &notes = project->getNotes();
  std::vector<timingQuantize::Span> spans;
  spans.reserve(notes.size());
  for (auto &note : notes)
    spans.push_back({note.getStartFrame(), note.getEndFrame(),
                     !note.isRest() && !selectedSet.empty() &&
                         selectedSet.count(&note) > 0});

  if (selectedSet.empty())
    for (size_t i = 0; i < notes.size(); ++i)
      spans[i].selected = !notes[i].isRest();

  const double gridFrames =
      gridSeconds * static_cast<double>(SAMPLE_RATE) / static_cast<double>(HOP_SIZE);
  std::vector<timingQuantize::Span> quantized;
  if (!timingQuantize::quantizeSpans(spans, gridFrames, strengthPercent,
                                     quantized))
    return false;

  std::vector<NoteTimingState> before;
  std::vector<NoteTimingState> after;
  for (size_t i = 0; i < notes.size(); ++i)
  {
    if (spans[i].startFrame == quantized[i].startFrame &&
        spans[i].endFrame == quantized[i].endFrame)
      continue;
    before.push_back(NoteTimingState::capture(notes[i]));
    after.push_back({&notes[i], quantized[i].startFrame, quantized[i].endFrame});
  }

  if (before.empty())
    return false;

  applyNoteTimingStates(*project, after);
  invalidateBasePitchCache();
  if (undoManager)
    undoManager->addAction(
        std::make_unique<TimingAction>(*project, before, after));
  if (onPitchEditFinished)
    onPitchEditFinished();
  repaint();
  return true;
}

bool PianoRollComponent::setMutedForNotes(const std::vector<Note *> &notes,
                                          bool muted)
{
  // N3: when the caller passed exactly the active item's part of a document
  // selection, the action is the whole selection, each note in its own item.
  // With a single clicked note that is not in the selection, nothing changes:
  // it stays the one-note action it always was.
  if (documentBatchApplies())
  {
    const auto activeSelected = getSelectedNotes();
    const bool callerMeantSelection =
        notes.size() == activeSelected.size() &&
        std::all_of(notes.begin(), notes.end(),
                    [&activeSelected](const Note *note)
                    {
                      return std::find(activeSelected.begin(),
                                       activeSelected.end(),
                                       note) != activeSelected.end();
                    });
    if (callerMeantSelection)
      return applyDocumentBatch(
          muted ? "Mute Notes" : "Unmute Notes",
          [muted](const std::vector<documentNoteBatch::Target> &targets)
          { return documentNoteBatch::setMuted(targets, muted); });
  }

  if (project == nullptr || notes.empty())
    return false;

  std::vector<NoteMuteAction::Entry> entries;
  entries.reserve(notes.size());
  int dirtyStart = notes.front()->getStartFrame();
  int dirtyEnd = notes.front()->getEndFrame();
  for (auto *note : notes)
  {
    if (note == nullptr || note->isMuted() == muted)
      continue;
    entries.push_back({note, note->isMuted(), muted});
    note->setMuted(muted);
    note->markDirty();
    note->markSynthDirty();
    dirtyStart = std::min(dirtyStart, note->getStartFrame());
    dirtyEnd = std::max(dirtyEnd, note->getEndFrame());
  }
  if (entries.empty())
    return false;

  const int frameCount = project->getAudioData().getNumFrames();
  project->setF0DirtyRange(std::max(0, dirtyStart - 24),
                           std::min(frameCount, dirtyEnd + 24));
  project->setModified(true);

  if (undoManager)
    undoManager->addAction(
        std::make_unique<NoteMuteAction>(*project, std::move(entries)));
  if (onPitchEditFinished)
    onPitchEditFinished();
  repaint();
  return true;
}

bool PianoRollComponent::deleteSelection()
{
  // N3: one delete over the document selection, each note in its own item.
  // N4: the tombstones of every item go back with one Ctrl+Z.
  if (documentBatchApplies())
    return applyDocumentBatch(
        "Delete Notes",
        [](const std::vector<documentNoteBatch::Target> &targets)
        { return documentNoteBatch::deleteNotes(targets); });

  if (project == nullptr)
    return false;

  auto selected = getSelectedNotes();
  if (selected.empty())
    return false;

  std::vector<NoteDeleteAction::Entry> entries;
  entries.reserve(selected.size());
  int dirtyStart = -1;
  int dirtyEnd = -1;
  for (auto *note : selected)
  {
    if (note == nullptr || note->isRest() || note->isDeleted())
      continue;
    NoteDeleteAction::Entry entry{note, note->isDeleted(), note->isRest(),
                                  note->isSelected(), /*afterDeleted=*/true,
                                  /*afterRest=*/true, /*afterSelected=*/false};
    entries.push_back(entry);
    note->setDeleted(true);
    note->setRest(true);
    DocumentNoteSelection::setNoteSelected(*project, *note, false);
    note->markDirty();
    note->markSynthDirty();
    dirtyStart = dirtyStart < 0 ? note->getStartFrame()
                               : std::min(dirtyStart, note->getStartFrame());
    dirtyEnd = dirtyEnd < 0 ? note->getEndFrame()
                            : std::max(dirtyEnd, note->getEndFrame());
  }
  if (entries.empty())
    return false;

  if (dirtyEnd > dirtyStart)
  {
    const int frameCount = project->getAudioData().getNumFrames();
    project->setF0DirtyRange(std::max(0, dirtyStart - 24),
                             std::min(frameCount, dirtyEnd + 24));
  }
  project->setModified(true);

  if (undoManager)
    undoManager->addAction(
        std::make_unique<NoteDeleteAction>(*project, std::move(entries)));
  if (onPitchEditFinished)
    onPitchEditFinished();
  repaint();
  return true;
}

bool PianoRollComponent::separateSibilantsFromSelection()
{
  if (project == nullptr || noteSplitter == nullptr)
    return false;

  const auto &audio = project->getAudioData();
  const int totalSamples = audio.waveform.getNumSamples();
  if (totalSamples <= 0 || audio.voicedMask.empty())
    return false;
  const float *samples = audio.waveform.getReadPointer(0);
  if (samples == nullptr)
    return false;
  const int totalFrames =
      std::max(static_cast<int>(audio.voicedMask.size()),
               std::max(static_cast<int>(audio.f0.size()),
                        static_cast<int>(audio.basePitch.size())));

  // D-459: the macro edits the whole selection, or every note of the item when
  // there is no selection, like the other macros. Until 0.4.12 it only looked
  // at the first selected note, so it worked «note by note» and never as a
  // macro. The jobs are collected first: a split inserts into the note vector
  // and reallocates it.
  auto candidates = getSelectedNotes();
  if (candidates.empty())
    for (auto &note : project->getNotes())
      if (!note.isRest() && !note.isDeleted())
        candidates.push_back(&note);

  struct Job
  {
    int noteStart;
    int cutFrame;
  };
  std::vector<Job> jobs;
  for (const Note *note : candidates)
  {
    if (note == nullptr || note->isRest() || note->isDeleted())
      continue;

    const int srcStart = note->getSrcStartFrame();
    const int srcEnd = std::min(note->getSrcEndFrame(), totalFrames);
    if (srcEnd - srcStart < 6)
      continue;

    // A note that is only an «s» is not split; the macro is for vowel + s.
    int voiced = 0;
    for (int frame = srcStart; frame < srcEnd; ++frame)
      if (frame < static_cast<int>(audio.voicedMask.size()) &&
          audio.voicedMask[static_cast<size_t>(frame)])
        ++voiced;
    if (voiced < (srcEnd - srcStart) / 3)
      continue;

    // Same acoustic rule the hatch uses (D-458): sibilant starts frame by
    // frame regardless of the zoom.
    const int sibilantSource = VisualWaveformEnvelope::findSibilantRunStart(
        samples, totalSamples, HOP_SIZE, audio.voicedMask, srcStart + 2,
        srcEnd - 2);
    if (sibilantSource < 0)
      continue;

    // Source frame -> destination frame with the same linear map the curve and
    // the synthesis use. Using the source frame as a destination frame cut a
    // moved or shortened note ~90 ms late and left a piece of the «s» in the
    // body.
    const int dstStart = note->getStartFrame();
    const int dstEnd = note->getEndFrame();
    const int dstLength = std::max(1, dstEnd - dstStart);
    const int srcLength = std::max(1, note->getSrcEndFrame() - srcStart);
    int cutFrame = dstStart + static_cast<int>(std::lround(
                                static_cast<double>(sibilantSource - srcStart) *
                                static_cast<double>(dstLength) /
                                static_cast<double>(srcLength)));
    if (cutFrame <= dstStart || cutFrame >= dstEnd)
      continue;
    jobs.push_back({dstStart, cutFrame});
  }

  if (jobs.empty())
    return false;

  std::vector<NoteSplitBatchAction::Entry> entries;
  for (const auto &job : jobs)
  {
    Note *note = nullptr;
    for (auto &candidate : project->getNotes())
      if (!candidate.isRest() && candidate.getStartFrame() == job.noteStart)
      {
        note = &candidate;
        break;
      }
    if (note == nullptr)
      continue;

    Note original = *note;
    if (!noteSplitter->splitNoteAtFrame(note, job.cutFrame, false))
      continue;

    Note *first = nullptr;
    Note *second = nullptr;
    for (auto &candidate : project->getNotes())
    {
      if (candidate.getStartFrame() == job.noteStart)
        first = &candidate;
      if (candidate.getStartFrame() == job.cutFrame)
        second = &candidate;
    }
    if (first == nullptr || second == nullptr)
      continue;
    entries.push_back({original, *first, *second});
  }

  if (entries.empty())
    return false;

  // D-459: one gesture, one Ctrl+Z, one render request.
  if (undoManager)
    undoManager->addAction(
        std::make_unique<NoteSplitBatchAction>(project, std::move(entries)));

  invalidateBasePitchCache();
  project->setModified(true);
  if (onPitchEdited)
    onPitchEdited();
  if (onPitchEditFinished)
    onPitchEditFinished();
  repaint();
  return true;
}

bool PianoRollComponent::muteSelection()
{
  // N3: the whole document selection, toggled on its own notes.
  if (documentBatchApplies())
  {
    bool allMuted = true;
    for (const auto &target : documentBatchTargets())
      if (target.note != nullptr)
        allMuted = allMuted && target.note->isMuted();
    const bool mute = !allMuted;
    return applyDocumentBatch(
        mute ? "Mute Notes" : "Unmute Notes",
        [mute](const std::vector<documentNoteBatch::Target> &targets)
        { return documentNoteBatch::setMuted(targets, mute); });
  }

  if (project == nullptr)
    return false;

  auto selected = getSelectedNotes();
  if (selected.empty())
    return false;

  bool allMuted = true;
  for (const auto *note : selected)
    allMuted = allMuted && note->isMuted();
  return setMutedForNotes(selected, ! allMuted);
}

HarmonyUtils::Result PianoRollComponent::applyHarmonyInterval(
    HarmonyUtils::Interval interval, bool up)
{
  if (project == nullptr)
    return HarmonyUtils::Result::NoNotes;

  // N3: harmony is not a batch operation yet, and its "empty selection means
  // every note" fallback must never fire when the selection is in other items:
  // it would transpose the whole active item instead.
  if (documentBatchApplies())
  {
    if (onBatchNotice)
      onBatchNotice(TR("notice.batch_item_bound"));
    return HarmonyUtils::Result::NoNotes;
  }

  // Harmony follows the project key even when drag-snap is set to chromatic.
  const ScaleMode keyMode = project->getPreferredScaleMode();
  const int keyRoot = project->getScaleRootNote();
  if (interval != HarmonyUtils::Interval::Octave &&
      !HarmonyUtils::supportsDiatonicIntervals(keyMode, keyRoot))
    return HarmonyUtils::Result::ScaleUnsupported;

  // One click should turn a duplicated lead track into a harmony line, so an
  // empty selection means "every note".
  auto targets = project->getSelectedNotes();
  if (targets.empty())
    for (auto &note : project->getNotes())
      targets.push_back(&note);

  const int referenceHz = pitchReferenceHz;
  int outOfRangeCount = 0;
  const bool moved = shiftNotesBySemitones(
      targets,
      [interval, up, keyMode, keyRoot, referenceHz,
       &outOfRangeCount](const Note &note) -> std::optional<float>
      {
        const float adjustedMidi = note.getAdjustedMidiNote();
        const auto shift = HarmonyUtils::intervalShiftSemitones(
            adjustedMidi, interval, up, keyMode, keyRoot, referenceHz);
        if (!shift)
          return std::nullopt;

        // Clamping at the editor's range would land on an arbitrary,
        // possibly out-of-key pitch, so such notes stay where they are.
        const float target = adjustedMidi + static_cast<float>(*shift);
        if (target < static_cast<float>(MIN_MIDI_NOTE) ||
            target > static_cast<float>(MAX_MIDI_NOTE))
        {
          ++outOfRangeCount;
          return std::nullopt;
        }
        return static_cast<float>(*shift);
      });

  if (outOfRangeCount > 0)
    return moved ? HarmonyUtils::Result::PartlyOutOfRange
                 : HarmonyUtils::Result::OutOfRange;
  return moved ? HarmonyUtils::Result::Applied : HarmonyUtils::Result::NoNotes;
}

bool PianoRollComponent::shiftNotesBySemitones(
    const std::vector<Note *> &targets,
    const std::function<std::optional<float>(const Note &)> &shiftForNote)
{
  if (project == nullptr || targets.empty())
    return false;

  const auto &selectedNotes = targets;

  constexpr float minMidi = static_cast<float>(MIN_MIDI_NOTE);
  constexpr float maxMidi = static_cast<float>(MAX_MIDI_NOTE);

  std::vector<Note *> notesToMove;
  std::vector<float> oldMidis;
  std::vector<float> newMidis;
  // Harmony and arrow-key moves keep the Correct Pitch reference (see
  // NotePitch).
  std::vector<float> oldSources;
  std::vector<float> newSources;
  notesToMove.reserve(selectedNotes.size());
  oldMidis.reserve(selectedNotes.size());
  newMidis.reserve(selectedNotes.size());

  int dirtyStartFrame = std::numeric_limits<int>::max();
  int dirtyEndFrame = std::numeric_limits<int>::min();

  for (auto *note : selectedNotes)
  {
    if (!note || note->isRest())
      continue;

    const auto semitoneDelta = shiftForNote(*note);
    if (!semitoneDelta)
      continue;

    // N3: the clamp and the carried reference are NotePitch::editTarget's, the
    // same function the document-level batch uses, so a selection gives the
    // same values whether it is edited one item at a time or all at once.
    const auto edit = NotePitch::editTarget(*project, *note, *semitoneDelta,
                                            minMidi, maxMidi);
    if (!edit)
      continue;

    notesToMove.push_back(note);
    oldMidis.push_back(note->getMidiNote());
    newMidis.push_back(edit->midi);
    oldSources.push_back(note->getLastNonMacroMidiNote());
    newSources.push_back(edit->source);
    dirtyStartFrame = std::min(dirtyStartFrame, note->getStartFrame());
    dirtyEndFrame = std::max(dirtyEndFrame, note->getEndFrame());
  }

  if (notesToMove.empty())
    return false;

  auto rebuildAndNotify =
      [this, dirtyStartFrame, dirtyEndFrame](const std::vector<Note *> &)
  {
    if (project == nullptr)
      return;

    PitchCurveProcessor::rebuildBaseFromNotes(*project);
    invalidateBasePitchCache();

    project->markNoteEditDirtyRange(dirtyStartFrame, dirtyEndFrame);

    if (onPitchEdited)
      onPitchEdited();
    if (onPitchEditFinished)
      onPitchEditFinished();

    repaint();
  };

  if (undoManager)
  {
    auto *projectPtr = project;
    auto action = std::make_unique<MultiNoteMidiNudgeAction>(
        notesToMove, oldMidis, newMidis,
        [projectPtr, dirtyStartFrame,
         dirtyEndFrame](const std::vector<Note *> &notes)
        {
          if (!projectPtr)
            return;
          PitchCurveProcessor::rebuildBaseFromNotes(*projectPtr);
          for (auto *note : notes)
            if (note)
              note->markSynthDirty();
          projectPtr->markNoteEditDirtyRange(dirtyStartFrame, dirtyEndFrame);
        },
        oldSources, newSources);
    undoManager->addAction(std::move(action));
  }

  for (size_t i = 0; i < notesToMove.size(); ++i)
  {
    NotePitch::restore(*notesToMove[i], newMidis[i], newSources[i]);
    notesToMove[i]->markDirty();
    notesToMove[i]->markSynthDirty();
  }

  rebuildAndNotify(notesToMove);
  return true;
}
