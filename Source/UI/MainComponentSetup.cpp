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

// U3 (D-397): first range of the former constructor body, verbatim:
// ONNX availability, core components, inference models and the audio device.
void MainComponent::constructSetupInferenceAndAudio() {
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
  // 0.4.0 (V2): the selection preview is silenced when the transport or
  // another audition takes the output. A replacement is already handled by
  // the controller (it stops the previous pass before claiming).
  auditionOutput.setOnTakenOver(AuditionOutput::Source::NoteSelection,
                                [safeThis](bool)
                                {
                                  if (safeThis)
                                    safeThis->cancelSelectionAudition();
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
}
