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

MainComponent::MainComponent(bool enableAudioDevice)
    : enableAudioDeviceFlag(enableAudioDevice), pianoRollView(pianoRoll)
{
  // U3 (D-397): the body is split by responsibility into three contiguous
  // ranges and called in the order the original had them. Definitions live in
  // MainComponentSetup.cpp, MainComponentState.cpp and
  // MainComponentWiring.cpp.
  constructSetupInferenceAndAudio();
  constructInitialUiState();
  constructWireCallbacks();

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
      // 0.5.0 (D-466): no cargar aqui los detectores (FCPE + GAME, ~1 s y
      // ~260 MB por instancia). Este controlador pinta y renderiza; el
      // analisis corre en otro controlador que carga lo que necesita en su
      // hilo (setHostAudioAsync), y un render con vocoder lo carga solo
      // (D-197). Cargarlos aqui solo retrasaba la ventana del editor.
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
  SettingsOverlayController(*this).reloadInferenceModels(async);
}

void MainComponent::refreshRenderDeviceOptions()
{
  SettingsOverlayController(*this).refreshRenderDeviceOptions();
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
  cancelSelectionAudition();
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
  MainLayout(*this).paint(g);
}

void MainComponent::paintOverChildren(juce::Graphics &g)
{
  MainLayout(*this).paintOverChildren(g);
}

void MainComponent::resized()
{
  MainLayout(*this).resized();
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
  McpCommandController(*this).poll();
}

void MainComponent::mcpWriteViewReport(juce::DynamicObject &out)
{
  McpCommandController(*this).writeViewReport(out);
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
  McpCommandController(*this).handleGuideDebug(ctx);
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
  McpCommandController(*this).handleNotesDebug(ctx);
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

  // V6/D-407: one panel; the old ids "midi" and "tracks" are aliases.
  juce::String panelId = request.getProperty("panel", "layers").toString();
  if (panelId == "midi" || panelId == "tracks")
    panelId = "layers";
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
  McpCommandController(*this).handleDumpCurve(ctx);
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
  McpCommandController(*this).handleProbeAudio(ctx);
}

void MainComponent::handleMcpDumpAudio(McpCommandContext &ctx)
{
  McpCommandController(*this).handleDumpAudio(ctx);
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
  McpCommandController(*this).handleResetUiTrace(ctx);
}

void MainComponent::handleMcpPaintHistory(McpCommandContext &ctx)
{
  McpCommandController(*this).handlePaintHistory(ctx);
}

void MainComponent::handleMcpUiState(McpCommandContext &ctx)
{
  McpCommandController(*this).handleUiState(ctx);
}

void MainComponent::timerCallback()
{
  TimerController(*this).tick();
}

bool MainComponent::keyPressed(const juce::KeyPress &key,
                               juce::Component *originatingComponent)
{
  return CommandController(*this).keyPressed(key, originatingComponent);
}

void MainComponent::saveProject(bool saveAs)
{
  ProjectLifecycleController(*this).saveProject(saveAs);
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
  ProjectLifecycleController(*this).analyzeAudio();
}

void MainComponent::analyzeAudio(
    Project &targetProject,
    const std::function<void(double, const juce::String &)> &onProgress,
    std::function<void()> onComplete)
{
  ProjectLifecycleController(*this).analyzeAudio(targetProject, onProgress,
                                                 std::move(onComplete));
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
  fitAnalyzedPitchRangeToView(*project, true);
}

void MainComponent::fitAnalyzedPitchRangeToView(Project &project,
                                                bool force)
{
  if (pitchViewInitialized && !force)
    return;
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
    pitchViewInitialized = true;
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
  HostTransportController(*this).play();
}

void MainComponent::pause()
{
  HostTransportController(*this).pause();
}

void MainComponent::stop()
{
  HostTransportController(*this).stop();
}

void MainComponent::seek(double time, bool scrollToCursor)
{
  HostTransportController(*this).seek(time, scrollToCursor);
}

void MainComponent::previewNoteRegion(int startFrame, int endFrame)
{
  AuditionController(*this).previewNoteRegion(startFrame, endFrame);
}

void MainComponent::finishPreviewRegion(bool restorePosition)
{
  AuditionController(*this).finishPreviewRegion(restorePosition);
}

void MainComponent::auditionDraggedNote(const Note &note)
{
  AuditionController(*this).auditionDraggedNote(note);
}

void MainComponent::dispatchPendingDragAudition()
{
  AuditionController(*this).dispatchPendingDragAudition();
}

void MainComponent::abandonDragAudition(bool stopSound)
{
  AuditionController(*this).abandonDragAudition(stopSound);
}

void MainComponent::finishDraggedNoteAudition()
{
  AuditionController(*this).finishDraggedNoteAudition();
}

void MainComponent::cancelDraggedNoteAudition()
{
  AuditionController(*this).cancelDraggedNoteAudition();
}

void MainComponent::auditionDragStartedFromSelection()
{
  // 0.4.2 (V1.3): the gesture crossed the drag threshold. With the vocal
  // audition on, the click voice keeps the output until the first drag
  // rendering is ready and replaces it (single audible source). With it off,
  // cancel as before so the key/selection never outlives the press.
  if (selectionAuditionEnabled && selectionAuditionActive)
  {
    selectionAuditionHoldsForDrag = true;
    return;
  }
  cancelSelectionAudition();
  finishPianoKeyAudition();
}

void MainComponent::suppressPendingDragAudition()
{
  // A drag whose rendering is still in flight does not own the output yet, so
  // the transport/region takeover cannot see it. Drop it silently; the mouse
  // up clears the suppression.
  if (noteDragAuditionActive &&
      auditionOutput.owner() != AuditionOutput::Source::DraggedSegment)
    abandonDragAudition(true);
}

void MainComponent::auditionPianoKey(int midiNote)
{
  AuditionController(*this).auditionPianoKey(midiNote);
}

void MainComponent::finishPianoKeyAudition()
{
  AuditionController(*this).finishPianoKeyAudition();
}

void MainComponent::auditionSelectedNote(const Note &note)
{
  AuditionController(*this).auditionSelectedNote(note);
}

void MainComponent::cancelSelectionAudition()
{
  AuditionController(*this).cancelSelectionAudition();
}

void MainComponent::jumpTransport(bool forward)
{
  HostTransportController(*this).jumpTransport(forward);
}

void MainComponent::resynthesizeIncremental()
{
  RenderUiController(*this).resynthesizeIncremental();
}

// P1b: an edit, an undo, an engine change, an MCP command or DAW automation
// only marks. The audio is not touched here; the blocks wait for Play.

void MainComponent::markRenderDirty()
{
  RenderUiController(*this).markRenderDirty();
}

// D-249: un render al soltar la edicion, con debounce y coalescing. Se sirve
// desde el timer de la UI (nunca desde el hilo de audio). Mientras haya un
// render en vuelo o una cadena de Play activa no se lanza otro: al terminar,
// finishBackendRender re-renderiza si la revision cambio.
void MainComponent::serviceEditRender()
{
  RenderUiController(*this).serviceEditRender();
}

// D-285: red por si un cierre se pierde igual. Si el estado dice que hay un
// render en vuelo pero no hay ninguna peticion viva durante 3 s, se suelta la
// cadena y se re-arma un intento (uno por revision). No es un parche del
// sintoma â€”ese lo cierran los pestillos de finishBackendRenderâ€”, es lo que
// impide que un cierre perdido vuelva a dejar el editor sin poder renderizar.
void MainComponent::rescueStalledRender()
{
  RenderUiController(*this).rescueStalledRender();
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
  RenderUiController(*this).catchUpStaleAudio();
}

// P1b fase 6: el barrido se alimenta de la cola, no del proyecto. Solo se
// muestra mientras hay un render en curso; con bloques sucios esperando a
// Play no se dibuja nada (el progreso vive en la barra superior).
void MainComponent::pushSweepState()
{
  RenderUiController(*this).pushSweepState();
}

// P1b: Play from the UI. Renders the dirty blocks first and only then starts
// the transport; the cursor does not advance until the last block is done.
void MainComponent::flushDirtyBlocks()
{
  RenderUiController(*this).flushDirtyBlocks();
}

// P1b fase 3: the host started playback. With dirty blocks the transport is
// held back: stop, render, restart. Without them this returns false and the
// play edge goes through untouched (no stop/start).
bool MainComponent::flushDirtyBlocksForHostPlay()
{
  return RenderUiController(*this).flushDirtyBlocksForHostPlay();
}

void MainComponent::rerenderEditedNotes()
{
  RenderUiController(*this).rerenderEditedNotes();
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
  RenderUiController(*this).showRenderStatus(status);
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
  MainLayout(*this).refreshEditorChrome();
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

void MainComponent::applyGlobalSynthesisEngine(SynthesisEngineType type)
{
  const auto currentEngine = settingsManager != nullptr
                                 ? settingsManager->getSynthesisEngineType()
                                 : defaultSynthesisEngineType();
  if (isPlaying)
  {
    LOG("engine: cambio global rechazado, el transporte esta sonando (D-288)");
    enginePanel.setBlockNotice("Para cambiar de motor, para la reproduccion.");
    parameterPanel.setSynthesisEngine(currentEngine);
    enginePanel.setSynthesisEngine(currentEngine);
    return;
  }

  if (settingsManager != nullptr)
  {
    settingsManager->setSynthesisEngineType(type);
    settingsManager->saveConfig();
  }
  // The preference above is the default for new documents. This document
  // records its own choice so save/reopen does not hand it the engine of
  // whichever other audio was modified last (D-174, I-19).
  if (auto *project = getProject())
    project->setSynthesisEngine(type);
  if (editorController)
    editorController->setSynthesisEngineType(type);
  // In plugin mode this controller writes the shared engine preference, so
  // processor-owned ARA/background controllers observe the same global engine.
  rerenderEditedNotes();
  notifyProjectDataChanged();
  parameterPanel.setSynthesisEngine(type);
  enginePanel.setSynthesisEngine(type);
  toolbar.setEngineSummary(type == SynthesisEngineType::Vocoder ? "Neural"
                           : type == SynthesisEngineType::Pitchcore ? "Pitchcore"
                                                                    : "Classic");
  pianoRoll.repaint();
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

void MainComponent::selectEditorTool(EditorTool tool)
{
  // 0.3.0 (V2): one path for the top bar, the floating menu and the F1..F6
  // commands, so both bars always show the same active group.
  if (!isToolAvailable(tool))
    return;
  if (isAdvancedOnlyTool(tool) && editorUiMode != EditorUiMode::Advanced)
    return;
  // Order matters: setEditMode() keeps the row in step with the canvas, then
  // the exact tool wins so a variant (Mano, Lupa, Separacion...) survives.
  setEditMode(editModeForTool(tool));
  toolbar.setActiveTool(tool);
  pianoRollView.setCurrentTool(tool);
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
  RenderUiController(*this).finishBackendRender(success);
}

// D-285/2, corregido en D-286: la curva se dibuja y se sintetiza desde base +
// delta, y las notas se dibujan desde su centro. `curve_vs_notes_st` del
// heartbeat mide cuanto se separa la BASE del centro de las notas; el delta
// (vibracion, portamento, drift) no cuenta: es la fuente, no un desfase. La
// reparacion es SOLO al cargar (restoreProjectSnapshot/restoreProjectJson), no
// periodica: reparar en caliente cambiaria el audio sin que el usuario lo pida.
void MainComponent::showSettings()
{
  SettingsOverlayController(*this).showSettings();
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
  HostTransportController(*this).setHostAudio(buffer, sampleRate,
                                             timelineOffsetSeconds);
}

void MainComponent::beginLiveRecording(double sampleRate,
                                       double timelineOffsetSeconds)
{
  HostTransportController(*this).beginLiveRecording(sampleRate,
                                                    timelineOffsetSeconds);
}

void MainComponent::appendLiveRecordingAudio(
    const juce::AudioBuffer<float> &buffer)
{
  HostTransportController(*this).appendLiveRecordingAudio(buffer);
}

void MainComponent::setTimelineDisplayOffset(double seconds)
{
  HostTransportController(*this).setTimelineDisplayOffset(seconds);
}

void MainComponent::updateHostAudioTimelineOffset(double timelineOffsetSeconds)
{
  HostTransportController(*this).updateHostAudioTimelineOffset(timelineOffsetSeconds);
}

void MainComponent::clearHostAudio()
{
  HostTransportController(*this).clearHostAudio();
}

void MainComponent::focusTimelineRange(double startSeconds, double endSeconds)
{
  HostTransportController(*this).focusTimelineRange(startSeconds, endSeconds);
}

void MainComponent::updatePlaybackPosition(double timeSeconds)
{
  HostTransportController(*this).updatePlaybackPosition(timeSeconds);
}

void MainComponent::updateHostPlaybackState(bool hostIsPlaying)
{
  HostTransportController(*this).updateHostPlaybackState(hostIsPlaying);
}

void MainComponent::updateHostTimelineState(double bpm, int numerator,
                                            int denominator)
{
  HostTransportController(*this).updateHostTimelineState(bpm, numerator,
                                                          denominator);
}

void MainComponent::updateHostTempoMap(
    std::shared_ptr<const HostTempoMap> tempoMap)
{
  HostTransportController(*this).updateHostTempoMap(std::move(tempoMap));
}


void MainComponent::importMidiGuideFromFile()
{
  MidiGuideController(*this).importMidiGuideFromFile();
}

void MainComponent::removeSelectedMidiGuide()
{
  MidiGuideController(*this).removeSelectedMidiGuide();
}

void MainComponent::setMidiGuideSelected(int index)
{
  MidiGuideController(*this).setMidiGuideSelected(index);
}

void MainComponent::setMidiGuideGhostsVisible(bool visible)
{
  MidiGuideController(*this).setMidiGuideGhostsVisible(visible);
}

void MainComponent::setMidiGuideVisible(int index, bool visible)
{
  MidiGuideController(*this).setMidiGuideVisible(index, visible);
}

void MainComponent::revealMidiGuideInView()
{
  MidiGuideController(*this).revealMidiGuideInView();
}

void MainComponent::revealMidiGuideInView(Project &project)
{
  MidiGuideController(*this).revealMidiGuideInView(project);
}

void MainComponent::syncLiveMidiGuides()
{
  MidiGuideController(*this).syncLiveMidiGuides();
}

void MainComponent::importLegacyMidiGuides()
{
  MidiGuideController(*this).importLegacyMidiGuides();
}

void MainComponent::writeMidiGuideCompatCache()
{
  MidiGuideController(*this).writeMidiGuideCompatCache();
}

void MainComponent::setMidiGuideStore(DocumentMidiGuideStore *store)
{
  MidiGuideController(*this).setMidiGuideStore(store);
}

void MainComponent::midiGuidesChanged()
{
  MidiGuideController(*this).midiGuidesChanged();
}

void MainComponent::refreshMidiGuideUi()
{
  MidiGuideController(*this).refreshMidiGuideUi();
}

void MainComponent::applyMidiGuide()
{
  MidiGuideController(*this).applyMidiGuide();
}

juce::var
MainComponent::applyMidiGuideWithScope(const juce::String &requestedScope)
{
  return MidiGuideController(*this).applyMidiGuideWithScope(requestedScope);
}


void MainComponent::updateHostLoopRange(double startSeconds, double endSeconds,
                                        bool enabled, bool hasRange)
{
  HostTransportController(*this).updateHostLoopRange(startSeconds, endSeconds,
                                                       enabled, hasRange);
}

void MainComponent::applyCachedHostLoopRange()
{
  HostTransportController(*this).applyCachedHostLoopRange();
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
  // Serialization is logically const; the controller only reads the project.
  return ProjectLifecycleController(const_cast<MainComponent &>(*this))
      .serializeProjectJson();
}

bool MainComponent::restoreProjectJson(const juce::String &jsonString)
{
  return ProjectLifecycleController(*this).restoreProjectJson(jsonString);
}

bool MainComponent::restoreProjectSnapshot(const Project &snapshot)
{
  return ProjectLifecycleController(*this).restoreProjectSnapshot(snapshot);
}

void MainComponent::notifyHostStopped()
{
  HostTransportController(*this).notifyHostStopped();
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
  // V6/D-407: the layers drawer exists in every mode; its toolbar toggle is ARA-only.
  toolbar.setLeftPanelAvailable(available);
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
  CommandController(*this).getAllCommands(commands);
}

void MainComponent::getCommandInfo(juce::CommandID commandID,
                                   juce::ApplicationCommandInfo &result)
{
  CommandController(*this).getCommandInfo(commandID, result);
}

bool MainComponent::perform(const ApplicationCommandTarget::InvocationInfo &info)
{
  return CommandController(*this).perform(info);
}

void MainComponent::restoreProjectPresentation()
{
  ProjectLifecycleController(*this).restoreProjectPresentation();
}

