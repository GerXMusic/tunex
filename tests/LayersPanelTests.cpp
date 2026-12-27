// 0.6.4: unified Layers drawer (guides, voices, harmony macros), fixed five-row
// boxes with a scroll bar only beyond five, independent eye/pin, inline rename
// and name-linked Apply.
#include "TestAssert.h"

#include "../Source/Models/Project.h"
#include "../Source/Models/MidiGuide.h"
#include "../Source/Models/MidiGuideSourceStyle.h"
#include "../Source/UI/LayersPanel.h"
#include "../Source/UI/MainComponent.h"
#include "../Source/UI/MidiGuidePanel.h"
#include "../Source/UI/TrackListPanel.h"
#include "../Source/Utils/Core/Localization.h"
#include "../Source/Utils/Settings/SettingsManager.h"

#include <cstdio>
#include <string>
#include <vector>

struct MainComponentTestAccess
{
    MainComponent &mc;
    void publishGuide(const GuideSource &guide)
    {
        mc.midiGuideStore->upsert(guide);
        mc.refreshMidiGuideUi();
    }
    void refresh() { mc.refreshMidiGuideUi(); }
    void bindTrack(const juce::String &key) { mc.midiGuideStore->bindTrack(key); }
    bool renameTrack(int row, const juce::String &name)
    { return mc.trackListPanel.renameRowForTest(row, name); }
    std::vector<MidiGuidePanel::Row> guideRows() { return mc.midiGuidePanel.getRows(); }
    const std::vector<LayerRow> &instanceRows() { return mc.trackListPanel.getRows(); }
};

namespace
{
constexpr juce::uint32 kLeadColour = 0xFFA37EFFu;
constexpr juce::uint32 kHarmColour = 0xFF57B7FFu;

MainViewTrackEntry makeTrack(const char *key, const char *name, juce::uint32 argb)
{
    MainViewTrackEntry track;
    track.key = key;
    track.name = name;
    track.colour = juce::Colour(argb);
    track.hasHostColour = true;
    return track;
}

GuideSource makeGuide(const char *id, const char *trackName)
{
    GuideSource guide;
    guide.id = id;
    guide.label = trackName;
    guide.kind = "file";
    guide.trackName = trackName;
    for (int i = 0; i < 3; ++i)
    {
        GuideNote note;
        note.startQuarter = 4.0 * (i + 1);
        note.endQuarter = note.startQuarter + 1.0;
        note.pitch = 60.0f + static_cast<float>(i);
        guide.notes.push_back(note);
    }
    guide.normalise();
    return guide;
}

void unifiedOrderAndFixedBoxes()
{
    LayersPanel panel;
    MidiGuidePanel guides;
    TrackListPanel voices;
    HarmonyPanel harmony;
    panel.setSections(&voices, &guides, &harmony);
    panel.setSize(300, 1200);
    guides.setSize(276, 400);

    CHECK(guides.getParentComponent() == &panel);
    CHECK(voices.getParentComponent() == &panel);
    CHECK(harmony.getParentComponent() == &panel);
    CHECK(!harmony.getIntervalsCardBounds().isEmpty());
    CHECK(!panel.getGuidesSectionBounds().isEmpty());
    CHECK(!panel.getInstancesSectionBounds().isEmpty());
    CHECK(!panel.getHarmonySectionBounds().isEmpty());
    // Order: guides, voices, harmony macros.
    CHECK(panel.getGuidesSectionBounds().getBottom() <=
          panel.getInstancesSectionBounds().getY());
    CHECK(panel.getInstancesSectionBounds().getY() <
          panel.getHarmonySectionBounds().getY());
    // 0.6.5: the three cards use the fixed card height; the inner list stays
    // at five rows and scrolls when there are more.
    CHECK(panel.getInstancesSectionBounds().getHeight() ==
          LayerRowList::sectionHeight);
    CHECK(guides.getListBounds().getHeight() == LayerRowList::getFixedHeight());

    std::vector<MainViewTrackEntry> tracks;
    for (int i = 0; i < 2; ++i)
        tracks.push_back(makeTrack(("k" + juce::String(i)).toRawUTF8(),
                                   ("Voice " + juce::String(i + 1)).toRawUTF8(),
                                   kLeadColour));
    voices.setTracks(tracks, tracks[0].key);
    CHECK(voices.getRowCount() == 2);
    CHECK(voices.getRowBounds(0).getHeight() > 0);
    // Empty/fewer rows do not resize the boxes: the card keeps its fixed
    // height while the inner list stays five rows high.
    CHECK(panel.getInstancesSectionBounds().getHeight() ==
          LayerRowList::sectionHeight);

    std::printf("layers: guias, voces y macros en un solo panel, cajas fijas\n");
}

void eyeAndPinAreIndependent()
{
    TrackListPanel voices;
    voices.setSize(280, LayerRowList::getFixedHeight());
    auto a = makeTrack("A", "A", kLeadColour);
    auto b = makeTrack("B", "B", kLeadColour);
    auto c = makeTrack("C", "C", kLeadColour);
    voices.setTracks({a, b, c}, a.key);

    // Eye on an inactive track toggles visibility, not order. Inactive rows
    // start hidden (the active track is the canvas itself).
    bool lastVisible = false;
    int eyeCalls = 0;
    voices.onTrackPinChanged = [&](const juce::String &, bool visible)
    { lastVisible = visible; ++eyeCalls; };
    CHECK(!voices.getRows()[2].visible);
    CHECK(voices.handleRowClickAt(voices.getEyeBounds(2).getCentre()));
    CHECK(eyeCalls == 1);
    CHECK(lastVisible);
    CHECK(voices.getRows()[2].id == "C"); // still last
    CHECK(!voices.isOrderPinned("C"));

    // Order pin moves C to the top; the eye state is kept.
    CHECK(voices.handleRowClickAt(voices.getPinBounds(2).getCentre()));
    CHECK(voices.getRows()[0].id == "C");
    CHECK(voices.getRows()[0].pinned);
    CHECK(voices.getRows()[1].id == "A");
    CHECK(voices.getRows()[2].id == "B");
    CHECK(voices.isOrderPinned("C"));

    // A second pin goes after the first pinned block but before unpinned;
    // pinned rows keep their original DAW relative order (B before C).
    CHECK(voices.handleRowClickAt(voices.getPinBounds(2).getCentre())); // B
    CHECK(voices.getRows()[0].id == "B");
    CHECK(voices.getRows()[1].id == "C");
    CHECK(voices.getRows()[2].id == "A");

    // Unpin C (second pinned row): B is still pinned, so the header stays B
    // and C returns to the unpinned block in DAW order (A, C).
    CHECK(voices.handleRowClickAt(voices.getPinBounds(1).getCentre()));
    CHECK(!voices.isOrderPinned("C"));
    CHECK(voices.getRows()[0].id == "B");
    CHECK(voices.getRows()[1].id == "A");
    CHECK(voices.getRows()[2].id == "C");
    // Unpin B too: original DAW order A, B, C is restored.
    CHECK(voices.handleRowClickAt(voices.getPinBounds(0).getCentre()));
    CHECK(voices.getRows()[0].id == "A");
    CHECK(voices.getRows()[1].id == "B");
    CHECK(voices.getRows()[2].id == "C");
    CHECK(voices.getRows()[2].visible == true); // eye state survived the moves

    std::printf("layers: ojo y pin independientes, pin fija arriba y vuelve al orden\n");
}

void renameAndScrollBeyondFive()
{
    TrackListPanel voices;
    voices.setSize(280, LayerRowList::getFixedHeight());
    std::vector<MainViewTrackEntry> tracks;
    for (int i = 0; i < 7; ++i)
        tracks.push_back(makeTrack(("k" + juce::String(i)).toRawUTF8(),
                                   ("Track " + juce::String(i + 1)).toRawUTF8(),
                                   kLeadColour));
    voices.setTracks(tracks, tracks[0].key);
    CHECK(voices.getRowCount() == 7);
    CHECK(voices.getRowBounds(0).getHeight() > 0);
    // The list keeps its five-row box and grows a scroll bar, not height.
    CHECK(voices.getPreferredHeight() == LayerRowList::getFixedHeight());
    CHECK(voices.getRows()[0].id == "k0");

    bool renamed = false;
    juce::String renamedKey, renamedTo;
    voices.onTrackRenamed = [&](const juce::String &key, const juce::String &name)
    { renamed = true; renamedKey = key; renamedTo = name; };
    CHECK(voices.renameRowForTest(3, "Lead"));
    CHECK(renamed);
    CHECK(renamedKey == "k3");
    CHECK(renamedTo == "Lead");
    CHECK(voices.getEffectiveName("k3") == "Lead");
    CHECK(voices.getOriginalName("k3") == "Track 4");
    CHECK(voices.getRows()[3].label == "Lead");

    // LayerRowList alone: >5 rows shows its bar and scrolls to the end.
    LayerRowList list;
    list.setRows(voices.getRows());
    list.setSize(240, LayerRowList::getFixedHeight());
    CHECK(list.isScrollBarVisible());
    list.scrollBy(10000);
    CHECK(list.getScrollOffset() == list.getContentHeight() - list.getHeight());
    std::printf("layers: renombrar y scroll solo con mas de cinco\n");
}

void guidePinsApplyLinkAndAlias()
{
    MidiGuidePanel guides;
    guides.setSize(280, guides.getPreferredHeight());
    std::vector<MidiGuidePanel::Row> rows(2);
    rows[0].label = "Lead";
    rows[0].id = "g1";
    rows[0].host = false;
    rows[0].linked = false;
    rows[1].label = "Harmony";
    rows[1].id = "g2";
    rows[1].host = false;
    rows[1].linked = true;
    rows[1].linkedVoiceName = "Harmony";
    guides.setRows(rows, 0);

    // Not host and not linked: read-only.
    CHECK(!guides.isApplyEnabled());
    CHECK(guides.getApplyDisabledReason().isNotEmpty());
    // Linked by name: Apply enabled for a guide from another track.
    CHECK(guides.handleRowClickAt(guides.getRowBounds(1).getCentre()));
    CHECK(guides.getSelectedIndex() == 1);
    CHECK(guides.isApplyEnabled());
    CHECK(guides.getApplyButtonText().contains("Harmony"));

    // Ambiguous duplicate voice names: read-only with a reason.
    rows[1].linked = false;
    rows[1].ambiguousLink = true;
    guides.setRows(rows, 1);
    CHECK(!guides.isApplyEnabled());
    CHECK(guides.getApplyDisabledReason().isNotEmpty());

    // Pinning reorders and returns to the original order; eye is separate.
    rows[1].ambiguousLink = false;
    rows[1].linked = true;
    guides.setRows(rows, 0);
    CHECK(guides.handleRowClickAt(guides.getPinBounds(1).getCentre()));
    CHECK(guides.getDisplayedRowIdsForTest() == std::vector<juce::String>({"g2", "g1"}));
    CHECK(guides.handleRowClickAt(guides.getPinBounds(0).getCentre()));
    CHECK(guides.getDisplayedRowIdsForTest() == std::vector<juce::String>({"g1", "g2"}));

    // Inline rename calls the store callback with the canonical guide index.
    int renamedIndex = -1;
    juce::String newName;
    guides.onGuideRenamed = [&](int index, const juce::String &name)
    { renamedIndex = index; newName = name; };
    CHECK(guides.renameRowForTest(0, "Principal"));
    CHECK(renamedIndex == 0);
    CHECK(newName == "Principal");

    // Six rows -> fixed list height and visible scroll bar.
    std::vector<MidiGuidePanel::Row> many;
    for (int i = 0; i < 6; ++i)
    {
        MidiGuidePanel::Row row;
        row.label = "Guide " + juce::String(i + 1);
        row.id = "g" + juce::String(i);
        row.host = true;
        many.push_back(row);
    }
    guides.setRows(many, 0);
    CHECK(guides.getListBounds().getHeight() == LayerRowList::getFixedHeight());
    CHECK(guides.isListScrollBarVisible());
    std::printf("layers: pin, alias y Aplicar ligado por nombre\n");
}

void editorLinksVoiceAndGuideNames()
{
    MainComponent mc(false);
    mc.setSize(1000, 400);
    MainComponentTestAccess access{mc};
    auto lead = makeTrack("track:Lead", "Lead", kLeadColour);
    auto harmony = makeTrack("track:Harm", "Harmony", kHarmColour);
    mc.updateTrackList({lead, harmony}, lead.key);

    // A guide owned by the Harmony track, then host track switches to Lead:
    // it is from another track (host=false), but its name matches the Harmony
    // voice, so Layers marks it linked and allows Apply.
    access.bindTrack("name:Harmony");
    GuideSource guide = makeGuide("file:linked-harmony", "Harmony");
    access.publishGuide(guide);
    access.bindTrack("name:Lead");
    access.refresh();
    auto rows = access.guideRows();
    CHECK(rows.size() == 1);
    CHECK(rows[0].host == false);
    CHECK(rows[0].linked == true);
    CHECK(rows[0].linkedTrackKey == harmony.key);

    // Renaming the voice breaks the link; renaming it back restores it.
    CHECK(access.renameTrack(1, "Coro"));
    rows = access.guideRows();
    CHECK(rows[0].linked == false);
    CHECK(access.renameTrack(1, "Harmony"));
    rows = access.guideRows();
    CHECK(rows[0].linked == true);
    std::printf("layers: renombrar voz enlaza/desenlaza la guia para Aplicar\n");
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    Localization::getInstance().setLanguage("es");
    unifiedOrderAndFixedBoxes();
    eyeAndPinAreIndependent();
    renameAndScrollBeyondFive();
    guidePinsApplyLinkAndAlias();
    editorLinksVoiceAndGuideNames();
    std::printf("LayersPanelTests passed\n");
    return 0;
}
