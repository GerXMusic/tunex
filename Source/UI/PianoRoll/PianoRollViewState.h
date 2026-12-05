#pragma once

#include "../../Models/Project.h"
#include "../../Utils/Core/Constants.h"
#include "../GuiTypes.h"

#include <optional>

enum class EditMode
{
  Select = 0,
  // Value 1 belonged to the removed freehand tool.
  Split = 2,
  PitchDrawing = 3,
  Timing = 4
};

/** 0.3.0 (V2): the canvas mode each catalog tool switches to.
 *
 * Mano and Lupa keep the canvas in Select (their gesture is view-only and is
 * handled before the interaction handlers); the node curve reuses the pitch
 * drawing editor; Separation is the split tool and Time the timing one.
 */
inline EditMode editModeForTool(EditorTool tool)
{
  switch (tool)
  {
  case EditorTool::CurveNodes: return EditMode::PitchDrawing;
  case EditorTool::Separation: return EditMode::Split;
  // 0.3.0 (V6): the space variant shares the split interaction handler; the
  // handler distinguishes the gesture by the active tool.
  case EditorTool::SeparationWithSpace: return EditMode::Split;
  case EditorTool::Timing:     return EditMode::Timing;
  // 0.3.13: fades are a Select-mode edit with their own lateral drag.
  case EditorTool::FadeIn:
  case EditorTool::FadeOut:    return EditMode::Select;
  default:                     return EditMode::Select;
  }
}

struct PianoRollViewState
{
  int hoveredPitchToolHandle = -1;

  float pixelsPerSecond = DEFAULT_PIXELS_PER_SECOND;
  float pixelsPerSemitone = DEFAULT_PIXELS_PER_SEMITONE;

  double cursorTime = 0.0;
  double scrollX = 0.0;
  double scrollY = 0.0;

  EditMode editMode = EditMode::Select;

  bool showDeltaPitch = true;
  bool showBasePitch = false;
  bool showSegmentsDebug = false;
  bool showGameValuesDebug = false;
  bool showNoteFramesDebug = false;
  bool showUvInterpolationDebug = false;
  bool showActualF0Debug = false;
  bool showCleanedF0Debug = false;
  bool showVocoderF0Debug = false;
  bool snapToSemitoneDrag = false;
  DragSnapMode dragSnapMode = DragSnapMode::Chromatic;

  int pitchReferenceHz = 440;
  TimelineDisplayMode timelineDisplayMode = TimelineDisplayMode::Beats;
  int timelineBeatNumerator = 4;
  int timelineBeatDenominator = 4;
  double timelineTempoBpm = 120.0;
  TimelineGridDivision timelineGridDivision = TimelineGridDivision::Quarter;
  bool timelineSnapCycle = false;

  // Cycle (loop) range editing on the timeline. Disabled when the plugin
  // cannot drive the host transport (non-ARA plugin mode).
  bool cycleEditEnabled = true;

  ScaleMode selectedScaleMode = ScaleMode::Chromatic;
  int selectedScaleRootNote = 0;
  std::optional<int> previewScaleRootNote;
  std::optional<ScaleMode> previewScaleMode;

  bool cacheInvalidated = true;
};
