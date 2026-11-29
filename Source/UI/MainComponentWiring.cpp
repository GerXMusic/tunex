// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#include "Main/DeferredRenderQueue.h"
#include "MainComponent.h"
#include "GpuDeviceList.h"
#include "AraViewFocusPolicy.h"
#include "CursorFollowPolicy.h"
#include "HostTimelineStatePolicy.h"
#include "../Utils/Diagnostics/AraDiagnostics.h"
#include "Dialogs/AboutDialog.h"
#include "Main/EditorTooltip.h"
#include "Main/ExportController.h"
#include "Main/ExportHelper.h"
#include "Main/FileDropController.h"
#include "Main/AuditionController.h"
#include "Main/RenderUiController.h"
#include "Main/ProjectLifecycleController.h"
#include "Main/HostTransportController.h"
#include "Main/MidiGuideController.h"
#include "Main/SettingsOverlayController.h"
#include "Main/CommandController.h"
#include "Main/MacMenuIconHelper.h"
#include "Main/MainLayout.h"
#include "Mcp/McpCommandController.h"
#include "Mcp/McpControlFile.h"
#include "Main/TimerController.h"
#include "Components/DarkLookAndFeel.h"
#include "Components/UiBrightnessEffect.h"
#include "../Audio/RealtimePitchProcessor.h"
#include "../Models/EngineBlocks.h"
#include "../Audio/IO/MidiExporter.h"
#include "../Models/MidiGuideImporter.h"
#include "../Models/MidiGuideSourceStyle.h"
#include "../Models/ProjectSerializer.h"
#include "../Models/MidiGuideRegionScope.h"
#include "../Models/GuideApplicationPlan.h"
#include "MidiGuideReveal.h"
#include "PianoRoll/TempoGridView.h"
#include "../Utils/Core/AppLogger.h"
#include "../Domain/NotePitch.h"
#include "../Domain/PitchCurveProcessor.h"
#include "../Utils/Core/Constants.h"
#include "../Domain/ScaleUtils.h"
#include "../Utils/UI/Theme.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/Core/OnnxRuntime.h"
#include "../Utils/Core/OnnxRuntimeLoader.h"
#include "../Utils/Core/PlatformPaths.h"
#include "../Utils/Core/SHA256Utils.h"
#include "../Utils/UI/WindowSizing.h"
#include "BinaryData.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <optional>
#include <thread>
#include <unordered_set>

// U3 (D-397): third range of the former constructor body, verbatim:
// callbacks of the parameter panel, the toolbar, the piano roll, the
// workspace and the audio engine.
void MainComponent::constructWireCallbacks() {
  parameterPanel.onProjectBound = [this](Project *)
  {
    // Every path that rebinds the project goes through the parameter panel,
    // so the inspector and the harmony drawer follow it from here.
    railHarmonyPanel.refreshProject();
    variAudioInspector.refresh();
    if (hasCachedHostTimelineState)
      updateHostTimelineState(cachedHostTempoBpm, cachedHostBeatNumerator,
                              cachedHostBeatDenominator);
  };
  // The Regions card changes the panel's natural height when it appears, and
  // that height is what the side panel scrolls against.
  parameterPanel.onPreferredHeightChanged = [this]()
  {
    workspace.refreshPanelContentHeight("parameters");
  };
  parameterPanel.onUiBrightnessChanged = [this](double brightnessPercent)
  {
    settingsManager->setUiBrightnessPercent(brightnessPercent);
    applyUiBrightness(brightnessPercent);
  };
  parameterPanel.onLanguageChanged = [this](const juce::String &languageCode)
  {
    // The panel has already switched the language; this only records it.
    if (settingsManager == nullptr)
      return;
    settingsManager->setLanguage(languageCode);
    settingsManager->saveConfig();
  };
  parameterPanel.setSynthesisEngine(settingsManager->getSynthesisEngineType());
  parameterPanel.onSynthesisEngineChanged = [this](SynthesisEngineType type)
  {
    // D-288: con el transporte sonando, no.
    if (isPlaying)
    {
      LOG("engine: cambio global rechazado, el transporte esta sonando (D-288)");
      enginePanel.setBlockNotice(
          "Para cambiar de motor, para la reproducciï¿½n.");
      parameterPanel.setSynthesisEngine(settingsManager->getSynthesisEngineType());
      return;
    }
    settingsManager->setSynthesisEngineType(type);
    settingsManager->saveConfig();
    // The preference above is the default for new documents. This document
    // records its own choice so save/reopen does not hand it the engine of
    // whichever other audio was modified last (D-174, I-19).
    if (auto *project = getProject())
      project->setSynthesisEngine(type);
    if (editorController)
      editorController->setSynthesisEngineType(type);
    // In plugin mode this controller writes the shared engine preference, so
    // processor-owned ARA/background controllers observe the same global engine.
    // Otherwise the switch is only a setting: the audio already rendered by
    // the previous engine would stay until the user happened to edit again.
    rerenderEditedNotes();
    notifyProjectDataChanged();
    // D-309: "Seguir global" changes colour with the project engine.
    pianoRoll.repaint();
  };
  parameterPanel.setAiResynthesisAvailable(GpuDeviceList::hasGpuInference());

  // Rail engine drawer: same callbacks as the old rendering panel, plus the
  // per-block engine in Advanced (gui-decision.md Ã‚Â§2).
  enginePanel.setSynthesisEngine(settingsManager->getSynthesisEngineType());
  enginePanel.onSynthesisEngineChanged = [this](SynthesisEngineType type)
  {
    // D-288: con el transporte sonando, no. La seleccion del rail vuelve a la
    // que manda el documento y el aviso de bloqueo sigue en el propio rail.
    if (isPlaying)
    {
      LOG("engine: cambio global rechazado, el transporte esta sonando (D-288)");
      enginePanel.setSynthesisEngine(settingsManager->getSynthesisEngineType());
      return;
    }
    settingsManager->setSynthesisEngineType(type);
    settingsManager->saveConfig();
    if (auto *project = getProject())
      project->setSynthesisEngine(type);
    if (editorController)
      editorController->setSynthesisEngineType(type);
    rerenderEditedNotes();
    notifyProjectDataChanged();
    parameterPanel.setSynthesisEngine(type);
    toolbar.setEngineSummary(type == SynthesisEngineType::Vocoder ? "Neural"
                             : type == SynthesisEngineType::Pitchcore ? "Pitchcore"
                                                                      : "Classic");
    enginePanel.setSynthesisEngine(type);
    // D-309: repaint the block colours whose note is still "Inherit".
    pianoRoll.repaint();
  };
  enginePanel.getNoteEngine = [this] { return getSelectionNoteEngine(); };
  enginePanel.onNoteEngineChanged = [this](NoteEngine engine)
  { applyNoteEngineToSelection(engine); };
  // Tarea 2 (2026-11-22): el bypass vive en la barra superior.
  toolbar.onBypassClicked = [this] {
    auto *project = getProject();
    applyBypassProcessing(!(project != nullptr && project->isBypassProcessing()));
  };
  enginePanel.setAiResynthesisAvailable(GpuDeviceList::hasGpuInference());
  enginePanel.setDeviceOptions(GpuDeviceList::getDeviceNames(
                                   settingsManager->getDevice()),
                               settingsManager->getGPUDeviceId());
  enginePanel.onDeviceChanged = [this](int deviceId)
  { parameterPanel.onRenderDeviceChanged(deviceId); };

  refreshRenderDeviceOptions();
  parameterPanel.onRenderDeviceChanged = [this](int deviceId)
  {
    if (settingsManager == nullptr)
      return;

    // Same rule the Settings dialog enforces: swapping the device out from
    // under a running inference is what the guard is there to prevent. Put the
    // button back on the device still in use.
    if (isInferenceBusy())
    {
      refreshRenderDeviceOptions();
      return;
    }

    settingsManager->setGPUDeviceId(deviceId);
    settingsManager->saveConfig();
    settingsManager->applySettings();
    reloadInferenceModels(true);

    // The Settings dialog, if it has been opened, is showing the old device.
    if (settingsOverlay != nullptr &&
        settingsOverlay->getSettingsComponent() != nullptr)
      settingsOverlay->getSettingsComponent()->loadSettings();
  };

  // Setup toolbar callbacks
  toolbar.onPlay = [this]()
  {
    playAfterFlush = true;
    flushDirtyBlocks(); // render the dirty blocks first, one per pass
    if (!renderState.flushChainActive)
    {
      playAfterFlush = false;
      play();
    }
  };
  toolbar.onPause = [this]()
  { pause(); };
  toolbar.onStop = [this]()
  { stop(); };
  toolbar.onZoomChanged = [this](float pps)
  { onZoomChanged(pps); };
  pianoRoll.onEditModeRequested = [this](EditMode mode)
  { setEditMode(mode); };
  toolbar.onEditModeChanged = [this](EditMode mode)
  { setEditMode(mode); };
  pianoRollView.onToolSelected = [this](EditorTool tool)
  {
    toolbar.setActiveTool(tool);
    if (isAdvancedOnlyTool(tool) && editorUiMode != EditorUiMode::Advanced)
    {
      // Basic does not expose these tools; keep the canvas on Main.
      setEditMode(EditMode::Select);
      return;
    }
    switch (tool)
    {
    case EditorTool::Pitch:      setEditMode(EditMode::PitchDrawing); break;
    case EditorTool::Separation: setEditMode(EditMode::Split); break;
    case EditorTool::Timing:     setEditMode(EditMode::Timing); break;
    default:                     setEditMode(EditMode::Select); break;
    }
  };
  toolbar.onToolSelected = [this](EditorTool tool)
  {
    if (isAdvancedOnlyTool(tool) && editorUiMode != EditorUiMode::Advanced)
      return;
    switch (tool)
    {
    case EditorTool::Pitch:      setEditMode(EditMode::PitchDrawing); break;
    case EditorTool::Separation: setEditMode(EditMode::Split); break;
    case EditorTool::Timing:     setEditMode(EditMode::Timing); break;
    default:                     setEditMode(EditMode::Select); break;
    }
    pianoRollView.setCurrentTool(tool);
  };
  toolbar.onUiModeChanged = [this](EditorUiMode mode)
  { setEditorUiMode(mode); };
  toolbar.onScaleRootSelected = [this](int root)
  { variAudioInspector.selectScaleRoot(root); };
  toolbar.onScaleModeSelected = [this](int modeIndex)
  {
    static const ScaleMode modes[] = {
        ScaleMode::Major, ScaleMode::Minor, ScaleMode::Blues,
        ScaleMode::Dorian, ScaleMode::HarmonicMinor, ScaleMode::Locrian,
        ScaleMode::Lydian, ScaleMode::MajorPentatonic, ScaleMode::MelodicMinor,
        ScaleMode::MinorPentatonic, ScaleMode::Mixolydian, ScaleMode::Phrygian,
        ScaleMode::PhrygianDominant, ScaleMode::WholeTone};
    if (modeIndex >= 0 && modeIndex < 14)
      variAudioInspector.selectScaleMode(modes[modeIndex]);
  };
  // The two Editor Scale switches now live in the top scale dropdown.
  toolbar.isProjectKeyUsed = [this]
  {
    const auto* project = getProject();
    return project != nullptr && project->getUseProjectKey();
  };
  toolbar.onProjectKeyUsedChanged = [this](bool useProjectKey)
  {
    auto* project = getProject();
    if (project == nullptr)
      return;
    project->setUseProjectKey(useProjectKey);
    pianoRoll.refreshScaleFromProject();
    parameterPanel.updateGlobalSliders();
    notifyProjectDataChanged();
  };
  toolbar.isSnapToScale = [this]
  {
    const auto* project = getProject();
    return project != nullptr && project->getDragSnapMode() == DragSnapMode::Scale;
  };
  toolbar.onSnapToScaleChanged = [this](bool snapToScale)
  {
    if (getProject() == nullptr)
      return;
    pianoRoll.setDragSnapMode(snapToScale ? DragSnapMode::Scale
                                          : DragSnapMode::Chromatic);
    parameterPanel.updateGlobalSliders();
    notifyProjectDataChanged();
  };
  toolbar.onGridDivisionSelected = [this](int index)
  {
    static const TimelineGridDivision divisions[] = {
        TimelineGridDivision::Quarter, TimelineGridDivision::Eighth,
        TimelineGridDivision::Sixteenth, TimelineGridDivision::ThirtySecond};
    if (index < 0 || index >= 4)
      return;
    if (auto *project = getProject())
    {
      project->setTimelineGridDivision(divisions[index]);
      pianoRoll.setTimelineGridDivision(divisions[index]);
      notifyProjectDataChanged();
    }
    toolbar.setGridSummary(index == 0 ? "1/4" : index == 1 ? "1/8"
                             : index == 2 ? "1/16" : "1/32");
  };
  toolbar.onEngineClicked = [this] { workspace.showRailPanel("engine", true); };
  toolbar.onToggleLoop = [this](bool enabled)
  {
    if (auto *project = getProject())
    {
      project->setLoopEnabled(enabled);
      const auto &range = project->getLoopRange();
      const bool hasValidRange = range.endSeconds > range.startSeconds;
      toolbar.setLoopEnabled(enabled);
      pianoRoll.repaint();

      if (isPluginMode() && onRequestHostLoopRange)
        onRequestHostLoopRange(pianoRoll.projectToTimeline(range.startSeconds),
                               pianoRoll.projectToTimeline(range.endSeconds),
                               range.enabled, hasValidRange);

      if (auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr)
      {
        if (hasValidRange)
          audioEngine->setLoopRange(range.startSeconds, range.endSeconds);
        audioEngine->setLoopEnabled(range.enabled);
      }
    }
    else
    {
      toolbar.setLoopEnabled(false);
      pianoRoll.repaint();
    }
  };
  toolbar.onToggleParameters = [this](bool visible)
  {
    workspace.showPanel("parameters", visible);
  };
  toolbar.onToggleLeftPanel = [this](bool visible)
  {
    // V6/D-407: the one layers panel (instances + guides).
    workspace.showRailPanel("layers", visible);
  };
  pianoRoll.onUndoRequested = [this]() { undo(); };
  pianoRoll.onRedoRequested = [this]() { redo(); };
  toolbar.onUndo = [this]() { undo(); };
  toolbar.onRedo = [this]() { redo(); };
  toolbar.onToggleRecord = [this](bool armed) {
    if (onRecordArmChanged)
      onRecordArmChanged(armed);
  };
  toolbar.onToggleAudition = [this](bool enabled)
  {
    dragAuditionEnabled = enabled;
    if (settingsManager)
    {
      settingsManager->setLiveAuditionEnabled(enabled);
      settingsManager->saveConfig();
    }
    if (!dragAuditionEnabled)
      cancelDraggedNoteAudition();
  };
  toolbar.setUndoRedoEnabled(undoManager && undoManager->canUndo(),
                             undoManager && undoManager->canRedo());

  // Removed onRender callback - Melodyne-style: edits automatically trigger
  // real-time processing

  // Setup piano roll callbacks
  pianoRoll.onInactiveRegionClicked = [this](const juce::String &regionKey)
  {
    if (!onRegionActivationRequested)
      return;
    const bool wasFromCanvas = regionActivationFromCanvas;
    regionActivationFromCanvas = true;
    onRegionActivationRequested(regionKey);
    regionActivationFromCanvas = wasFromCanvas;
  };
  pianoRoll.onSeek = [this](double time)
  { seek(time); };
  pianoRoll.onCanvasEmptyDoubleClick = [this](double time)
  {
    seek(time);
    if (isPlaying)
      pause();
    else
      play();
  };
  pianoRoll.onPreviewRegionRequested = [this](int startFrame, int endFrame)
  { previewNoteRegion(startFrame, endFrame); };
  pianoRoll.onNoteSelected = [this](Note *note)
  { onNoteSelected(note); };
  pianoRoll.onPitchEdited = [this]()
  { onPitchEdited(); };
  pianoRoll.onAmplitudeEdited = [this]()
  {
    if (auto* project = getProject())
    {
      if (!isPluginMode() && editorController)
        if (auto* engine = editorController->getAudioEngine())
          engine->loadWaveform(project->getAudioData().waveform,
                               project->getAudioData().sampleRate, true);
      onPitchEdited();
      notifyProjectDataChanged();
    }
  };
  pianoRoll.onHistoryActionApplied = [this](bool requiresResynthesis)
  { afterHistoryChange(requiresResynthesis); };
  pianoRoll.onPitchEditFinished = [this]()
  {
    markRenderDirty();
    // Melodyne-style: trigger real-time processor update in plugin mode
    notifyProjectDataChanged();
    if (isPluginMode() && onPitchEditFinished)
      onPitchEditFinished();
  };
  // N3: a batch the editor refuses (an item-bound operation, or a quantize
  // that would collapse or overlap a note) says so instead of doing half of it.
  pianoRoll.onBatchNotice = [this](const juce::String &message)
  { setStatusMessage(message); };
  // D-279: the canvas menu uses the same two macro paths as the inspector.
  pianoRoll.onCorrectPitchMacroRequested = [this]
  { applyCorrectPitchMacro(); };
  pianoRoll.onQuantizeTimeMenuRequested = [this](juce::Point<int> screenPoint)
  { showQuantizeTimeMacroMenu(nullptr, screenPoint); };
  pianoRoll.onPitchPreviewRenderRequested = [this]()
  {
    markRenderDirty();
  };
  pianoRoll.onPitchEditCommitted = [this]()
  {
    notifyProjectDataChanged();
    if (isPluginMode() && onPitchEditFinished)
      onPitchEditFinished();
  };
  pianoRoll.onNoteDragAudition = [this](const Note &note)
  { auditionDraggedNote(note); };
  pianoRoll.onNoteDragAuditionFinished = [this]()
  { finishDraggedNoteAudition(); };
  pianoRoll.onPianoKeyAudition = [this](int midiNote)
  { auditionPianoKey(midiNote); };
  pianoRoll.onPianoKeyAuditionFinished = [this]()
  { finishPianoKeyAudition(); };
  pianoRoll.onZoomChanged = [this](float pps)
  {
    onZoomChanged(pps);
    pianoRollView.repaintOverviewViewport();
  };
  pianoRoll.onScrollChanged = [this](double x)
  {
    // D-180-R: measurement and guard. PianoRollComponent::updateScrollBars()
    // updates the scrollbar range during a host layout; the bar can echo a
    // transient range back as scroll 0. That is not a user scroll.
    const double cursor = pianoRoll.getCursorTime();
    const double previous = std::max(latencyTrace.lastCallbackScrollX,
                                     latencyTrace.layoutScrollGuardScroll);
    if (pitchnet::isTransientScrollbarReset(
            latencyTrace.layoutScrollGuardActive, previous, x,
            latencyTrace.layoutScrollGuardCursorVisible))
    {
      pianoRoll.setScrollX(latencyTrace.layoutScrollGuardScroll);
      ++latencyTrace.layoutScrollGuardRestoreCount;
      latencyTrace.lastCallbackScrollX =
          latencyTrace.layoutScrollGuardScroll;
      pianoRollView.repaintOverviewViewport();
      return;
    }
    if (latencyTrace.lastCallbackScrollX > 100.0 && x < 1.0 &&
        std::abs(cursor) > 10.0)
    {
      ++latencyTrace.callbackResetCount;
      latencyTrace.callbackResetFrom = latencyTrace.lastCallbackScrollX;
      latencyTrace.callbackResetTo = x;
      latencyTrace.callbackResetAtMs = nowMs();
    }
    latencyTrace.lastCallbackScrollX = x;
    juce::ignoreUnused(x);
    pianoRollView.repaintOverviewViewport();
  };
  pianoRoll.onLoopRangeChanged = [this](const LoopRange &range)
  {
    toolbar.setLoopEnabled(range.enabled);
    pianoRoll.repaint();
    if (isPluginMode() && onRequestHostLoopRange)
      onRequestHostLoopRange(pianoRoll.projectToTimeline(range.startSeconds),
                             pianoRoll.projectToTimeline(range.endSeconds),
                             range.enabled,
                             range.endSeconds > range.startSeconds);

    if (auto *audioEngine = editorController
                                ? editorController->getAudioEngine()
                                : nullptr)
    {
      audioEngine->setLoopRange(range.startSeconds, range.endSeconds);
      audioEngine->setLoopEnabled(range.enabled);
    }
  };

  // Setup parameter panel callbacks
  parameterPanel.onParameterChanged = [this]()
  {
    onPitchEdited();
    notifyProjectDataChanged();
  };
  parameterPanel.onParameterEditFinished = [this]()
  {
    markRenderDirty();
    // Melodyne-style: trigger real-time processor update in plugin mode
    notifyProjectDataChanged();
    if (isPluginMode() && onPitchEditFinished)
      onPitchEditFinished();
  };
  parameterPanel.onScaleRootChanged = [this](int rootNote)
  {
    pianoRoll.setScaleRootNote(rootNote);
  };
  parameterPanel.onScaleModeChanged = [this](ScaleMode mode)
  {
    pianoRoll.setScaleMode(mode);
  };
  parameterPanel.onSnapToSemitonesChanged = [this](bool enabled)
  {
    pianoRoll.setSnapToSemitoneDrag(enabled);
  };
  parameterPanel.onDragSnapModeChanged = [this](DragSnapMode mode)
  {
    pianoRoll.setDragSnapMode(mode);
    notifyProjectDataChanged();
  };
  parameterPanel.onPitchReferenceChanged = [this](int hz)
  {
    pianoRoll.setPitchReferenceHz(hz);
    notifyProjectDataChanged();
  };
  parameterPanel.onTimelineDisplayModeChanged =
      [this](TimelineDisplayMode mode)
  {
    pianoRoll.setTimelineDisplayMode(mode);
    notifyProjectDataChanged();
  };
  parameterPanel.onTimelineBeatSignatureChanged =
      [this](int numerator, int denominator)
  {
    pianoRoll.setTimelineBeatSignature(numerator, denominator);
    notifyProjectDataChanged();
  };
  parameterPanel.onTimelineTempoChanged = [this](double bpm)
  {
    pianoRoll.setTimelineTempoBpm(bpm);
    notifyProjectDataChanged();
  };
  parameterPanel.onTimelineGridDivisionChanged =
      [this](TimelineGridDivision division)
  {
    pianoRoll.setTimelineGridDivision(division);
    notifyProjectDataChanged();
  };
  parameterPanel.onTimelineSnapCycleChanged = [this](bool enabled)
  {
    pianoRoll.setTimelineSnapCycle(enabled);
    notifyProjectDataChanged();
  };
  parameterPanel.setProject(getProject());

  // Sync toolbar toggle with panel visibility
  toolbar.setParametersVisible(workspace.isPanelVisible("parameters"));
  workspace.onPanelVisibilityChanged = [this](const juce::String &id, bool visible)
  {
    if (id == "parameters")
      toolbar.setParametersVisible(visible);
  };
  toolbar.setLeftPanelVisible(workspace.isLeftPanelVisible());
  workspace.onLeftPanelVisibilityChanged = [this](bool visible)
  {
    toolbar.setLeftPanelVisible(visible);
  };
  workspace.onLayoutAnimationUpdated = [this]()
  {
    repaint(0, toolbar.getBottom(), getWidth(), 1);
  };
}

// V3/D-403: keep the track list (name + host colour) and the guide colour rule.
// Moved out of MainComponent.cpp to keep its size ratchet.
void MainComponent::updateTrackList(
    const std::vector<MainViewTrackEntry> &tracks,
    const juce::String &activeKey) {
  viewTracks = tracks;
  trackListPanel.setTracks(tracks, activeKey);
}

juce::String MainComponent::midiGuideSourceColour(
    const juce::String &trackName, const juce::String &fallback) const {
  // V6/D-407: the layers panel has ONE colour switch, so this rule must honour
  // it too. Off: the published palette (stable order, no hash) stays. On: the
  // guide inherits the DAW colour of the track it will tune; the bridge is the
  // track name, because a guide's origin track is usually a MIDI track the ARA
  // document does not see (D-401 section 5). The match ignores case only.
  const bool useDawColour =
      settingsManager != nullptr && settingsManager->getUseDawTrackColour();
  juce::String dawColour;
  if (useDawColour && trackName.isNotEmpty())
    for (const auto &track : viewTracks)
      if (track.hasHostColour && track.name.equalsIgnoreCase(trackName)) {
        dawColour = "#" + track.colour.toDisplayString(false);
        break;
      }
  return midiGuideSource::colourForRow(useDawColour, dawColour, fallback);
}
