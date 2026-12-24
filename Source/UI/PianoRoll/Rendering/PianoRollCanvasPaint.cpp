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
#include "../../../Utils/Core/NoteFadeEnvelope.h"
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
#include "../VisiblePitch.h"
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


juce::String PianoRollComponent::estimatedKeyLabel(const Project *project)
{
  if (project == nullptr || !project->hasDetectedKey())
    return TR("scale.no_estimate");
  static const char *roots[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                "F#", "G",  "G#", "A",  "A#", "B"};
  const int root = juce::jlimit(0, 11, project->getDetectedScaleRootNote());
  const juce::String mode = project->getDetectedScaleMode() == ScaleMode::Minor
                                ? TR("scale.minor")
                                : TR("scale.major");
  return TR("scale.estimated") + ": " + juce::String(roots[root]) + " " + mode;
}

void PianoRollComponent::drawEstimatedKeyBadge(juce::Graphics &g)
{
  const auto text = estimatedKeyLabel(project);
  const auto font = AppFont::getFont(11.5f);
  const int textWidth =
      juce::GlyphArrangement::getStringWidthInt(font, text) + 14;
  juce::Rectangle<int> badge(pianoKeysWidth + 8, headerHeight + 6,
                             juce::jmin(textWidth, getWidth() - pianoKeysWidth - 24),
                             18);
  if (badge.getWidth() <= 14)
    return;
  g.setColour(APP_COLOR_SURFACE_RAISED.withAlpha(0.92f));
  g.fillRoundedRectangle(badge.toFloat(), 5.0f);
  g.setColour(APP_COLOR_BORDER_SUBTLE);
  g.drawRoundedRectangle(badge.toFloat().reduced(0.5f), 5.0f, 1.0f);
  g.setColour(APP_COLOR_TEXT_PRIMARY.withAlpha(0.90f));
  g.setFont(font);
  g.drawText(text, badge.reduced(7, 0), juce::Justification::centredLeft,
             true);
}

void PianoRollComponent::paint(juce::Graphics &g)
{
  // D-180: measurement only.
  const double paintStartMs = juce::Time::getMillisecondCounterHiRes();
  ++paintCount;

  updatePitchToolHandlesFromSelection();

  // 0.6.5 (D-531): neutral header and theme-aware borders; no fixed dark/bluish
  // colours survive in light mode.
  g.fillAll(APP_COLOR_BACKGROUND);
  g.setColour(APP_COLOR_TIMELINE);
  g.fillRect(0, 0, getWidth(), headerHeight);

  const int horizontalScrollBarSize =
      showHorizontalScrollBar ? APP_SCROLLBAR_THICKNESS : 0;
  constexpr int verticalScrollBarSize = APP_SCROLLBAR_THICKNESS;
  auto contentBounds = getLocalBounds();

  g.setColour(APP_COLOR_SCROLLBAR_TRACK);
  g.fillRect(getWidth() - verticalScrollBarSize, 0, verticalScrollBarSize,
             headerHeight);
  g.fillRect(getWidth() - verticalScrollBarSize, headerHeight,
             verticalScrollBarSize,
             getHeight() - headerHeight - horizontalScrollBarSize);
  if (showHorizontalScrollBar)
  {
    g.fillRect(0, getHeight() - horizontalScrollBarSize, pianoKeysWidth,
               horizontalScrollBarSize);
    g.fillRect(pianoKeysWidth, getHeight() - horizontalScrollBarSize,
               getWidth() - pianoKeysWidth - verticalScrollBarSize,
               horizontalScrollBarSize);
    g.fillRect(getWidth() - verticalScrollBarSize,
               getHeight() - horizontalScrollBarSize,
               verticalScrollBarSize, horizontalScrollBarSize);
  }

  // Create clipping region for main area (below timelines)
  auto mainArea = contentBounds
                      .withTrimmedLeft(pianoKeysWidth)
                      .withTrimmedTop(headerHeight)
                      .withTrimmedBottom(horizontalScrollBarSize)
                      .withTrimmedRight(verticalScrollBarSize);

  // Draw row backgrounds first, then waveform, then grid lines/content.
  {
    juce::Graphics::ScopedSaveState saveState(g);
    g.reduceClipRegion(mainArea);
    g.setOrigin(pianoKeysWidth - static_cast<int>(scrollX),
                headerHeight - static_cast<int>(scrollY));
    drawGrid(g, true, false);
  }

  {
    juce::Graphics::ScopedSaveState saveState(g);
    g.reduceClipRegion(mainArea);
    // Melodyne carries the waveform inside each note, not as a full-canvas
    // backdrop; drawing the take twice made the editor read as a waveform
    // viewer. Keep the hook for the debug views, but off by default.
    // drawBackgroundWaveform(g, mainArea);
  }

  // Draw scrolled content (grid lines, notes, pitch curves, handles)
  {
    juce::Graphics::ScopedSaveState saveState(g);
    g.reduceClipRegion(mainArea);
    g.setOrigin(pianoKeysWidth - static_cast<int>(scrollX),
                headerHeight - static_cast<int>(scrollY));

    drawGrid(g, false, true);
    drawRegionPreviews(g);
    drawInactiveRegionEdits(g, mainArea);
    // V3/D-403 order (D-401): inactive region -> pinned notes -> NON-ACTIVE
    // guides -> active notes -> the active guide's contour (drawn above the
    // notes, see drawMidiGuideGhostOutlines). The guides still sit below the
    // active notes, so nothing is filled over an edit.
    drawPinnedTrackNotes(g, mainArea);
    drawMidiGuideGhosts(g);
    drawAudioSourceRegionOverlay(g);
    drawLoopOverlay(g);

    // Track mode shows the active modification only through its region's
    // window; the rest of the take would sit on top of the other regions.
    std::optional<juce::Graphics::ScopedSaveState> trackClip;
    if (const auto span = getTrackModeActiveSpan())
    {
      trackClip.emplace(g);
      const float height =
          (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
      g.reduceClipRegion(juce::Rectangle<float>(
                             timeToX(span->first), 0.0f,
                             timeToX(span->second) - timeToX(span->first),
                             height)
                             .getSmallestIntegerContainer());
    }

    drawGameChunksDebugOverlay(g);
    if (bypassView)
    {
      // Tarea 3: las notas en gris y en su posicion/altura de fuente (como la
      // melodia original sin modificar) y la curva F0 de la fuente en gris.
      drawNotes(g, NoteRenderPass::Body);
      drawBypassSourceCurve(g);
    }
    else
    {
      drawNotes(g, NoteRenderPass::Body);
      drawNotes(g, NoteRenderPass::HoverShadow);
      drawNotes(g, NoteRenderPass::HoveredBody);
      drawPitchCurves(g);
    }
    if (currentHandler_)
      currentHandler_->draw(g);
    if (!bypassView)
      drawNotes(g, NoteRenderPass::Overlay);
    // 0.3.12: gain envelopes over the notes that carry a fade, or over the
    // note being dragged in the Fade in / Fade out tools.
    if (!bypassView)
      drawFadeEnvelopes(g);
    // 0.3.0 (V4): the transition connectors of the editable joins.
    if (!bypassView)
      drawTransitionConnectors(g);
    // V2/D-373: outline of a ghost covered by an ACTIVE note, above the notes
    // and without touching their body (outline only, no fill).
    drawMidiGuideGhostOutlines(g);
    // 0.3.0 (V3): in the Formant tool every note shows its drag rectangle.
    if (currentEditorTool == EditorTool::Formant && !bypassView)
      drawFormantBoxes(g);
    drawGameValuesDebugOverlay(g);
    drawSelectionRect(g);

    // Draw pitch tool handles in world space (transform applied by g.setOrigin above)
    if (editMode == EditMode::Select && currentEditorTool != EditorTool::Pencil &&
        pitchToolHandles && !pitchToolHandles->isEmpty())
    {
      pitchToolHandles->draw(g);
    }
  }

  // 0.4.0 (V6): the eraser footprint follows the pointer while it is held.
  if (pencilEraseActive)
  {
    const float screenX = pianoKeysWidth + pencilPointerWorld.x -
                          static_cast<float>(scrollX);
    const float screenY = headerHeight + pencilPointerWorld.y -
                          static_cast<float>(scrollY);
    g.setColour(juce::Colours::white.withAlpha(0.75f));
    g.drawEllipse(screenX - 6.0f, screenY - 6.0f, 12.0f, 12.0f, 1.5f);
    g.setColour(juce::Colours::white.withAlpha(0.12f));
    g.fillEllipse(screenX - 6.0f, screenY - 6.0f, 12.0f, 12.0f);
  }

  if (trackGestureActive && trackBoxSelecting) {
    const auto rect = juce::Rectangle<float>(trackGestureStart, trackGestureEnd);
    g.setColour(juce::Colours::white.withAlpha(0.05f)); g.fillRect(rect);
    g.setColour(juce::Colours::white.withAlpha(0.25f)); g.drawRect(rect);
  }
  // Draw timeline (above grid, scrolls horizontally)
  drawTimeline(g);
  drawLoopTimeline(g);
  // 0.4.0 (V4): estimated key. It is a suggestion from the analysis, drawn on
  // the canvas and never mixed with the manual key controls.
  drawEstimatedKeyBadge(g);

  // Timing boundaries use the full canvas height. Hide the stationary
  // playhead in Timing mode so it cannot be mistaken for an editable edge.
  if (editMode != EditMode::Timing || playbackActive)
  {
    float x = static_cast<float>(pianoKeysWidth) + timeToX(cursorTime) -
              static_cast<float>(scrollX);
    float cursorTop = static_cast<float>(headerHeight);
    float cursorBottom =
        static_cast<float>(getHeight() -
                           horizontalScrollBarSize); // Exclude scrollbar

    // Only draw if cursor is in visible area
    if (x >= pianoKeysWidth && x < getWidth() - verticalScrollBarSize)
    {
      g.setColour(APP_COLOR_PLAYHEAD);
      g.fillRect(x - 0.5f, cursorTop, 1.0f, cursorBottom - cursorTop);
    }
  }

  // Draw piano keys
  drawPianoKeys(g);

  g.setColour(APP_COLOR_BORDER_SUBTLE);
  g.drawVerticalLine(pianoKeysWidth, 0.0f,
                     static_cast<float>(getHeight() - horizontalScrollBarSize));

  const auto canvasBorderBounds = getLocalBounds()
                                      .withTrimmedRight(verticalScrollBarSize)
                                      .withTrimmedBottom(horizontalScrollBarSize);
  g.setColour(APP_COLOR_BORDER);
  g.drawRect(canvasBorderBounds, 1);

  // D-180: measurement only.
  lastPaintDurationMs =
      juce::Time::getMillisecondCounterHiRes() - paintStartMs;
  maxPaintDurationMs = std::max(maxPaintDurationMs, lastPaintDurationMs);
}

void PianoRollComponent::resized()
{
  auto bounds = getLocalBounds();
  const int horizontalScrollBarSize =
      showHorizontalScrollBar ? APP_SCROLLBAR_THICKNESS : 0;
  constexpr int verticalScrollBarSize = APP_SCROLLBAR_THICKNESS;

  if (showHorizontalScrollBar)
  {
    horizontalScrollBar.setBounds(
        pianoKeysWidth, bounds.getHeight() - horizontalScrollBarSize,
        bounds.getWidth() - pianoKeysWidth - verticalScrollBarSize,
        horizontalScrollBarSize);
  }
  else
  {
    horizontalScrollBar.setBounds({});
  }

  verticalScrollBar.setBounds(
      bounds.getWidth() - verticalScrollBarSize, headerHeight,
      verticalScrollBarSize,
      bounds.getHeight() - horizontalScrollBarSize - headerHeight);

  updateScrollBars();
  updatePreviewButtonBounds();
  updatePitchDrawingConfirmationPopup();
}

void PianoRollComponent::drawBackgroundWaveform(
    juce::Graphics &g, const juce::Rectangle<int> &visibleArea)
{
  // Cheap when unchanged; picks up a region resize restamping the span.
  waveformBackgroundRenderer->setProjectDrawRange(getTrackModeActiveSpan());
  waveformBackgroundRenderer->draw(g, visibleArea);
}

void PianoRollComponent::drawGrid(juce::Graphics &g, bool drawRowBackgrounds,
                                  bool drawGridLines)
{
  GridRenderer::Params params;
  const bool scaleViewActive =
      selectedScaleMode != ScaleMode::None &&
      selectedScaleMode != ScaleMode::Chromatic;
  params.scaleMode = scaleViewActive
                         ? previewScaleMode.value_or(selectedScaleMode)
                         : selectedScaleMode;
  params.scaleRootNote = previewScaleRootNote.value_or(selectedScaleRootNote);
  params.pitchAxisOffsetSemitones =
      ScaleUtils::getReferenceOffsetSemitones(pitchReferenceHz);
  params.timelineDisplayMode = timelineDisplayMode;
  params.tempoMap = hostTempoMap != nullptr && hostTempoMap->isValid()
                        ? hostTempoMap.get()
                        : nullptr;
  params.gridQuarterNotes = getTimelineGridQuarterNotes();
  params.gridSeconds = getTimelineGridSeconds();
  params.beatSeconds = getTimelineBeatSeconds();
  params.barSeconds = getTimelineBarSeconds();
  params.timelineDuration = getTimelineDuration();
  params.componentWidth = getWidth();
  params.visibleContentWidth = getVisibleContentWidth();
  params.visibleContentHeight = getVisibleContentHeight();
  params.drawRowBackgrounds = drawRowBackgrounds;
  params.drawGridLines = drawGridLines;
  gridRenderer->draw(g, params);
}

void PianoRollComponent::drawAudioSourceRegionOverlay(juce::Graphics &g)
{
  // Track mode reports its boundaries from the region previews; drawing the
  // canvas Project's own range as well read as a second, stray pair of lines.
  if (regionPreviews && !regionPreviews->empty()) return;
  if (!project)
    return;

  const auto &audioData = project->getAudioData();
  const double duration = static_cast<double>(audioData.getDuration());
  if (audioData.waveform.getNumSamples() <= 0 || duration <= 0.0)
    return;

  const float height =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  auto drawRange = [&](double startSeconds, double endSeconds,
                       bool drawBoundaries) {
    startSeconds = std::max(0.0, startSeconds);
    endSeconds = std::max(startSeconds, endSeconds);
    if (endSeconds <= startSeconds)
      return;
    const float startX = timeToX(startSeconds);
    const float endX = timeToX(endSeconds);
    // No backdrop fill: with the take no longer drawn behind the canvas, a
    // translucent rectangle across the region read as a stray box. Only the
    // source boundaries stay, faintly.
    if (drawBoundaries) {
      g.setColour(juce::Colours::white.withAlpha(0.12f));
      g.fillRect(startX - 0.5f, 0.0f, 1.0f, height);
      g.fillRect(endX - 0.5f, 0.0f, 1.0f, height);
    }
  };

  if (!audioData.playbackRegionRanges.empty()) {
    for (const auto &[start, end] : audioData.playbackRegionRanges)
      drawRange(start, end, true);
  } else {
    // Standalone is one continuous source: shade all visible bars as its
    // region and do not show a false audio-end boundary in the canvas.
    const double visibleEndSeconds =
        xToTime(static_cast<float>(scrollX + getVisibleContentWidth()));
    drawRange(audioData.timelineOffsetSeconds,
              std::max(duration, visibleEndSeconds), false);
  }
}

void PianoRollComponent::drawLoopOverlay(juce::Graphics &g)
{
  if (!project)
    return;

  double loopStartSeconds = 0.0;
  double loopEndSeconds = 0.0;
  bool loopEnabled = false;
  if (loopDragHandler_ && loopDragHandler_->isDragging())
  {
    loopStartSeconds = loopDragHandler_->getDragStartSeconds();
    loopEndSeconds = loopDragHandler_->getDragEndSeconds();
    loopEnabled = true;
  }
  else
  {
    const auto &loopRange = project->getLoopRange();
    loopStartSeconds = loopRange.startSeconds;
    loopEndSeconds = loopRange.endSeconds;
    loopEnabled = loopRange.enabled;
  }

  if (loopStartSeconds > loopEndSeconds)
    std::swap(loopStartSeconds, loopEndSeconds);

  if (loopEndSeconds <= loopStartSeconds)
    return;

  if (!loopEnabled)
    return;

  const float startX = timeToX(loopStartSeconds);
  const float endX = timeToX(loopEndSeconds);

  const float height =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;

  g.setColour(juce::Colours::white.withAlpha(0.04f));
  g.fillRect(startX, 0.0f, endX - startX, height);
}

void PianoRollComponent::drawTimeline(juce::Graphics &g)
{
  TimelineRenderer::TimelineParams params;
  params.displayMode = timelineDisplayMode;
  params.tempoMap = hostTempoMap != nullptr && hostTempoMap->isValid()
                        ? hostTempoMap.get()
                        : nullptr;
  params.gridQuarterNotes = getTimelineGridQuarterNotes();
  params.beatNumerator = timelineBeatNumerator;
  params.beatSeconds = getTimelineBeatSeconds();
  params.barSeconds = getTimelineBarSeconds();
  params.componentWidth = getWidth();
  timelineRenderer->drawTimeline(g, params);
}

void PianoRollComponent::drawLoopTimeline(juce::Graphics &g)
{
  TimelineRenderer::LoopParams params;
  params.displayMode = timelineDisplayMode;
  params.tempoMap = hostTempoMap != nullptr && hostTempoMap->isValid()
                        ? hostTempoMap.get()
                        : nullptr;
  params.gridQuarterNotes = getTimelineGridQuarterNotes();
  params.beatNumerator = timelineBeatNumerator;
  params.beatSeconds = getTimelineBeatSeconds();
  params.barSeconds = getTimelineBarSeconds();
  params.componentWidth = getWidth();
  params.loopStartSeconds = 0.0;
  params.loopEndSeconds = 0.0;
  params.loopEnabled = false;
  // Match prior behaviour: if there's no project, draw only the empty gutter.
  if (project)
  {
    if (loopDragHandler_ && loopDragHandler_->isDragging())
    {
      params.loopStartSeconds = loopDragHandler_->getDragStartSeconds();
      params.loopEndSeconds = loopDragHandler_->getDragEndSeconds();
      params.loopEnabled = true;
    }
    else
    {
      const auto &loopRange = project->getLoopRange();
      params.loopStartSeconds = loopRange.startSeconds;
      params.loopEndSeconds = loopRange.endSeconds;
      params.loopEnabled = loopRange.enabled;
    }
  }
  timelineRenderer->drawLoopTimeline(g, params);
}

void PianoRollComponent::drawPianoKeys(juce::Graphics &g)
{
  // 0.4.1 (V4): the manual scale is shown whenever one is active; the
  // estimated tonic is an independent mark and is visible even with the snap
  // chromatic or off.
  const ScaleMode manualScaleMode =
      previewScaleMode.value_or(selectedScaleMode);
  const int manualScaleRootNote =
      previewScaleRootNote.value_or(selectedScaleRootNote);
  const int estimatedTonicRootNote =
      project != nullptr && project->hasDetectedKey()
          ? project->getDetectedScaleRootNote()
          : -1;
  const int horizontalScrollBarSize =
      showHorizontalScrollBar ? APP_SCROLLBAR_THICKNESS : 0;
  pianoKeysRenderer->draw(g, getHeight(), horizontalScrollBarSize,
                          manualScaleMode, manualScaleRootNote,
                          estimatedTonicRootNote,
                          ScaleUtils::getReferenceOffsetSemitones(
                              pitchReferenceHz));
}

juce::Rectangle<float>
PianoRollComponent::getFormantHandleBounds(const Note &note) const
{
  // V3 (0.3.7): the handle is a very low strip in front of the note, not a
  // fraction of the body. Its centre is the grab point and sits at the real
  // formant row: 0 st = body centre, each semitone = one piano-roll row.
  // Paint, hover cursor and drag start all use this same rectangle.
  constexpr float kHandleHeight = 16.0f;
  const float bodyTop = midiToY(
      pianoRollPitch::visibleNoteMidi(project, note, bypassView));
  const float centreY = bodyTop + pixelsPerSemitone * 0.5f;
  const float x = static_cast<float>(
      framesToSeconds(note.getStartFrame()) * pixelsPerSecond);
  const float w = static_cast<float>(
      framesToSeconds(note.getEndFrame() - note.getStartFrame()) *
      pixelsPerSecond);
  const float y = centreY - note.getFormantShift() * pixelsPerSemitone -
                  kHandleHeight * 0.5f;
  return {x, y, juce::jmax(4.0f, w), kHandleHeight};
}

void PianoRollComponent::drawFormantBoxes(juce::Graphics &g)
{
  // V3 (0.3.7): the strip is drawn in front of the note with a visible fill;
  // the centre grip marks the exact point the mouse grabs.
  if (project == nullptr)
    return;

  for (const auto &note : project->getNotes())
  {
    if (note.isRest() || note.isDeleted())
      continue;
    const auto box = getFormantHandleBounds(note);
    const bool selected = note.isSelected();
    const auto fill = APP_COLOR_PRIMARY.withAlpha(selected ? 0.55f : 0.28f);
    const auto edge = APP_COLOR_PRIMARY.withAlpha(selected ? 0.95f : 0.60f);
    g.setColour(fill);
    g.fillRoundedRectangle(box, 2.0f);
    g.setColour(edge);
    g.drawRoundedRectangle(box.reduced(0.5f), 2.0f, selected ? 1.4f : 1.0f);
    // Centre grip: a short vertical mark at the grab point.
    g.drawLine(box.getCentreX(), box.getY() + 1.0f, box.getCentreX(),
               box.getBottom() - 1.0f, selected ? 1.4f : 1.0f);
  }
}

void PianoRollComponent::drawFadeEnvelopes(juce::Graphics &g)
{
  if (project == nullptr)
    return;

  for (auto &note : project->getNotes())
  {
    if (note.isRest() || note.isDeleted())
      continue;

    const bool live = isFadeGestureActive() && fadeGestureNote == &note;
    const bool liveIn =
        live && (fadeGesture == FadeGesture::In ||
                 fadeGesture == FadeGesture::NodeIn);
    const bool liveOut =
        live && (fadeGesture == FadeGesture::Out ||
                 fadeGesture == FadeGesture::NodeOut);
    const int inFrames =
        liveIn ? fadeGesturePreviewFrames : note.getFadeInFrames();
    const int outFrames =
        liveOut ? fadeGesturePreviewFrames : note.getFadeOutFrames();
    const float inCurve =
        liveIn ? fadeGesturePreviewCurve : note.getFadeInCurve();
    const float outCurve =
        liveOut ? fadeGesturePreviewCurve : note.getFadeOutCurve();
    if (inFrames <= 0 && outFrames <= 0)
      continue;

    const auto body = noteBodyBoundsWorld(note);
    if (body.getWidth() <= 1.0f || body.getHeight() <= 1.0f)
      continue;
    const float top = body.getY() + 1.5f;
    const float bottom = body.getBottom() - 1.5f;
    if (bottom <= top)
      continue;

    const auto drawEdge = [&](bool fadeIn, int frames, float curve) {
      if (frames <= 0)
        return;
      const float width = juce::jlimit(
          1.0f, body.getWidth(),
          framesToSeconds(frames) * pixelsPerSecond);
      const float x0 = fadeIn ? body.getX() : body.getRight() - width;
      const float x1 = fadeIn ? body.getX() + width : body.getRight();

      juce::Path envelope;
      constexpr int steps = 48;
      for (int i = 0; i <= steps; ++i)
      {
        const float u = static_cast<float>(i) / static_cast<float>(steps);
        const float t = fadeIn ? u : 1.0f - u;
        const float gain = NoteFadeEnvelope::curveGain(t, curve);
        const float x = x0 + (x1 - x0) * u;
        const float y = bottom - gain * (bottom - top);
        if (i == 0)
          envelope.startNewSubPath(x, y);
        else
          envelope.lineTo(x, y);
      }

      // Dark halo first so the envelope reads over the bright body.
      g.setColour(juce::Colours::black.withAlpha(0.75f));
      g.strokePath(envelope, juce::PathStrokeType(3.2f,
                                                  juce::PathStrokeType::curved,
                                                  juce::PathStrokeType::rounded));
      g.setColour(juce::Colours::white.withAlpha(0.95f));
      g.strokePath(envelope, juce::PathStrokeType(1.5f,
                                                  juce::PathStrokeType::curved,
                                                  juce::PathStrokeType::rounded));

      // Line at the inner end (where the fade reaches unity).
      const float innerX = fadeIn ? x1 : x0;
      g.setColour(juce::Colours::white.withAlpha(0.55f));
      g.drawLine(innerX, top, innerX, bottom, 1.0f);

      // Grip at the outer border (the gesture start).
      const float gripX = fadeIn ? x0 : x1;
      g.setColour(juce::Colours::black.withAlpha(0.80f));
      g.fillEllipse(gripX - 4.0f, bottom - 4.0f, 8.0f, 8.0f);
      g.setColour(juce::Colours::white);
      g.fillEllipse(gripX - 2.2f, bottom - 2.2f, 4.4f, 4.4f);
    };

    drawEdge(true, inFrames, inCurve);
    drawEdge(false, outFrames, outCurve);

    // 0.3.12: one visible node at the midpoint of every existing fade. The
    // diamond distinguishes it from the round grip at the note border; the
    // hit rectangle used by the gesture is larger than this drawing.
    const auto drawNode = [&](bool fadeIn, int frames, float curve) {
      if (frames <= 0)
        return;
      const auto box = getFadeNodeBoundsFor(note, fadeIn, frames, curve);
      if (box.getWidth() <= 0.0f || box.getHeight() <= 0.0f)
        return;
      juce::Path diamond;
      diamond.startNewSubPath(box.getCentreX(), box.getY());
      diamond.lineTo(box.getRight(), box.getCentreY());
      diamond.lineTo(box.getCentreX(), box.getBottom());
      diamond.lineTo(box.getX(), box.getCentreY());
      diamond.closeSubPath();
      g.setColour(juce::Colours::black.withAlpha(0.85f));
      g.fillPath(diamond);
      g.setColour(juce::Colours::white.withAlpha(note.isSelected() ? 1.0f
                                                                  : 0.9f));
      g.strokePath(diamond, juce::PathStrokeType(1.4f,
                                                 juce::PathStrokeType::curved,
                                                 juce::PathStrokeType::rounded));
    };
    drawNode(true, inFrames, inCurve);
    drawNode(false, outFrames, outCurve);

    if (live && body.getHeight() >= 10.0f)
    {
      const int frames = liveIn ? inFrames : outFrames;
      const float curve = liveIn ? inCurve : outCurve;
      juce::String text =
          TR(liveIn ? "tool.fade_in" : "tool.fade_out") + ": " +
          juce::String(juce::roundToInt(
              framesToSeconds(frames) * 1000.0f)) +
          " ms";
      if (std::abs(curve) > 0.005f)
        text += "  " + juce::String(curve, 2);
      g.setFont(juce::FontOptions(10.5f));
      const int textWidth = 118;
      const float textX = liveIn ? body.getX() : body.getRight() - textWidth;
      const juce::Rectangle<float> label(textX, body.getY() - 16.0f,
                                         static_cast<float>(textWidth), 13.0f);
      g.setColour(juce::Colours::black.withAlpha(0.72f));
      g.fillRoundedRectangle(label, 2.0f);
      g.setColour(juce::Colours::white);
      g.drawText(text, label.reduced(3.0f, 0.0f),
                 juce::Justification::centredLeft, true);
    }
  }
}

void PianoRollComponent::drawSelectionRect(juce::Graphics &g)
{  if (!boxSelector || !boxSelector->isSelecting())
    return;

  auto rect = boxSelector->getSelectionRect();

  // Draw semi-transparent fill
  g.setColour(juce::Colours::white.withAlpha(0.05f));
  g.fillRect(rect);

  // Draw border
  g.setColour(juce::Colours::white.withAlpha(0.25f));
  g.drawRect(rect, 1.0f);
}
