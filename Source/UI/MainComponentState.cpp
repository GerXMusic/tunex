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
#include "../Domain/NoteNaming.h"
#include "../Utils/UI/Theme.h"
#include "../Audio/RealtimePitchProcessor.h"
#include "../Models/EngineBlocks.h"
#include "../Audio/IO/MidiExporter.h"
#include "../Models/MidiGuideImporter.h"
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
#include "Components/DarkLookAndFeel.h"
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

// U3 (D-397): second range of the former constructor body, verbatim:
// initial view state from settings, child components, the side rail and the
// inspector, the UI mode and the undo manager.
void MainComponent::constructInitialUiState() {
  LOG("MainComponent: setting up callbacks...");

  // 0.6.4: apply the persisted palette and note spelling before the first
  // paint, not only when the settings overlay is opened.
  if (settingsManager != nullptr)
  {
    NoteNaming::setSolfege(settingsManager->getSolfegeNaming());
    applyUiTheme(settingsManager->getThemeMode(),
                 settingsManager->getAccentHue(),
                 settingsManager->getThemeSaturation(),
                 settingsManager->getThemeContrast(),
                 settingsManager->getThemeBrightness());
  }

  // Initialize view state from settings
  pianoRollView.setOverviewVisible(settingsManager->getOverviewVisible());
  pianoRollView.onOverviewVisibilityChanged = [this](bool visible)
  {
    if (auto *project = getProject())
      project->thumbnailVisible = visible;
    settingsManager->setOverviewVisible(visible);
    settingsManager->saveConfig();
  };
  toolbar.onTrackViewModeChanged = [this](bool track)
  {
    pianoRollView.setTrackViewMode(track);
    toolbar.setTrackViewMode(track);
    settingsManager->setTrackViewMode(track);
    settingsManager->saveConfig();
    if (onTrackViewModeChanged)
      onTrackViewModeChanged(track);
  };
  pianoRoll.setShowDeltaPitch(settingsManager->getShowDeltaPitch());
  pianoRoll.setShowBasePitch(settingsManager->getShowBasePitch());
  pianoRoll.setShowSegmentsDebug(
      settingsManager->getShowSegmentsDebug());
  pianoRoll.setShowGameValuesDebug(
      settingsManager->getShowGameValuesDebug());
  pianoRoll.setShowNoteFramesDebug(
      settingsManager->getShowNoteFramesDebug());
  pianoRoll.setShowUvInterpolationDebug(
      settingsManager->getShowUvInterpolationDebug());
  pianoRoll.setShowActualF0Debug(
      settingsManager->getShowActualF0Debug());
  pianoRoll.setShowCleanedF0Debug(
      settingsManager->getShowCleanedF0Debug());
  pianoRoll.setShowVocoderF0Debug(
      settingsManager->getShowVocoderF0Debug());
  pianoRollView.setShowSegmentsDebug(
      settingsManager->getShowSegmentsDebug());
  dragAuditionEnabled = settingsManager->getLiveAuditionEnabled();
  selectionAuditionEnabled = settingsManager->getSelectionAuditionEnabled();
  toolbar.setAuditionEnabled(dragAuditionEnabled);
  pianoRollView.onAutoZoomRequested = [this]()
  {
    if (auto *project = getProject())
      fitAnalyzedPitchRangeToView(*project, true);
  };
  pianoRoll.onZoomFullRequested = [this] { zoomToFull(); };

  // Add child components - standalone uses menus; plugin instances do not.
#if JUCE_MAC
#else
  if (!isPluginMode() && menuHandler)
  {
    menuBar.setModel(menuHandler.get());
    menuBar.setLookAndFeel(&menuBarLookAndFeel);
    addAndMakeVisible(menuBar);
  }
#endif
  addAndMakeVisible(toolbar);
  addAndMakeVisible(workspace);
  addChildComponent(analysisBackdrop);
  addChildComponent(analysisProgressPopup);

  // Setup workspace with stacked piano roll + overview cards
  workspace.setMainContent(&pianoRollView);
  workspace.getMainCard().setBackgroundColour(juce::Colours::transparentBlack);
  workspace.getMainCard().setBorderColour(juce::Colours::transparentBlack);

  // VariAudio-style inspector: always visible on the left, harmony included,
  // so the one-click harmony buttons never hide behind a panel toggle.
  variAudioInspector.getCurrentProject = [this] { return getProject(); };
  using InspectorParam = PianoRollComponent::InspectorParam;
  variAudioInspector.getParamValue = [this](VariAudioInspector::Param param)
  { return pianoRoll.getInspectorValue(static_cast<InspectorParam>(param)); };
  variAudioInspector.getTargetCount = [this]
  {
    return std::pair<int, bool>{pianoRoll.getInspectorTargetCount(),
                                pianoRoll.inspectorTargetsAreSelection()};
  };
  variAudioInspector.getParamValueMixed = [this](VariAudioInspector::Param param)
  { return pianoRoll.inspectorValueIsMixed(static_cast<InspectorParam>(param)); };
  variAudioInspector.onParamEditBegin = [this](VariAudioInspector::Param param)
  { pianoRoll.beginInspectorEdit(static_cast<InspectorParam>(param)); };
  variAudioInspector.onParamEditValue = [this](float value)
  { pianoRoll.setInspectorEditValue(value); };
  variAudioInspector.onParamEditEnd = [this] { pianoRoll.endInspectorEdit(); };
  variAudioInspector.getNoteEngine = [this]
  { return getSelectionNoteEngine(); };
  variAudioInspector.getEngineStatus =
      [this]() -> std::optional<VariAudioInspector::EngineStatus>
  {
    auto *project = getProject();
    if (project == nullptr)
      return std::nullopt;
    const auto targets = pianoRoll.getInspectorTargets();
    if (targets.empty() || targets.front() == nullptr)
      return std::nullopt;
    const auto &notes = project->getNotes();
    int index = -1;
    for (int i = 0; i < static_cast<int>(notes.size()); ++i)
      if (&notes[static_cast<size_t>(i)] == targets.front())
      {
        index = i;
        break;
      }
    if (index < 0)
      return std::nullopt;
    const auto globalEngine = editorController
                                  ? editorController->getSynthesisEngineType()
                                  : defaultSynthesisEngineType();
    VariAudioInspector::EngineStatus status;
    status.effective = engineBlocks::effectiveEngine(
        notes[static_cast<size_t>(index)], globalEngine);
    if (const auto it = lastRefusedEngineRequests.find(index);
        it != lastRefusedEngineRequests.end())
      status.refusedRequest = it->second;
    return status;
  };
  variAudioInspector.onNoteEngineChanged = [this](NoteEngine engine)
  { applyNoteEngineToSelection(engine); };
  variAudioInspector.onCorrectPitchMacro = [this]
  { applyCorrectPitchMacro(); };
  // M4 v1 (D-242): la fuerza la elige el menu del boton Cuantizar tiempo.
  // D-279: el mismo menu sirve al comando de teclado y al menu contextual.
  variAudioInspector.onQuantizeTimeMenuRequested = [this](juce::Component* anchor)
  { showQuantizeTimeMacroMenu(anchor); };
  variAudioInspector.onLevelingMenuRequested = [this](juce::Component* anchor)
  { showLevelingMacroMenu(anchor); };
  // D-457: split the selected note at its sibilant (one undo).
  variAudioInspector.onSeparateSibilantMacro = [this]
  { pianoRoll.separateSibilantsFromSelection(); };
  // M5 v1 (D-245): silenciar/reactivar la seleccion (o la nota del menu).
  variAudioInspector.onMuteNotesMacro = [this]
  { pianoRoll.muteSelection(); };
  // M5 v2 (D-299): eliminar deja silencio en el tramo de la nota.
  variAudioInspector.onDeleteNotesMacro = [this]
  { pianoRoll.deleteSelection(); };
  variAudioInspector.canGlueTarget = [this](bool next)
  { return pianoRoll.canGlueTarget(next); };
  variAudioInspector.onGlueNoteMacro = [this](bool next)
  { pianoRoll.glueTargetNote(next); };
  variAudioInspector.onSnapModeChanged =
      [this](VariAudioInspector::SnapMode mode)
  {
    pianoRoll.setSnapToSemitoneDrag(mode != VariAudioInspector::SnapMode::Off);
    if (mode != VariAudioInspector::SnapMode::Off)
      pianoRoll.setAbsoluteDragSnap(mode == VariAudioInspector::SnapMode::Absolute);
    parameterPanel.updateGlobalSliders();
    variAudioInspector.refresh();
  };
  variAudioInspector.onShowAllSmartControlsChanged = [this](bool showAll)
  { pianoRoll.setShowAllSmartControls(showAll); };
  variAudioInspector.onDragSnapModeChanged = [this](DragSnapMode mode)
  {
    pianoRoll.setDragSnapMode(mode);
    parameterPanel.updateGlobalSliders();
    notifyProjectDataChanged();
  };
  variAudioInspector.isProjectKeyScope = [this] { return isTrackViewMode(); };
  variAudioInspector.onEditorScaleChanged = [this]
  {
    pianoRoll.refreshScaleFromProject();
    parameterPanel.updateGlobalSliders();
    notifyProjectDataChanged();
  };
  // Melodyne/SynthV rail. The inspector, engine, layers and harmony are
  // drawers; one is open at a time and the canvas is pushed.
  workspace.addRailPanel("notes", "panel.notes", GuiIcon::Notes,
                         &variAudioInspector, 300);
  workspace.addRailPanel("engine", "engine.title", GuiIcon::Engine,
                         &enginePanel, 300);
  // 0.6.4: ONE layers drawer with the three fixed boxes in order: guides,
  // voices (instances), harmony macros. There is no separate harmony drawer.
  layersPanel.setSections(&trackListPanel, &midiGuidePanel, &railHarmonyPanel);
  workspace.addRailPanel("layers", "panel.layers", GuiIcon::Tracks,
                         &layersPanel, 300);
  // D-309: the engine drawer owns the block colours; while it is closed the
  // canvas keeps its usual look and the white sweep.
  workspace.onRailPanelVisibilityChanged =
      [this](const juce::String &id, bool visible)
  {
    if (id == "engine")
      pianoRoll.setEngineViewActive(visible);
    // Opening the unified Layers drawer syncs guides and refreshes rows.
    if (id == "layers" && visible)
    {
      syncLiveMidiGuides();
      refreshMidiGuideUi();
    }
  };
  workspace.getSideRail().onSettingsClicked = [this] { showSettings(); };
  midiGuidePanel.onImportRequested = [this]
  {
    importMidiGuideFromFile();
  };
  midiGuidePanel.onApplyRequested = [this] { applyMidiGuide(); };
  midiGuidePanel.onRemoveRequested = [this] { removeSelectedMidiGuide(); };
  midiGuidePanel.onRevealRequested = [this] { revealMidiGuideInView(); };
  midiGuidePanel.onGhostsToggled = [this](bool visible)
  { setMidiGuideGhostsVisible(visible); };
  // V3/D-403: per-source eye. View state only; it never applies or deletes.
  midiGuidePanel.onGuideVisibilityToggled = [this](int index, bool visible)
  { setMidiGuideVisible(index, visible); };
  // 0.6.4: editing a voice name is display-only; the link with the guides is
  // recomputed at once. The inline editor belongs to the active voice row.
  trackListPanel.onTrackRenamed = [this](const juce::String &key,
                                          const juce::String &name)
  {
    trackAliases[key] = name.trim();
    refreshMidiGuideUi();
  };
  midiGuidePanel.onSelectionChanged = [this](int index)
  { setMidiGuideSelected(index); };
  // 0.6.4: the guide alias is stored in the document guide and survives save.
  midiGuidePanel.onGuideRenamed = [this](int index, const juce::String &name)
  {
    const auto &snapshot = midiGuideStore->publish();
    if (snapshot == nullptr || index < 0 || index >= snapshot->guideCount())
      return;
    const auto id = snapshot->guides[static_cast<size_t>(index)].id;
    if (midiGuideStore->setDisplayAlias(id.toStdString(), name.toStdString()))
      refreshMidiGuideUi();
  };
  railHarmonyPanel.getCurrentProject = [this] { return getProject(); };
  railHarmonyPanel.onHarmonyRequested =
      [this](HarmonyUtils::Interval interval, bool up)
  { return pianoRoll.applyHarmonyInterval(interval, up); };
  workspace.showRailPanel("notes", true);
  // V6/D-407: the colour switch lives in the layers panel and governs both of
  // its sections; the guide rows are republished so they follow it too.
  layersPanel.setUseDawTrackColour(settingsManager->getUseDawTrackColour());
  layersPanel.onUseDawTrackColourChanged = [this](bool use)
  {
    settingsManager->setUseDawTrackColour(use);
    settingsManager->saveConfig();
    refreshMidiGuideUi();
    // Pinned notes are outlined in the track colour; redraw them.
    if (onTrackColourModeChanged)
      onTrackColourModeChanged();
  };

  // Configure toolbar for plugin mode
  if (isPluginMode())
    toolbar.setPluginMode(true);
  toolbar.setTransportEnabled(isPluginMode());
  editorUiMode = (settingsManager != nullptr && settingsManager->getAdvancedEditorMode())
                     ? EditorUiMode::Advanced
                     : EditorUiMode::Basic;
  toolbar.setUiMode(editorUiMode);
  workspace.setEditorMode(editorUiMode);
  pianoRollView.setEditorMode(editorUiMode);
  enginePanel.setEditorMode(editorUiMode);
  variAudioInspector.setEditorMode(editorUiMode);
  refreshEditorChrome();

  // Set undo manager for piano roll
  pianoRoll.setUndoManager(undoManager);
  parameterPanel.setUndoManager(undoManager);
  parameterPanel.setPluginMode(isPluginMode());
  parameterPanel.setUiBrightness(settingsManager->getUiBrightnessPercent());
  applyUiBrightness(settingsManager->getUiBrightnessPercent());
  parameterPanel.setWaveformHeight(
      settingsManager->getWaveformHeightPercent());
  pianoRollView.setWaveformVisualGain(
      static_cast<float>(settingsManager->getWaveformHeightPercent() / 100.0));

  // 0.6.5 (D-531): every standard JUCE control in the editor inherits the
  // shared theme LookAndFeel; changing the theme then restyles them in place.
  // Apply the persisted theme now: constructing the child widgets happened
  // before applyUiTheme() above, so some had snapshotted dark colours.
  setLookAndFeel(&DarkLookAndFeel::getInstance());
  refreshEditorTheme();
}

