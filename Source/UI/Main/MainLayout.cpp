// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// Composición de la ventana del editor (fondo, barra superior, espacio de
// trabajo y chrome del proyecto), extraída de MainComponent.cpp sin cambiar el
// orden de pintado, el de layout ni ninguna decisión de render.

#include "MainLayout.h"

#include "../MainComponent.h"
#include "../AraViewFocusPolicy.h"
#include "../CursorFollowPolicy.h"
#include "../../Models/SynthesisEngineType.h"
#include "../../Utils/Core/Localization.h"
#include "../../Utils/UI/Theme.h"

void MainLayout::paint(juce::Graphics &g)
{
  g.fillAll(APP_COLOR_BACKGROUND);
}

void MainLayout::paintOverChildren(juce::Graphics &g)
{
  if (owner.settingsOverlay != nullptr && owner.settingsOverlay->isVisible())
    return;

  constexpr int scrollBarWidth = 8;
  const int y = owner.toolbar.getBottom();
  if (y >= owner.getHeight())
    return;

  const int viewLeft = owner.workspace.getX() + owner.workspace.getMainViewX();
  const int viewRight =
      owner.workspace.getX() + owner.workspace.getMainViewRight();
  g.setColour(juce::Colour(0xFF3C3C3Cu));
  g.fillRect(viewLeft, y, juce::jmax(0, viewRight - scrollBarWidth - viewLeft), 1);
}

void MainLayout::resized()
{
  // D-180-R: measurement only. Capture the scroll and cursor before the layout
  // runs; the setters below can clamp it.
  const bool traceResize = owner.getProject() != nullptr &&
                           owner.getWidth() > 0 && owner.getHeight() > 0;
  const double resizeScrollBefore =
      traceResize ? owner.pianoRoll.getScrollX() : 0.0;
  const double resizeCursor = traceResize ? owner.pianoRoll.getCursorTime() : 0.0;
  const bool resizeCursorVisibleBefore =
      traceResize && owner.cursorIsVisible(resizeCursor);
  const double resizePpsBefore =
      traceResize ? owner.pianoRoll.getPixelsPerSecond() : 0.0;
  const double resizeDurationBefore =
      traceResize ? owner.pianoRoll.getTimelineDuration() : 0.0;
  const int resizeVisibleWidthBefore =
      traceResize ? owner.pianoRoll.getVisibleContentWidth() : 0;

  if (auto *project = owner.getProject();
      project && owner.getWidth() > 0 && owner.getHeight() > 0)
  {
    project->uiWidth = owner.getWidth();
    project->uiHeight = owner.getHeight();
  }
  auto bounds = owner.getLocalBounds();

#if !JUCE_MAC
  // Menu bar at top for non-mac platforms
  if (!owner.isPluginMode() && owner.menuHandler)
    owner.menuBar.setBounds(bounds.removeFromTop(24));
#endif

  // Toolbar
  owner.toolbar.setBounds(bounds.removeFromTop(60));

  // Workspace takes remaining space (includes piano roll, panels, and sidebar)
  const double layoutScrollBefore = owner.pianoRoll.getScrollX();
  const double layoutPpsBefore =
      static_cast<double>(owner.pianoRoll.getPixelsPerSecond());
  const double layoutDurationBefore = owner.pianoRoll.getTimelineDuration();
  const int layoutVisibleWidthBefore = owner.pianoRoll.getVisibleContentWidth();
  owner.workspace.setBounds(bounds);
  owner.latencyTrace.lastLayoutScrollBefore = layoutScrollBefore;
  owner.latencyTrace.lastLayoutScrollAfter = owner.pianoRoll.getScrollX();
  owner.latencyTrace.lastLayoutPpsBefore = layoutPpsBefore;
  owner.latencyTrace.lastLayoutDurationBefore = layoutDurationBefore;
  owner.latencyTrace.lastLayoutVisibleWidthBefore = layoutVisibleWidthBefore;
  ++owner.latencyTrace.layoutCount;

  if (owner.settingsOverlay)
    owner.settingsOverlay->setBounds(owner.getLocalBounds());

  owner.analysisBackdrop.setBounds(owner.getLocalBounds());
  owner.analysisProgressPopup.setBounds(
      owner.getLocalBounds().withSizeKeepingCentre(399, 98));

  if (owner.enableAudioDeviceFlag && owner.settingsManager)
    owner.settingsManager->setWindowSize(owner.getWidth(), owner.getHeight());

  if (owner.hasPendingTimelineFocus)
  {
    const double start = owner.pendingTimelineFocusStart;
    const double end = owner.pendingTimelineFocusEnd;
    owner.hasPendingTimelineFocus = false;
    owner.focusTimelineRange(start, end);
  }

  if (owner.hasPendingPitchFit)
    if (auto *project = owner.getProject())
    {
      owner.hasPendingPitchFit = false;
      owner.fitAnalyzedPitchRangeToView(*project);
    }

  // D-180-R3: re-apply with the layout's final pps/width. The flag stays set
  // until a paint actually shows the cursor.
  if (owner.pendingOpenCursorReveal && owner.getProject() != nullptr &&
      !owner.isPlaying)
  {
    const double openCursor = owner.pianoRoll.getCursorTime();
    const int openWidth = owner.pianoRoll.getVisibleContentWidth();
    const double openPps =
        static_cast<double>(owner.pianoRoll.getPixelsPerSecond());
    if (openCursor > 0.01 && openWidth > 0 && openPps > 0.0)
      owner.pianoRoll.setScrollX(pitchnet::scrollXToRevealCursor(
          openCursor, owner.pianoRoll.getScrollX(), openPps, openWidth,
          owner.pianoRoll.getTimelineStart(),
          owner.pianoRoll.getTimelineDuration()));
  }

  if (traceResize)
  {
    const bool firstResize = owner.latencyTrace.resizeCount == 0;
    ++owner.latencyTrace.resizeCount;
    owner.latencyTrace.lastResizeAtMs = owner.nowMs();
    owner.latencyTrace.lastResizeScrollBefore = resizeScrollBefore;
    owner.latencyTrace.lastResizeScrollAfter = owner.pianoRoll.getScrollX();
    owner.latencyTrace.lastResizeCursor = resizeCursor;
    owner.latencyTrace.lastResizeCursorVisibleBefore =
        resizeCursorVisibleBefore;
    owner.latencyTrace.lastResizeCursorVisibleAfter =
        owner.cursorIsVisible(resizeCursor);
    owner.latencyTrace.lastResizeWidth = owner.getWidth();
    owner.latencyTrace.lastResizeHeight = owner.getHeight();
    if (firstResize)
    {
      owner.latencyTrace.firstResizeScrollBefore = resizeScrollBefore;
      owner.latencyTrace.firstResizeScrollAfter = owner.pianoRoll.getScrollX();
      owner.latencyTrace.firstResizeCursorVisibleBefore =
          resizeCursorVisibleBefore;
      owner.latencyTrace.firstResizeCursorVisibleAfter =
          owner.latencyTrace.lastResizeCursorVisibleAfter;
      owner.latencyTrace.firstResizeWidth = owner.getWidth();
      owner.latencyTrace.firstResizePps = resizePpsBefore;
      owner.latencyTrace.firstResizeDuration = resizeDurationBefore;
      owner.latencyTrace.firstResizeVisibleWidth = resizeVisibleWidthBefore;
    }
  }
}

void MainLayout::refreshEditorChrome()
{
  static const char *roots[] = {"C", "C#", "D", "D#", "E", "F",
                                "F#", "G", "G#", "A", "A#", "B"};
  static const char *modeKeys[] = {
      "scale.major", "scale.minor", "scale.blues", "scale.dorian",
      "scale.harmonic_minor", "scale.locrian", "scale.lydian",
      "scale.major_pentatonic", "scale.melodic_minor",
      "scale.minor_pentatonic", "scale.mixolydian", "scale.phrygian",
      "scale.phrygian_dominant", "scale.whole_tone"};

  const auto *project = owner.getProject();
  const int root =
      project != nullptr ? juce::jlimit(0, 11, project->getScaleRootNote()) : 0;
  juce::String mode = "Major";
  if (project != nullptr)
  {
    const int modeValue = static_cast<int>(project->getPreferredScaleMode());
    const int modeIndex = modeValue >= static_cast<int>(ScaleMode::Major)
                              ? modeValue - static_cast<int>(ScaleMode::Major)
                              : -1;
    if (modeIndex >= 0 && modeIndex < 14)
      mode = TR(modeKeys[modeIndex]);
  }
  owner.toolbar.setScaleSummary(roots[root], mode);
  if (project != nullptr)
    owner.toolbar.setTempoSummary(
        juce::String(project->getTimelineTempoBpm(), 2));

  if (project != nullptr)
  {
    switch (project->getTimelineGridDivision())
    {
    case TimelineGridDivision::Eighth:       owner.toolbar.setGridSummary("1/8"); break;
    case TimelineGridDivision::Sixteenth:    owner.toolbar.setGridSummary("1/16"); break;
    case TimelineGridDivision::ThirtySecond: owner.toolbar.setGridSummary("1/32"); break;
    case TimelineGridDivision::Quarter:
    default:                                 owner.toolbar.setGridSummary("1/4"); break;
    }
  }

  const auto engine = owner.settingsManager != nullptr
                          ? owner.settingsManager->getSynthesisEngineType()
                          : defaultSynthesisEngineType();
  // D-309: the canvas paints "Seguir global" with the engine it will render.
  const std::optional<SynthesisEngineType> documentEngine =
      project != nullptr ? project->getSynthesisEngine()
                         : std::optional<SynthesisEngineType>{};
  owner.pianoRoll.setGlobalSynthesisEngine(
      pitchnet::displayedSynthesisEngine(documentEngine, engine));
  owner.toolbar.setEngineSummary(engine == SynthesisEngineType::Vocoder   ? "Neural"
                                 : engine == SynthesisEngineType::Pitchcore ? "Pitchcore"
                                                                            : "Classic");
  owner.enginePanel.setSynthesisEngine(engine);
  owner.toolbar.setUiMode(owner.editorUiMode);
  if (project != nullptr)
  {
    const bool bypass = project->isBypassProcessing();
    // Tarea 2/3: boton de la barra y vista de la curva de fuente.
    owner.toolbar.setBypassState(bypass);
    owner.pianoRoll.setBypassView(bypass);
  }
}
