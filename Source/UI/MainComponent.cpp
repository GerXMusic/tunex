#include "Main/DeferredRenderQueue.h"
#include "MainComponent.h"
#include "GpuDeviceList.h"
#include "AraViewFocusPolicy.h"
#include "CursorFollowPolicy.h"
#include "HostTimelineStatePolicy.h"
#include "../Plugin/AraDiagnostics.h"
#include "Dialogs/AboutDialog.h"
#include "Main/EditorTooltip.h"
#include "Main/ExportController.h"
#include "Main/ExportHelper.h"
#include "Main/FileDropController.h"
#include "Main/MacMenuIconHelper.h"
#include "Components/DarkLookAndFeel.h"
#include "Components/UiBrightnessEffect.h"
#include "../Audio/RealtimePitchProcessor.h"
#include "../Audio/Synthesis/EngineBlocks.h"
#include "../Audio/IO/MidiExporter.h"
#include "../Audio/IO/MidiGuideImporter.h"
#include "../Models/ProjectSerializer.h"
#include "../Models/MidiGuideRegionScope.h"
#include "../Models/GuideApplicationPlan.h"
#include "MidiGuideReveal.h"
#include "PianoRoll/TempoGridView.h"
#include "../Utils/AppLogger.h"
#include "../Utils/NotePitch.h"
#include "../Utils/PitchCurveProcessor.h"
#include "../Utils/Constants.h"
#include "../Utils/ScaleUtils.h"
#include "../Utils/UI/Theme.h"
#include "../Utils/Localization.h"
#include "../Utils/OnnxRuntime.h"
#include "../Utils/OnnxRuntimeLoader.h"
#include "../Utils/PlatformPaths.h"
#include "../Utils/SHA256Utils.h"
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

namespace
{
// Defined further down, next to the guide UI code; declared here because the
// local channel (guide_debug) is defined above it.
const HostTempoMap &activeTempoMapForGuide(
    const std::shared_ptr<const HostTempoMap> &hostTempoMap,
    const HostTempoMap &fallback);

juce::File getMcpControlDirectory()
{
  auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("tunex-mcp");
  dir.createDirectory();
  return dir;
}

bool writeMcpJsonAtomically(const juce::File &file, const juce::var &value)
{
  const auto temporary = file.getSiblingFile(file.getFileName() + ".tmp");
  if (!temporary.replaceWithText(juce::JSON::toString(value)))
    return false;
  if (file.existsAsFile())
    file.deleteFile();
  return temporary.moveFileTo(file);
}

} // namespace

MainComponent::MainComponent(bool enableAudioDevice)
    : enableAudioDeviceFlag(enableAudioDevice), pianoRollView(pianoRoll)
{
  // Without the bundled ONNX Runtime analysis is off (see OnnxRuntime.h).
  // Say so when the first editor opens (or analysis is first attempted).
  if (!OnnxRuntime::isAvailable())
    OnnxRuntime::showUnavailableMessageOnce();

  LOG("MainComponent: constructor start");
  setSize(WindowSizing::kDefaultWidth, WindowSizing::kDefaultHeight);
  setOpaque(true); // Required for native title bar

  tooltipWindow = getEditorTooltipWindow();

  LOG("MainComponent: creating core components...");
  // Initialize components
  if (enableAudioDeviceFlag)
  {
    ownedEditorController = std::make_unique<EditorController>(true);
    editorController = ownedEditorController.get();
    if (auto *project = editorController->getProject())
      project->setTimelineDisplayMode(TimelineDisplayMode::Time);

  }
  juce::Component::SafePointer<MainComponent> safeThis(this);
  resampledLoopAudition = std::make_unique<ResampledLoopAudition>(
      [safeThis](juce::AudioBuffer<float> preview) mutable
      {
        if (!safeThis || preview.getNumSamples() == 0 ||
            !safeThis->noteDragAuditionActive)
          return;
        double auditionSampleRate = SAMPLE_RATE;
        if (auto *project = safeThis->getProject())
          auditionSampleRate = project->getAudioData().sampleRate > 0
              ? static_cast<double>(project->getAudioData().sampleRate)
              : auditionSampleRate;
        constexpr auto source = AuditionOutput::Source::DraggedSegment;
        if (safeThis->isPluginMode() &&
            !safeThis->noteDragAuditionBackendPreviewStarted)
        {
          // Start the host/ARA preview using the established transport path.
          // The loop below then replaces that path's source with the
          // resampled audition buffer.
          if (auto *project = safeThis->getProject())
            safeThis->auditionOutput.startHostPreview(
                source, *project, safeThis->noteDragAuditionStartFrame,
                safeThis->noteDragAuditionEndFrame);
          safeThis->noteDragAuditionBackendPreviewStarted = true;
        }
        // Whole segment, repeated from its start until mouse up.
        safeThis->auditionOutput.playLoop(source, preview, auditionSampleRate,
                                          /*wholeSegment*/ true);
      });
  auditionOutput.setEngine(
      [safeThis]() -> AudioEngine *
      {
        return safeThis && safeThis->editorController
                   ? safeThis->editorController->getAudioEngine()
                   : nullptr;
      },
      [safeThis] { return safeThis && safeThis->isPluginMode(); });
  // What each source does when another one (stopSound false) or a transport
  // command (stopSound true) takes the output.
  auditionOutput.setOnTakenOver(AuditionOutput::Source::DraggedSegment,
                                [safeThis](bool stopSound)
                                {
                                  if (safeThis)
                                    safeThis->abandonDragAudition(stopSound);
                                });
  auditionOutput.setOnTakenOver(AuditionOutput::Source::PianoKey,
                                [safeThis](bool stopSound)
                                {
                                  if (!safeThis)
                                    return;
                                  if (stopSound)
                                    safeThis->finishPianoKeyAudition();
                                  else // the new loop replaced the tone
                                    safeThis->pianoKeyAuditionActive = false;
                                });
  auditionOutput.setOnTakenOver(AuditionOutput::Source::RegionPreview,
                                [safeThis](bool)
                                {
                                  if (safeThis)
                                    safeThis->finishPreviewRegion(false);
                                });
  if (!isPluginMode())
  {
    ownedUndoManager = std::make_unique<PitchUndoManager>(100);
    undoManager = ownedUndoManager.get();
  }
  commandManager = std::make_unique<juce::ApplicationCommandManager>();
  if (undoManager)
  {
    undoManager->onHistoryChanged = [this]()
    {
      if (commandManager)
        commandManager->commandStatusChanged();
      toolbar.setUndoRedoEnabled(undoManager && undoManager->canUndo(),
                                 undoManager && undoManager->canRedo());
    };
  }

  // Initialize new modular components
  fileManager = std::make_unique<AudioFileManager>();
  settingsManager = std::make_unique<SettingsManager>();
  fileDropController = std::make_unique<FileDropController>(*this);
  uiBrightnessEffect = std::make_unique<UiBrightnessEffect>();
  if (!isPluginMode())
    menuHandler = std::make_unique<MenuHandler>();

  LOG("MainComponent: loading ONNX models...");
  if (editorController)
  {
    editorController->setPitchDetectorType(
        settingsManager->getPitchDetectorType());
    editorController->setSynthesisEngineType(
        settingsManager->getSynthesisEngineType());
    editorController->setDeviceConfig(settingsManager->getDevice(),
                                      settingsManager->getGPUDeviceId());
    editorController->reloadInferenceModels(false);
  }

  LOG("MainComponent: wiring up components...");
  fileDropController->setRecentFiles(settingsManager->getRecentFiles());
  if (menuHandler)
  {
    menuHandler->setUndoManager(undoManager);
    menuHandler->setCommandManager(commandManager.get());
    menuHandler->setPluginMode(false);
    refreshRecentFilesMenu();
    menuHandler->setOnRecentFileSelected(
        [this](const juce::File &file)
        { openRecentFile(file); });
  }
  settingsManager->setVocoder(editorController ? editorController->getVocoder()
                                               : nullptr);

  // Load vocoder settings
  settingsManager->applySettings();

  LOG("MainComponent: initializing audio device...");
  // Initialize audio (standalone app only)
  if (auto *audioEngine = editorController
                              ? editorController->getAudioEngine()
                              : nullptr)
    audioEngine->initializeAudio(
        settingsManager->getAudioDeviceState(),
        settingsManager->getFollowSystemAudioOutput());
  LOG("MainComponent: audio initialized");

  LOG("MainComponent: setting up callbacks...");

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
  toolbar.setAuditionEnabled(dragAuditionEnabled);
  pianoRollView.onAutoZoomRequested = [this]()
  {
    if (auto *project = getProject())
      fitAnalyzedPitchRangeToView(*project);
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
  // Melodyne/SynthV rail. The inspector, engine, tracks, harmony and MIDI
  // guide are drawers; one is open at a time and the canvas is pushed.
  workspace.addRailPanel("notes", "panel.notes", GuiIcon::Notes,
                         &variAudioInspector, 300);
  workspace.addRailPanel("engine", "engine.title", GuiIcon::Engine,
                         &enginePanel, 300);
  workspace.addRailPanel("tracks", "panel.tracks", GuiIcon::Tracks,
                         &trackListPanel, 300);
  workspace.addRailPanel("harmony", "harmony.title", GuiIcon::Harmony,
                         &railHarmonyPanel, 300);
  workspace.addRailPanel("midi", "panel.midi_guides", GuiIcon::MidiGuide,
                         &midiGuidePanel, 300);
  // D-309: the engine drawer owns the block colours; while it is closed the
  // canvas keeps its usual look and the white sweep.
  workspace.onRailPanelVisibilityChanged =
      [this](const juce::String &id, bool visible)
  {
    if (id == "engine")
      pianoRoll.setEngineViewActive(visible);
    // D-311: the drawer list and the ghosts are rebuilt when the user opens
    // the guides panel, so an imported project shows them without extra work.
    if (id == "midi" && visible)
    {
      syncLiveMidiGuides();
      refreshMidiGuideUi();
    }
  };
  workspace.setRailPanelAvailable("tracks", false); // ARA only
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
  midiGuidePanel.onSelectionChanged = [this](int index)
  { setMidiGuideSelected(index); };
  railHarmonyPanel.getCurrentProject = [this] { return getProject(); };
  railHarmonyPanel.onHarmonyRequested =
      [this](HarmonyUtils::Interval interval, bool up)
  { return pianoRoll.applyHarmonyInterval(interval, up); };
  workspace.showRailPanel("notes", true);
  workspace.setRailPanelAvailable("tracks", isPluginMode());
  trackListPanel.setUseDawTrackColour(settingsManager->getUseDawTrackColour());
  trackListPanel.onUseDawTrackColourChanged = [this](bool use)
  {
    settingsManager->setUseDawTrackColour(use);
    settingsManager->saveConfig();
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
    workspace.showRailPanel("tracks", visible);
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

  // Setup audio engine callbacks
  if (auto *audioEngine = editorController
                              ? editorController->getAudioEngine()
                              : nullptr)
  {
    juce::Component::SafePointer<MainComponent> safeThis(this);

    audioEngine->setPositionCallback([safeThis](double position)
                                     {
      if (safeThis == nullptr)
        return;
      // Throttle cursor updates - store position and let timer handle it
      safeThis->pendingCursorTime.store(position);
      safeThis->hasPendingCursorUpdate.store(true); });

    audioEngine->setFinishCallback([safeThis]()
                                   {
      if (safeThis == nullptr)
        return;
      safeThis->isPlaying = false;
      safeThis->toolbar.setPlaying(false);
      safeThis->pianoRoll.setPlaybackActive(false);
      // With Auto Scroll off, don't jump the view back to the start.
      safeThis->seek(0.0, safeThis->toolbar.isFollowPlayback()); });
  }

  // Set initial project
  pianoRoll.setProject(getProject());
  pianoRollView.setProject(getProject());

  // Register commands with the command manager
  commandManager->registerAllCommandsForTarget(this);
  commandManager->setFirstCommandTarget(this);

  if (menuHandler)
    menuHandler->setApplicationCommandManagerToWatch(commandManager.get());

#if JUCE_MAC
  if (!isPluginMode() && menuHandler)
  {
    macExtraAppleMenuItems = menuHandler->getMacExtraAppleMenu();
    juce::MenuBarModel::setMacMainMenu(menuHandler.get(), &macExtraAppleMenuItems);
    MacMenuIconHelper::applySettingsMenuIcon(TR("command.settings"));
  }
#endif

  // Add command manager key mappings as a KeyListener
  // This enables automatic keyboard shortcut dispatch
  addKeyListener(commandManager->getKeyMappings());
  setWantsKeyboardFocus(true);

  // Load config
  if (enableAudioDeviceFlag)
    settingsManager->loadConfig();

  LOG("MainComponent: starting timer...");
  // Start timer for UI updates
  startTimerHz(60);
  writeMcpJsonAtomically(
      getMcpControlDirectory().getChildFile("instance_" + mcpInstanceId + ".json"),
      juce::var(new juce::DynamicObject()));

  LOG("MainComponent: constructor complete");
}

void MainComponent::showAboutPopup()
{
  showAboutDialog(this);
}

void MainComponent::bindBackendController(EditorController *controller)
{
  if (!isPluginMode())
    return;

  editorController = controller;

  if (settingsManager)
  {
    settingsManager->setVocoder(editorController
                                    ? editorController->getVocoder()
                                    : nullptr);
    if (editorController)
    {
      editorController->setPitchDetectorType(
          settingsManager->getPitchDetectorType());
      editorController->setSynthesisEngineType(
          settingsManager->getSynthesisEngineType());
      editorController->setDeviceConfig(settingsManager->getDevice(),
                                        settingsManager->getGPUDeviceId());
      if (!editorController->isSelectedPitchDetectorLoaded())
        editorController->reloadInferenceModels(false);
      settingsManager->applySettings();
      refreshRenderDeviceOptions();
    }
  }

  auto *project = getProject();
  applyProjectSynthesisEngine();
  pianoRoll.setProject(project);
  pianoRollView.setProject(project);
  parameterPanel.setProject(project);
  if (project)
  {
    toolbar.setTotalTime(project->getAudioData().getDuration());
    toolbar.setLoopEnabled(project->getLoopRange().enabled);
  }
  refreshEditorChrome();
}

void MainComponent::bindUndoManager(PitchUndoManager *manager)
{
  if (!isPluginMode())
    return;

  if (undoManager)
    undoManager->onHistoryChanged = nullptr;

  undoManager = manager;
  pianoRoll.setUndoManager(undoManager);
  parameterPanel.setUndoManager(undoManager);

  if (undoManager)
  {
    juce::Component::SafePointer<MainComponent> safeThis(this);
    undoManager->onHistoryChanged = [safeThis]()
    {
      if (safeThis == nullptr)
        return;

      if (safeThis->commandManager)
        safeThis->commandManager->commandStatusChanged();
      safeThis->toolbar.setUndoRedoEnabled(
          safeThis->undoManager && safeThis->undoManager->canUndo(),
          safeThis->undoManager && safeThis->undoManager->canRedo());
    };
  }

  if (commandManager)
    commandManager->commandStatusChanged();
  toolbar.setUndoRedoEnabled(undoManager && undoManager->canUndo(),
                             undoManager && undoManager->canRedo());
}

std::unique_ptr<Project>
MainComponent::exchangeProject(std::unique_ptr<Project> newProject)
{
  if (!isPluginMode() || editorController == nullptr)
    return newProject;

  // D-180: measurement only.
  const double exchangeStartMs = nowMs();
  const bool incomingProject = newProject != nullptr;

  auto previousProject = editorController->takeProject();
  editorController->setProject(std::move(newProject));

  auto *project = getProject();
  applyProjectSynthesisEngine();
  pianoRoll.setProject(project);
  // R5b/D-356: the guide list is the DOCUMENT's now, so switching item keeps
  // it. What this refresh does is adopt the new Project's legacy cache (once)
  // and re-map the ghosts with the offset the new item publishes.
  importLegacyMidiGuides();
  refreshMidiGuideUi();
  pianoRollView.setProject(project);
  parameterPanel.setProject(project);
  if (project)
  {
    toolbar.setTotalTime(project->getAudioData().getDuration());
    toolbar.setTransportEnabled(true);
    toolbar.setLoopEnabled(project->getLoopRange().enabled);
    applyCachedHostLoopRange();
    if (pitchnet::shouldFitPitchRange(!project->getNotes().empty(),
                                     hasAnalyzedProject()) &&
        !regionActivationFromCanvas)
      fitAnalyzedPitchRangeToView(*project);
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
    ARA_DIAG("exchangeProject notes=" +
             juce::String(static_cast<int>(project->getNotes().size())) +
             " waveform=" +
             juce::String(project->getAudioData().waveform.getNumSamples()) +
             " analyzed=" + (hasAnalyzedProject() ? "1" : "0") +
             " regionFromCanvas=" + (regionActivationFromCanvas ? "1" : "0") +
             " trackView=" + (pianoRoll.isTrackViewMode() ? "1" : "0"));
#endif
  }

  refreshEditorChrome();
  // D-180-R3: if the cursor was seeded before this bind, reveal it with the
  // pps/width available now. Do not clear the flag: focus and the first paint
  // may still run before the final zoom settles.
  if (incomingProject && pendingOpenCursorReveal)
  {
    const double openCursor = pianoRoll.getCursorTime();
    const int openWidth = pianoRoll.getVisibleContentWidth();
    const double openPps =
        static_cast<double>(pianoRoll.getPixelsPerSecond());
    if (!isPlaying && openCursor > 0.01 && openWidth > 0 && openPps > 0.0)
      pianoRoll.setScrollX(pitchnet::scrollXToRevealCursor(
          openCursor, pianoRoll.getScrollX(), openPps, openWidth,
          pianoRoll.getTimelineStart(), pianoRoll.getTimelineDuration()));
  }
  repaint();

  // D-180: measurement only. The project is bound now; the timer reports the
  // first paint after this point.
  if (incomingProject)
  {
    latencyTrace.selectionBoundMs = nowMs();
    latencyTrace.selectionPaintBase = pianoRoll.getPaintCount();
    latencyTrace.selectionScrollAtBound = pianoRoll.getScrollX();
  }
  latencyTrace.lastExchangeMs = nowMs() - exchangeStartMs;
  latencyTrace.maxExchangeMs =
      std::max(latencyTrace.maxExchangeMs, latencyTrace.lastExchangeMs);
  return previousProject;
}

MainViewViewportState MainComponent::getViewportState() const
{
  MainViewViewportState state;
  state.scrollX = pianoRoll.getScrollX();
  state.scrollY = pianoRoll.getScrollY();
  state.pixelsPerSecond = pianoRoll.getPixelsPerSecond();
  state.pixelsPerSemitone = pianoRoll.getPixelsPerSemitone();
  state.valid = true;
  return state;
}

void MainComponent::restoreViewportState(
    const MainViewViewportState &state)
{
  if (!state.valid)
    return;

  pianoRoll.setPixelsPerSecond(state.pixelsPerSecond, false);
  pianoRoll.setPixelsPerSemitone(state.pixelsPerSemitone, 0.0f);
  pianoRoll.setScrollX(state.scrollX);
  pianoRoll.setScrollY(state.scrollY);
  toolbar.setZoom(pianoRoll.getPixelsPerSecond());
  pianoRollView.refreshOverview();
}

void MainComponent::reloadInferenceModels(bool async)
{
  if (!settingsManager || !editorController)
    return;

  editorController->setDeviceConfig(settingsManager->getDevice(),
                                    settingsManager->getGPUDeviceId());
  editorController->reloadInferenceModels(async);
}

void MainComponent::refreshRenderDeviceOptions()
{
  if (settingsManager == nullptr)
    return;

  const auto executionDevice = settingsManager->getDevice();
  parameterPanel.setRenderDeviceOptions(
      GpuDeviceList::getDeviceNames(executionDevice),
      settingsManager->getGPUDeviceId());
  enginePanel.setDeviceOptions(GpuDeviceList::getDeviceNames(executionDevice),
                               settingsManager->getGPUDeviceId());
}

bool MainComponent::isInferenceBusy() const
{
  if (isLoadingAudio.load())
    return true;
  if (editorController && editorController->isLoading())
    return true;
  if (editorController && editorController->isInferenceBusy())
    return true;
  return false;
}

MainComponent::~MainComponent()
{
  setComponentEffect(nullptr);
  // A drag audition may still be sounding if the editor closes mid-drag; the
  // host preview path must be released while its callbacks are still valid.
  cancelDraggedNoteAudition();
  finishPianoKeyAudition();
  noteDragAuditionActive = false;
  resampledLoopAudition.reset();
#if JUCE_MAC
  if (!isPluginMode() && menuHandler)
    juce::MenuBarModel::setMacMainMenu(nullptr);
#else
  if (!isPluginMode() && menuHandler)
  {
    menuBar.setModel(nullptr);
    menuBar.setLookAndFeel(nullptr);
  }
#endif
  removeKeyListener(commandManager->getKeyMappings());
  stopTimer();
  getMcpControlDirectory().getChildFile("instance_" + mcpInstanceId + ".json")
      .deleteFile();

  if (auto *audioEngine = editorController
                              ? editorController->getAudioEngine()
                              : nullptr)
  {
    audioEngine->clearCallbacks();
    audioEngine->shutdownAudio();
  }

  if (enableAudioDeviceFlag)
    settingsManager->saveConfig();
}

juce::Point<int> MainComponent::getSavedWindowSize() const
{
  if (settingsManager)
    return {settingsManager->getWindowWidth(),
            settingsManager->getWindowHeight()};
  return {WindowSizing::kDefaultWidth, WindowSizing::kDefaultHeight};
}

void MainComponent::paint(juce::Graphics &g)
{
  g.fillAll(APP_COLOR_BACKGROUND);
}

void MainComponent::paintOverChildren(juce::Graphics &g)
{
  if (settingsOverlay != nullptr && settingsOverlay->isVisible())
    return;

  constexpr int scrollBarWidth = 8;
  const int y = toolbar.getBottom();
  if (y >= getHeight())
    return;

  const int viewLeft = workspace.getX() + workspace.getMainViewX();
  const int viewRight = workspace.getX() + workspace.getMainViewRight();
  g.setColour(juce::Colour(0xFF3C3C3Cu));
  g.fillRect(viewLeft, y, juce::jmax(0, viewRight - scrollBarWidth - viewLeft), 1);
}

void MainComponent::resized()
{
  // D-180-R: measurement only. Capture the scroll and cursor before the layout
  // runs; the setters below can clamp it.
  const bool traceResize =
      getProject() != nullptr && getWidth() > 0 && getHeight() > 0;
  const double resizeScrollBefore =
      traceResize ? pianoRoll.getScrollX() : 0.0;
  const double resizeCursor = traceResize ? pianoRoll.getCursorTime() : 0.0;
  const bool resizeCursorVisibleBefore =
      traceResize && cursorIsVisible(resizeCursor);
  const double resizePpsBefore =
      traceResize ? pianoRoll.getPixelsPerSecond() : 0.0;
  const double resizeDurationBefore =
      traceResize ? pianoRoll.getTimelineDuration() : 0.0;
  const int resizeVisibleWidthBefore =
      traceResize ? pianoRoll.getVisibleContentWidth() : 0;

  if (auto *project = getProject(); project && getWidth() > 0 && getHeight() > 0)
  {
    project->uiWidth = getWidth();
    project->uiHeight = getHeight();
  }
  auto bounds = getLocalBounds();

#if !JUCE_MAC
  // Menu bar at top for non-mac platforms
  if (!isPluginMode() && menuHandler)
    menuBar.setBounds(bounds.removeFromTop(24));
#endif

  // Toolbar
  toolbar.setBounds(bounds.removeFromTop(60));

  // Workspace takes remaining space (includes piano roll, panels, and sidebar)
  const double layoutScrollBefore = pianoRoll.getScrollX();
  const double layoutPpsBefore =
      static_cast<double>(pianoRoll.getPixelsPerSecond());
  const double layoutDurationBefore = pianoRoll.getTimelineDuration();
  const int layoutVisibleWidthBefore = pianoRoll.getVisibleContentWidth();
  workspace.setBounds(bounds);
  latencyTrace.lastLayoutScrollBefore = layoutScrollBefore;
  latencyTrace.lastLayoutScrollAfter = pianoRoll.getScrollX();
  latencyTrace.lastLayoutPpsBefore = layoutPpsBefore;
  latencyTrace.lastLayoutDurationBefore = layoutDurationBefore;
  latencyTrace.lastLayoutVisibleWidthBefore = layoutVisibleWidthBefore;
  ++latencyTrace.layoutCount;

  if (settingsOverlay)
    settingsOverlay->setBounds(getLocalBounds());

  analysisBackdrop.setBounds(getLocalBounds());
  analysisProgressPopup.setBounds(getLocalBounds().withSizeKeepingCentre(399, 98));

  if (enableAudioDeviceFlag && settingsManager)
    settingsManager->setWindowSize(getWidth(), getHeight());

  if (hasPendingTimelineFocus)
  {
    const double start = pendingTimelineFocusStart;
    const double end = pendingTimelineFocusEnd;
    hasPendingTimelineFocus = false;
    focusTimelineRange(start, end);
  }

  if (hasPendingPitchFit)
    if (auto *project = getProject())
    {
      hasPendingPitchFit = false;
      fitAnalyzedPitchRangeToView(*project);
    }

  // D-180-R3: re-apply with the layout's final pps/width. The flag stays set
  // until a paint actually shows the cursor.
  if (pendingOpenCursorReveal && getProject() != nullptr && !isPlaying)
  {
    const double openCursor = pianoRoll.getCursorTime();
    const int openWidth = pianoRoll.getVisibleContentWidth();
    const double openPps =
        static_cast<double>(pianoRoll.getPixelsPerSecond());
    if (openCursor > 0.01 && openWidth > 0 && openPps > 0.0)
      pianoRoll.setScrollX(pitchnet::scrollXToRevealCursor(
          openCursor, pianoRoll.getScrollX(), openPps, openWidth,
          pianoRoll.getTimelineStart(), pianoRoll.getTimelineDuration()));
  }


  if (traceResize)
  {
    const bool firstResize = latencyTrace.resizeCount == 0;
    ++latencyTrace.resizeCount;
    latencyTrace.lastResizeAtMs = nowMs();
    latencyTrace.lastResizeScrollBefore = resizeScrollBefore;
    latencyTrace.lastResizeScrollAfter = pianoRoll.getScrollX();
    latencyTrace.lastResizeCursor = resizeCursor;
    latencyTrace.lastResizeCursorVisibleBefore = resizeCursorVisibleBefore;
    latencyTrace.lastResizeCursorVisibleAfter =
        cursorIsVisible(resizeCursor);
    latencyTrace.lastResizeWidth = getWidth();
    latencyTrace.lastResizeHeight = getHeight();
    if (firstResize)
    {
      latencyTrace.firstResizeScrollBefore = resizeScrollBefore;
      latencyTrace.firstResizeScrollAfter = pianoRoll.getScrollX();
      latencyTrace.firstResizeCursorVisibleBefore =
          resizeCursorVisibleBefore;
      latencyTrace.firstResizeCursorVisibleAfter =
          latencyTrace.lastResizeCursorVisibleAfter;
      latencyTrace.firstResizeWidth = getWidth();
      latencyTrace.firstResizePps = resizePpsBefore;
      latencyTrace.firstResizeDuration = resizeDurationBefore;
      latencyTrace.firstResizeVisibleWidth = resizeVisibleWidthBefore;
    }
  }
}

void MainComponent::mouseDown(const juce::MouseEvent &e)
{
  juce::ignoreUnused(e);
}

void MainComponent::mouseDrag(const juce::MouseEvent &e)
{
  juce::ignoreUnused(e);
}

void MainComponent::mouseDoubleClick(const juce::MouseEvent &e)
{
  juce::ignoreUnused(e);
}

void MainComponent::pollMcpControl()
{
  jassert(juce::MessageManager::getInstance()->isThisTheMessageThread());
  const auto now = juce::Time::getMillisecondCounter();
  if (now - mcpLastPollMs < 100)
    return;
  mcpLastPollMs = now;

  auto *project = getProject();
  if ((renderState.mcpRenderPending && now - mcpLastHeartbeatMs >= 100) ||
      now - mcpLastHeartbeatMs >= 1000)
  {
    mcpLastHeartbeatMs = now;
    auto instance = new juce::DynamicObject();
    instance->setProperty("instance_id", mcpInstanceId);
    instance->setProperty("plugin_editor_open", true);
    instance->setProperty("project_loaded", project != nullptr);
    instance->setProperty("project_notes", project
        ? static_cast<int>(project->getNotes().size()) : 0);
    instance->setProperty("render_pending", renderState.mcpRenderPending);
    instance->setProperty("render_generation", static_cast<int>(renderState.generation));
    // D-266 (T6): estado unico derivado y datos del pase en vuelo.
    instance->setProperty("render_phase",
                          RenderState::phaseName(renderState.phase()));
    instance->setProperty("pass_revision",
                          static_cast<juce::int64>(renderState.passRevision));
    instance->setProperty("pass_start_frame", renderState.passStartFrame);
    instance->setProperty("pass_end_frame", renderState.passEndFrame);
    instance->setProperty("edit_scheduled", renderState.editRenderScheduled);
    instance->setProperty("edit_in_flight", renderState.editRenderInFlight);
    instance->setProperty("flush_chain_active", renderState.flushChainActive);
    instance->setProperty("deferred_pending", renderState.deferredRenderPending);
    // D-285/2: por que sigue sucio. Sin esto, un estado `Dirty` sin nada en
    // vuelo obliga a adivinar cual de las dos marcas queda puesta.
    instance->setProperty("dirty_notes", project ? project->hasDirtyNotes() : false);
    instance->setProperty("f0_dirty", project ? project->hasF0DirtyRange() : false);
    instance->setProperty("deferred_blocks", deferredRenders.dirtyBlockCount());
    instance->setProperty("dirty_revision",
                          static_cast<juce::int64>(dirtyRevision));
    // D-287: revision que representa el audio publicado. Si es menor que
    // `dirty_revision`, el audio va por detras del modelo; el catch-up lo
    // vuelve a pedir y este par lo deja medido en vez de oido.
    instance->setProperty("published_revision",
                          static_cast<juce::int64>(publishedRevision));
    instance->setProperty("audio_stale", publishedRevision < dirtyRevision);
    // D-290: pases de la cadena para esta revision. Si llega al tope, el editor
    // suelta la cadena en vez de re-lanzarse sin fin.
    instance->setProperty("chain_passes",
                          chainPassesRevision == dirtyRevision
                              ? chainPassesForRevision
                              : 0);
    // D-291: pases que tuvieron que escribirse por nota porque el commit por
    // bloque salia vacio (override obsoleto). Si sube, el recorrido D-197 pide
    // un rango que ya no cubre ninguna nota sucia.
    instance->setProperty("fallback_commits",
                          IncrementalSynthesizer::getFallbackCommitCount());
    instance->setProperty("last_retry_revision",
                          static_cast<juce::int64>(lastRetryRevision));
    instance->setProperty("retry_attempts", retryAttemptsForRevision);
    // D-285/2 y D-286: cuanto se desvia la BASE del centro de cada nota
    // (semitonos). Si no es ~0, la base quedo desfasada y se ve la curva en
    // otro sitio que las notas. La vibracion del delta no cuenta.
    instance->setProperty("curve_vs_notes_st",
                          project ? project->maxCurveNotesDisagreement() : 0.0f);
    instance->setProperty("curve_repair_attempts", curveRepairAttempts);
    // D-285/3: ultimo gesto del historial. Si la curva se desfasa, esto dice
    // cual fue el gesto que lo hizo sin tener que adivinarlo.
    instance->setProperty("undo_name",
                          undoManager ? undoManager->getUndoName() : juce::String());
    instance->setProperty("redo_name",
                          undoManager ? undoManager->getRedoName() : juce::String());
    // D-266: invariante de reposo del lado de la UI. `backendFlushActive`
    // vive en el procesador (PluginProcessor) y no es visible desde aqui: se
    // verifica por la traza de D-264, no por este canal. Se publica aparte
    // `flush_chain_active`, que es el flush de la UI.
    instance->setProperty("quiescent",
                          renderState.isQuiescent(project ? project->hasDirtyNotes() : false,
                                                  project ? project->hasF0DirtyRange() : false,
                                                  false));
    // D-174: read the engine this instance will render with. The document
    // value is what survives save/reopen; "none" means it follows the shared
    // preference (legacy document).
    instance->setProperty(
        "synthesis_engine",
        synthesisEngineTypeToString(editorController
                                        ? editorController->getSynthesisEngineType()
                                        : defaultSynthesisEngineType()));
    const auto documentEngine =
        project != nullptr ? project->getSynthesisEngine() : std::nullopt;
    instance->setProperty(
        "document_synthesis_engine",
        documentEngine ? synthesisEngineTypeToString(*documentEngine)
                       : juce::String("none"));
    writeMcpJsonAtomically(
        getMcpControlDirectory().getChildFile("instance_" + mcpInstanceId + ".json"),
        juce::var(instance));
  }

  const auto dir = getMcpControlDirectory();
  const auto requests = dir.findChildFiles(juce::File::findFiles, false,
                                            "request_*.json");
  for (const auto &requestFile : requests)
  {
    const auto request = juce::JSON::parse(requestFile.loadFileAsString());
    if (!request.isObject() || request.getProperty("target_instance", "").toString() != mcpInstanceId)
      continue;

    const auto requestId = request.getProperty("request_id", "").toString();
    if (requestId.isEmpty() || requestId.containsAnyOf("/\\:*?\"<>|"))
      continue;
    auto response = new juce::DynamicObject();
    response->setProperty("request_id", requestId);
    response->setProperty("instance_id", mcpInstanceId);
    response->setProperty("ok", false);

    const auto command = request.getProperty("command", "").toString();
    // T1: despacho por tabla. Nombres, JSON, errores y undo no cambian.
    struct McpCommandEntry
    {
      const char *name;
      void (MainComponent::*handler)(McpCommandContext &);
      bool requiresProject;
    };
    static const McpCommandEntry kMcpCommands[] = {
      {"list_notes", &MainComponent::handleMcpListNotes, true},
      {"tempo_map", &MainComponent::handleMcpTempoMap, true},
      {"midi_guides", &MainComponent::handleMcpMidiGuides, true},
      {"guide_debug", &MainComponent::handleMcpGuideDebug, true},
      {"view_set", &MainComponent::handleMcpViewSet, false},
      {"notes_debug", &MainComponent::handleMcpNotesDebug, false},
      {"grid_debug", &MainComponent::handleMcpGridDebug, true},
      {"sync_midi_guides", &MainComponent::handleMcpSyncMidiGuides, true},
      {"apply_midi_guide", &MainComponent::handleMcpApplyMidiGuide, true},
      {"undo", &MainComponent::handleMcpUndoRedo, true},
      {"redo", &MainComponent::handleMcpUndoRedo, true},
      {"show_rail_panel", &MainComponent::handleMcpShowRailPanel, true},
      {"list_note_modulators", &MainComponent::handleMcpListNoteModulators, true},
      {"dump_curve", &MainComponent::handleMcpDumpCurve, true},
      {"set_note_midi", &MainComponent::handleMcpSetNoteMidi, true},
      {"set_note_engine", &MainComponent::handleMcpSetNoteEngine, true},
      {"set_bypass", &MainComponent::handleMcpSetBypass, true},
      {"click_bypass", &MainComponent::handleMcpClickBypass, true},
      {"reset_notes", &MainComponent::handleMcpResetNotes, true},
      {"probe_audio", &MainComponent::handleMcpProbeAudio, true},
      {"dump_audio", &MainComponent::handleMcpDumpAudio, true},
      {"set_synthesis_engine", &MainComponent::handleMcpSetSynthesisEngine, true},
      {"reset_ui_trace", &MainComponent::handleMcpResetUiTrace, false},
      {"paint_history", &MainComponent::handleMcpPaintHistory, false},
      {"ui_state", &MainComponent::handleMcpUiState, false},
    };
    const McpCommandEntry *entry = nullptr;
    for (const auto &candidate : kMcpCommands)
      if (command == candidate.name)
      {
        entry = &candidate;
        break;
      }

    // Mismo orden que antes: sin proyecto, el error de proyecto manda; con
    // proyecto, una orden desconocida devuelve el error de comando desconocido.
    const bool allowedWithoutProject =
        entry != nullptr && !entry->requiresProject;
    if (project == nullptr && !allowedWithoutProject)
      response->setProperty("error",
                            "El editor no tiene un proyecto analizado.");
    else if (entry == nullptr)
      response->setProperty("error", "Comando MCP desconocido.");
    else
    {
      McpCommandContext ctx{request, *response, project};
      (this->*(entry->handler))(ctx);
    }

    const auto responseFile = dir.getChildFile("response_" + requestId + ".json");
    writeMcpJsonAtomically(responseFile, juce::var(response));
    requestFile.deleteFile();
  }
}

void MainComponent::mcpWriteViewReport(juce::DynamicObject &out)
{
  const auto range = pianoRoll.getVisibleProjectRange();
  const auto &ghosts = pianoRoll.getMidiGuideGhosts();
  const double offset = pianoRoll.projectToTimeline(0.0);
  const double pitchPps =
      std::max(1.0, static_cast<double>(pianoRoll.getPixelsPerSemitone()));
  const double pitchTop =
      static_cast<double>(MAX_MIDI_NOTE) -
      pianoRoll.getScrollY() / pitchPps;
  const double pitchBottom =
      static_cast<double>(MAX_MIDI_NOTE) -
      (pianoRoll.getScrollY() +
       static_cast<double>(pianoRoll.getVisibleContentHeight())) /
          pitchPps;
  double ghostPitchMin = 0.0;
  double ghostPitchMax = 0.0;
  if (!ghosts.empty())
  {
    ghostPitchMin = ghosts.all().front().pitch;
    ghostPitchMax = ghosts.all().front().pitch;
    for (const auto &ghost : ghosts.all())
    {
      ghostPitchMin = std::min(ghostPitchMin,
                               static_cast<double>(ghost.pitch));
      ghostPitchMax = std::max(ghostPitchMax,
                               static_cast<double>(ghost.pitch));
    }
  }

  out.setProperty("view_pps",
                  static_cast<double>(pianoRoll.getPixelsPerSecond()));
  out.setProperty("view_scroll_x", pianoRoll.getScrollX());
  out.setProperty("view_visible_width",
                  pianoRoll.getVisibleContentWidth());
  out.setProperty("view_project_start", range.first);
  out.setProperty("view_project_end", range.second);
  out.setProperty("view_host_start",
                  pianoRoll.projectToTimeline(range.first));
  out.setProperty("view_host_end",
                  pianoRoll.projectToTimeline(range.second));
  out.setProperty("view_pitch_top", pitchTop);
  out.setProperty("view_pitch_bottom", pitchBottom);
  out.setProperty(
      "ghost_in_view",
      static_cast<int>(pianoRoll.getMidiGuideGhostsInViewCount()));
  out.setProperty(
      "ghost_visible",
      static_cast<int>(pianoRoll.getMidiGuideGhostsVisibleCount()));
  out.setProperty("ghost_painted_last",
                  pianoRoll.getMidiGuideGhostsPaintedLast());
  out.setProperty("ghost_project_first",
                  ghosts.empty() ? 0.0
                                 : ghosts.firstHostSeconds() - offset);
  out.setProperty("ghost_project_last",
                  ghosts.empty() ? 0.0
                                 : ghosts.lastHostSeconds() - offset);
  out.setProperty("ghost_pitch_min", ghostPitchMin);
  out.setProperty("ghost_pitch_max", ghostPitchMax);
  out.setProperty("active_offset", offset);
  out.setProperty("track_view", pianoRoll.isTrackViewMode());
}

void MainComponent::handleMcpListNotes(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto *response = &ctx.response;

  juce::Array<juce::var> noteArray;
  const auto &notes = project->getNotes();
  const auto currentEngine =
      editorController ? editorController->getSynthesisEngineType()
                       : defaultSynthesisEngineType();
  response->setProperty("sample_rate", project->getAudioData().sampleRate);
  response->setProperty("hop_size", HOP_SIZE);
  response->setProperty(
      "synthesis_engine",
      synthesisEngineTypeToString(currentEngine));
  response->setProperty(
      "document_synthesis_engine",
      project->getSynthesisEngine()
          ? synthesisEngineTypeToString(*project->getSynthesisEngine())
          : juce::String("none"));
  for (int i = 0; i < static_cast<int>(notes.size()); ++i)
  {
    const auto &note = notes[static_cast<size_t>(i)];
    auto noteObject = new juce::DynamicObject();
    noteObject->setProperty("index", i);
    noteObject->setProperty("start_frame", note.getStartFrame());
    noteObject->setProperty("end_frame", note.getEndFrame());
    noteObject->setProperty("midi", note.getMidiNote());
    // D-267 (T5): la altura de fuente y el desplazamiento que decide el
    // rango de beneficio del Vocoder [-1,5; +2,5] st (D-257).
    noteObject->setProperty("original_midi", note.getOriginalMidiNote());
    const float shiftSemitones =
        note.getAdjustedMidiNote() - note.getOriginalMidiNote();
    noteObject->setProperty("shift_semitones",
                            static_cast<double>(shiftSemitones));
    noteObject->setProperty("out_of_range",
                            shiftSemitones < -1.5f || shiftSemitones > 2.5f);
    noteObject->setProperty("rest", note.isRest());
    // D-267 (T7): por que una nota no es "neutral" frente a la fuente. El
    // reset solo devuelve el original si isNeutralForOriginalWaveform() es
    // cierto; estos campos dicen cual de sus condiciones falla.
    noteObject->setProperty("neutral", note.isNeutralForOriginalWaveform());
    noteObject->setProperty("src_start_frame", note.getSrcStartFrame());
    noteObject->setProperty("src_end_frame", note.getSrcEndFrame());
    noteObject->setProperty("transition_out_ms", note.getTransitionOutMs());
    noteObject->setProperty("vibrato", note.getVibrato());
    noteObject->setProperty("pitch_drift", note.getPitchDrift());
    noteObject->setProperty("volume_db", note.getVolumeDb());
    noteObject->setProperty("formant", note.getFormantShift());
    noteObject->setProperty("has_baked_delta", note.hasBakedDeltaPitch());
    noteObject->setProperty("rendered_edit", note.hasRenderedEdit());
    noteObject->setProperty("engine", noteEngineToString(note.getEngine()));
    // D-181: what the renderer will actually use. With no hidden fallback
    // it must equal the stored request (or the instance engine for
    // Inherit); the MCP check compares both fields for every note.
    noteObject->setProperty(
        "effective_engine",
        synthesisEngineTypeToString(
            engineBlocks::effectiveEngine(note, currentEngine)));
    // D-185: why a request could not take effect (transparency only).
    const auto refusedIt = lastRefusedEngineRequests.find(i);
    const bool refused = refusedIt != lastRefusedEngineRequests.end();
    noteObject->setProperty("refused", refused);
    if (refused)
    {
      noteObject->setProperty("refused_engine",
                              noteEngineToString(refusedIt->second));
      noteObject->setProperty("refusal_reason", "no_silence_before_note");
      noteObject->setProperty(
          "refusal_detail",
          "sin silencio >=20 ms / -55 dBFS antes de la nota");
    }
    noteObject->setProperty("selected", note.isSelected());
    noteArray.add(juce::var(noteObject));
  }
  response->setProperty("notes", juce::var(noteArray));
  response->setProperty(
      "out_of_range_count",
      engineBlocks::countOutOfBenefitRange(project->getNotes()));
  response->setProperty("bypass", project->isBypassProcessing());
  response->setProperty("ok", true);
}

void MainComponent::handleMcpTempoMap(McpCommandContext &ctx)
{
  auto &request = ctx.request;
  auto *response = &ctx.response;

  // D-310 G1: sample the map the plugin actually uses, so it can be
  // compared with the host's ruler point by point.
  const HostTempoMap fallback = HostTempoMap::constant(
      cachedHostTempoBpm, cachedHostBeatNumerator,
      cachedHostBeatDenominator);
  const HostTempoMap &map =
      (hostTempoMap != nullptr && hostTempoMap->isValid())
          ? *hostTempoMap
          : fallback;

  juce::Array<juce::var> quarters;
  juce::Array<juce::var> seconds;
  juce::Array<juce::var> bpms;
  if (auto *requested = request.getProperty("quarters", juce::var()).getArray())
  {
    for (const auto &q : *requested)
    {
      const double quarter = static_cast<double>(q);
      quarters.add(quarter);
      seconds.add(map.timeForQuarter(quarter));
      bpms.add(map.bpmAtQuarter(quarter));
    }
  }
  response->setProperty("source",
                        hostTempoMap != nullptr && hostTempoMap->isValid()
                            ? juce::String("host")
                            : juce::String("fallback"));
  response->setProperty("describe",
                        juce::String(map.describe().c_str()));
  response->setProperty("quarters", juce::var(quarters));
  response->setProperty("seconds", juce::var(seconds));
  response->setProperty("bpm", juce::var(bpms));
  response->setProperty("ok", true);
}

void MainComponent::handleMcpMidiGuides(McpCommandContext &ctx)
{
  auto *response = &ctx.response;

  // D-311/D-314: read-only view of the guide state, so the guide path can
  // be checked from the outside (no keyboard/mouse scripting, D-126).
  // R5b/D-356: the document store is the source, so the report does not
  // change with the active item (the R5 bug reported guides=0 on item 2).
  const auto &snapshot = midiGuideStore->publish();
  juce::Array<juce::var> guideArray;
  for (int i = 0; snapshot != nullptr && i < snapshot->guideCount(); ++i)
  {
    const auto &ref = snapshot->guides[static_cast<size_t>(i)];
    const auto *guide = ref.guide.get();
    auto guideObject = new juce::DynamicObject();
    guideObject->setProperty("index", i);
    guideObject->setProperty("id", ref.id);
    guideObject->setProperty("label", ref.label);
    guideObject->setProperty("origin", ref.origin);
    guideObject->setProperty("notes", ref.notes);
    if (guide != nullptr && !guide->notes.empty())
    {
      guideObject->setProperty("first_start_quarter",
                               guide->notes.front().startQuarter);
      guideObject->setProperty("first_pitch",
                               static_cast<double>(guide->notes.front().pitch));
    }
    guideArray.add(juce::var(guideObject));
  }
  response->setProperty("guides", juce::var(guideArray));
  response->setProperty("guide_count",
                        snapshot != nullptr ? snapshot->guideCount() : 0);
  response->setProperty("total_notes",
                        snapshot != nullptr ? snapshot->totalNotes : 0);
  response->setProperty("track",
                        snapshot != nullptr ? snapshot->trackKey
                                            : juce::String());
  response->setProperty("selected", selectedMidiGuide);
  response->setProperty("ghosts_visible", showMidiGuideGhosts);
  response->setProperty("ghost_count",
                        static_cast<int>(pianoRoll.getMidiGuideGhostCount()));
  response->setProperty("host_tempo_map",
                        hostTempoMap != nullptr && hostTempoMap->isValid()
                            ? juce::String(hostTempoMap->describe().c_str())
                            : juce::String("none"));
  response->setProperty("ok", true);
}

void MainComponent::handleMcpGuideDebug(McpCommandContext &ctx)
{
  auto *response = &ctx.response;

  // R1: the same windowing Apply uses, published read-only so the region
  // scope can be checked from outside (no keyboard/mouse scripting, D-126).
  auto *responseProject = getProject();
  if (responseProject == nullptr)
  {
    response->setProperty("ok", false);
  }
  else
  {
    // R5b/D-356: the guide comes from the document store, not from the
    // active Project's cache, so this report is the same on every item.
    const auto &snapshot = midiGuideStore->publish();
    const auto *guide = snapshot != nullptr
                            ? snapshot->guideAt(selectedMidiGuide)
                            : nullptr;
    const bool hasGuide = guide != nullptr && !guide->notes.empty();
    const double offset = pianoRoll.projectToTimeline(0.0);
    const auto windows = midiGuideScopeWindowsFor(*responseProject, offset);

    response->setProperty("region_valid", windows.valid);
    response->setProperty("active_offset", offset);
    response->setProperty("active_region_source_start",
                          windows.sourceStartSeconds);
    response->setProperty("active_region_source_end",
                          windows.sourceEndSeconds);
    response->setProperty("active_region_host_start",
                          windows.hostStartSeconds());
    response->setProperty("active_region_host_end",
                          windows.hostEndSeconds());
    response->setProperty("guide_index", selectedMidiGuide);
    response->setProperty("guide_count",
                          snapshot != nullptr ? snapshot->guideCount() : 0);
    response->setProperty("guide_id",
                          snapshot != nullptr && hasGuide
                              ? snapshot->guides[static_cast<size_t>(
                                    selectedMidiGuide)].id
                              : juce::String());
    response->setProperty("has_guide", hasGuide);
    // Stable shape: the probe can read these even with no guide selected.
    response->setProperty("guide_notes", 0);
    response->setProperty("guide_host_start", 0.0);
    response->setProperty("guide_host_end", 0.0);
    response->setProperty("guide_notes_in_region", 0);
    response->setProperty("matched_in_region", 0);
    response->setProperty("matched_outside_region", 0);
    response->setProperty("changes_in_region", 0);
    response->setProperty("audio_notes_in_region", 0);
    // R2: the ghost list as the canvas holds it (host seconds), so the
    // item-change check can read it without the UI (D-126).
    const auto &ghosts = pianoRoll.getMidiGuideGhosts();
    response->setProperty("ghost_count",
                          static_cast<int>(ghosts.size()));
    response->setProperty("ghost_host_first", ghosts.firstHostSeconds());
    response->setProperty("ghost_host_last", ghosts.lastHostSeconds());
    // V1: the visible window and what was really painted (see
    // PianoRollComponent::getVisibleProjectRange).
    mcpWriteViewReport(*response);

    // V4c-c: the last "Show guide" plan. reveal_count only moves on a real
    // press, so "pressed but nothing moved" and "not pressed" differ.
    response->setProperty("reveal_count", midiGuideRevealCount);
    response->setProperty("reveal_from_model", midiGuideRevealFromModel);
    response->setProperty("reveal_scroll_requested",
                          midiGuideRevealScrollRequested);
    response->setProperty("reveal_scroll_x", midiGuideRevealScrollX);
    response->setProperty("reveal_pitch_min", midiGuideRevealPitchMin);
    response->setProperty("reveal_pitch_max", midiGuideRevealPitchMax);

    // V3/D-374: "not in view" versus "not loaded". store_generation and
    // loaded_from_disk describe the document's store even when the canvas
    // has not refreshed yet; guide_origin says where the selected guide
    // came from (document sidecar / live scan / file import / legacy).
    response->setProperty(
        "store_generation",
        static_cast<juce::int64>(midiGuideStore->generation()));
    response->setProperty("document_key", midiGuideStore->getDocumentKey());
    response->setProperty("track_key", midiGuideStore->getTrackKey());
    response->setProperty("loaded_from_disk", midiGuideStore->isFromDisk());
    response->setProperty("disk_authoritative",
                          midiGuideStore->isDiskAuthoritative());
    response->setProperty(
        "guide_origin",
        snapshot != nullptr && hasGuide
            ? snapshot->guides[static_cast<size_t>(selectedMidiGuide)].origin
            : juce::String());
    // Read-only: the UI consumes the warning once; a probe must not eat it.
    response->setProperty("sidecar_warning",
                          midiGuideStore->peekPersistenceWarning());

    if (hasGuide)
    {
      const HostTempoMap fallback = HostTempoMap::constant(
          cachedHostTempoBpm, cachedHostBeatNumerator,
          cachedHostBeatDenominator);
      const auto &tempo = activeTempoMapForGuide(hostTempoMap, fallback);
      const auto plan = planMidiGuideScope(
          *responseProject, *guide, tempo, windows, SAMPLE_RATE, HOP_SIZE);

      response->setProperty("guide_notes", plan.report.guideNotes);
      response->setProperty("guide_host_start",
                            plan.report.guideHostStartSeconds);
      response->setProperty("guide_host_end",
                            plan.report.guideHostEndSeconds);
      response->setProperty("guide_notes_in_region",
                            plan.report.guideNotesInRegion);
      response->setProperty("matched_in_region",
                            plan.report.matchedInRegion);
      response->setProperty("matched_outside_region",
                            plan.report.matchedOutsideRegion);
      response->setProperty("changes_in_region",
                            plan.report.changesInRegion);
      response->setProperty(
          "audio_notes_in_region",
          static_cast<int>(plan.audio.size()));
    }
    response->setProperty("ok", true);
  }
}

void MainComponent::handleMcpViewSet(McpCommandContext &ctx)
{
  auto &request = ctx.request;
  auto *response = &ctx.response;

  // V1 (guia MIDI, medir antes de arreglar): move the canvas with its
  // public setters so the probe can reproduce a scroll/zoom/height state
  // without scripting the mouse (D-126). No project, no undo: this is a
  // view setting, exactly like the scrollbars.
  const auto numberProperty = [&request](const char *name,
                                         double &valueOut) {
    const auto value = request.getProperty(name, juce::var());
    if (!value.isInt() && !value.isDouble())
      return false;
    valueOut = static_cast<double>(value);
    return true;
  };

  double value = 0.0;
  if (numberProperty("pixels_per_second", value))
    pianoRoll.setPixelsPerSecond(static_cast<float>(value));
  if (numberProperty("pixels_per_semitone", value))
    pianoRoll.setPixelsPerSemitone(static_cast<float>(value));

  bool centeredTime = false;
  double centerSeconds = 0.0;
  if (numberProperty("center_project_seconds", value))
  {
    centerSeconds = value;
    centeredTime = true;
  }
  else if (numberProperty("center_host_seconds", value))
  {
    centerSeconds = pianoRoll.timelineToProject(value);
    centeredTime = true;
  }
  if (centeredTime)
  {
    const double pps =
        static_cast<double>(pianoRoll.getPixelsPerSecond());
    pianoRoll.setScrollX(
        centerSeconds * pps -
        static_cast<double>(pianoRoll.getVisibleContentWidth()) * 0.5);
  }
  else if (numberProperty("scroll_x", value))
  {
    pianoRoll.setScrollX(value);
  }

  if (numberProperty("center_pitch", value))
  {
    const double pitchPps =
        static_cast<double>(pianoRoll.getPixelsPerSemitone());
    pianoRoll.setScrollY(
        (static_cast<double>(MAX_MIDI_NOTE) - value) * pitchPps -
        static_cast<double>(pianoRoll.getVisibleContentHeight()) * 0.5);
  }

  pianoRoll.repaint();
  mcpWriteViewReport(*response);
  response->setProperty("ok", true);
}

void MainComponent::handleMcpNotesDebug(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto *response = &ctx.response;

  // N1 (D-340): the document index track mode is drawn from, published
  // read-only and from the same enumeration: regions -> real notes ->
  // source. Counts are per region window, deduplicated per track, and the
  // notes of a project no window shows are listed apart instead of being
  // dropped.
  const auto &index = documentNoteIndex;
  // N2: the published selection is the document truth; adopting the live
  // flags first keeps the report honest even if a click moved them after
  // the last index publication.
  if (documentNoteSelection != nullptr && index != nullptr)
    documentNoteSelection->refresh(index.get());
  auto *selection = documentNoteSelection.get();
  juce::Array<juce::var> regionsArray;
  juce::Array<juce::var> sourcesArray;
  juce::Array<juce::var> notesArray;
  juce::Array<juce::var> outsideArray;
  juce::Array<juce::var> selectionRegionsArray;
  juce::Array<juce::var> selectionSourcesArray;
  juce::Array<juce::var> selectionNotesArray;

  if (index != nullptr)
  {
    for (const auto &region : index->regions)
    {
      auto object = new juce::DynamicObject();
      object->setProperty("key", region.key);
      object->setProperty("name", region.name);
      object->setProperty("modification", region.modificationKey);
      object->setProperty("source", region.sourceKey);
      object->setProperty("host_start", region.hostStartSeconds);
      object->setProperty("host_end", region.hostEndSeconds);
      object->setProperty("source_start", region.sourceStartSeconds);
      object->setProperty("source_end", region.sourceEndSeconds);
      object->setProperty("offset", region.offsetSeconds);
      object->setProperty("analyzed", region.analyzed);
      object->setProperty("project_notes", region.projectNotes);
      object->setProperty("saved_notes", region.savedNotes);
      object->setProperty("notes_in_window", region.notesInWindow);
      regionsArray.add(juce::var(object));

      if (selection != nullptr) {
        auto selectedRegion = new juce::DynamicObject();
        selectedRegion->setProperty("key", region.key);
        selectedRegion->setProperty("count",
                                    selection->countForRegion(region.key));
        selectionRegionsArray.add(juce::var(selectedRegion));
      }
    }
    for (const auto &source : index->sources)
    {
      auto object = new juce::DynamicObject();
      object->setProperty("source", source.sourceKey);
      object->setProperty("regions", source.regions);
      object->setProperty("project_notes", source.projectNotes);
      object->setProperty("visible_notes", source.visibleNotes);
      object->setProperty("outside_notes", source.outsideNotes);
      object->setProperty("analyzed", source.analyzed);
      sourcesArray.add(juce::var(object));

      if (selection != nullptr) {
        auto selectedSource = new juce::DynamicObject();
        selectedSource->setProperty("source", source.sourceKey);
        selectedSource->setProperty("count",
                                    selection->countForSource(source.sourceKey));
        selectionSourcesArray.add(juce::var(selectedSource));
      }
    }
    for (const auto &ref : index->notes)
    {
      auto object = new juce::DynamicObject();
      object->setProperty("region_index", ref.regionIndex);
      if (ref.regionIndex >= 0 &&
          ref.regionIndex < index->regionCount())
      {
        const auto &region =
            index->regions[static_cast<size_t>(ref.regionIndex)];
        object->setProperty("region", region.key);
        object->setProperty("modification", region.modificationKey);
        object->setProperty("source", region.sourceKey);
      }
      object->setProperty("start_frame", ref.firstFrame);
      object->setProperty("end_frame", ref.lastFrame);
      if (ref.note != nullptr)
      {
        object->setProperty("midi", ref.note->getMidiNote());
        object->setProperty("adjusted_midi",
                            ref.note->getAdjustedMidiNote());
        object->setProperty("selected",
                            selection != nullptr
                                ? selection->contains(ref.project, ref.note)
                                : ref.note->isSelected());
      }
      notesArray.add(juce::var(object));

      if (selection != nullptr &&
          selection->contains(ref.project, ref.note)) {
        auto selectedNote = new juce::DynamicObject();
        selectedNote->setProperty("region_index", ref.regionIndex);
        selectedNote->setProperty("start_frame", ref.firstFrame);
        selectedNote->setProperty("end_frame", ref.lastFrame);
        if (ref.note != nullptr)
          selectedNote->setProperty("midi", ref.note->getMidiNote());
        selectionNotesArray.add(juce::var(selectedNote));
      }
    }
    for (const auto &ref : index->outsideNotes)
    {
      auto object = new juce::DynamicObject();
      object->setProperty("start_frame", ref.firstFrame);
      object->setProperty("end_frame", ref.lastFrame);
      if (ref.note != nullptr)
        object->setProperty("midi", ref.note->getMidiNote());
      outsideArray.add(juce::var(object));
    }
  }

  response->setProperty("track_view", isTrackViewMode());
  response->setProperty("has_index", index != nullptr);
  response->setProperty("track_key",
                        index != nullptr ? index->trackKey : juce::String());
  response->setProperty("region_count",
                        index != nullptr ? index->regionCount() : 0);
  response->setProperty("total_notes",
                        index != nullptr ? index->totalNotes : 0);
  response->setProperty("project_notes",
                        index != nullptr ? index->projectNotes : 0);
  response->setProperty(
      "outside_notes",
      index != nullptr
          ? static_cast<int>(index->outsideNotes.size())
          : 0);
  response->setProperty("regions", juce::var(regionsArray));
  response->setProperty("sources", juce::var(sourcesArray));
  response->setProperty("notes", juce::var(notesArray));
  response->setProperty("outside", juce::var(outsideArray));
  // N2: the document selection â€” total and the same total split the two
  // ways the index publishes it (per window and per source).
  auto selectionObject = new juce::DynamicObject();
  selectionObject->setProperty("has_index", index != nullptr);
  selectionObject->setProperty("total",
                               selection != nullptr ? selection->size() : 0);
  selectionObject->setProperty(
      "revision",
      selection != nullptr
          ? static_cast<juce::int64>(selection->getRevision())
          : 0);
  selectionObject->setProperty("regions", juce::var(selectionRegionsArray));
  selectionObject->setProperty("sources", juce::var(selectionSourcesArray));
  selectionObject->setProperty("notes", juce::var(selectionNotesArray));
  response->setProperty("selection", juce::var(selectionObject));
  response->setProperty("selected_notes",
                        selection != nullptr ? selection->size() : 0);
  response->setProperty("ok", true);
}

void MainComponent::handleMcpGridDebug(McpCommandContext &ctx)
{
  auto *response = &ctx.response;

  // R3 (D-316): the vertical lines the canvas actually draws in the
  // visible window, published read-only. Same iteration as GridRenderer
  // (TempoGridView), so the probe compares the drawing, not a copy of it.
  const HostTempoMap fallback = HostTempoMap::constant(
      cachedHostTempoBpm, cachedHostBeatNumerator,
      cachedHostBeatDenominator);
  const HostTempoMap &map =
      (hostTempoMap != nullptr && hostTempoMap->isValid()) ? *hostTempoMap
                                                           : fallback;

  const double hostStart = pianoRoll.getHostScrollSeconds();
  const double pixelsPerSecond = pianoRoll.getPixelsPerSecond();
  const double hostEnd =
      hostStart +
      static_cast<double>(pianoRoll.getVisibleContentWidth()) /
          std::max(1.0, pixelsPerSecond);
  const double gridQuarter = pianoRoll.getTimelineGridQuarterNotes();
  // Same threshold as GridRenderer so the levels agree.
  constexpr double kMinLineSpacingPx = 4.0;
  const TempoGridPlan plan =
      planTempoGrid(map, hostStart, hostEnd, gridQuarter, pixelsPerSecond,
                    kMinLineSpacingPx);

  juce::Array<juce::var> barsHost;
  juce::Array<juce::var> beatsHost;
  juce::Array<juce::var> barNumbers;
  for (const auto &line :
       tempoGridLines(map, hostStart, hostEnd, gridQuarter, plan))
  {
    if (line.kind == HostTempoMap::GridLineKind::Bar)
    {
      barsHost.add(line.hostSeconds);
      barNumbers.add(line.barNumber);
    }
    else
    {
      beatsHost.add(line.hostSeconds);
    }
  }

  const char *levelName = "subdivision";
  if (plan.level == TempoGridLevel::Beat)
    levelName = "beat";
  else if (plan.level == TempoGridLevel::Bar)
    levelName = "bar";

  response->setProperty(
      "source", hostTempoMap != nullptr && hostTempoMap->isValid()
                    ? juce::String("host")
                    : juce::String("fallback"));
  response->setProperty("grid_quarter", gridQuarter);
  response->setProperty("grid_level", juce::String(levelName));
  response->setProperty("bar_stride", plan.barStride);
  response->setProperty("window_host_start", hostStart);
  response->setProperty("window_host_end", hostEnd);
  response->setProperty("map_describe",
                        juce::String(map.describe().c_str()));
  response->setProperty("bars_host", juce::var(barsHost));
  response->setProperty("beats_host", juce::var(beatsHost));
  response->setProperty("bar_numbers", juce::var(barNumbers));
  response->setProperty("ok", true);
}

void MainComponent::handleMcpSyncMidiGuides(McpCommandContext &ctx)
{
  auto *response = &ctx.response;

  syncLiveMidiGuides();
  refreshMidiGuideUi();
  response->setProperty("guides", midiGuideStore->size());
  response->setProperty(
      "ghost_count",
      static_cast<int>(pianoRoll.getMidiGuideGhostCount()));
  // R10/D-363: identity/coverage state, so R11 can measure it in the host
  // without opening the editor.
  response->setProperty("last_applied_hash", lastAppliedMidiGuideHash);
  if (const auto *guide = midiGuideStore->at(selectedMidiGuide))
  {
    const HostTempoMap fallback = HostTempoMap::constant(
        cachedHostTempoBpm, cachedHostBeatNumerator,
        cachedHostBeatDenominator);
    const auto status = midiGuideLive::statusFor(
        *guide, activeTempoMapForGuide(hostTempoMap, fallback),
        lastAppliedMidiGuideHash);
    response->setProperty("guide_id", juce::String(guide->id));
    response->setProperty("notes", status.notes);
    response->setProperty("host_start", status.hostStartSeconds);
    response->setProperty("host_end", status.hostEndSeconds);
    response->setProperty("updated_at", status.updatedAt);
    response->setProperty("hash", status.hash);
    response->setProperty("changed_since_apply",
                          status.changedSinceApply);
  }
  response->setProperty("ok", true);
}

void MainComponent::handleMcpApplyMidiGuide(McpCommandContext &ctx)
{
  auto &request = ctx.request;
  auto *response = &ctx.response;

  // R9 (D-362): scope "track" (default, SCOPE=A) applies to every item of
  // the track; "active" keeps R1's active-item apply. The report says what
  // was applied, what was skipped (and why), the undo step's name and the
  // items touched.
  const auto report =
      applyMidiGuideWithScope(request.getProperty("scope", "track")
                                  .toString());
  if (auto *reportObject = report.getDynamicObject())
    for (const auto &property : reportObject->getProperties())
      response->setProperty(property.name, property.value);
  response->setProperty("status", midiGuidePanel.getStatusText());
  response->setProperty("ok", true);
}

void MainComponent::handleMcpUndoRedo(McpCommandContext &ctx)
{
  auto *response = &ctx.response;
  const auto command = ctx.request.getProperty("command", "").toString();

  // R11d (D-367): explicit history commands so the undo of a document step
  // can be measured from outside. R11c could not: the local channel had no
  // undo, the keyboard is not scriptable (D-126) and the host's
  // `Undo_DoUndo2` restores the whole project chunk without reverting the
  // guide. They call exactly MainComponent::undo()/redo(), the same path as
  // Cmd+Z and the toolbar; no new behaviour, no new history entry.
  const bool wantsUndo = command == "undo";
  const auto stepName =
      undoManager != nullptr
          ? (wantsUndo ? undoManager->getUndoName()
                       : undoManager->getRedoName())
          : juce::String();
  if (undoManager == nullptr || stepName.isEmpty())
  {
    response->setProperty("error", wantsUndo
                                       ? "No hay nada que deshacer."
                                       : "No hay nada que rehacer.");
    response->setProperty("can_undo", undoManager && undoManager->canUndo());
    response->setProperty("can_redo", undoManager && undoManager->canRedo());
  }
  else
  {
    // The name of the step that was taken, before the stack moves.
    if (wantsUndo)
      undo();
    else
      redo();
    // State of the guide and of the pitches after the step: the guide lives
    // in the document store (not in the undo history), the heights are the
    // notes' shift against their own original pitch. The project pointer is
    // read again: an undo may have reloaded the list under us.
    auto *after = getProject();
    const auto &snapshot = midiGuideStore->publish();
    int shiftedNotes = 0;
    float maxShiftCents = 0.0f;
    if (after != nullptr)
      for (const auto &note : after->getNotes())
      {
        if (note.isRest())
          continue;
        const float cents = (note.getAdjustedMidiNote() -
                             note.getOriginalMidiNote()) *
                            100.0f;
        if (std::abs(cents) > 0.01f)
          ++shiftedNotes;
        maxShiftCents = juce::jmax(maxShiftCents, std::abs(cents));
      }
    response->setProperty("step", stepName);
    response->setProperty("undo_name",
                          undoManager->getUndoName());
    response->setProperty("redo_name",
                          undoManager->getRedoName());
    response->setProperty("can_undo", undoManager->canUndo());
    response->setProperty("can_redo", undoManager->canRedo());
    response->setProperty("guide_count",
                          snapshot != nullptr ? snapshot->guideCount() : 0);
    response->setProperty(
        "ghost_count",
        static_cast<int>(pianoRoll.getMidiGuideGhostCount()));
    response->setProperty("notes",
                          after != nullptr
                              ? static_cast<int>(after->getNotes().size())
                              : 0);
    response->setProperty("shifted_notes", shiftedNotes);
    response->setProperty("max_shift_cents", maxShiftCents);
    response->setProperty("ok", true);
  }
}

void MainComponent::handleMcpShowRailPanel(McpCommandContext &ctx)
{
  auto &request = ctx.request;
  auto *response = &ctx.response;

  const auto panelId = request.getProperty("panel", "midi").toString();
  workspace.showRailPanel(panelId, true);
  response->setProperty("ok", true);
}

void MainComponent::handleMcpListNoteModulators(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto *response = &ctx.response;

  // D-208: read-only raw modulator state per note, same order and index
  // as list_notes. No jlimit / no percentage conversion: the UI formula
  // (1 - v) * 100 is deliberately not applied here.
  juce::Array<juce::var> noteArray;
  const auto &notes = project->getNotes();
  response->setProperty("sample_rate", project->getAudioData().sampleRate);
  response->setProperty("hop_size", HOP_SIZE);
  for (int i = 0; i < static_cast<int>(notes.size()); ++i)
  {
    const auto &note = notes[static_cast<size_t>(i)];
    auto noteObject = new juce::DynamicObject();
    noteObject->setProperty("index", i);
    const auto share = ScaleUtils::correctionShare(
        *project, note.getLastNonMacroMidiNote(), note.getMidiNote(),
        static_cast<int>(FREQ_A4));
    if (share)
      noteObject->setProperty("correctionShare",
                              static_cast<double>(*share));
    else
      noteObject->setProperty("correctionShare", juce::var());
    noteObject->setProperty("vibrato", note.getVibrato());
    noteObject->setProperty("pitchDrift", note.getPitchDrift());
    noteArray.add(juce::var(noteObject));
  }
  response->setProperty("notes", juce::var(noteArray));
  response->setProperty("ok", true);
}

void MainComponent::handleMcpDumpCurve(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto &request = ctx.request;
  auto *response = &ctx.response;

  // D-182 measurement only: the exact target curve the renderer will use,
  // plus the source curve and the per-frame ratio. No audio change.
  const int totalFrames =
      static_cast<int>(project->getAudioData().melSpectrogram.size());
  int startFrame = static_cast<int>(request.getProperty(
      "start_frame", 0));
  int endFrame = static_cast<int>(request.getProperty(
      "end_frame", totalFrames));
  startFrame = juce::jlimit(0, totalFrames, startFrame);
  endFrame = juce::jlimit(startFrame, totalFrames, endFrame);

  const auto target = project->getAdjustedF0ForRange(startFrame, endFrame);
  const auto &audioData = project->getAudioData();
  const auto &sourceF0 =
      audioData.denseF0.empty() ? audioData.f0 : audioData.denseF0;
  const auto currentEngine =
      editorController ? editorController->getSynthesisEngineType()
                       : defaultSynthesisEngineType();

  juce::Array<juce::var> targetArray;
  juce::Array<juce::var> sourceArray;
  juce::Array<juce::var> ratioArray;
  juce::Array<juce::var> baseArray;
  juce::Array<juce::var> deltaArray;
  for (int frame = startFrame; frame < endFrame; ++frame)
  {
    const int local = frame - startFrame;
    const float targetHz =
        local < static_cast<int>(target.size())
            ? target[static_cast<size_t>(local)]
            : 0.0f;
    const float sourceHz =
        frame < static_cast<int>(sourceF0.size())
            ? sourceF0[static_cast<size_t>(frame)]
            : 0.0f;
    targetArray.add(targetHz);
    sourceArray.add(sourceHz);
    ratioArray.add(targetHz > 0.0f && sourceHz > 0.0f
                       ? targetHz / sourceHz
                       : 1.0f);
    baseArray.add(frame < static_cast<int>(audioData.basePitch.size())
                      ? audioData.basePitch[static_cast<size_t>(frame)]
                      : 0.0f);
    deltaArray.add(frame < static_cast<int>(audioData.deltaPitch.size())
                       ? audioData.deltaPitch[static_cast<size_t>(frame)]
                       : 0.0f);
  }

  // Note frontiers exactly as BasePitchCurve places them: midpoint
  // between the end of one note and the start of the next.
  juce::Array<juce::var> boundaryArray;
  std::vector<const Note *> ordered;
  for (const auto &note : project->getNotes())
    if (!note.isRest() && note.getEndFrame() > startFrame &&
        note.getStartFrame() < endFrame)
      ordered.push_back(&note);
  std::sort(ordered.begin(), ordered.end(),
            [](const Note *a, const Note *b) {
              return a->getStartFrame() < b->getStartFrame();
            });
  for (size_t i = 1; i < ordered.size(); ++i)
  {
    const auto *left = ordered[i - 1];
    const auto *right = ordered[i];
    auto boundary = new juce::DynamicObject();
    boundary->setProperty("left_index",
                          static_cast<int>(left - project->getNotes().data()));
    boundary->setProperty("right_index",
                          static_cast<int>(right - project->getNotes().data()));
    boundary->setProperty("left_end_frame", left->getEndFrame());
    boundary->setProperty("right_start_frame", right->getStartFrame());
    boundary->setProperty(
        "boundary_frame",
        (left->getEndFrame() + right->getStartFrame()) / 2);
    boundary->setProperty("left_midi", left->getMidiNote());
    boundary->setProperty("right_midi", right->getMidiNote());
    boundary->setProperty(
        "left_shift_cents",
        (left->getAdjustedMidiNote() - left->getOriginalMidiNote()) *
            100.0f);
    boundary->setProperty(
        "right_shift_cents",
        (right->getAdjustedMidiNote() - right->getOriginalMidiNote()) *
            100.0f);
    boundary->setProperty(
        "left_engine",
        synthesisEngineTypeToString(
            engineBlocks::effectiveEngine(*left, currentEngine)));
    boundary->setProperty(
        "right_engine",
        synthesisEngineTypeToString(
            engineBlocks::effectiveEngine(*right, currentEngine)));
    boundaryArray.add(juce::var(boundary));
  }

  response->setProperty("start_frame", startFrame);
  response->setProperty("end_frame", endFrame);
  response->setProperty("sample_rate", audioData.sampleRate);
  response->setProperty("hop_size", HOP_SIZE);
  response->setProperty("target_hz", juce::var(targetArray));
  response->setProperty("source_hz", juce::var(sourceArray));
  response->setProperty("pitch_ratio", juce::var(ratioArray));
  response->setProperty("base_pitch", juce::var(baseArray));
  response->setProperty("delta_pitch", juce::var(deltaArray));
  response->setProperty("boundaries", juce::var(boundaryArray));
  response->setProperty("ok", true);
}

void MainComponent::handleMcpSetNoteMidi(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto &request = ctx.request;
  auto *response = &ctx.response;

  // D-182 measurement only: apply the same operation as a note drag
  // (NotePitch::applyEdit + rebuild + dirty range), so an inverted
  // contour is a real user edit, not a hand-written curve.
  const auto indicesVar = request.getProperty("indices", juce::var());
  const auto midiVar = request.getProperty("midi", juce::var());
  std::vector<int> indices;
  std::vector<float> midiValues;
  if (indicesVar.isArray())
    for (const auto &value : *indicesVar.getArray())
      indices.push_back(static_cast<int>(value));
  if (midiVar.isArray())
    for (const auto &value : *midiVar.getArray())
      midiValues.push_back(static_cast<float>(value));

  if (indices.empty() || indices.size() != midiValues.size())
    response->setProperty(
        "error", "set_note_midi necesita indices y midi del mismo tamano.");
  else
  {
    auto &notes = project->getNotes();
    int minFrame = std::numeric_limits<int>::max();
    int maxFrame = std::numeric_limits<int>::min();
    bool valid = true;
    juce::Array<juce::var> applied;
    for (size_t i = 0; i < indices.size(); ++i)
    {
      const int index = indices[i];
      const float newMidi = midiValues[i];
      if (index < 0 || index >= static_cast<int>(notes.size()) ||
          notes[static_cast<size_t>(index)].isRest() ||
          !std::isfinite(newMidi))
      {
        valid = false;
        break;
      }
      auto &note = notes[static_cast<size_t>(index)];
      const float fromMidi = note.getMidiNote();
      const float sourceBefore = note.getLastNonMacroMidiNote();
      NotePitch::applyEdit(note, *project, sourceBefore, fromMidi, newMidi);
      note.setPitchOffset(0.0f);
      note.markDirty();
      note.markSynthDirty();
      minFrame = std::min(minFrame, note.getStartFrame());
      maxFrame = std::max(maxFrame, note.getEndFrame());
      auto entry = new juce::DynamicObject();
      entry->setProperty("index", index);
      entry->setProperty("from_midi", fromMidi);
      entry->setProperty("to_midi", newMidi);
      applied.add(juce::var(entry));
    }

    if (!valid)
      response->setProperty(
          "error", "set_note_midi: indice fuera de rango, nota rest o MIDI no finito; no se aplico nada.");
    else
    {
      PitchCurveProcessor::rebuildBaseFromNotes(*project);
      project->markNoteEditDirtyRange(minFrame, maxFrame);
      project->setModified(true);
      pianoRoll.repaint();
      onPitchEdited();
      markRenderDirty();
      notifyProjectDataChanged();
      if (isPluginMode() && onPitchEditFinished)
        onPitchEditFinished();
      response->setProperty("applied", juce::var(applied));
      response->setProperty("dirty_start", minFrame);
      response->setProperty("dirty_end", maxFrame);
      response->setProperty("ok", true);
    }
  }
}

void MainComponent::handleMcpSetNoteEngine(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto &request = ctx.request;
  auto *response = &ctx.response;

  const auto engineText = request.getProperty("engine", "").toString();
  const auto engine = stringToNoteEngine(engineText);
  const bool engineValid = engineText.equalsIgnoreCase("Inherit") ||
      engineText.equalsIgnoreCase("Vocoder") ||
      engineText.equalsIgnoreCase("PSOLA") ||
      engineText.equalsIgnoreCase("Pitchcore");
  const auto indicesVar = request.getProperty("indices", juce::var());
  std::vector<int> indices;
  if (indicesVar.isArray())
    for (const auto &value : *indicesVar.getArray())
      indices.push_back(static_cast<int>(value));
  if (!engineValid || indices.empty())
    response->setProperty("error", "Se requieren Ã­ndices de nota y un motor vÃ¡lido: Inherit, Vocoder, PSOLA o Pitchcore.");
  else if (isPlaying)
  {
    // D-288: misma regla que la UI; el canal no puede discrepar de ella.
    response->setProperty("error",
                          "Para cambiar de motor hay que parar la reproducciÃ³n (D-288).");
    response->setProperty("blocked_while_playing", true);
  }
  else
  {
    const auto &notes = project->getNotes();
    juce::Array<juce::var> before;
    for (const int index : indices)
    {
      if (index < 0 || index >= static_cast<int>(notes.size()))
      {
        response->setProperty("error", "Ãndice de nota fuera de rango; no se aplicÃ³ ningÃºn cambio.");
        break;
      }
      before.add(noteEngineToString(notes[static_cast<size_t>(index)].getEngine()));
    }
    if (before.size() == static_cast<int>(indices.size()))
    {
      const int refused = applyNoteEngineToIndices(indices, engine);
      juce::Array<juce::var> applied;
      juce::Array<juce::var> unchanged;
      for (size_t i = 0; i < indices.size(); ++i)
      {
        const int index = indices[i];
        const auto previous = before[static_cast<int>(i)].toString();
        const auto current = noteEngineToString(project->getNotes()[static_cast<size_t>(index)].getEngine());
        (previous == current ? unchanged : applied).add(index);
      }
      response->setProperty("applied_indices", juce::var(applied));
      response->setProperty("unchanged_indices", juce::var(unchanged));
      response->setProperty("refused", refused);
      response->setProperty("overwritten", lastBlockEngineOverwritten);
      juce::Array<juce::var> outOfRange;
      for (const int index : lastBlockEngineOutOfRange)
        outOfRange.add(index);
      response->setProperty("out_of_range_indices", juce::var(outOfRange));
      juce::Array<juce::var> overwrittenIndices;
      for (const int index : lastBlockEngineOverwrittenIndices)
        overwrittenIndices.add(index);
      response->setProperty("overwritten_indices",
                            juce::var(overwrittenIndices));
      response->setProperty("block_message", lastEngineBlockMessage);
      response->setProperty("engine", engineText);
      response->setProperty("ok", refused == 0);
      if (refused > 0)
        response->setProperty("error", "D-129 rechazÃ³ notas sin silencio vÃ¡lido; ver refused y unchanged_indices.");
    }
  }
}

void MainComponent::handleMcpSetBypass(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto &request = ctx.request;
  auto *response = &ctx.response;

  // D-260 (S5): bypass del editor como estado del documento. Publica el
  // original con crossfade corto en los bordes. D-267: mismo camino que el
  // boton del rail.
  const auto valueVar = request.getProperty("bypass", juce::var());
  if (!valueVar.isBool() && !valueVar.isInt() && !valueVar.isDouble())
    response->setProperty("error", "set_bypass necesita bypass=true/false.");
  else
  {
    const bool value = static_cast<bool>(valueVar);
    applyBypassProcessing(value);
    response->setProperty("bypass", project->isBypassProcessing());
    response->setProperty("ok", true);
  }
}

void MainComponent::handleMcpClickBypass(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto *response = &ctx.response;

  // D-267 (T3): pulsa el boton del rail por su onClick real. Sirve para
  // verificar el cableado sin teclado/raton scriptable (D-126).
  const bool before = project->isBypassProcessing();
  toolbar.clickBypassNow();
  response->setProperty("bypass_before", before);
  response->setProperty("bypass", project->isBypassProcessing());
  response->setProperty("button_visible", toolbar.isBypassButtonVisible());
  response->setProperty("button_zone", "top_bar");
  response->setProperty("bypass_view",
                        pianoRoll.isBypassView() ? "original_curve_gray"
                                                 : "edited");
  response->setProperty("ok", true);
}

void MainComponent::handleMcpResetNotes(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto &request = ctx.request;
  auto *response = &ctx.response;

  // D-267 (T7): reset por el mismo camino del boton y del menu (undo y
  // render). indices vacio = todas las notas.
  const auto indicesVar = request.getProperty("indices", juce::var());
  std::vector<int> indices;
  if (indicesVar.isArray())
    for (const auto &value : *indicesVar.getArray())
      indices.push_back(static_cast<int>(value));
  auto &notes = project->getNotes();
  if (indices.empty())
    for (int i = 0; i < static_cast<int>(notes.size()); ++i)
      indices.push_back(i);

  bool valid = true;
  for (const int index : indices)
    if (index < 0 || index >= static_cast<int>(notes.size()))
      valid = false;

  if (!valid)
    response->setProperty("error", "reset_notes: indice fuera de rango; no se aplico nada.");
  else
  {
    juce::Array<juce::var> resetIndices;
    for (const int index : indices)
    {
      if (pianoRoll.resetNoteToOriginal(index))
        resetIndices.add(index);
    }
    response->setProperty("reset_indices", juce::var(resetIndices));
    response->setProperty("ok", true);
  }
}

void MainComponent::handleMcpProbeAudio(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto &request = ctx.request;
  auto *response = &ctx.response;

  // D-267 (T2/T3/T7): huella del audio autoritativo. `buildPublishAudio`
  // es exactamente lo que el ARA publica (PluginProcessor.cpp, D-239), asi
  // que comparar hashes mide lo que el host recibe sin captura en tiempo
  // real ni bounce. hash de FNV-1a sobre los bits float del canal 0.
  const auto &audio = project->getAudioData();
  const int totalSamples = audio.waveform.getNumSamples();
  int first = static_cast<int>(request.getProperty("start_sample", 0));
  int last = static_cast<int>(request.getProperty("end_sample", totalSamples));
  first = juce::jlimit(0, totalSamples, first);
  last = juce::jlimit(first, totalSamples, last);
  auto hashRange = [first, last](const juce::AudioBuffer<float> &buffer) {
    juce::uint64 hash = 1469598103934665603ull;
    if (buffer.getNumChannels() <= 0)
      return juce::String("none");
    const auto *data = buffer.getReadPointer(0);
    const int end = std::min(last, buffer.getNumSamples());
    for (int i = first; i < end; ++i)
    {
      juce::uint32 bits = 0;
      std::memcpy(&bits, data + i, sizeof(bits));
      for (int byte = 0; byte < 4; ++byte)
      {
        hash ^= (bits >> (8 * byte)) & 0xFFu;
        hash *= 1099511628211ull;
      }
    }
    return juce::String::toHexString(static_cast<juce::int64>(hash));
  };
  double energy = 0.0;
  float peak = 0.0f;
  double originalEnergy = 0.0;
  float originalPeak = 0.0f;
  float stepWave = 0.0f;
  float stepOriginal = 0.0f;
  double diffWaveOriginal = 0.0;
  int diffCount = 0;
  int firstDiff = -1;
  int lastDiff = -1;
  auto published = project->buildPublishAudio();
  double diffPublishWave = 0.0;
  double diffPublishOriginal = 0.0;
  if (audio.waveform.getNumChannels() > 0)
  {
    const auto *data = audio.waveform.getReadPointer(0);
    const auto *original = audio.originalWaveform.getNumChannels() > 0
                               ? audio.originalWaveform.getReadPointer(0)
                               : nullptr;
    const auto *publishedData =
        published.getNumChannels() > 0 ? published.getReadPointer(0) : nullptr;
    const int end = std::min(last, audio.waveform.getNumSamples());
    for (int i = first; i < end; ++i)
    {
      energy += static_cast<double>(data[i]) * data[i];
      peak = std::max(peak, std::abs(data[i]));
      if (i > first)
        stepWave = std::max(stepWave, std::abs(data[i] - data[i - 1]));
      if (original != nullptr)
      {
        originalEnergy += static_cast<double>(original[i]) * original[i];
        originalPeak = std::max(originalPeak, std::abs(original[i]));
        if (i > first)
          stepOriginal = std::max(
              stepOriginal, std::abs(original[i] - original[i - 1]));
        const double diff = std::abs(static_cast<double>(data[i]) - original[i]);
        diffWaveOriginal = std::max(diffWaveOriginal, diff);
        if (diff > 1.0e-7)
        {
          ++diffCount;
          if (firstDiff < 0)
            firstDiff = i;
          lastDiff = i;
        }
      }
      if (publishedData != nullptr)
      {
        diffPublishWave = std::max(
            diffPublishWave,
            std::abs(static_cast<double>(publishedData[i]) - data[i]));
        if (original != nullptr)
          diffPublishOriginal = std::max(
              diffPublishOriginal,
              std::abs(static_cast<double>(publishedData[i]) - original[i]));
      }
    }
  }
  const int count = std::max(0, std::min(last, totalSamples) - first);
  response->setProperty("first_sample", first);
  response->setProperty("last_sample", last);
  response->setProperty("sample_rate", audio.sampleRate);
  response->setProperty("waveform_hash", hashRange(audio.waveform));
  response->setProperty("original_hash", hashRange(audio.originalWaveform));
  response->setProperty("publish_hash",
                        hashRange(project->buildPublishAudio()));
  response->setProperty("peak", static_cast<double>(peak));
  response->setProperty("rms",
                        count > 0 ? std::sqrt(energy / count) : 0.0);
  response->setProperty("original_peak", static_cast<double>(originalPeak));
  response->setProperty("original_rms",
                        count > 0 ? std::sqrt(originalEnergy / count) : 0.0);
  response->setProperty("step_waveform", static_cast<double>(stepWave));
  response->setProperty("step_original", static_cast<double>(stepOriginal));
  // D-267 (T2): diff contra la medida anterior (mismo tramo). Separa "el
  // audio no cambio" de "otro pase del mismo estado" y de "audio viejo".
  double diffPrevious = 0.0;
  int previousDiffs = 0;
  bool comparable = static_cast<int>(lastProbeSamples.size()) == count &&
                    lastProbeFirstSample == first;
  if (comparable && audio.waveform.getNumChannels() > 0)
  {
    const auto *data = audio.waveform.getReadPointer(0);
    for (int i = 0; i < count; ++i)
    {
      const double diff =
          std::abs(static_cast<double>(data[first + i]) -
                   lastProbeSamples[static_cast<size_t>(i)]);
      diffPrevious = std::max(diffPrevious, diff);
      if (diff > 1.0e-7)
        ++previousDiffs;
    }
  }
  response->setProperty("comparable_with_previous", comparable);
  response->setProperty("max_diff_previous", diffPrevious);
  response->setProperty("diff_samples_previous", previousDiffs);
  lastProbeSamples.assign(count, 0.0f);
  if (count > 0 && audio.waveform.getNumChannels() > 0)
  {
    const auto *data = audio.waveform.getReadPointer(0);
    for (int i = 0; i < count; ++i)
      lastProbeSamples[static_cast<size_t>(i)] = data[first + i];
  }
  lastProbeFirstSample = first;
  response->setProperty("max_diff_wave_original", diffWaveOriginal);
  response->setProperty("diff_samples", diffCount);
  response->setProperty("first_diff_sample", firstDiff);
  response->setProperty("last_diff_sample", lastDiff);
  response->setProperty("max_diff_publish_waveform", diffPublishWave);
  response->setProperty("max_diff_publish_original", diffPublishOriginal);
  response->setProperty("dirty_notes", project->hasDirtyNotes());
  response->setProperty("f0_dirty", project->hasF0DirtyRange());
  response->setProperty("render_generation",
                        static_cast<int>(renderState.generation));
  response->setProperty("ok", true);
}

void MainComponent::handleMcpDumpAudio(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto &request = ctx.request;
  auto *response = &ctx.response;

  // D-267 (T8): escribe el audio publicado (buildPublishAudio) a un WAV,
  // para que la escucha del usuario tenga el archivo exacto que el host
  // recibe, sin depender del bounce offline ni de la captura en vivo.
  const auto path = request.getProperty("path", "").toString();
  const auto &audio = project->getAudioData();
  const int totalSamples = audio.waveform.getNumSamples();
  int first = static_cast<int>(request.getProperty("start_sample", 0));
  int last = static_cast<int>(request.getProperty("end_sample", totalSamples));
  first = juce::jlimit(0, totalSamples, first);
  last = juce::jlimit(first, totalSamples, last);
  auto published = project->buildPublishAudio();
  if (path.isEmpty() || last <= first || published.getNumSamples() <= 0)
    response->setProperty("error", "dump_audio necesita path y un tramo con audio.");
  else
  {
    juce::File file(path);
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    auto stream = std::unique_ptr<juce::FileOutputStream>(file.createOutputStream());
    if (stream == nullptr)
      response->setProperty("error", "dump_audio: no se pudo abrir " + path);
    else
    {
      const int channels = std::max(1, published.getNumChannels());
      const int lastSample =
          std::min(last, published.getNumSamples());
      std::unique_ptr<juce::AudioFormatWriter> writer(
          juce::WavAudioFormat().createWriterFor(
              stream.get(), static_cast<double>(audio.sampleRate),
              static_cast<unsigned int>(channels), 24, {}, 0));
      if (writer == nullptr)
        response->setProperty("error", "dump_audio: formato no soportado.");
      else
      {
        stream.release();
        writer->writeFromAudioSampleBuffer(published, first,
                                           lastSample - first);
        writer.reset();
        response->setProperty("path", path);
        response->setProperty("first_sample", first);
        response->setProperty("last_sample", lastSample);
        response->setProperty("sample_rate", audio.sampleRate);
        response->setProperty("ok", true);
      }
    }
  }
}

void MainComponent::handleMcpSetSynthesisEngine(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto &request = ctx.request;
  auto *response = &ctx.response;

  const auto engineText = request.getProperty("engine", "").toString();
  SynthesisEngineType engine = SynthesisEngineType::Psola;
  bool valid = true;
  if (engineText == "PSOLA")
    engine = SynthesisEngineType::Psola;
  else if (engineText == "Pitchcore")
    engine = SynthesisEngineType::Pitchcore;
  else if (engineText == "Vocoder")
    engine = SynthesisEngineType::Vocoder;
  else
    valid = false;

  if (!valid)
    response->setProperty("error", "engine debe ser PSOLA, Pitchcore o Vocoder.");
  else if (isPlaying)
  {
    // D-288: misma regla que la UI.
    response->setProperty("error",
                          "Para cambiar de motor hay que parar la reproducciÃ³n (D-288).");
    response->setProperty("blocked_while_playing", true);
  }
  else
  {
    // Same path as the Rendering card, so the document records its own
    // engine instead of only the shared preference (D-174, I-19).
    settingsManager->setSynthesisEngineType(engine);
    settingsManager->saveConfig();
    project->setSynthesisEngine(engine);
    if (editorController)
      editorController->setSynthesisEngineType(engine);
    rerenderEditedNotes();
    notifyProjectDataChanged();
    response->setProperty("synthesis_engine", engineText);
    response->setProperty("ok", true);
  }
}

void MainComponent::handleMcpResetUiTrace(McpCommandContext &ctx)
{
  auto *response = &ctx.response;

  latencyTrace.resizeCount = 0;
  latencyTrace.firstResizeScrollBefore = 0.0;
  latencyTrace.firstResizeScrollAfter = 0.0;
  latencyTrace.firstResizeCursorVisibleBefore = false;
  latencyTrace.firstResizeCursorVisibleAfter = false;
  latencyTrace.firstResizeWidth = 0;
  latencyTrace.firstResizePps = 0.0;
  latencyTrace.firstResizeDuration = 0.0;
  latencyTrace.firstResizeVisibleWidth = 0;
  latencyTrace.layoutCount = 0;
  latencyTrace.lastLayoutScrollBefore = 0.0;
  latencyTrace.lastLayoutScrollAfter = 0.0;
  latencyTrace.scrollResetCount = 0;
  latencyTrace.scrollResetFrom = 0.0;
  latencyTrace.scrollResetTo = 0.0;
  latencyTrace.scrollResetAtMs = 0.0;
  latencyTrace.lastObservedScrollX = pianoRoll.getScrollX();
  latencyTrace.callbackResetCount = 0;
  latencyTrace.callbackResetFrom = 0.0;
  latencyTrace.callbackResetTo = 0.0;
  latencyTrace.callbackResetAtMs = 0.0;
  latencyTrace.lastCallbackScrollX = pianoRoll.getScrollX();
  latencyTrace.layoutScrollGuardActive = false;
  latencyTrace.layoutScrollGuardScroll = 0.0;
  latencyTrace.layoutScrollGuardUntilMs = 0.0;
  latencyTrace.layoutScrollGuardCursorVisible = false;
  latencyTrace.layoutScrollGuardRestoreCount = 0;
  latencyTrace.focusRestoreCount = 0;
  latencyTrace.paintHistoryCount = 0;
  latencyTrace.paintHistoryNext = 0;
  latencyTrace.lastSampledPaintCount = pianoRoll.getPaintCount();
  response->setProperty("ok", true);
}

void MainComponent::handleMcpPaintHistory(McpCommandContext &ctx)
{
  auto *response = &ctx.response;

  juce::Array<juce::var> samples;
  const int count = latencyTrace.paintHistoryCount;
  const int start = count < UiLatencyTrace::kPaintHistorySize
                        ? 0
                        : latencyTrace.paintHistoryNext;
  for (int i = 0; i < count; ++i)
  {
    const int index = (start + i) % UiLatencyTrace::kPaintHistorySize;
    const auto &sample =
        latencyTrace.paintHistory[static_cast<size_t>(index)];
    auto object = new juce::DynamicObject();
    object->setProperty("at_ms", sample.atMs);
    object->setProperty("scroll_x", sample.scrollX);
    object->setProperty("cursor_time", sample.cursorTime);
    object->setProperty("visible_width", sample.visibleWidth);
    object->setProperty("pixels_per_second", sample.pixelsPerSecond);
    object->setProperty("cursor_visible", sample.cursorVisible);
    object->setProperty("playback_active", sample.playbackActive);
    object->setProperty("paint_count",
                        static_cast<juce::int64>(sample.paintCount));
    object->setProperty("project_notes", sample.projectNotes);
    samples.add(juce::var(object));
  }
  response->setProperty("paint_count",
                        static_cast<juce::int64>(pianoRoll.getPaintCount()));
  response->setProperty("samples", juce::var(samples));
  response->setProperty("ok", true);
}

void MainComponent::handleMcpUiState(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto *response = &ctx.response;

  // D-180: measurement only. Internal timestamps let the probe compute the
  // latency without trusting the file-poll interval.
  auto span = [](double fromMs, double toMs) {
    return (fromMs > 0.0 && toMs >= fromMs) ? toMs - fromMs : -1.0;
  };
  response->setProperty("now_ms", nowMs());
  response->setProperty("wall_ms",
                        static_cast<double>(juce::Time::currentTimeMillis()));
  response->setProperty("playback_active", isPlaying);
  response->setProperty("paint_count",
                        static_cast<juce::int64>(pianoRoll.getPaintCount()));
  response->setProperty("paint_last_ms", pianoRoll.getLastPaintDurationMs());
  response->setProperty("paint_max_ms", pianoRoll.getMaxPaintDurationMs());
  response->setProperty("timer_gap_max_ms", latencyTrace.maxTimerGapMs);
  response->setProperty("exchange_last_ms", latencyTrace.lastExchangeMs);
  response->setProperty("exchange_max_ms", latencyTrace.maxExchangeMs);
  response->setProperty("region_refresh_last_ms",
                        latencyTrace.lastRegionRefreshMs);
  response->setProperty("region_refresh_max_ms",
                        latencyTrace.maxRegionRefreshMs);
  response->setProperty("archive_restore_last_ms",
                        latencyTrace.lastArchiveRestoreMs);
  response->setProperty("archive_restore_max_ms",
                        latencyTrace.maxArchiveRestoreMs);
  response->setProperty("activation_last_ms",
                        latencyTrace.lastActivationMs);
  response->setProperty("activation_max_ms",
                        latencyTrace.maxActivationMs);
  response->setProperty("activation_cancel_ms",
                        latencyTrace.lastActivationCancelMs);
  response->setProperty("activation_copy_ms",
                        latencyTrace.lastActivationCopyMs);
  response->setProperty("activation_parse_ms",
                        latencyTrace.lastActivationParseMs);
  response->setProperty("activation_install_ms",
                        latencyTrace.lastActivationInstallMs);
  response->setProperty("activation_focus_ms",
                        latencyTrace.lastActivationFocusMs);
  response->setProperty("activation_bind_ms",
                        latencyTrace.lastActivationBindMs);
  response->setProperty("activation_total_ms",
                        latencyTrace.lastActivationTotalMs);

  response->setProperty("selection_start_ms",
                        latencyTrace.selectionStartedMs);
  response->setProperty("selection_bound_ms",
                        latencyTrace.selectionBoundMs);
  response->setProperty("selection_first_paint_ms",
                        latencyTrace.selectionFirstPaintMs);
  response->setProperty("selection_bind_ms",
                        span(latencyTrace.selectionStartedMs,
                             latencyTrace.selectionBoundMs));
  response->setProperty("selection_paint_ms",
                        span(latencyTrace.selectionBoundMs,
                             latencyTrace.selectionFirstPaintMs));
  response->setProperty("selection_total_ms",
                        span(latencyTrace.selectionStartedMs,
                             latencyTrace.selectionFirstPaintMs));

  response->setProperty("play_state_ms", latencyTrace.playStateMs);
  response->setProperty("play_first_paint_ms",
                        latencyTrace.playFirstPaintMs);
  response->setProperty("play_state_to_paint_ms",
                        span(latencyTrace.playStateMs,
                             latencyTrace.playFirstPaintMs));
  response->setProperty("play_cursor_ms", latencyTrace.playCursorMs);
  response->setProperty("play_cursor_first_paint_ms",
                        latencyTrace.playCursorFirstPaintMs);
  response->setProperty("play_cursor_to_paint_ms",
                        span(latencyTrace.playCursorMs,
                             latencyTrace.playCursorFirstPaintMs));
  response->setProperty("play_cursor_visible",
                        latencyTrace.playCursorVisible);

  response->setProperty("stopped_seek_ms", latencyTrace.stoppedSeekMs);
  response->setProperty("stopped_seek_applied_ms",
                        latencyTrace.stoppedSeekAppliedMs);
  response->setProperty("stopped_seek_first_paint_ms",
                        latencyTrace.stoppedSeekFirstPaintMs);
  response->setProperty("stopped_seek_apply_ms",
                        span(latencyTrace.stoppedSeekMs,
                             latencyTrace.stoppedSeekAppliedMs));
  response->setProperty("stopped_seek_paint_ms",
                        span(latencyTrace.stoppedSeekAppliedMs,
                             latencyTrace.stoppedSeekFirstPaintMs));
  response->setProperty("stopped_seek_total_ms",
                        span(latencyTrace.stoppedSeekMs,
                             latencyTrace.stoppedSeekFirstPaintMs));
  response->setProperty("stopped_seek_cursor_visible",
                        latencyTrace.stoppedSeekCursorVisible);

  response->setProperty("scroll_x", pianoRoll.getScrollX());
  response->setProperty("cursor_time", pianoRoll.getCursorTime());
  response->setProperty("pixels_per_second",
                        static_cast<double>(pianoRoll.getPixelsPerSecond()));
  response->setProperty("visible_width",
                        pianoRoll.getVisibleContentWidth());
  response->setProperty("cursor_visible",
                        cursorIsVisible(pianoRoll.getCursorTime()));
  response->setProperty("window_width", getWidth());
  response->setProperty("window_height", getHeight());
  response->setProperty("piano_roll_width", pianoRoll.getWidth());
  response->setProperty("piano_roll_height", pianoRoll.getHeight());
  response->setProperty("resize_count", latencyTrace.resizeCount);
  response->setProperty("resize_at_ms", latencyTrace.lastResizeAtMs);
  response->setProperty("resize_scroll_before",
                        latencyTrace.lastResizeScrollBefore);
  response->setProperty("resize_scroll_after",
                        latencyTrace.lastResizeScrollAfter);
  response->setProperty("resize_cursor", latencyTrace.lastResizeCursor);
  response->setProperty("resize_cursor_visible_before",
                        latencyTrace.lastResizeCursorVisibleBefore);
  response->setProperty("resize_cursor_visible_after",
                        latencyTrace.lastResizeCursorVisibleAfter);
  response->setProperty("resize_width", latencyTrace.lastResizeWidth);
  response->setProperty("resize_height", latencyTrace.lastResizeHeight);
  response->setProperty("first_resize_scroll_before",
                        latencyTrace.firstResizeScrollBefore);
  response->setProperty("first_resize_scroll_after",
                        latencyTrace.firstResizeScrollAfter);
  response->setProperty("first_resize_cursor_visible_before",
                        latencyTrace.firstResizeCursorVisibleBefore);
  response->setProperty("first_resize_cursor_visible_after",
                        latencyTrace.firstResizeCursorVisibleAfter);
  response->setProperty("first_resize_width",
                        latencyTrace.firstResizeWidth);
  response->setProperty("first_resize_pps",
                        latencyTrace.firstResizePps);
  response->setProperty("first_resize_duration",
                        latencyTrace.firstResizeDuration);
  response->setProperty("first_resize_visible_width",
                        latencyTrace.firstResizeVisibleWidth);
  response->setProperty("layout_count", latencyTrace.layoutCount);
  response->setProperty("layout_scroll_before",
                        latencyTrace.lastLayoutScrollBefore);
  response->setProperty("layout_scroll_after",
                        latencyTrace.lastLayoutScrollAfter);
  response->setProperty("layout_pps_before",
                        latencyTrace.lastLayoutPpsBefore);
  response->setProperty("layout_duration_before",
                        latencyTrace.lastLayoutDurationBefore);
  response->setProperty("layout_visible_width_before",
                        latencyTrace.lastLayoutVisibleWidthBefore);
  response->setProperty("scroll_reset_count",
                        latencyTrace.scrollResetCount);
  response->setProperty("scroll_reset_from",
                        latencyTrace.scrollResetFrom);
  response->setProperty("scroll_reset_to",
                        latencyTrace.scrollResetTo);
  response->setProperty("scroll_reset_at_ms",
                        latencyTrace.scrollResetAtMs);
  response->setProperty("callback_reset_count",
                        latencyTrace.callbackResetCount);
  response->setProperty("callback_reset_from",
                        latencyTrace.callbackResetFrom);
  response->setProperty("callback_reset_to",
                        latencyTrace.callbackResetTo);
  response->setProperty("callback_reset_at_ms",
                        latencyTrace.callbackResetAtMs);
  response->setProperty("focus_at_ms", latencyTrace.lastFocusAtMs);
  response->setProperty("focus_span_start",
                        latencyTrace.lastFocusSpanStart);
  response->setProperty("focus_scroll_x", latencyTrace.lastFocusScrollX);
  response->setProperty("focus_cursor_time",
                        latencyTrace.lastFocusCursorTime);
  response->setProperty("focus_cursor_was_visible",
                        latencyTrace.lastFocusCursorWasVisible);
  response->setProperty("focus_cursor_visible_after",
                        latencyTrace.lastFocusCursorVisibleAfter);
  response->setProperty("focus_cursor_restored",
                        latencyTrace.lastFocusCursorRestored);
  response->setProperty("focus_restore_count",
                        latencyTrace.focusRestoreCount);
  response->setProperty("layout_guard_active",
                        latencyTrace.layoutScrollGuardActive);
  response->setProperty("layout_guard_scroll",
                        latencyTrace.layoutScrollGuardScroll);
  response->setProperty("layout_guard_restore_count",
                        latencyTrace.layoutScrollGuardRestoreCount);
  response->setProperty("selection_scroll_at_bound",
                        latencyTrace.selectionScrollAtBound);
  response->setProperty("selection_scroll_at_paint",
                        latencyTrace.selectionScrollAtPaint);
  response->setProperty("selection_cursor_visible_at_paint",
                        latencyTrace.selectionCursorVisibleAtPaint);
  response->setProperty("timeline_start", pianoRoll.getTimelineStart());
  response->setProperty("timeline_duration",
                        pianoRoll.getTimelineDuration());
  response->setProperty("project_notes",
                        project != nullptr
                            ? static_cast<int>(project->getNotes().size())
                            : 0);
  // D-267: verificacion de UI sin raton (bypass y aviso de motor).
  response->setProperty("bypass",
                        project != nullptr && project->isBypassProcessing());
  response->setProperty("bypass_button_visible",
                        toolbar.isBypassButtonVisible());
  response->setProperty("bypass_button_zone", "top_bar");
  response->setProperty("bypass_button_active", toolbar.isBypassActive());
  response->setProperty("bypass_view",
                        pianoRoll.isBypassView() ? "original_curve_gray"
                                                 : "edited");
  response->setProperty("block_notice_visible",
                        enginePanel.isBlockNoticeVisible());
  response->setProperty("block_notice_text",
                        enginePanel.getBlockNoticeText());
  response->setProperty("render_phase",
                        RenderState::phaseName(renderState.phase()));
  response->setProperty("ok", true);
}

void MainComponent::timerCallback()
{
  // D-180: measurement only. A 60 Hz tick that arrives late means the message
  // thread was blocked, which is different from a late state change.
  {
    const double timerNowMs = nowMs();
    if (latencyTrace.lastTimerMs > 0.0)
      latencyTrace.maxTimerGapMs =
          std::max(latencyTrace.maxTimerGapMs,
                   timerNowMs - latencyTrace.lastTimerMs);
    latencyTrace.lastTimerMs = timerNowMs;
  }

  // D-180-R: measurement only. Detect a scroll that collapses to the start
  // between ticks, independently of who caused it.
  {
    const double observedScroll = pianoRoll.getScrollX();
    if (latencyTrace.lastObservedScrollX > 100.0 &&
        observedScroll < 1.0 &&
        std::abs(pianoRoll.getCursorTime()) > 10.0)
    {
      ++latencyTrace.scrollResetCount;
      latencyTrace.scrollResetFrom = latencyTrace.lastObservedScrollX;
      latencyTrace.scrollResetTo = observedScroll;
      latencyTrace.scrollResetAtMs = nowMs();
    }
    latencyTrace.lastObservedScrollX = observedScroll;
  }

  if (latencyTrace.layoutScrollGuardActive &&
      nowMs() > latencyTrace.layoutScrollGuardUntilMs)
    latencyTrace.layoutScrollGuardActive = false;

  pollMcpControl();
  serviceEditRender();
  // V6: la falta de modelos GAME se pinta en el rail, nunca en un dialogo. El
  // estado lo publica EditorController::segmentIntoNotes (posiblemente desde
  // un hilo de analisis); aqui solo se recoge y se pinta.
  if (editorController != nullptr)
  {
    EditorController::GameModelsNotice notice;
    if (editorController->takeGameModelsNotice(notice))
    {
      if (notice.missing)
      {
        enginePanel.setBlockNotice(notice.summary, notice.detail);
        gameModelsNoticeText = notice.summary;
      }
      else if (gameModelsNoticeText.isNotEmpty() &&
               enginePanel.getBlockNoticeText() == gameModelsNoticeText)
      {
        enginePanel.setBlockNotice({});
        gameModelsNoticeText.clear();
      }
    }
  }
  // D-309: the border sweep is an animation, not a state change. The render
  // chain only repaints at its edges, so the left-to-right lighting needs the
  // 60 Hz tick while the sweep is active.
  if (pianoRoll.isSweepActive())
    pianoRoll.repaint();
  rescueStalledRender();
  catchUpStaleAudio();
  dispatchPendingDragAudition();

  // Handle throttled cursor updates (30Hz max)
  if (hasPendingCursorUpdate.load())
  {
    double position = pendingCursorTime.load();
    hasPendingCursorUpdate.store(false);

    if (previewRegionActive)
    {
      if (isPluginMode())
      {
        // ARA editor preview is driven locally below; host stopped/position
        // updates should not interrupt or move that preview.
      }
      else if (position >= previewRegionEndTime)
      {
        finishPreviewRegion(true);
        return;
      }
      else
      {
        pianoRoll.setPreviewPlaybackPosition(position);
        return;
      }
    }

    if (!previewRegionActive || !isPluginMode())
    {
      pianoRoll.setCursorTime(position);
      toolbar.setCurrentTime(position);

      // D-180: follow a stopped host seek as well as playback. The old rule
      // only moved the view while the transport was running, so a cursor
      // outside the window left the notes at the project start until play.
      const bool stoppedSeekMoved = pendingStoppedHostSeek;
      const bool suppressPlaybackFollow =
          juce::Time::getMillisecondCounterHiRes() <
          suppressPlaybackFollowUntilMs;
      if (pitchnet::shouldFollowCursor(isPlaying, stoppedSeekMoved) &&
          toolbar.isFollowPlayback() &&
          (!isPlaying || !suppressPlaybackFollow))
      {
        const double newScrollX = pitchnet::scrollXToRevealCursor(
            position, pianoRoll.getScrollX(),
            static_cast<double>(pianoRoll.getPixelsPerSecond()),
            pianoRoll.getVisibleContentWidth(),
            pianoRoll.getTimelineStart(),
            pianoRoll.getTimelineDuration());
        if (std::abs(newScrollX - pianoRoll.getScrollX()) > 0.01)
          pianoRoll.setScrollX(newScrollX);
      }

      // D-180: measurement only. The stopped-seek event is applied here; the
      // first paint after this point is reported by the timer.
      if (pendingStoppedHostSeek)
      {
        if (latencyTrace.stoppedSeekAppliedMs == 0.0)
        {
          latencyTrace.stoppedSeekAppliedMs = nowMs();
          latencyTrace.stoppedSeekPaintBase = pianoRoll.getPaintCount();
          latencyTrace.stoppedSeekCursorVisible = cursorIsVisible(position);
        }
        pendingStoppedHostSeek = false;
      }
    }
  }

  if (previewRegionActive && isPluginMode())
  {
    const double elapsedSeconds =
        (juce::Time::getMillisecondCounterHiRes() -
         previewRegionWallClockStartMs) /
        1000.0;
    const double previewDuration =
        std::max(0.0, previewRegionEndTime - previewRegionStartTime);
    if (previewDuration > 0.0)
    {
      if (elapsedSeconds >= previewDuration)
      {
        pianoRoll.setPreviewPlaybackPosition(previewRegionEndTime);
        finishPreviewRegion(true);
      }
      else
      {
        pianoRoll.setPreviewPlaybackPosition(previewRegionStartTime +
                                            elapsedSeconds);
      }
    }
  }

  if (isLoadingAudio.load())
  {
    const auto progress = static_cast<float>(loadingProgress.load());

    juce::String msg;
    {
      const juce::ScopedLock sl(loadingMessageLock);
      msg = loadingMessage;
    }

    toolbar.hideProgress();
    showAnalysisProgress(progress);
    lastLoadingMessage = msg;

    return;
  }

  if (lastLoadingMessage.isNotEmpty())
  {
    toolbar.hideProgress();
    hideAnalysisProgress();
    lastLoadingMessage.clear();
  }

  updateUiLatencyPaintTrace();

  // D-180-R3/R4: one sample per observed paint. The 60 Hz timer is enough for
  // the ~500 ms intermediate frame this round is about.
  {
    const auto paintCount = pianoRoll.getPaintCount();
    if (paintCount != latencyTrace.lastSampledPaintCount)
    {
      auto &sample =
          latencyTrace.paintHistory[static_cast<size_t>(
              latencyTrace.paintHistoryNext)];
      sample.atMs = nowMs();
      sample.scrollX = pianoRoll.getScrollX();
      sample.cursorTime = pianoRoll.getCursorTime();
      sample.visibleWidth = pianoRoll.getVisibleContentWidth();
      sample.pixelsPerSecond =
          static_cast<double>(pianoRoll.getPixelsPerSecond());
      sample.cursorVisible =
          cursorIsVisible(sample.cursorTime);
      sample.playbackActive = isPlaying;
      sample.paintCount = paintCount;
      sample.projectNotes = getProject() != nullptr
                                ? static_cast<int>(getProject()->getNotes().size())
                                : 0;
      latencyTrace.paintHistoryNext =
          (latencyTrace.paintHistoryNext + 1) %
          UiLatencyTrace::kPaintHistorySize;
      latencyTrace.paintHistoryCount = std::min(
          latencyTrace.paintHistoryCount + 1,
          UiLatencyTrace::kPaintHistorySize);
      latencyTrace.lastSampledPaintCount = paintCount;
      if (pendingOpenCursorReveal && sample.cursorVisible)
        pendingOpenCursorReveal = false;
    }
  }

  // D-180-R3 fallback: if setup did not call focusTimelineRange, reveal the
  // seeded cursor once the canvas has a real width.
  if (pendingOpenCursorReveal && getProject() != nullptr && !isPlaying)
  {
    const double openCursor = pianoRoll.getCursorTime();
    const int openWidth = pianoRoll.getVisibleContentWidth();
    const double openPps =
        static_cast<double>(pianoRoll.getPixelsPerSecond());
    if (openCursor > 0.01 && openWidth > 0 && openPps > 0.0)
    {
      pianoRoll.setScrollX(pitchnet::scrollXToRevealCursor(
          openCursor, pianoRoll.getScrollX(), openPps, openWidth,
          pianoRoll.getTimelineStart(), pianoRoll.getTimelineDuration()));
      if (cursorIsVisible(openCursor))
        pendingOpenCursorReveal = false;
    }
  }
}

bool MainComponent::keyPressed(const juce::KeyPress &key,
                               juce::Component * /*originatingComponent*/)
{
  // All keyboard shortcuts are now handled by ApplicationCommandManager
  // This method is kept for potential future non-command keyboard handling
  juce::ignoreUnused(key);
  return false;
}

void MainComponent::saveProject(bool saveAs)
{
  if (!juce::MessageManager::getInstance()->isThisTheMessageThread())
  {
    juce::Component::SafePointer<MainComponent> safeThis(this);
    juce::MessageManager::callAsync([safeThis, saveAs]()
                                    {
      if (safeThis != nullptr)
        safeThis->saveProject(saveAs); });
    return;
  }

  auto *project = getProject();
  if (!project)
    return;

  // P1b fase 4: no se persiste ningun bloque sucio. El flush corre antes de
  // escribir el fichero; si sigue en vuelo, el guardado se reanuda cuando la
  // cadena de flush termina (resynthesizeIncremental -> resumeSaveAfterFlush).
  if (!resumeSaveAfterFlush &&
      (project->hasDirtyNotes() || project->hasF0DirtyRange()))
  {
    resumeSaveAfterFlush = true;
    saveAsAfterFlush = saveAs;
    renderState.deferredRenderPending = true;
    playAfterFlush = false;
    toolbar.showProgress(TR("progress.synthesizing"));
    toolbar.setProgress(-1.0f);
    flushDirtyBlocks();
    if (renderState.flushChainActive)
      return; // the save resumes when the last block is clean
    resumeSaveAfterFlush = false;
  }

  project->uiWidth = getWidth();
  project->uiHeight = getHeight();

  auto ensureAudioSha = [project]()
  {
    auto audioFile = project->getFilePath();
    if (audioFile.existsAsFile())
      project->setAudioSha256(SHA256Utils::fileSHA256(audioFile));
  };

  auto target = saveAs ? juce::File{} : project->getProjectFilePath();
  if (target == juce::File{})
  {
    // Prevent re-triggering while dialog is open
    if (fileChooser != nullptr)
      return;

    // Default next to audio if possible
    auto audio = project->getFilePath();
    if (audio.existsAsFile())
      target = audio.withFileExtension("pitchnet");
    else
      target =
          juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
              .getChildFile("Untitled.pitchnet");

#if JUCE_WINDOWS && JUCE_MODAL_LOOPS_PERMITTED
    juce::FileChooser chooser(TR("dialog.save_project"), target, "*.pitchnet",
                              true, false, this);
    if (!chooser.browseForFileToSave(true))
      return;

    auto file = chooser.getResult();
    if (file == juce::File{})
      return;

    if (file.getFileExtension().isEmpty())
      file = file.withFileExtension("pitchnet");

    toolbar.showProgress(TR("progress.saving"));
    toolbar.setProgress(-1.0f);

    ensureAudioSha();
    const bool ok = ProjectSerializer::saveToFile(*project, file);
    if (ok)
      project->setProjectFilePath(file);

    toolbar.hideProgress();
    return;
#else
    fileChooser = std::make_unique<juce::FileChooser>(
        TR("dialog.save_project"), target, "*.pitchnet");

    auto chooserFlags = juce::FileBrowserComponent::saveMode |
                        juce::FileBrowserComponent::canSelectFiles |
                        juce::FileBrowserComponent::warnAboutOverwriting;

    juce::Component::SafePointer<MainComponent> safeThis(this);
    fileChooser->launchAsync(chooserFlags, [safeThis](
                                               const juce::FileChooser &fc)
                             {
      if (safeThis == nullptr)
        return;

      auto file = fc.getResult();
      safeThis->fileChooser
          .reset(); // Allow next dialog to open (must be after getResult)

      if (file == juce::File{})
        return;

      if (file.getFileExtension().isEmpty())
        file = file.withFileExtension("pitchnet");

      safeThis->toolbar.showProgress(TR("progress.saving"));
      safeThis->toolbar.setProgress(-1.0f);

      auto *project = safeThis ? safeThis->getProject() : nullptr;
      if (!project) {
        safeThis->toolbar.hideProgress();
        return;
      }
      auto audioFile = project->getFilePath();
      if (audioFile.existsAsFile())
        project->setAudioSha256(SHA256Utils::fileSHA256(audioFile));
      const bool ok = ProjectSerializer::saveToFile(*project, file);
      if (ok)
        project->setProjectFilePath(file);

      safeThis->toolbar.hideProgress(); });

    return;
#endif
  }

  toolbar.showProgress(TR("progress.saving"));
  toolbar.setProgress(-1.0f);

  ensureAudioSha();
  const bool ok = ProjectSerializer::saveToFile(*project, target);
  juce::ignoreUnused(ok);

  toolbar.hideProgress();
}

void MainComponent::openFile()
{
  fileDropController->openFile();
}

void MainComponent::refreshRecentFilesMenu()
{
  fileDropController->refreshRecentFilesMenu();
}

void MainComponent::addRecentFile(const juce::File &file)
{
  fileDropController->addRecentFile(file);
}

void MainComponent::refreshLocalisedText()
{
  // Command names and categories are read back from the string table every
  // time JUCE asks for them, so the menus only need to be told to reread.
  if (commandManager)
    commandManager->commandStatusChanged();

  if (menuHandler)
  {
    menuHandler->menuItemsChanged();

#if JUCE_MAC
    if (!isPluginMode())
    {
      macExtraAppleMenuItems = menuHandler->getMacExtraAppleMenu();
      juce::MenuBarModel::setMacMainMenu(menuHandler.get(),
                                         &macExtraAppleMenuItems);
    }
#endif
  }

  resized();
  repaint();
}

void MainComponent::openRecentFile(const juce::File &file)
{
  fileDropController->openRecentFile(file);
}

// openProjectFile and loadAudioFile implementations are in Main/MainComponent_ProjectIO.cpp

void MainComponent::analyzeAudio()
{
  auto *project = getProject();
  if (!project || !editorController)
    return;

  juce::Component::SafePointer<MainComponent> safeThis(this);
  editorController->analyzeAudioAsync(
      [safeThis](Project &projectRef)
      {
        if (safeThis == nullptr)
          return;
        safeThis->pianoRoll.setProject(&projectRef);
        safeThis->pianoRollView.setProject(&projectRef);
        safeThis->fitAnalyzedPitchRangeToView(projectRef);
        safeThis->pianoRoll.repaint();

        // Analysis may have fallen back to CPU inference and taken the
        // synthesis engine with it. Keep the Synthesis card showing whatever
        // is actually rendering.
        if (safeThis->editorController != nullptr)
          safeThis->parameterPanel.setSynthesisEngine(
              safeThis->editorController->getSynthesisEngineType());
      },
      [safeThis]()
      {
        if (safeThis == nullptr)
          return;
        safeThis->notifyProjectDataChanged();
      });
}

void MainComponent::analyzeAudio(
    Project &targetProject,
    const std::function<void(double, const juce::String &)> &onProgress,
    std::function<void()> onComplete)
{
  if (editorController)
  {
    editorController->analyzeAudio(targetProject, onProgress, onComplete);
  }
}

void MainComponent::zoomToFull()
{
  auto *project = getProject();
  if (project == nullptr)
    return;
  // The piano roll's widest zoom shows the whole timeline (down to
  // MIN_PIXELS_PER_SECOND for a long one); start at its left edge.
  pianoRoll.setPixelsPerSecond(0.0f, false);
  pianoRoll.setScrollX(pianoRoll.getTimelineStart() * pianoRoll.getPixelsPerSecond());
  onZoomChanged(pianoRoll.getPixelsPerSecond());
  if (pianoRoll.onScrollChanged)
    pianoRoll.onScrollChanged(pianoRoll.getScrollX());
  fitAnalyzedPitchRangeToView(*project);
}

void MainComponent::fitAnalyzedPitchRangeToView(Project &project)
{
  if (pianoRoll.getVisibleContentHeight() <= 0)
  {
    // D-176: the initial ARA selection can attach the project before the
    // canvas is sized; retry after layout instead of leaving the previous
    // track's pitch range on screen.
    hasPendingPitchFit = true;
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
    ARA_DIAG("fitPitchRange deferred notes=" +
             juce::String(static_cast<int>(project.getNotes().size())) +
             " height=0");
#endif
    return;
  }
  hasPendingPitchFit = false;
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  ARA_DIAG("fitPitchRange run notes=" +
           juce::String(static_cast<int>(project.getNotes().size())) +
           " height=" + juce::String(pianoRoll.getVisibleContentHeight()));
#endif

  float minMidi = std::numeric_limits<float>::max();
  float maxMidi = std::numeric_limits<float>::lowest();

  for (const auto &note : project.getNotes())
  {
    if (note.isRest())
      continue;

    const float midi = note.getAdjustedMidiNote();
    if (!std::isfinite(midi))
      continue;

    minMidi = std::min(minMidi, midi);
    maxMidi = std::max(maxMidi, midi);
  }

  if (minMidi == std::numeric_limits<float>::max())
  {
    const auto &f0 = project.getAudioData().f0;
    for (float freq : f0)
    {
      if (freq <= 50.0f || !std::isfinite(freq))
        continue;

      const float midi = freqToMidi(freq);
      if (!std::isfinite(midi))
        continue;

      minMidi = std::min(minMidi, midi);
      maxMidi = std::max(maxMidi, midi);
    }
  }

  // V2/D-373: the guide belongs to the track, so it takes part in the vertical
  // fit only while it overlaps the visible time window (the helper returns an
  // empty span otherwise and the zoom is left as it was). V1 measured 17 of 35
  // ghosts inside the 60-72 height window; including 53-74 keeps them all.
  const auto guidePitch = pianoRoll.getMidiGuideGhostPitchRangeInVisibleTime();
  if (guidePitch.first <= guidePitch.second)
  {
    minMidi = std::min(minMidi, guidePitch.first);
    maxMidi = std::max(maxMidi, guidePitch.second);
  }

  if (minMidi != std::numeric_limits<float>::max() && maxMidi >= minMidi)
  {
    maxMidi = std::min(maxMidi + 1.0f, static_cast<float>(MAX_MIDI_NOTE));
    pianoRoll.fitPitchRangeToView(minMidi, maxMidi);
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
    ARA_DIAG("fitPitchRange applied min=" + juce::String(minMidi, 2) +
             " max=" + juce::String(maxMidi, 2));
#endif
  }
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  else
    ARA_DIAG("fitPitchRange noData");
#endif
}

void MainComponent::exportFile()
{
  ExportController(*this).exportFile();
}

void MainComponent::exportMidiFile()
{
  ExportController(*this).exportMidiFile();
}

void MainComponent::play()
{
  auditionOutput.yieldToTransport(); // the user's transport choice wins
  auto *project = getProject();

  // In plugin mode, playback is controlled by the host. Update immediately for
  // responsiveness; host/ARA callbacks will keep the state in sync.
  if (isPluginMode())
  {
    if (onRequestHostPlayState)
      onRequestHostPlayState(true);
    isPlaying = true;
    toolbar.setPlaying(true);
    pianoRoll.setPlaybackActive(true);
    return;
  }

  if (!project || project->getAudioData().waveform.getNumSamples() == 0)
  {
    isPlaying = false;
    toolbar.setPlaying(false);
    pianoRoll.setPlaybackActive(false);
    return;
  }

  // Standalone mode: use AudioEngine for playback
  auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;

  const auto &loopRange = project->getLoopRange();
  if (loopRange.isValid())
  {
    double position = audioEngine->getPosition();
    if (position < loopRange.startSeconds || position >= loopRange.endSeconds)
    {
      audioEngine->seek(loopRange.startSeconds);
      pianoRoll.setCursorTime(loopRange.startSeconds);
      toolbar.setCurrentTime(loopRange.startSeconds);
    }
  }

  isPlaying = true;
  toolbar.setPlaying(true);
  pianoRoll.setPlaybackActive(true);
  audioEngine->play();
}

void MainComponent::pause()
{
  auditionOutput.yieldToTransport(); // the user's transport choice wins
  if (previewRegionActive)
  {
    finishPreviewRegion(true);
    return;
  }

  // In plugin mode, playback is controlled by the host
  if (isPluginMode())
  {
    if (onRequestHostPlayState)
      onRequestHostPlayState(false);
    isPlaying = false;
    toolbar.setPlaying(false);
    pianoRoll.setPlaybackActive(false);
    return;
  }

  // Standalone mode: use AudioEngine for playback
  auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;
  isPlaying = false;
  toolbar.setPlaying(false);
  pianoRoll.setPlaybackActive(false);
  audioEngine->pause();
}

void MainComponent::stop()
{
  auditionOutput.yieldToTransport(); // the user's transport choice wins
  if (previewRegionActive)
  {
    finishPreviewRegion(false);
  }

  // In plugin mode, playback is controlled by the host
  if (isPluginMode())
  {
    if (onRequestHostStop)
      onRequestHostStop();
    isPlaying = false;
    toolbar.setPlaying(false);
    pianoRoll.setPlaybackActive(false);
    seek(0.0);
    return;
  }

  // Standalone mode: use AudioEngine for playback
  auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;
  isPlaying = false;
  toolbar.setPlaying(false);
  pianoRoll.setPlaybackActive(false);
  audioEngine->stop();
  // With Auto Scroll off, don't jump the view back to the start.
  seek(0.0, toolbar.isFollowPlayback());
}

void MainComponent::seek(double time, bool scrollToCursor)
{
  // In plugin mode, request a host seek when the host supports it and update
  // the UI cursor immediately for responsiveness.
  if (isPluginMode())
  {
    // 'time' is project time; the host expects its own timeline.
    if (onRequestHostSeek)
      onRequestHostSeek(pianoRoll.projectToTimeline(time));
    pendingCursorTime.store(time);
    pianoRoll.setCursorTime(time);
    toolbar.setCurrentTime(time);
    return;
  }

  // Standalone mode: use AudioEngine for seeking
  auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;
  audioEngine->seek(time);
  pendingCursorTime.store(time);
  pianoRoll.setCursorTime(time);
  toolbar.setCurrentTime(time);

  if (!scrollToCursor)
    return;

  // Scroll view to make cursor visible
  float cursorX = static_cast<float>(time * pianoRoll.getPixelsPerSecond());
  float viewWidth = static_cast<float>(pianoRoll.getVisibleContentWidth());
  float scrollX = static_cast<float>(pianoRoll.getScrollX());

  // If cursor is outside visible area, scroll to show it
  if (cursorX < scrollX || cursorX > scrollX + viewWidth)
  {
    // Center cursor in view, or scroll to start if time is 0
    double newScrollX;
    if (time < 0.001)
    {
      newScrollX = 0.0; // Go to start
    }
    else
    {
      newScrollX =
          std::max(0.0, static_cast<double>(cursorX - viewWidth * 0.3));
    }
    pianoRoll.setScrollX(newScrollX);
  }
}

void MainComponent::previewNoteRegion(int startFrame, int endFrame)
{
  if (endFrame <= startFrame)
    return;
  auditionOutput.claim(AuditionOutput::Source::RegionPreview);

  const double startTime = framesToSeconds(startFrame);
  const double endTime = framesToSeconds(endFrame);
  if (endTime <= startTime)
    return;

  if (isPluginMode())
  {
    previewRegionActive = true;
    previewRegionStartTime = startTime;
    previewRegionEndTime = endTime;
    previewRegionReturnTime = pianoRoll.getCursorTime();
    previewRegionWallClockStartMs = juce::Time::getMillisecondCounterHiRes();
    previewRegionWasProjectPlaying = isPlaying;
    pianoRoll.setPreviewPlaybackState(true, startFrame, endFrame);
    pianoRoll.setPreviewPlaybackPosition(startTime);

    if (auto *project = getProject())
      auditionOutput.startHostPreview(AuditionOutput::Source::RegionPreview,
                                      *project, startFrame, endFrame);

    return;
  }

  auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;

  previewRegionActive = true;
  previewRegionStartTime = startTime;
  previewRegionEndTime = endTime;
  previewRegionReturnTime = pianoRoll.getCursorTime();
  previewRegionWallClockStartMs = juce::Time::getMillisecondCounterHiRes();
  previewRegionWasProjectPlaying = isPlaying;
  pianoRoll.setPreviewPlaybackState(true, startFrame, endFrame);
  pianoRoll.setPreviewPlaybackPosition(startTime);

  audioEngine->seek(startTime);
  audioEngine->play();
}

void MainComponent::finishPreviewRegion(bool restorePosition)
{
  if (!previewRegionActive)
    return;

  auditionOutput.release(AuditionOutput::Source::RegionPreview);
  const double returnTime = previewRegionReturnTime;
  const bool shouldResumeProjectPlayback =
      previewRegionWasProjectPlaying && restorePosition;
  previewRegionActive = false;
  previewRegionStartTime = 0.0;
  previewRegionWallClockStartMs = 0.0;
  previewRegionWasProjectPlaying = false;
  pianoRoll.setPreviewPlaybackState(false, 0, 0);

  if (isPluginMode())
  {
    auditionOutput.stopHostPreview();

    juce::ignoreUnused(shouldResumeProjectPlayback);
    hasPendingCursorUpdate.store(false);
    return;
  }

  if (auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr)
  {
    audioEngine->pause();
    if (restorePosition)
      audioEngine->seek(returnTime);
    if (shouldResumeProjectPlayback)
      audioEngine->play();
  }

  pendingCursorTime.store(returnTime);
  hasPendingCursorUpdate.store(false);
}

void MainComponent::auditionDraggedNote(const Note &note)
{
  if (!dragAuditionEnabled || noteDragAuditionSuppressed ||
      !resampledLoopAudition || note.isRest())
    return;

  // VariAudio acoustic feedback: while a segment is dragged its whole audio
  // repeats from the start; a new rendering is needed only when the pitch
  // (or the dragged segment) changes. The player keeps its position across
  // the swap, so the repetition does not restart on every pitch step.
  if (noteDragAuditionActive && &note == lastAuditionedNote &&
      std::abs(note.getAdjustedMidiNote() - lastAuditionedMidi) < 0.01f)
    return;
  if (noteDragAuditionActive && &note != lastAuditionedNote)
    noteDragAuditionBackendPreviewStarted = false; // new segment, new range
  lastAuditionedNote = &note;
  lastAuditionedMidi = note.getAdjustedMidiNote();

  std::vector<float> source;
  if (auto *project = getProject())
  {
    // Use the same timeline audio that the normal note-preview signal path
    // reads, rather than depending on optional/stale per-note clip caches.
    const auto &audioData = project->getAudioData();
    const auto &waveform = audioData.originalWaveform.getNumSamples() > 0
                               ? audioData.originalWaveform
                               : audioData.waveform;
    const int startFrame = note.getSrcStartFrame() >= 0
                               ? note.getSrcStartFrame()
                               : note.getStartFrame();
    const int endFrame = note.getSrcEndFrame() > startFrame
                             ? note.getSrcEndFrame()
                             : note.getEndFrame();
    const int startSample = juce::jlimit(0, waveform.getNumSamples(),
                                         startFrame * HOP_SIZE);
    const int endSample = juce::jlimit(startSample, waveform.getNumSamples(),
                                       endFrame * HOP_SIZE);
    if (endSample > startSample)
    {
      const auto *samples = waveform.getReadPointer(0);
      source.assign(samples + startSample, samples + endSample);
    }
  }

  if (source.empty())
    return;

  if (!noteDragAuditionActive)
  {
    noteDragAuditionActive = true;
    noteDragAuditionBackendPreviewStarted = false;
    auditionOutput.claim(AuditionOutput::Source::DraggedSegment);
    if (!isPluginMode())
    {
      auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
      if (!engine)
      {
        noteDragAuditionActive = false;
        auditionOutput.release(AuditionOutput::Source::DraggedSegment);
        return;
      }
      noteDragAuditionWasPlaying = engine->isPlaying();
      noteDragAuditionReturnTime = engine->getPosition();
    }
  }

  const float shift = note.getAdjustedMidiNote() - note.getOriginalMidiNote();
  noteDragAuditionStartFrame = note.getStartFrame();
  noteDragAuditionEndFrame = note.getEndFrame();
  pendingNoteDragAuditionSource = std::move(source);
  pendingNoteDragAuditionShift = shift;
  pendingNoteDragAuditionMidiNote = note.getAdjustedMidiNote();
  noteDragAuditionLastInputMs = juce::Time::currentTimeMillis();
  noteDragAuditionPending = true;
}

void MainComponent::dispatchPendingDragAudition()
{
  if (!noteDragAuditionActive || !noteDragAuditionPending ||
      !resampledLoopAudition)
    return;

  const auto now = juce::Time::currentTimeMillis();
  if (now - noteDragAuditionLastInputMs < noteDragAuditionDebounceMs)
    return;

  noteDragAuditionPending = false;
  resampledLoopAudition->request(std::move(pendingNoteDragAuditionSource),
                                 pendingNoteDragAuditionShift,
                                 pendingNoteDragAuditionMidiNote,
                                 /*wholeSegment*/ true);
}

void MainComponent::abandonDragAudition(bool stopSound)
{
  if (!noteDragAuditionActive)
    return;
  // The feedback lives only while the mouse is down, so an active audition
  // means a drag is in progress: keep it silent for the rest of that drag
  // (otherwise the next mouse move would start it again over the transport).
  noteDragAuditionSuppressed = true;
  auditionOutput.release(AuditionOutput::Source::DraggedSegment);
  if (stopSound)
    auditionOutput.stopLoop();
  if (resampledLoopAudition)
    resampledLoopAudition->cancel();
  noteDragAuditionActive = false;
  noteDragAuditionPending = false;
  noteDragAuditionBackendPreviewStarted = false;
  noteDragAuditionWasPlaying = false;
  lastAuditionedNote = nullptr;
  pendingNoteDragAuditionSource.clear();
}

void MainComponent::finishDraggedNoteAudition()
{
  // Mouse up ends the feedback, as in VariAudio.
  noteDragAuditionSuppressed = false;
  cancelDraggedNoteAudition();
}

void MainComponent::cancelDraggedNoteAudition()
{
  if (!noteDragAuditionActive)
    return;
  lastAuditionedNote = nullptr;
  auditionOutput.release(AuditionOutput::Source::DraggedSegment);

  if (resampledLoopAudition)
    resampledLoopAudition->cancel();
  noteDragAuditionPending = false;
  pendingNoteDragAuditionSource.clear();

  auditionOutput.stopLoop();
  if (isPluginMode())
  {
    noteDragAuditionActive = false;
    noteDragAuditionBackendPreviewStarted = false;
    return;
  }

  if (auto *engine = editorController ? editorController->getAudioEngine() : nullptr)
  {
    if (noteDragAuditionWasPlaying)
      engine->play();
    else
      engine->pause();
  }

  noteDragAuditionActive = false;
  noteDragAuditionBackendPreviewStarted = false;
  noteDragAuditionWasPlaying = false;
}

void MainComponent::auditionPianoKey(int midiNote)
{
  constexpr double bufferDurationSeconds = 1.0;
  constexpr double fallbackSampleRate = 44100.0;
  constexpr float amplitude = 0.18f;
  constexpr int fadeSamples = 256;

  const double sampleRate =
      getProject() && getProject()->getAudioData().sampleRate > 0
          ? static_cast<double>(getProject()->getAudioData().sampleRate)
          : fallbackSampleRate;
  const int samples =
      juce::jmax(2, juce::roundToInt(bufferDurationSeconds * sampleRate));
  juce::AudioBuffer<float> tone(1, samples);
  const double frequency = 440.0 * std::pow(2.0, (midiNote - 69) / 12.0);

  for (int sample = 0; sample < samples; ++sample)
  {
    const float fadeIn =
        juce::jmin(1.0f, static_cast<float>(sample) / fadeSamples);
    const float fadeOut = juce::jmin(
        1.0f, static_cast<float>(samples - 1 - sample) / fadeSamples);
    const float value = amplitude * fadeIn * fadeOut *
                        std::sin(juce::MathConstants<double>::twoPi * frequency *
                                 static_cast<double>(sample) / sampleRate);
    tone.setSample(0, sample, value);
  }

  // The key's tone replaces a still-sounding segment audition; take over its
  // transport state rather than reading the audition's own "playing" flag.
  const bool takeOverDrag = noteDragAuditionActive;
  const bool dragWasPlaying = noteDragAuditionWasPlaying;
  constexpr auto source = AuditionOutput::Source::PianoKey;
  auditionOutput.claim(source);

  if (isPluginMode())
  {
    // ARA starts the host preview signal flow for a range; the temporary tone
    // buffer then replaces that source in the established audition path.
    if (auto *project = getProject())
      auditionOutput.startHostPreview(source, *project, 0, 1);
    auditionOutput.playLoop(source, tone, sampleRate, /*wholeSegment*/ false);
  }
  else if (auto *engine = editorController ? editorController->getAudioEngine()
                                            : nullptr)
  {
    pianoKeyAuditionWasPlaying = takeOverDrag ? dragWasPlaying : engine->isPlaying();
    pianoKeyAuditionReturnTime = engine->getPosition();
    auditionOutput.playLoop(source, tone, sampleRate, /*wholeSegment*/ false);
  }
  else
  {
    auditionOutput.release(source);
    return;
  }

  pianoKeyAuditionActive = true;
}

void MainComponent::finishPianoKeyAudition()
{
  if (!pianoKeyAuditionActive)
    return;
  auditionOutput.release(AuditionOutput::Source::PianoKey);

  auditionOutput.stopLoop();
  if (auto *engine = !isPluginMode() && editorController
                         ? editorController->getAudioEngine()
                         : nullptr)
  {
    if (pianoKeyAuditionWasPlaying)
      engine->play();
    else
    {
      engine->pause();
      engine->seek(pianoKeyAuditionReturnTime);
    }
  }

  pianoKeyAuditionActive = false;
  pianoKeyAuditionWasPlaying = false;
}

void MainComponent::jumpTransport(bool forward)
{
  auto *project = getProject();
  if (!project)
    return;

  double currentTime = pendingCursorTime.load();
  if (!isPluginMode())
  {
    if (auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr)
      currentTime = audioEngine->getPosition();
  }

  const double duration = project->getAudioData().getDuration();
  double targetTime = currentTime;

  if (project->getTimelineDisplayMode() == TimelineDisplayMode::Beats)
  {
    const double bpm = juce::jlimit(20.0, 300.0, project->getTimelineTempoBpm());
    const int numerator = juce::jmax(1, project->getTimelineBeatNumerator());
    const int denominator = juce::jmax(1, project->getTimelineBeatDenominator());
    const double beatSeconds = (60.0 / bpm) * (4.0 / static_cast<double>(denominator));
    const double barSeconds = beatSeconds * static_cast<double>(numerator);

    if (barSeconds > 1.0e-6)
    {
      constexpr double epsilon = 1.0e-6;
      const double barPosition = currentTime / barSeconds;
      targetTime = forward
                       ? (std::floor(barPosition + epsilon) + 1.0) * barSeconds
                       : (std::ceil(barPosition - epsilon) - 1.0) * barSeconds;
    }
  }
  else
  {
    constexpr double epsilon = 1.0e-6;
    targetTime = forward
                     ? (std::floor(currentTime / 2.0 + epsilon) + 1.0) * 2.0
                     : (std::ceil(currentTime / 2.0 - epsilon) - 1.0) * 2.0;
  }

  seek(juce::jlimit(0.0, duration, targetTime));
}

void MainComponent::resynthesizeIncremental()
{

  auto *project = getProject();
  if (!project || !editorController)
  {
    return;
  }

  renderState.mcpRenderPending = true;
  // D-285: el vigilante cuenta desde la primera peticion viva de esta cadena.
  renderState.noteRenderInFlight(nowMs());
  ++renderState.generation;
  // D-266: que cubre este pase. El rango se afina con las notas sucias en la
  // rama del plugin (abajo); si no hay notas, se usa el rango F0.
  renderState.passRevision = dirtyRevision;
  renderState.passStartFrame = project->getF0DirtyRange().first;
  renderState.passEndFrame = project->getF0DirtyRange().second;
  pushSweepState();
  pianoRoll.repaint();

  toolbar.showProgress(TR("progress.synthesizing"));
  toolbar.setProgress(-1.0f);
  setToolGroupEnabled(false);
  showRenderStatus(ParameterPanel::RenderStatus::Rendering);

  if (isPluginMode() && onRequestBackendRender)
  {
    // D-227: remember which revision this render is for. If an edit arrives
    // before it completes, finishBackendRender re-renders instead of clearing
    // the newer dirty state.
    flushRenderRevision = dirtyRevision;
    // D-254: instantanea de lo que este pase incluye, por revision de nota y
    // del rango F0. Es lo unico que su cierre limpiara.
    flushDirtyNoteSnapshot.clear();
    const auto &notes = project->getNotes();
    int passStart = std::numeric_limits<int>::max();
    int passEnd = std::numeric_limits<int>::min();
    for (int index = 0; index < static_cast<int>(notes.size()); ++index)
    {
      const auto &note = notes[static_cast<size_t>(index)];
      if (note.isDirty())
      {
        flushDirtyNoteSnapshot.emplace_back(index, note.getDirtyRevision());
        passStart = std::min(passStart, note.getStartFrame());
        passEnd = std::max(passEnd, note.getEndFrame());
      }
    }
    if (passEnd > passStart)
    {
      renderState.passStartFrame = passStart;
      renderState.passEndFrame = passEnd;
    }
    const auto f0Range = project->getF0DirtyRange();
    flushF0SnapshotStart = f0Range.first;
    flushF0SnapshotEnd = f0Range.second;
    flushF0SnapshotRevision = project->getF0DirtyRevision();
    // D-292: identidad estructural. La instantanea se casa por indice; si un
    // split/merge cambia la lista antes del cierre, se descarta entera.
    flushSnapshotNoteCount = static_cast<int>(notes.size());
    flushSnapshotValid = true;
    onRequestBackendRender(*project);
    return;
  }

  flushSnapshotValid = false;

  // D-287: la revision que esta pasada en modo standalone representa, para
  // marcar el audio publicado cuando cierre bien.
  const auto thisPassRevision = renderState.passRevision;

  juce::Component::SafePointer<MainComponent> safeThis(this);
  editorController->resynthesizeIncrementalAsync(
      *project,
      [safeThis](const juce::String &message)
      {
        if (safeThis == nullptr)
          return;
        safeThis->toolbar.showProgress(message);
        // P1b fase 6: el barrido avanza con los repintados; el progreso del
        // render no toca el piano roll por su cuenta.
        safeThis->pianoRoll.repaint();
      },
      [safeThis, thisPassRevision](bool success)
      {
        if (safeThis == nullptr)
          return;

        safeThis->renderState.mcpRenderPending = false;
        safeThis->renderState.noteRenderClosed();
        safeThis->pushSweepState();

        safeThis->setToolGroupEnabled(true);
        safeThis->toolbar.hideProgress();
        safeThis->showRenderStatus(success ? ParameterPanel::RenderStatus::Done
                                           : ParameterPanel::RenderStatus::Failed);

        if (!success)
        {
          // D-285: un pase fallido no puede dejar clavada la cadena de flush
          // (el pestillo que dejaba el editor sin poder pedir otro render).
          safeThis->renderState.noteRenderClosed();
          if (safeThis->renderState.flushChainActive)
          {
            safeThis->renderState.flushChainActive = false;
            auto *chainProject = safeThis->getProject();
            const bool stillDirty =
                chainProject != nullptr &&
                (chainProject->hasDirtyNotes() ||
                 chainProject->hasF0DirtyRange());
            if (!stillDirty && safeThis->playAfterFlush)
            {
              safeThis->playAfterFlush = false;
              safeThis->play();
            }
            LOG("P1b: pase de edicion fallido; cadena liberada, queda pendiente");
          }
          return;
        }

        // P1b: the flush continues block by block. The project renders one
        // silence-bounded block per pass (D-197), so the transport waits until
        // none is left dirty.
        if (safeThis->renderState.flushChainActive)
        {
          auto *chainProject = safeThis->getProject();
          if (chainProject != nullptr &&
              (chainProject->hasDirtyNotes() || chainProject->hasF0DirtyRange()))
          {
            safeThis->resynthesizeIncremental();
            return;
          }

          safeThis->deferredRenders.clear();
          safeThis->pushSweepState();
          safeThis->renderState.flushChainActive = false;
          if (safeThis->playAfterFlush)
          {
            safeThis->playAfterFlush = false;
            safeThis->play();
          }
          // P1b fase 4: el guardado que esperaba al flush se reanuda aqui,
          // con los bloques ya limpios.
          if (safeThis->resumeSaveAfterFlush)
          {
            safeThis->resumeSaveAfterFlush = false;
            safeThis->saveProject(safeThis->saveAsAfterFlush);
          }
        }

        safeThis->pianoRoll.invalidateWaveformCache();
        safeThis->pianoRoll.repaint();
        if (safeThis->isPluginMode())
          safeThis->notifyProjectDataChanged();
        // D-287: el audio publicado ya representa la revision de este pase.
        safeThis->publishedRevision = thisPassRevision;
      },
      pendingIncrementalResynth,
      isPluginMode());
}

// P1b: an edit, an undo, an engine change, an MCP command or DAW automation
// only marks. The audio is not touched here; the blocks wait for Play.

void MainComponent::markRenderDirty()
{
  auto *project = getProject();
  if (project == nullptr || editorController == nullptr)
    return;

  const auto range = project->getDirtyFrameRange();
  if (range.first >= 0 && range.second > range.first)
    deferredRenders.markBlock(range.first, range.second);

  ++dirtyRevision;
  // D-285/2: una edicion nueva es intencion nueva: reinicia el presupuesto de
  // reintento, para que el trabajo no herede un Â«ya lo intenteÂ» viejo.
  retryAttemptsForRevision = 0;
  lastRetryRevision = 0;
  LOG("P1b: markRenderDirty rev=" + juce::String(dirtyRevision) +
      " range=[" + juce::String(range.first) + "," +
      juce::String(range.second) + ")");

  renderState.deferredRenderPending = true;
  // D-249 (politica A): toda edicion pide su render; el timer lo coalesce.
  renderState.editRenderScheduled = true;
  editRenderRequestedAtMs = juce::Time::getMillisecondCounterHiRes();
  pushSweepState();
  pianoRoll.repaint();
}

// D-249: un render al soltar la edicion, con debounce y coalescing. Se sirve
// desde el timer de la UI (nunca desde el hilo de audio). Mientras haya un
// render en vuelo o una cadena de Play activa no se lanza otro: al terminar,
// finishBackendRender re-renderiza si la revision cambio.
void MainComponent::serviceEditRender()
{
  if (!renderState.editRenderScheduled || renderState.editRenderInFlight)
    return;
  if (renderState.flushChainActive || renderState.mcpRenderPending)
    return;

  constexpr double kDebounceMs = 120.0;
  if (juce::Time::getMillisecondCounterHiRes() - editRenderRequestedAtMs <
      kDebounceMs)
    return;

  renderState.editRenderScheduled = false;

  auto *project = getProject();
  if (project == nullptr || editorController == nullptr)
    return;
  if (!project->hasDirtyNotes() && !project->hasF0DirtyRange())
  {
    // D-285/2: la cola del barrido puede tener un bloque que ya no responde a
    // ninguna nota sucia (su nota se limpio en otro pase). Si se deja, el
    // estado se queda en Dirty para siempre y el Play intenta un flush que no
    // puede limpiar nada.
    if (deferredRenders.dirtyBlockCount() > 0)
    {
      deferredRenders.clear();
      renderState.deferredRenderPending = false;
      pushSweepState();
      pianoRoll.repaint();
    }
    return;
  }

  LOG("P1b: edit render rev=" + juce::String(dirtyRevision) +
      " dirtyNotes=" + juce::String(project->hasDirtyNotes() ? 1 : 0) +
      " f0Dirty=" + juce::String(project->hasF0DirtyRange() ? 1 : 0));
  renderState.editRenderInFlight = true;
  resynthesizeIncremental();
}

// D-285: red por si un cierre se pierde igual. Si el estado dice que hay un
// render en vuelo pero no hay ninguna peticion viva durante 3 s, se suelta la
// cadena y se re-arma un intento (uno por revision). No es un parche del
// sintoma â€”ese lo cierran los pestillos de finishBackendRenderâ€”, es lo que
// impide que un cierre perdido vuelva a dejar el editor sin poder renderizar.
void MainComponent::rescueStalledRender()
{
  if (!renderState.shouldRescueStall(nowMs(), dirtyRevision))
    return;

  const bool wasChain = renderState.flushChainActive;
  renderState.lastRescueRevision = dirtyRevision;
  renderState.editRenderInFlight = false;
  renderState.flushChainActive = false;
  renderState.noteRenderClosed();

  auto *project = getProject();
  const bool stillDirty =
      project != nullptr &&
      (project->hasDirtyNotes() || project->hasF0DirtyRange());

  LOG("P1b: rescate del render atascado rev=" + juce::String(dirtyRevision) +
      " chain=" + juce::String(wasChain ? 1 : 0) +
      " stillDirty=" + juce::String(stillDirty ? 1 : 0));

  if (stillDirty)
  {
    // Sin debounce: ya se esperaron los 3 s del vigilante.
    renderState.editRenderScheduled = true;
    editRenderRequestedAtMs = 0.0;
    if (wasChain)
    {
      renderState.deferredRenderPending = true;
      flushDirtyBlocks();
    }
    else
    {
      serviceEditRender();
    }
    return;
  }

  renderState.deferredRenderPending = false;
  if (wasChain && playAfterFlush)
  {
    playAfterFlush = false;
    if (onRequestHostSeek)
      onRequestHostSeek(flushResumePosition);
    play();
  }
  if (resumeSaveAfterFlush)
  {
    resumeSaveAfterFlush = false;
    saveProject(saveAsAfterFlush);
  }
}

// D-287: el audio publicado tiene que ser el de la ultima revision editada.
// Medido en vivo (sesion del usuario, 24-11): con el transporte sonando y
// cambios rapidos de motor de bloque, `pass_revision=44 < dirty_revision=47`,
// nada agendado ni en vuelo, las notas ya limpias y el buffer publicado aun con
// el Vocoder mientras el modelo decia Pitchcore en las 42 notas. El estado se
// daba por `Published`/`quiescent`: no habia ni un contador que dijera "el audio
// va por detras".
//
// No se persigue el agujero concreto (hay varios historicos: D-247, D-285,
// D-285/2): se pone la invariante. Si el ultimo pase bueno es anterior a la
// revision actual y no hay nada en vuelo, se vuelve a pedir el render de las
// notas editadas, UNA vez por revision (mismo criterio que el vigilante).
void MainComponent::catchUpStaleAudio()
{
  if (publishedRevision >= dirtyRevision)
    return;
  if (renderState.editRenderScheduled || renderState.editRenderInFlight ||
      renderState.mcpRenderPending || renderState.flushChainActive)
    return;
  if (lastCatchUpRevision == dirtyRevision)
    return; // un intento por revision; un fallo persistente no gira sin fin
  if (playAfterFlush || resumeSaveAfterFlush)
    return; // una cadena viva lo sirve ella misma

  auto *project = getProject();
  if (project == nullptr || editorController == nullptr)
    return;

  lastCatchUpRevision = dirtyRevision;
  LOG("P1b: audio publicado en la rev " +
      juce::String(static_cast<juce::int64>(publishedRevision)) +
      " y el modelo en la " + juce::String(static_cast<juce::int64>(dirtyRevision)) +
      "; se vuelve a pedir el render de lo editado");

  // Se vuelve a marcar desde el modelo, no desde una cola que ya se perdio: la
  // nota es la verdad del proyecto.
  const int marked = project->markEditedNotesDirty();
  if (marked == 0 && !project->hasF0DirtyRange())
  {
    // Nada con audio propio: el modelo no puede sonar distinto de lo publicado.
    publishedRevision = dirtyRevision;
    return;
  }
  markRenderDirty();
  // `markRenderDirty` suma una revision: el presupuesto se consume en esa.
  lastCatchUpRevision = dirtyRevision;
  if (isPluginMode() && onPitchEditFinished)
    onPitchEditFinished();
}

// P1b fase 6: el barrido se alimenta de la cola, no del proyecto. Solo se
// muestra mientras hay un render en curso; con bloques sucios esperando a
// Play no se dibuja nada (el progreso vive en la barra superior).
void MainComponent::pushSweepState()
{
  const auto state = sweep::fromQueue(deferredRenders, renderState.mcpRenderPending);
  pianoRoll.setSweepState(state.active, state.blockStart, state.blockEnd,
                          state.remaining);
}

// P1b: Play from the UI. Renders the dirty blocks first and only then starts
// the transport; the cursor does not advance until the last block is done.
void MainComponent::flushDirtyBlocks()
{
  // D-292: una cadena de ediciÃ³n/cambio de motor en vuelo manda. El Play no la
  // cancela ni arranca otra: suena el Ãºltimo audio publicado y el cierre de esa
  // cadena pide el pase que falte. Antes, este camino (toolbar/UI) llamaba a
  // resynthesizeIncremental y el backend cancelaba el pase en curso.
  if (renderState.editRenderInFlight || renderState.mcpRenderPending)
  {
    LOG("D-292: flush pedido con un render en vuelo; no se reinicia la cadena");
    return;
  }
  if (!renderState.deferredRenderPending || renderState.flushChainActive)
    return;

  auto *project = getProject();
  if (project == nullptr || editorController == nullptr)
  {
    renderState.deferredRenderPending = false;
    return;
  }

  renderState.deferredRenderPending = false;
  renderState.flushChainActive = true;
  // D-290: cadena nueva, contadores a cero.
  chainPassesTotal = 0;
  chainPassesRevision = 0;
  chainPassesForRevision = 0;
  resynthesizeIncremental();
}

// P1b fase 3: the host started playback. With dirty blocks the transport is
// held back: stop, render, restart. Without them this returns false and the
// play edge goes through untouched (no stop/start).
bool MainComponent::flushDirtyBlocksForHostPlay()
{
  auto *project = getProject();
  if (project == nullptr || editorController == nullptr)
    return false;

  // D-292: Play no cancela una cadena en vuelo. Antes, pulsar Play con un render
  // de edicion/cambio de motor a medias paraba el transporte y pedia otro pase:
  // el backend cancelaba el que estaba y el trabajo se mezclaba con el plan
  // viejo. Ahora el transporte arranca con el ultimo audio publicado y el
  // render sigue en segundo plano; su cierre limpia y, si quedo trabajo, pide
  // su propia cadena.
  if (renderState.editRenderInFlight || renderState.mcpRenderPending)
  {
    LOG("D-292: Play con render en vuelo; suena el audio publicado y el render "
        "termina en su cadena");
    return false;
  }

  const bool hasDirtyBlocks =
      project->hasDirtyNotes() || project->hasF0DirtyRange();
  // Sin bloques en la cola ni rango F0 sucio no hay flush que hacer.
  if (deferredRenders.dirtyBlockCount() == 0 && !project->hasF0DirtyRange())
    return false;
  if (!hasDirtyBlocks || renderState.flushChainActive)
    return false;

  // D-285/2: un Play es intencion del usuario: se intenta el flush (stop ->
  // render -> play). Lo que NO puede pasar es que el transporte se quede
  // parado: `finishBackendRender` lo reanuda siempre, con el audio nuevo si no
  // queda trabajo y con el ultimo publicado si queda. Un fallo persistente
  // cuesta un stop/play por Play, nunca un play muerto.
  retryAttemptsForRevision = 0;
  lastRetryRevision = 0;

  // Peticiones ARA en cola: el host puede atenderlas tarde o ignorarlas.
  // P1b: stop -> flush -> start tambien en plugin; el silencio tapa el audio viejo.
  flushResumePosition = lastHostPlaybackSeconds;
  // P1b: un arrastre pendiente no debe sobrevivir al stop del flush.
  pianoRoll.dropTransientNotePointers();
  if (onRequestHostPlayState)
    onRequestHostPlayState(false);

  renderState.deferredRenderPending = true;
  playAfterFlush = true;
  flushDirtyBlocks();
  if (!renderState.flushChainActive)
  {
    playAfterFlush = false;
    if (onRequestHostPlayState)
      onRequestHostPlayState(true);
  }
  return true;
}

void MainComponent::rerenderEditedNotes()
{
  auto *project = getProject();
  if (!project || !editorController)
    return;

  // Marks exactly what an edit of those notes would mark, so the render
  // window and the splice points are the ones the edits themselves produce.
  if (project->markEditedNotesDirty() == 0)
    return;

  markRenderDirty();
  // D-247: este camino lo usan los cambios de motor del documento/bloque. En
  // modo plugin tiene que pedir el render como cualquier edicion: si solo se
  // marca sucio, la modificacion queda con render pendiente y ARA silencia la
  // region (a proposito) hasta que se recarga el documento.
  if (isPluginMode() && onPitchEditFinished)
    onPitchEditFinished();
}

void MainComponent::applyCorrectPitchMacro()
{
  if (getProject() == nullptr)
    return;
  // Same gesture as the inspector's Correct Pitch macro: one undoable step at
  // 100 %, which is what Melodyne's macro applies when its default is kept.
  pianoRoll.beginInspectorEdit(
      PianoRollComponent::InspectorParam::CorrectPitch);
  pianoRoll.setInspectorEditValue(100.0f);
  pianoRoll.endInspectorEdit();
}

void MainComponent::showQuantizeTimeMacroMenu(juce::Component* anchor,
                                               juce::Point<int> screenPoint)
{
  if (getProject() == nullptr)
    return;

  juce::PopupMenu menu;
  for (const int percent : {100, 75, 50, 25})
    menu.addItem(percent, juce::String(percent) + " %", true,
                 percent == lastQuantizeStrengthPercent);

  auto options = screenPoint.isOrigin()
                     ? juce::PopupMenu::Options().withTargetComponent(
                           anchor != nullptr ? anchor : &toolbar)
                     : juce::PopupMenu::Options().withTargetScreenArea(
                           juce::Rectangle<int>(screenPoint.x, screenPoint.y, 1,
                                                1));
  juce::Component::SafePointer<MainComponent> safeThis(this);
  menu.showMenuAsync(options, [safeThis](int result)
  {
    if (safeThis == nullptr || result <= 0)
      return;
    safeThis->lastQuantizeStrengthPercent = result;
    safeThis->pianoRoll.quantizeTimeSelection(result);
  });
}

void MainComponent::resetSelection(PianoRollComponent::NoteRestoreMode mode)
{
  pianoRoll.resetSelection(mode);
}

void MainComponent::showRenderStatus(ParameterPanel::RenderStatus status)
{
  const auto engine = editorController ? editorController->getSynthesisEngineType()
                                       : defaultSynthesisEngineType();
  parameterPanel.setRenderStatus(status, engine);
  const char *text = status == ParameterPanel::RenderStatus::Rendering ? "RenderingÃ¢â‚¬Â¦"
                     : status == ParameterPanel::RenderStatus::Done    ? "Last render: "
                     : status == ParameterPanel::RenderStatus::Failed  ? "Render failed"
                                                                       : "";
  juce::String summary = text;
  if (status == ParameterPanel::RenderStatus::Done ||
      status == ParameterPanel::RenderStatus::Failed)
    summary += engine == SynthesisEngineType::Vocoder   ? "Neural"
               : engine == SynthesisEngineType::Pitchcore ? "Pitchcore"
                                                          : "Classic";
  enginePanel.setRenderStatusText(summary);
}

void MainComponent::onNoteSelected(Note *note)
{
  parameterPanel.setSelectedNote(note);
  // D-309: the engine drawer reflects the selection immediately, not on its
  // 4 Hz timer. Without an explicit selection the block picker is disabled.
  enginePanel.setNoteEngine(note != nullptr && !note->isRest()
                                ? std::optional<NoteEngine>(note->getEngine())
                                : std::nullopt);
  pianoRoll.repaint();
}

void MainComponent::onPitchEdited()
{
  pianoRoll.repaint();
  pianoRollView.refreshOverview();
  parameterPanel.updateFromNote();
}

std::optional<NoteEngine> MainComponent::getSelectionNoteEngine() const
{
  auto *project = getProject();
  if (project == nullptr)
    return std::nullopt;
  // D-309: only an explicit selection. The inspector's "all notes" fallback
  // must never reach the block picker (it would change every phrase).
  for (auto *note : pianoRoll.getSelectedNotes())
    if (note != nullptr && !note->isRest() && !note->isDeleted())
      return note->getEngine();
  return std::nullopt;
}

int MainComponent::applyNoteEngineToSelection(NoteEngine engine)
{
  std::vector<int> selection;
  // D-309: same rule as the picker: explicit notes only.
  const auto targets = pianoRoll.getSelectedNotes();
  selection.reserve(targets.size());
  auto *project = getProject();
  if (project == nullptr)
    return 0;
  auto &notes = project->getNotes();
  for (auto *note : targets)
  {
    // Identity, not pointer arithmetic: the targets must be notes of this
    // project, and anything else is simply not part of the edit.
    for (int i = 0; i < static_cast<int>(notes.size()); ++i)
      if (&notes[static_cast<size_t>(i)] == note)
      {
        selection.push_back(i);
        break;
      }
  }
  if (selection.empty())
    return 0;

  return applyNoteEngineToIndices(selection, engine);
}

int MainComponent::applyNoteEngineToIndices(const std::vector<int> &indices,
                                            NoteEngine engine)
{
  auto *project = getProject();
  if (project == nullptr)
    return 0;
  // D-288: con el transporte sonando no se cambia el motor. Es la misma regla
  // que deshabilita el selector; aqui es la puerta de atras (menu, MCP).
  if (isPlaying)
  {
    LOG("engine block: rechazado, el transporte esta sonando (D-288)");
    enginePanel.setBlockNotice(
        "Para cambiar de motor, para la reproducciï¿½n.");
    return 0;
  }
  auto &notes = project->getNotes();
  if (notes.empty() || indices.empty())
    return 0;

  std::vector<int> selection;
  selection.reserve(indices.size());
  std::unordered_set<int> seen;
  for (const int index : indices)
    if (index >= 0 && index < static_cast<int>(notes.size()) &&
        seen.insert(index).second && !notes[static_cast<size_t>(index)].isRest())
      selection.push_back(index);
  if (selection.empty())
    return 0;

  // D-185: a new gesture replaces the previous explanation.
  lastRefusedEngineRequests.clear();
  lastBlockEngineOverwritten = 0;
  lastBlockEngineOutOfRange.clear();
  lastBlockEngineOverwrittenIndices.clear();

  const auto &audio = project->getAudioData();
  const auto &source = audio.originalWaveform.getNumSamples() > 0
                           ? audio.originalWaveform
                           : audio.waveform;
  const auto globalEngine = editorController
                                ? editorController->getSynthesisEngineType()
                                : defaultSynthesisEngineType();

  // D-257/D-258: the gesture is block-wide. Each selected note opens the
  // engine block that contains it (D-239) and the whole block takes the
  // engine; a block reached twice is applied once. The rule lives in one place
  // so the menu, the MCP and the renderer cannot disagree.
  std::vector<engineBlocks::BlockEngineEdit> plans;
  std::unordered_set<int> covered;
  for (const int anchor : selection)
  {
    auto plan = engineBlocks::planBlockEngineEdit(
        notes, anchor, engine, globalEngine, source, audio.sampleRate, HOP_SIZE);
    if (plan.blockNotes.empty())
      continue;
    bool alreadyCovered = false;
    for (const int index : plan.blockNotes)
      alreadyCovered |= covered.count(index) != 0;
    if (alreadyCovered)
      continue;
    for (const int index : plan.blockNotes)
      covered.insert(index);
    plans.push_back(std::move(plan));
  }

  std::vector<NoteEngineAction::Change> changes;
  bool soundChanges = false;
  int blockNotes = 0;
  for (auto &plan : plans)
  {
    lastBlockEngineOverwritten += plan.overwritten;
    blockNotes += static_cast<int>(plan.blockNotes.size());
    soundChanges |= plan.changesSound;
    for (const int index : plan.outOfBenefitRange)
      lastBlockEngineOutOfRange.push_back(index);
    for (const auto &edit : plan.edits)
    {
      auto &note = notes[static_cast<size_t>(edit.noteIndex)];
      // D-258 (4): choosing the Vocoder keeps the previous engine of every
      // note of the block so the choice can be undone to that exact split.
      note.setBlockEngineOverride(engine == NoteEngine::Vocoder
                                      ? edit.previous
                                      : NoteEngine::Inherit);
      changes.push_back({&note, edit.previous, edit.next});
      lastBlockEngineOverwrittenIndices.push_back(edit.noteIndex);
    }
  }
  std::sort(lastBlockEngineOutOfRange.begin(),
            lastBlockEngineOutOfRange.end());
  std::sort(lastBlockEngineOverwrittenIndices.begin(),
            lastBlockEngineOverwrittenIndices.end());

  if (!plans.empty())
  {
    juce::String message;
    message << "Motor " << noteEngineToString(engine) << ": "
            << lastBlockEngineOverwritten << " de " << blockNotes
            << " nota(s) del bloque cambian de motor.";
    if (!lastBlockEngineOverwrittenIndices.empty())
    {
      message << " Sobrescritas: ";
      for (size_t i = 0; i < lastBlockEngineOverwrittenIndices.size(); ++i)
      {
        if (i > 0)
          message << ", ";
        message << "#" << lastBlockEngineOverwrittenIndices[i];
      }
      message << ".";
    }
    if (engine == NoteEngine::Psola && !lastBlockEngineOutOfRange.empty())
    {
      message << "\nFuera del rango de beneficio del Vocoder [-1,5; +2,5] st ("
              << static_cast<int>(lastBlockEngineOutOfRange.size())
              << "): ";
      for (size_t i = 0; i < lastBlockEngineOutOfRange.size(); ++i)
      {
        if (i > 0)
          message << ", ";
        message << "#" << lastBlockEngineOutOfRange[i];
      }
      message << ". Se aplica el motor Clasico igualmente.";
    }
    LOG("engine block: " + message.replace("\n", " | "));
    lastEngineBlockMessage = message.replace("\n", " | ");
    // D-267 (T4): aviso visual no modal en el rail, mismo dato que el canal.
    enginePanel.setBlockNotice(message);
  }

  if (!changes.empty())
  {
    std::sort(changes.begin(), changes.end(), [](const auto &a, const auto &b) {
      return a.note->getStartFrame() < b.note->getStartFrame();
    });

    auto action = std::make_unique<NoteEngineAction>(
        std::move(changes), [this] { pianoRoll.repaint(); });
    action->redo();
    if (undoManager)
      undoManager->addAction(std::move(action));

    if (soundChanges)
    {
      // The engine decides how the audio is produced, so the affected notes
      // have to be rendered again; the action left them dirty and synth-dirty.
      markRenderDirty();
      notifyProjectDataChanged();
      // D-247: en modo plugin el render lo dispara este callback, igual que en
      // cualquier otra edicion de nota.
      if (isPluginMode() && onPitchEditFinished)
        onPitchEditFinished();
    }
    else
    {
      // El sonido no cambia (solo se borra el override guardado). Se descarta
      // la suciedad que la accion marco para que el publish no deje el ARA en
      // silencio esperando un render que no hace falta.
      for (const auto &edit : plans)
        for (const auto &change : edit.edits)
          notes[static_cast<size_t>(change.noteIndex)].clearDirty();
      notifyProjectDataChanged();
    }
  }

  variAudioInspector.refresh();
  // D-309: the colours follow the new engines immediately.
  pianoRoll.repaint();
  enginePanel.setNoteEngine(getSelectionNoteEngine());
  // D-258: inside a block there is no usable silence by definition, so a
  // block-wide gesture cannot be refused by D-129.
  return 0;
}

void MainComponent::applyBypassProcessing(bool bypassed)
{
  auto *project = getProject();
  if (project == nullptr)
    return;
  if (project->isBypassProcessing() == bypassed)
    return;

  // D-267 (S5): mismo camino que cualquier edicion audible (D-247): estado del
  // documento, dirty y render. Sin el render, el ARA silencia la region
  // mientras hay algo pendiente.
  project->setBypassProcessing(bypassed);
  markRenderDirty();
  // Tarea 3: la vista sigue al estado del documento (curva de fuente en gris).
  pianoRoll.setBypassView(bypassed);
  toolbar.setBypassState(bypassed);
  // El bypass no tiene notas sucias que renderizar: la publicacion la pide
  // onPitchEditFinished. La cola de bloques queda vacia para que el estado
  // derivado no se quede en Dirty (D-266) ni el ARA silencie la region.
  renderState.deferredRenderPending = false;
  renderState.editRenderScheduled = false;
  notifyProjectDataChanged();
  if (isPluginMode() && onPitchEditFinished)
    onPitchEditFinished();
}

void MainComponent::onZoomChanged(float pixelsPerSecond)
{
  if (isSyncingZoom)
    return;

  isSyncingZoom = true;

  // Update all components with zoom centered on cursor
  pianoRoll.setPixelsPerSecond(pixelsPerSecond, true);
  toolbar.setZoom(pixelsPerSecond);
  pianoRollView.repaintOverviewViewport();

  isSyncingZoom = false;
}

void MainComponent::notifyProjectDataChanged()
{
  refreshEditorChrome();
  if (onProjectDataChanged)
    onProjectDataChanged();
}

void MainComponent::setEditorUiMode(EditorUiMode mode)
{
  editorUiMode = mode;
  if (settingsManager != nullptr)
  {
    settingsManager->setAdvancedEditorMode(mode == EditorUiMode::Advanced);
    settingsManager->saveConfig();
  }
  toolbar.setUiMode(mode);
  workspace.setEditorMode(mode);
  pianoRollView.setEditorMode(mode);
  enginePanel.setEditorMode(mode);
  variAudioInspector.setEditorMode(mode);
  refreshEditorChrome();
  repaint();
}

void MainComponent::refreshEditorChrome()
{
  static const char *roots[] = {"C", "C#", "D", "D#", "E", "F",
                                "F#", "G", "G#", "A", "A#", "B"};
  static const char *modeKeys[] = {
      "scale.major", "scale.minor", "scale.blues", "scale.dorian",
      "scale.harmonic_minor", "scale.locrian", "scale.lydian",
      "scale.major_pentatonic", "scale.melodic_minor",
      "scale.minor_pentatonic", "scale.mixolydian", "scale.phrygian",
      "scale.phrygian_dominant", "scale.whole_tone"};

  const auto *project = getProject();
  const int root = project != nullptr ? juce::jlimit(0, 11, project->getScaleRootNote()) : 0;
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
  toolbar.setScaleSummary(roots[root], mode);
  if (project != nullptr)
    toolbar.setTempoSummary(juce::String(project->getTimelineTempoBpm(), 2));

  if (project != nullptr)
  {
    switch (project->getTimelineGridDivision())
    {
    case TimelineGridDivision::Eighth:        toolbar.setGridSummary("1/8"); break;
    case TimelineGridDivision::Sixteenth:     toolbar.setGridSummary("1/16"); break;
    case TimelineGridDivision::ThirtySecond:  toolbar.setGridSummary("1/32"); break;
    case TimelineGridDivision::Quarter:
    default:                                  toolbar.setGridSummary("1/4"); break;
    }
  }

  const auto engine = settingsManager != nullptr ? settingsManager->getSynthesisEngineType()
                                                 : defaultSynthesisEngineType();
  // D-309: the canvas paints "Seguir global" with the engine it will render.
  const std::optional<SynthesisEngineType> documentEngine =
      project != nullptr ? project->getSynthesisEngine()
                         : std::optional<SynthesisEngineType>{};
  pianoRoll.setGlobalSynthesisEngine(
      pitchnet::displayedSynthesisEngine(documentEngine, engine));
  toolbar.setEngineSummary(engine == SynthesisEngineType::Vocoder   ? "Neural"
                           : engine == SynthesisEngineType::Pitchcore ? "Pitchcore"
                                                                      : "Classic");
  enginePanel.setSynthesisEngine(engine);
  toolbar.setUiMode(editorUiMode);
  if (project != nullptr)
  {
    const bool bypass = project->isBypassProcessing();
    // Tarea 2/3: boton de la barra y vista de la curva de fuente.
    toolbar.setBypassState(bypass);
    pianoRoll.setBypassView(bypass);
  }
}

void MainComponent::applyProjectSynthesisEngine()
{
  auto *project = getProject();
  if (project == nullptr)
    return;
  const auto preference = settingsManager != nullptr
                              ? settingsManager->getSynthesisEngineType()
                              : defaultSynthesisEngineType();
  const auto engine = pitchnet::displayedSynthesisEngine(
      project->getSynthesisEngine(), preference);
  if (editorController)
    editorController->setSynthesisEngineType(engine);
  parameterPanel.setSynthesisEngine(engine);
}

void MainComponent::undo()
{
  // Restore any transient anchor preview before changing history.
  pianoRoll.cancelPitchDrawingPreview();
  // Cmd+Z during an inspector slider drag: commit the gesture first, so undo
  // takes it back instead of leaving it with pointers into a rebuilt list.
  pianoRoll.endInspectorEdit();

  if (undoManager && undoManager->canUndo())
  {
    LOG("history: undo " + undoManager->getUndoName());
    afterHistoryChange(undoManager->undo());
  }
}

void MainComponent::redo()
{
  // Restore any transient anchor preview before changing history.
  pianoRoll.cancelPitchDrawingPreview();
  pianoRoll.endInspectorEdit();

  if (undoManager && undoManager->canRedo())
  {
    LOG("history: redo " + undoManager->getRedoName());
    afterHistoryChange(undoManager->redo());
  }
}

void MainComponent::afterHistoryChange(bool requiresResynthesis)
{
  // Undo/redo can rebuild the note list (split, merge), so hover and smart
  // control pointers into it must not survive.
  pianoRoll.dropTransientNotePointers();
  parameterPanel.updateFromNote();
  pianoRoll.invalidateBasePitchCache(); // Refresh cache after note split etc.
  pianoRoll.repaint();
  pianoRollView.refreshOverview();

  if (requiresResynthesis && getProject())
  {
    // Don't mark all notes as dirty - the action marked the notes it changed
    // and set any F0 dirty range. This avoids synthesizing the entire project.
    markRenderDirty();
    // D-247: mismo motivo que en el cambio de motor por nota. Un undo/redo en
    // modo plugin tiene que pedir el render de verdad; marcar sucio no llega
    // al renderer del host.
    if (isPluginMode() && onPitchEditFinished)
      onPitchEditFinished();
  }

  // Update command states (undo/redo availability changed)
  if (commandManager)
    commandManager->commandStatusChanged();
}

void MainComponent::setEditMode(EditMode mode)
{
  pianoRoll.setEditMode(mode);
  toolbar.setEditMode(mode);

  // Update command states (draw mode toggle state changed)
  if (commandManager)
    commandManager->commandStatusChanged();
}

void MainComponent::setToolGroupEnabled(bool enabled)
{
  toolGroupEnabled = enabled;
  toolbar.setToolGroupEnabled(enabled);

  if (commandManager)
    commandManager->commandStatusChanged();
}

void MainComponent::segmentIntoNotes()
{
  auto *project = getProject();
  if (!project || !editorController)
    return;

  juce::Component::SafePointer<MainComponent> safeThis(this);
  editorController->segmentIntoNotesAsync(
      [safeThis](Project &projectRef)
      {
        if (safeThis == nullptr)
          return;
        safeThis->pianoRoll.setProject(&projectRef);
        safeThis->pianoRollView.setProject(&projectRef);
      },
      [safeThis]()
      {
        if (safeThis == nullptr)
          return;
        safeThis->pianoRoll.invalidateBasePitchCache();
        safeThis->pianoRoll.repaint();
      });
}

void MainComponent::segmentIntoNotes(Project &targetProject)
{
  if (editorController)
  {
    editorController->segmentIntoNotes(targetProject, [this]()
                                       {
      pianoRoll.invalidateBasePitchCache();
      pianoRoll.repaint(); },
                                       [this](double progress)
                                       { showAnalysisProgress(progress); });
    hideAnalysisProgress();
  }
}

void MainComponent::showAnalysisProgress(double progress)
{
  pianoRollView.dismissPitchCenterPopup();
  analysisProgressPopup.setProgress(progress);
  if (!analysisBackdrop.isVisible())
    analysisBackdrop.setVisible(true);
  analysisBackdrop.toFront(false);

  if (!analysisProgressPopup.isVisible())
    analysisProgressPopup.setVisible(true);
  analysisProgressPopup.toFront(false);
}

void MainComponent::hideAnalysisProgress()
{
  if (analysisProgressPopup.isVisible())
    analysisProgressPopup.setVisible(false);
  if (analysisBackdrop.isVisible())
    analysisBackdrop.setVisible(false);
}

void MainComponent::finishBackendRender(bool success)
{
  // D-287: la revision que este pase representa. Se captura antes de nada:
  // el relanzamiento de abajo vuelve a llamar a resynthesizeIncremental y
  // reescribe passRevision.
  const auto committedRevision = renderState.passRevision;
  renderState.mcpRenderPending = false;
  // D-285: el reloj del vigilante solo corre entre peticion y cierre.
  renderState.noteRenderClosed();
  pushSweepState();
  setToolGroupEnabled(true);
  toolbar.hideProgress();
  showRenderStatus(success ? ParameterPanel::RenderStatus::Done
                           : ParameterPanel::RenderStatus::Failed);

  // P1b: el flush de Play acabo; se limpian los bloques renderizados (misma
  // operacion que la ruta standalone), se baja la cadena y se arranca.
  // D-249: el render al soltar la edicion (politica A) usa el mismo cierre,
  // sin tocar el transporte. Asi el estado sucio del editor no puede quedarse
  // puesto (que es lo que deja la region muda por renderPending).
  renderState.editRenderInFlight = false;

  // D-285: la instantanea se consume SIEMPRE. Antes, con `success == false`,
  // este bloque se saltaba entero y los pestillos (`flushChainActive`) se
  // quedaban clavados: despues ya no habia nadie que pudiera renderizar.
  auto *projectNow = getProject();
  // D-285/2: un cierre SIN instantanea no decide nada. La cadena de
  // `EditorController` entrega `onComplete` y ademas relanza el pase con el
  // mismo callback, asi que despues de un cierre bueno puede llegar un segundo
  // cierre del relanzamiento (que no encontro nada que hacer). Ese cierre no
  // puede juzgar el trabajo pendiente: ni limpia, ni reintenta, ni deja la cola
  // clavada; solo desmonta y devuelve el transporte. Sin esto, el segundo
  // cierre veia un rango F0 sucio que no habia pedido y se quedaba con
  // `deferred_pending` para siempre (medido en vivo: phase=Dirty, nada en vuelo,
  // play que se paraba a los 100 ms).
  const bool hadSnapshot = flushSnapshotValid;
  // D-292: si la lista de notas cambio (split/merge), los indices de la
  // instantanea ya no identifican las mismas notas. No se limpia nada, no se
  // da la revision por publicada y el cierre pide una cadena nueva con un plan
  // reconstruido desde la estructura actual.
  const bool structureChanged =
      hadSnapshot && projectNow != nullptr &&
      static_cast<int>(projectNow->getNotes().size()) !=
          flushSnapshotNoteCount;
  if (flushSnapshotValid)
  {
    // D-254: se limpia solo lo que este pase renderizo, por revision. Lo que
    // llego despues conserva su dirty (D-227 no borra la edicion nueva) y se
    // pide su propio pase aqui abajo. Un pase fallido no limpia nada.
    if (success && projectNow != nullptr && !structureChanged)
      projectNow->clearDirtyForPass(flushDirtyNoteSnapshot, flushF0SnapshotStart,
                                    flushF0SnapshotEnd, flushF0SnapshotRevision);
    if (structureChanged)
      LOG("D-292: la lista de notas cambio durante el render; se descarta la "
          "instantanea y se reconstruye el plan");
    flushDirtyNoteSnapshot.clear();
    flushSnapshotValid = false;
  }

  const bool stillDirty =
      hadSnapshot && projectNow != nullptr &&
      (structureChanged || projectNow->hasDirtyNotes() ||
       projectNow->hasF0DirtyRange());

  // D-287: este pase commiteo lo que su instantanea cubria; a partir de aqui el
  // audio publicado representa esa revision. Si llego mas trabajo durante el
  // pase, `dirtyRevision` ya la supera y el catch-up (o el re-render de abajo)
  // se encarga. Un cierre sin instantanea no dice nada y no toca la marca.
  if (success && hadSnapshot && !structureChanged)
    publishedRevision = committedRevision;

  LOG("P1b: finishBackendRender rev=" + juce::String(dirtyRevision) +
      " requestRev=" + juce::String(flushRenderRevision) +
      " success=" + juce::String(success ? 1 : 0) +
      " snapshot=" + juce::String(hadSnapshot ? 1 : 0) +
      " stillDirty=" + juce::String(stillDirty ? 1 : 0));

  // Camino bueno con trabajo nuevo: el pase siguiente, sin tocar la cadena
  // (D-227/D-254).
  if (success && stillDirty)
  {
    // D-290: contabilidad por revision. Cada pase que no deja el proyecto
    // limpio suma; al pasar del tope se deja de re-lanzar (suelta la cadena y
    // el transporte vuelve a sonar con el ultimo publicado). Antes esto podia
    // re-lanzarse indefinidamente y el Play no arrancaba nunca.
    if (chainPassesRevision != dirtyRevision)
    {
      chainPassesRevision = dirtyRevision;
      chainPassesForRevision = 0;
    }
    ++chainPassesForRevision;
    ++chainPassesTotal;
    if (chainPassesForRevision > kMaxChainPassesPerRevision ||
        chainPassesTotal > kMaxChainPassesTotal)
    {
      LOG("P1b: rev " + juce::String(dirtyRevision) + " con " +
          juce::String(chainPassesForRevision) + " pases (" +
          juce::String(chainPassesTotal) +
          " en la cadena) sin limpiar; se suelta la cadena (D-290)");
      renderState.deferredRenderPending = true;
      renderState.editRenderScheduled = false;
      chainPassesTotal = 0;
      // Cae al desmontaje de abajo en vez de re-lanzar.
    }
    else
    {
      if (!renderState.flushChainActive)
        renderState.editRenderInFlight = true;
      resynthesizeIncremental();
      return;
    }
  }

  if (!stillDirty)
  {
    deferredRenders.clear();
    renderState.deferredRenderPending = false;
    // D-266: ya no queda nada en vuelo ni en cola; el estado derivado pasa a
    // Published aunque haya sido un render de edicion (no de Play).
  }

  // D-285: la cadena se desmonta en todo final. Si este flush paro el
  // transporte, vuelve a sonar SIEMPRE: con el audio nuevo si no queda nada
  // pendiente y con el ultimo publicado si queda. Un play que se queda parado
  // es otro mute, solo que del transporte.
  if (renderState.flushChainActive)
  {
    renderState.flushChainActive = false;
    // D-285/2: pase lo que pase con el trabajo pendiente, el transporte vuelve
    // a sonar (con el audio nuevo si esta listo, con el ultimo publicado si
    // no). Un play que se queda parado es otro mute, solo que del transporte;
    // el reintento sigue en segundo plano.
    if (playAfterFlush)
    {
      playAfterFlush = false;
      if (onRequestHostSeek)
        onRequestHostSeek(flushResumePosition);
      play();
    }
  }

  // P1b fase 4: el guardado que esperaba al flush se reanuda aqui, con los
  // bloques ya limpios.
  if (!stillDirty && resumeSaveAfterFlush)
  {
    resumeSaveAfterFlush = false;
    saveProject(saveAsAfterFlush);
  }

  // Fallo con trabajo pendiente: se re-arma un intento, con presupuesto de uno
  // por revision (D-285). Agotado el presupuesto, el trabajo queda pendiente
  // hasta la siguiente edicion o Play, se dice en el LOG y **el transporte no se
  // bloquea**: `flushDirtyBlocksForHostPlay` ya no para un Play cuyo trabajo
  // agoto el presupuesto (D-285/2), asi que el Play suena con el ultimo audio
  // publicado en vez de morir a los milisegundos.
  if (stillDirty)
  {
    // D-285/2: el presupuesto no puede ser un callejon sin salida. Se agenda
    // con una espera (un fallo transitorio se resuelve; una cancelacion del
    // vocoder deja paso al pase siguiente). Con tope, para no girar sin fin.
    if (lastRetryRevision == dirtyRevision &&
        retryAttemptsForRevision >= kMaxRetryAttempts)
    {
      LOG("P1b: cierre fallido sin mas reintentos (rev " +
          juce::String(dirtyRevision) + "); queda pendiente hasta la proxima "
          "edicion o Play");
      renderState.deferredRenderPending = true;
      return;
    }
    if (lastRetryRevision != dirtyRevision)
    {
      lastRetryRevision = dirtyRevision;
      retryAttemptsForRevision = 0;
    }
    ++retryAttemptsForRevision;
    renderState.deferredRenderPending = true;
    renderState.editRenderScheduled = true;
    editRenderRequestedAtMs =
        juce::Time::getMillisecondCounterHiRes() + kRetryBackoffMs;
    return;
  }

  if (!success)
    return;

  pianoRoll.invalidateWaveformCache();
  pianoRoll.repaint();
}

// D-285/2, corregido en D-286: la curva se dibuja y se sintetiza desde base +
// delta, y las notas se dibujan desde su centro. `curve_vs_notes_st` del
// heartbeat mide cuanto se separa la BASE del centro de las notas; el delta
// (vibracion, portamento, drift) no cuenta: es la fuente, no un desfase. La
// reparacion es SOLO al cargar (restoreProjectSnapshot/restoreProjectJson), no
// periodica: reparar en caliente cambiaria el audio sin que el usuario lo pida.
void MainComponent::showSettings()
{
  if (!settingsOverlay)
  {
    // Pass AudioDeviceManager only in standalone mode
    juce::AudioDeviceManager *deviceMgr = nullptr;
    if (!isPluginMode() && editorController &&
        editorController->getAudioEngine())
      deviceMgr = &editorController->getAudioEngine()->getDeviceManager();

    settingsOverlay =
        std::make_unique<SettingsOverlay>(settingsManager.get(), deviceMgr);
    addAndMakeVisible(settingsOverlay.get());
    settingsOverlay->setVisible(false);
    settingsOverlay->onClose = [this]()
    {
      if (settingsOverlay)
        settingsOverlay->setVisible(false);
    };

    settingsOverlay->getSettingsComponent()->onSettingsChanged = [this]()
    {
      settingsManager->applySettings();
      reloadInferenceModels(true);
      // Execution provider or device may have changed; both decide what the
      // Rendering card's device row offers.
      refreshRenderDeviceOptions();
    };
    settingsOverlay->getSettingsComponent()->canChangeDevice = [this]()
    {
      return !isInferenceBusy();
    };
    settingsOverlay->getSettingsComponent()->onPitchDetectorChanged =
        [this](PitchDetectorType type)
    {
      if (editorController)
        editorController->setPitchDetectorType(type);
    };
    settingsOverlay->getSettingsComponent()->onShowSegmentsDebugChanged =
        [this](bool show)
    {
      if (settingsManager)
      {
        settingsManager->setShowSegmentsDebug(show);
        settingsManager->saveConfig();
      }
      pianoRoll.setShowSegmentsDebug(show);
      pianoRollView.setShowSegmentsDebug(show);
      pianoRollView.refreshOverview();
      pianoRoll.repaint();
    };
    settingsOverlay->getSettingsComponent()->onShowGameValuesDebugChanged =
        [this](bool show)
    {
      if (settingsManager)
      {
        settingsManager->setShowGameValuesDebug(show);
        settingsManager->saveConfig();
      }
      pianoRoll.setShowGameValuesDebug(show);
      pianoRoll.repaint();
    };
    settingsOverlay->getSettingsComponent()->onShowNoteFramesDebugChanged =
        [this](bool show)
    {
      if (settingsManager)
      {
        settingsManager->setShowNoteFramesDebug(show);
        settingsManager->saveConfig();
      }
      pianoRoll.setShowNoteFramesDebug(show);
      pianoRoll.repaint();
    };
    settingsOverlay->getSettingsComponent()->onShowUvInterpolationDebugChanged =
        [this](bool show)
    {
      if (settingsManager)
      {
        settingsManager->setShowUvInterpolationDebug(show);
        settingsManager->saveConfig();
      }
      pianoRoll.setShowUvInterpolationDebug(show);
      pianoRoll.repaint();
    };
    settingsOverlay->getSettingsComponent()->onShowActualF0DebugChanged =
        [this](bool show)
    {
      if (settingsManager)
      {
        settingsManager->setShowActualF0Debug(show);
        settingsManager->saveConfig();
      }
      pianoRoll.setShowActualF0Debug(show);
      pianoRoll.repaint();
    };
    settingsOverlay->getSettingsComponent()->onShowCleanedF0DebugChanged =
        [this](bool show)
    {
      if (settingsManager)
      {
        settingsManager->setShowCleanedF0Debug(show);
        settingsManager->saveConfig();
      }
      pianoRoll.setShowCleanedF0Debug(show);
      pianoRoll.repaint();
    };
    settingsOverlay->getSettingsComponent()->onShowVocoderF0DebugChanged =
        [this](bool show)
    {
      if (settingsManager)
      {
        settingsManager->setShowVocoderF0Debug(show);
        settingsManager->saveConfig();
      }
      pianoRoll.setShowVocoderF0Debug(show);
      pianoRoll.repaint();
    };
  }

  settingsOverlay->setBounds(getLocalBounds());
  settingsOverlay->setVisible(true);
  settingsOverlay->toFront(true);
  settingsOverlay->grabKeyboardFocus();
}

bool MainComponent::isInterestedInFileDrag(const juce::StringArray &files)
{
  return fileDropController->isInterestedInFileDrag(files);
}

void MainComponent::filesDropped(const juce::StringArray &files, int /*x*/,
                                 int /*y*/)
{
  fileDropController->filesDropped(files);
}

void MainComponent::openFileFromPath(const juce::File &file)
{
  fileDropController->openFileFromPath(file);
}

void MainComponent::setHostAudio(const juce::AudioBuffer<float> &buffer,
                                 double sampleRate,
                                 double timelineOffsetSeconds)
{
  if (!isPluginMode())
    return;

  if (!editorController)
    return;

  showAnalysisProgress(0.0);

  juce::Component::SafePointer<MainComponent> safeThis(this);
  editorController->setHostAudioAsync(
      buffer, sampleRate,
      [safeThis](double p, const juce::String &msg)
      {
        if (safeThis == nullptr)
          return;
        juce::MessageManager::callAsync([safeThis, p, msg]()
                                        {
          if (safeThis == nullptr)
            return;

          safeThis->toolbar.hideProgress();
          safeThis->showAnalysisProgress(p); });
      },
      [safeThis, timelineOffsetSeconds](const juce::AudioBuffer<float> &original)
      {
        if (safeThis == nullptr)
          return;

        if (safeThis->undoManager)
          safeThis->undoManager->clear();

        auto *project = safeThis->getProject();
        if (!project)
          return;

        project->getAudioData().timelineOffsetSeconds =
            std::max(0.0, timelineOffsetSeconds);

        safeThis->pianoRoll.setProject(project);
        safeThis->pianoRollView.setProject(project);
        safeThis->parameterPanel.setProject(project);
        safeThis->toolbar.setTotalTime(project->getAudioData().getDuration());
        safeThis->toolbar.setTransportEnabled(true);
        safeThis->applyCachedHostLoopRange();

        safeThis->fitAnalyzedPitchRangeToView(*project);

        auto *vocoder = safeThis->editorController
                            ? safeThis->editorController->getVocoder()
                            : nullptr;
        if (vocoder && !vocoder->isLoaded())
        {
          auto modelPath = PlatformPaths::getVocoderModelFile();
          if (modelPath.exists())
          {
            if (!vocoder->loadModel(modelPath))
            {
              juce::AlertWindow::showMessageBoxAsync(
                  juce::AlertWindow::WarningIcon, TR("error.inference_failed"),
                  TR("error.vocoder_load_failed") + "\n" +
                      modelPath.getFullPathName() + "\n\n" +
                      TR("error.check_model_install"));
              safeThis->toolbar.hideProgress();
              return;
            }
          }
          else
          {
            juce::AlertWindow::showMessageBoxAsync(
                juce::AlertWindow::WarningIcon, TR("error.missing_model"),
                TR("error.vocoder_not_found") + "\n" +
                    modelPath.getFullPathName() + "\n\n" +
                    TR("error.install_models"));
            safeThis->toolbar.hideProgress();
            return;
          }
        }

        safeThis->repaint();

        safeThis->notifyProjectDataChanged();

        safeThis->hideAnalysisProgress();
        safeThis->toolbar.hideProgress();
      });
}

void MainComponent::beginLiveRecording(double sampleRate,
                                       double timelineOffsetSeconds)
{
  if (!isPluginMode())
    return;
  liveRecordingActive = true;
  pianoRoll.beginLiveRecordingWaveform(sampleRate, timelineOffsetSeconds);
}

void MainComponent::appendLiveRecordingAudio(
    const juce::AudioBuffer<float> &buffer)
{
  if (!isPluginMode())
    return;
  pianoRoll.appendLiveRecordingWaveform(buffer);
}

void MainComponent::setTimelineDisplayOffset(double seconds)
{
  // Switching active modifications changes project-time coordinates, not the
  // host transport. Preserve both the drawn cursor and any queued host update
  // in host time so the next timer tick cannot restore the old coordinates.
  const bool preserveTrackCursor = pianoRoll.isTrackViewMode();
  const double cursorHostTime =
      pianoRoll.projectToTimeline(pianoRoll.getCursorTime());
  const double pendingHostTime =
      pianoRoll.projectToTimeline(pendingCursorTime.load());

  pianoRoll.setTimelineDisplayOffset(seconds);

  if (preserveTrackCursor)
  {
    const double cursorTime = pianoRoll.timelineToProject(cursorHostTime);
    pianoRoll.setCursorTime(cursorTime);
    pendingCursorTime.store(pianoRoll.timelineToProject(pendingHostTime));
    toolbar.setCurrentTime(cursorTime);
  }

  // pianoRoll's own setter skips repainting when the offset is unchanged,
  // which a right-edge-only resize never changes (the offset is purely
  // start-derived). This is the only signal PluginProcessor sends on ANY
  // active-region property update though, so the highlighted region's
  // extent - which does change on a right-edge resize - would otherwise
  // stay stale until the region is deselected and reselected.
  pianoRoll.repaint();

  // The cached loop range is host timeline seconds, mapped to project time
  // through this same offset - a moved region invalidates that mapping until
  // it is recomputed here.
  applyCachedHostLoopRange();
  // Track mode places every other region through this offset.
  if (pianoRoll.isTrackViewMode())
    pianoRollView.refreshOverview();
}

void MainComponent::updateHostAudioTimelineOffset(double timelineOffsetSeconds)
{
  if (!isPluginMode())
    return;

  auto *project = getProject();
  if (!project)
    return;

  auto &audioData = project->getAudioData();
  if (audioData.waveform.getNumSamples() == 0 || audioData.sampleRate <= 0)
  {
    audioData.timelineOffsetSeconds = std::max(0.0, timelineOffsetSeconds);
    return;
  }

  const double newOffsetSeconds = std::max(0.0, timelineOffsetSeconds);
  const double oldOffsetSeconds = std::max(0.0, audioData.timelineOffsetSeconds);
  if (std::abs(newOffsetSeconds - oldOffsetSeconds) < 0.000001)
    return;

  const int sampleRate = audioData.sampleRate;
  const int oldOffsetSamples = std::max(
      0, static_cast<int>(std::llround(oldOffsetSeconds * sampleRate)));
  const int newOffsetSamples = std::max(
      0, static_cast<int>(std::llround(newOffsetSeconds * sampleRate)));
  const int oldOffsetFrames = std::max(
      0, static_cast<int>(std::llround(oldOffsetSeconds * sampleRate /
                                       static_cast<double>(HOP_SIZE))));
  const int newOffsetFrames = std::max(
      0, static_cast<int>(std::llround(newOffsetSeconds * sampleRate /
                                       static_cast<double>(HOP_SIZE))));
  const int frameDelta = newOffsetFrames - oldOffsetFrames;

  auto repadBuffer = [&](juce::AudioBuffer<float> &buffer)
  {
    const int oldSamples = buffer.getNumSamples();
    if (oldSamples <= 0)
      return;

    const int contentStart = std::min(oldOffsetSamples, oldSamples);
    const int contentSamples = oldSamples - contentStart;
    const int newSamples = newOffsetSamples + contentSamples;
    juce::AudioBuffer<float> shifted(buffer.getNumChannels(), newSamples);
    shifted.clear();
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
      shifted.copyFrom(ch, newOffsetSamples, buffer, ch, contentStart,
                       contentSamples);
    buffer = std::move(shifted);
  };

  auto repadFloatVector = [&](std::vector<float> &values)
  {
    const int oldSize = static_cast<int>(values.size());
    const int contentStart = std::min(oldOffsetFrames, oldSize);
    std::vector<float> shifted(static_cast<size_t>(
        newOffsetFrames + std::max(0, oldSize - contentStart)));
    std::copy(values.begin() + contentStart, values.end(),
              shifted.begin() + newOffsetFrames);
    values = std::move(shifted);
  };

  auto repadBoolVector = [&](std::vector<bool> &values)
  {
    const int oldSize = static_cast<int>(values.size());
    const int contentStart = std::min(oldOffsetFrames, oldSize);
    std::vector<bool> shifted(static_cast<size_t>(
        newOffsetFrames + std::max(0, oldSize - contentStart)), false);
    for (int i = contentStart; i < oldSize; ++i)
      shifted[static_cast<size_t>(newOffsetFrames + i - contentStart)] =
          values[static_cast<size_t>(i)];
    values = std::move(shifted);
  };

  auto repadMel = [&](std::vector<std::vector<float>> &frames)
  {
    const int oldSize = static_cast<int>(frames.size());
    const int contentStart = std::min(oldOffsetFrames, oldSize);
    const size_t numMels = oldSize > 0 ? frames[static_cast<size_t>(
                                             std::min(contentStart, oldSize - 1))]
                                             .size()
                                       : 0;
    std::vector<std::vector<float>> shifted(
        static_cast<size_t>(newOffsetFrames + std::max(0, oldSize - contentStart)),
        std::vector<float>(numMels, 0.0f));
    std::move(frames.begin() + contentStart, frames.end(),
              shifted.begin() + newOffsetFrames);
    frames = std::move(shifted);
  };

  repadBuffer(audioData.waveform);
  repadBuffer(audioData.originalWaveform);
  repadMel(audioData.melSpectrogram);
  repadFloatVector(audioData.rawF0);
  repadFloatVector(audioData.cleanedF0);
  repadFloatVector(audioData.denseF0);
  repadFloatVector(audioData.f0);
  repadFloatVector(audioData.baseF0);
  repadFloatVector(audioData.basePitch);
  repadFloatVector(audioData.deltaPitch);
  repadBoolVector(audioData.voicedMask);
  repadBoolVector(audioData.vadMask);

  auto shiftFrame = [frameDelta](int frame)
  {
    return std::max(0, frame + frameDelta);
  };

  for (auto &note : project->getNotes())
  {
    note.setStartFrame(shiftFrame(note.getStartFrame()));
    note.setEndFrame(shiftFrame(note.getEndFrame()));
    note.setSrcStartFrame(shiftFrame(note.getSrcStartFrame()));
    note.setSrcEndFrame(shiftFrame(note.getSrcEndFrame()));
    note.setRenderedFrames(shiftFrame(note.getRenderedStartFrame()),
                           shiftFrame(note.getRenderedEndFrame()));
  }

  for (auto &range : audioData.segmentChunkRanges)
  {
    range.first = shiftFrame(range.first);
    range.second = shiftFrame(range.second);
  }

  for (auto &chunk : audioData.segmentDebugChunks)
  {
    chunk.startFrame = shiftFrame(chunk.startFrame);
    chunk.endFrame = shiftFrame(chunk.endFrame);
    for (auto &event : chunk.events)
    {
      event.startFrame = shiftFrame(event.startFrame);
      event.endFrame = shiftFrame(event.endFrame);
      event.attachedStartFrame = shiftFrame(event.attachedStartFrame);
    }
  }

  audioData.timelineOffsetSeconds = newOffsetSeconds;
  toolbar.setTotalTime(audioData.getDuration());
  pianoRoll.setProject(project);
  pianoRollView.setProject(project);
  parameterPanel.setProject(project);
  repaint();
  notifyProjectDataChanged();
}

void MainComponent::clearHostAudio()
{
  if (!isPluginMode())
    return;

  clearProjectForNewLoad();
  hideAnalysisProgress();
  toolbar.hideProgress();
  notifyProjectDataChanged();
}

void MainComponent::focusTimelineRange(double startSeconds, double endSeconds)
{
  const double pixelsPerSecond = pianoRoll.getPixelsPerSecond();
  const int visibleWidth = pianoRoll.getVisibleContentWidth();
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  ARA_DIAG("focusTimelineRange start=" + juce::String(startSeconds, 3) +
           " end=" + juce::String(endSeconds, 3) +
           " timelineStart=" + juce::String(pianoRoll.getTimelineStart(), 3) +
           " duration=" + juce::String(pianoRoll.getTimelineDuration(), 3) +
           " pps=" + juce::String(pixelsPerSecond, 3) +
           " width=" + juce::String(visibleWidth) +
           " scrollBefore=" + juce::String(pianoRoll.getScrollX(), 1));
#endif
  if (pixelsPerSecond <= 0.0 || visibleWidth <= 0)
  {
    // D-176: setupARAMode applies the initial host selection before the editor
    // is sized. Keep the span and retry after the layout has run.
    hasPendingTimelineFocus = true;
    pendingTimelineFocusStart = startSeconds;
    pendingTimelineFocusEnd = endSeconds;
    if (!pendingViewRetryScheduled && pendingViewRetries < 10)
    {
      pendingViewRetryScheduled = true;
      juce::Component::SafePointer<MainComponent> safeThis(this);
      juce::Timer::callAfterDelay(200, [safeThis]() {
        if (safeThis == nullptr)
          return;
        safeThis->pendingViewRetryScheduled = false;
        ++safeThis->pendingViewRetries;
        if (safeThis->hasPendingPitchFit)
          if (auto *pendingProject = safeThis->getProject())
          {
            safeThis->hasPendingPitchFit = false;
            safeThis->fitAnalyzedPitchRangeToView(*pendingProject);
          }
        if (safeThis->hasPendingTimelineFocus)
        {
          const double pendingStart = safeThis->pendingTimelineFocusStart;
          const double pendingEnd = safeThis->pendingTimelineFocusEnd;
          safeThis->hasPendingTimelineFocus = false;
          safeThis->focusTimelineRange(pendingStart, pendingEnd);
        }
      });
    }
    return;
  }

  hasPendingTimelineFocus = false;
  pendingViewRetries = 0;
  const bool fromOpen = pendingOpenCursorReveal;

  const double timelineStart = pianoRoll.getTimelineStart();
  const double timelineDuration = pianoRoll.getTimelineDuration();
  const auto focus = pitchnet::computeAraViewFocus(
      startSeconds, endSeconds, timelineStart, timelineDuration,
      pixelsPerSecond, visibleWidth);

  // D-176: cover the selected region before clamping the scroll. Otherwise a
  // region beyond the current project window is unreachable until playback
  // extends the timeline.
  if (focus.timelineEnd > timelineStart + timelineDuration)
    pianoRoll.extendTimelineTo(focus.timelineEnd);

  // D-180-R: a selection focus must not hide an edit cursor that was already
  // on screen while the transport is stopped (R2).
  const double focusCursorTime = pianoRoll.getCursorTime();
  const bool focusCursorWasVisible = cursorIsVisible(focusCursorTime);

  bool focusCursorRestored = false;
  if (pitchnet::shouldApplyFocusScroll(isPlaying))
  {
    pianoRoll.setScrollX(focus.scrollX); // clamps to the timeline start/end
    if ((fromOpen && !isPlaying && focusCursorTime > 0.01) ||
        pitchnet::shouldRestoreCursorAfterFocus(
            isPlaying, focusCursorWasVisible,
            cursorIsVisible(focusCursorTime)))
    {
      pianoRoll.setScrollX(pitchnet::scrollXToRevealCursor(
          focusCursorTime, pianoRoll.getScrollX(),
          static_cast<double>(pianoRoll.getPixelsPerSecond()),
          pianoRoll.getVisibleContentWidth(), pianoRoll.getTimelineStart(),
          pianoRoll.getTimelineDuration()));
      focusCursorRestored = true;
      ++latencyTrace.focusRestoreCount;
    }
  }
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  ARA_DIAG("focusTimelineRange applied timelineEnd=" +
           juce::String(focus.timelineEnd, 3) +
           " scrollAfter=" + juce::String(pianoRoll.getScrollX(), 1) +
           " cursorRestored=" + (focusCursorRestored ? "1" : "0"));
#endif
  pianoRollView.repaintOverviewViewport();

  // D-180-R: measurement only. What the selection focus actually left on screen.
  latencyTrace.lastFocusAtMs = nowMs();
  latencyTrace.lastFocusSpanStart = startSeconds;
  latencyTrace.lastFocusScrollX = pianoRoll.getScrollX();
  latencyTrace.lastFocusCursorTime = focusCursorTime;
  latencyTrace.lastFocusCursorWasVisible = focusCursorWasVisible;
  latencyTrace.lastFocusCursorVisibleAfter = cursorIsVisible(focusCursorTime);
  latencyTrace.lastFocusCursorRestored = focusCursorRestored;

  // D-180-R5: while playing, a track switch must not suppress follow; the
  // current view stays until the next position update keeps the playhead
  // visible. Stopped selections still get the 1.2 s selection priority.
  if (pitchnet::shouldApplyFocusScroll(isPlaying))
    suppressPlaybackFollowUntilMs =
        juce::Time::getMillisecondCounterHiRes() + 1200.0;
  else
    suppressPlaybackFollowUntilMs = 0.0;
}

void MainComponent::updatePlaybackPosition(double timeSeconds)
{
  if (!isPluginMode())
    return;

  lastHostPlaybackSeconds = timeSeconds;

  // The host reports transport position on ITS timeline; everything below is
  // in project time. Convert here, at the boundary. Do not clamp before the
  // conversion - with a negative display offset a valid host position maps to
  // a valid project position that a zero clamp would destroy.
  // Track mode may show host time before the active take's own zero, i.e. a
  // negative project time; the canvas's timeline start is the true floor.
  double displayTime = std::max(pianoRoll.getTimelineStart(),
                                pianoRoll.timelineToProject(timeSeconds));

  // The host playhead can continue past the active ARA region. Retain that
  // furthest position as part of the timeline so follow-playback can scroll
  // there instead of stopping at the region's audio end.
  if (pianoRoll.extendTimelineTo(displayTime))
    pianoRollView.refreshOverview();

  // D-180: measurement only. Split a stopped seek from playback so the first
  // paint after each can be timed separately. pendingStoppedHostSeek is the
  // behaviour flag: the view follows a host seek even with the transport
  // stopped.
  if (!isPlaying)
  {
    const bool newSeek =
        latencyTrace.stoppedSeekMs == 0.0 ||
        std::abs(displayTime - latencyTrace.stoppedSeekTarget) > 0.05;
    if (newSeek)
    {
      if (latencyTrace.stoppedSeekAppliedMs != 0.0 ||
          latencyTrace.stoppedSeekMs == 0.0)
      {
        latencyTrace.stoppedSeekMs = nowMs();
        latencyTrace.stoppedSeekAppliedMs = 0.0;
        latencyTrace.stoppedSeekFirstPaintMs = 0.0;
        latencyTrace.stoppedSeekCursorVisible = false;
        latencyTrace.stoppedSeekPaintBase = pianoRoll.getPaintCount();
      }
      latencyTrace.stoppedSeekTarget = displayTime;
      pendingStoppedHostSeek = true;
    }
  }
  else if (latencyTrace.playStateMs > 0.0 &&
           latencyTrace.playCursorMs == 0.0)
  {
    latencyTrace.playCursorMs = nowMs();
    latencyTrace.playCursorPaintBase = pianoRoll.getPaintCount();
  }

  // Update cursor position using the same mechanism as AudioEngine
  pendingCursorTime.store(displayTime);
  hasPendingCursorUpdate.store(true);
}

void MainComponent::updateHostPlaybackState(bool hostIsPlaying)
{
  if (!isPluginMode())
    return;

  // D-180: measurement only. A stopped -> playing transition starts the clock
  // for the first frame with playback.
  if (!isPlaying && hostIsPlaying)
  {
    // D-180: a selection near the play start must not hide the playhead for
    // the 1.2 s suppression window. Starting the transport is an explicit
    // request to see where it is playing.
    if (pitchnet::shouldClearFollowSuppression(isPlaying, hostIsPlaying))
      suppressPlaybackFollowUntilMs = 0.0;
    latencyTrace.playStateMs = nowMs();
    latencyTrace.playFirstPaintMs = 0.0;
    latencyTrace.playPaintBase = pianoRoll.getPaintCount();
    latencyTrace.playCursorMs = 0.0;
    latencyTrace.playCursorFirstPaintMs = 0.0;
    latencyTrace.playCursorVisible = false;
  }

  isPlaying = hostIsPlaying;
  toolbar.setPlaying(hostIsPlaying);
  pianoRoll.setPlaybackActive(hostIsPlaying);
  // D-288: un cambio de motor re-renderiza todo el proyecto; con el transporte
  // sonando la publicacion por bloque mezclaria dos motores durante un rato
  // (medido en vivo: 10 notas en Pitchcore y el resto en Vocoder). Se bloquea el
  // selector del rail mientras suena y se explica en el propio rail.
  enginePanel.setEngineEditingEnabled(!hostIsPlaying);
}

void MainComponent::updateHostTimelineState(double bpm, int numerator,
                                            int denominator)
{
  if (!isPluginMode())
    return;

  hasCachedHostTimelineState = true;
  cachedHostTempoBpm = bpm;
  cachedHostBeatNumerator = numerator;
  cachedHostBeatDenominator = denominator;

  // Analysis and project restoration can replace timeline settings without a
  // host tempo change. Reapply the host values whenever a project is bound.
  //
  // R4 (D-317): with a real host tempo map the cursor BPM is display only and
  // the project keeps its saved fallback; without a map it is the fallback and
  // is stored, as it always was.
  const bool persist = shouldPersistHostCursorTempo(hostTempoMap);
  if (auto *project = getProject())
    applyHostTimelineStateToProject(*project, hostTempoMap, bpm, numerator,
                                    denominator);
  parameterPanel.setHostTimelineState(bpm, numerator, denominator, persist);
  pianoRoll.setTimelineTempoBpm(bpm, persist);
  pianoRoll.setTimelineBeatSignature(numerator, denominator, persist);
}

void MainComponent::updateHostTempoMap(
    std::shared_ptr<const HostTempoMap> tempoMap)
{
  if (!isPluginMode())
    return;

  // Same snapshot: nothing to repaint or rebuild.
  if (hostTempoMap == tempoMap)
    return;

  hostTempoMap = std::move(tempoMap);
  pianoRoll.setHostTempoMap(hostTempoMap);
  // The ghosts are placed through the tempo map, so a new map moves them.
  refreshMidiGuideUi();
}

namespace
{
// The tempo map the guide math must use: the host's when ARA published a real
// one, otherwise the constant fallback the editor already shows.
const HostTempoMap &activeTempoMapForGuide(
    const std::shared_ptr<const HostTempoMap> &hostTempoMap,
    const HostTempoMap &fallback)
{
  return (hostTempoMap != nullptr && hostTempoMap->isValid()) ? *hostTempoMap
                                                              : fallback;
}
} // namespace

void MainComponent::importMidiGuideFromFile()
{
  if (midiGuideFileChooser == nullptr)
    midiGuideFileChooser = std::make_unique<juce::FileChooser>(
        TR("midi.import"), juce::File(), "*.mid;*.midi");

  midiGuideFileChooser->launchAsync(
      juce::FileBrowserComponent::openMode |
          juce::FileBrowserComponent::canSelectFiles,
      [this](const juce::FileChooser &chooser)
      {
        const auto file = chooser.getResult();
        if (!file.existsAsFile())
          return;

        const auto imported = MidiGuideImporter::importMidiFile(file);
        if (!imported.ok)
        {
          midiGuidePanel.setStatusText(imported.error);
          return;
        }

        // R5b/D-356: the guide is the document's; storing it needs no active
        // Project. The compatibility cache is written when one is open.
        selectedMidiGuide = midiGuideStore->upsert(imported.source, "file");
        writeMidiGuideCompatCache();

        juce::String status;
        status << imported.source.notes.size() << " notes";
        if (imported.droppedNotes > 0)
          status << " (" << imported.droppedNotes << " dropped)";
        midiGuidePanel.setStatusText(status);

        refreshMidiGuideUi();
      });
}

void MainComponent::removeSelectedMidiGuide()
{
  if (!midiGuideStore->removeAt(selectedMidiGuide))
    return;

  selectedMidiGuide = midiGuideStore->empty()
                          ? -1
                          : juce::jmin(selectedMidiGuide,
                                       midiGuideStore->size() - 1);
  writeMidiGuideCompatCache();
  midiGuidePanel.setStatusText({});
  refreshMidiGuideUi();
}

void MainComponent::setMidiGuideSelected(int index)
{
  if (index == selectedMidiGuide)
    return;
  selectedMidiGuide = index;
  refreshMidiGuideUi();
}

void MainComponent::setMidiGuideGhostsVisible(bool visible)
{
  if (showMidiGuideGhosts == visible)
    return;
  showMidiGuideGhosts = visible;
  refreshMidiGuideUi();
}

void MainComponent::revealMidiGuideInView()
{
  if (auto *project = getProject())
    revealMidiGuideInView(*project);
}

void MainComponent::revealMidiGuideInView(Project &project)
{
  // V4c-b: la guia sale de su modelo (span guardado en refreshMidiGuideUi), no
  // de la capa de fantasmas: con el tick apagado esa capa esta vacia por
  // diseno y el boton tiene que funcionar igual. La capa queda solo de respaldo.
  double guideHostStart = 0.0;
  double guideHostEnd = 0.0;
  float guidePitchMin = 0.0f;
  float guidePitchMax = 0.0f;
  if (hasMidiGuideSpan)
  {
    guideHostStart = midiGuideHostStart;
    guideHostEnd = midiGuideHostEnd;
    guidePitchMin = midiGuidePitchMin;
    guidePitchMax = midiGuidePitchMax;
  }
  else
  {
    const auto &layer = pianoRoll.getMidiGuideGhosts();
    if (layer.empty())
      return;
    guideHostStart = layer.firstHostSeconds();
    guideHostEnd = layer.lastHostSeconds();
    const auto layerPitch = pianoRoll.getMidiGuideGhostPitchRange();
    if (layerPitch.first > layerPitch.second)
      return;
    guidePitchMin = layerPitch.first;
    guidePitchMax = layerPitch.second;
  }

  const auto visible = pianoRoll.getVisibleProjectRange();

  float activeMin = std::numeric_limits<float>::max();
  float activeMax = std::numeric_limits<float>::lowest();
  for (const auto &note : project.getNotes())
  {
    if (note.isRest())
      continue;
    const float midi = note.getAdjustedMidiNote();
    if (!std::isfinite(midi))
      continue;
    activeMin = std::min(activeMin, midi);
    activeMax = std::max(activeMax, midi);
  }

  MidiGuideRevealInput input;
  input.hasGuide = true;
  input.guideStartSeconds = pianoRoll.timelineToProject(guideHostStart);
  input.guideEndSeconds = pianoRoll.timelineToProject(guideHostEnd);
  input.guidePitchMin = guidePitchMin;
  input.guidePitchMax = guidePitchMax;
  input.hasActiveNotes = activeMin <= activeMax;
  input.activePitchMin = activeMin;
  input.activePitchMax = activeMax;
  input.visibleStartSeconds = visible.first;
  input.visibleEndSeconds = visible.second;
  input.pixelsPerSecond = static_cast<double>(pianoRoll.getPixelsPerSecond());
  input.timelineStartSeconds = pianoRoll.getTimelineStart();
  input.timelineEndSeconds = pianoRoll.getTimelineDuration();

  const auto plan = computeMidiGuideRevealPlan(input);
  if (!plan.hasGuide)
    return;

  // V4c-c: leave the last plan visible to guide_debug before applying it.
  ++midiGuideRevealCount;
  midiGuideRevealFromModel = hasMidiGuideSpan;
  midiGuideRevealScrollRequested = plan.scrollRequested;
  midiGuideRevealScrollX = plan.scrollX;
  midiGuideRevealPitchMin = plan.pitchMin;
  midiGuideRevealPitchMax = plan.pitchMax;

  // "Ver guia" implica verla: si los fantasmas estan ocultos, se muestran. Es
  // un efecto de ida (no un toggle) y es estado de la vista, no del proyecto.
  // Se hace despues de calcular el plan, con el span ya leido del modelo.
  if (!showMidiGuideGhosts)
    setMidiGuideGhostsVisible(true);

  // Solo la vista: zoom horizontal intacto (solo se mueve scrollX), vertical
  // ajustado con el setter publico. Nada del proyecto cambia. El semitono de
  // arriba es el mismo margen que usa fitAnalyzedPitchRangeToView y evita que
  // el borde redondeado deje fuera los fantasmas del pitch maximo.
  if (plan.scrollRequested)
  {
    pianoRoll.setScrollX(plan.scrollX);
    if (pianoRoll.onScrollChanged)
      pianoRoll.onScrollChanged(pianoRoll.getScrollX());
  }
  pianoRoll.fitPitchRangeToView(plan.pitchMin, plan.pitchMax + 1.0f);
  pianoRoll.repaint();
}

void MainComponent::syncLiveMidiGuides()
{
  const auto liveDirectory = PlatformPaths::getConfigDirectory()
                                 .getChildFile("guides")
                                 .getChildFile("live");
  // R10/D-363: one scan with an mtime+size cache; the store replaces by content
  // hash and, when the folder exists (the scan is authoritative), drops the
  // live guides whose file disappeared.
  auto scan = liveGuideScanner.scan(liveDirectory);

  // R5b/D-356: the live files feed the DOCUMENT store. Before this, the sync
  // wrote into the active item's Project, so with item 2 selected it produced
  // guides=0 until the item that held them was active again (measured in R5).
  if (midiGuideStore->syncLive(scan.guides, scan.directoryExists))
  {
    if (selectedMidiGuide < 0 && !midiGuideStore->empty())
      selectedMidiGuide = 0;
    // Materialized on purpose: the render never reads the live file (D-311).
    // The per-modification copy is only the compatibility cache now.
    writeMidiGuideCompatCache();
    refreshMidiGuideUi();
  }

  if (scan.rejected > 0)
    midiGuidePanel.setStatusText(juce::String(scan.rejected) +
                                 " guide(s) rejected");
}

void MainComponent::importLegacyMidiGuides()
{
  // One-time migration of the old per-Project "midiGuides" (D-311 keeps being
  // written as a compatibility cache). Every Project of the document is asked,
  // not just the active one: the guide may live in the archive of an item that
  // is not selected. The store ignores a Project it already imported, so a
  // removed guide never comes back from a stale cache.
  bool adopted = false;
  if (documentNoteIndex != nullptr)
  {
    for (const auto &region : documentNoteIndex->regions)
      if (region.project != nullptr)
        adopted = midiGuideStore->importFromProject(*region.project) || adopted;
  }
  if (auto *project = getProject())
    adopted = midiGuideStore->importFromProject(*project) || adopted;

  if (adopted && selectedMidiGuide < 0)
    selectedMidiGuide = 0;
}

void MainComponent::writeMidiGuideCompatCache()
{
  // The document's guides are the truth; the Project copies keep the old JSON
  // readable (R7 owns real persistence). Every live Project of the document is
  // written, so whichever item is archived on save carries them.
  std::vector<Project *> projects;
  if (documentNoteIndex != nullptr)
    for (const auto &region : documentNoteIndex->regions)
      if (region.project != nullptr)
        projects.push_back(region.project);
  if (auto *project = getProject())
    projects.push_back(project);
  midiGuideStore->writeCompatCache(projects);
}

void MainComponent::setMidiGuideStore(DocumentMidiGuideStore *store)
{
  // R5d (D-358): the document owns the guides. Attaching its store shows what
  // it already holds (the 111 ghosts survive an editor close/reopen in the same
  // process) without asking for a new sync; detaching falls back to the local
  // store so no view keeps reading a store whose document is gone.
  DocumentMidiGuideStore *next = store != nullptr ? store : &localMidiGuideStore;
  if (next != midiGuideStore)
    selectedMidiGuide = -1; // the list is the document's, not the old view's
  midiGuideStore = next;
  refreshMidiGuideUi();
}

void MainComponent::midiGuidesChanged()
{
  // V3/D-374: the store is the truth and the view only reads it. Refreshing on
  // demand separates "not in view" (time/height) from "not loaded": opening the
  // panel no longer owns the only refresh, and a late setDocumentKey reaches
  // the canvas without a new live sync.
  refreshMidiGuideUi();
}

void MainComponent::refreshMidiGuideUi()
{
  // R5b/D-356: everything here comes from the document store, so neither the
  // list nor the ghosts disappear when the active item changes.
  documentMidiGuides = midiGuideStore->publish();

  juce::StringArray labels;
  juce::StringArray ids;
  if (documentMidiGuides != nullptr)
  {
    for (const auto &ref : documentMidiGuides->guides)
    {
      juce::String label =
          ref.label.isEmpty() ? juce::String("MIDI") : ref.label;
      label << "  Â·  " << ref.notes;
      labels.add(label);
      ids.add(ref.id);
    }
    if (!documentMidiGuides->empty() && selectedMidiGuide < 0)
      selectedMidiGuide = 0;
    if (selectedMidiGuide >= documentMidiGuides->guideCount())
      selectedMidiGuide = documentMidiGuides->empty()
                              ? -1
                              : documentMidiGuides->guideCount() - 1;
  }
  else
  {
    selectedMidiGuide = -1;
  }

  midiGuidePanel.setGuides(labels, ids, selectedMidiGuide);
  midiGuidePanel.setGhostsVisible(showMidiGuideGhosts);

  std::vector<PianoRollComponent::MidiGuideGhost> ghosts;
  hasMidiGuideSpan = false;
  const auto *guide = documentMidiGuides != nullptr
                          ? documentMidiGuides->guideAt(selectedMidiGuide)
                          : nullptr;
  if (guide != nullptr)
  {
    // R10/D-363: coverage (notes + host span), last update and the "changed
    // since you applied it" warning. The hash the user applied is remembered
    // by the editor, so a guide that was never applied never warns.
    const HostTempoMap fallback = HostTempoMap::constant(
        cachedHostTempoBpm, cachedHostBeatNumerator, cachedHostBeatDenominator);
    const auto &tempo = activeTempoMapForGuide(hostTempoMap, fallback);
    const auto status = midiGuideLive::statusFor(
        *guide, tempo, lastAppliedMidiGuideHash);

    juce::String details = TR("midi.details");
    details = details.replace("%1", juce::String(status.notes));
    details = details.replace("%2", juce::String(status.hostStartSeconds, 3));
    details = details.replace("%3", juce::String(status.hostEndSeconds, 3));
    details = details.replace(
        "%4",
        status.updatedAt.isNotEmpty() ? status.updatedAt : juce::String("-"));
    if (status.changedSinceApply)
      details << "\n" << TR("midi.changed_since_apply");
    midiGuidePanel.setGuideDetails(details);

    // V4c-b: the span comes from the guide model, not from the ghost layer,
    // so the "Show guide" button works with the ghosts tick on or off.
    const auto guideGhosts = midiGuideGhostsFor(*guide, tempo);
    if (!guideGhosts.empty())
    {
      hasMidiGuideSpan = true;
      midiGuideHostStart = guideGhosts.front().startHostSeconds;
      midiGuideHostEnd = guideGhosts.front().endHostSeconds;
      midiGuidePitchMin = guideGhosts.front().pitch;
      midiGuidePitchMax = guideGhosts.front().pitch;
      for (const auto &ghost : guideGhosts)
      {
        midiGuideHostStart = std::min(midiGuideHostStart, ghost.startHostSeconds);
        midiGuideHostEnd = std::max(midiGuideHostEnd, ghost.endHostSeconds);
        midiGuidePitchMin = std::min(midiGuidePitchMin, ghost.pitch);
        midiGuidePitchMax = std::max(midiGuidePitchMax, ghost.pitch);
      }
    }

    if (showMidiGuideGhosts)
      ghosts = guideGhosts;
  }
  else
  {
    midiGuidePanel.setGuideDetails({});
  }
  pianoRoll.setMidiGuideGhosts(std::move(ghosts));

  // R7 (D-360): a sidecar that was rejected (corrupt, or another project's)
  // falls back to the Project copy; the rejection is shown once, here, where
  // the list is drawn, and the load itself keeps going.
  const auto warning = midiGuideStore->takePersistenceWarning();
  if (warning.isNotEmpty())
    midiGuidePanel.setStatusText(warning);
}

void MainComponent::applyMidiGuide()
{
  // R9 (D-362): Apply is SCOPE=A by default: the guide belongs to the track, so
  // the button applies to every item of the track. R1's active-item behaviour is
  // still reachable through the local channel with scope="active".
  applyMidiGuideWithScope("track");
}

juce::var
MainComponent::applyMidiGuideWithScope(const juce::String &requestedScope)
{
  const juce::String scope = requestedScope == "active" ? "active" : "track";

  // Published by the local channel: what was applied, what was skipped and by
  // which reason, the undo step's name and the items that were touched.
  auto *reportObject = new juce::DynamicObject();
  reportObject->setProperty("scope", scope);
  reportObject->setProperty("matched", 0);
  reportObject->setProperty("changed", 0);
  auto *skipped = new juce::DynamicObject();
  skipped->setProperty("no_item", 0);
  skipped->setProperty("not_analyzed", 0);
  skipped->setProperty("different_source", 0);
  skipped->setProperty("no_match", 0);
  reportObject->setProperty("skipped", juce::var(skipped));
  reportObject->setProperty("undo_name", juce::String());
  reportObject->setProperty("items", juce::var(juce::Array<juce::var>()));
  reportObject->setProperty("render_path_missing", false);
  juce::var report(reportObject);

  auto *project = getProject();
  if (project == nullptr)
    return report;

  // R5b/D-356: the guide is the document's; the store is the only read path.
  const auto *guide = midiGuideStore->at(selectedMidiGuide);
  if (guide == nullptr)
  {
    midiGuidePanel.setStatusText(TR("midi.empty"));
    return report;
  }
  if (guide->notes.empty())
    return report;

  const HostTempoMap fallback = HostTempoMap::constant(
      cachedHostTempoBpm, cachedHostBeatNumerator, cachedHostBeatDenominator);
  const auto &tempo = activeTempoMapForGuide(hostTempoMap, fallback);

  if (scope == "active")
  {
    // R1/D-313: unchanged. The source window is the ARA playback region this
    // project holds; the host window is that interval on the timeline, where
    // the guide slots live.
    const auto windows =
        midiGuideScopeWindowsFor(*project, pianoRoll.projectToTimeline(0.0));
    auto plan = planMidiGuideScope(*project, *guide, tempo, windows, SAMPLE_RATE,
                                   HOP_SIZE);

    const int skippedOutside =
        !windows.valid ? 0
                       : static_cast<int>(plan.report.guideNotes) -
                             static_cast<int>(plan.slots.size());
    skipped->setProperty("no_item", skippedOutside);

    if (windows.valid && plan.slots.empty())
    {
      // Nothing to match inside the active item: say so and touch nothing, so
      // the audio is not marked dirty for a no-op. R5b/D-356: the two windows
      // are named, not crossed: %1-%2 are the GUIDE's host span, %3-%4 the
      // active item's host span (its source window is the same interval minus
      // the offset, so it is not repeated here).
      juce::String outside = TR("midi.outside_item");
      outside = outside.replace(
          "%1", juce::String(plan.report.guideHostStartSeconds, 3));
      outside = outside.replace(
          "%2", juce::String(plan.report.guideHostEndSeconds, 3));
      outside = outside.replace(
          "%3", juce::String(windows.hostStartSeconds(), 3));
      outside = outside.replace("%4",
                                juce::String(windows.hostEndSeconds(), 3));
      midiGuidePanel.setStatusText(outside);
      return report;
    }

    auto &notes = project->getNotes();
    const auto &changes = plan.changes;

    int matched = 0;
    int changed = 0;
    if (!changes.empty())
    {
      std::vector<Note *> targetNotes;
      std::vector<float> oldMidis, newMidis, oldSources, newSources;
      targetNotes.reserve(changes.size());

      for (const auto &change : changes)
      {
        auto &note = notes[static_cast<size_t>(change.noteIndex)];

        const float oldMidi = note.getMidiNote();
        const float oldSource = note.getLastNonMacroMidiNote();
        const float target = static_cast<float>(change.targetPitch);
        // D-312: only the centre moves. sourceAfterEdit keeps the Correct Pitch
        // reference consistent, exactly like a drag; deltaPitch and pitchOffset
        // are never touched here.
        const float newSource = NotePitch::sourceAfterEdit(
            *project, note, oldSource, oldMidi, target);

        targetNotes.push_back(&note);
        oldMidis.push_back(oldMidi);
        newMidis.push_back(target);
        oldSources.push_back(oldSource);
        newSources.push_back(newSource);
        if (std::abs(target - oldMidi) > 1.0e-4f)
          ++changed;
      }

      matched = static_cast<int>(targetNotes.size());
      const juce::String undoName = juce::String(TR("midi.apply")) + " MIDI";
      auto action = std::make_unique<MidiGuideApplyAction>(
          std::move(targetNotes), std::move(oldMidis), std::move(newMidis),
          std::move(oldSources), std::move(newSources),
          [this](const std::vector<Note *> &)
          {
            // D-285: moving the centres without rebuilding the base leaves the
            // white curve at the old pitch (measured: 4,4 st of disagreement
            // after one apply). undoing a guide has to rebuild it too, so it
            // lives in the action's callback, not in the commit path.
            if (auto *changedProject = getProject())
              PitchCurveProcessor::rebuildBaseFromNotes(*changedProject);
            pianoRoll.repaint();
            pianoRollView.repaint();
          },
          undoName);
      action->redo();
      if (undoManager)
        undoManager->addAction(std::move(action));

      markRenderDirty();
      notifyProjectDataChanged();
      // D-247: every path that marks the audio dirty must ask for the render.
      if (isPluginMode() && onPitchEditFinished)
        onPitchEditFinished();

      reportObject->setProperty("undo_name", undoName);
    }

    reportObject->setProperty("matched", matched);
    reportObject->setProperty("changed", changed);
    // The edit layer of the active item, if the document index knows it.
    juce::Array<juce::var> items;
    if (documentNoteIndex != nullptr)
      for (const auto &region : documentNoteIndex->regions)
        if (region.project == project)
        {
          items.add(region.modificationKey);
          break;
        }
    reportObject->setProperty("items", juce::var(items));

    juce::String status;
    status << matched << "/" << static_cast<int>(plan.audio.size()) << " "
           << (matched == 1 ? "note" : "notes");
    midiGuidePanel.setStatusText(status);
    // R10/D-363: the guide is now the one that was applied; the panel's
    // "changed since applied" warning clears until the live file changes.
    lastAppliedMidiGuideHash = midiGuideLive::contentHash(*guide);
    refreshMidiGuideUi();
    return report;
  }

  // SCOPE=A (D-361/D-362): every item of the track, whatever source it shows.
  // The index is the document's own enumeration; in clip mode (no index) the
  // one project this instance holds is the whole track.
  std::vector<GuideApplicationRegion> regions;
  if (documentNoteIndex != nullptr)
  {
    regions.reserve(documentNoteIndex->regions.size());
    for (const auto &region : documentNoteIndex->regions)
    {
      GuideApplicationRegion entry;
      entry.modificationKey = region.modificationKey;
      entry.sourceKey = region.sourceKey;
      entry.hostStartSeconds = region.hostStartSeconds;
      entry.hostEndSeconds = region.hostEndSeconds;
      entry.sourceStartSeconds = region.sourceStartSeconds;
      entry.sourceEndSeconds = region.sourceEndSeconds;
      entry.offsetSeconds = region.offsetSeconds;
      entry.project = region.project;
      regions.push_back(entry);
    }
  }
  if (regions.empty())
  {
    GuideApplicationRegion entry;
    entry.modificationKey = "active";
    const auto windows =
        midiGuideScopeWindowsFor(*project, pianoRoll.projectToTimeline(0.0));
    if (windows.valid)
    {
      entry.hostStartSeconds = windows.hostStartSeconds();
      entry.hostEndSeconds = windows.hostEndSeconds();
      entry.sourceStartSeconds = windows.sourceStartSeconds;
      entry.sourceEndSeconds = windows.sourceEndSeconds;
      entry.offsetSeconds = windows.offsetSeconds;
    }
    else
    {
      // No ARA window: the guide resolves against the whole project, which is
      // what R1 does when its windows are invalid.
      entry.hostStartSeconds = -1.0e9;
      entry.hostEndSeconds = 1.0e9;
      entry.offsetSeconds = 0.0;
    }
    entry.project = project;
    regions.push_back(entry);
  }

  MidiGuideSampling sampling;
  sampling.sampleRate = SAMPLE_RATE;
  sampling.hopSize = HOP_SIZE;
  const auto plan = planGuideApplication(*guide, tempo, regions, sampling);

  const juce::String undoName = TR("midi.undo_track");
  auto result = pianoRoll.applyMidiGuidePlanToTrack(plan, undoName);

  reportObject->setProperty("matched", result.matchedNotes);
  reportObject->setProperty("changed", result.changedNotes);
  skipped->setProperty("no_item", result.skippedNoItem);
  skipped->setProperty("not_analyzed", result.skippedNotAnalyzed);
  skipped->setProperty("different_source", result.skippedDifferentSource);
  skipped->setProperty("no_match", result.skippedNoMatch);
  reportObject->setProperty("undo_name", result.undoName);
  reportObject->setProperty("render_path_missing", result.renderPathMissing);
  juce::Array<juce::var> touched;
  for (const auto &key : result.modificationKeys)
    touched.add(key);
  reportObject->setProperty("items", juce::var(touched));

  juce::String status;
  if (result.renderPathMissing)
  {
    status = TR("midi.track_render_missing");
  }
  else if (result.changedNotes == 0)
  {
    status = TR("midi.track_nothing");
    status = status.replace("%1", juce::String(result.skippedNoItem));
    status = status.replace("%2", juce::String(result.skippedNotAnalyzed));
    status = status.replace("%3", juce::String(result.skippedDifferentSource));
    status = status.replace("%4", juce::String(result.skippedNoMatch));
  }
  else
  {
    status = TR("midi.track_applied");
    status = status.replace("%1", juce::String(result.matchedNotes));
    status = status.replace("%2", juce::String(result.changedNotes));
    status = status.replace(
        "%3", juce::String(static_cast<int>(result.modificationKeys.size())));
    status = status.replace("%4", juce::String(result.skippedNoItem));
    status = status.replace("%5", juce::String(result.skippedNotAnalyzed));
    status = status.replace("%6", juce::String(result.skippedDifferentSource));
    status = status.replace("%7", juce::String(result.skippedNoMatch));
  }
  midiGuidePanel.setStatusText(status);
  // R10/D-363: apply marks this guide as the applied one; changing the live
  // file afterwards is what raises the warning, not the apply itself.
  lastAppliedMidiGuideHash = midiGuideLive::contentHash(*guide);
  refreshMidiGuideUi();
  return report;
}


void MainComponent::updateHostLoopRange(double startSeconds, double endSeconds,
                                        bool enabled, bool hasRange)
{
  hasCachedHostLoopRange = true;
  cachedHostLoopStartSeconds = startSeconds;
  cachedHostLoopEndSeconds = endSeconds;
  cachedHostLoopEnabled = enabled;
  cachedHostLoopHasRange = hasRange;

  applyCachedHostLoopRange();
}

void MainComponent::applyCachedHostLoopRange()
{
  if (!hasCachedHostLoopRange)
    return;

  auto *project = getProject();
  if (!project)
    return;

  if (cachedHostLoopHasRange &&
      cachedHostLoopEndSeconds > cachedHostLoopStartSeconds)
  {
    // Cached values are host timeline seconds; the project's loop range is
    // stored in project (modification) time, same as everything else drawn.
    project->setLoopRange(
        pianoRoll.timelineToProject(cachedHostLoopStartSeconds),
        pianoRoll.timelineToProject(cachedHostLoopEndSeconds));
    project->setLoopEnabled(cachedHostLoopEnabled);
  }
  else
  {
    if (cachedHostLoopHasRange)
      project->clearLoopRange();
    else
      project->setLoopEnabled(false);
  }

  toolbar.setLoopEnabled(cachedHostLoopEnabled);
  pianoRoll.repaint();
}

bool MainComponent::hasAnalyzedProject() const
{
  if (auto *project = getProject())
  {
    auto &audioData = project->getAudioData();
    return audioData.waveform.getNumSamples() > 0 && !audioData.f0.empty();
  }
  return false;
}

void MainComponent::bindRealtimeProcessor(RealtimePitchProcessor &processor)
{
  processor.setProject(getProject());
}

juce::String MainComponent::serializeProjectJson() const
{
  if (auto *project = getProject())
  {
    auto json = ProjectSerializer::toJson(*project);
    return juce::JSON::toString(json, false);
  }
  return {};
}

bool MainComponent::restoreProjectJson(const juce::String &jsonString)
{
  if (jsonString.isEmpty())
    return false;
  if (auto *project = getProject())
  {
    auto json = juce::JSON::parse(jsonString);
    if (json.isObject())
    {
      if (!ProjectSerializer::fromJson(*project, json))
        return false;

      // D-285/3: mismo chequeo que en la restauracion del ARA; ver alli.
      {
        const float desync = project->maxCurveNotesDisagreement();
        if (desync > 0.5f)
        {
          ++curveRepairAttempts;
          LOG("P1b: proyecto abierto con la base desfasada de las notas (" +
              juce::String(desync, 3) + " st); reconstruyo la base desde las notas");
          PitchCurveProcessor::rebuildBaseFromNotes(*project);
          project->markEditedNotesDirty();
          // D-247/D-287: marcar sucio sin pedir el render deja el audio viejo
          // sonando con el modelo ya cambiado.
          markRenderDirty();
        }
      }
      applyProjectSynthesisEngine();
      pianoRoll.setProject(project);
      pianoRollView.setProject(project);
      restoreProjectPresentation();
      parameterPanel.setProject(project);
      toolbar.setTotalTime(project->getAudioData().getDuration());
      toolbar.setTransportEnabled(true);
      toolbar.setLoopEnabled(project->getLoopRange().enabled);
      applyCachedHostLoopRange();
      if (hasAnalyzedProject())
        fitAnalyzedPitchRangeToView(*project);
      repaint();
      notifyProjectDataChanged();
      return true;
    }
  }
  return false;
}

bool MainComponent::restoreProjectSnapshot(const Project &snapshot)
{
  liveRecordingActive = false;
  if (auto *project = getProject())
  {
    const auto macroParameters =
        isPluginMode() ? project->getMacroParameters() : nullptr;
    *project = snapshot;
    if (macroParameters)
      project->setMacroParameters(macroParameters);
    // D-285/3: un archivo restaurado puede traer las notas ya transpuestas y la
    // base de antes (visto en vivo: notas +7 semitonos y la curva 7 por debajo).
    // La nota es la verdad del proyecto: si la base no esta en su centro, se
    // reconstruye desde las notas. Una vez, al cargar. D-286: se mide la BASE,
    // no la curva compuesta (la vibracion del delta es legitima).
    {
      const float desync = project->maxCurveNotesDisagreement();
      if (desync > 0.5f)
      {
        ++curveRepairAttempts;
        LOG("P1b: archivo restaurado con la base desfasada de las notas (" +
            juce::String(desync, 3) + " st); reconstruyo la base desde las notas");
        PitchCurveProcessor::rebuildBaseFromNotes(*project);
        project->markEditedNotesDirty();
        // D-247/D-287: marcar sucio sin pedir el render deja el audio viejo
        // sonando con el modelo ya cambiado.
        markRenderDirty();
      }
    }
    applyProjectSynthesisEngine();
    pianoRoll.setProject(project);
    pianoRollView.setProject(project);
    restoreProjectPresentation();
    parameterPanel.setProject(project);
    toolbar.setTotalTime(project->getAudioData().getDuration());
    toolbar.setTransportEnabled(true);
    toolbar.setLoopEnabled(project->getLoopRange().enabled);
    applyCachedHostLoopRange();
    if (hasAnalyzedProject())
      fitAnalyzedPitchRangeToView(*project);
    repaint();
    notifyProjectDataChanged();
    return true;
  }
  return false;
}

void MainComponent::notifyHostStopped()
{
  if (!isPluginMode())
    return;

  if (previewRegionActive)
    return;

  updateHostPlaybackState(false);
}

double MainComponent::nowMs() const
{
  return juce::Time::getMillisecondCounterHiRes();
}

bool MainComponent::cursorIsVisible(double timeSeconds) const
{
  if (pianoRoll.getVisibleContentWidth() <= 0)
    return false;
  const double x = timeSeconds * pianoRoll.getPixelsPerSecond();
  const double left = pianoRoll.getScrollX();
  return x >= left &&
         x <= left + static_cast<double>(pianoRoll.getVisibleContentWidth());
}

void MainComponent::noteAraSelectionStarted()
{
  latencyTrace.selectionStartedMs = nowMs();
  latencyTrace.selectionBoundMs = 0.0;
  latencyTrace.selectionFirstPaintMs = 0.0;
  latencyTrace.selectionPaintBase = pianoRoll.getPaintCount();
}

void MainComponent::noteAraRegionRefreshDuration(double durationMs)
{
  latencyTrace.lastRegionRefreshMs = durationMs;
  latencyTrace.maxRegionRefreshMs =
      std::max(latencyTrace.maxRegionRefreshMs, durationMs);
}

void MainComponent::noteAraArchiveRestoreDuration(double durationMs)
{
  latencyTrace.lastArchiveRestoreMs = durationMs;
  latencyTrace.maxArchiveRestoreMs =
      std::max(latencyTrace.maxArchiveRestoreMs, durationMs);
}

void MainComponent::noteAraActivationDuration(double durationMs)
{
  latencyTrace.lastActivationMs = durationMs;
  latencyTrace.maxActivationMs =
      std::max(latencyTrace.maxActivationMs, durationMs);
}

void MainComponent::noteAraActivationBreakdown(
    double cancelMs, double copyMs, double parseMs, double installMs,
    double focusMs, double bindMs, double totalMs)
{
  latencyTrace.lastActivationCancelMs = cancelMs;
  latencyTrace.lastActivationCopyMs = copyMs;
  latencyTrace.lastActivationParseMs = parseMs;
  latencyTrace.lastActivationInstallMs = installMs;
  latencyTrace.lastActivationFocusMs = focusMs;
  latencyTrace.lastActivationBindMs = bindMs;
  latencyTrace.lastActivationTotalMs = totalMs;
}

void MainComponent::noteAraLayoutStarted()
{
  if (getProject() == nullptr)
    return;
  const double cursor = pianoRoll.getCursorTime();
  const double scroll = pianoRoll.getScrollX();
  if (scroll > 100.0 && cursorIsVisible(cursor))
  {
    latencyTrace.layoutScrollGuardActive = true;
    latencyTrace.layoutScrollGuardScroll = scroll;
    latencyTrace.layoutScrollGuardCursorVisible = true;
    latencyTrace.layoutScrollGuardUntilMs = nowMs() + 500.0;
  }
}

void MainComponent::noteAraLayoutFinished()
{
  if (!latencyTrace.layoutScrollGuardActive)
    return;
  if (pianoRoll.getScrollX() < 1.0 &&
      latencyTrace.layoutScrollGuardScroll > 100.0)
  {
    pianoRoll.setScrollX(latencyTrace.layoutScrollGuardScroll);
    ++latencyTrace.layoutScrollGuardRestoreCount;
  }
}

void MainComponent::noteAraEditorOpened(double hostCursorSeconds)
{
#if defined(PITCHNET_D180_R34_LEGACY)
  // D-180-R3/R4 measurement only: pre-fix behaviour (no open reveal).
  (void)hostCursorSeconds;
#else
  pendingOpenCursorReveal = true;
  if (pitchnet::shouldSeedCursorOnOpen(isPlaying, hostCursorSeconds > 0.01))
  {
    // The editor can open before the transport callback delivers a stopped
    // seek; seed the cursor now so the first bound paint is not at zero.
    updatePlaybackPosition(hostCursorSeconds);
    const double displayTime = pendingCursorTime.load();
    pianoRoll.setCursorTime(displayTime);
    toolbar.setCurrentTime(displayTime);
    hasPendingCursorUpdate.store(false);
  }
#endif
}

void MainComponent::updateUiLatencyPaintTrace()
{
  const auto paintCount = pianoRoll.getPaintCount();
  const double stamp = nowMs();

  if (latencyTrace.selectionBoundMs > 0.0 &&
      latencyTrace.selectionFirstPaintMs == 0.0 &&
      paintCount > latencyTrace.selectionPaintBase)
  {
    latencyTrace.selectionFirstPaintMs = stamp;
    latencyTrace.selectionScrollAtPaint = pianoRoll.getScrollX();
    latencyTrace.selectionCursorVisibleAtPaint =
        cursorIsVisible(pianoRoll.getCursorTime());
  }

  if (latencyTrace.playStateMs > 0.0 &&
      latencyTrace.playFirstPaintMs == 0.0 &&
      paintCount > latencyTrace.playPaintBase)
    latencyTrace.playFirstPaintMs = stamp;

  if (latencyTrace.playCursorMs > 0.0 &&
      latencyTrace.playCursorFirstPaintMs == 0.0 &&
      paintCount > latencyTrace.playCursorPaintBase)
  {
    latencyTrace.playCursorFirstPaintMs = stamp;
    latencyTrace.playCursorVisible =
        cursorIsVisible(pianoRoll.getCursorTime());
  }

  if (latencyTrace.stoppedSeekAppliedMs > 0.0 &&
      latencyTrace.stoppedSeekFirstPaintMs == 0.0 &&
      paintCount > latencyTrace.stoppedSeekPaintBase)
    latencyTrace.stoppedSeekFirstPaintMs = stamp;
}

void MainComponent::triggerResynthesis()
{
  if (!isPluginMode())
    return;

  // Triggered by DAW parameter automation (pitch offset, formant shift).
  // These parameters affect the complete render and do not dirty a particular
  // note, so explicitly request a full-range incremental pass.
  parameterPanel.updateGlobalSliders();
  if (auto *project = getProject())
  {
    const int totalFrames = static_cast<int>(
        project->getAudioData().melSpectrogram.size());
    if (totalFrames > 0)
      project->setF0DirtyRange(0, totalFrames);
  }
  markRenderDirty();
  notifyProjectDataChanged();
  if (onPitchEditFinished)
    onPitchEditFinished();
}

void MainComponent::setTrackViewModeAvailable(bool available) {
  toolbar.setTrackViewAvailable(available);
  // The left rail's Tracks drawer is ARA only, like the Clip / Track toggle.
  toolbar.setLeftPanelAvailable(available);
  workspace.setRailPanelAvailable("tracks", available);
  if (!available && workspace.isRailPanelVisible("tracks"))
    workspace.showRailPanel("tracks", false);
  pianoRollView.setTrackViewModeAvailable(available);
  const bool track = available && settingsManager != nullptr &&
                     settingsManager->getTrackViewMode();
  pianoRollView.setTrackViewMode(track);
  toolbar.setTrackViewMode(track);
}

void MainComponent::updateRegionPreviews(MainViewRegionPreviewList previews) {
  pianoRoll.setRegionPreviews(previews);
  pianoRollView.setRegionPreviews(std::move(previews));
}

void MainComponent::releaseBorrowedProject(const Project *project) {
  // N10 (D-350): the canvas draws every item from the Project its modification
  // owns. Before one of them is destroyed, the publications that point into it
  // must go: the previews (borrowed Project* and Note*) and the index. The next
  // publication rebuilds both from what is still alive, and the selection
  // re-adopts the live flags (refresh(nullptr) touches none of them).
  if (project == nullptr)
    return;
  // R5b/D-356: the guide store owns the guide data, so a Project death cannot
  // leave a dangling pointer to it. The store is emptied only when the LAST
  // Project of the document dies; an item switch releases nothing.
  if (midiGuideStore->releaseProject(project)) {
    selectedMidiGuide = -1;
    refreshMidiGuideUi();
  }
  bool borrowed = false;
  if (documentNoteIndex != nullptr) {
    for (const auto &region : documentNoteIndex->regions)
      borrowed = borrowed || region.project == project;
    for (const auto &ref : documentNoteIndex->notes)
      borrowed = borrowed || ref.project == project;
    for (const auto &ref : documentNoteIndex->outsideNotes)
      borrowed = borrowed || ref.project == project;
  }
  if (!borrowed)
    return;
  updateRegionPreviews(nullptr);
  updateDocumentNoteIndex(nullptr);
}

void MainComponent::updateDocumentNoteIndex(DocumentNoteIndexPtr index) {
  // Read-only: the index only supplies enumeration and pointers for the local
  // channel (N1) and the document selection (N2).
  documentNoteIndex = std::move(index);
  // R5b/D-356: the guide store is scoped to this document. The track key tells
  // it when another track replaced this one (a new document has no guides); the
  // Projects tell it when the whole document is gone, without reacting to an
  // item change. Both are republished from this one path.
  // R5d/D-358: the key is STABLE (Models/TrackIdentity.h), so recreating the
  // RegionSequence does not look like another track; and an unknown key imports
  // the document's cache instead of emptying the list.
  if (midiGuideStore->bindTrack(documentNoteIndex != nullptr
                                   ? documentNoteIndex->trackKey
                                   : juce::String()))
    selectedMidiGuide = -1;
  std::vector<const Project *> documentProjects;
  if (documentNoteIndex != nullptr)
    for (const auto &region : documentNoteIndex->regions)
      if (region.project != nullptr)
        documentProjects.push_back(region.project);
  midiGuideStore->observeProjects(std::move(documentProjects));
  importLegacyMidiGuides();
  refreshMidiGuideUi();
  if (documentNoteSelection != nullptr) {
    // Re-adopts the live flags and drops anything a deleted item or a reloaded
    // project took away, so the selection never outlives its notes. N9 (D-349):
    // the set also becomes the selection owner of these projects here, and
    // releases the ones that left the track (clip mode publishes no index).
    documentNoteSelection->refresh(documentNoteIndex);
  }
  pianoRoll.setDocumentNoteContext(documentNoteIndex, documentNoteSelection);
  pianoRollView.setDocumentNoteIndex(documentNoteIndex);
}

void MainComponent::updateTrackList(
    const std::vector<MainViewTrackEntry> &tracks,
    const juce::String &activeKey) {
  trackListPanel.setTracks(tracks, activeKey);
}

void MainComponent::setHostTransportControlAvailable(bool available)
{
  hostTransportControlAvailable = available;

  // Play / stop / cycle only make sense when the host transport is reachable
  // (ARA). In non-ARA plugin mode the plugin cannot move the host playhead, so
  // those controls - and cycle-range editing on the timeline - stay inert.
  toolbar.setHostTransportAvailable(available);
  pianoRoll.setCycleEditEnabled(available);

  if (!available)
  {
    isPlaying = false;
    toolbar.setPlaying(false);
  }

  if (commandManager)
    commandManager->commandStatusChanged();
}

bool MainComponent::isARAModeActive() const
{
  // Check if we're in plugin mode and have project data from ARA
  // ARA mode is indicated by having project data but no manual capture
  // In ARA mode, audio comes from ARA document controller, not from
  // processBlock
  if (!isPluginMode())
    return false;

  // If we have project data and it wasn't captured manually, it's likely from
  // ARA This is a heuristic - in a real implementation, we'd track this
  // explicitly
  if (auto *project = getProject();
      project && project->getAudioData().waveform.getNumSamples() > 0)
  {
    // Check if we're not currently capturing (which would indicate non-ARA
    // mode) Note: This requires access to PluginProcessor, which we don't have
    // here A better approach would be to set a flag when ARA audio is received
    return true; // Assume ARA if we have project data in plugin mode
  }

  return false;
}

// ApplicationCommandTarget interface implementations
juce::ApplicationCommandTarget *MainComponent::getNextCommandTarget()
{
  return nullptr;
}

void MainComponent::getAllCommands(juce::Array<juce::CommandID> &commands)
{
  // Register all application commands that MainComponent handles
  const juce::CommandID commandArray[] = {
      // File commands
      CommandIDs::openFile,
      CommandIDs::saveProject,
      CommandIDs::saveProjectAs,
      CommandIDs::exportAudio,
      CommandIDs::exportMidi,
      CommandIDs::quit,

      // Edit commands
      CommandIDs::undo,
      CommandIDs::redo,
      CommandIDs::selectAll,

      // View commands
      CommandIDs::showSettings,
      CommandIDs::showAbout,
      CommandIDs::showDeltaPitch,
      CommandIDs::showBasePitch,
      CommandIDs::zoomFull,

      // Transport commands
      CommandIDs::playPause,
      CommandIDs::stop,
      CommandIDs::goToStart,
      CommandIDs::goToEnd,

      // Editing tools, Melodyne order and shortcuts (F1..F6).
      CommandIDs::activateMainTool,
      CommandIDs::activatePitchTool,
      CommandIDs::activateFormantTool,
      CommandIDs::activateAmplitudeTool,
      CommandIDs::activateTimingTool,
      CommandIDs::activateSeparationTool,

      // Melodyne macros and note commands.
      CommandIDs::correctPitch,
      CommandIDs::quantizeTime,
      CommandIDs::leveling,
      CommandIDs::cutNotes,
      CommandIDs::copyNotes,
      CommandIDs::pasteNotes,
      CommandIDs::deleteNotes,
      CommandIDs::muteNotes,
      CommandIDs::unmuteNotes,
      CommandIDs::mergeNotes,
      CommandIDs::resetPitch,
      CommandIDs::resetFormant,
      CommandIDs::resetAmplitude,
      CommandIDs::resetTiming,
      CommandIDs::resetAllEdits};

  commands.addArray(commandArray, sizeof(commandArray) / sizeof(commandArray[0]));
}

void MainComponent::getCommandInfo(juce::CommandID commandID,
                                   juce::ApplicationCommandInfo &result)
{
  const auto primaryModifier =
#if JUCE_MAC
      juce::ModifierKeys::commandModifier;
#else
      juce::ModifierKeys::ctrlModifier;
#endif
  auto *project = getProject();
  switch (commandID)
  {
  // File commands
  case CommandIDs::openFile:
    result.setInfo(TR("command.open_audio"), TR("command.open_audio.desp"), TR("menu.file"), 0);
    result.addDefaultKeypress('o', primaryModifier);
    break;

  case CommandIDs::saveProject:
    result.setInfo(TR("command.save_project"), TR("command.save_project.desp"), TR("menu.file"), 0);
    result.addDefaultKeypress('s', primaryModifier);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::saveProjectAs:
    result.setInfo(TR("command.save_project_as"), TR("command.save_project_as.desp"),
                   TR("menu.file"), 0);
    result.addDefaultKeypress('s', primaryModifier | juce::ModifierKeys::shiftModifier);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::exportAudio:
    result.setInfo(TR("command.export_audio"), TR("command.export_audio.desp"), TR("menu.file"), 0);
    result.addDefaultKeypress('e', primaryModifier);
    result.setActive(project != nullptr &&
                     project->getAudioData().waveform.getNumSamples() > 0);
    break;

  case CommandIDs::exportMidi:
    result.setInfo(TR("command.export_midi"), TR("command.export_midi.desp"), TR("menu.file"), 0);
    result.setActive(project != nullptr && !project->getNotes().empty());
    break;

  case CommandIDs::quit:
    result.setInfo(TR("command.quit"), TR("command.quit.desp"), TR("menu.file"), 0);
    result.addDefaultKeypress('q', primaryModifier);
    result.setActive(!isPluginMode());
    break;

  // Edit commands
  case CommandIDs::undo:
    result.setInfo(TR("command.undo"), TR("command.undo.desp"), TR("menu.edit"), 0);
    result.addDefaultKeypress('z', primaryModifier);
    result.setActive(isPluginMode() ||
                     (undoManager != nullptr && undoManager->canUndo()));
    break;

  case CommandIDs::redo:
    result.setInfo(TR("command.redo"), TR("command.redo.desp"), TR("menu.edit"), 0);
#if JUCE_MAC
    result.addDefaultKeypress('z', primaryModifier | juce::ModifierKeys::shiftModifier);
#else
    // Melodyne's "Redo (alternative)" and the Windows convention.
    result.addDefaultKeypress('y', primaryModifier);
    result.addDefaultKeypress('z', primaryModifier | juce::ModifierKeys::shiftModifier);
#endif
    result.setActive(isPluginMode() ||
                     (undoManager != nullptr && undoManager->canRedo()));
    break;

  case CommandIDs::selectAll:
    result.setInfo(TR("command.select_all"), TR("command.select_all.desp"), TR("menu.edit"), 0);
    result.addDefaultKeypress('a', primaryModifier);
    result.setActive(project != nullptr);
    break;

  // View commands
  case CommandIDs::showSettings:
    result.setInfo(TR("command.settings"), TR("command.settings.desp"), TR("menu.view"), 0);
    result.addDefaultKeypress(',', primaryModifier);
    break;

  case CommandIDs::showAbout:
    result.setInfo(TR("command.about"), TR("command.about.desp"), TR("menu.view"), 0);
    break;

  case CommandIDs::showDeltaPitch:
    result.setInfo(TR("command.show_delta_pitch"), TR("command.show_delta_pitch.desp"), TR("menu.view"), 0);
    result.addDefaultKeypress('d', primaryModifier | juce::ModifierKeys::shiftModifier);
    result.setTicked(settingsManager->getShowDeltaPitch());
    break;

  case CommandIDs::showBasePitch:
    result.setInfo(TR("command.show_base_pitch"), TR("command.show_base_pitch.desp"), TR("menu.view"), 0);
    result.addDefaultKeypress('b', primaryModifier | juce::ModifierKeys::shiftModifier);
    result.setTicked(settingsManager->getShowBasePitch());
    break;

  case CommandIDs::zoomFull:
    // Cubase's "Zoom Full" key.
    result.setInfo(TR("command.zoom_full"), TR("command.zoom_full.desp"), TR("menu.view"), 0);
    result.addDefaultKeypress('f', juce::ModifierKeys::shiftModifier);
    result.setActive(project != nullptr);
    break;

  // Transport commands
  case CommandIDs::playPause:
    result.setInfo(TR("command.play_pause"), TR("command.play_pause.desp"), TR("category.transport"), 0);
    // In plugin mode space is normally left to the host. JUCE's Windows peer
    // forwards unhandled keys to the host window, but the Linux X11 peer does
    // not, so a focused editor would swallow space. Bind it on Linux; the
    // setActive() guard below keeps it inert without ARA transport control.
   #if JUCE_LINUX || JUCE_BSD
    result.addDefaultKeypress(juce::KeyPress::spaceKey, juce::ModifierKeys::noModifiers);
   #else
    if (!isPluginMode())
    {
      result.addDefaultKeypress(juce::KeyPress::spaceKey, juce::ModifierKeys::noModifiers);
      // Melodyne's stand-alone Play is the numeric keypad Enter. JUCE exposes
      // it as returnKey; Space stays as the DAW-style alternative.
      result.addDefaultKeypress(juce::KeyPress::returnKey, juce::ModifierKeys::noModifiers);
    }
   #endif
    // Non-ARA plugin mode has no host transport to drive.
    result.setActive(project != nullptr && hostTransportControlAvailable);
    break;

  case CommandIDs::stop:
    result.setInfo(TR("command.stop"), TR("command.stop.desp"), TR("category.transport"), 0);
    result.addDefaultKeypress(juce::KeyPress::escapeKey, juce::ModifierKeys::noModifiers);
    if (!isPluginMode())
      result.addDefaultKeypress(juce::KeyPress::numberPad0,
                                juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && isPlaying &&
                     hostTransportControlAvailable);
    break;

  case CommandIDs::goToStart:
    result.setInfo(TR("command.go_to_start"), TR("command.go_to_start.desp"), TR("category.transport"), 0);
    result.addDefaultKeypress(juce::KeyPress::homeKey, juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::goToEnd:
    result.setInfo(TR("command.go_to_end"), TR("command.go_to_end.desp"), TR("category.transport"), 0);
    result.addDefaultKeypress(juce::KeyPress::endKey, juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr);
    break;

  // Editing tools, Melodyne order. F1..F6 are Melodyne's defaults; F3 and F4
  // stay reserved for the Formant and Amplitude tools until their engine
  // exists, so the commands are visible but inactive (D-279).
  case CommandIDs::activateMainTool:
    result.setInfo(TR("command.main_tool"), TR("command.main_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress(juce::KeyPress::F1Key,
                              juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && toolGroupEnabled);
    result.setTicked(pianoRoll.getEditMode() == EditMode::Select);
    break;

  case CommandIDs::activatePitchTool:
    result.setInfo(TR("command.pitch_tool"), TR("command.pitch_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress(juce::KeyPress::F2Key,
                              juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && toolGroupEnabled);
    result.setTicked(pianoRoll.getEditMode() == EditMode::PitchDrawing);
    break;

  case CommandIDs::activateFormantTool:
    result.setInfo(TR("command.formant_tool"), TR("command.formant_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress(juce::KeyPress::F3Key,
                              juce::ModifierKeys::noModifiers);
    result.setActive(false); // no engine yet: honest, like the disabled row
    break;

  case CommandIDs::activateAmplitudeTool:
    result.setInfo(TR("command.amplitude_tool"),
                   TR("command.amplitude_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress(juce::KeyPress::F4Key,
                              juce::ModifierKeys::noModifiers);
    result.setActive(false); // no engine yet
    break;

  case CommandIDs::activateTimingTool:
    result.setInfo(TR("command.timing_tool"), TR("command.timing_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress(juce::KeyPress::F5Key,
                              juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && toolGroupEnabled);
    result.setTicked(pianoRoll.getEditMode() == EditMode::Timing);
    break;

  case CommandIDs::activateSeparationTool:
    result.setInfo(TR("command.split_tool"), TR("command.split_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress(juce::KeyPress::F6Key,
                              juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && toolGroupEnabled);
    result.setTicked(pianoRoll.getEditMode() == EditMode::Split);
    break;

  // Melodyne macros.
  case CommandIDs::correctPitch:
    result.setInfo(TR("command.correct_pitch"), TR("command.correct_pitch.desp"),
                   TR("category.macros"), 0);
    result.addDefaultKeypress('p', primaryModifier | juce::ModifierKeys::shiftModifier);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::quantizeTime:
    result.setInfo(TR("command.quantize_time"), TR("command.quantize_time.desp"),
                   TR("category.macros"), 0);
    result.addDefaultKeypress('t', primaryModifier | juce::ModifierKeys::shiftModifier);
    result.setActive(project != nullptr || pianoRoll.hasDocumentSelection());
    break;

  case CommandIDs::leveling:
    result.setInfo(TR("command.leveling"), TR("command.leveling.desp"),
                   TR("category.macros"), 0);
    result.setActive(false); // not implemented
    break;

  // Note commands. Cut/Copy/Paste/Delete are Melodyne's, but the audio
  // clipboard and note deletion are not implemented yet, so they stay
  // inactive instead of promising an edit that would do nothing.
  case CommandIDs::cutNotes:
    result.setInfo(TR("command.cut_notes"), TR("command.cut_notes.desp"),
                   TR("menu.edit"), 0);
    result.setActive(false);
    break;

  case CommandIDs::copyNotes:
    result.setInfo(TR("command.copy_notes"), TR("command.copy_notes.desp"),
                   TR("menu.edit"), 0);
    result.setActive(false);
    break;

  case CommandIDs::pasteNotes:
    result.setInfo(TR("command.paste_notes"), TR("command.paste_notes.desp"),
                   TR("menu.edit"), 0);
    result.setActive(false);
    break;

  case CommandIDs::deleteNotes:
    result.setInfo(TR("command.delete_notes"), TR("command.delete_notes.desp"),
                   TR("menu.edit"), 0);
    result.addDefaultKeypress(juce::KeyPress::deleteKey, 0);
    // N3: a selection that reaches other items counts too: the delete is a
    // batch then, and the active item's own list may be empty.
    result.setActive(pianoRoll.hasDocumentSelection() ||
                     (project != nullptr &&
                      !pianoRoll.getSelectedNotes().empty()));
    break;

  case CommandIDs::muteNotes:
    result.setInfo(TR("command.mute_notes"), TR("command.mute_notes.desp"),
                   TR("menu.edit"), 0);
    result.setActive(pianoRoll.hasDocumentSelection() ||
                     (project != nullptr &&
                      !pianoRoll.getSelectedNotes().empty()));
    break;

  case CommandIDs::unmuteNotes:
    result.setInfo(TR("command.unmute_notes"), TR("command.unmute_notes.desp"),
                   TR("menu.edit"), 0);
    result.setActive(pianoRoll.hasDocumentSelection() ||
                     (project != nullptr &&
                      !pianoRoll.getSelectedNotes().empty()));
    break;

  case CommandIDs::mergeNotes:
    result.setInfo(TR("command.merge_notes"), TR("command.merge_notes.desp"),
                   TR("menu.edit"), 0);
    result.setActive(project != nullptr &&
                     pianoRoll.getSelectedNotes().size() == 1 &&
                     pianoRoll.canGlueTarget(true));
    break;

  // Melodyne's Reset Individual Edits submenu.
  case CommandIDs::resetPitch:
  case CommandIDs::resetFormant:
  case CommandIDs::resetAmplitude:
  case CommandIDs::resetTiming:
  case CommandIDs::resetAllEdits:
  {
    const char* key = commandID == CommandIDs::resetPitch      ? "command.reset_pitch"
                      : commandID == CommandIDs::resetFormant   ? "command.reset_formant"
                      : commandID == CommandIDs::resetAmplitude ? "command.reset_amplitude"
                      : commandID == CommandIDs::resetTiming    ? "command.reset_timing"
                                                                : "command.reset_all";
    result.setInfo(TR(key), juce::String(), TR("menu.reset"), 0);
    result.setActive(project != nullptr &&
                     !pianoRoll.getSelectedNotes().empty());
    break;
  }

  default:
    break;
  }
}

bool MainComponent::perform(const ApplicationCommandTarget::InvocationInfo &info)
{
  switch (info.commandID)
  {
  // File commands
  case CommandIDs::openFile:
    this->openFile();
    return true;

  case CommandIDs::saveProject:
    this->saveProject();
    return true;

  case CommandIDs::saveProjectAs:
    this->saveProject(true);
    return true;

  case CommandIDs::exportAudio:
    exportFile();
    return true;

  case CommandIDs::exportMidi:
    exportMidiFile();
    return true;

  case CommandIDs::quit:
    juce::JUCEApplication::getInstance()->systemRequestedQuit();
    return true;

  // Edit commands
  case CommandIDs::undo:
    if (isPluginMode())
    {
      if (undoManager != nullptr && undoManager->canUndo())
        this->undo();
      return true; // Consume in plugin mode to avoid host-level undo conflicts
    }
    this->undo();
    return true;

  case CommandIDs::redo:
    if (isPluginMode())
    {
      if (undoManager != nullptr && undoManager->canRedo())
        this->redo();
      return true; // Consume in plugin mode to avoid host-level redo conflicts
    }
    this->redo();
    return true;

  case CommandIDs::selectAll:
    // N2: in track mode the document selection is the target, so "select all"
    // reaches the notes of every item of the track (both takes, deduplicated).
    if (pianoRoll.selectAllDocumentNotes())
      return true;
    if (auto *project = getProject())
    {
      project->selectAllNotes();
      pianoRoll.repaint();
    }
    return true;

  // View commands
  case CommandIDs::showSettings:
    showSettings();
    return true;

  case CommandIDs::showAbout:
    showAboutPopup();
    return true;

  case CommandIDs::showDeltaPitch:
  {
    bool newState = !settingsManager->getShowDeltaPitch();
    pianoRoll.setShowDeltaPitch(newState);
    settingsManager->setShowDeltaPitch(newState);
    settingsManager->saveConfig();
    commandManager->commandStatusChanged();
    return true;
  }

  case CommandIDs::zoomFull:
    zoomToFull();
    return true;

  case CommandIDs::showBasePitch:
  {
    bool newState = !settingsManager->getShowBasePitch();
    pianoRoll.setShowBasePitch(newState);
    settingsManager->setShowBasePitch(newState);
    settingsManager->saveConfig();
    commandManager->commandStatusChanged();
    return true;
  }

  // Transport commands
  case CommandIDs::playPause:
    if (isPlaying)
      pause();
    else
      play();
    return true;

  case CommandIDs::stop:
    this->stop();
    return true;

  case CommandIDs::goToStart:
    if (auto *project = getProject())
      seek(std::max(0.0, project->getAudioData().timelineOffsetSeconds));
    return true;

  case CommandIDs::goToEnd:
    if (auto *project = getProject())
    {
      seek(project->getAudioData().getDuration());
    }
    return true;

  // Editing tools, Melodyne order.
  case CommandIDs::activateMainTool:
    if (toolGroupEnabled)
      setEditMode(EditMode::Select);
    return true;

  case CommandIDs::activatePitchTool:
    if (toolGroupEnabled)
      setEditMode(EditMode::PitchDrawing);
    return true;

  case CommandIDs::activateTimingTool:
    if (toolGroupEnabled)
      setEditMode(EditMode::Timing);
    return true;

  case CommandIDs::activateSeparationTool:
    if (toolGroupEnabled)
      setEditMode(EditMode::Split);
    return true;

  case CommandIDs::activateFormantTool:
  case CommandIDs::activateAmplitudeTool:
  case CommandIDs::leveling:
  case CommandIDs::cutNotes:
  case CommandIDs::copyNotes:
  case CommandIDs::pasteNotes:
    return true; // visible but inactive; the command manager never calls them

  case CommandIDs::correctPitch:
    applyCorrectPitchMacro();
    return true;

  case CommandIDs::quantizeTime:
    showQuantizeTimeMacroMenu(&toolbar);
    return true;

  case CommandIDs::deleteNotes:
    pianoRoll.deleteSelection();
    return true;

  case CommandIDs::muteNotes:
    pianoRoll.setMutedForNotes(pianoRoll.getSelectedNotes(), true);
    return true;

  case CommandIDs::unmuteNotes:
    pianoRoll.setMutedForNotes(pianoRoll.getSelectedNotes(), false);
    return true;

  case CommandIDs::mergeNotes:
    pianoRoll.mergeSelectedNotes();
    return true;

  case CommandIDs::resetPitch:
    resetSelection(PianoRollComponent::NoteRestoreMode::Pitch);
    return true;

  case CommandIDs::resetFormant:
    resetSelection(PianoRollComponent::NoteRestoreMode::Formant);
    return true;

  case CommandIDs::resetAmplitude:
    resetSelection(PianoRollComponent::NoteRestoreMode::Amplitude);
    return true;

  case CommandIDs::resetTiming:
    resetSelection(PianoRollComponent::NoteRestoreMode::Timing);
    return true;

  case CommandIDs::resetAllEdits:
    resetSelection(PianoRollComponent::NoteRestoreMode::All);
    return true;

  default:
    return false;
  }
}

void MainComponent::restoreProjectPresentation()
{
  auto *project = getProject();
  if (project == nullptr)
    return;
  const int width = project->uiWidth;
  const int height = project->uiHeight;
  // N12 (D-354): the overview is view state and it has ONE owner: the settings
  // manager, which the toggle also writes (see onOverviewVisibilityChanged).
  // Loading an explicit project may still seed it from the JSON field, which
  // stays for compatibility (FORMAT_VERSION 5); changing item never does.
  if (project->thumbnailVisible != settingsManager->getOverviewVisible())
  {
    settingsManager->setOverviewVisible(project->thumbnailVisible);
    pianoRollView.setOverviewVisible(project->thumbnailVisible);
  }
  if (width <= 0 || height <= 0)
    return;
  auto size = juce::Point<int>(width, height);
  if (auto *display = WindowSizing::getDisplayForComponent(this))
    size = WindowSizing::getClampedSize(width, height, *display,
                                       WindowSizing::Constraints());
  if (auto *editor = findParentComponentOfClass<juce::AudioProcessorEditor>())
    editor->setSize(size.x, size.y);
  else if (auto *window = findParentComponentOfClass<juce::DocumentWindow>())
    window->setContentComponentSize(size.x, size.y);
  else
    setSize(size.x, size.y);
}
