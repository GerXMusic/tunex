#pragma once

#include "../../JuceHeader.h"
#include "../../Models/Project.h"
#include "BoxSelector.h"
#include "CoordinateMapper.h"
#include "NoteSplitter.h"
#include "PianoRollViewState.h"
#include "PitchEditor.h"
#include "PitchToolController.h"
#include "PitchToolHandles.h"

#include <functional>
#include <memory>

class PianoRollComponent;
class PitchUndoManager;

class PianoRollInteractionContext
{
public:
  explicit PianoRollInteractionContext(PianoRollComponent &component);

  Project *&project;
  PitchUndoManager *&undoManager;

  std::unique_ptr<CoordinateMapper> &coordMapper;
  std::unique_ptr<PitchEditor> &pitchEditor;
  std::unique_ptr<BoxSelector> &boxSelector;
  std::unique_ptr<NoteSplitter> &noteSplitter;
  std::unique_ptr<PitchToolHandles> &pitchToolHandles;
  std::unique_ptr<PitchToolController> &pitchToolController;

  PianoRollViewState &viewState;
  // 0.3.0 (V6): Split and SeparationWithSpace share EditMode::Split; the
  // handler reads the active tool to choose the click or the drag gesture.
  EditorTool &currentEditorTool;
  int &hoveredPitchToolHandle;
  float &pixelsPerSecond;
  float &pixelsPerSemitone;
  double &scrollX;
  bool &snapToSemitoneDrag;
  int &pitchReferenceHz;
  ScaleMode &selectedScaleMode;
  int &selectedScaleRootNote;

  juce::int64 &lastDragRepaintTime;
  static constexpr juce::int64 minDragRepaintInterval = 16;

  // D-285/2: el corte del doble clic de la franja superior marca que lo hizo
  // este mismo gesto, para que el `mouseDoubleClick` que llega despues no lo
  // vuelva a unir («hace el corte y lo cancela al instante»).
  bool &splitJustPerformed;

  std::function<void(Note *)> &onNoteSelected;
  std::function<void()> &onPitchEdited;
  std::function<void()> &onPitchEditFinished;
  std::function<void()> &onPitchPreviewRenderRequested;
  std::function<void()> &onPitchEditCommitted;
  std::function<void(const Note &)> &onNoteDragAudition;
  std::function<void()> &onNoteDragAuditionFinished;
  // 0.4.0 (V2): explicit single-note selection preview.
  Note *&selectionAuditionCandidate;
  std::function<void(const Note &)> &onNoteSelectedAudition;
  std::function<void()> &onProjectAuditionCancelRequested;
  // 0.4.2 (V1.3): a selection audition became a drag.
  std::function<void()> &onSelectionAuditionDragStarted;
  std::function<void(const LoopRange &)> &onLoopRangeChanged;
  std::function<void(int, int)> &onReinterpolateUV;

  void repaint();
  void setMouseCursor(const juce::MouseCursor &cursorType);
  // 0.3.9: per-tool cursors and the Main-tool border stretch (forwarded to the
  // component so the handlers do not need the whole class).
  juce::MouseCursor canvasCursorForCurrentTool() const;
  const juce::MouseCursor &stretchCursor() const;
  bool pointerTimingStretchHoverAt(float worldX, float worldY) const;
  bool beginPointerTimingStretchAt(float worldX, float worldY);

  float midiToY(float midiNote) const;
  float yToMidi(float y) const;
  float timeToX(double time) const;
  double xToTime(float x) const;
  double snapTimeToTimelineGrid(double timeSeconds) const;
  bool isCanvasPoint(const juce::MouseEvent &e) const;

  Note *findNoteAt(float x, float y);
  // Melodyne: franja superior de la nota = zona de corte.
  bool isNoteTopZone(const Note &note, float worldY) const;
  std::vector<Note *> getSelectedNotes() const;
  void updatePitchToolHandlesFromSelection();
  void invalidateWaveformCache();
  void invalidateBasePitchCache();
  void updatePitchDrawingConfirmation();
  bool handleSmartControlClick(float worldX, float worldY,
                               const juce::ModifierKeys &mods);
  PitchEditor::DragSnapKind resolveDragSnapKind(const juce::ModifierKeys &mods) const;
  void setHoveredNote(Note *note);
  void selectFollowingSamePitch(Note &note);
  // N9 (D-349): the selection has one owner; the handlers go through these.
  void selectOnlyNote(Project *owner, Note *note);
  void toggleNoteSelection(Project *owner, Note *note);
  void clearNoteSelection();
  void applyItemBoxSelection(const std::vector<Note *> &notes);

private:
  PianoRollComponent &component;
};
