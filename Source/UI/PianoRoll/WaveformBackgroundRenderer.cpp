#include "WaveformBackgroundRenderer.h"
#include "VisualWaveformEnvelope.h"
#include "PitchToolController.h"
#include "../../Utils/Core/Constants.h"
#include "../../Utils/UI/Theme.h"

#include <cmath>
#include <limits>

void WaveformBackgroundRenderer::beginLiveWaveform(
    double sampleRate, double timelineOffsetSeconds)
{
  liveWaveform.setSize(0, 0);
  liveNumSamples = 0;
  liveSampleRate = sampleRate;
  liveTimelineOffsetSeconds = std::max(0.0, timelineOffsetSeconds);
  invalidateCache();
}

void WaveformBackgroundRenderer::appendLiveWaveform(
    const juce::AudioBuffer<float> &buffer)
{
  if (buffer.getNumSamples() <= 0 || liveSampleRate <= 0.0)
    return;

  const int required = liveNumSamples + buffer.getNumSamples();
  const int capacity = liveWaveform.getNumSamples();
  if (capacity < required) {
    const int newCapacity = std::max(required, std::max(32768, capacity * 2));
    liveWaveform.setSize(buffer.getNumChannels(), newCapacity, true, true,
                         false);
  }

  const int channels = std::min(liveWaveform.getNumChannels(),
                                buffer.getNumChannels());
  for (int ch = 0; ch < channels; ++ch)
    liveWaveform.copyFrom(ch, liveNumSamples, buffer, ch, 0,
                          buffer.getNumSamples());
  liveNumSamples = required;
  invalidateCache();
}

void WaveformBackgroundRenderer::timerCallback()
{
  stopTimer();
  zoomSettled = true;
  if (onRepaintRequested)
    onRepaintRequested();
}

void WaveformBackgroundRenderer::draw(juce::Graphics &g,
                                      const juce::Rectangle<int> &visibleArea)
{
  if (!coordMapper)
    return;

  const bool drawingLive = liveNumSamples > 0 && liveSampleRate > 0.0;
  const auto *projectAudio = project ? &project->getAudioData() : nullptr;
  const bool drawingProject =
      projectAudio && projectAudio->waveform.getNumSamples() > 0 &&
      projectAudio->sampleRate > 0;
  bool drawingPreviews = false;
  if (regionPreviews)
    for (const auto &region : *regionPreviews)
      if (!region.active && region.waveformSamples &&
          !region.waveformSamples->empty() && region.waveformSampleRate > 0.0)
        drawingPreviews = true;
  if (!drawingLive && !drawingProject && !drawingPreviews)
    return;

  const int viewWidth = visibleArea.getWidth();
  const int viewHeight = visibleArea.getHeight();
  if (viewWidth <= 0 || viewHeight <= 0)
    return;

  // PianoRollComponent places scrolled content at an integer origin
  // (static_cast<int>(scrollX)); use the same here so the waveform stays
  // aligned with the grid and notes.
  const int viewLeft = static_cast<int>(coordMapper->getScrollX());
  const int viewRight = viewLeft + viewWidth;
  const float pixelsPerSecond = coordMapper->getPixelsPerSecond();

  const bool amplitudePreview = pitchToolController && pitchToolController->isDragging() &&
      pitchToolController->getActiveHandleType() == PitchToolHandles::HandleType::Amplitude;

  const bool cacheUsable = waveformCache.isValid() && !cacheDirty &&
                           cachedAmplitudePreview == amplitudePreview &&
                           cachedHeight == viewHeight;
  const int cachedImageWidth = waveformCache.getWidth();

  // Fast path: same zoom and the viewport is inside the cached strip. Scrolling
  // only changes which slice of the strip is blitted.
  if (cacheUsable &&
      std::abs(cachedPixelsPerSecond - pixelsPerSecond) < 0.01f &&
      viewLeft >= cachedStripStartX &&
      viewRight <= cachedStripStartX + cachedImageWidth)
  {
    g.drawImageAt(waveformCache,
                  visibleArea.getX() + cachedStripStartX - viewLeft,
                  visibleArea.getY());
    return;
  }

  // Zoom in progress: stretch the stale strip to the new zoom instead of
  // rebuilding the envelope for every wheel event, then rebuild once the zoom
  // has stopped changing (timerCallback).
  if (cacheUsable && !zoomSettled && cachedPixelsPerSecond > 0.0f)
  {
    const double scale =
        static_cast<double>(pixelsPerSecond) / cachedPixelsPerSecond;
    const int stretchedStart =
        juce::roundToInt(static_cast<double>(cachedStripStartX) * scale);
    const int stretchedWidth =
        juce::jmax(1, juce::roundToInt(static_cast<double>(cachedImageWidth) * scale));
    if (scale >= 0.25 && scale <= 4.0 && viewLeft >= stretchedStart &&
        viewRight <= stretchedStart + stretchedWidth)
    {
      g.drawImage(waveformCache,
                  visibleArea.getX() + stretchedStart - viewLeft,
                  visibleArea.getY(), stretchedWidth, viewHeight, 0, 0,
                  cachedImageWidth, waveformCache.getHeight());
      startTimer(zoomSettleMs);
      return;
    }
  }

  // Rebuild. When the content itself changed (live recording, amplitude drag,
  // new project) keep the strip viewport-sized so per-frame rebuilds cost what
  // they used to; otherwise add half a viewport of margin on each side so the
  // next scrolls and zoom-outs are pure blits.
  int stripWidth = viewWidth;
  if (!cacheDirty)
    stripWidth = juce::jmax(viewWidth, juce::jmin(viewWidth * 2, 8192));
  const int stripStart = viewLeft - (stripWidth - viewWidth) / 2;

  waveformCache = juce::Image(juce::Image::ARGB, stripWidth, viewHeight, true);
  juce::Graphics cacheGraphics(waveformCache);

  const float visibleHeight = static_cast<float>(visibleArea.getHeight());
  const float centerY = visibleHeight * 0.5f;
  const float waveformHeight = visibleHeight * bandHeightRatio;

  // The strip is built in world pixels: pixel 0 of the image is world x =
  // stripStart, so the lambda below treats stripStart as its "scrollX".
  const int visibleWidth = stripWidth;
  const double scrollX = static_cast<double>(stripStart);

  auto drawWaveform = [&](const float *samples, int numSamples,
                          double sampleRate, double timelineOffset,
                          bool previewGain,
                          double clipStartSeconds =
                              std::numeric_limits<double>::lowest(),
                          double clipEndSeconds =
                              std::numeric_limits<double>::max()) {
    if (samples == nullptr || numSamples <= 0 || sampleRate <= 0.0)
      return;

    const double samplesPerPixel = sampleRate / pixelsPerSecond;
    const double offsetPixels = timelineOffset * pixelsPerSecond;
    const double waveformStartX = offsetPixels - scrollX;
    const double waveformEndX =
        offsetPixels + static_cast<double>(numSamples) / samplesPerPixel -
        scrollX;
    // An optional clip (Track mode) narrows the drawn span without moving it.
    const double clipStartX = clipStartSeconds * pixelsPerSecond - scrollX;
    const double clipEndX = clipEndSeconds * pixelsPerSecond - scrollX;
    const int firstPixel = juce::jlimit(
        0, visibleWidth,
        static_cast<int>(std::floor(std::max(waveformStartX, clipStartX))));
    const int lastPixel = juce::jlimit(
        0, visibleWidth,
        static_cast<int>(std::ceil(std::min(waveformEndX, clipEndX))));
    if (lastPixel <= firstPixel)
      return;

    // Map only the portion of the viewport covered by real waveform samples.
    // Clamping the sample range and then drawing it across visibleWidth would
    // stretch a short waveform to the right edge of the viewport.
    const int startSample = juce::jlimit(
        0, numSamples - 1,
        static_cast<int>(std::floor((scrollX + firstPixel - offsetPixels) *
                                    samplesPerPixel)));
    const int endSample = juce::jlimit(
        startSample + 1, numSamples,
        static_cast<int>(std::ceil((scrollX + lastPixel - offsetPixels) *
                                   samplesPerPixel)));
    const int pointCount = lastPixel - firstPixel;

    std::vector<VisualWaveformEnvelope::GainRegion> gainRegions;
    if (previewGain && amplitudePreview && project)
      for (const auto* note : pitchToolController->getAffectedNotes())
      {
        if (!note || note->isRest())
          continue;
        gainRegions.push_back({
            static_cast<int>(framesToSeconds(note->getStartFrame()) * sampleRate),
            static_cast<int>(framesToSeconds(note->getEndFrame()) * sampleRate),
            pitchToolController->getAmplitudePreviewGain(*note)});
      }

    const auto displayEnvelope = VisualWaveformEnvelope::build(
        samples, numSamples, startSample, endSample, pointCount,
        static_cast<float>(pointCount), sampleRate, pixelsPerSecond, true, 1.0f, gainRegions);

    juce::Path waveformPath;
    waveformPath.startNewSubPath(static_cast<float>(firstPixel), centerY);

    // Top half
    for (int px = 0; px < pointCount; ++px)
    {
      const float y =
          centerY -
          displayEnvelope[static_cast<size_t>(px)] * waveformHeight * 0.5f;
      waveformPath.lineTo(static_cast<float>(firstPixel + px), y);
    }

    // Bottom half (reverse)
    for (int px = pointCount - 1; px >= 0; --px)
    {
      const float y =
          centerY +
          displayEnvelope[static_cast<size_t>(px)] * waveformHeight * 0.5f;
      waveformPath.lineTo(static_cast<float>(firstPixel + px), y);
    }

    waveformPath.closeSubPath();

    cacheGraphics.setColour(juce::Colours::white.withAlpha(waveformAlpha));
    cacheGraphics.fillPath(waveformPath);
  };

  // Inactive regions of the track: same envelope, same colour.
  if (drawingPreviews)
    for (const auto &region : *regionPreviews)
      if (!region.active && region.waveformSamples)
        drawWaveform(region.waveformSamples->data(),
                     static_cast<int>(region.waveformSamples->size()),
                     region.waveformSampleRate,
                     // Previews are in host time; the canvas in project time.
                     coordMapper->timelineToProject(region.waveformStartSeconds),
                     false);

  // Keep completed captures visible while a new region is being recorded.
  if (drawingProject && projectAudio->waveform.getNumChannels() > 0)
    drawWaveform(projectAudio->waveform.getReadPointer(0),
                 projectAudio->waveform.getNumSamples(),
                 projectAudio->sampleRate, 0.0, true,
                 projectDrawRange ? projectDrawRange->first
                                  : std::numeric_limits<double>::lowest(),
                 projectDrawRange ? projectDrawRange->second
                                  : std::numeric_limits<double>::max());
  if (drawingLive && liveWaveform.getNumChannels() > 0)
    drawWaveform(liveWaveform.getReadPointer(0), liveNumSamples,
                 liveSampleRate, liveTimelineOffsetSeconds, false);

  cachedAmplitudePreview = amplitudePreview;
  cachedStripStartX = stripStart;
  cachedPixelsPerSecond = pixelsPerSecond;
  cachedHeight = viewHeight;
  cacheDirty = false;
  zoomSettled = false;
  stopTimer();

  g.drawImageAt(waveformCache, visibleArea.getX() + stripStart - viewLeft,
                visibleArea.getY());
}

float WaveformBackgroundRenderer::envelopeAt(double projectSeconds) const
{
  if (!coordMapper)
    return 0.0f;
  const float pixelsPerSecond = coordMapper->getPixelsPerSecond();

  const auto levelOf = [&](const float *samples, int numSamples,
                           double sampleRate, double offsetSeconds,
                           double clipStart, double clipEnd)
  {
    if (samples == nullptr || numSamples <= 0 || sampleRate <= 0.0 ||
        projectSeconds < clipStart || projectSeconds > clipEnd)
      return 0.0f;
    const double local = projectSeconds - offsetSeconds;
    if (local < 0.0 || local * sampleRate >= numSamples)
      return 0.0f;
    // Build the envelope the way draw() does - one point per display pixel
    // over a neighbourhood wide enough for its spike rejection and
    // attack/release smoothing to settle - and read the point under the
    // pointer. A single-point build skips both and misreads note edges.
    constexpr int contextPixels = 48;
    const double samplesPerPixel = sampleRate / pixelsPerSecond;
    const double centre = local * sampleRate;
    const int start = std::max(
        0, static_cast<int>(std::floor(centre - contextPixels * samplesPerPixel)));
    const int end = std::min(
        numSamples, static_cast<int>(std::ceil(centre + contextPixels * samplesPerPixel)));
    if (end - start < 2)
      return 0.0f;
    const double spanPixels = (end - start) / samplesPerPixel;
    const int pointCount = std::max(2, static_cast<int>(std::round(spanPixels)) + 1);
    const auto levels = VisualWaveformEnvelope::build(
        samples, numSamples, start, end, pointCount,
        static_cast<float>(spanPixels), sampleRate, pixelsPerSecond, true, 1.0f);
    const int index = juce::jlimit(
        0, pointCount - 1,
        static_cast<int>(std::round((centre - start) / (end - start) * (pointCount - 1))));
    return levels.empty() ? 0.0f : levels[static_cast<size_t>(index)];
  };

  constexpr double lowest = std::numeric_limits<double>::lowest();
  constexpr double highest = std::numeric_limits<double>::max();
  float level = 0.0f;
  if (project && project->getAudioData().waveform.getNumSamples() > 0)
  {
    const auto &audio = project->getAudioData();
    level = std::max(level, levelOf(audio.waveform.getReadPointer(0),
                                    audio.waveform.getNumSamples(),
                                    audio.sampleRate, 0.0,
                                    projectDrawRange ? projectDrawRange->first : lowest,
                                    projectDrawRange ? projectDrawRange->second : highest));
  }
  if (regionPreviews)
    for (const auto &region : *regionPreviews)
      if (!region.active && region.waveformSamples)
        level = std::max(level, levelOf(region.waveformSamples->data(),
                                        static_cast<int>(region.waveformSamples->size()),
                                        region.waveformSampleRate,
                                        coordMapper->timelineToProject(region.waveformStartSeconds),
                                        lowest, highest));
  if (liveNumSamples > 0 && liveWaveform.getNumChannels() > 0)
    level = std::max(level, levelOf(liveWaveform.getReadPointer(0), liveNumSamples,
                                    liveSampleRate, liveTimelineOffsetSeconds,
                                    lowest, highest));
  return level;
}
