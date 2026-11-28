#include "GridRenderer.h"
#include "PianoRollViewHelpers.h"
#include "TempoGridView.h"
#include "../../Utils/Core/Constants.h"
#include "../../Utils/UI/Theme.h"

void GridRenderer::draw(juce::Graphics &g, const Params &params)
{
  if (!coordMapper)
    return;

  const float pixelsPerSecond = coordMapper->getPixelsPerSecond();
  const float pixelsPerSemitone = coordMapper->getPixelsPerSemitone();
  const double scrollX = coordMapper->getScrollX();
  const double scrollY = coordMapper->getScrollY();

  float duration = static_cast<float>(params.timelineDuration);
  if (duration <= 0.0f)
    duration = project ? project->getAudioData().getDuration()
                       : DEFAULT_EMPTY_PROJECT_DURATION_SECONDS;
  if (duration <= 0.0f)
    duration = DEFAULT_EMPTY_PROJECT_DURATION_SECONDS;
  // The timeline may start before project time zero (Track mode).
  const float startX = static_cast<float>(
      std::min(0.0, coordMapper->getViewStartSeconds()) * pixelsPerSecond);
  const float width =
      std::max(duration * pixelsPerSecond, static_cast<float>(params.componentWidth));
  const float height = (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;

  // Only draw the visible area to avoid spending time on off-screen rows/columns.
  const float visibleStartX =
      juce::jlimit(startX, width, static_cast<float>(scrollX));
  const float visibleEndX = juce::jlimit(
      startX, width,
      visibleStartX + static_cast<float>(params.visibleContentWidth) + 2.0f);
  const float visibleTopY = juce::jlimit(0.0f, height, static_cast<float>(scrollY));
  const float visibleBottomY = juce::jlimit(
      0.0f, height,
      visibleTopY + static_cast<float>(params.visibleContentHeight) + pixelsPerSemitone);

  if (visibleEndX <= visibleStartX || visibleBottomY <= visibleTopY)
    return;

  const int visibleTopMidi = juce::jlimit(
      MIN_MIDI_NOTE, MAX_MIDI_NOTE,
      static_cast<int>(std::ceil(coordMapper->yToMidi(visibleTopY))));
  const int visibleBottomMidi = juce::jlimit(
      MIN_MIDI_NOTE, MAX_MIDI_NOTE,
      static_cast<int>(std::floor(coordMapper->yToMidi(visibleBottomY))));
  const int startMidi = juce::jlimit(MIN_MIDI_NOTE, MAX_MIDI_NOTE,
                                     visibleBottomMidi - 1);
  const int endMidi = juce::jlimit(MIN_MIDI_NOTE, MAX_MIDI_NOTE,
                                   visibleTopMidi + 1);

  const bool showScaleOverlay =
      params.scaleMode != ScaleMode::None && params.scaleMode != ScaleMode::Chromatic &&
      params.scaleRootNote >= 0;
  const auto whiteKeyRowColour = APP_COLOR_CANVAS_ROW_WHITE;
  const auto blackKeyRowColour = APP_COLOR_CANVAS_ROW_BLACK;

  if (params.drawRowBackgrounds)
  {
    for (int midi = startMidi; midi <= endMidi; ++midi)
    {
      const int noteInOctave = (midi % 12 + 12) % 12;
      g.setColour(pianoRollView::isBlackKey(noteInOctave) ? blackKeyRowColour
                                                          : whiteKeyRowColour);
      const float y = coordMapper->midiToY(
          static_cast<float>(midi) + params.pitchAxisOffsetSemitones);
      g.fillRect(visibleStartX, y, visibleEndX - visibleStartX,
                 pixelsPerSemitone);
    }
  }

  if (params.drawRowBackgrounds && showScaleOverlay)
  {
    const auto inScaleRowColour = whiteKeyRowColour;
    const auto outOfScaleRowColour = blackKeyRowColour;

    for (int midi = startMidi; midi <= endMidi; ++midi)
    {
      const int noteInOctave = (midi % 12 + 12) % 12;
      const auto toneState = pianoRollView::getScaleToneState(
          params.scaleMode, noteInOctave, params.scaleRootNote);
      g.setColour(toneState == pianoRollView::ScaleToneState::OutOfScale
                      ? outOfScaleRowColour
                      : inScaleRowColour);
      const float y = coordMapper->midiToY(
          static_cast<float>(midi) + params.pitchAxisOffsetSemitones);
      g.fillRect(visibleStartX, y, visibleEndX - visibleStartX, pixelsPerSemitone);
    }
  }

  if (!params.drawGridLines)
    return;

  // Horizontal pitch lines.
  for (int midi = startMidi; midi <= endMidi; ++midi)
  {
    const float y = coordMapper->midiToY(
        static_cast<float>(midi) + params.pitchAxisOffsetSemitones);
    const int noteInOctave = (midi % 12 + 12) % 12;

    if (!showScaleOverlay)
    {
      g.setColour(noteInOctave == 0 ? APP_COLOR_GRID_BAR : APP_COLOR_GRID);
    }
    else if (pianoRollView::getScaleToneState(params.scaleMode, noteInOctave,
                                              params.scaleRootNote) ==
             pianoRollView::ScaleToneState::Root)
    {
      g.setColour(APP_COLOR_GRID_BAR);
    }
    else if (pianoRollView::getScaleToneState(params.scaleMode, noteInOctave,
                                              params.scaleRootNote) ==
             pianoRollView::ScaleToneState::InScale)
    {
      g.setColour(APP_COLOR_GRID);
    }
    else
    {
      g.setColour(APP_COLOR_GRID.darker(0.25f));
    }

    g.drawHorizontalLine(static_cast<int>(y), visibleStartX, visibleEndX);
  }

  if (params.timelineDisplayMode == TimelineDisplayMode::Beats)
  {
    const bool hasMap = params.tempoMap != nullptr && params.tempoMap->isValid() &&
                        params.gridQuarterNotes > 0.0;
    if (hasMap)
    {
      // The host map decides where bars and beats are: project -> host ->
      // quarters to iterate, then quarter -> host -> project -> x.
      const double offset = coordMapper->getTimelineDisplayOffset();
      const double hostStart =
          coordMapper->projectToTimeline(visibleStartX / pixelsPerSecond);
      const double hostEnd =
          coordMapper->projectToTimeline(visibleEndX / pixelsPerSecond);
      constexpr double kMinLineSpacingPx = 4.0;
      const TempoGridPlan plan =
          planTempoGrid(*params.tempoMap, hostStart, hostEnd,
                        params.gridQuarterNotes, pixelsPerSecond,
                        kMinLineSpacingPx);
      for (const auto &line : tempoGridLines(*params.tempoMap, hostStart,
                                             hostEnd, params.gridQuarterNotes,
                                             plan))
      {
        const float x = static_cast<float>((line.hostSeconds - offset) *
                                           pixelsPerSecond);
        if (x < visibleStartX - 1.0f || x > visibleEndX + 1.0f)
          continue;

        switch (line.kind)
        {
        case HostTempoMap::GridLineKind::Bar:
          g.setColour(APP_COLOR_GRID_BAR);
          g.fillRect(x - 0.5f, visibleTopY, 2.0f, visibleBottomY - visibleTopY);
          break;
        case HostTempoMap::GridLineKind::Beat:
          g.setColour(APP_COLOR_GRID);
          g.drawVerticalLine(static_cast<int>(x), visibleTopY, visibleBottomY);
          break;
        case HostTempoMap::GridLineKind::Subdivision:
          g.setColour(APP_COLOR_GRID.darker(0.10f));
          g.drawVerticalLine(static_cast<int>(x), visibleTopY, visibleBottomY);
          break;
        }
      }
    }
    else if (params.gridSeconds > 1.0e-6 && params.beatSeconds > 1.0e-6 &&
        params.barSeconds > 1.0e-6)
    {
      // Grid lines sit on HOST beats, like the ruler above them; the canvas
      // is in project time, so each host position is mapped back through the
      // display offset.
      const double visibleStartTime =
          coordMapper->projectToTimeline(visibleStartX / pixelsPerSecond);
      const double visibleEndTime =
          coordMapper->projectToTimeline(visibleEndX / pixelsPerSecond);
      // Zoomed far out the grid would melt into a grey wash: fall back to
      // beats, then bars, then every 2nd/4th/... bar.
      constexpr double kMinLineSpacingPx = 4.0;
      double step = params.gridSeconds;
      if (step * pixelsPerSecond < kMinLineSpacingPx)
        step = params.beatSeconds;
      if (step * pixelsPerSecond < kMinLineSpacingPx)
        step = params.barSeconds;
      while (step * pixelsPerSecond < kMinLineSpacingPx)
        step *= 2.0;
      const int firstGrid = std::max(
          0, static_cast<int>(std::floor(visibleStartTime / step)) - 1);

      for (int i = firstGrid;; ++i)
      {
        const double time = static_cast<double>(i) * step;
        if (time > visibleEndTime + step)
          break;

        const float x = static_cast<float>(
            coordMapper->timelineToProject(time) * pixelsPerSecond);
        if (x < visibleStartX - 1.0f || x > visibleEndX + 1.0f)
          continue;

        const bool isBarLine = pianoRollView::isMultipleOf(time, params.barSeconds);
        if (isBarLine)
        {
          g.setColour(APP_COLOR_GRID_BAR);
        }
        else if (pianoRollView::isMultipleOf(time, params.beatSeconds))
        {
          g.setColour(APP_COLOR_GRID);
        }
        else
        {
          g.setColour(APP_COLOR_GRID.darker(0.10f));
        }
        if (isBarLine)
          g.fillRect(x - 0.5f, visibleTopY, 2.0f,
                     visibleBottomY - visibleTopY);
        else
          g.drawVerticalLine(static_cast<int>(x), visibleTopY, visibleBottomY);
      }
    }
  }
  else
  {
    float secondsPerTick;
    if (pixelsPerSecond >= 200.0f)
      secondsPerTick = 0.5f;
    else if (pixelsPerSecond >= 100.0f)
      secondsPerTick = 1.0f;
    else if (pixelsPerSecond >= 50.0f)
      secondsPerTick = 2.0f;
    else if (pixelsPerSecond >= 25.0f)
      secondsPerTick = 5.0f;
    else if (pixelsPerSecond >= 10.0f)
      secondsPerTick = 10.0f;
    else if (pixelsPerSecond >= 4.0f)
      secondsPerTick = 30.0f;
    else
      secondsPerTick = 60.0f;

    const float secondsPerLine = secondsPerTick * 2.0f;
    const float pixelsPerLine = secondsPerLine * pixelsPerSecond;
    if (pixelsPerLine > 1.0e-4f)
    {
      g.setColour(APP_COLOR_GRID);
      const double startTime =
          coordMapper->projectToTimeline(visibleStartX / pixelsPerSecond);
      const double endTime =
          coordMapper->projectToTimeline(visibleEndX / pixelsPerSecond);
      const double firstTime = std::floor(startTime / secondsPerLine) * secondsPerLine;
      for (double time = firstTime; time <= endTime; time += secondsPerLine) {
        const float x = coordMapper->timeToX(coordMapper->timelineToProject(time));
        if (x >= visibleStartX)
          g.drawVerticalLine(static_cast<int>(x), visibleTopY, visibleBottomY);
      }
    }
  }
}
