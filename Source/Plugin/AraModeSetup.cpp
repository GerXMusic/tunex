// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#include "PluginEditor.h"
#include "HostCompatibility.h"
#include "../Models/Project.h"
#include "../Models/DocumentNoteIndex.h"
#include "../Models/DocumentNoteSelection.h"
#include "../Utils/Core/AppLogger.h"
#include "../Utils/Core/Constants.h"
#include "../Undo/ContextUndoAction.h"
#include "../Undo/PitchUndoManager.h"

#include <algorithm>
#include <cmath>

#if JucePlugin_Enable_ARA
#include "ARADocumentController.h"
#include "ARATempoMapReader.h"
#include "AraSelectionPolicy.h"
#include "AraSourceIdentity.h"
#include "PitchNetAudioModification.h"
#include "SingleWindowPolicy.h"
#include "../Models/TrackIdentity.h"
#include "../UI/CursorFollowPolicy.h"
#endif

#if JUCE_WINDOWS
#include <windows.h>
#endif

#if JucePlugin_Enable_ARA
juce::String PitchNetAudioProcessorEditor::guideOwnerTrackKey(
    juce::ARADocument* document, juce::ARARegionSequence* sequence)
{
  if (document == nullptr || sequence == nullptr)
    return {};
#if JUCE_WINDOWS
  if (auto* controller = audioProcessor.getDocumentController()) {
    auto* model = juce::ARADocumentControllerSpecialisation::
        getSpecialisedDocumentController<PitchNetDocumentController>(controller);
    if (const auto verified = model->reaperGuideKeyForSequence(sequence); verified.isNotEmpty())
      return verified;
  }
#endif
  const auto& sequences = document->getRegionSequences<juce::ARARegionSequence>();
  const auto position = std::find(sequences.begin(), sequences.end(), sequence);
  const auto index = position == sequences.end() ? 0 : static_cast<int>(position - sequences.begin());
  return trackKeyForTrack(juce::String(sequence->getName()), index);
}
#endif

// U3 (D-397): setupARAMode() moved verbatim out of PluginEditor.cpp. It is the
// ARA branch of the constructor: bind the editor to the document controller,
// listen for host selection changes and activate the initial region/track.
void PitchNetAudioProcessorEditor::setupARAMode() {
#if JucePlugin_Enable_ARA
  auto *editorView = getARAEditorView();
  if (!editorView) {
    setupNonARAMode();
    return;
  }

  auto *docController = editorView->getDocumentController();
  if (!docController) {
    setupNonARAMode();
    return;
  }

  auto *pitchDocController = juce::ARADocumentControllerSpecialisation::
      getSpecialisedDocumentController<PitchNetDocumentController>(
          docController);

  if (!pitchDocController) {
    setupNonARAMode();
    return;
  }

  mainView->setRecordControlVisible(false);
  mainView->setOnRecordArmChanged(nullptr);
  // D-180-R3: before this editor binds/activates a project, ask the view to
  // reveal the host edit cursor on the first bound paint.
  {
    double openCursorSeconds = 0.0;
    bool hasOpenCursor = false;
    if (auto *playHead = audioProcessor.getPlayHead()) {
      if (auto pos = playHead->getPosition()) {
        if (auto time = pos->getTimeInSeconds()) {
          openCursorSeconds = *time;
          hasOpenCursor = true;
        }
      }
    }
    if (!hasOpenCursor) {
      const auto transport =
          audioProcessor.getTransportController().getCurrentState();
      if (transport.position.hasTimeInSeconds) {
        openCursorSeconds = transport.position.timeInSeconds;
        hasOpenCursor = true;
      }
    }
    mainView->noteAraEditorOpened(hasOpenCursor ? openCursorSeconds : 0.0);
  }
  // ARA gives us a host link: transport controls and cycle editing are live.
  mainView->setHostTransportControlAvailable(true);

  // Listen for host selection changes to switch the canvas to the clicked
  // region (per-region Projects).
  editorView->addListener(this);

#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  ARA_DIAG("setupARAMode instance=" +
           juce::String(audioProcessor.getDiagInstanceId()) +
           " editor=" + ARA_DIAG_PTR(this) +
           " editorView=" + ARA_DIAG_PTR(editorView));
#endif

  auto safeEditorForHistory = juce::Component::SafePointer<PitchNetAudioProcessorEditor>(this);
  audioProcessor.onAraUndoManagerRequested = [safeEditorForHistory](const juce::String& key) -> PitchUndoManager* {
    if (!safeEditorForHistory) return nullptr;
    auto* editor = safeEditorForHistory.getComponent();
    for (auto* region : editor->collectAraPlaybackRegions()) {
      if (pitchnetRegionKey(*region) != key ||
          pitchnetRegionSelector(*region) != editor->audioProcessor.getActiveAraRegionSelector()) continue;
      auto* sequence = region->getRegionSequence();
      if (!sequence) return nullptr;
      auto* manager = editor->audioProcessor.getTrackUndoManager(araTrackKey(sequence));
      const juce::String regionName(region->getName());
      const juce::String label = regionName.isNotEmpty() ? regionName : "Clip";
      const auto trackKey = araTrackKey(sequence);
      manager->decorateAction = [safeEditorForHistory, key, label, trackKey](std::unique_ptr<UndoableAction> action) {
        if (action->ownsProjectContext()) return action;
        auto* editor = safeEditorForHistory.getComponent();
        if (!editor) return std::unique_ptr<UndoableAction>{};
        Project* expected = editor->mainView->getProject();
        auto prepare = [safeEditorForHistory, key, expected, trackKey] {
          if (!safeEditorForHistory) return false;
          auto* editor = safeEditorForHistory.getComponent();
          for (auto* live : editor->collectAraPlaybackRegions()) {
            if (pitchnetRegionKey(*live) != key || araTrackKey(live->getRegionSequence()) != trackKey) continue;
            std::uint64_t revision = 0; bool canvas = false;
            if (editor->audioProcessor.getAraProjectForPreview(
                live->getAudioModification<PitchNetAudioModification>(), revision, canvas) != expected)
              return false;
            editor->activateAraRegion(live, false);
            return true;
          }
          return false;
        };
        return std::unique_ptr<UndoableAction>(new ContextUndoAction(
            std::move(action), key, label, std::move(prepare)));
      };
      return manager;
    }
    return nullptr;
  };

  mainView->setTrackPitchMacroTargets([this, pitchDocController] {
    std::vector<TrackPitchMacroTarget> targets;
    const auto regions = collectAraPlaybackRegions();
    juce::ARARegionSequence* sequence = nullptr;
    for (auto* region : regions)
      if (pitchnetRegionSelector(*region) == audioProcessor.getActiveAraRegionSelector())
        sequence = region->getRegionSequence();
    if (!sequence) return targets;
    std::map<juce::String, size_t> indices;
    for (auto* region : regions) {
      if (region->getRegionSequence() != sequence) continue;
      auto* modification = region->getAudioModification<PitchNetAudioModification>();
      if (!modification) continue;
      const auto key = pitchnetModificationKey(*modification);
      std::uint64_t revision = 0;
      bool fromCanvas = false;
      auto* project = const_cast<Project*>(audioProcessor.getAraProjectForPreview(
          modification, revision, fromCanvas));
      if (project && audioProcessor.araRegionProjectNeedsSourceHydration(key)) {
        pitchDocController->requestRegionCanvasAnalysis(region);
        project = const_cast<Project*>(audioProcessor.getAraProjectForPreview(
            modification, revision, fromCanvas));
      }
      if (!project || audioProcessor.araRegionProjectNeedsSourceHydration(key)) {
        mainView->setStatusMessage("Wait for all regions in this track to finish analysis.");
        return std::vector<TrackPitchMacroTarget>{};
      }
      auto found = indices.find(key);
      if (found == indices.end()) {
        const size_t index = targets.size();
        indices.emplace(key, index);
        TrackPitchMacroTarget target;
        target.project = project;
        // Resolve the current project by key rather than retaining a host object
        // in undo history. A split/replacement invalidates this action safely.
        auto safeEditor = juce::Component::SafePointer<PitchNetAudioProcessorEditor>(this);
        target.isValid = [safeEditor, key, project] {
          if (!safeEditor) return false;
          auto* editor = safeEditor.getComponent();
          for (auto* live : editor->collectAraPlaybackRegions())
            if (pitchnetRegionKey(*live) == key) {
              std::uint64_t rev = 0; bool canvas = false;
              return editor->audioProcessor.getAraProjectForPreview(
                  live->getAudioModification<PitchNetAudioModification>(), rev, canvas) == project;
            }
          return false;
        };
        target.onChanged = [safeEditor, key, project](bool render) {
          if (!safeEditor) return;
          auto* editor = safeEditor.getComponent();
          for (auto* live : editor->collectAraPlaybackRegions())
            if (pitchnetRegionKey(*live) == key) {
              auto* mod = live->getAudioModification<PitchNetAudioModification>();
              if (render) {
                juce::MemoryBlock archive;
                if (editor->audioProcessor.serializeAraRegionProject(key, archive))
                  editor->audioProcessor.publishAraRegionArchive(
                      mod, key, archive.getData(), archive.getSize());
                editor->audioProcessor.requestPluginProjectRender(*project, mod);
              }
              editor->regionPreviewCache.clear();
              editor->lastPublishedPreviewSignature.clear();
              editor->refreshAraRegionList();
              return;
            }
        };
        target.onCommit = [safeEditor, key] {
          if (!safeEditor) return;
          auto* editor = safeEditor.getComponent();
          for (auto* live : editor->collectAraPlaybackRegions())
            if (pitchnetRegionKey(*live) == key) {
              juce::MemoryBlock archive;
              if (editor->audioProcessor.serializeAraRegionProject(key, archive))
                editor->audioProcessor.publishAraRegionArchive(
                    live->getAudioModification<PitchNetAudioModification>(), key,
                    archive.getData(), archive.getSize());
              return;
            }
        };
        targets.push_back(std::move(target));
        found = indices.find(key);
      }
      const auto* source = modification->getAudioSource();
      const double rate = source ? source->getSampleRate() : 0.0;
      if (rate > 0.0) {
        const double framesPerSample = project->getAudioData().sampleRate / (rate * HOP_SIZE);
        const int first = static_cast<int>(std::floor(
            region->getStartInAudioModificationSamples() * framesPerSample));
        const int last = static_cast<int>(std::ceil(
            region->getEndInAudioModificationSamples() * framesPerSample));
        targets[found->second].frames.emplace_back(first, last);
      }
    }
    return targets;
  });

  // Clicking inside an inactive region on the canvas makes it active in place.
  mainView->setOnRegionActivationRequested(
      [this](const juce::String &regionKey) {
        activateAraRegionByKey(regionKey, false);
      });
  // Clicking an inactive track in the left side panel switches to it.
  mainView->setOnTrackSelected([this](const juce::String &trackKey) {
    activateAraTrackByKey(trackKey);
  });
  // Pinning a track draws its notes on the canvas (Track mode).
  mainView->setOnTrackPinChanged([this](const juce::String &trackKey,
                                        bool pinned) {
    if (pinned)
      pinnedTrackKeys.insert(trackKey);
    else
      pinnedTrackKeys.erase(trackKey);
    lastPublishedTrackSignature.clear();
    lastPublishedPreviewSignature.clear();
    refreshAraRegionList();
  });
  // Pinned notes are outlined in the track colour, which this switch changes.
  mainView->setOnTrackColourModeChanged([this] {
    lastPublishedPreviewSignature.clear();
    refreshAraRegionList();
  });
  // Clip / Track toggle. Track mode needs the other regions' previews; Clip
  // mode drops them. Republish right away rather than on the next poll.
  mainView->setOnTrackViewModeChanged([this](bool) {
    lastPublishedPreviewSignature.clear();
    lastPublishedRegionSignature.clear();
    refreshAraRegionList();
  });
  mainView->setTrackViewModeAvailable(true);

  // Connect ARA controller to UI
  pitchDocController->setMainComponent(mainView.get());
  // Bind via the processor so the realtime-processor link outlives the editor:
  // ARA playback/bounce must keep working after the UI is closed.
  audioProcessor.setAraDocumentController(pitchDocController);
  pitchDocController->setEditorProcessor(&audioProcessor);
  audioProcessor.bindAraUndoManager(nullptr);
  // Persistence callbacks are owned by the processor (set in didBindToARA) so
  // that saved-project restore works with the UI closed; the editor must not
  // install editor-capturing callbacks that would dangle on close.
  mainView->setOnRequestBackendRender([this](const Project &project) {
    audioProcessor.requestPluginProjectRender(project);
  });
  mainView->setOnRequestBackendPreview(
      [pitchDocController](const Project &project, int startFrame,
                           int endFrame) {
        const auto &audioData = project.getAudioData();
        const double sampleRate =
            audioData.sampleRate > 0 ? static_cast<double>(audioData.sampleRate)
                                     : static_cast<double>(SAMPLE_RATE);
        pitchDocController->startPreviewRange(
            static_cast<double>(startFrame) * HOP_SIZE / sampleRate,
            static_cast<double>(endFrame) * HOP_SIZE / sampleRate);
      });
  mainView->setOnStopBackendPreview(
      [pitchDocController]() { pitchDocController->stopPreview(); });
  mainView->setOnRequestDragAudition(
      [pitchDocController](const juce::AudioBuffer<float> &buffer,
                           double sampleRate, bool wholeSegment, int source) {
        pitchDocController->startPreviewAudio(
            buffer, sampleRate, wholeSegment,
            static_cast<AuditionKind>(source));
      });
  mainView->setOnStopDragAudition(
      [pitchDocController]() { pitchDocController->stopPreview(); });

  mainView->setOnRequestHostPlayState([this](bool shouldPlay) {
    if (auto *araEditorView = getARAEditorView()) {
      if (auto *araDocController = araEditorView->getDocumentController()) {
        if (auto *playbackController =
                araDocController->getHostPlaybackController()) {
          if (shouldPlay)
            playbackController->requestStartPlayback();
          else
            playbackController->requestStopPlayback();
          return;
        }
      }
    }

    audioProcessor.requestHostPlayState(shouldPlay);
  });

  mainView->setOnRequestHostStop([this]() {
    if (auto *araEditorView = getARAEditorView()) {
      if (auto *araDocController = araEditorView->getDocumentController()) {
        if (auto *playbackController =
                araDocController->getHostPlaybackController()) {
          playbackController->requestStopPlayback();
          playbackController->requestSetPlaybackPosition(0.0);
          return;
        }
      }
    }

    audioProcessor.requestHostStop();
  });

  mainView->setOnRequestHostSeek([this](double timeInSeconds) {
    if (auto *araEditorView = getARAEditorView()) {
      if (auto *araDocController = araEditorView->getDocumentController()) {
        if (auto *playbackController =
                araDocController->getHostPlaybackController()) {
          playbackController->requestSetPlaybackPosition(timeInSeconds);
          return;
        }
      }
    }

    audioProcessor.requestHostSeek(timeInSeconds);
  });

  mainView->setOnRequestHostLoopRange(
      [this](double startSeconds, double endSeconds, bool enabled,
             bool hasRange) {
        if (auto *araEditorView = getARAEditorView()) {
          if (auto *araDocController = araEditorView->getDocumentController()) {
            if (auto *playbackController =
                    araDocController->getHostPlaybackController()) {
              if (hasRange && endSeconds > startSeconds)
                playbackController->requestSetCycleRange(
                    startSeconds, endSeconds - startSeconds);

              playbackController->requestEnableCycle(enabled);
              return;
            }
          }
        }

        juce::ignoreUnused(startSeconds, endSeconds, enabled, hasRange);
      });

  setupHostTransportUiSync(true);
  // VocalNet's working Studio One Event FX path reads the editor view's
  // current selection directly instead of waiting for a future listener
  // callback. Studio One can open the editor with a region already selected
  // without subsequently announcing a selection change.
  if (audioProcessor.wrapperType == juce::AudioProcessor::wrapperType_AAX)
    startTimerHz(60);
  else
    // Hosts announce region add/remove through the document controller, not to
    // the editor, so the Regions card polls for its list. Slow enough to be
    // free, fast enough that dropping a region in feels immediate.
    startTimerHz(kRegionListRefreshHz);

  refreshAraRegionList();
  refreshHostTempoMap();

  // D-178: the editor renderer carries this instance's region sequence (track)
  // even when the playback renderer has no regions yet (REAPER). Use that
  // sequence before considering the shared document or the host selection.
  if (auto *editorRenderer =
          audioProcessor.getEditorRenderer<PitchNetEditorRenderer>()) {
    for (auto *sequence :
         editorRenderer->getRegionSequences<juce::ARARegionSequence>()) {
      if (sequence == nullptr)
        continue;
      const auto &seqRegions =
          sequence->getPlaybackRegions<juce::ARAPlaybackRegion>();
      if (seqRegions.empty())
        continue;
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
      ARA_DIAG("setupARAMode editorRenderer sequence=" +
               juce::String(sequence->getName()) +
               " regions=" + juce::String(static_cast<int>(seqRegions.size())));
#endif
      if (pitchDocController->processPlaybackRegions(
              seqRegions, audioProcessor.getSampleRate())) {
        audioProcessor.setActiveAraRegion(seqRegions.front());
        return;
      }
    }
  }

  // The playback renderer contains the regions assigned to this plugin
  // instance. Use that set to select the correct track/region sequence rather
  // than guessing from the first source in the shared ARA document.
  if (auto *renderer = audioProcessor.getPlaybackRenderer()) {
    if (pitchDocController->processPlaybackRegions(
            renderer->getPlaybackRegions(), audioProcessor.getSampleRate())) {
      // Hosts are not required to send a selection-change notification when
      // an ARA editor first opens. Activate the region discovered from this
      // instance's renderer immediately instead of relying on onNewSelection().
      audioProcessor.setActiveAraRegion(
          pitchDocController->getCurrentPlaybackRegion());
      return;
    }
  }

  // Check for existing audio sources
  auto *juceDocument = docController->getDocument();
  if (pitchDocController->processExistingAudioSources(
          static_cast<juce::ARADocument *>(juceDocument))) {
    audioProcessor.setActiveAraRegion(
        pitchDocController->getCurrentPlaybackRegion());
    return;
  }

  // Last resort: the host selection itself.
  if (syncInitialARASelectionFromHost())
    return;
#endif
}
