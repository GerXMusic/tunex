// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// Save, analyze and restore, extracted from MainComponent.cpp without changing
// the JSON format, the flush-before-save rule or undo.

#include "ProjectLifecycleController.h"

#include "../MainComponent.h"
#include "../Components/StyledMessageBox.h"
#include "../../Models/ProjectSerializer.h"
#include "../../Utils/Core/Localization.h"
#include "../../Utils/Core/SHA256Utils.h"
#include "../../Utils/UI/WindowSizing.h"
#include "../../Domain/PitchCurveProcessor.h"

void ProjectLifecycleController::saveProject(bool saveAs)
{
  if (!juce::MessageManager::getInstance()->isThisTheMessageThread())
  {
    juce::Component::SafePointer<MainComponent> safeThis(&owner);
    juce::MessageManager::callAsync([safeThis, saveAs]()
                                    {
      if (safeThis != nullptr)
        safeThis->saveProject(saveAs); });
    return;
  }

  auto *project = owner.getProject();
  if (!project)
    return;

  // P1b fase 4: no se persiste ningun bloque sucio. El flush corre antes de
  // escribir el fichero; si sigue en vuelo, el guardado se reanuda cuando la
  // cadena de flush termina (resynthesizeIncremental -> resumeSaveAfterFlush).
  // V7 (D-407): esa peticion es del pipeline del render; su estado vive en
  // RenderUiController.
  auto &render = owner.getRenderUiController().state();
  if (!render.resumeSaveAfterFlush &&
      (project->hasDirtyNotes() || project->hasF0DirtyRange()))
  {
    render.resumeSaveAfterFlush = true;
    render.saveAsAfterFlush = saveAs;
    render.render.deferredRenderPending = true;
    render.playAfterFlush = false;
    owner.toolbar.showProgress(TR("progress.synthesizing"));
    owner.toolbar.setProgress(-1.0f);
    owner.flushDirtyBlocks();
    if (render.render.flushChainActive)
      return; // the save resumes when the last block is clean
    render.resumeSaveAfterFlush = false;
  }

  project->uiWidth = owner.getWidth();
  project->uiHeight = owner.getHeight();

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
    if (owner.fileChooser != nullptr)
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
                              true, false, &owner);
    if (!chooser.browseForFileToSave(true))
      return;

    auto file = chooser.getResult();
    if (file == juce::File{})
      return;

    if (file.getFileExtension().isEmpty())
      file = file.withFileExtension("pitchnet");

    owner.toolbar.showProgress(TR("progress.saving"));
    owner.toolbar.setProgress(-1.0f);

    ensureAudioSha();
    const bool ok = ProjectSerializer::saveToFile(*project, file);
    if (ok)
      project->setProjectFilePath(file);

    owner.toolbar.hideProgress();
    return;
#else
    owner.fileChooser = std::make_unique<juce::FileChooser>(
        TR("dialog.save_project"), target, "*.pitchnet");

    auto chooserFlags = juce::FileBrowserComponent::saveMode |
                        juce::FileBrowserComponent::canSelectFiles |
                        juce::FileBrowserComponent::warnAboutOverwriting;

    juce::Component::SafePointer<MainComponent> safeThis(&owner);
    owner.fileChooser->launchAsync(chooserFlags, [safeThis](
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

  owner.toolbar.showProgress(TR("progress.saving"));
  owner.toolbar.setProgress(-1.0f);

  ensureAudioSha();
  const bool ok = ProjectSerializer::saveToFile(*project, target);
  juce::ignoreUnused(ok);

  owner.toolbar.hideProgress();
}

void ProjectLifecycleController::analyzeAudio()
{
  auto *project = owner.getProject();
  if (!project || !owner.editorController)
    return;

  juce::Component::SafePointer<MainComponent> safeThis(&owner);
  owner.editorController->analyzeAudioAsync(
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

void ProjectLifecycleController::analyzeAudio(
    Project &targetProject,
    const std::function<void(double, const juce::String &)> &onProgress,
    std::function<void()> onComplete)
{
  if (owner.editorController)
  {
    owner.editorController->analyzeAudio(targetProject, onProgress, onComplete);
  }
}

juce::String ProjectLifecycleController::serializeProjectJson() const
{
  if (auto *project = owner.getProject())
  {
    auto json = ProjectSerializer::toJson(*project);
    return juce::JSON::toString(json, false);
  }
  return {};
}

bool ProjectLifecycleController::restoreProjectJson(const juce::String &jsonString)
{
  if (jsonString.isEmpty())
    return false;
  if (auto *project = owner.getProject())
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
          ++owner.curveRepairAttempts;
          LOG("P1b: proyecto abierto con la base desfasada de las notas (" +
              juce::String(desync, 3) + " st); reconstruyo la base desde las notas");
          PitchCurveProcessor::rebuildBaseFromNotes(*project);
          project->markEditedNotesDirty();
          // D-247/D-287: marcar sucio sin pedir el render deja el audio viejo
          // sonando con el modelo ya cambiado.
          owner.markRenderDirty();
        }
      }
      owner.applyProjectSynthesisEngine();
      owner.pianoRoll.setProject(project);
      owner.pianoRollView.setProject(project);
      owner.restoreProjectPresentation();
      owner.parameterPanel.setProject(project);
      owner.toolbar.setTotalTime(project->getAudioData().getDuration());
      owner.toolbar.setTransportEnabled(true);
      owner.toolbar.setLoopEnabled(project->getLoopRange().enabled);
      owner.applyCachedHostLoopRange();
      if (owner.hasAnalyzedProject())
        owner.fitAnalyzedPitchRangeToView(*project);
      owner.repaint();
      owner.notifyProjectDataChanged();
      return true;
    }
  }
  return false;
}

bool ProjectLifecycleController::restoreProjectSnapshot(const Project &snapshot)
{
  owner.liveRecordingActive = false;
  if (auto *project = owner.getProject())
  {
    const auto macroParameters =
        owner.isPluginMode() ? project->getMacroParameters() : nullptr;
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
        ++owner.curveRepairAttempts;
        LOG("P1b: archivo restaurado con la base desfasada de las notas (" +
            juce::String(desync, 3) + " st); reconstruyo la base desde las notas");
        PitchCurveProcessor::rebuildBaseFromNotes(*project);
        project->markEditedNotesDirty();
        // D-247/D-287: marcar sucio sin pedir el render deja el audio viejo
        // sonando con el modelo ya cambiado.
        owner.markRenderDirty();
      }
    }
    owner.applyProjectSynthesisEngine();
    owner.pianoRoll.setProject(project);
    owner.pianoRollView.setProject(project);
    owner.restoreProjectPresentation();
    owner.parameterPanel.setProject(project);
    owner.toolbar.setTotalTime(project->getAudioData().getDuration());
    owner.toolbar.setTransportEnabled(true);
    owner.toolbar.setLoopEnabled(project->getLoopRange().enabled);
    owner.applyCachedHostLoopRange();
    if (owner.hasAnalyzedProject())
      owner.fitAnalyzedPitchRangeToView(*project);
    owner.repaint();
    owner.notifyProjectDataChanged();
    return true;
  }
  return false;
}

void ProjectLifecycleController::restoreProjectPresentation()
{
  auto *project = owner.getProject();
  if (project == nullptr)
    return;
  const int width = project->uiWidth;
  const int height = project->uiHeight;
  // N12 (D-354): the overview is view state and it has ONE owner: the settings
  // manager, which the toggle also writes (see onOverviewVisibilityChanged).
  // Loading an explicit project may still seed it from the JSON field, which
  // stays for compatibility (FORMAT_VERSION 5); changing item never does.
  if (project->thumbnailVisible != owner.settingsManager->getOverviewVisible())
  {
    owner.settingsManager->setOverviewVisible(project->thumbnailVisible);
    owner.pianoRollView.setOverviewVisible(project->thumbnailVisible);
  }
  if (width <= 0 || height <= 0)
    return;
  auto size = juce::Point<int>(width, height);
  if (auto *display = WindowSizing::getDisplayForComponent(&owner))
    size = WindowSizing::getClampedSize(width, height, *display,
                                       WindowSizing::Constraints());
  if (auto *editor = owner.findParentComponentOfClass<juce::AudioProcessorEditor>())
    editor->setSize(size.x, size.y);
  else if (auto *window = owner.findParentComponentOfClass<juce::DocumentWindow>())
    window->setContentComponentSize(size.x, size.y);
  else
    owner.setSize(size.x, size.y);
}
