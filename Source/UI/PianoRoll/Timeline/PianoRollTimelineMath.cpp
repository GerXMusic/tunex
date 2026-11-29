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
  double gridDivisionToQuarterNotes(TimelineGridDivision division)
  {
    switch (division)
    {
    case TimelineGridDivision::Whole:
      return 4.0;
    case TimelineGridDivision::Half:
      return 2.0;
    case TimelineGridDivision::Quarter:
      return 1.0;
    case TimelineGridDivision::Eighth:
      return 0.5;
    case TimelineGridDivision::Sixteenth:
      return 0.25;
    case TimelineGridDivision::ThirtySecond:
      return 0.125;
    }
    return 1.0;
  }

  int normalizeTimelineBeatDenominator(int denominator)
  {
    denominator = juce::jlimit(1, 32, denominator);
    int normalized = 1;
    while (normalized < denominator)
      normalized <<= 1;
    const int lower = normalized >> 1;
    if (lower >= 1 && (denominator - lower) < (normalized - denominator))
      normalized = lower;
    return juce::jlimit(1, 32, normalized);
  }
}


float PianoRollComponent::midiToY(float midiNote) const
{
  return (MAX_MIDI_NOTE - midiNote) * pixelsPerSemitone;
}

float PianoRollComponent::yToMidi(float y) const
{
  return MAX_MIDI_NOTE - y / pixelsPerSemitone;
}

float PianoRollComponent::timeToX(double time) const
{
  return static_cast<float>(time * pixelsPerSecond);
}

double PianoRollComponent::xToTime(float x) const
{
  return x / pixelsPerSecond;
}

double PianoRollComponent::getTimelineQuarterNoteSeconds() const
{
  const double bpm = juce::jlimit(20.0, 300.0, timelineTempoBpm);
  return bpm > 0.0 ? 60.0 / bpm : (60.0 / 120.0);
}

double PianoRollComponent::getTimelineBeatSeconds() const
{
  const int denominator = normalizeTimelineBeatDenominator(timelineBeatDenominator);
  return getTimelineQuarterNoteSeconds() * (4.0 / static_cast<double>(denominator));
}

double PianoRollComponent::getTimelineBarSeconds() const
{
  const int numerator = juce::jmax(1, timelineBeatNumerator);
  return getTimelineBeatSeconds() * static_cast<double>(numerator);
}

double PianoRollComponent::getTimelineGridSeconds() const
{
  const double quarterNotes = gridDivisionToQuarterNotes(timelineGridDivision);
  return getTimelineQuarterNoteSeconds() * quarterNotes;
}

double PianoRollComponent::getTimelineGridQuarterNotes() const
{
  return gridDivisionToQuarterNotes(timelineGridDivision);
}

bool PianoRollComponent::shouldSnapCycleToGrid() const
{
  if (timelineDisplayMode != TimelineDisplayMode::Beats || !timelineSnapCycle)
    return false;

  // R4 (D-317): with a real host map the grid is musical (quarters), so the
  // seconds interval is no longer the reference.
  if (hostTempoMap != nullptr && hostTempoMap->isValid())
    return getTimelineGridQuarterNotes() > 0.0;

  return getTimelineGridSeconds() > 1.0e-6;
}

double PianoRollComponent::snapTimeToTimelineGrid(double timeSeconds) const
{
  if (!shouldSnapCycleToGrid())
    return std::max(getTimelineStart(), timeSeconds);

  // R4 (D-317): project -> host -> quarter -> round -> host -> project, so the
  // snap lands on the lines the ruler draws with a real tempo map.
  if (hostTempoMap != nullptr && hostTempoMap->isValid())
    return std::max(
        getTimelineStart(),
        snapProjectSecondsToHostGrid(*hostTempoMap,
                                     coordMapper->getTimelineDisplayOffset(),
                                     timeSeconds,
                                     getTimelineGridQuarterNotes()));

  const double interval = getTimelineGridSeconds();
  const double snapped =
      coordMapper->snapProjectTimeToTimelineGrid(timeSeconds, interval);
  return std::max(getTimelineStart(), snapped);
}

void PianoRollComponent::setTimelineDisplayOffset(double seconds)
{
  if (!coordMapper ||
      juce::approximatelyEqual(coordMapper->getTimelineDisplayOffset(), seconds))
    return;

  const double previous = coordMapper->getTimelineDisplayOffset();
  coordMapper->setTimelineDisplayOffset(seconds);

  if (trackViewMode)
  {
    // The canvas is in the active modification's time, so a new offset (a
    // different region became active, or it moved) shifts where the host
    // timeline sits on it. Move the scroll with it so the track itself stays
    // still on screen.
    scrollX -= (seconds - previous) * pixelsPerSecond;
    coordMapper->setViewStartSeconds(getTimelineStart());
    coordMapper->setScrollX(scrollX);
    updateScrollBars();
  }

  // Region previews and the Track-mode clip are placed through the offset.
  waveformBackgroundRenderer->setProjectDrawRange(getTrackModeActiveSpan());
  invalidateWaveformCache();
  updatePreviewButtonBounds();
  repaint();
}

double PianoRollComponent::getHostScrollSeconds() const
{
  return projectToTimeline(scrollX / std::max(1.0e-6, (double)pixelsPerSecond));
}

double PianoRollComponent::projectToTimeline(double projectSeconds) const
{
  return coordMapper ? coordMapper->projectToTimeline(projectSeconds)
                     : projectSeconds;
}

double PianoRollComponent::timelineToProject(double timelineSeconds) const
{
  return coordMapper ? coordMapper->timelineToProject(timelineSeconds)
                     : timelineSeconds;
}

double PianoRollComponent::getTimelineStart() const
{
  // Clip mode: the canvas starts at the modification's own time zero.
  // Track mode: it starts at the host's time zero, which in the active
  // modification's time can be negative (a region placed later in the song
  // than its offset in the take) or positive.
  return trackViewMode ? timelineToProject(0.0) : 0.0;
}

double PianoRollComponent::getTimelineDuration() const
{
  if (trackViewMode)
  {
    // The track's extent: every region on it plus the active region. The
    // rest of the active take is hidden in Track mode, so it does not extend
    // the timeline.
    double end = std::max(liveTimelineEndSeconds, hostTimelineEndSeconds);
    if (regionPreviewsEndSeconds > 0.0)
      end = std::max(end, timelineToProject(regionPreviewsEndSeconds));
    if (const auto span = getTrackModeActiveSpan())
      end = std::max(end, span->second);
    else if (project != nullptr)
      end = std::max(end, static_cast<double>(
                              project->getAudioData().getDuration()));
    end += getTimelineBarSeconds();
    return std::max(end, getTimelineStart() + getTimelineBarSeconds());
  }

  const double projectDuration =
      project ? static_cast<double>(project->getAudioData().getDuration()) : 0.0;
  double timelineDuration =
      std::max({projectDuration, liveTimelineEndSeconds, hostTimelineEndSeconds});

  // ARA region projects contain a playback range; give the editor one full bar
  // of writable-looking canvas after the real project end without extending
  // the underlying audio or playback range.
  if (project != nullptr &&
      !project->getAudioData().playbackRegionRanges.empty())
    timelineDuration += getTimelineBarSeconds();

  return timelineDuration;
}

double PianoRollComponent::getTimelineLength() const
{
  return std::max(0.0, getTimelineDuration() - getTimelineStart());
}

double PianoRollComponent::clampScrollX(double x) const
{
  const double minScrollX = getTimelineStart() * pixelsPerSecond;
  const double maxScrollX =
      std::max(minScrollX, getTimelineDuration() * pixelsPerSecond -
                               static_cast<double>(getVisibleContentWidth()));
  return juce::jlimit(minScrollX, maxScrollX, x);
}

std::optional<std::pair<double, double>>
PianoRollComponent::getTrackModeActiveSpan() const
{
  if (!trackViewMode || project == nullptr)
    return std::nullopt;
  // N10 (D-350): the active item's window comes from frameForRegion - the same
  // rule the inactive and pinned items are drawn with - on the same preview
  // list, not from a second source.
  if (const auto *active = findActiveRegionPreview();
      active != nullptr && active->project == project)
  {
    const auto frame = frameForRegion(*active);
    if (frame.windowEndSeconds > frame.windowStartSeconds)
      return std::make_pair(frame.windowStartSeconds, frame.windowEndSeconds);
  }
  const auto &ranges = project->getAudioData().playbackRegionRanges;
  if (ranges.empty() || ranges.front().second <= ranges.front().first)
    return std::nullopt;
  return ranges.front();
}
