#pragma once

#include "../../JuceHeader.h"
#include "../../Models/HostTempoMap.h"
#include "../../Models/DocumentNoteIndex.h"
#include "../../UI/RegionPreview.h"
#include <functional>
#include <memory>
#include <set>
#include <vector>

class Project;
class Vocoder;
class RealtimePitchProcessor;
class EditorController;
class PitchUndoManager;
class DocumentMidiGuideStore;

struct MainViewViewportState
{
  double scrollX = 0.0;
  double scrollY = 0.0;
  float pixelsPerSecond = 100.0f;
  float pixelsPerSemitone = 12.0f;
  bool valid = false;
};

// D-529: host transport as the editor sees it. `playing` already requires a
// fresh audio block; `fresh` says whether the host published one at all, and
// `ageMs` is how long ago (-1 when there has never been one). A host that
// pauses/stops without a final block leaves the last value latched, so the UI
// uses `fresh` to reconcile instead of trusting `playing` alone.
struct HostTransportSnapshot
{
  bool playing = false;
  bool fresh = false;
  double ageMs = -1.0;
};

/**
 * One selectable region, as the side panel sees it.
 *
 * The UI must not depend on the ARA SDK, so regions reach it as a stable key
 * (the plug-in's persistent region key) plus the name to display. The key is
 * what comes back when the user picks an entry.
 */
struct MainViewRegionEntry {
  juce::String key;
  juce::String name;
};

/**
 * One track (ARA region sequence) that has PitchNet on it, as the left side
 * panel sees it. The key is session-local and only used to mark the active
 * track; the colour is the DAW's track colour sent through ARA, when it sent
 * one. The panel decides whether to use it or its neutral default.
 */
struct MainViewTrackEntry {
  juce::String key;
  juce::String name;
  juce::Colour colour;        // the DAW's colour; only valid if hasHostColour
  bool hasHostColour = false; // false when the DAW sent no colour via ARA
  bool pinned = false;        // notes drawn on the canvas; never the active track
};

/** Track colour when the DAW sends none, or "Use DAW Track Color" is off. */
constexpr juce::uint32 kDefaultTrackColour = 0xFFE6E6E6u;

/** V3 0.2.x (D-421): the per-layer visibility rule.
 *
 * Pins are the eye of each row and are never touched by the active-track
 * gesture: a track that becomes active keeps its pin, and only tracks that no
 * longer exist lose theirs. Returning the set (instead of mutating in place)
 * keeps the rule testable without an ARA host.
 */
inline std::set<juce::String>
retainPinnedTrackKeys(const std::set<juce::String> &pinned,
                      const std::vector<MainViewTrackEntry> &tracks) {
  std::set<juce::String> kept;
  for (const auto &key : pinned)
    for (const auto &track : tracks)
      if (track.key == key) {
        kept.insert(key);
        break;
      }
  return kept;
}

/** V3 0.2.x (D-421, corregido 2026-12-02): the pins after the active track
 * changes.
 *
 * The eye of every row is per-layer state and the switch must not toggle any of
 * them: a track that becomes active keeps the pin the user had set, and a
 * track that stops being active does NOT become a reference layer on its own.
 * Only tracks that no longer exist are dropped. (The first version inserted
 * the previous active key here; the user saw its notes as ghosts and asked for
 * them to disappear, and the accumulated layers made scrolling slow.)
 */
inline std::set<juce::String>
pinsAfterActiveChange(const std::set<juce::String> &pinned,
                      const juce::String &previousActive,
                      const juce::String &newActive,
                      const std::vector<MainViewTrackEntry> &tracks) {
  juce::ignoreUnused(previousActive, newActive);
  return retainPinnedTrackKeys(pinned, tracks);
}

/** The colour a track is shown in, given the "Use DAW Track Color" switch. */
inline juce::Colour resolveTrackColour(const MainViewTrackEntry &track,
                                       bool useDawTrackColour) {
  return useDawTrackColour && track.hasHostColour
             ? track.colour
             : juce::Colour(kDefaultTrackColour);
}

class IMainView {
public:
  virtual ~IMainView() = default;

  virtual juce::Component *getComponent() = 0;
  virtual Project *getProject() const = 0;
  virtual std::unique_ptr<Project>
  exchangeProject(std::unique_ptr<Project> project) = 0;
  virtual Vocoder *getVocoder() const = 0;
  virtual void bindBackendController(EditorController *controller) = 0;
  virtual void bindUndoManager(PitchUndoManager *manager) = 0;
  virtual MainViewViewportState getViewportState() const = 0;
  virtual void restoreViewportState(const MainViewViewportState &state) = 0;
  virtual bool hasAnalyzedProject() const = 0;
  virtual void bindRealtimeProcessor(RealtimePitchProcessor &processor) = 0;
  virtual juce::String serializeProjectJson() const = 0;
  virtual bool restoreProjectJson(const juce::String &json) = 0;
  virtual bool restoreProjectSnapshot(const Project &project) = 0;
  virtual void setStatusMessage(const juce::String &message) = 0;
  virtual void showAnalysisProgress(double progress) = 0;
  virtual void hideAnalysisProgress() = 0;
  virtual void finishBackendRender(bool success) = 0;
  virtual void setTrackPitchMacroTargets(
      std::function<std::vector<TrackPitchMacroTarget>()>) {}
  virtual void setOnProjectDataChanged(std::function<void()> callback) = 0;
  virtual void setOnPitchEditFinished(std::function<void()> callback) = 0;
  virtual void setOnRequestBackendRender(
      std::function<void(const Project &)> callback) = 0;
  virtual void setOnRequestBackendPreview(
      std::function<void(const Project &, int, int)> callback) = 0;
  virtual void setOnStopBackendPreview(std::function<void()> callback) = 0;
  virtual void setOnRequestDragAudition(
      std::function<void(const juce::AudioBuffer<float> &, double, bool,
                         int source)> callback) = 0;
  virtual void setOnStopDragAudition(std::function<void()> callback) = 0;
  virtual void setOnRequestHostPlayState(
      std::function<void(bool)> callback) = 0;
  // D-489/D-529: consulta del transporte real del host (estado atomico del hilo
  // de audio + latido de bloques). La usa la red de seguridad del bloqueo de
  // motores; sin callback, modo standalone, se asume que el host no suena.
  virtual void setOnQueryHostPlaying(
      std::function<HostTransportSnapshot()> /*callback*/) {}
  virtual void setOnRequestHostStop(std::function<void()> callback) = 0;
  virtual void setOnRequestHostSeek(
      std::function<void(double)> callback) = 0;
  virtual void setOnRequestHostLoopRange(
      std::function<void(double, double, bool, bool)> callback) = 0;
  virtual void setOnRecordArmChanged(std::function<void(bool)> callback) = 0;
  virtual void setRecordControlVisible(bool visible) = 0;
  /**
   * Replace the tracks the left side panel lists and mark the active one (an
   * empty key means none of them).
   */
  virtual void updateTrackList(const std::vector<MainViewTrackEntry> &tracks,
                               const juce::String &activeKey) = 0;
  /** Called with a track key when the user clicks an inactive track. */
  virtual void setOnTrackSelected(
      std::function<void(const juce::String &)> callback) = 0;
  /** Called with a track key and the new state when a track's pin is toggled. */
  virtual void setOnTrackPinChanged(
      std::function<void(const juce::String &, bool)> callback) = 0;
  /** State of the "Use DAW Track Color" switch. */
  virtual bool getUseDawTrackColour() const = 0;
  /** Called after the "Use DAW Track Color" switch changes. */
  virtual void setOnTrackColourModeChanged(std::function<void()> callback) = 0;
  /**
   * Draw every region of the track on the canvas and thumbnail. Exactly one
   * entry may be flagged active; it keeps the editable backdrop, the others
   * are shown dimmed and read-only. An empty list shows only the canvas
   * project, as in standalone mode.
   */
  virtual void updateRegionPreviews(MainViewRegionPreviewList previews) = 0;
  /**
   * N1 (D-340): read-only, document-level index of the track's notes (every
   * item, pointing at the real Note objects). Published by the plug-in when a
   * modification revision, the active region or the canvas edit serial
   * changes; null outside track mode. The view must not retain Note pointers
   * past the next publication.
   */
  virtual void updateDocumentNoteIndex(DocumentNoteIndexPtr index) = 0;
  /**
   * N10 (D-350): the previews and the note index borrow the Note objects of a
   * Project. Called right before the plug-in destroys that Project, so no view
   * keeps a pointer past its owner. Dropping the publications is enough: the
   * next publication rebuilds them, and the selection re-adopts the live flags.
   */
  virtual void releaseBorrowedProject(const Project *project) = 0;
  /**
   * R5d (D-358): the MIDI guides belong to the document, not to the editor, so
   * the plug-in hands the view the document's store while it is open and
   * withdraws it (nullptr) when the editor closes. A view with no document
   * (standalone / non-ARA) keeps its own local store. Reattaching a store whose
   * guides were already published must show them without a new sync.
   */
  virtual void setMidiGuideStore(DocumentMidiGuideStore * /*store*/) {}
  /**
   * V3 (D-374): the document's guide store changed outside the editor (a late
   * document fingerprint, a sidecar adopted after the panel opened). The host
   * side notifies; the view only republishes what the store holds and must not
   * write back to it, so this call cannot loop.
   */
  virtual void midiGuidesChanged() {}
  /**
   * Called with a region key when the user clicks inside an inactive region on
   * the canvas (empty space or one of its notes). Unlike a host selection
   * change, the handler must not scroll or refit the view: the user clicked on what is
   * already visible.
   */
  virtual void setOnRegionActivationRequested(
      std::function<void(const juce::String &)> callback) = 0;
  /**
   * Clip / Track view (ARA only). Clip mode shows the selected region's
   * modification in its own time; Track mode shows every region of the track
   * on the host timeline (region previews are only drawn there). Making the
   * mode available shows its toggle button and restores the saved choice.
   */
  virtual void setTrackViewModeAvailable(bool available) = 0;
  virtual bool isTrackViewMode() const = 0;
  virtual void setOnTrackViewModeChanged(
      std::function<void(bool)> callback) = 0;
  /**
   * Tell the view whether the host transport can be driven from here.
   * False in non-ARA plugin mode: play / stop / cycle controls and cycle-range
   * editing are disabled, leaving capture as the only transport action.
   */
  virtual void setHostTransportControlAvailable(bool available) = 0;
  virtual void updateRecordArmState(bool armed) = 0;
  virtual void beginLiveRecording(double sampleRate,
                                  double timelineOffsetSeconds) = 0;
  virtual void appendLiveRecordingAudio(
      const juce::AudioBuffer<float> &buffer) = 0;

  virtual void setHostAudio(const juce::AudioBuffer<float> &buffer,
                            double sampleRate,
                            double timelineOffsetSeconds = 0.0) = 0;
  virtual void updateHostAudioTimelineOffset(double timelineOffsetSeconds) = 0;
  virtual void clearHostAudio() = 0;
  virtual void focusTimelineRange(double startSeconds, double endSeconds) = 0;
  // 0.5.9 (D-498): colocación automática de la vista; por defecto conserva el
  // comportamiento anterior (enfocar siempre). MainComponent la limita a la
  // primera apertura.
  virtual void focusTimelineRangeOnFirstView(double startSeconds,
                                             double endSeconds) {
    focusTimelineRange(startSeconds, endSeconds);
  }
  virtual void updatePlaybackPosition(double timeSeconds) = 0;
  // D-180: measurement only. The editor reports when an ARA selection starts and
  // how long its region-list refresh took, so the visual latency can be split
  // between host event, project binding and paint. No view behaviour depends on
  // these calls.
  virtual void noteAraSelectionStarted() {}
  virtual void noteAraRegionRefreshDuration(double) {}
  virtual void noteAraArchiveRestoreDuration(double) {}
  virtual void noteAraActivationDuration(double) {}
  virtual void noteAraActivationBreakdown(double, double, double, double,
                                          double, double, double) {}
  // D-180-R: guard the scrollbar echo produced by a host-driven layout.
  virtual void noteAraLayoutStarted() {}
  virtual void noteAraLayoutFinished() {}
  // D-180-R3: the editor is opening; the first bound project should reveal the
  // host edit cursor instead of parking the canvas at the region start.
  virtual void noteAraEditorOpened(double) {}
  // Where the drawn project content sits on the host timeline, in seconds.
  // Display only; may be negative. See CoordinateMapper for the full contract.
  virtual void setTimelineDisplayOffset(double seconds) = 0;
  virtual void updateHostPlaybackState(bool isPlaying) = 0;
  // P1b: the host started playback. Returns true when the view is holding the
  // transport back: it stops the host, renders the dirty blocks and restarts
  // playback when they are done. False means there was nothing to do.
  virtual bool flushDirtyBlocksForHostPlay() { return false; }
  // P1b: dice si la cadena de flush sigue en curso, para que el callback del
  // transporte ignore los playState que provocan nuestro propio stop/start.
  virtual bool isFlushChainActive() const { return false; }
  virtual void updateHostTimelineState(double bpm, int numerator,
                                       int denominator) = 0;
  // D-310: the host tempo map as an immutable snapshot. Null means the host
  // gave no usable map and the view keeps its constant-BPM fallback.
  virtual void updateHostTempoMap(
      std::shared_ptr<const HostTempoMap> /*tempoMap*/) {}
  virtual void updateHostLoopRange(double startSeconds, double endSeconds,
                                   bool enabled, bool hasRange) = 0;
  virtual void notifyHostStopped() = 0;

  /**
   * Trigger re-synthesis from external parameter changes (e.g. DAW automation).
   * Called on the message thread when plugin parameters like pitch offset or
   * formant shift are changed via host automation.
   */
  virtual void triggerResynthesis() = 0;
};
