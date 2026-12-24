// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// Settings overlay and inference/device refresh, extracted from
// MainComponent.cpp without changing a setting or a callback.

#include "SettingsOverlayController.h"

#include "../MainComponent.h"
#include "../SettingsOverlay.h"
#include "../GpuDeviceList.h"
#include "../../Domain/NoteNaming.h"
#include "../../Utils/UI/Theme.h"

void SettingsOverlayController::reloadInferenceModels(bool async)
{
  if (!owner.settingsManager || !owner.editorController)
    return;

  owner.editorController->setDeviceConfig(owner.settingsManager->getDevice(),
                                    owner.settingsManager->getGPUDeviceId());
  owner.editorController->reloadInferenceModels(async);
}

void SettingsOverlayController::refreshRenderDeviceOptions()
{
  if (owner.settingsManager == nullptr)
    return;

  const auto executionDevice = owner.settingsManager->getDevice();
  owner.parameterPanel.setRenderDeviceOptions(
      GpuDeviceList::getDeviceNames(executionDevice),
      owner.settingsManager->getGPUDeviceId());
  owner.enginePanel.setDeviceOptions(
      GpuDeviceList::getDeviceNames(executionDevice),
      owner.settingsManager->getGPUDeviceId());
}

void SettingsOverlayController::showSettings()
{
  if (!owner.settingsOverlay)
  {
    // Pass AudioDeviceManager only in standalone mode
    juce::AudioDeviceManager *deviceMgr = nullptr;
    if (!owner.isPluginMode() && owner.editorController &&
        owner.editorController->getAudioEngine())
      deviceMgr = &owner.editorController->getAudioEngine()->getDeviceManager();

    owner.settingsOverlay =
        std::make_unique<SettingsOverlay>(owner.settingsManager.get(), deviceMgr);
    // 0.6.4: editable shortcuts and live General/Engine/Theme callbacks.
    auto *settings = owner.settingsOverlay->getSettingsComponent();
    settings->setCommandManager(owner.commandManager.get());
    settings->onNotationChanged = [&owner = owner](bool solfege)
    {
      NoteNaming::setSolfege(solfege);
      // Ghost labels are cached in the published guide layers: rebuild them.
      owner.refreshMidiGuideUi();
      owner.pianoRoll.repaint();
      owner.pianoRollView.repaint();
      owner.toolbar.repaint();
      owner.variAudioInspector.repaint();
      owner.refreshEditorChrome();
    };
    settings->onPianoKeyAuditionChanged = [&owner = owner](bool enabled)
    {
      if (!enabled)
        owner.finishPianoKeyAudition();
    };
    settings->onReferencePitchChanged = [&owner = owner](int hz)
    {
      if (auto *project = owner.getProject())
      {
        project->setPitchReferenceHz(hz);
        owner.pianoRoll.setPitchReferenceHz(hz);
        owner.parameterPanel.updateGlobalSliders();
        owner.notifyProjectDataChanged();
      }
    };
    settings->onDefaultGridChanged = [&owner = owner](int division)
    {
      if (auto *project = owner.getProject())
      {
        project->setTimelineGridDivision(static_cast<TimelineGridDivision>(division));
        owner.pianoRoll.setTimelineGridDivision(
            static_cast<TimelineGridDivision>(division));
        owner.parameterPanel.updateGlobalSliders();
        owner.refreshEditorChrome();
        owner.notifyProjectDataChanged();
      }
    };
    settings->onPreferredSizeChanged = [&owner = owner]()
    {
      if (owner.settingsOverlay)
        owner.settingsOverlay->resized();
    };
    settings->onThemeChanged = [&owner = owner](int mode, int hue)
    {
      if (owner.settingsManager != nullptr)
        applyUiTheme(mode, hue,
                     owner.settingsManager->getThemeSaturation(),
                     owner.settingsManager->getThemeContrast(),
                     owner.settingsManager->getThemeBrightness());
      else
        applyUiTheme(mode, hue);
      owner.refreshEditorTheme();
    };
    owner.addAndMakeVisible(owner.settingsOverlay.get());
    owner.settingsOverlay->setVisible(false);
    owner.settingsOverlay->onClose = [&owner = owner]()
    {
      if (owner.settingsOverlay)
        owner.settingsOverlay->setVisible(false);
    };

    owner.settingsOverlay->getSettingsComponent()->onSettingsChanged = [&owner = owner]()
    {
      owner.settingsManager->applySettings();
      // 0.4.0 (V2): selection preview is an editor preference; apply it live.
      owner.selectionAuditionEnabled = owner.settingsManager->getSelectionAuditionEnabled();
      if (!owner.selectionAuditionEnabled)
        owner.cancelSelectionAudition();
      owner.reloadInferenceModels(true);
      // Execution provider or device may have changed; both decide what the
      // Rendering card's device row offers.
      owner.refreshRenderDeviceOptions();
    };
    owner.settingsOverlay->getSettingsComponent()->canChangeDevice = [&owner = owner]()
    {
      return !owner.isInferenceBusy();
    };
    owner.settingsOverlay->getSettingsComponent()->onPitchDetectorChanged =
        [&owner = owner](PitchDetectorType type)
    {
      if (owner.editorController)
        owner.editorController->setPitchDetectorType(type);
    };
    owner.settingsOverlay->getSettingsComponent()->onSelectionAuditionChanged =
        [&owner = owner](bool enabled)
    {
      owner.selectionAuditionEnabled = enabled;
      if (!enabled)
        owner.cancelSelectionAudition();
    };
    owner.settingsOverlay->getSettingsComponent()->onShowSegmentsDebugChanged =
        [&owner = owner](bool show)
    {
      if (owner.settingsManager)
      {
        owner.settingsManager->setShowSegmentsDebug(show);
        owner.settingsManager->saveConfig();
      }
      owner.pianoRoll.setShowSegmentsDebug(show);
      owner.pianoRollView.setShowSegmentsDebug(show);
      owner.pianoRollView.refreshOverview();
      owner.pianoRoll.repaint();
    };
    owner.settingsOverlay->getSettingsComponent()->onShowGameValuesDebugChanged =
        [&owner = owner](bool show)
    {
      if (owner.settingsManager)
      {
        owner.settingsManager->setShowGameValuesDebug(show);
        owner.settingsManager->saveConfig();
      }
      owner.pianoRoll.setShowGameValuesDebug(show);
      owner.pianoRoll.repaint();
    };
    owner.settingsOverlay->getSettingsComponent()->onShowNoteFramesDebugChanged =
        [&owner = owner](bool show)
    {
      if (owner.settingsManager)
      {
        owner.settingsManager->setShowNoteFramesDebug(show);
        owner.settingsManager->saveConfig();
      }
      owner.pianoRoll.setShowNoteFramesDebug(show);
      owner.pianoRoll.repaint();
    };
    owner.settingsOverlay->getSettingsComponent()->onShowUvInterpolationDebugChanged =
        [&owner = owner](bool show)
    {
      if (owner.settingsManager)
      {
        owner.settingsManager->setShowUvInterpolationDebug(show);
        owner.settingsManager->saveConfig();
      }
      owner.pianoRoll.setShowUvInterpolationDebug(show);
      owner.pianoRoll.repaint();
    };
    owner.settingsOverlay->getSettingsComponent()->onShowActualF0DebugChanged =
        [&owner = owner](bool show)
    {
      if (owner.settingsManager)
      {
        owner.settingsManager->setShowActualF0Debug(show);
        owner.settingsManager->saveConfig();
      }
      owner.pianoRoll.setShowActualF0Debug(show);
      owner.pianoRoll.repaint();
    };
    owner.settingsOverlay->getSettingsComponent()->onShowCleanedF0DebugChanged =
        [&owner = owner](bool show)
    {
      if (owner.settingsManager)
      {
        owner.settingsManager->setShowCleanedF0Debug(show);
        owner.settingsManager->saveConfig();
      }
      owner.pianoRoll.setShowCleanedF0Debug(show);
      owner.pianoRoll.repaint();
    };
    owner.settingsOverlay->getSettingsComponent()->onShowVocoderF0DebugChanged =
        [&owner = owner](bool show)
    {
      if (owner.settingsManager)
      {
        owner.settingsManager->setShowVocoderF0Debug(show);
        owner.settingsManager->saveConfig();
      }
      owner.pianoRoll.setShowVocoderF0Debug(show);
      owner.pianoRoll.repaint();
    };
  }

  // Re-read persisted preferences when reopening; this also keeps the tab's
  // language/theme controls in sync if another panel changed them.
  if (auto *component = owner.settingsOverlay->getSettingsComponent())
    component->loadSettings();
  owner.settingsOverlay->refreshTheme();
  owner.settingsOverlay->setBounds(owner.getLocalBounds());
  owner.settingsOverlay->setVisible(true);
  owner.settingsOverlay->toFront(true);
  owner.settingsOverlay->grabKeyboardFocus();
}
