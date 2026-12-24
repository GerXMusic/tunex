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


void PianoRollComponent::mouseDown(const juce::MouseEvent &e)
{
  swallowGestureUntilMouseUp = false;
  // 0.4.0 (V2): every new press starts without a selection-preview candidate;
  // the selection handler sets one only for an explicit single-note click.
  selectionAuditionCandidate = nullptr;
  mouseDownTrackTargets.reset(); // fetched at most once for this click
  // D-285/2: un gesto nuevo empieza con el primer clic. La marca de «acabo de
  // cortar» solo vive hasta el mouseDoubleClick del mismo doble clic.
  if (e.getNumberOfClicks() < 2)
    splitJustPerformed = false;

  if (!project)
  {
    // The active region may still be analysing; the other regions stay
    // clickable so the user can move on to one that is ready.
    if (e.mods.isLeftButtonDown() && isCanvasPoint(e) && onInactiveRegionClicked)
    {
      if (const auto *region = findTrackRegionAtPointer(e.position))
      {
        const juce::String key = region->key;
        swallowGestureUntilMouseUp = true;
        onInactiveRegionClicked(key);
        repaint();
      }
    }
    return;
  }

  float adjustedX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
  float adjustedY = e.y - headerHeight + static_cast<float>(scrollY);
  if (e.getNumberOfClicks() <= 1)
    clickStartedOnSegment =
        isCanvasPoint(e) && findNoteAt(adjustedX, adjustedY) != nullptr;

  // 0.4.0 (V6): the pencil owns the press before the selection/menu paths.
  // Right press becomes the eraser (or a deferred menu when outside the trace).
  if (currentEditorTool == EditorTool::Pencil && isCanvasPoint(e))
  {
    if (onHideToolPill)
      onHideToolPill();
    if (beginPencilGestureAt(e, adjustedX, adjustedY))
      return;
  }

  if (e.mods.isPopupMenu() && isCanvasPoint(e))
  {
    // One menu for the whole piano roll: note actions when the pointer is on a
    // segment, the edit block and the tool strip in the same popup. The old
    // floating pill is hidden first so the two never coexist.
    if (onHideToolPill)
      onHideToolPill();
    showCanvasMenuAt(e.getScreenPosition(), findNoteAt(adjustedX, adjustedY));
    return;
  }
  if (onHideToolPill)
    onHideToolPill();

  // Boton central: sobre el ruler, scrub de transporte (como REAPER); sobre el
  // lienzo, herramienta de mano para moverse por el piano roll (Melodyne, pedido
  // 2026-11-23).
  if (e.mods.isMiddleButtonDown() && e.x >= pianoKeysWidth)
  {
    if (e.y < headerHeight)
    {
      middleButtonScrubActive = true;
      double time = std::max(getTimelineStart(), xToTime(adjustedX));
      setCursorTime(time);
      if (onSeek)
        onSeek(time);
    }
    else
    {
      middlePanActive = true;
      middlePanLastPosition = e.position;
      setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    }
    return;
  }

  // 0.3.0 (V4): the connector of an editable join takes the press before the
  // normal pitch drag.
  if (isCanvasPoint(e) && e.mods.isLeftButtonDown() &&
      beginTransitionJoinGestureAt(adjustedX, adjustedY))
    return;

  // 0.3.0 (V2): Mano and Lupa are view tools. They run before any note handler
  // and never touch the selection, the history or the notes.
  if (isCanvasPoint(e) && e.mods.isLeftButtonDown())
  {
    if (currentEditorTool == EditorTool::Pan)
    {
      viewPanActive = true;
      viewPanLastPosition = e.position;
      setMouseCursor(juce::MouseCursor::DraggingHandCursor);
      return;
    }
    if (currentEditorTool == EditorTool::Zoom)
    {
      modifierZoomDragActive = true;
      modifierZoomVerticalOnly = false;
      modifierZoomLastPosition = e.position;
      setMouseCursor(juce::MouseCursor::CrosshairCursor);
      return;
    }
    // 0.3.0 (V3): Formant, Amplitude, Modulation and Tilt drag vertically on
    // the note and edit only their own parameter. The pitch body drag is not
    // reachable here.
    if ((currentEditorTool == EditorTool::Formant ||
         currentEditorTool == EditorTool::Amplitude ||
         currentEditorTool == EditorTool::PitchModulation ||
         currentEditorTool == EditorTool::PitchTilt) &&
        beginParamGestureAt(adjustedX, adjustedY))
      return;
    // V3 (0.3.7): in the Formant tool the body is not a formant target. Swallow
    // the press so it cannot start a pitch drag; the strip is the only handle.
    if (currentEditorTool == EditorTool::Formant &&
        findNoteAt(adjustedX, adjustedY) != nullptr)
      return;
  }

  // Cmd-click on a segment toggles its selection (VariAudio); zoom-drag
  // stays available from empty canvas.
  const bool cmdClickOnSegment =
      editMode == EditMode::Select && findNoteAt(adjustedX, adjustedY) != nullptr;
  if (isCanvasPoint(e) && isModifierZoomDrag(e) && !cmdClickOnSegment)
  {
    modifierZoomDragActive = true;
    modifierZoomVerticalOnly = false;
    modifierZoomLastPosition = e.position;
    return;
  }

  if (isCanvasPoint(e) && e.mods.isAltDown())
  {
    if (const auto* region = findTrackRegionAtPointer(e.position, true)) {
      const double offset = region->projectHostOffsetSeconds;
      const auto* boundWindow = findActiveRegionPreview();
      if (onInactiveRegionClicked && (region->project != project ||
          !juce::approximatelyEqual(offset, projectToTimeline(0.0)) ||
          !boundWindow || boundWindow->key != region->key)) {
        const auto key = region->key;
        onInactiveRegionClicked(key);
        adjustedX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
        adjustedY = e.y - headerHeight + static_cast<float>(scrollY);
      }
    }
  }
  // On a segment: Alt ignora el iman (sin snap) y Alt-click sin arrastre corta el
  // segmento; en el resto del lienzo Alt-drag hace zoom vertical.
  const bool altNoteDrag =
      editMode == EditMode::Select && findNoteAt(adjustedX, adjustedY) != nullptr;
  if (isCanvasPoint(e) && isModifierPanDrag(e) && !altNoteDrag)
  {
    // Plain drag on empty canvas pans, so Option/Alt-drag zooms vertically
    // (Cmd-drag keeps zooming both axes).
    modifierZoomDragActive = true;
    modifierZoomVerticalOnly = true;
    modifierZoomLastPosition = e.position;
    setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
    return;
  }

  // D-285: un arrastre con clic izquierdo en vacio dibuja el recuadro de
  // seleccion (Melodyne), no panea. El paneo queda en el boton central (arriba)
  // y en Alt-arrastre. El clic simple en vacio sigue deseleccionando: el
  // SelectHandler arranca un recuadro de tamano cero y lo cierra sin notas.
  // (Antes este bloque ponia modifierPanDragActive y se comia el recuadro.)

  // Handle timeline clicks - seek to position
  if (e.y < timelineHeight && e.x >= pianoKeysWidth)
  {
    double time = std::max(getTimelineStart(), xToTime(adjustedX));
    setCursorTime(time);
    if (onSeek)
      onSeek(time);
    return;
  }

  // Clicking a note name auditions its labelled pitch without changing the
  // current edit or transport state.
  if (e.x < pianoKeysWidth && e.y >= headerHeight &&
      e.y < getHeight() - (showHorizontalScrollBar ? 8 : 0))
  {
    const float referenceOffset =
        ScaleUtils::getReferenceOffsetSemitones(pitchReferenceHz);
    // yToMidi() returns the note at the row's top edge and descends across
    // the row. Ceiling keeps every pixel in this rendered row mapped to its
    // label; rounding would switch to the adjacent note halfway down.
    const int midiNote = static_cast<int>(
        std::ceil(yToMidi(adjustedY) - referenceOffset));
    if (midiNote >= MIN_MIDI_NOTE && midiNote <= MAX_MIDI_NOTE &&
        onPianoKeyAudition)
    {
      pianoKeyAuditionMouseDown = true;
      onPianoKeyAudition(midiNote);
    }
    return;
  }

  // Handle loop timeline drag (always active, priority over edit modes)
  if (loopDragHandler_->mouseDown(e, adjustedX, adjustedY))
    return;

  // Ignore clicks outside main area
  if (e.y < headerHeight || e.x < pianoKeysWidth)
    return;

  if (beginTrackGesture(e)) return;

  // Bind the project owning this pointer hit internally, then deliver the
  // same event to its tool. Routing does not privilege the bound region.
  if (e.mods.isLeftButtonDown() && onInactiveRegionClicked && isCanvasPoint(e))
  {
    const auto* region = findTrackRegionAtPointer(e.position);
    const bool handleHit = hoveredNote && pitchToolHandles &&
        pitchToolHandles->containsLayoutPoint(adjustedX, adjustedY);
    const double regionOffset = region ? region->projectHostOffsetSeconds
        : projectToTimeline(0.0);
    const auto* boundWindow = findActiveRegionPreview();
    if (region && !handleHit && (region->project != project ||
        !juce::approximatelyEqual(regionOffset, projectToTimeline(0.0)) ||
        !boundWindow || boundWindow->key != region->key))
    {
      const juce::String key = region->key; // previews may be replaced below
      const auto* requestedProject = region->project;
      const double previousHostScroll = getHostScrollSeconds();
      const double previousScrollY = scrollY;

      onInactiveRegionClicked(key);
      repaint();

      // The new region may belong to another modification (new project) or be
      // a sibling of this one (same project, new window and offset). Either
      // way the host view must not have moved for the click to carry on.
      const bool viewStill =
          std::abs(getHostScrollSeconds() - previousHostScroll) * pixelsPerSecond < 0.5 &&
          juce::approximatelyEqual(scrollY, previousScrollY);
      const bool continuesIntoRegion = project != nullptr && project == requestedProject &&
          viewStill && juce::approximatelyEqual(projectToTimeline(0.0), regionOffset);
      if (!continuesIntoRegion)
      {
        swallowGestureUntilMouseUp = true;
        return;
      }

      // Same screen point, now in the new region's time.
      adjustedX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
      adjustedY = e.y - headerHeight + static_cast<float>(scrollY);
      setHoveredNote(nullptr);
    }
    else if (regionPreviews && !regionPreviews->empty() && project != nullptr &&
             !region && !handleHit)
    {
      // Outside every region on this track: the active take's audio there is
      // hidden, so nothing may be edited. (Previews are published in track
      // mode only, so this is the track window, not a mode flag.)
      swallowGestureUntilMouseUp = true;
      return;
    }
  }

  // 0.3.12: the same Fade tool edits both sides. Only its border/node hit
  // starts a gesture; any other press on a note is swallowed so it cannot
  // become a pitch drag. This runs after region routing, so clicking another
  // item still activates it.
  if (isCanvasPoint(e) && e.mods.isLeftButtonDown() &&
      currentEditorTool == EditorTool::Fade)
  {
    if (beginFadeGestureAt(adjustedX, adjustedY))
      return;
    if (Note *note = findNoteAt(adjustedX, adjustedY))
    {
      auto selected = getSelectedNotes();
      if (std::find(selected.begin(), selected.end(), note) == selected.end())
      {
        selectOnlyNote(project, note);
        updatePitchToolHandlesFromSelection();
        repaint();
      }
    }
    return;
  }

  if (editMode == EditMode::Select)
  {
    if (auto *note = findPreviewButtonNoteAt(adjustedX, adjustedY))
    {
      triggerPreviewForNote(*note);
      return;
    }
  }

  // Delegate to current mode handler
  if (currentHandler_)
  {
    currentHandler_->mouseDown(e, adjustedX, adjustedY);
    updatePreviewButtonBounds();
  }
}

void PianoRollComponent::showCanvasMenuAt(juce::Point<int> screenPoint, Note* note)
{
  if (onCanvasMenuRequested)
  {
    onCanvasMenuRequested(screenPoint, note);
    return;
  }
  canvasPopupMenu::Content::State state;
  state.hasNote = note != nullptr;
  state.noteMuted = note != nullptr && note->isMuted();
  state.showAdvancedTools = editorUiMode == EditorUiMode::Advanced;
  state.canUndo = undoManager && undoManager->canUndo() && bool(onUndoRequested);
  state.canRedo = undoManager && undoManager->canRedo() && bool(onRedoRequested);
  state.activeTool = static_cast<int>(currentEditorTool);

  if (note != nullptr)
  {
    const auto targets = getResetTargetNotes(*note);
    const auto anyTarget = [&targets](bool (*predicate)(const Note&))
    {
      return std::any_of(targets.begin(), targets.end(),
                         [predicate](const Note* n) { return n && predicate(*n); });
    };
    // Con varias notas seleccionadas el menu ofrece siempre restablecer: tras
    // cortar y seleccionar las dos mitades los predicados de "editada" no lo ven
    // (pedido 2026-11-23).
    state.canRestore = targets.size() > 1 || anyTarget(hasPitchEdits) ||
                       anyTarget(hasFormantEdits) || anyTarget(hasAmplitudeEdits) ||
                       anyTarget(hasTimingEdits);
    state.canRestorePitch = anyTarget(hasPitchEdits);
    state.canRestoreFormant = anyTarget(hasFormantEdits);
    state.canRestoreAmplitude = anyTarget(hasAmplitudeEdits);
    state.canRestoreTiming = anyTarget(hasTimingEdits);
  }

  juce::PopupMenu menu;
  // The custom item paints the two cards; the menu window itself is invisible.
  menu.setLookAndFeel(&canvasPopupMenu::getLookAndFeel());
  auto choice = std::make_shared<int>(0);
  menu.addCustomItem(1, std::make_unique<canvasPopupMenu::Content>(choice, state));

  juce::Component::SafePointer<PianoRollComponent> safeThis(this);
  Note* notePtr = note;
  menu.showMenuAsync(
      juce::PopupMenu::Options()
          .withTargetScreenArea(juce::Rectangle<int>(screenPoint.x, screenPoint.y, 1, 1))
          .withDeletionCheck(*this),
      [safeThis, notePtr, choice, screenPoint](int result)
      {
        if (safeThis == nullptr || !safeThis->project || result == 0)
          return;
        const int action = *choice;
        // The note may have been deleted while the async menu was open; drop
        // the pointer before any action touches it.
        Note* clickedNote = notePtr;
        if (clickedNote != nullptr)
        {
          auto& notes = safeThis->project->getNotes();
          if (std::none_of(notes.begin(), notes.end(),
                           [clickedNote](const Note& candidate)
                           { return &candidate == clickedNote; }))
            clickedNote = nullptr;
        }
        // Melodyne applies a context-menu action to the clicked note. If it
        // was not part of the selection, make it the selection first (the
        // mute path below already does the same for a single note).
        const auto ensureClickedNoteSelected = [&]()
        {
          if (clickedNote == nullptr)
            return;
          auto selected = safeThis->getSelectedNotes();
          if (std::find(selected.begin(), selected.end(), clickedNote) !=
              selected.end())
            return;
          safeThis->selectOnlyNote(safeThis->project, clickedNote);
          safeThis->updatePitchToolHandlesFromSelection();
          safeThis->repaint();
        };
        // 0.6.4: macros were removed from this menu. Actions are mute,
        // unmute, delete, select all, undo, redo; restore is a hover-only
        // second card opened to the right of the main one.
        if (action >= 1 && action <= 3)
        {
          if (clickedNote == nullptr)
            return;
          if (action == 1 || action == 2)
          {
            // D-245: si la nota forma parte de la seleccion, se silencia la
            // seleccion; si no, solo esta nota.
            auto selected = safeThis->getSelectedNotes();
            const bool inSelection =
                std::find(selected.begin(), selected.end(), clickedNote) !=
                selected.end();
            if (!inSelection)
              selected.assign(1, clickedNote);
            safeThis->setMutedForNotes(selected, action == 1);
          }
          else
          {
            // D-299: igual que silenciar, la accion recae sobre la seleccion;
            // si la nota pulsada no estaba en ella, pasa a ser la seleccion.
            ensureClickedNoteSelected();
            safeThis->deleteSelection();
          }
          return;
        }
        if (action >= 4 && action <= 6)
        {
          safeThis->applyCanvasMenuChoice(action + 3);
          return;
        }
        if (isEditorToolChoice(action))
        {
          safeThis->applyCanvasMenuChoice(action);
          return;
        }
        if (action >= canvasPopupMenu::Content::kResetActionBase &&
            action < canvasPopupMenu::Content::kResetActionBase + 5)
        {
          if (clickedNote == nullptr)
            return;
          switch (action - canvasPopupMenu::Content::kResetActionBase)
          {
          case 0: safeThis->resetNoteEdits(*clickedNote); break;
          case 1:
            safeThis->resetNoteEdits(*clickedNote,
                                     NoteRestoreMode::Formant);
            break;
          case 2:
            safeThis->resetNoteEdits(*clickedNote,
                                     NoteRestoreMode::Amplitude);
            break;
          case 3: safeThis->resetNoteTiming(*clickedNote); break;
          case 4:
            safeThis->resetNoteEdits(*clickedNote, NoteRestoreMode::All);
            break;
          default: break;
          }
          return;
        }
      });
}

void PianoRollComponent::applyCanvasMenuChoice(int choice)
{
  if (isEditorToolChoice(choice))
  {
    const auto tool = static_cast<EditorTool>(choice - kEditorToolChoiceBase);
    if (onEditorToolRequested)
    {
      onEditorToolRequested(tool);
      return;
    }
    const EditMode mode = editModeForTool(tool);
    if (onEditModeRequested)
      onEditModeRequested(mode);
    else
      setEditMode(mode);
    return;
  }

  if (!project)
    return;
  if (choice == 7)
  {
    // N2: in track mode "select all" is the whole document (every visible note
    // of every item, deduplicated); in clip mode it stays the active project.
    if (!selectAllDocumentNotes())
      project->selectAllNotes();
    updatePitchToolHandlesFromSelection();
    updatePreviewButtonBounds();
    repaint();
  }
  else if (choice == 8 && onUndoRequested)
    onUndoRequested();
  else if (choice == 9 && onRedoRequested)
    onRedoRequested();
}
