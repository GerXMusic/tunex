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


juce::String PianoRollComponent::getTooltip()
{
  if (!pitchToolHandles || pitchToolHandles->isEmpty())
    return {};

  const auto mousePosition = getMouseXYRelative();
  const float adjustedX = mousePosition.x - pianoKeysWidth +
                          static_cast<float>(scrollX);
  const float adjustedY = mousePosition.y - headerHeight +
                          static_cast<float>(scrollY);
  const int handleIndex = pitchToolHandles->hitTest(adjustedX, adjustedY);
  if (handleIndex < 0)
    return {};

  switch (pitchToolHandles->getHandle(handleIndex).type)
  {
    case PitchToolHandles::HandleType::TiltLeft: return TR("handle.tilt_left");
    case PitchToolHandles::HandleType::Vibrato: return TR("handle.vibrato");
    case PitchToolHandles::HandleType::PitchDrift: return TR("handle.pitch_drift");
    case PitchToolHandles::HandleType::Amplitude: return TR("handle.amplitude");
    case PitchToolHandles::HandleType::Formant: return TR("handle.formant");
    case PitchToolHandles::HandleType::TiltRight: return TR("handle.tilt_right");
    case PitchToolHandles::HandleType::CorrectPitch: return TR("handle.correct_pitch");
    case PitchToolHandles::HandleType::GlueLeft: return TR("handle.glue_left");
    case PitchToolHandles::HandleType::GlueRight: return TR("handle.glue_right");
    default: return {};
  }
}

void PianoRollComponent::mouseDoubleClick(const juce::MouseEvent &e)
{
  // JUCE dispatches double-clicks after mouseUp clears the scrub state.
  // Keep repeated middle clicks from triggering transport or edit actions.
  if (e.mods.isMiddleButtonDown() || e.mods.isPopupMenu())
    return;

  if (!project)
    return;

  // VariAudio: Option/Alt-double-click where there is no segment shows the
  // whole event (as Shift+F does). A double-click that began on a segment
  // (whose first Option-click split it) is not one.
  if (e.mods.isAltDown() && isCanvasPoint(e))
  {
    const float worldX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
    const float worldY = e.y - headerHeight + static_cast<float>(scrollY);
    if (findNoteAt(worldX, worldY) == nullptr && !clickStartedOnSegment)
    {
      if (onZoomFullRequested)
        onZoomFullRequested();
      return;
    }
  }

  // VariAudio: Shift-double-click selects this and every later segment of
  // the same pitch.
  if (editMode == EditMode::Select && e.mods.isShiftDown() && isCanvasPoint(e))
  {
    const float worldX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
    const float worldY = e.y - headerHeight + static_cast<float>(scrollY);
    if (auto *note = findNoteAt(worldX, worldY))
    {
      selectFollowingSamePitch(*note);
      return;
    }
  }

  if (e.y >= timelineHeight && e.y < headerHeight && e.x >= pianoKeysWidth)
  {
    auto loopRange = project->getLoopRange();
    if (loopRange.endSeconds > loopRange.startSeconds)
    {
      project->setLoopEnabled(false);
      if (onLoopRangeChanged)
        onLoopRangeChanged(project->getLoopRange());
      repaint();
    }
    return;
  }

  // Ignore double-clicks outside main area
  if (e.y < headerHeight || e.x < pianoKeysWidth)
    return;

  float adjustedX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
  float adjustedY = e.y - headerHeight + static_cast<float>(scrollY);

  // An empty-space double click works uniformly across track regions.
  const auto* pointerRegion = findTrackRegionAtPointer(e.position);
  if (pointerRegion && pointerRegion->project != project) {
    bool overNote = false;
    if (getTrackEditTargets)
      for (const auto& target : getTrackEditTargets())
        for (auto* note : collectPitchMacroNotes(*target.project, true, target.frames))
          for (const auto& bounds : trackNoteBounds(*note, *target.project))
            overNote |= bounds.contains(e.position);
    if (!overNote && onCanvasEmptyDoubleClick)
      onCanvasEmptyDoubleClick(std::max(getTimelineStart(), xToTime(adjustedX)));
    return;
  }

  // Anchors may be placed vertically outside their owning note rectangle, so
  // give Pitch Drawing mode first chance to remove one before the empty-canvas
  // double-click transport behavior runs.
  if (editMode == EditMode::PitchDrawing && pitchDrawingHandler_ &&
      pitchDrawingHandler_->removeAnchorAt(adjustedX, adjustedY))
    return;

  // D-285: doble clic sobre un corte ya hecho vuelve a unir (Melodyne). Va
  // antes del afinar del cuerpo para que un corte no se convierta en un cambio
  // de afinacion. Solo une verdaderos cortes (misma nota partida, D-225).
  //
  // D-285/2: si el corte lo acaba de hacer el `mouseDown` de ESTE mismo doble
  // clic, no se une: se marca y se consume, para que el gesto deje el corte.
  const bool splitJustPerformed = this->splitJustPerformed;
  this->splitJustPerformed = false;
  if (editMode == EditMode::Select && !e.mods.isAnyModifierKeyDown() &&
      !splitJustPerformed)
  {
    if (auto mergeable = noteSplitter->findMergeableNotesAt(adjustedX, adjustedY);
        mergeable.first != nullptr && mergeable.second != nullptr)
    {
      if (noteSplitter->mergeNotes(mergeable.first, mergeable.second))
      {
        // mergeNotes rebuilds the note list; pointers into it are no longer safe.
        dropTransientNotePointers();
        updatePitchToolHandlesFromSelection();
        repaint();
      }
      return;
    }
  }

  // Melodyne: en la franja superior de la nota el doble clic es un corte (ya
  // hecho por el mouseDown, que es quien conoce los clics). Aqui no se afina:
  // cortar no debe cambiar la afinacion de ninguna mitad (D-285). Sin esta
  // guarda, el segundo clic cortaba y este afinaba, que es el sintoma
  // «cortar parece afinar».
  if (editMode == EditMode::Select && !e.mods.isAnyModifierKeyDown())
    if (auto *topZoneNote = findNoteAt(adjustedX, adjustedY))
      if (isNoteTopZone(*topZoneNote, adjustedY))
        return;

  // Melodyne: doble clic en el cuerpo de la nota (fuera de la franja superior)
  // afina al 100 % hacia el semitono mas cercano. Pasa por el inspector para que
  // sea un paso de undo como los sliders.
  if (editMode == EditMode::Select && !e.mods.isAnyModifierKeyDown())
  {
    if (auto *note = findNoteAt(adjustedX, adjustedY))
    {
      if (!isNoteTopZone(*note, adjustedY) &&
          !(pitchToolHandles && pitchToolHandles->hitTest(adjustedX, adjustedY) >= 0))
      {
        selectOnlyNote(project, note);
        beginInspectorEdit(InspectorParam::CorrectPitch);
        setInspectorEditValue(100.0f);
        endInspectorEdit();
        updatePitchToolHandlesFromSelection();
        repaint();
        return;
      }
    }
  }

  // Restablecer a original: Option/Alt + doble clic en el segmento. El doble clic
  // simple afina (arriba corta), y el menu contextual sigue teniendo
  // «Restablecer original».
  if (editMode == EditMode::Select && e.mods.isAltDown() && !e.mods.isCommandDown())
    if (auto *note = findNoteAt(adjustedX, adjustedY))
      if (!(pitchToolHandles && pitchToolHandles->hitTest(adjustedX, adjustedY) >= 0))
      {
        // Only the double-clicked segment, and only when it was edited (no
        // empty undo steps). A Correct Pitch reference that drifted (nudges
        // that went out and back) counts as an edit too.
        if (!note->isNeutralForOriginalWaveform() ||
            std::abs(note->getLastNonMacroMidiNote() - note->getOriginalMidiNote()) > 1.0e-4f)
        {
          applyRestoreAction(std::make_unique<ResetNoteEditsAction>(
              *project, std::vector<Note *>{note}, true, true, true,
              "Restore All Edits", createResetTimingAction(*note)));
          dropTransientNotePointers();
        }
        return;
      }

  // Keep note-specific double-click interactions with their edit handlers.
  // Everywhere else on the canvas, a double-click controls transport at the
  // clicked time rather than changing the current edit selection.
  if (!findNoteAt(adjustedX, adjustedY))
  {
    if (onCanvasEmptyDoubleClick)
      onCanvasEmptyDoubleClick(std::max(getTimelineStart(), xToTime(adjustedX)));
    return;
  }

  // Delegate to current mode handler
  if (currentHandler_)
    currentHandler_->mouseDoubleClick(e, adjustedX, adjustedY);
}

void PianoRollComponent::mouseWheelMove(const juce::MouseEvent &e,
                                        const juce::MouseWheelDetails &wheel)
{
  float scrollMultiplier = wheel.isSmooth ? 200.0f : 80.0f;
  const int visibleHeight = getVisibleContentHeight();
  const int visibleWidth = getVisibleContentWidth();
  const double totalTime = getTimelineDuration();
  const float minPpsForFill =
      visibleHeight > 0
          ? static_cast<float>(visibleHeight) / (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1)
          : MIN_PIXELS_PER_SEMITONE;
  const float minPps = std::max(MIN_PIXELS_PER_SEMITONE, minPpsForFill);
  const float minPpsX =
      (visibleWidth > 0 && totalTime > 0.0)
          ? std::max(MIN_PIXELS_PER_SECOND,
                     static_cast<float>(visibleWidth / totalTime))
          : MIN_PIXELS_PER_SECOND;

  bool isOverPianoKeys = e.x < pianoKeysWidth;
  bool isOverTimeline = e.y < headerHeight;

  // Option/Alt + wheel: vertical zoom around the pointer (Cmd + wheel is
  // horizontal).
  if (e.mods.isAltDown() && !e.mods.isCommandDown() && !e.mods.isCtrlDown())
  {
    const float mouseY = static_cast<float>(e.y - headerHeight);
    const float zoomFactor = 1.0f + wheel.deltaY * 0.3f;
    float newPps = pixelsPerSemitone * zoomFactor;
    if (zoomFactor < 1.0f)
    {
      const float range = minPps * 0.35f;
      const float t = range > 0.0f ? juce::jlimit(0.0f, 1.0f, (pixelsPerSemitone - minPps) / range) : 0.0f;
      newPps = pixelsPerSemitone * (1.0f + (zoomFactor - 1.0f) * t);
    }
    setPixelsPerSemitone(juce::jlimit(minPps, MAX_PIXELS_PER_SEMITONE, newPps), mouseY);
    return;
  }

  // Hover-based zoom (no modifier keys needed)
  if (!e.mods.isCommandDown() && !e.mods.isCtrlDown())
  {
    // Over piano keys: vertical zoom
    if (isOverPianoKeys)
    {
      float mouseY = e.y - headerHeight;

      float zoomFactor = 1.0f + wheel.deltaY * 0.3f;
      if (zoomFactor < 1.0f)
      {
        const float range = minPps * 0.35f;
        const float t = range > 0.0f ? juce::jlimit(0.0f, 1.0f, (pixelsPerSemitone - minPps) / range) : 0.0f;
        zoomFactor = 1.0f + (zoomFactor - 1.0f) * t; // elastic resistance near min
      }
      float newPps = pixelsPerSemitone * zoomFactor;
      newPps = juce::jlimit(minPps, MAX_PIXELS_PER_SEMITONE, newPps);
      setPixelsPerSemitone(newPps, mouseY);
      return;
    }

    // Over timeline: horizontal zoom
    if (isOverTimeline)
    {
      // Calculate time at mouse position before zoom
      float mouseX = e.x - pianoKeysWidth;
      double timeAtMouse = (mouseX + scrollX) / pixelsPerSecond;

      float zoomFactor = 1.0f + wheel.deltaY * 0.3f;
      float newPps = pixelsPerSecond * zoomFactor;
      newPps =
          juce::jlimit(minPpsX, MAX_PIXELS_PER_SECOND, newPps);
      pixelsPerSecond = newPps;
      coordMapper->setPixelsPerSecond(newPps);

      // Adjust scroll position to keep time at mouse position fixed
      double newScrollX = timeAtMouse * pixelsPerSecond - mouseX;
      newScrollX = clampScrollX(newScrollX);
      scrollX = newScrollX;
      coordMapper->setScrollX(newScrollX);

      updateScrollBars();
      repaint();
      if (onZoomChanged)
        onZoomChanged(pixelsPerSecond);
      return;
    }

    // Normal scrolling in grid area
    float deltaX = wheel.deltaX;
    float deltaY = wheel.deltaY;

    if (e.mods.isShiftDown() && std::abs(deltaX) < 0.001f)
    {
      deltaX = deltaY;
      deltaY = 0.0f;
    }

    if (std::abs(deltaX) > 0.001f)
    {
      double newScrollX = scrollX - deltaX * scrollMultiplier;
      newScrollX = clampScrollX(newScrollX);
      horizontalScrollBar.setCurrentRangeStart(newScrollX);
    }

    if (std::abs(deltaY) > 0.001f)
    {
      double newScrollY = scrollY - deltaY * scrollMultiplier;
      verticalScrollBar.setCurrentRangeStart(newScrollY);
    }
    return;
  }

  // Key-based zoom in grid area: Cmd/Ctrl + wheel zooms BOTH axes around the
  // pointer (pedido el 2026-11-23, como REAPER). Cmd/Ctrl + Shift mantiene el
  // zoom vertical solo, para mover un eje cuando haga falta.
  if (e.mods.isCommandDown() || e.mods.isCtrlDown())
  {
    float zoomFactor = 1.0f + wheel.deltaY * 0.3f;
    const float mouseY = static_cast<float>(e.y - headerHeight);

    if (!e.mods.isShiftDown())
    {
      // Horizontal: mantener el tiempo bajo el puntero
      float mouseX = static_cast<float>(e.x - pianoKeysWidth);
      double timeAtMouse = xToTime(mouseX + static_cast<float>(scrollX));

      float newPpsX = pixelsPerSecond * zoomFactor;
      newPpsX = juce::jlimit(minPpsX, MAX_PIXELS_PER_SECOND, newPpsX);

      pixelsPerSecond = newPpsX;
      coordMapper->setPixelsPerSecond(newPpsX);
      const float newMouseX = static_cast<float>(timeAtMouse * newPpsX);
      scrollX = clampScrollX(static_cast<double>(newMouseX - mouseX));
      coordMapper->setScrollX(scrollX);
    }

    // Vertical: mantener la nota bajo el puntero
    float newPpsY = pixelsPerSemitone * zoomFactor;
    if (zoomFactor < 1.0f)
    {
      const float range = minPps * 0.35f;
      const float t = range > 0.0f ? juce::jlimit(0.0f, 1.0f, (pixelsPerSemitone - minPps) / range) : 0.0f;
      newPpsY = pixelsPerSemitone * (1.0f + (zoomFactor - 1.0f) * t);
    }
    setPixelsPerSemitone(juce::jlimit(minPps, MAX_PIXELS_PER_SEMITONE, newPpsY), mouseY);

    updateScrollBars();
    repaint();

    if (onZoomChanged)
      onZoomChanged(pixelsPerSecond);
  }
}

void PianoRollComponent::mouseMagnify(const juce::MouseEvent &e,
                                      float scaleFactor)
{
  // Pinch-to-zoom on trackpad - horizontal zoom, center on mouse position
  const int visibleWidth = getVisibleContentWidth();
  const double totalTime = getTimelineLength();
  const float minPpsX =
      (visibleWidth > 0 && totalTime > 0.0)
          ? std::max(MIN_PIXELS_PER_SECOND,
                     static_cast<float>(visibleWidth / totalTime))
          : MIN_PIXELS_PER_SECOND;
  float mouseX = static_cast<float>(e.x - pianoKeysWidth);
  double timeAtMouse = xToTime(mouseX + static_cast<float>(scrollX));

  float newPps = pixelsPerSecond * scaleFactor;
  newPps = juce::jlimit(minPpsX, MAX_PIXELS_PER_SECOND, newPps);

  // Adjust scroll to keep mouse position stable
  pixelsPerSecond = newPps;
  coordMapper->setPixelsPerSecond(newPps);
  float newMouseX = static_cast<float>(timeAtMouse * newPps);
  scrollX = clampScrollX(static_cast<double>(newMouseX - mouseX));
  coordMapper->setScrollX(scrollX);

  coordMapper->setPixelsPerSecond(newPps);
  updateScrollBars();
  repaint();

  if (onZoomChanged)
    onZoomChanged(pixelsPerSecond);
}

bool PianoRollComponent::keyPressed(const juce::KeyPress &key)
{
  const auto mods = key.getModifiers();
  if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown())
    return false;

  const int keyCode = key.getKeyCode();
  if (keyCode == juce::KeyPress::upKey || keyCode == juce::KeyPress::downKey)
  {
    // VariAudio: Up/Down move by a semitone; Shift moves in cent steps and
    // ignores the pitch snap mode.
    const int direction = keyCode == juce::KeyPress::upKey ? 1 : -1;
    if (mods.isShiftDown())
      return nudgeSelectedNotesByCents(direction);
    if (project != nullptr &&
        resolveDragSnapKind({}) == PitchEditor::DragSnapKind::Absolute)
      return nudgeSelectedNotesToNextPitch(direction);
    return nudgeSelectedNotesBySemitones(direction);
  }
  if (keyCode == juce::KeyPress::leftKey || keyCode == juce::KeyPress::rightKey)
    return selectAdjacentSegment(keyCode == juce::KeyPress::rightKey);

  return false;
}

bool PianoRollComponent::keyPressed(const juce::KeyPress &key,
                                    juce::Component *)
{
  return keyPressed(key);
}

void PianoRollComponent::focusLost(FocusChangeType cause)
{
  juce::ignoreUnused(cause);
  // Don't automatically re-grab focus - let the host manage focus normally
  // Focus will be re-acquired when user clicks on the piano roll
}

void PianoRollComponent::focusGained(FocusChangeType cause)
{
  juce::ignoreUnused(cause);
  // Focus gained - nothing special needed
}
