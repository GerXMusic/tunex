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


void PianoRollComponent::mouseDrag(const juce::MouseEvent &e)
{
  if (toolPillGesture)
  {
    if (onToolPillDrag)
      onToolPillDrag(e.getScreenPosition());
    return;
  }
  if (trackGestureActive) { updateTrackGesture(e); return; }
  // 0.4.0 (V6): the pencil and its eraser consume the drag before the popup
  // guard (a right drag must keep erasing and never open the menu).
  if (currentEditorTool == EditorTool::Pencil &&
      (pencilStrokeActive || pencilRightPress))
  {
    const float adjustedX =
        e.x - pianoKeysWidth + static_cast<float>(scrollX);
    const float adjustedY =
        e.y - headerHeight + static_cast<float>(scrollY);
    updatePencilGestureAt(e, adjustedX, adjustedY);
    return;
  }
  if (e.mods.isPopupMenu())
    return;
  if (swallowGestureUntilMouseUp)
    return;
  if (viewPanActive)
  {
    const auto delta = e.position - viewPanLastPosition;
    viewPanLastPosition = e.position;
    setScrollX(scrollX - delta.x);
    setScrollY(scrollY - delta.y);
    return;
  }
  if (isFadeGestureActive())
  {
    const float adjustedX =
        e.x - pianoKeysWidth + static_cast<float>(scrollX);
    const float adjustedY =
        e.y - headerHeight + static_cast<float>(scrollY);
    updateFadeGestureAt(adjustedX, adjustedY);
    return;
  }
  if (isParamGestureActive())
  {
    const float worldY =
        e.y - headerHeight + static_cast<float>(scrollY);
    updateParamGestureAt(worldY);
    return;
  }
  if (isTransitionJoinDragActive())
  {
    const float worldY =
        e.y - headerHeight + static_cast<float>(scrollY);
    updateTransitionJoinGestureAt(worldY);
    return;
  }
  // 0.3.9: a stretch started from the Main tool's note border keeps using the
  // Timing drag even though the canvas stays in Select mode.
  if (editMode == EditMode::Select && timingHandler_ &&
      timingHandler_->isActive())
  {
    const float adjustedX =
        e.x - pianoKeysWidth + static_cast<float>(scrollX);
    const float adjustedY =
        e.y - headerHeight + static_cast<float>(scrollY);
    if (timingHandler_->mouseDrag(e, adjustedX, adjustedY))
    {
      updatePreviewButtonBounds();
      repaint();
      return;
    }
  }
  if (middlePanActive)
  {
    const auto delta = e.position - middlePanLastPosition;
    middlePanLastPosition = e.position;
    horizontalScrollBar.setCurrentRangeStart(clampScrollX(scrollX - delta.x));
    verticalScrollBar.setCurrentRangeStart(scrollY - delta.y);
    return;
  }
  if (middleButtonScrubActive)
  {
    float adjustedX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
    double time = std::max(getTimelineStart(), xToTime(adjustedX));
    setCursorTime(time);
    if (onSeek)
      onSeek(time);
    return;
  }

  if (modifierZoomDragActive)
  {
    applyModifierZoomDrag(e);
    return;
  }

  if (modifierPanDragActive)
  {
    applyModifierPanDrag(e);
    return;
  }

  // Throttle repaints during drag to ~60fps max
  juce::int64 now = juce::Time::getMillisecondCounter();
  bool shouldRepaint = (now - lastDragRepaintTime) >= minDragRepaintInterval;
  juce::ignoreUnused(shouldRepaint);

  float adjustedX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
  float adjustedY = e.y - headerHeight + static_cast<float>(scrollY);

  // Loop drag has priority (always active)
  if (loopDragHandler_->mouseDrag(e, adjustedX, adjustedY))
  {
    if (shouldRepaint)
    {
      repaint();
      lastDragRepaintTime = now;
    }
    return;
  }

  // Delegate to current mode handler
  if (currentHandler_ && currentHandler_->mouseDrag(e, adjustedX, adjustedY))
  {
    updatePreviewButtonBounds();
    if (shouldRepaint)
    {
      repaint();
      lastDragRepaintTime = now;
    }
  }
}

void PianoRollComponent::mouseUp(const juce::MouseEvent &e)
{
  // Whatever path this event takes (note drag, box selection, popup, early
  // return), the marquee must not outlive the button release: a stuck
  // selection rectangle would stay painted over the canvas.
  struct MarqueeEnder
  {
    BoxSelector *selector;
    ~MarqueeEnder()
    {
      if (selector != nullptr)
        selector->endSelection();
    }
  } marqueeEnder{boxSelector.get()};

  if (toolPillGesture)
  {
    toolPillGesture = false;
    if (onToolPillRelease)
      onToolPillRelease(e.getScreenPosition());
    return;
  }
  if (trackGestureActive) { finishTrackGesture(); return; }
  // 0.4.0 (V6): finish the pencil/eraser before the popup guard, so a right
  // click outside the trace can still open the menu on release.
  if (currentEditorTool == EditorTool::Pencil &&
      (pencilStrokeActive || pencilRightPress))
  {
    const float adjustedX =
        e.x - pianoKeysWidth + static_cast<float>(scrollX);
    const float adjustedY =
        e.y - headerHeight + static_cast<float>(scrollY);
    endPencilGestureAt(e, adjustedX, adjustedY);
    return;
  }
  if (e.mods.isPopupMenu())
    return;
  if (swallowGestureUntilMouseUp)
  {
    swallowGestureUntilMouseUp = false;
    return;
  }
  if (middleButtonScrubActive)
  {
    middleButtonScrubActive = false;
    return;
  }

  if (viewPanActive)
  {
    viewPanActive = false;
    updateMouseCursorForEditMode();
    return;
  }

  if (isFadeGestureActive())
  {
    endFadeGesture();
    return;
  }
  if (isParamGestureActive())
  {
    endParamGesture();
    return;
  }

  if (isTransitionJoinDragActive())
  {
    endTransitionJoinGesture();
    return;
  }

  // 0.3.9: close a stretch that started from the Main tool's note border.
  if (editMode == EditMode::Select && timingHandler_ &&
      timingHandler_->isActive())
  {
    const float adjustedX =
        e.x - pianoKeysWidth + static_cast<float>(scrollX);
    const float adjustedY =
        e.y - headerHeight + static_cast<float>(scrollY);
    if (timingHandler_->mouseUp(e, adjustedX, adjustedY))
    {
      updatePreviewButtonBounds();
      repaint();
      return;
    }
  }

  if (middlePanActive)
  {
    middlePanActive = false;
    updateMouseCursorForEditMode();
    return;
  }

  if (pianoKeyAuditionMouseDown)
  {
    pianoKeyAuditionMouseDown = false;
    if (onPianoKeyAuditionFinished)
      onPianoKeyAuditionFinished();
    return;
  }

  if (modifierZoomDragActive)
  {
    modifierZoomDragActive = false;
    return;
  }

  if (modifierPanDragActive)
  {
    modifierPanDragActive = false;
    if (!e.mods.isAltDown())
      updateMouseCursorForEditMode();
    return;
  }

  float adjustedX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
  float adjustedY = e.y - headerHeight + static_cast<float>(scrollY);

  // Loop drag has priority (always active)
  if (loopDragHandler_->mouseUp(e, adjustedX, adjustedY))
    return;

  // Delegate to current mode handler
  if (currentHandler_)
  {
    currentHandler_->mouseUp(e, adjustedX, adjustedY);
    updatePreviewButtonBounds();
  }
}

void PianoRollComponent::mouseMove(const juce::MouseEvent &e)
{
  // N8 (D-348): hovering a note must not open or change the inspector's
  // notebook. Region activation stays in the click paths (mouseDown and the
  // Alt-click), which call prepareTrackPointer() themselves; doing it here
  // swapped the active project and the inspector just by passing the pointer.

  const bool showZoomCursor = isCanvasPoint(e) && isModifierZoomDrag(e);
  const float adjustedX =
      e.x - pianoKeysWidth + static_cast<float>(scrollX);
  const float adjustedY =
      e.y - headerHeight + static_cast<float>(scrollY);

  // 0.4.0 (V6): the pencil never shows note/tool hover controls.
  if (currentEditorTool == EditorTool::Pencil)
  {
    pencilPointerWorld = {adjustedX, adjustedY};
    setMouseCursor(pencilRightPress ? eraserMouseCursor
                                    : canvasCursorForCurrentTool());
    if (pencilEraseActive)
      repaint();
    return;
  }

  // 0.3.0 (V4): hovering a join shows Transition + cursor and never edits.
  if (isCanvasPoint(e))
  {
    setTransitionJoinHover(adjustedX, adjustedY);
    if (hoveredTransitionJoinIndex >= 0)
      return;
  }
  else
  {
    hoveredTransitionJoinIndex = -1;
  }

  Note *noteAtPointer = nullptr;
  if (e.y >= headerHeight && e.x >= pianoKeysWidth)
    noteAtPointer = findNoteAt(adjustedX, adjustedY);

  const bool altControlsNoteSnap =
      editMode == EditMode::Select && noteAtPointer != nullptr;
  if (!showZoomCursor && isCanvasPoint(e) && e.mods.isAltDown() &&
      !altControlsNoteSnap)
  {
    setMouseCursor(juce::MouseCursor::UpDownResizeCursor); // Alt-drag: vertical zoom
    return;
  }

  // Hide the bound take outside the track's playback windows, rather than
  // treating any one region as the interaction boundary.
  const bool overHoverControls = hoveredNote &&
      ((pitchToolHandles && pitchToolHandles->containsLayoutPoint(adjustedX, adjustedY)) ||
       findPreviewButtonNoteAt(adjustedX, adjustedY));
  if (!showZoomCursor && isCanvasPoint(e) && regionPreviews &&
      !regionPreviews->empty() && !overHoverControls &&
      findTrackRegionAtPointer(e.position) == nullptr)
  {
    setHoveredNote(nullptr);
    loopDragHandler_->mouseMove(e, adjustedX, adjustedY);
    setMouseCursor(loopDragHandler_->isHoveringHandle()
                       ? juce::MouseCursor::LeftRightResizeCursor
                       : juce::MouseCursor::NormalCursor);
    return;
  }

  // A note directly under the pointer owns the hover. The retired per-note
  // controls no longer extend that area, so leaving the note clears it.
  Note *noteUnderMouse = noteAtPointer;
  if (!noteUnderMouse && hoveredNote && pitchToolHandles &&
      !pitchToolHandles->isEmpty() &&
      pitchToolHandles->hitTest(adjustedX, adjustedY) >= 0)
  {
    // Kept for the future floating tools section: a handle hit keeps the
    // owner visible.
    noteUnderMouse = hoveredNote;
  }
  // Pitch Drawing mode uses its own point hover treatment. Split mode must wait until
  // its handler has resolved merge-boundary hover before changing hoveredNote.
  // Otherwise the preview/reset child components are shown and hidden again
  // during the same mouse event, which can stall the Windows mouse-message
  // loop while a custom cursor is active over a boundary.
  if (editMode != EditMode::Split)
    setHoveredNote(editMode == EditMode::PitchDrawing ? nullptr : noteUnderMouse);

  // Loop timeline cursor handling (always active)
  loopDragHandler_->mouseMove(e, adjustedX, adjustedY);

  // Delegate to current mode handler
  if (currentHandler_)
    currentHandler_->mouseMove(e, adjustedX, adjustedY);

  // A merge boundary draws its own two-note hover treatment. Resolve the
  // split-mode hover once, after boundary hit-testing, so child controls never
  // enter a transient visible state over the boundary.
  if (editMode == EditMode::Split)
    setHoveredNote(splitHandler_ && splitHandler_->isHoveringMergeBoundary()
                       ? nullptr
                       : noteUnderMouse);

  // Pitch tool handle hover (uses raw event coordinates, not world-adjusted)
  if (editMode == EditMode::Select && pitchToolHandles && !pitchToolHandles->isEmpty() &&
      e.y >= headerHeight && e.x >= pianoKeysWidth)
  {
    int hitIndex = pitchToolHandles->hitTest(adjustedX, adjustedY);
    if (hitIndex != hoveredPitchToolHandle)
    {
      hoveredPitchToolHandle = hitIndex;
      pitchToolHandles->setHoveredHandleIndex(hitIndex);
      repaint();
    }
  }
  else if (hoveredPitchToolHandle != -1)
  {
    hoveredPitchToolHandle = -1;
    if (pitchToolHandles)
      pitchToolHandles->setHoveredHandleIndex(-1);
    repaint();
  }

  // Cycle handles take priority over every edit-mode cursor. Once the pointer
  // leaves a handle, the active tool immediately restores its canvas cursor.
  if (loopDragHandler_ && loopDragHandler_->isHoveringHandle())
  {
    setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
  }
  else if (showZoomCursor)
  {
    setMouseCursor(zoomMouseCursor);
  }
  else if (editMode == EditMode::Select)
  {
    // 0.3.9: the Main tool owns the two contextual gestures of the note:
    // stretch on a lateral border (shared bar included) and split on the top
    // strip. Every other tool shows its own toolbar icon.
    const Note *noteUnderPointer =
        (isCanvasPoint(e) && e.y >= headerHeight)
            ? findNoteAt(adjustedX, adjustedY)
            : nullptr;
    if (!isCanvasPoint(e))
      setMouseCursor(juce::MouseCursor::NormalCursor);
    else if (currentEditorTool == EditorTool::Main)
    {
      if (noteUnderPointer != nullptr &&
          isNoteTopZone(*noteUnderPointer, adjustedY))
        setMouseCursor(splitMouseCursor);
      else if (pointerTimingStretchHoverAt(adjustedX, adjustedY))
        setMouseCursor(stretchMouseCursor);
      else
        setMouseCursor(juce::MouseCursor::NormalCursor);
    }
    else if (currentEditorTool == EditorTool::Fade)
      setMouseCursor(canvasCursorForFadeAt(adjustedX, adjustedY));
    else
      setMouseCursor(canvasCursorForCurrentTool());
  }
  else if (editMode == EditMode::Split)
  {
    if (!isCanvasPoint(e))
      setMouseCursor(juce::MouseCursor::NormalCursor);
    else
    {
      const bool hoveringMergeBoundary =
          splitHandler_ && splitHandler_->isHoveringMergeBoundary();
      const bool hoveringNote =
          splitHandler_ && splitHandler_->getSplitGuideNote() != nullptr;
      setMouseCursor(hoveringMergeBoundary
                         ? mergeMouseCursor
                         : (hoveringNote ? splitMouseCursor
                                         : canvasCursorForCurrentTool()));
    }
  }
  else if (editMode == EditMode::PitchDrawing)
  {
    if (!isCanvasPoint(e) || !pitchDrawingHandler_)
      setMouseCursor(juce::MouseCursor::NormalCursor);
    else if (pitchDrawingHandler_->isHoveringAnchor())
      setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    else
      setMouseCursor(pitchDrawingHandler_->isPointerOverPitchRegion()
                         ? juce::MouseCursor::CrosshairCursor
                         : canvasCursorForCurrentTool());
  }
  else if (editMode == EditMode::Timing)
  {
    // TimingHandler owns edge-specific cursor arbitration.
  }
}

void PianoRollComponent::mouseEnter(const juce::MouseEvent &e)
{
  // The pointer may enter from a toolbar child whose pointing-hand cursor was
  // active when the edit mode changed. Re-run canvas cursor arbitration on
  // entry instead of waiting for a later move event.
  mouseMove(e);
}

void PianoRollComponent::modifierKeysChanged(
    const juce::ModifierKeys &modifiers)
{
  const auto mousePosition = getMouseXYRelative();
  const bool mouseOverCanvas =
      mousePosition.x >= pianoKeysWidth && mousePosition.y >= headerHeight &&
      mousePosition.x < pianoKeysWidth + getVisibleContentWidth() &&
      mousePosition.y < headerHeight + getVisibleContentHeight();
  const float worldX = mousePosition.x - pianoKeysWidth +
                       static_cast<float>(scrollX);
  const float worldY = mousePosition.y - headerHeight +
                       static_cast<float>(scrollY);
  const bool pointerOverNote =
      mouseOverCanvas && editMode == EditMode::Select &&
      findNoteAt(worldX, worldY) != nullptr;

#if JUCE_MAC
  const bool zoomModifierDown = modifiers.isCommandDown();
#else
  const bool zoomModifierDown = modifiers.isCtrlDown();
#endif

  if (zoomModifierDown && mouseOverCanvas)
    setMouseCursor(zoomMouseCursor);
  else if (modifierPanDragActive)
    setMouseCursor(juce::MouseCursor::DraggingHandCursor);
  else if (modifiers.isAltDown() && mouseOverCanvas && !pointerOverNote)
    setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
  else
    updateMouseCursorForEditMode();
}

void PianoRollComponent::mouseExit(const juce::MouseEvent &)
{
  if (editMode == EditMode::PitchDrawing && pitchDrawingHandler_)
    pitchDrawingHandler_->clearHover();

  if (previewButton.isMouseOverOrDragging() ||
      resetButton.isMouseOverOrDragging())
    return;

  setHoveredNote(nullptr);
}
