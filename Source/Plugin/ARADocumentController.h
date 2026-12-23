#pragma once

#include "../Audio/AuditionPublication.h"
#include "../Audio/RealtimePitchProcessor.h"
#include "../JuceHeader.h"
#include "../Models/DocumentMidiGuides.h"
#include "../Models/MidiGuidePersistence.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <set>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if JucePlugin_Enable_ARA
#include "Ara/PitchNetPlaybackRenderer.h"
#include "Ara/PitchNetEditorRenderer.h"


class IMainView;
class PitchNetAudioProcessor;
class PitchNetDocumentController;
class PitchNetEditorRenderer;

/** Live ownership key for an audio modification.

    ARA gives persistent identity to audio modifications, not to playback
    regions, so every region referencing a modification resolves to one key and
    shares one edit layer.

    This is a process-local serial minted when the modification is constructed,
    NOT its host-assigned persistent ID. ARA treats that ID as an
    archive-reconnection token and a mutable model property: hosts may adjust it
    when restoring or importing, and REAPER rewrites it from an absolute to a
    project-relative path on a project's first save, which silently orphaned
    every edit. The persistent ID belongs in the archive stream and in
    diagnostics only.

    Session-local by construction, so it must never be stored or archived. */
juce::String
pitchnetModificationKey(const juce::ARAAudioModification &modification);

/** The owning modification's live key, reached through a playback region. */
juce::String pitchnetRegionKey(const juce::ARAPlaybackRegion &region);
/** Which window of a modification's edits is currently selected.

    The two identities answer different questions and must not be conflated:
    pitchnetRegionKey() answers "whose edits are these?" and owns the Project,
    the archive and the undo history, so every region of one modification
    shares it. This answers "which window of those edits is selected?" and is
    unique per playback region.

    Ephemeral and UI-only - it combines the modification's live key with the
    region's live serial (PitchNetPlaybackRegion), so it is meaningful for this
    session and must never be stored, archived or compared across runs. Callers
    resolve it by re-collecting live regions, never by dereferencing it. */
juce::String pitchnetRegionSelector(const juce::ARAPlaybackRegion &region);

/** A playback region with a live serial, minted at construction.

    Gives pitchnetRegionSelector() an identity that cannot collide. An address
    is lifetime-stable, but the allocator can reuse it after destruction, so a
    stale selector could come to match a new region - the same hazard
    PitchNetAudioModification's live key avoids. Never archived. */
class PitchNetPlaybackRegion final : public juce::ARAPlaybackRegion {
public:
  PitchNetPlaybackRegion(juce::ARAAudioModification *audioModification,
                         ARA::ARAPlaybackRegionHostRef hostRef)
      : juce::ARAPlaybackRegion(audioModification, hostRef),
        liveSerial(nextLiveSerial().fetch_add(1)) {}

  juce::uint64 getLiveSerial() const noexcept { return liveSerial; }

private:
  static std::atomic<juce::uint64> &nextLiveSerial() {
    static std::atomic<juce::uint64> serial{1};
    return serial;
  }

  const juce::uint64 liveSerial;
};

// There is deliberately no archived-key helper. The persistent ID is written
// to and read from the archive stream in doStore/doRestoreObjectsFromStream()
// and used nowhere else; a helper that returns it as a "key" is how it leaked
// into live lookups in the first place.

struct AraPreviewState {
  std::atomic<double> previewStartTime{0.0};
  std::atomic<double> previewEndTime{0.0};
  // Bumped on every explicit audition request. The render path plays a preview
  // through ONCE and then empties its loop range, so it must re-render to make
  // a sound again - but it only re-rendered when the range or region changed.
  // Auditioning the same span twice therefore fell silent until something else
  // reset the cached range, which is why nudging the transport "fixed" it.
  std::atomic<std::uint32_t> previewGeneration{0};
  std::atomic<juce::ARAPlaybackRegion *> previewedRegion{nullptr};
  std::atomic<PitchNetEditorRenderer *> previewClaimedRenderer{nullptr};
  // 0.4.1 (V1): buffer, loop mode and source are one immutable publication so
  // a render block can never mix a new buffer with the previous mode/owner.
  std::shared_ptr<const AuditionClip> auditionClip;
  std::atomic<std::uint64_t> auditionSerial{0};
  std::atomic<double> editorRendererSampleRate{0.0};
  std::atomic<bool> auditionActive{false};
  // Diagnostics for the drag audition, written on the audio thread and read
  // when the audition stops: blocks this document actually filled with
  // audition audio, and blocks a renderer skipped because it does not own
  // the edited region.
  std::atomic<std::uint32_t> auditionBlocksWritten{0};
  std::atomic<std::uint32_t> auditionBlocksSkippedNotOwner{0};
  // Editor renderer that owns the previewed region, resolved on the model
  // thread from the hosts' assignments: playback regions (REAPER, Studio
  // One) or region sequences, i.e. tracks. nullptr = nobody is assigned, any
  // renderer may claim (legacy behaviour).
  std::atomic<PitchNetEditorRenderer *> previewOwnerRenderer{nullptr};
  // Retained for compatibility: the loop mode now travels inside auditionClip.
  std::atomic<bool> auditionSeamless{true};
};



/**
 * ARA Document Controller
 * Manages ARA document lifecycle and audio source analysis
 */
class PitchNetDocumentController
    : public juce::ARADocumentControllerSpecialisation {
public:
  using ARADocumentControllerSpecialisation::
      ARADocumentControllerSpecialisation;

  ~PitchNetDocumentController() override;
  void willBeginEditing(juce::ARADocument *document) override;
  void didEndEditing(juce::ARADocument *document) override;

  void didAddAudioSourceToDocument(juce::ARADocument *doc,
                                   juce::ARAAudioSource *audioSource) override;
  void willRemoveAudioSourceFromDocument(
      juce::ARADocument *doc, juce::ARAAudioSource *audioSource) override;
  // On unload/reload the host restores audio sources with sample access
  // disabled and enables it afterwards; re-run analysis once samples become
  // readable so regions are recognised and analysed.
  void didEnableAudioSourceSamplesAccess(juce::ARAAudioSource *audioSource,
                                         bool enable) override;
  void willDestroyAudioSource(juce::ARAAudioSource *audioSource) override;
  void didAddPlaybackRegionToRegionSequence(
      juce::ARARegionSequence *regionSequence,
      juce::ARAPlaybackRegion *playbackRegion) override;
  void willDestroyRegionSequence(juce::ARARegionSequence *regionSequence)
      override;
  void didUpdateAudioModificationProperties(
      juce::ARAAudioModification *audioModification) override;
  // ARA gives persistent identity to audio modifications, and the processor
  // holds a raw pointer to the one on the canvas. Track its lifetime so that
  // pointer cannot outlive the object.
  void willDeactivateAudioModificationForUndoHistory(
      juce::ARAAudioModification *audioModification, bool deactivate) override;
  void willDestroyAudioModification(
      juce::ARAAudioModification *audioModification) override;
  void didAddPlaybackRegionToAudioModification(
      juce::ARAAudioModification *audioModification,
      juce::ARAPlaybackRegion *playbackRegion) override;
  void willRemovePlaybackRegionFromAudioModification(
      juce::ARAAudioModification *audioModification,
      juce::ARAPlaybackRegion *playbackRegion) override;
  void didUpdatePlaybackRegionProperties(
      juce::ARAPlaybackRegion *playbackRegion) override;
  void willDestroyPlaybackRegion(juce::ARAPlaybackRegion *playbackRegion)
      override;

  // Extract a single region's audio and hand it to the processor for per-region
  // analysis (populates that region's persistent Project and, if it is the
  // active region, switches the canvas to it). Used for selection-driven
  // per-region editing without disturbing the composite pipeline.
  bool isHostEditing() const { return hostEditing; }
  void requestRegionCanvasAnalysis(juce::ARAPlaybackRegion *region);
  void setCurrentPlaybackRegion(juce::ARAPlaybackRegion *region);

  void setMainComponent(IMainView *mc);
  IMainView *getMainComponent() const { return mainComponent; }
  // R5d (D-358): the MIDI guides belong to the DOCUMENT, so their store lives
  // here and outlives the editor. The view only borrows it while it is open
  // (setMainComponent publishes/withdraws the pointer).
  DocumentMidiGuideStore &getMidiGuideStore() { return midiGuideStore; }
  const DocumentMidiGuideStore &getMidiGuideStore() const {
    return midiGuideStore;
  }
  // R7 (D-360): the guides are persisted to a sidecar (the ARA archive is not
  // reliable, D-346). The document controller owns the key: the ARA audio
  // source set is the only project fingerprint ARA exposes, and the track key
  // the store already uses completes it.
  void refreshMidiGuideDocumentKey();
#if JUCE_WINDOWS
  void refreshReaperGuidePresence(const PitchNetAudioProcessor&);
  void retireReaperGuideRoute(const PitchNetAudioProcessor&);
  void forgetReaperGuideBinding(const PitchNetAudioProcessor&);
  juce::String reaperGuideKeyForSequence(const juce::ARARegionSequence*) const;
#endif
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  // D-137: the bypass parameter as the project has it (the INTENT of the
  // render), written by the processor before it renders a block and read by
  // the playback renderer, so the trace can compare the intent with the
  // static flag the renderer actually read.
  void setBypassIntentForDiagnostics(float value) noexcept {
    bypassIntentForDiagnostics.store(value, std::memory_order_relaxed);
    bypassIntentWriterThread.store(
        static_cast<juce::int64>(reinterpret_cast<juce::pointer_sized_int>(
            juce::Thread::getCurrentThreadId())),
        std::memory_order_relaxed);
  }
  float getBypassIntentForDiagnostics() const noexcept {
    return bypassIntentForDiagnostics.load(std::memory_order_relaxed);
  }
  juce::int64 getBypassIntentWriterThread() const noexcept {
    return bypassIntentWriterThread.load(std::memory_order_relaxed);
  }
#endif
  void setPersistenceCallbacks(
      std::function<bool(juce::MemoryBlock &)> serializeProjectState,
      std::function<bool(const void *, size_t)> restoreProjectState);
  void setRealtimeProcessor(RealtimePitchProcessor *processor) {
    realtimeProcessor = processor;
  }
  RealtimePitchProcessor *getRealtimeProcessor();
  void setOwningProcessor(PitchNetAudioProcessor *processor);
  void releaseOwningProcessor(PitchNetAudioProcessor *processor);
  // ARA hosts may bind several processor instances to one document controller.
  // Keep the processor that owns the visible editor separate from the
  // headless/playback owner so canvas work cannot be dispatched to a processor
  // with no UI.
  void setEditorProcessor(PitchNetAudioProcessor *processor);
  PitchNetAudioProcessor *getEditorProcessor() const { return editorProcessor; }
  void releaseEditorProcessor(PitchNetAudioProcessor *processor);
  void ensureHeadlessPlaybackBinding();
  void prepareDocumentPlayback(double sampleRate, int maxBlockSize);
  void setDocumentProjectSnapshot(const Project &project,
                                  bool notifyHost = true);
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  // D-136: the project the document controller restored from the archive.
  // Used only to count the analysis frames whose pitch ratio differs from 1
  // when the editor has no project (headless playback).
  const Project *getDocumentProjectSnapshot() const {
    return documentProjectSnapshot.get();
  }
  // D-139 pre-test: the processor this document controller is bound to.
  PitchNetAudioProcessor *getOwningProcessorForDiagnostics() const {
    return owningProcessor;
  }
  // D-141: the editor processor, if any, as another association key.
  PitchNetAudioProcessor *getEditorProcessorForDiagnostics() const {
    return editorProcessor;
  }
  // D-152: hydration of the document for the trace. Counts every modification
  // created in the document and every one that has received restored state.
  void diagNoteModificationCreated() noexcept {
    documentModificationCount.fetch_add(1, std::memory_order_relaxed);
  }
  void diagNoteModificationDestroyed(bool wasRestored) noexcept {
    if (wasRestored)
      restoredModificationCount.fetch_sub(1, std::memory_order_relaxed);
    documentModificationCount.fetch_sub(1, std::memory_order_relaxed);
  }
  void diagNoteModificationRestored() noexcept {
    restoredModificationCount.fetch_add(1, std::memory_order_relaxed);
  }
  bool diagDocumentHydrated() const noexcept {
    const int total = documentModificationCount.load(std::memory_order_relaxed);
    return total <= 0 ||
           restoredModificationCount.load(std::memory_order_relaxed) >= total;
  }
#endif
  bool processExistingAudioSources(juce::ARADocument *document);
  bool processPlaybackRegions(
      const std::vector<juce::ARAPlaybackRegion *> &playbackRegions,
      double projectSampleRate);
  juce::ARAPlaybackRegion *getCurrentPlaybackRegion() const {
    return currentPlaybackRegion;
  }
  // Every region this document controller has discovered for the current
  // sequence. Used by the editor to list selectable regions when the plugin
  // instance's playback renderer has none assigned yet.
  const std::vector<juce::ARAPlaybackRegion *> &
  getCurrentPlaybackRegions() const {
    return currentPlaybackRegions;
  }
  // Takes MODIFICATION seconds, matching the Project's coordinate space.
  void startPreviewRange(double previewStartInModificationSeconds,
                         double previewEndInModificationSeconds);
  void startPreviewAudio(const juce::AudioBuffer<float> &buffer,
                         double sampleRate, bool wholeSegment = false,
                         AuditionKind kind = AuditionKind::None);
  void stopPreview();
  AraPreviewState &getPreviewState() { return previewState; }
  const AraPreviewState &getPreviewState() const { return previewState; }

  // Excludes the audio thread while the host mutates the ARA model graph.
  // Renderers take this for read in processBlock() and produce nothing when it
  // is unavailable, so a playback region cannot be destroyed out from under a
  // render that is mid-read. Mirrors the ProcessingLockInterface pattern in
  // JUCE's ARAPluginDemo.
  juce::ScopedTryReadLock getProcessingLock();

protected:
  juce::ARAPlaybackRenderer *doCreatePlaybackRenderer() noexcept override;
  juce::ARAEditorRenderer *doCreateEditorRenderer() override;
  // Create our custom modification so each region can carry its own processed
  // audio + thumbnail (per-region data model; foundation for the timeline and
  // per-region playback).
  juce::ARAAudioModification *doCreateAudioModification(
      juce::ARAAudioSource *audioSource,
      ARA::ARAAudioModificationHostRef hostRef,
      const juce::ARAAudioModification *optionalModificationToClone) override;
  // Regions carry a live serial for pitchnetRegionSelector().
  juce::ARAPlaybackRegion *
  doCreatePlaybackRegion(juce::ARAAudioModification *modification,
                         ARA::ARAPlaybackRegionHostRef hostRef) override;
  bool doRestoreObjectsFromStream(
      juce::ARAInputStream &input,
      const juce::ARARestoreObjectsFilter *filter) noexcept override;
  bool doStoreObjectsToStream(
      juce::ARAOutputStream &output,
      const juce::ARAStoreObjectsFilter *filter) noexcept override;

private:
  void clearStaleRegionSequenceFilter(juce::ARADocument *document);
  bool shouldProcessPlaybackRegion(juce::ARAPlaybackRegion *region) const;
  void clearMainComponentHostAudio();
  void notifyAudioModificationContentChanged(bool notifyHost);
  bool restoreProjectStateToDocument(const void *data, size_t sizeInBytes);
  bool serializeDocumentProjectState(juce::MemoryBlock &destData) const;
  // V9/D-411: the guide store of this document belongs to the project. This
  // marks it as document-owned (the ARA archive is the read source, the live
  // folder a delivery channel) and stamps the moment the document opened, so a
  // stale live folder of the previous project is not mistaken for a delivery.
  void beginMidiGuideDocument();
  // V9/D-411: refresh the view once the host's archive restore has returned
  // (inline it re-entered the ARA document and the restore never finished).
  void notifyMidiGuidesChangedLater();
  void restoreAraRegionProjectOrPend(const juce::String &regionKey,
                                     const void *data, size_t sizeInBytes,
                                     std::uint64_t sharedArchiveRevision = 0);
  void flushPendingAraRegionProjects();
  void snapshotRegionState(juce::ARAPlaybackRegion &region);
  PitchNetAudioProcessor *getRegionCanvasProcessor() const;

  bool hostEditing = false;
  std::vector<juce::ARAPlaybackRegion *> deferredRegionUpdates;
  void stopAnalysisThread();

  struct AnalysisState {
    std::atomic<std::uint64_t> jobId{0};
    std::atomic<bool> cancel{false};
  };

  // Write-held across the host's editing cycle (willBeginEditing ->
  // didEndEditing); try-read-held by both renderers' processBlock().
  juce::ReadWriteLock processBlockLock;
  IMainView *mainComponent = nullptr;
  juce::ARAAudioSource *currentAudioSource = nullptr;
  juce::ARADocument *currentDocument = nullptr;
  juce::ARARegionSequence *currentRegionSequence = nullptr;
  juce::ARAPlaybackRegion *currentPlaybackRegion = nullptr;
  std::vector<juce::ARAPlaybackRegion *> currentPlaybackRegions;
  double analysisTimelineSampleRate = 0.0;
  RealtimePitchProcessor *realtimeProcessor = nullptr;
  std::unique_ptr<Project> documentProjectSnapshot;
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  static std::atomic<float> bypassIntentForDiagnostics;
  static std::atomic<juce::int64> bypassIntentWriterThread;
  std::atomic<int> documentModificationCount{0};
  std::atomic<int> restoredModificationCount{0};
#endif
  RealtimePitchProcessor documentRealtimeProcessor;
  PitchNetAudioProcessor *owningProcessor = nullptr;
  PitchNetAudioProcessor *editorProcessor = nullptr;
  AraPreviewState previewState;
  // R5d (D-358): the document's MIDI guides. Owned here, not by the editor, so
  // closing and reopening the window in the same process does not lose them.
  DocumentMidiGuideStore midiGuideStore;
#if JUCE_WINDOWS
  juce::String reaperGuideRoute, reaperGuideSession;
  bool reaperGuideNeedsNewSession = false;
  std::uint64_t lastMarkedReaperGuideChange = 0;
  struct ReaperGuideTrackBinding {
    const juce::ARARegionSequence* sequence;
    juce::String key;
  };
  std::map<const PitchNetAudioProcessor*, ReaperGuideTrackBinding> reaperGuideBindings;
#endif
  // R7 (D-360): sidecar writer for the store above and the document identity
  // its key is derived from.
  MidiGuidePersistence midiGuideFile;
  bool midiGuideFileBound = false;
  bool midiGuideDocumentBegun = false; // V9/D-411: document-owned guide store
  juce::String midiGuideDocumentKey;
  std::function<bool(juce::MemoryBlock &)> serializeProjectStateCallback;
  std::function<bool(const void *, size_t)> restoreProjectStateCallback;
  juce::MemoryBlock pendingRestoredProjectData;
  struct PendingAraRegionProject {
    juce::String regionKey;
    juce::MemoryBlock data;
    std::uint64_t sharedArchiveRevision = 0;
  };
  std::vector<PendingAraRegionProject> pendingRestoredRegionProjects;
  std::shared_ptr<AnalysisState> analysisState =
      std::make_shared<AnalysisState>();
  std::thread analysisThread;
  std::thread analysisJoinerThread;
};

#endif // JucePlugin_Enable_ARA
