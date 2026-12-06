#include "PianoRollInteractionContext.h"
#include "../PianoRollComponent.h"

PianoRollInteractionContext::PianoRollInteractionContext(
    PianoRollComponent &component)
    : project(component.project), undoManager(component.undoManager),
      coordMapper(component.coordMapper), pitchEditor(component.pitchEditor),
      boxSelector(component.boxSelector), noteSplitter(component.noteSplitter),
      pitchToolHandles(component.pitchToolHandles),
      pitchToolController(component.pitchToolController),
      viewState(component.viewState),
      currentEditorTool(component.currentEditorTool),
      hoveredPitchToolHandle(component.hoveredPitchToolHandle),
      pixelsPerSecond(component.pixelsPerSecond),
      pixelsPerSemitone(component.pixelsPerSemitone),
      scrollX(component.scrollX),
      snapToSemitoneDrag(component.snapToSemitoneDrag),
      pitchReferenceHz(component.pitchReferenceHz),
      selectedScaleMode(component.selectedScaleMode),
      selectedScaleRootNote(component.selectedScaleRootNote),
      lastDragRepaintTime(component.lastDragRepaintTime),
      splitJustPerformed(component.splitJustPerformed),
      onNoteSelected(component.onNoteSelected),
      onPitchEdited(component.onPitchEdited),
      onPitchEditFinished(component.onPitchEditFinished),
      onPitchPreviewRenderRequested(component.onPitchPreviewRenderRequested),
      onPitchEditCommitted(component.onPitchEditCommitted),
      onNoteDragAudition(component.onNoteDragAudition),
      onNoteDragAuditionFinished(component.onNoteDragAuditionFinished),
      selectionAuditionCandidate(component.selectionAuditionCandidate),
      onNoteSelectedAudition(component.onNoteSelectedAudition),
      onProjectAuditionCancelRequested(component.onProjectAuditionCancelRequested),
      onSelectionAuditionDragStarted(component.onSelectionAuditionDragStarted),
      onLoopRangeChanged(component.onLoopRangeChanged),
      onReinterpolateUV(component.onReinterpolateUV), component(component)
{
}

void PianoRollInteractionContext::repaint() { component.repaint(); }

bool PianoRollInteractionContext::isNoteTopZone(const Note &note,
                                                float worldY) const
{
  return component.isNoteTopZone(note, worldY);
}

void PianoRollInteractionContext::setMouseCursor(
    const juce::MouseCursor &cursorType)
{
  component.setMouseCursor(cursorType);
}

juce::MouseCursor PianoRollInteractionContext::canvasCursorForCurrentTool() const
{
  return component.canvasCursorForCurrentTool();
}

const juce::MouseCursor &PianoRollInteractionContext::stretchCursor() const
{
  return component.stretchCursor();
}

bool PianoRollInteractionContext::pointerTimingStretchHoverAt(
    float worldX, float worldY) const
{
  return component.pointerTimingStretchHoverAt(worldX, worldY);
}

bool PianoRollInteractionContext::beginPointerTimingStretchAt(float worldX,
                                                              float worldY)
{
  return component.beginPointerTimingStretchAt(worldX, worldY);
}

float PianoRollInteractionContext::midiToY(float midiNote) const
{
  return component.midiToY(midiNote);
}

float PianoRollInteractionContext::yToMidi(float y) const
{
  return component.yToMidi(y);
}

float PianoRollInteractionContext::timeToX(double time) const
{
  return component.timeToX(time);
}

double PianoRollInteractionContext::xToTime(float x) const
{
  return component.xToTime(x);
}

double PianoRollInteractionContext::snapTimeToTimelineGrid(
    double timeSeconds) const
{
  return component.snapTimeToTimelineGrid(timeSeconds);
}

bool PianoRollInteractionContext::isCanvasPoint(
    const juce::MouseEvent &e) const
{
  return component.isCanvasPoint(e);
}

Note *PianoRollInteractionContext::findNoteAt(float x, float y)
{
  return component.findNoteAt(x, y);
}

std::vector<Note *> PianoRollInteractionContext::getSelectedNotes() const
{
  return component.getSelectedNotes();
}

void PianoRollInteractionContext::updatePitchToolHandlesFromSelection()
{
  component.updatePitchToolHandlesFromSelection();
}

void PianoRollInteractionContext::invalidateWaveformCache()
{
  component.invalidateWaveformCache();
}

void PianoRollInteractionContext::invalidateBasePitchCache()
{
  component.invalidateBasePitchCache();
}

void PianoRollInteractionContext::updatePitchDrawingConfirmation()
{
  component.updatePitchDrawingConfirmationPopup();
}

bool PianoRollInteractionContext::handleSmartControlClick(
    float worldX, float worldY, const juce::ModifierKeys &mods)
{
  return component.handleSmartControlClick(worldX, worldY, mods);
}

PitchEditor::DragSnapKind PianoRollInteractionContext::resolveDragSnapKind(
    const juce::ModifierKeys &mods) const
{
  return component.resolveDragSnapKind(mods);
}

void PianoRollInteractionContext::setHoveredNote(Note *note)
{
  component.setHoveredNote(note);
}

void PianoRollInteractionContext::selectFollowingSamePitch(Note &note)
{
  component.selectFollowingSamePitch(note);
}

void PianoRollInteractionContext::selectOnlyNote(Project *owner, Note *note)
{
  component.selectOnlyNote(owner, note);
}

void PianoRollInteractionContext::toggleNoteSelection(Project *owner,
                                                      Note *note)
{
  component.toggleNoteSelection(owner, note);
}

void PianoRollInteractionContext::clearNoteSelection()
{
  component.clearNoteSelection();
}

void PianoRollInteractionContext::applyItemBoxSelection(
    const std::vector<Note *> &notes)
{
  component.applyItemBoxSelection(notes);
}
