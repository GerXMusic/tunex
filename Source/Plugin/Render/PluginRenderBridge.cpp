// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "../PluginProcessor.h"
#include "../AraEnginePolicy.h"
#include "../../Models/Project.h"
#include "../../Models/ProjectSerializer.h"
#include "../../App/Interfaces/IMainView.h"
#include "../ARADocumentController.h"
#include "../PitchNetAudioModification.h"
#include "../../Utils/Diagnostics/AraDiagnostics.h"
#include "../../Audio/Render/RenderMergePolicy.h"
#include "../Ara/AraRegionSpan.h"

#include <cmath>

namespace {
#if JucePlugin_Enable_ARA
bool clearProcessedRegionAudio(PitchNetAudioModification *modification) {
  if (modification == nullptr)
    return false;

  const bool cleared = modification->hasProcessedAudio();
  modification->clearProcessedAudio();
  return cleared;
}

#endif

} // namespace

void PitchNetAudioProcessor::requestPluginProjectRender(
    const Project &projectToRender, PitchNetAudioModification* target) {
  bool renderActiveAraRegion = false;
#if JucePlugin_Enable_ARA
  renderActiveAraRegion =
      target != nullptr || (canvasShowsActiveAraRegion && activeRegionKey.isNotEmpty());
#endif

  if (renderActiveAraRegion) {
    if (!regionCanvasController)
      regionCanvasController = makeRenderController();
  } else if (!araAnalysisController) {
    araAnalysisController = makeRenderController();
  }

  auto *controller = renderActiveAraRegion ? regionCanvasController.get()
                                           : araAnalysisController.get();
  juce::String targetKey;
#if JucePlugin_Enable_ARA
  if (target != nullptr) {
    targetKey = pitchnetModificationKey(*target);
    auto& state = modificationRenders[targetKey];
    if (!state.controller) state.controller = makeRenderController();
    controller = state.controller.get();
  }
#endif
  if (controller == nullptr)
    return;

  // P1b: si este render viene del flush de Play, se marca el backend como
  // ocupado (estado de reposo, D-266). D-285: ya no es una puerta de audio.
  const bool setFlushGate =
      mainComponent != nullptr && mainComponent->isFlushChainActive();
  if (setFlushGate)
    backendFlushActive.store(true, std::memory_order_release);

  // D-285: todo final —bien, mal o descartado— levanta la marca. Antes habia
  // returns que la dejaban puesta para siempre.
  const auto clearFlushGate = [this, setFlushGate]() {
    if (setFlushGate)
      backendFlushActive.store(false, std::memory_order_release);
  };

  auto *backendProject = controller->getProject();
  if (!backendProject)
  {
    controller->setProject(std::make_unique<Project>(projectToRender));
    backendProject = controller->getProject();
  }
  else if (backendProject != &projectToRender)
  {
    *backendProject = projectToRender;
  }

  juce::Component::SafePointer<juce::Component> safeMain(
      mainComponent ? mainComponent->getComponent() : nullptr);

  // 0.5.9 (D-496): huella del modelo que se manda a renderizar. Al volver, si
  // el modelo vivo ya no es éste, el resultado es viejo y no se publica.
  const auto renderModelFingerprint = projectToRender.computeModelFingerprint();

  const auto renderRegionKey = target != nullptr ? targetKey : activeRegionKey;
  const auto renderRegionRevision =
      renderActiveAraRegion ? araRegions[renderRegionKey].revision : 0;
  auto *renderModification = target != nullptr ? target : activeModification;
  const auto renderStartSampleInModification = target != nullptr ? 0 : activeStartSampleInModification;
  const double renderRegionStartSeconds = target != nullptr ? 0.0 : activeRegionStartSeconds;
  const double renderRegionEndSeconds = target != nullptr
      ? projectToRender.getAudioData().waveform.getNumSamples() /
          double(std::max(1, projectToRender.getAudioData().sampleRate))
      : activeRegionEndSeconds;
  auto &pendingRerun =
      target != nullptr ? modificationRenders[targetKey].pending
      : renderActiveAraRegion ? regionCanvasRenderPendingRerun : araRenderPendingRerun;
  // 0.6.3: capture the shared archive revision this request is rendering.
  // Another instance may publish a newer edit before this render finishes.
  const std::uint64_t renderBaseSharedRevision =
      renderModification != nullptr
          ? renderModification->getProjectArchiveRevision() : 0;

  controller->resynthesizeIncrementalAsync(
      *backendProject,
      [safeMain](const juce::String &message) {
        juce::MessageManager::callAsync([safeMain, message]() {
          if (auto *view = dynamic_cast<IMainView *>(safeMain.getComponent())) {
            view->setStatusMessage(message);
            // P1b: el barrido del piano roll avanza tambien en modo plugin,
            // donde la lambda de progreso de MainComponent no llega a crearse.
            safeMain->repaint();
          }
        });
      },
      [this, controller, renderActiveAraRegion, renderRegionKey, renderRegionRevision,
       renderModification, renderStartSampleInModification,
       renderRegionStartSeconds, renderRegionEndSeconds,
       renderModelFingerprint, renderBaseSharedRevision, target, clearFlushGate](bool success) {
        if (renderActiveAraRegion) {
          const auto current = araRegions.find(renderRegionKey);
          if (current == araRegions.end() ||
              current->second.revision != renderRegionRevision) {
            if (target != nullptr) modificationRenders[renderRegionKey].pending.store(false);
            else regionCanvasRenderPendingRerun.store(false);
            // D-285: este final tambien tiene que abrir lo que cerro. Antes
            // volvia sin limpiar `renderPending` ni la marca del backend.
            if (renderModification != nullptr)
              renderModification->renderPending.store(false, std::memory_order_release);
            clearFlushGate();
            return; // The host split/replaced this project's note and audio data.
          }
        }
        auto *renderedProject = controller != nullptr ? controller->getProject()
                                                     : nullptr;

        if (success && renderedProject) {
#if JucePlugin_Enable_ARA
          if (renderActiveAraRegion && renderRegionKey.isNotEmpty()) {
            auto *renderSource = renderModification != nullptr
                                     ? renderModification->getAudioSource()
                                     : nullptr;
            stampSpanInModificationTime(
                *renderedProject, renderStartSampleInModification,
                std::max(0.0,
                         renderRegionEndSeconds - renderRegionStartSeconds),
                renderSource != nullptr ? renderSource->getSampleRate() : 0.0);
            auto &audioData = renderedProject->getAudioData();

            Project *persistentProject = nullptr;
            if (renderRegionKey == activeRegionKey &&
                canvasShowsActiveAraRegion && mainComponent != nullptr)
              persistentProject = mainComponent->getProject();
            if (persistentProject == nullptr)
              persistentProject = araRegions[renderRegionKey].project.get();

            // 0.5.9 (D-496): un render tardío no puede pisar una edición más
            // nueva. Si el modelo vivo cambió desde la petición, se descarta
            // entero; la edición nueva ya tiene su propio render encolado.
            // 0.6.3: the shared modification archive is the authority across
            // processor instances: a render requested before another instance
            // published a newer edit must not overwrite that archive or audio.
            const bool sharedArchiveChanged =
                renderModification != nullptr &&
                renderModification->getProjectArchiveRevision() !=
                    renderBaseSharedRevision;
            const bool renderIsCurrent =
                !sharedArchiveChanged &&
                (persistentProject == nullptr ||
                 renderedStateIsCurrent(
                     persistentProject->computeModelFingerprint(),
                     renderModelFingerprint));
            if (persistentProject != nullptr) {
              if (renderIsCurrent)
                mergeRenderedState(*persistentProject, *renderedProject);
            } else if (renderIsCurrent) {
              araRegions[renderRegionKey].project =
                  std::make_unique<Project>(*renderedProject);
              araRegions[renderRegionKey].modification = renderModification;
            }
            if (renderIsCurrent && renderRegionKey == activeRegionKey)
              publishPersistentProjectSnapshot(*renderedProject);

            if (renderIsCurrent && renderModification != nullptr) {
              juce::MemoryBlock projectArchive;
              if (serializeAraRegionProject(renderRegionKey, projectArchive))
                publishAraRegionArchive(renderModification, renderRegionKey,
                                        projectArchive.getData(),
                                        projectArchive.getSize());
            }

            if (renderIsCurrent && renderModification != nullptr &&
                projectHasRegionEdits(*renderedProject) &&
                audioData.waveform.getNumSamples() > 0) {
              const double processedRate =
                  audioData.sampleRate > 0
                      ? static_cast<double>(audioData.sampleRate)
                      : hostSampleRate;
              // The project is stored in modification time and spans the
              // whole modification, so publish it whole. Each region maps its
              // own span out of it via getStartInAudioModificationSamples().
              //
              // D-239: publish exactly the buffer the renderer wrote. The old
              // path recomputed "changed" ranges from the pre-render dirty
              // flags and copied the previous publication over everything
              // outside them, sample by sample and without a crossfade. The
              // synthesizer commits whole engine blocks now, so that copy both
              // discarded the block's outer audio and created a hard splice
              // inside a sounding note. The whole buffer is authoritative.
              // El buffer publicado es la vista (con bypass, el original); la
              // persistencia es la waveform procesada del archivo del proyecto
              // (D-494). Aquí se publica lo que el host debe sonar ahora.
              juce::AudioBuffer<float> processedSlice;
              processedSlice = renderedProject->buildPublishAudio();
              ARA_DIAG("publish[render] mod=" + ARA_DIAG_PTR(renderModification) +
                       " key=" + renderRegionKey + " samples=" +
                       juce::String(processedSlice.getNumSamples()) +
                       " rate=" + juce::String(processedRate, 1) + " offset=0" +
                       " fp=" + juce::String(araDiagFingerprint(processedSlice), 6));
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
              araNotePublish(diagInstanceId);
#endif
              renderModification->setProcessedAudio(
                  processedSlice, processedRate,
                  /*startSampleInModification*/ 0);
              // 0.5.9 (D-497): lo publicado corresponde al modelo que se
              // acaba de renderizar; el renderer offline puede servirlo.
              renderModification->setLiveModelRevision(
                  static_cast<juce::uint64>(renderModelFingerprint));
              renderModification->setPublishedModelRevision(
                  static_cast<juce::uint64>(renderModelFingerprint));
              renderModification->notifyContentChanged(
                  juce::ARAContentUpdateScopes::samplesAreAffected(), true);
              for (auto *region : renderModification->getPlaybackRegions())
                if (region != nullptr)
                  region->notifyContentChanged(
                      juce::ARAContentUpdateScopes::samplesAreAffected(), true);
            } else if (renderIsCurrent && renderModification != nullptr) {
              // Sin ediciones la fuente es el audio vigente.
              renderModification->setLiveModelRevision(
                  static_cast<juce::uint64>(renderModelFingerprint));
              renderModification->setPublishedModelRevision(
                  static_cast<juce::uint64>(renderModelFingerprint));
            }
            if (renderIsCurrent && renderModification != nullptr &&
                !projectHasRegionEdits(*renderedProject)) {
              ARA_DIAG("clear[render] mod=" +
                       ARA_DIAG_PTR(renderModification) + " key=" +
                       renderRegionKey);
              if (clearProcessedRegionAudio(renderModification)) {
                renderModification->notifyContentChanged(
                    juce::ARAContentUpdateScopes::samplesAreAffected(), true);
                for (auto *region : renderModification->getPlaybackRegions())
                  if (region != nullptr)
                    region->notifyContentChanged(
                        juce::ARAContentUpdateScopes::samplesAreAffected(), true);
              }
            }
          } else
#endif
          {
            renderedProject->getAudioData().timelineOffsetSeconds =
                araAnalysisTimelineOffsetSeconds;
            araAnalysisProjectSnapshot =
                std::make_unique<Project>(*renderedProject);
            invalidateAraAnalysisProjectJson();
            araAnalysisReady = true;
            publishPersistentProjectSnapshot(*renderedProject);
          }
        }

        // P1b: el render termino (bien o mal): se levanta el estado pendiente.
        // D-285: tambien en el camino `target != nullptr`, que antes volvia sin
        // resetear la marca del backend.
        if (renderModification != nullptr)
          renderModification->renderPending.store(false, std::memory_order_release);
        if (target != nullptr) {
          if (auto it = araRegions.find(renderRegionKey); it != araRegions.end())
            ++it->second.revision;
          clearFlushGate();
          return;
        }
        juce::Component::SafePointer<juce::Component> renderSafeMain(
            mainComponent ? mainComponent->getComponent() : nullptr);
        juce::MessageManager::callAsync(
            [this, renderSafeMain, success, renderActiveAraRegion,
             renderRegionStartSeconds, clearFlushGate]() {
              clearFlushGate();
              if (auto *view =
                      dynamic_cast<IMainView *>(renderSafeMain.getComponent())) {
                if (success) {
                  // updateHostAudioTimelineOffset() REPADS the project's
                  // buffers to relocate content. ARA projects are stored in
                  // modification time and must never be padded: passing the
                  // region's timeline start here re-padded on every render,
                  // and since the stamp resets the field to zero in between,
                  // the waveform grew by the region position each cycle.
                  view->updateHostAudioTimelineOffset(
                      renderActiveAraRegion ? 0.0
                                            : araAnalysisTimelineOffsetSeconds);
                  view->bindRealtimeProcessor(realtimeProcessor);
                }
                view->finishBackendRender(success);
                view->setStatusMessage({});
              } else if (success && !renderActiveAraRegion &&
                         araAnalysisProjectSnapshot) {
                // The render finished after its editor closed. Refresh once on
                // the message thread; bindRealtimeProcessorHeadless() will
                // no-op if a replacement editor has since attached.
                bindRealtimeProcessorHeadless();
              }
            });
      },
      pendingRerun, true);
}

void PitchNetAudioProcessor::applyDocumentSynthesisEngine(
    const Project &project) {
  if (const auto engine = project.getSynthesisEngine())
    renderEngine->value.store(*engine);
}

void PitchNetAudioProcessor::applySharedDocumentEngine(Project &project) {
#if JucePlugin_Enable_ARA
  if (activeModification != nullptr)
    if (const auto chosen = pitchnet::chooseSharedEngine(
            activeModification->getDocumentSynthesisEngine(),
            project.getSynthesisEngine()))
      project.setSynthesisEngine(*chosen);
#else
  juce::ignoreUnused(project);
#endif
}

void PitchNetAudioProcessor::updateProjectStateFromEditor(
    const Project &project) {
  applyDocumentSynthesisEngine(project);
#if JucePlugin_Enable_ARA
  // P1b: una edicion con bloques sucios deja la region pendiente de render; el
  // pestillo del playback renderer la silencia en el siguiente Play.
  if (activeModification != nullptr &&
      (project.hasDirtyNotes() || project.hasF0DirtyRange()))
    activeModification->renderPending.store(true, std::memory_order_release);
#endif
#if JucePlugin_Enable_ARA
  // D-179: publish the engine to the shared modification so another window
  // switching to this region sees it even if its cached Project is older.
  if (activeModification != nullptr)
    if (auto engine = project.getSynthesisEngine())
      activeModification->setDocumentSynthesisEngine(engine);
#endif
  ++araCanvasEditSerial;
  std::unique_ptr<Project> araRegionScopedProject;
#if JucePlugin_Enable_ARA
  if (canvasShowsActiveAraRegion && activeRegionKey.isNotEmpty()) {
    araRegionScopedProject = std::make_unique<Project>(project);
    stampActiveRegionSpan(*araRegionScopedProject);

    if (mainComponent != nullptr) {
      if (auto *uiProject = mainComponent->getProject()) {
        stampActiveRegionSpan(*uiProject);
        if (auto *component = mainComponent->getComponent())
          component->repaint();
      }
    }
  }
#endif

  const Project &stateProject =
      araRegionScopedProject != nullptr ? *araRegionScopedProject : project;

  araAnalysisProjectSnapshot = std::make_unique<Project>(stateProject);
  // Only a canvas project scoped to the active region can stand in for that
  // region's archive; a document/composite snapshot must not (D-166).
  araAnalysisSnapshotRegionKey =
      araRegionScopedProject != nullptr ? activeRegionKey : juce::String();
  invalidateAraAnalysisProjectJson();
  araAnalysisReady =
      stateProject.getAudioData().waveform.getNumSamples() > 0 &&
      !stateProject.getAudioData().f0.empty();
  cachedPitchOffset = stateProject.getGlobalPitchOffset();
  cachedFormantShift = stateProject.getFormantShift();
  publishPersistentProjectSnapshot(stateProject);

#if JucePlugin_Enable_ARA
  // Publish per-region state only when the canvas actually holds the ACTIVE
  // REGION's own project. This callback also fires when the composite/document
  // analysis lands in the canvas; caching or publishing that project under the
  // region's key stored the whole-timeline waveform as the region's processed
  // audio, so the renderer played the composite's leading silence at the
  // region position (the old realtime-processor safety net masked this).
  if (canvasShowsActiveAraRegion && activeRegionKey.isNotEmpty() &&
      !activeAraProjectIsStaleForSharedArchive()) {
    if (activeModification != nullptr) {
      juce::MemoryBlock projectArchive;
      if (serializeAraRegionProject(activeRegionKey, projectArchive))
        publishAraRegionArchive(activeModification, activeRegionKey,
                                projectArchive.getData(),
                                projectArchive.getSize());
    }

    // Resynth-on-edit: republish the active region's freshly synthesised
    // waveform onto its modification so per-region data (headless playback,
    // persistence, timeline clips) reflects the edit instead of the
    // analysis-time audio. Only for regions that were actually CHANGED —
    // an unedited region stores nothing and keeps playing its original source.
    if (activeModification != nullptr && projectHasRegionEdits(stateProject)) {
      // El buffer publicado es la vista (con bypass, el original). La
      // persistencia del render procesado vive en el archivo del proyecto.
      const auto modelFingerprint =
          static_cast<juce::uint64>(stateProject.computeModelFingerprint());
      activeModification->setLiveModelRevision(modelFingerprint);
      const auto published = stateProject.buildPublishAudio();
      const auto &processed = published;
      const double processedRate =
          stateProject.getAudioData().sampleRate > 0
              ? static_cast<double>(stateProject.getAudioData().sampleRate)
              : hostSampleRate;
      if (processed.getNumSamples() > 0) {
        // Modification-scoped project: publish it whole at offset zero.
        ARA_DIAG("publish[edit] mod=" + ARA_DIAG_PTR(activeModification) +
                 " key=" + activeRegionKey + " samples=" +
                 juce::String(processed.getNumSamples()) + " rate=" +
                 juce::String(processedRate, 1) + " offset=0" +
                 " fp=" + juce::String(araDiagFingerprint(processed), 6));
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
        araNotePublish(diagInstanceId);
#endif
        activeModification->setProcessedAudio(processed, processedRate,
                                              /*startSampleInModification*/ 0);
        // 0.5.9 (D-497): publicar la vista no cambia el modelo; el audio
        // servible en offline es el de este modelo.
        activeModification->setPublishedModelRevision(modelFingerprint);

        // Tell the host the rendered samples changed (ARAPluginDemo pattern).
        // ARA hosts prefetch/pre-render playback-renderer output ahead of the
        // playhead; without this notification they keep playing the stale
        // pre-edit render, so edits seemed to "not take effect" until the
        // host happened to re-render on its own.
        activeModification->notifyContentChanged(
            juce::ARAContentUpdateScopes::samplesAreAffected(), true);
        for (auto *region : activeModification->getPlaybackRegions())
          if (region != nullptr)
            region->notifyContentChanged(
                juce::ARAContentUpdateScopes::samplesAreAffected(), true);
      }
    } else if (activeModification != nullptr) {
      ARA_DIAG("clear[edit] mod=" + ARA_DIAG_PTR(activeModification) +
               " key=" + activeRegionKey + " reason=noRegionEdits");
      // Sin ediciones la fuente es el audio vigente para cualquier modelo.
      const auto modelFingerprint =
          static_cast<juce::uint64>(stateProject.computeModelFingerprint());
      activeModification->setLiveModelRevision(modelFingerprint);
      activeModification->setPublishedModelRevision(modelFingerprint);
      if (clearProcessedRegionAudio(activeModification)) {
        activeModification->notifyContentChanged(
            juce::ARAContentUpdateScopes::samplesAreAffected(), true);
        for (auto *region : activeModification->getPlaybackRegions())
          if (region != nullptr)
            region->notifyContentChanged(
                juce::ARAContentUpdateScopes::samplesAreAffected(), true);
      }
    }
  }
#endif
}

#if JucePlugin_Enable_ARA
bool PitchNetAudioProcessor::projectHasRegionEdits(const Project &project) {
  return project.hasRegionEdits();
}
#endif

void PitchNetAudioProcessor::attachMacroParameters(Project &project) {
  if (!macroParameters->projectKeyInitialized && project.getMacroParameters()->projectKeyInitialized) {
    macroParameters->projectKeyRoot = project.getProjectKeyRoot();
    macroParameters->projectKeyMode = project.getProjectKeyMode();
    macroParameters->projectKeyInitialized = true;
  }
  project.setMacroParameters(macroParameters);
}

void PitchNetAudioProcessor::adoptMacroParameters(Project &project) {
  if (const auto restored = project.getMacroParameters())
    *macroParameters = *restored;
  project.setMacroParameters(macroParameters);
}
