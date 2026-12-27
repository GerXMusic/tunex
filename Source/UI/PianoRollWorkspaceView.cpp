#include "PianoRollWorkspaceView.h"
#include "PianoRoll/ZoomSyncPolicy.h"
#include "../Utils/UI/Theme.h"
#include "../Utils/Core/Constants.h"
#include "../Utils/Core/Localization.h"
#include "BinaryData.h"
#include "../Domain/PitchCurveProcessor.h"
#include "../Domain/ScaleUtils.h"
#include "../Domain/NotePitch.h"
#include "../Domain/PitchMacroScope.h"
#include "../Undo/UndoActions.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

void PianoRollWorkspaceView::FloatingZoomSliderLookAndFeel::drawLinearSlider(
    juce::Graphics &g,
    int x,
    int y,
    int width,
    int height,
    float sliderPos,
    float minSliderPos,
    float maxSliderPos,
    const juce::Slider::SliderStyle style,
    juce::Slider &slider)
{
  juce::ignoreUnused(minSliderPos, maxSliderPos, slider);

  const auto bounds = juce::Rectangle<float>(static_cast<float>(x),
                                             static_cast<float>(y),
                                             static_cast<float>(width),
                                             static_cast<float>(height));
  const auto thumbRadius = 4.5f;
  const auto trackHeight = 2.0f;

  if (style == juce::Slider::LinearVertical)
  {
    const auto track = juce::Rectangle<float>(
        bounds.getCentreX() - trackHeight * 0.5f,
        bounds.getY(),
        trackHeight,
        juce::jmax(0.0f, bounds.getHeight()));

    g.setColour(APP_COLOR_BORDER_HIGHLIGHT);
    g.fillRoundedRectangle(track, trackHeight * 0.5f);

    const auto clampedSliderPos = juce::jlimit(track.getY() + thumbRadius,
                                               track.getBottom() - thumbRadius,
                                               sliderPos);
    g.setColour(APP_COLOR_PRIMARY);
    g.fillEllipse(bounds.getCentreX() - thumbRadius,
                  clampedSliderPos - thumbRadius,
                  thumbRadius * 2.0f,
                  thumbRadius * 2.0f);
    return;
  }

  const auto track = juce::Rectangle<float>(bounds.getX(),
                                           bounds.getCentreY() - trackHeight * 0.5f,
                                           juce::jmax(0.0f, bounds.getWidth()),
                                           trackHeight);

  g.setColour(APP_COLOR_BORDER_HIGHLIGHT);
  g.fillRoundedRectangle(track, trackHeight * 0.5f);

  const auto clampedSliderPos = juce::jlimit(track.getX() + thumbRadius,
                                             track.getRight() - thumbRadius,
                                             sliderPos);
  g.setColour(APP_COLOR_PRIMARY);
  g.fillEllipse(clampedSliderPos - thumbRadius,
                bounds.getCentreY() - thumbRadius,
                thumbRadius * 2.0f,
                thumbRadius * 2.0f);
}

void PianoRollWorkspaceView::FloatingControlBackground::paint(juce::Graphics &g)
{
  g.setColour(APP_COLOR_SURFACE_RAISED.withAlpha(0.94f));
  g.fillRoundedRectangle(getLocalBounds().toFloat(), 5.0f);
  g.setColour(APP_COLOR_BORDER_SUBTLE);
  g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 5.0f, 1.0f);
}

void PianoRollWorkspaceView::refreshTheme()
{
  overviewCard.setBackgroundColour(APP_COLOR_SURFACE);
  overviewCard.setBorderColour(APP_COLOR_BORDER);
  pianoCard.setBorderColour(APP_COLOR_BORDER_SUBTLE.withAlpha(0.35f));
  overviewPanel.invalidateThumbnailCache();
  for (auto *background : {&zoomXBackground, &zoomYBackground,
                           &waveformHeightBackground})
    background->repaint();
  overviewCard.repaint();
  repaint();
}

PianoRollWorkspaceView::PianoRollWorkspaceView(PianoRollComponent &piano)
    : pianoRoll(piano)
{
  pianoCard.setPadding(0);
  pianoCard.setCornerRadius(0.0f);
  pianoCard.setBorderColour(juce::Colours::transparentBlack);
  pianoCard.setContentComponent(&pianoRoll);

  overviewCard.setPadding(0);
  overviewCard.setCornerRadius(0.0f);
  // 0.6.5 (D-531): theme-coloured overview card; refreshed when the palette
  // changes so the thumbnail and its notes do not keep the old bitmap.
  overviewCard.setBackgroundColour(APP_COLOR_SURFACE);
  overviewCard.setBorderColour(APP_COLOR_BORDER);
  overviewCard.setContentComponent(&overviewPanel);
  overviewPanel.setDrawBackground(false);

  // The thumbnail works in time relative to the canvas's timeline start
  // (0 in Clip mode, the song start in Track mode).
  overviewPanel.getViewState = [this]()
  {
    OverviewPanel::ViewState state;
    const double viewStart = pianoRoll.getTimelineStart();
    const float pps = pianoRoll.getPixelsPerSecond();
    state.totalTime = pianoRoll.getTimelineLength();
    state.cursorTime = pianoRoll.getCursorTime() - viewStart;
    state.scrollX = pianoRoll.getScrollX() - viewStart * pps;
    state.pixelsPerSecond = pps;
    state.visibleWidth = pianoRoll.getVisibleContentWidth();
    state.trackMode = pianoRoll.isTrackViewMode();
    state.viewStartSeconds = viewStart;
    state.displayOffset = pianoRoll.projectToTimeline(0.0);
    if (auto *project = pianoRoll.getProject())
    {
      const auto &ranges = project->getAudioData().playbackRegionRanges;
      if (!ranges.empty() && ranges.front().second > ranges.front().first)
      {
        state.hasActiveSpan = true;
        state.activeSpanStart = ranges.front().first;
        state.activeSpanEnd = ranges.front().second;
      }
    }
    return state;
  };
  overviewPanel.onScrollXChanged = [this](double x)
  {
    pianoRoll.setScrollX(x + pianoRoll.getTimelineStart() *
                                 pianoRoll.getPixelsPerSecond());
    if (pianoRoll.onScrollChanged)
      pianoRoll.onScrollChanged(pianoRoll.getScrollX());
  };
  overviewPanel.onZoomChanged = [this](float pps)
  {
    pianoRoll.setPixelsPerSecond(pps, false);
    if (pianoRoll.onZoomChanged)
      pianoRoll.onZoomChanged(pianoRoll.getPixelsPerSecond());
  };
  zoomXSlider.setSliderStyle(juce::Slider::LinearHorizontal);
  zoomXSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
  zoomXSlider.setLookAndFeel(&floatingZoomSliderLookAndFeel);
  zoomXSlider.setRange(MIN_PIXELS_PER_SECOND, MAX_PIXELS_PER_SECOND, 0.1);
  zoomXSlider.setValue(pianoRoll.getPixelsPerSecond(),
                       juce::dontSendNotification);
  // 0.6.8: hover/drag popup showing what each zoom fader changes.
  zoomXSlider.textFromValueFunction = [](double value)
  {
    return TR("zoom.horizontal_value")
        .replace("{value}", juce::String(juce::roundToInt(value)));
  };
  zoomXSlider.setPopupDisplayEnabled(true, true, this);
  zoomXSlider.onValueChange = [this]()
  {
    pianoRoll.setPixelsPerSecond(static_cast<float>(zoomXSlider.getValue()),
                                 true);
    if (pianoRoll.onZoomChanged)
      pianoRoll.onZoomChanged(pianoRoll.getPixelsPerSecond());
  };

  zoomYSlider.setSliderStyle(juce::Slider::LinearVertical);
  zoomYSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
  zoomYSlider.setLookAndFeel(&floatingZoomSliderLookAndFeel);
  // 0.5.9 (D-499): paso 0,01 para que el slider pueda representar el valor
  // exacto que escribe el piano roll (con 0,1 el redondeo daba deriva falsa).
  zoomYSlider.setRange(MIN_PIXELS_PER_SEMITONE, MAX_PIXELS_PER_SEMITONE, 0.01);
  zoomYSlider.setValue(pianoRoll.getPixelsPerSemitone(),
                       juce::dontSendNotification);
  zoomYSlider.textFromValueFunction = [](double value)
  {
    return TR("zoom.vertical_value")
        .replace("{value}", juce::String(value, 1));
  };
  zoomYSlider.setPopupDisplayEnabled(true, true, this);
  zoomYSlider.onDragStart = [this]() { zoomYDragging = true; };
  zoomYSlider.onDragEnd = [this]() { zoomYDragging = false; };
  zoomYSlider.onValueChange = [this]()
  {
    // Orden (D-503): mientras el usuario arrastra, el slider es la fuente y
    // el piano roll sólo aplica (con su recorte). No se le devuelve el valor
    // recortado al slider en mitad del gesto.
    applyingZoomFromSlider = true;
    pianoRoll.setPixelsPerSemitone(static_cast<float>(zoomYSlider.getValue()),
                                   static_cast<float>(pianoRoll.getVisibleContentHeight()) *
                                       0.5f,
                                   "slider");
    applyingZoomFromSlider = false;
  };
  // 0.5.9 (D-499): cualquier escritura programática del piano roll (fit, MCP,
  // restauración) se refleja en el slider al instante, salvo durante un
  // arrastre, donde manda el slider.
  pianoRoll.onPitchZoomChanged = [this](float pps)
  {
    if (!shouldWriteSliderFromPianoRoll(zoomYDragging,
                                        applyingZoomFromSlider))
      return;
    if (std::abs(zoomYSlider.getValue() - pps) > 0.01)
      zoomYSlider.setValue(pps, juce::dontSendNotification);
  };

  autoZoomButton.setImage(juce::ImageFileFormat::loadFrom(
      BinaryData::autozoom_png, static_cast<size_t>(BinaryData::autozoom_pngSize)));
  autoZoomButton.setTooltip(TR("tooltip.vertical_auto_zoom"));
  autoZoomButton.onClick = [this]()
  {
    if (onAutoZoomRequested)
      onAutoZoomRequested();
  };

  overviewToggleButton.setImage(juce::ImageFileFormat::loadFrom(
      BinaryData::thumbnail_png, static_cast<size_t>(BinaryData::thumbnail_pngSize)));
  overviewToggleButton.setClickingTogglesState(true);
  overviewToggleButton.setToggleState(overviewVisible,
                                      juce::dontSendNotification);
  overviewToggleButton.onClick = [this]()
  {
    overviewVisible = overviewToggleButton.getToggleState();
    updateOverviewVisibility();
    if (onOverviewVisibilityChanged)
      onOverviewVisibilityChanged(overviewVisible);
  };

  addAndMakeVisible(pianoCard);
  addAndMakeVisible(overviewCard);
  addAndMakeVisible(zoomXBackground);
  addAndMakeVisible(zoomYBackground);
  addAndMakeVisible(waveformHeightBackground);
  addAndMakeVisible(autoZoomButton);
  addAndMakeVisible(overviewToggleButton);
  addAndMakeVisible(zoomXSlider);
  addAndMakeVisible(zoomYSlider);
  waveformHeightSlider.setSliderStyle(juce::Slider::LinearVertical);
  waveformHeightSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
  waveformHeightSlider.setLookAndFeel(&floatingZoomSliderLookAndFeel);
  waveformHeightSlider.setRange(25.0, 400.0, 1.0);
  waveformHeightSlider.setValue(
      static_cast<double>(pianoRoll.getWaveformVisualGain()) * 100.0,
      juce::dontSendNotification);
  waveformHeightSlider.setTooltip(TR("panel.waveform_height"));
  waveformHeightSlider.onValueChange = [this]()
  {
    const float gain =
        static_cast<float>(waveformHeightSlider.getValue() / 100.0);
    pianoRoll.setWaveformVisualGain(gain);
    if (onWaveformHeightChanged)
      onWaveformHeightChanged(waveformHeightSlider.getValue());
  };
  addAndMakeVisible(waveformHeightSlider);
  addChildComponent(toolPill);

  pianoRoll.onShowToolPill = [this](juce::Point<int> screenPoint)
  { showToolPillAt(screenPoint); };
  pianoRoll.onShowCanvasMenu = [this](juce::Point<int> screenPoint)
  { pianoRoll.showCanvasMenuAt(screenPoint); };
  pianoRoll.onHideToolPill = [this] { toolPill.hidePill(); };
  pianoRoll.onToolPillDrag = [this](juce::Point<int> screenPoint)
  { toolPill.updateHoverFromScreen(screenPoint); };
  pianoRoll.onToolPillRelease = [this](juce::Point<int> screenPoint)
  { toolPill.releaseAtScreen(screenPoint); };
  pianoRoll.onEditorToolRequested = [this](EditorTool tool)
  { applyEditorTool(tool); };
  toolPill.onToolSelected = [this](EditorTool tool)
  { applyEditorTool(tool); };
  toolPill.onMenuRequested = [this]
  {
    pianoRoll.showCanvasMenuAt(juce::Desktop::getInstance()
                                   .getMainMouseSource()
                                   .getScreenPosition()
                                   .roundToInt());
  };

  overviewCard.setVisible(false);
  overviewPanel.setVisible(false);
  pianoRoll.setHorizontalScrollBarVisible(true);
  startTimerHz(30);
}

PianoRollWorkspaceView::~PianoRollWorkspaceView()
{
  zoomXSlider.setLookAndFeel(nullptr);
  zoomYSlider.setLookAndFeel(nullptr);
}

void PianoRollWorkspaceView::paint(juce::Graphics &g)
{
  juce::ignoreUnused(g);
}

void PianoRollWorkspaceView::resized()
{
  auto bounds = getLocalBounds();

  const float progress = juce::jlimit(0.0f, 1.0f, overviewAnimationProgress);
  if (progress > 0.001f)
  {
    const int animatedOverviewHeight =
        static_cast<int>(std::round(static_cast<float>(overviewHeight) * progress));
    const int animatedGap =
        static_cast<int>(std::round(static_cast<float>(cardGap) * progress));
    const auto fullBounds = bounds;

    bounds.removeFromBottom(animatedOverviewHeight + animatedGap);

    auto overviewBounds = juce::Rectangle<int>(
        fullBounds.getX(),
        fullBounds.getBottom() - animatedOverviewHeight,
        fullBounds.getWidth(), overviewHeight);
    overviewBounds.removeFromLeft(thumbnailOuterHorizontalPadding);
    overviewBounds.removeFromRight(thumbnailOuterHorizontalPadding);
    overviewBounds.removeFromBottom(thumbnailOuterBottomPadding);
    overviewCard.setBounds(overviewBounds);
  }
  else
  {
    overviewCard.setBounds({});
  }

  pianoCard.setBounds(bounds);

  auto overlay = pianoCard.getBounds();
  const int sliderBottom = overlay.getBottom() - floatingControlInset - 3;
  const int sliderRight = overlay.getRight() - floatingControlInset;
  const int zoomXHeight = floatingSliderThickness;
  const int zoomXTop = sliderBottom - zoomXHeight;
  const int zoomYLeft = sliderRight - zoomSliderWidth - 5;
  const int controlColumnCentreX = zoomYLeft + zoomSliderWidth / 2;
  const int thumbnailButtonX = controlColumnCentreX - thumbnailButtonSize / 2;

  auto zoomXRect = juce::Rectangle<int>(
      thumbnailButtonX - overlayControlGap - zoomSliderLength, zoomXTop,
      zoomSliderLength, zoomXHeight);

  overviewToggleButton.setBounds(
      thumbnailButtonX,
      zoomXRect.getY() + (zoomXHeight - thumbnailButtonSize) / 2,
      thumbnailButtonSize, thumbnailButtonSize);

  autoZoomButton.setBounds(
      controlColumnCentreX - autoZoomButtonSize / 2,
      overviewToggleButton.getY() - autoZoomButtonSize - overlayVerticalGap,
      autoZoomButtonSize, autoZoomButtonSize);

  auto zoomYRect = juce::Rectangle<int>(
      zoomYLeft,
      autoZoomButton.getY() - overlayVerticalGap - zoomSliderHeight,
      zoomSliderWidth, zoomSliderHeight);

  auto waveformHeightRect = juce::Rectangle<int>(
      zoomYLeft,
      zoomYRect.getY() - overlayVerticalGap - zoomSliderHeight,
      zoomSliderWidth, zoomSliderHeight);

  zoomXSlider.setBounds(zoomXRect);
  zoomYSlider.setBounds(zoomYRect);
  waveformHeightSlider.setBounds(waveformHeightRect);

  zoomXBg = zoomXRect.toFloat();
  zoomYBg = zoomYRect.toFloat();
  waveformHeightBg = waveformHeightRect.toFloat();
  toggleBg = overviewToggleButton.getBounds().toFloat();

  zoomXBackground.setBounds(zoomXBg.toNearestInt());
  zoomYBackground.setBounds(zoomYBg.toNearestInt());
  waveformHeightBackground.setBounds(waveformHeightBg.toNearestInt());
}

void PianoRollWorkspaceView::setWaveformVisualGain(float gain)
{
  pianoRoll.setWaveformVisualGain(gain);
  waveformHeightSlider.setValue(static_cast<double>(gain) * 100.0,
                                juce::dontSendNotification);
}

void PianoRollWorkspaceView::setTrackViewModeAvailable(bool available)
{
  trackViewModeAvailable = available;
  if (!available && pianoRoll.isTrackViewMode())
    setTrackViewMode(false);
}

void PianoRollWorkspaceView::setTrackViewMode(bool track)
{
  track = track && trackViewModeAvailable;
  if (pianoRoll.isTrackViewMode() == track)
    return;
  pianoRoll.setTrackViewMode(track);
  overviewPanel.invalidateThumbnailCache();
}

void PianoRollWorkspaceView::setProject(Project *project)
{
  overviewPanel.setProject(project);
  // N12 (D-354): the overview strip is view state (settings), never derived
  // from the project here. This runs when the user changes item, and the strip
  // appearing or disappearing with it was the complaint. thumbnailVisible
  // stays in the JSON for compatibility and is read once on an explicit load.
}

void PianoRollWorkspaceView::setRegionPreviews(
    MainViewRegionPreviewList previews)
{
  // The overview shows this track only; pinned tracks are canvas-only.
  overviewPanel.setRegionPreviews(withoutPinnedRegions(previews));
}

void PianoRollWorkspaceView::setDocumentNoteIndex(DocumentNoteIndexPtr index)
{
  // The overview draws the inactive items from the same enumeration the canvas
  // and the hit-test read (N10, D-350); pinned clips are not in it.
  overviewPanel.setDocumentNoteIndex(std::move(index));
}

void PianoRollWorkspaceView::refreshOverview()
{
  if (overviewVisible)
    overviewPanel.invalidateThumbnailCache();
}

void PianoRollWorkspaceView::repaintOverviewViewport()
{
  if (overviewVisible)
    overviewPanel.repaint();
}

void PianoRollWorkspaceView::setShowSegmentsDebug(bool show)
{
  overviewPanel.setShowSegmentsDebug(show);
}

void PianoRollWorkspaceView::setEditorMode(EditorUiMode mode)
{
  editorMode = mode;
  pianoRoll.setEditorUiMode(mode);
  toolPill.setEditorMode(mode);
  repaint();
}

void PianoRollWorkspaceView::setCurrentTool(EditorTool tool)
{
  toolPill.setCurrentTool(tool);
  pianoRoll.setCurrentEditorTool(tool);
}

void PianoRollWorkspaceView::applyEditorTool(EditorTool tool)
{
  setCurrentTool(tool);
  const EditMode mode = editModeForTool(tool);
  if (pianoRoll.onEditModeRequested)
    pianoRoll.onEditModeRequested(mode);
  else
    pianoRoll.setEditMode(mode);
  if (onToolSelected)
    onToolSelected(tool);
  repaint();
}

void PianoRollWorkspaceView::showToolPillAt(juce::Point<int> screenPoint)
{
  // Host bounds are in this component's coordinates, not the card's.
  toolPill.showAt(screenPoint, getLocalBounds());
}

void PianoRollWorkspaceView::hideToolPill()
{
  toolPill.hidePill();
}

void PianoRollWorkspaceView::setOverviewVisible(bool visible)
{
  overviewVisible = visible;
  overviewToggleButton.setToggleState(visible, juce::dontSendNotification);
  overviewAnimationActive = false;
  overviewAnimationProgress = visible ? 1.0f : 0.0f;
  overviewCard.setVisible(visible);
  overviewPanel.setVisible(visible);
  pianoRoll.setHorizontalScrollBarVisible(!visible);
  resized();
  repaint();
}

void PianoRollWorkspaceView::updateOverviewVisibility()
{
  overviewAnimationStartProgress = overviewAnimationProgress;
  overviewAnimationStartMs = juce::Time::getMillisecondCounter();
  overviewAnimationActive = true;

  if (overviewVisible)
  {
    overviewCard.setVisible(true);
    overviewPanel.setVisible(true);
    pianoRoll.setHorizontalScrollBarVisible(false);
  }

  resized();
  repaint();
}

void PianoRollWorkspaceView::updateOverviewAnimation()
{
  if (!overviewAnimationActive)
    return;

  const float target = overviewVisible ? 1.0f : 0.0f;
  const auto now = juce::Time::getMillisecondCounter();
  const float elapsed =
      static_cast<float>(now - overviewAnimationStartMs) /
      static_cast<float>(overviewAnimationMs);
  const float t = juce::jlimit(0.0f, 1.0f, elapsed);
  const float eased = 1.0f - std::pow(1.0f - t, 3.0f);

  overviewAnimationProgress =
      overviewAnimationStartProgress +
      (target - overviewAnimationStartProgress) * eased;

  if (t >= 1.0f)
  {
    overviewAnimationProgress = target;
    overviewAnimationActive = false;

    if (!overviewVisible)
    {
      overviewCard.setVisible(false);
      overviewPanel.setVisible(false);
      pianoRoll.setHorizontalScrollBarVisible(true);
    }
  }

  resized();
  repaint();
}

void PianoRollWorkspaceView::timerCallback()
{
  updateOverviewAnimation();

  const float pps = pianoRoll.getPixelsPerSecond();
  if (std::abs(zoomXSlider.getValue() - pps) > 0.05)
    zoomXSlider.setValue(pps, juce::dontSendNotification);

  const float ppsY = pianoRoll.getPixelsPerSemitone();
  if (shouldWriteSliderFromPianoRoll(zoomYDragging,
                                     applyingZoomFromSlider) &&
      std::abs(zoomYSlider.getValue() - ppsY) > 0.05)
    zoomYSlider.setValue(ppsY, juce::dontSendNotification);

  // Relative to the timeline start, like the thumbnail's view state.
  const double cursorTime =
      pianoRoll.getCursorTime() - pianoRoll.getTimelineStart();
  if (overviewVisible && std::abs(lastOverviewCursorTime - cursorTime) > 0.0001)
  {
    const double previousCursorTime = lastOverviewCursorTime;
    lastOverviewCursorTime = cursorTime;
    overviewPanel.repaintPlayhead(previousCursorTime, cursorTime);
  }
}

void PianoRollWorkspaceView::refreshLocalisedText()
{
  autoZoomButton.setTooltip(TR("tooltip.vertical_auto_zoom"));
  waveformHeightSlider.setTooltip(TR("panel.waveform_height"));
}
