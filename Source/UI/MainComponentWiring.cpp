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
  // D-455: the floating slider above the vertical zoom writes the same setting.
  pianoRollView.onWaveformHeightChanged = [this](double heightPercent)
  {
    settingsManager->setWaveformHeightPercent(heightPercent);
    settingsManager->saveConfig();
  };

  // Rail engine drawer: same callbacks as the old rendering panel, plus the
  // per-block engine in Advanced (gui-decision.md, 2). 0.5.0 (D-466): the
  // global engine change has one implementation for both entries.
  enginePanel.setSynthesisEngine(settingsManager->getSynthesisEngineType());
  enginePanel.onSynthesisEngineChanged = [this](SynthesisEngineType type)
  { applyGlobalSynthesisEngine(type); };
  enginePanel.getNoteEngine = [this] { return getSelectionNoteEngine(); };
  enginePanel.onNoteEngineChanged = [this](NoteEngine engine)
  { applyNoteEngineToSelection(engine); };
  // Tarea 2 (2026-11-22): el bypass vive en la barra superior.
  toolbar.onBypassClicked = [this] {
    auto *project = getProject();
    applyBypassProcessing(!(project != nullptr && project->isBypassProcessing()));
  };
  enginePanel.setAiResynthesisAvailable(GpuDeviceList::hasGpuInference());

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
  { selectEditorTool(tool); };
  toolbar.onToolSelected = [this](EditorTool tool)
  { selectEditorTool(tool); };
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
    notifyProjectDataChanged();
  };
  toolbar.onGridDivisionSelected = [this](int divisionValue)
  {
    if (!isValidTimelineGridDivisionValue(divisionValue))
      return;
    const auto division = static_cast<TimelineGridDivision>(divisionValue);
    if (auto *project = getProject())
    {
      project->setTimelineGridDivision(division);
      pianoRoll.setTimelineGridDivision(division);
      notifyProjectDataChanged();
    }
    toolbar.setGridSummary(timelineGridDivisionLabel(division));
    refreshEditorChrome();
  };
  toolbar.onEngineClicked = [this] { workspace.showRailPanel("engine", true); };
  toolbar.onToggleLoop = [this](bool enabled)
  {
    if (auto *project = getProject())
    {
      project->setLoopEnabled(enabled);
      const auto &range = project->getLoopRange();
      const bool hasValidRange = range.endSeconds > range.startSeconds;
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
      pianoRoll.repaint();
    }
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
  pianoRoll.onQuantizeTimeMenuRequested = [this](juce::Point<int> screenPoint)
  { showQuantizeTimeMacroMenu(nullptr, screenPoint); };
  pianoRoll.onLevelingMenuRequested = [this](juce::Point<int> screenPoint)
  { showLevelingMacroMenu(nullptr, screenPoint); };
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
  pianoRoll.onNoteSelectedAudition = [this](const Note &note)
  { auditionSelectedNote(note); };
  pianoRoll.onProjectAuditionCancelRequested = [this]()
  {
    cancelSelectionAudition();
    finishPianoKeyAudition();
  };
  pianoRoll.onSelectionAuditionDragStarted = [this]()
  { auditionDragStartedFromSelection(); };
  pianoRoll.onPianoKeyAudition = [this](int midiNote)
  {
    if (settingsManager != nullptr &&
        !settingsManager->getPianoKeyAuditionEnabled())
      return;
    auditionPianoKey(midiNote);
  };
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

  bindProject(getProject());
}

// V3/D-403: keep the track list (name + host colour) and the guide colour rule.
// Moved out of MainComponent.cpp to keep its size ratchet.
void MainComponent::updateTrackList(
    const std::vector<MainViewTrackEntry> &tracks,
    const juce::String &activeKey) {
  viewTracks = tracks;
  activeTrackKey = activeKey;
  // Drop aliases of tracks that disappeared (their key is session-local).
  for (auto it = trackAliases.begin(); it != trackAliases.end();)
  {
    const bool exists = std::any_of(
        tracks.begin(), tracks.end(),
        [&it](const MainViewTrackEntry &track) { return track.key == it->first; });
    it = exists ? std::next(it) : trackAliases.erase(it);
  }
  trackListPanel.setTracks(tracks, activeKey);
  // The effective names feed the "Aplicar" link; republish the guides so the
  // button answers immediately after a rename or a track switch.
  refreshMidiGuideUi();
}

juce::String MainComponent::effectiveTrackName(
    const MainViewTrackEntry &track) const {
  const auto it = trackAliases.find(track.key);
  if (it != trackAliases.end() && it->second.trim().isNotEmpty())
    return it->second.trim();
  return track.name.trim();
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
