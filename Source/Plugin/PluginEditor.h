#pragma once

#include <set>

#include "../JuceHeader.h"
#include "../Models/DocumentNoteIndex.h"
#include "../App/Interfaces/IMainView.h"
#include "../App/Interfaces/MainViewFactory.h"
#include <cstddef>
#include <map>
#include <memory>
#include <vector>
#include "PluginProcessor.h"

// How often the Regions card re-reads the host's region list. Shared by
// PluginEditor.cpp and Plugin/AraModeSetup.cpp (D-397).
constexpr int kRegionListRefreshHz = 8;

#if JucePlugin_Enable_ARA
// Session-local identity of a track (region sequence) for the track list.
// Never stored; resolved by re-walking the document's live sequences.
// Defined in PluginEditor.cpp; used by AraModeSetup.cpp (D-397).
juce::String araTrackKey(juce::ARARegionSequence* sequence);
#endif

class PitchNetAudioProcessorEditor : public juce::AudioProcessorEditor
    , private juce::Timer
#if JucePlugin_Enable_ARA
    , public juce::AudioProcessorEditorARAExtension
    , private juce::ARAEditorView::Listener
#endif
{
public:
    explicit PitchNetAudioProcessorEditor(PitchNetAudioProcessor&);
    ~PitchNetAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void timerCallback() override;
    void parentHierarchyChanged() override;

#if JucePlugin_Enable_ARA
    juce::AudioProcessorEditorARAExtension* getARAClientExtensions() override;
#endif

    // Grab keyboard focus when the editor becomes visible / is clicked, so that
    // MainComponent holds focus and host-forwarded key events are dispatched to
    // its command-key mappings.
    void visibilityChanged() override;
    void mouseDown(const juce::MouseEvent& e) override;

private:
    void setupARAMode();
    void setupNonARAMode();
    void setupCallbacks();
    void setupHostTransportUiSync(bool includePlayState);
    void syncHostLoopSnapshotFromPlayHead();
  void syncAAXARAPlayheadStateFromHost();

#if JucePlugin_Enable_ARA
    juce::String guideOwnerTrackKey(juce::ARADocument*, juce::ARARegionSequence*);
    bool syncInitialARASelectionFromHost();
    // Regions this plugin instance can edit, newest host state each call:
    // the renderer's assignment when the host made one, otherwise whatever the
    // document controller discovered.
    std::vector<juce::ARAPlaybackRegion*> collectAraPlaybackRegions() const;
    // Diagnostics for the "No regions" case: how many regions each lookup sees.
    size_t documentControllerRegionCount() const;
    size_t documentRegionCount() const;
    // Rebuild the Regions card's region list and push it to the UI, but only
    // when it actually differs from what the card already shows.
    void refreshAraRegionList();
    // D-310: read the host tempo map (message thread) and publish it to the
    // view when it changed. No-op outside ARA.
    void refreshHostTempoMap();
    // Switch the canvas to a region the user picked in the Regions card, or
    // clicked on the canvas. A canvas click leaves the view where it is
    // (focusView = false): the region is already on screen.
    void activateAraRegionByKey(const juce::String& regionKey,
                                bool focusView = true);
    // Make a live region the canvas region and republish the lists.
    void activateAraRegion(juce::ARAPlaybackRegion* target, bool focusView);
    // Switch the canvas to a track the user clicked in the left side panel:
    // the region last edited on that track, else its first region in time.
    // Returns false when the track has no usable region.
    bool activateAraTrackByKey(const juce::String& trackKey);
    // Push a preview of every region on the active region's track to the
    // canvas and thumbnail, rebuilding only regions whose content changed.
    void publishAraRegionPreviews(
        const std::vector<juce::ARAPlaybackRegion*>& regions,
        const std::vector<MainViewRegionEntry>& entries,
        const juce::String& activeKey);
    // N1 (D-340): read-only index of every note of the active track, built and
    // published next to the previews. Null outside track mode.
    void publishDocumentNoteIndex(DocumentNoteIndexPtr index);
    // Notes the host stored for a modification (archive count), cached per
    // session; -1 when it cannot be read.
    int savedNoteCountForModification(PitchNetAudioModification* modification);
    // Push every track (region sequence) in the ARA document - i.e. every
    // track that has PitchNet on it - to the left side panel, marking the
    // track of the active region. Only republishes when something changed.
    void publishAraTrackList(
        const std::vector<juce::ARAPlaybackRegion*>& regions,
        const std::vector<MainViewRegionEntry>& entries,
        const juce::String& activeKey);
    // ARAEditorView::Listener. When the host selection changes, switch the
    // canvas to the selected region's per-region Project (each region/track is
    // analysed and edited independently). Format-agnostic: works in AAX/VST3/AU.
    void onNewSelection(const juce::ARAViewSelection& viewSelection) override;
#endif

    void requestMainViewKeyboardFocus();
    void requestMainViewKeyboardFocusAsync();
    void applyLunaSoftwareRenderer();

    PitchNetAudioProcessor& audioProcessor;
    std::unique_ptr<IMainView> mainView;
    double lastSyncedHostPlayheadSeconds = 0.0;
    bool lastSyncedHostPlayState = false;
    bool hasSyncedHostPlayhead = false;
#if JucePlugin_Enable_ARA
    juce::String lastPublishedRegionSignature;
    bool regionListPublished = false;
    struct RegionPreviewCacheEntry {
        const Project* project = nullptr;
        bool fromCanvas = false;
        std::uint64_t revision = 0;
        double startSeconds = 0.0;
        double endSeconds = 0.0;
        double startInModificationSeconds = 0.0;
        MainViewRegionPreview preview;
    };
    std::map<juce::String, RegionPreviewCacheEntry> regionPreviewCache;
    juce::String lastPublishedPreviewSignature;
    juce::String lastPublishedTrackSignature;
    // N1 (D-340): the document's note index for the active track and the
    // signature of what was last published, so equal content is not repushed.
    DocumentNoteIndexPtr documentNoteIndex;
    juce::String lastPublishedNoteIndexSignature;
    std::map<juce::String, int> savedNoteCountsByModification;
    // Track key -> selector of the region last active on that track, so
    // switching back to a track returns to the clip you were editing.
    std::map<juce::String, juce::String> lastActiveRegionByTrack;
    // Tracks pinned in the track list (session-local keys). Their notes are
    // drawn on the canvas. Never contains the active track.
    std::set<juce::String> pinnedTrackKeys;
  // V3 0.2.x (D-421): the previous active key, so switching tracks keeps the
  // old one visible as a reference layer instead of unlighting its eye.
  juce::String lastPublishedActiveKey;
    int regionListRefreshCountdown = 0;
    // D-310: signature of the last tempo map published (probe + map summary),
    // so the timer only republishes when the host map really changed.
    juce::String lastTempoMapSignature;
#endif
    bool lunaSoftwareRendererApplied = false;
    // D-178: ignore the host's initial selection for a short grace period, so
    // the editor-renderer track binding wins over a stale selection left on
    // another track. User selections after the grace period follow normally.
    double editorReadyTimeMs = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PitchNetAudioProcessorEditor)
};
