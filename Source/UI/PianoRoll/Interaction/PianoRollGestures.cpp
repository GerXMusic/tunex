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
#include "../VisiblePitch.h"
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


bool PianoRollComponent::isCanvasPoint(const juce::MouseEvent &e) const
{
  return e.x >= pianoKeysWidth && e.y >= headerHeight &&
         e.x < pianoKeysWidth + getVisibleContentWidth() &&
         e.y < headerHeight + getVisibleContentHeight();
}

bool PianoRollComponent::isModifierZoomDrag(const juce::MouseEvent &e) const
{
#if JUCE_MAC
  return e.mods.isCommandDown();
#else
  return e.mods.isCtrlDown();
#endif
}

void PianoRollComponent::applyModifierZoomDrag(const juce::MouseEvent &e)
{
  const float deltaX = e.position.x - modifierZoomLastPosition.x;
  const float deltaY = modifierZoomLastPosition.y - e.position.y;
  modifierZoomLastPosition = e.position;

  if (std::abs(deltaX) < 0.01f && std::abs(deltaY) < 0.01f)
    return;

  const float mouseX = static_cast<float>(e.x - pianoKeysWidth);
  const float mouseY = static_cast<float>(e.y - headerHeight);

  if (std::abs(deltaX) >= 0.01f && !modifierZoomVerticalOnly)
  {
    const float zoomFactorX = std::pow(1.0065f, deltaX);
    const double timeAtMouse = xToTime(mouseX + static_cast<float>(scrollX));
    const int visibleWidth = getVisibleContentWidth();
    const double totalTime = getTimelineLength();
    const float minPpsX =
        (visibleWidth > 0 && totalTime > 0.0)
            ? std::max(MIN_PIXELS_PER_SECOND,
                       static_cast<float>(visibleWidth / totalTime))
            : MIN_PIXELS_PER_SECOND;
    const float newPpsX = juce::jlimit(minPpsX, MAX_PIXELS_PER_SECOND,
                                       pixelsPerSecond * zoomFactorX);

    pixelsPerSecond = newPpsX;
    coordMapper->setPixelsPerSecond(newPpsX);

    const float newMouseX = static_cast<float>(timeAtMouse * newPpsX);
    scrollX = clampScrollX(static_cast<double>(newMouseX - mouseX));
    coordMapper->setScrollX(scrollX);
  }

  if (std::abs(deltaY) >= 0.01f)
  {
    const float zoomFactorY = std::pow(1.0065f, deltaY);
    setPixelsPerSemitone(pixelsPerSemitone * zoomFactorY, mouseY);
  }

  updateScrollBars();
  repaint();

  if (std::abs(deltaX) >= 0.01f && !modifierZoomVerticalOnly && onZoomChanged)
    onZoomChanged(pixelsPerSecond);
}

bool PianoRollComponent::isModifierPanDrag(const juce::MouseEvent &e) const
{
  return e.mods.isAltDown();
}

void PianoRollComponent::applyModifierPanDrag(const juce::MouseEvent &e)
{
  const float deltaX = e.position.x - modifierPanLastPosition.x;
  const float deltaY = e.position.y - modifierPanLastPosition.y;
  modifierPanLastPosition = e.position;

  if (std::abs(deltaX) < 0.01f && std::abs(deltaY) < 0.01f)
    return;

  const double previousScrollX = scrollX;
  setScrollX(scrollX - static_cast<double>(deltaX));
  setScrollY(scrollY - static_cast<double>(deltaY));

  if (std::abs(scrollX - previousScrollX) >= 0.01 && onScrollChanged)
    onScrollChanged(scrollX);
}

std::vector<juce::Rectangle<float>> PianoRollComponent::trackNoteBounds(const Note& note, const Project& owner) const
{
  std::vector<juce::Rectangle<float>> result;
  if (!regionPreviews) return result;
  for (const auto& region : *regionPreviews) {
    if (region.pinned || region.project != &owner) continue;
    // N10 (D-350): the note lives in the owner's Project; this is the host
    // time of that Project's zero.
    const double offset = region.projectHostOffsetSeconds;
    const double start = framesToSeconds(note.getVisualStartFrame()) + offset;
    const double end = framesToSeconds(note.getVisualEndFrame()) + offset;
    if (end <= region.startSeconds || start >= region.endSeconds) continue;
    const float left = pianoKeysWidth + timeToX(timelineToProject(std::max(start, region.startSeconds))) - scrollX;
    const float right = pianoKeysWidth + timeToX(timelineToProject(std::min(end, region.endSeconds))) - scrollX;
    const float y = headerHeight + coordMapper->midiToY(
        pianoRollPitch::visibleNoteMidi(&owner, note, bypassView)) - scrollY;
    result.emplace_back(left, y, std::max(4.0f, right - left), pixelsPerSemitone);
  }
  return result;
}

bool PianoRollComponent::beginTrackGesture(const juce::MouseEvent& e)
{
  if (!trackViewMode || editMode != EditMode::Select || !getTrackEditTargets ||
      !e.mods.isLeftButtonDown() || !isCanvasPoint(e)) return false;
  trackGestureTargets = mouseDownTrackTargets ? std::move(*mouseDownTrackTargets)
                                              : getTrackEditTargets();
  mouseDownTrackTargets.reset();
  if (trackGestureTargets.empty()) return false;
  const float worldX = e.x - pianoKeysWidth + scrollX;
  const float worldY = e.y - headerHeight + scrollY;
  if ((hoveredNote && pitchToolHandles && pitchToolHandles->containsLayoutPoint(worldX, worldY)) ||
      findPreviewButtonNoteAt(worldX, worldY)) return false;
  Note* hit = nullptr;
  Project* hitOwner = nullptr;
  std::vector<Project*> selectedOwners;
  trackGestureNotes.clear();
  for (auto& target : trackGestureTargets) {
    for (auto* note : collectPitchMacroNotes(*target.project, true, target.frames)) {
      for (const auto& bounds : trackNoteBounds(*note, *target.project))
        if (bounds.contains(e.position)) { hit = note; hitOwner = target.project; }
      if (note->isSelected()) {
        trackGestureNotes.push_back({note, target.project, note->getMidiNote(), note->getMidiNote(),
                                     note->getLastNonMacroMidiNote(), note->getLastNonMacroMidiNote()});
        if (std::find(selectedOwners.begin(), selectedOwners.end(), target.project) == selectedOwners.end())
          selectedOwners.push_back(target.project);
      }
    }
  }
  const bool additive = e.mods.isCommandDown() || e.mods.isCtrlDown() || e.mods.isShiftDown();
  if (hit && additive) {
    // N2: shift/cmd-click toggles the document selection, so it reaches notes
    // of any item of the track and the same take cannot count twice.
    if (documentSelectionAvailable())
      documentNoteSelection->toggle(hitOwner, hit, *documentNoteIndex);
    else
      DocumentNoteSelection::setNoteSelected(*hitOwner, *hit, !hit->isSelected());
    applyDocumentSelection();
    trackGestureNotes.clear();
  } else if (hit && hit->isSelected() && selectedOwners.size() > 1) {
    std::vector<Note*> activeNotes;
    for (const auto& item : trackGestureNotes)
      if (item.owner == project) activeNotes.push_back(item.note);
    beginMacroCurvePreview(activeNotes);
    beginInactiveMacroPreview(trackGestureTargets);
  } else if (!hit) {
    trackBoxSelecting = true;
    trackBoxInitialSelection.clear();
    if (additive) {
      if (documentSelectionAvailable())
        for (const auto& entry : documentNoteSelection->entries())
          trackBoxInitialSelection.push_back({entry.project, entry.note});
      else
        for (const auto& item : trackGestureNotes)
          trackBoxInitialSelection.push_back({item.owner, item.note});
    }
    if (!additive) {
      if (documentSelectionAvailable())
        documentNoteSelection->clear();
      else
        for (auto& target : trackGestureTargets)
          target.project->deselectAllNotes();
    }
    trackGestureNotes.clear();
    applyDocumentSelection();
  } else {
    if (!hit->isSelected()) {
      if (documentSelectionAvailable())
        documentNoteSelection->clear();
      else
        for (auto& target : trackGestureTargets)
          target.project->deselectAllNotes();
    }
    applyDocumentSelection();
    return false;
  }
  trackGestureActive = true;
  trackGestureStart = trackGestureEnd = e.position;
  return true;
}

void PianoRollComponent::updateTrackGesture(const juce::MouseEvent& e)
{
  trackGestureEnd = e.position;
  if (trackBoxSelecting) {
    // N2: the marquee writes the document selection, so one rectangle can
    // select notes of several items (and of both takes) and a note shown by two
    // sibling windows still counts once.
    const auto rect = juce::Rectangle<float>(trackGestureStart, trackGestureEnd);
    const bool useDocument = documentSelectionAvailable();
    std::vector<std::pair<Project*, Note*>> wanted;
    wanted.reserve(trackBoxInitialSelection.size());
    for (const auto& initial : trackBoxInitialSelection)
      if (initial.project != nullptr && initial.note != nullptr)
        wanted.push_back({initial.project, initial.note});
    for (auto& target : trackGestureTargets) {
      if (target.isValid && !target.isValid()) continue;
      for (auto* note : collectPitchMacroNotes(*target.project, true, target.frames)) {
        bool selected = std::any_of(
            trackBoxInitialSelection.begin(), trackBoxInitialSelection.end(),
            [&](const TrackSelectionPair& initial) {
              return initial.project == target.project && initial.note == note;
            });
        for (const auto& bounds : trackNoteBounds(*note, *target.project))
          selected |= rect.intersects(bounds);
        if (selected)
          wanted.push_back({target.project, note});
      }
    }
    if (useDocument)
      documentNoteSelection->setFromPairs(wanted, *documentNoteIndex);
    else
    {
      for (auto& target : trackGestureTargets)
        target.project->deselectAllNotes();
      for (const auto& pair : wanted)
        DocumentNoteSelection::setNoteSelected(*pair.first, *pair.second, true);
    }
    applyDocumentSelection();
  } else {
    float delta = (trackGestureStart.y - e.position.y) / pixelsPerSemitone;
    // One offset for every note, resolved on the first note's on-screen pitch
    // (midi + offset) like a multi-note drag, so all notes keep their intervals.
    if (!trackGestureNotes.empty()) {
      const auto& first = trackGestureNotes.front();
      const float anchor =
          pianoRollPitch::visibleMidiForModel(first.owner, first.midi) +
          first.note->getPitchOffset();
      delta = pitchEditor->resolveDragOffset(delta, anchor, resolveDragSnapKind(e.mods));
    }
    for (auto& item : trackGestureNotes) {
      auto target = std::find_if(trackGestureTargets.begin(), trackGestureTargets.end(),
          [&](const auto& target) { return target.project == item.owner; });
      if (target != trackGestureTargets.end() && (!target->isValid || target->isValid())) {
        // Keep the Correct Pitch reference (see NotePitch).
        NotePitch::applyEdit(*item.note, *item.owner, item.source, item.midi,
                             item.midi + delta);
      }
    }
    repaint();
  }
}

void PianoRollComponent::finishTrackGesture()
{
  trackGestureActive = false;
  trackBoxSelecting = false;
  endMacroCurvePreview();
  auto notes = trackGestureNotes;
  auto targets = trackGestureTargets;
  notes.erase(std::remove_if(notes.begin(), notes.end(), [&](const auto& item) {
    auto target = std::find_if(targets.begin(), targets.end(), [&](const auto& target)
        { return target.project == item.owner; });
    return target == targets.end() || (target->isValid && !target->isValid());
  }), notes.end());
  for (auto& item : notes) {
    item.finalMidi = item.note->getMidiNote();
    item.finalSource = item.note->getLastNonMacroMidiNote();
  }
  if (std::none_of(notes.begin(), notes.end(), [](const auto& item) {
      return std::abs(item.finalMidi - item.midi) > 0.0001f; })) { repaint(); return; }
  auto safe = juce::Component::SafePointer<PianoRollComponent>(this);
  auto apply = [safe, notes, targets](bool redo) {
    if (!safe) return;
    for (const auto& target : targets) {
      if (target.isValid && !target.isValid()) continue;
      int first = std::numeric_limits<int>::max(), last = -1;
      for (const auto& item : notes) {
        if (item.owner != target.project) continue;
        NotePitch::restore(*item.note, redo ? item.finalMidi : item.midi,
                           redo ? item.finalSource : item.source);
        item.note->markDirty(); item.note->markSynthDirty();
        first = std::min(first, item.note->getStartFrame());
        last = std::max(last, item.note->getEndFrame());
      }
      if (last < first) continue;
      PitchCurveProcessor::rebuildBaseFromNotes(*target.project);
      target.project->markNoteEditDirtyRange(first, last);
      target.project->setModified(true);
      if (target.project == safe->project) {
        if (safe->onPitchEdited) safe->onPitchEdited();
        if (safe->onPitchEditFinished) safe->onPitchEditFinished();
      } else if (target.onChanged) target.onChanged(true);
    }
    safe->invalidateBasePitchCache(); safe->repaint();
  };
  apply(true);
  if (undoManager) undoManager->addAction(std::make_unique<TrackDragAction>(apply));
}

bool PianoRollComponent::isEmptyCanvasPoint(juce::Point<float> position)
{
  if (project == nullptr || position.x < pianoKeysWidth || position.y < headerHeight ||
      position.x >= pianoKeysWidth + getVisibleContentWidth() ||
      position.y >= headerHeight + getVisibleContentHeight())
    return false;

  const float worldX = position.x - pianoKeysWidth + static_cast<float>(scrollX);
  const float worldY = position.y - headerHeight + static_cast<float>(scrollY);
  if (findNoteAt(worldX, worldY) != nullptr || findPreviewButtonNoteAt(worldX, worldY))
    return false;
  if (hoveredNote && pitchToolHandles &&
      pitchToolHandles->containsLayoutPoint(worldX, worldY))
    return false;

  // Segments of the other items count as content too. While other regions are
  // still analysing no targets come back; keep the old behaviour then (their
  // notes cannot be hit-tested, so do not pan).
  if (getTrackEditTargets && documentNoteIndex != nullptr)
  {
    if (!mouseDownTrackTargets)
      mouseDownTrackTargets = getTrackEditTargets();
    if (mouseDownTrackTargets->empty())
      return false;
    for (auto& target : *mouseDownTrackTargets)
    {
      if (target.isValid && !target.isValid())
        continue;
      for (auto* note : collectPitchMacroNotes(*target.project, true, target.frames))
        for (const auto& bounds : trackNoteBounds(*note, *target.project))
          if (bounds.contains(position))
            return false;
    }
  }

  // The waveform band is drawn centred in the canvas, in screen space.
  const float canvasHeight = static_cast<float>(getVisibleContentHeight());
  const float centreY = static_cast<float>(headerHeight) + canvasHeight * 0.5f;
  const float halfBand = canvasHeight * WaveformBackgroundRenderer::bandHeightRatio * 0.5f;
  const float level = waveformBackgroundRenderer
                          ? waveformBackgroundRenderer->envelopeAt(
                                static_cast<double>(worldX) / pixelsPerSecond)
                          : 0.0f;
  constexpr float silenceLevel = 0.01f;
  constexpr float margin = 3.0f;
  const bool onWaveform = level > silenceLevel &&
                          std::abs(position.y - centreY) <= level * halfBand + margin;
  return !onWaveform;
}

bool PianoRollComponent::handleSmartControlClick(float worldX, float worldY,
                                                 const juce::ModifierKeys &mods)
{
  if (project == nullptr || !pitchToolHandles || pitchToolHandles->isEmpty())
    return false;
  // Cmd/Ctrl-click edits the selection, even over a smart control.
  if (mods.isCommandDown() || mods.isCtrlDown())
    return false;
  const int index = pitchToolHandles->hitTest(worldX, worldY);
  if (index < 0)
    return false;

  const auto handle = pitchToolHandles->getHandle(index);
  if (handle.note == nullptr)
    return false;

  bool changed = false;
  switch (handle.type)
  {
    case PitchToolHandles::HandleType::GlueLeft:
      if (auto *previous = findContiguousNeighbour(*handle.note, false))
        changed = noteSplitter->mergeNotes(previous, handle.note);
      break;
    case PitchToolHandles::HandleType::GlueRight:
      if (auto *next = findContiguousNeighbour(*handle.note, true))
        changed = noteSplitter->mergeNotes(handle.note, next);
      break;
    default:
      return false;
  }

  // Merging rebuilds the note list, so drop pointers into it.
  dropTransientNotePointers();
  juce::ignoreUnused(changed);
  return true;
}

juce::MouseCursor PianoRollComponent::canvasCursorForCurrentTool() const
{
  // 0.3.11: Main is the plain arrow. Pan/Zoom and the gesture tools show the
  // standalone figure (hand, lupa, arrows, wave, tilt, amplitude). Formant
  // keeps the arrow + inverted badge; the rest keep the arrow + badge.
  if (currentEditorTool == EditorTool::Main)
    return juce::MouseCursor::NormalCursor;
  const int index = static_cast<int>(currentEditorTool);
  if (index < 0 || index >= kEditorToolCount)
    return juce::MouseCursor::NormalCursor;
  switch (currentEditorTool)
  {
  case EditorTool::Pan:
  case EditorTool::Pitch:
  case EditorTool::PitchModulation:
  case EditorTool::PitchTilt:
  case EditorTool::Amplitude:
  case EditorTool::Fade:
    return outlinedMouseCursors[static_cast<size_t>(index)];
  case EditorTool::Zoom:
    return zoomMouseCursor; // the white lupa, same as the Ctrl cursor
  default:
    return toolMouseCursors[static_cast<size_t>(index)];
  }
}

juce::MouseCursor PianoRollComponent::canvasCursorForFadeAt(float worldX,
                                                            float worldY)
{
  // 0.3.12: the same hit test that starts the click decides the pointer: the
  // left border/node shows Fade in, the right one shows Fade out.
  const FadeHit hit = findFadeHitAt(worldX, worldY);
  if (hit.isValid())
    return hit.fadeIn ? fadeInMouseCursor : fadeOutMouseCursor;
  return canvasCursorForCurrentTool();
}

bool PianoRollComponent::pointerTimingStretchHoverAt(float worldX,
                                                     float worldY) const
{
  return currentEditorTool == EditorTool::Main &&
         editMode == EditMode::Select && timingHandler_ != nullptr &&
         timingHandler_->isStretchAt(worldX, worldY);
}

bool PianoRollComponent::beginPointerTimingStretchAt(float worldX,
                                                     float worldY)
{
  return currentEditorTool == EditorTool::Main &&
         editMode == EditMode::Select && timingHandler_ != nullptr &&
         timingHandler_->beginStretchAt(worldX, worldY);
}

void PianoRollComponent::updateMouseCursorForEditMode()
{
  // 0.3.9: the tool cursor is the default. Contextual hits (split, merge,
  // stretch, transition, zoom) override it where they apply.
  if (currentEditorTool == EditorTool::Pan)
  {
    setMouseCursor(canvasCursorForCurrentTool());
    return;
  }
  if (currentEditorTool == EditorTool::Zoom)
  {
    setMouseCursor(canvasCursorForCurrentTool());
    return;
  }
  if (currentEditorTool == EditorTool::Formant ||
      currentEditorTool == EditorTool::Amplitude ||
      currentEditorTool == EditorTool::Fade ||
      currentEditorTool == EditorTool::PitchModulation ||
      currentEditorTool == EditorTool::PitchTilt)
  {
    setMouseCursor(canvasCursorForCurrentTool());
    return;
  }
  if (editMode == EditMode::Split)
  {
    setMouseCursor(canvasCursorForCurrentTool());
  }
  else if (editMode == EditMode::PitchDrawing)
  {
    const auto pointer = getMouseXYRelative();
    const bool overCanvas = pointer.x >= pianoKeysWidth &&
                            pointer.y >= headerHeight &&
                            pointer.x < pianoKeysWidth + getVisibleContentWidth() &&
                            pointer.y < headerHeight + getVisibleContentHeight();
    const float worldX = pointer.x - pianoKeysWidth +
                         static_cast<float>(scrollX);
    if (overCanvas && pitchDrawingHandler_ &&
        pitchDrawingHandler_->isPitchRegionAtWorldX(worldX))
      setMouseCursor(pitchDrawingHandler_->isHoveringAnchor()
                         ? juce::MouseCursor::DraggingHandCursor
                         : juce::MouseCursor::CrosshairCursor);
    else
      setMouseCursor(canvasCursorForCurrentTool());
  }
  else if (editMode == EditMode::Timing)
  {
    setMouseCursor(canvasCursorForCurrentTool());
  }
  else
  {
    setMouseCursor(canvasCursorForCurrentTool());
  }
}

juce::Rectangle<float>
PianoRollComponent::getNoteHoverShadowBounds(const Note &note) const
{
  if (!project)
    return {};

  const auto &audioData = project->getAudioData();
  const float noteStartTime = static_cast<float>(framesToSeconds(note.getStartFrame()));
  const float noteEndTime = static_cast<float>(framesToSeconds(note.getEndFrame()));
  const float x = noteStartTime * pixelsPerSecond;
  const float w = (noteEndTime - noteStartTime) * pixelsPerSecond;
  const float renderedWidth = std::max(w, 4.0f);
  const float h = pixelsPerSemitone;
  const float y = midiToY(pianoRollPitch::visibleNoteMidi(project, note));

  // Segment style: the highlight hugs the segment rectangle, like VariAudio.
  if (segmentStyle)
    return juce::Rectangle<float>(x, y, renderedWidth, h).expanded(4.0f, 4.0f);

  juce::Rectangle<float> shadowBounds(x, y, renderedWidth, h);
  const float *samples = nullptr;
  int totalSamples = 0;
  int startSample = 0;
  int endSample = 0;
  if (audioData.waveform.getNumSamples() > 0)
  {
    samples = audioData.waveform.getReadPointer(0);
    totalSamples = audioData.waveform.getNumSamples();
    startSample = static_cast<int>(noteStartTime * audioData.sampleRate);
    endSample = static_cast<int>(noteEndTime * audioData.sampleRate);
    startSample = std::max(0, std::min(startSample, totalSamples - 1));
    endSample = std::max(startSample + 1, std::min(endSample, totalSamples));
  }

  if (samples && totalSamples > 0 && w > 2.0f && endSample > startSample)
  {
    const int pointCount =
        std::max(2, std::min(512, static_cast<int>(std::ceil(w)) + 1));
    const auto envelope = VisualWaveformEnvelope::build(
        samples, totalSamples, startSample, endSample, pointCount,
        renderedWidth, audioData.sampleRate, pixelsPerSecond, true,
        pitchToolController ? pitchToolController->getAmplitudePreviewGain(note) : 1.0f);
    const float maxSample =
        envelope.empty()
            ? 0.0f
            : *std::max_element(envelope.begin(), envelope.end());

    const float centreY = y + h * 0.5f;
    const float waveHeight = h * 3.0f;
    shadowBounds = juce::Rectangle<float>(x, centreY - maxSample * waveHeight * 0.5f,
                                          renderedWidth, maxSample * waveHeight);
  }

  shadowBounds = shadowBounds.expanded(4.0f, 4.0f);
  if (shadowBounds.getWidth() < PitchToolHandles::buttonGroupWidth)
  {
    const float centreX = shadowBounds.getCentreX();
    shadowBounds.setX(centreX - PitchToolHandles::buttonGroupWidth * 0.5f);
    shadowBounds.setWidth(PitchToolHandles::buttonGroupWidth);
  }

  return shadowBounds;
}

juce::Rectangle<float>
PianoRollComponent::getPreviewButtonBounds(const Note &note) const
{
  const auto shadowBounds = getNoteHoverShadowBounds(note);

  constexpr float buttonGap = 4.0f;
  const float buttonWidth = static_cast<float>(previewButtonWidth);
  const float buttonHeight = static_cast<float>(previewButtonHeight);
  const float buttonGroupWidth =
      buttonWidth + buttonGap + static_cast<float>(resetButtonWidth);
  const float buttonX = shadowBounds.getCentreX() - buttonGroupWidth * 0.5f;
  const float buttonY = shadowBounds.getBottom() + 7.0f +
      (editMode == EditMode::Select ? PitchToolHandles::buttonHeight + 10.0f : 0.0f);
  return {buttonX, buttonY, buttonWidth, buttonHeight};
}

bool PianoRollComponent::isNoteTopZone(const Note &note, float worldY) const
{
  // La franja superior de la nota: ahi el cursor se vuelve herramienta de corte.
  // Se mide desde la parte alta de la nota hacia abajo, en coordenadas del lienzo.
  const float top = midiToY(pianoRollPitch::visibleNoteMidi(project, note));
  const float band = juce::jmax(4.0f, pixelsPerSemitone * noteTopZoneRatio);
  return worldY >= top && worldY <= top + band;
}

juce::Rectangle<float>
PianoRollComponent::getPreviewHoverBounds(const Note &note) const
{  const float noteStartTime =
      static_cast<float>(framesToSeconds(note.getStartFrame()));
  const float noteEndTime =
      static_cast<float>(framesToSeconds(note.getEndFrame()));
  const float noteX = noteStartTime * pixelsPerSecond;
  const float noteW = std::max((noteEndTime - noteStartTime) * pixelsPerSecond,
                               4.0f);
  const float noteY = midiToY(pianoRollPitch::visibleNoteMidi(project, note));
  const juce::Rectangle<float> noteBounds(noteX, noteY, noteW,
                                          pixelsPerSemitone);

  return noteBounds.getUnion(getPreviewButtonBounds(note))
      .getUnion(getResetButtonBounds(note))
      .expanded(4.0f);
}

juce::Rectangle<float>
PianoRollComponent::getResetButtonBounds(const Note &note) const
{
  constexpr float buttonGap = 4.0f;
  auto bounds = getPreviewButtonBounds(note);
  return {bounds.getRight() + buttonGap, bounds.getY(),
          static_cast<float>(resetButtonWidth),
          static_cast<float>(resetButtonHeight)};
}

juce::Rectangle<int>
PianoRollComponent::getPreviewButtonLocalBounds(const Note &note) const
{
  const auto bounds =
      getPreviewButtonBounds(note)
          .translated(static_cast<float>(pianoKeysWidth) -
                          static_cast<float>(scrollX),
                      static_cast<float>(headerHeight) -
                          static_cast<float>(scrollY));
  return {static_cast<int>(std::round(bounds.getX())),
          static_cast<int>(std::round(bounds.getY())), previewButtonWidth,
          previewButtonHeight};
}

juce::Rectangle<int>
PianoRollComponent::getResetButtonLocalBounds(const Note &note) const
{
  const auto bounds =
      getResetButtonBounds(note)
          .translated(static_cast<float>(pianoKeysWidth) -
                          static_cast<float>(scrollX),
                      static_cast<float>(headerHeight) -
                          static_cast<float>(scrollY));
  return {static_cast<int>(std::round(bounds.getX())),
          static_cast<int>(std::round(bounds.getY())), resetButtonWidth,
          resetButtonHeight};
}

void PianoRollComponent::updatePreviewButtonBounds()
{
  // The audition/reset pair that used to float beside the hovered note moved
  // out of the note: restore lives in the note context menu and the left
  // inspector, and audition is available from the top bar. Keep the child
  // components hidden so no second menu appears around the note.
  previewButton.setVisible(false);
  resetButton.setVisible(false);
}
