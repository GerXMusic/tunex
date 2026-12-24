// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V3 (guia MIDI, D-403): N fuentes en el mismo piano roll.
//
// Se mide:
//  - buildMidiGuideLayers(): orden de publicacion, rol/color/track_name, cap de
//    8 dibujadas, activo = fila seleccionada, visible efectivo = maestro &&
//    fuente (D-401 §6);
//  - el canvas: cada fuente visible pinta painted == in_view (regla V4b), la
//    oculta pinta 0 con in_view > 0, fuera de la ventana 0/0, y el activo va
//    encima de las otras guias con su color;
//  - el panel: aplicar/borrar solo en la duena y con motivo en las demas;
//    el ojo por fila alterna la visibilidad sin mover la seleccion.
#include "TestAssert.h"

#include "../Source/Models/Project.h" // pulls JuceHeader first
#include "../Source/Models/MidiGuideLayers.h"
#include "../Source/UI/MidiGuidePanel.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Utils/UI/Theme.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace
{
constexpr float kPps = 36.0f;
constexpr float kPpsSemitone = 10.0f;
constexpr double kScrollY = 100.0;
constexpr int kWidth = 1000;
constexpr int kHeight = 400;

const char* const kBlue = "#4E9BD6";
const char* const kOrange = "#E0A33A";
const char* const kGreen = "#7BC47F";
const char* const kRed = "#E06C75";

int frameFor(double seconds)
{
    return static_cast<int>(
        std::llround(seconds * SAMPLE_RATE / static_cast<double>(HOP_SIZE)));
}

void setLength(Project& project, double seconds)
{
    const auto frames = static_cast<size_t>(frameFor(seconds));
    project.getAudioData().sampleRate = SAMPLE_RATE;
    project.getAudioData().waveform.setSize(
        1, static_cast<int>(frames) * HOP_SIZE);
    project.getAudioData().f0.assign(frames, 220.0f);
    project.getAudioData().basePitch.assign(frames, 60.0f);
    project.getAudioData().deltaPitch.assign(frames, 0.0f);
}

// 120 bpm: one quarter is 0.5 s, so quarter = seconds * 2.
const HostTempoMap& tempo()
{
    static const HostTempoMap map = HostTempoMap::constant(120.0, 4, 4);
    return map;
}

void addSource(DocumentMidiGuides& snapshot, const std::string& id,
               const std::string& trackName, float pitch, double startSeconds,
               double endSeconds, const juce::String& role,
               const juce::String& colour, bool visible, bool host)
{
    GuideSource source;
    source.id = id;
    source.label = trackName + " take";
    source.trackName = trackName;
    source.visible = visible;
    GuideNote note;
    note.startQuarter = startSeconds * 2.0;
    note.endQuarter = endSeconds * 2.0;
    note.pitch = pitch;
    source.notes.push_back(note);

    DocumentMidiGuideRef ref;
    ref.guide = std::make_shared<const GuideSource>(std::move(source));
    ref.id = juce::String(id);
    ref.label = juce::String(trackName + " take");
    ref.notes = 1;
    ref.trackKey = midiGuideSourceTrackKey(juce::String(trackName));
    ref.trackName = juce::String(trackName);
    ref.role = role;
    ref.colour = colour;
    ref.visible = visible;
    ref.order = static_cast<int>(snapshot.guides.size());
    ref.host = host;
    snapshot.guides.push_back(std::move(ref));
}

DocumentMidiGuides threeSources()
{
    DocumentMidiGuides snapshot;
    // Time bands chosen so each source has its own screen box.
    addSource(snapshot, "reaper:{A}:take", "Lead", 60.0f, 10.0, 12.0, "lead",
              kBlue, true, true);
    addSource(snapshot, "reaper:{B}:take", "Harmony", 70.0f, 10.0, 12.0,
              "harmony", kOrange, true, false);
    addSource(snapshot, "reaper:{C}:take", "Adlib", 55.0f, 10.0, 12.0, "adlib",
              kGreen, false, false);
    return snapshot;
}

const MidiGuideLayer& layerById(const std::vector<MidiGuideLayer>& layers,
                                const char* id)
{
    for (const auto& layer : layers)
        if (layer.sourceId == id)
            return layer;
    return layers.front(); // a failed lookup is caught by the checks around it
}

const MidiGuideSourceReport* reportById(
    const std::vector<MidiGuideSourceReport>& reports, const char* id)
{
    for (const auto& report : reports)
        if (report.sourceId == id)
            return &report;
    return nullptr;
}

juce::Image paintToImage(PianoRollComponent& roll)
{
    juce::Image image(juce::Image::ARGB, roll.getWidth(), roll.getHeight(), true);
    juce::Graphics g(image);
    roll.paint(g);
    return image;
}

juce::Rectangle<int> ghostBox(const MidiGuideLayer& layer)
{
    const auto& ghost = layer.ghosts.front();
    const int left = PianoRollComponent::pianoKeysWidth +
                     static_cast<int>(std::lround(ghost.startHostSeconds * kPps));
    const int right = PianoRollComponent::pianoKeysWidth +
                      static_cast<int>(std::lround(ghost.endHostSeconds * kPps));
    const int top =
        PianoRollComponent::headerHeight +
        static_cast<int>(std::lround((MAX_MIDI_NOTE - ghost.pitch) *
                                         kPpsSemitone -
                                     kScrollY));
    return juce::Rectangle<int>(left, top, std::max(1, right - left),
                                std::max(1, static_cast<int>(kPpsSemitone)));
}

int channelDistance(juce::Colour a, juce::Colour b)
{
    const int dr = a.getRed() - b.getRed();
    const int dg = a.getGreen() - b.getGreen();
    const int db = a.getBlue() - b.getBlue();
    return dr * dr + dg * dg + db * db;
}

// Composite `colour` at `alpha` over the canvas pixel we sample as background.
juce::Colour blendOver(juce::Colour colour, juce::Colour background,
                       float alpha)
{
    return juce::Colour::fromFloatRGBA(
        colour.getFloatRed() * alpha +
            background.getFloatRed() * (1.0f - alpha),
        colour.getFloatGreen() * alpha +
            background.getFloatGreen() * (1.0f - alpha),
        colour.getFloatBlue() * alpha +
            background.getFloatBlue() * (1.0f - alpha),
        1.0f);
}

int countNear(const juce::Image& image, juce::Rectangle<int> area,
              juce::Colour wanted, int tolerance)
{
    int count = 0;
    const auto clipped =
        area.getIntersection({0, 0, image.getWidth(), image.getHeight()});
    for (int y = clipped.getY(); y < clipped.getBottom(); ++y)
        for (int x = clipped.getX(); x < clipped.getRight(); ++x)
            if (channelDistance(image.getPixelAt(x, y), wanted) <=
                tolerance * tolerance)
                ++count;
    return count;
}

void testBuildLayersOrderFlagsAndVisibility()
{
    const auto snapshot = threeSources();
    auto layers = buildMidiGuideLayers(snapshot, 1, true, tempo());

    CHECK(layers.size() == 3);
    // Publication order is kept: the panel rows and guide_debug use the same.
    CHECK(layers[0].sourceId == "reaper:{A}:take");
    CHECK(layers[1].sourceId == "reaper:{B}:take");
    CHECK(layers[2].sourceId == "reaper:{C}:take");
    CHECK(layers[0].order == 0 && layers[2].order == 2);

    // Role, origin track and colour come from the ref (D-402), untouched here.
    CHECK(layers[0].role == "lead");
    CHECK(layers[0].trackName == "Lead");
    CHECK(layers[0].trackKey == "name:Lead");
    CHECK(layers[0].colour == kBlue);
    CHECK(layers[1].colour == kOrange);
    CHECK(layers[0].host);
    CHECK(!layers[1].host && !layers[2].host);

    // Active = the selected row; visible = master && per-source.
    CHECK(!layers[0].active);
    CHECK(layers[1].active);
    CHECK(!layers[2].active);
    CHECK(layers[0].visible);
    CHECK(layers[1].visible);
    CHECK(!layers[2].visible); // the source itself is hidden
    CHECK(layers[0].drawn && layers[1].drawn && layers[2].drawn);

    // Every layer keeps its ghost in HOST seconds (120 bpm -> quarter*0.5).
    CHECK(layers.size() == 3 && layers[0].ghosts.size() == 1);
    CHECK(std::abs(layers[0].ghosts.front().startHostSeconds - 10.0) < 1.0e-9);
    CHECK(layers[0].notes == 1);

    // Master off: everything hidden, active flag untouched.
    auto masterOff = buildMidiGuideLayers(snapshot, 0, false, tempo());
    for (const auto& layer : masterOff)
        CHECK(!layer.visible);
    CHECK(masterOff[0].active);

    // A colour resolver overrides the published fallback (ARA host colour).
    auto recoloured = buildMidiGuideLayers(
        snapshot, 0, true, tempo(),
        [](const DocumentMidiGuideRef&) { return juce::String("#FFFFFF"); });
    CHECK(recoloured[0].colour == "#FFFFFF");
    CHECK(recoloured[2].colour == "#FFFFFF");
}

void testDrawCapIsEight()
{
    DocumentMidiGuides snapshot;
    for (int i = 0; i < 10; ++i)
        addSource(snapshot, "reaper:{T" + std::to_string(i) + "}:take",
                  "Lead", 60.0f, 10.0 + i, 11.0 + i, "lead", kBlue, true, true);

    const auto layers = buildMidiGuideLayers(snapshot, 0, true, tempo());
    CHECK(layers.size() == 10);
    for (int i = 0; i < 10; ++i)
        CHECK(layers[static_cast<size_t>(i)].drawn ==
              (i < kMaxDrawnMidiGuideSources));
}

void testCanvasPaintsEveryVisibleSource()
{
    juce::ScopedJuceInitialiser_GUI gui;

    Project project;
    setLength(project, 130.0);

    PianoRollComponent roll;
    roll.setSize(kWidth, kHeight);
    roll.setProject(&project);
    roll.setTimelineDisplayOffset(0.0);
    roll.setPixelsPerSecond(kPps);
    roll.setPixelsPerSemitone(kPpsSemitone);
    roll.setScrollY(kScrollY);
    roll.setScrollX(0.0);

    const auto snapshot = threeSources();
    auto layers = buildMidiGuideLayers(snapshot, 0, true, tempo());
    // The empty canvas first: the guide boxes sit on per-pitch row backgrounds,
    // so the blend has to use the pixel that background really is.
    const auto empty = paintToImage(roll);
    roll.setMidiGuideLayers(layers);
    const auto image = paintToImage(roll);

    const auto reports = roll.getMidiGuideSourceReports();
    CHECK(reports.size() == 3);
    const auto* lead = reportById(reports, "reaper:{A}:take");
    const auto* harmony = reportById(reports, "reaper:{B}:take");
    const auto* hidden = reportById(reports, "reaper:{C}:take");
    CHECK(lead != nullptr && harmony != nullptr && hidden != nullptr);
    if (lead == nullptr || harmony == nullptr || hidden == nullptr)
        return;

    // V4b: every visible source in the window has painted == in_view.
    CHECK(lead->inView > 0);
    CHECK(lead->painted == static_cast<int>(lead->inView));
    CHECK(harmony->inView > 0);
    CHECK(harmony->painted == static_cast<int>(harmony->inView));
    // Hidden source: geometry says it overlaps, the painter draws nothing.
    CHECK(hidden->inView > 0);
    CHECK(hidden->painted == 0);
    CHECK(hidden->visible == false && hidden->inView > 0);

    // Two distinct source colours are really on screen; the hidden one is not.
    const auto boxA = ghostBox(layerById(layers, "reaper:{A}:take"));
    const auto boxB = ghostBox(layerById(layers, "reaper:{B}:take"));
    const auto boxC = ghostBox(layerById(layers, "reaper:{C}:take"));
    const auto bgA = empty.getPixelAt(boxA.getX() + 3, boxA.getY() + 2);
    const auto bgB = empty.getPixelAt(boxB.getX() + 3, boxB.getY() + 2);
    const auto bgC = empty.getPixelAt(boxC.getX() + 3, boxC.getY() + 2);
    const auto blueOutline =
        blendOver(midiGuideColour(juce::String(kBlue)), bgA, 0.85f);
    const auto orangeOutline =
        blendOver(midiGuideColour(juce::String(kOrange)), bgB, 0.55f);
    const auto greenOutline =
        blendOver(midiGuideColour(juce::String(kGreen)), bgC, 0.55f);
    const int bluePixels = countNear(image, boxA, blueOutline, 12);
    const int orangePixels = countNear(image, boxB, orangeOutline, 12);
    const int greenPixels = countNear(image, boxC, greenOutline, 12);
    std::printf("layers_pixels blue=%d orange=%d hidden_green=%d\n", bluePixels,
                orangePixels, greenPixels);
    CHECK(bluePixels > 0);
    CHECK(orangePixels > 0);
    CHECK(greenPixels == 0);

    // Order: the active source is painted last. With two sources sharing the
    // same box and colour, only the active one's outline is on top.
    DocumentMidiGuides overlapping;
    addSource(overlapping, "reaper:{R}:take", "Lead", 60.0f, 10.0, 12.0,
              "lead", kRed, true, false);
    addSource(overlapping, "reaper:{B}:take", "Harmony", 60.0f, 10.0, 12.0,
              "harmony", kBlue, true, true);
    auto overlapLayers = buildMidiGuideLayers(overlapping, 1, true, tempo());
    roll.setMidiGuideLayers({});
    const auto overlapEmpty = paintToImage(roll);
    roll.setMidiGuideLayers(overlapLayers);
    const auto overlapImage = paintToImage(roll);
    const auto overlapBox = ghostBox(layerById(overlapLayers, "reaper:{B}:take"));
    const auto overlapBackground =
        overlapEmpty.getPixelAt(overlapBox.getX() + 3, overlapBox.getY() + 2);
    const auto redUnder = blendOver(midiGuideColour(juce::String(kRed)),
                                    overlapBackground, 0.55f);
    const auto blueTop = blendOver(midiGuideColour(juce::String(kBlue)),
                                   overlapBackground, 0.85f);
    const int redPixels = countNear(overlapImage, overlapBox, redUnder, 12);
    // The red source's fill sits under the active blue one, so the exact blend
    // shifts a few steps; 22 still tells it apart from the red outline.
    const int blueTopPixels = countNear(overlapImage, overlapBox, blueTop, 22);
    std::printf("layers_order red_under=%d blue_top=%d\n", redPixels,
                blueTopPixels);
    CHECK(blueTopPixels > 0);
    CHECK(redPixels == 0);

    // Master off: in_view keeps the geometry, painted drops to 0 everywhere.
    roll.setMidiGuideLayers(
        buildMidiGuideLayers(snapshot, 0, false, tempo()));
    paintToImage(roll);
    for (const auto& report : roll.getMidiGuideSourceReports())
    {
        CHECK(report.inView > 0);
        CHECK(report.painted == 0);
    }

    // Outside the visible time window: nothing in view, nothing painted.
    roll.setMidiGuideLayers(layers);
    roll.setScrollX(200.0 * kPps);
    paintToImage(roll);
    for (const auto& report : roll.getMidiGuideSourceReports())
    {
        CHECK(report.inView == 0);
        CHECK(report.painted == 0);
    }

    // The vertical fit takes the VISIBLE guides that overlap the time window.
    roll.setScrollX(0.0);
    roll.setMidiGuideLayers(
        buildMidiGuideLayers(snapshot, 0, false, tempo()));
    const auto pitchRange = roll.getMidiGuideGhostPitchRangeInVisibleTime();
    CHECK(pitchRange.first > pitchRange.second); // all hidden: no steer
}

void testGreyThemeGuideContrast()
{
    juce::ScopedJuceInitialiser_GUI gui;
    applyUiTheme(2, 1, 0, 0, 0);
    CHECK(currentThemeMode() == 2);

    Project project;
    setLength(project, 130.0);
    PianoRollComponent roll;
    roll.setSize(kWidth, kHeight);
    roll.setProject(&project);
    roll.setTimelineDisplayOffset(0.0);
    roll.setPixelsPerSecond(kPps);
    roll.setPixelsPerSemitone(kPpsSemitone);
    roll.setScrollY(kScrollY);
    roll.setScrollX(0.0);

    const auto snapshot = threeSources();
    auto layers = buildMidiGuideLayers(snapshot, 0, true, tempo());
    roll.setMidiGuideLayers(layers);
    const auto image = paintToImage(roll);

    const auto boxA = ghostBox(layerById(layers, "reaper:{A}:take"));
    const auto rawBlue = midiGuideColour(juce::String(kBlue));
    // 0.6.12: on the mid-grey canvas the raw pastel sits too close to the
    // background; the painted outline must use the lifted readable ink.
    const auto readable = ensureReadableColour(
        rawBlue, APP_COLOR_CANVAS_ROW_WHITE, 4.5f, true);
    const int readablePixels = countNear(image, boxA, readable, 12);
    const int rawPixels = countNear(image, boxA, rawBlue, 12);
    std::printf("grey_guides readable=%d raw=%d\n", readablePixels, rawPixels);
    CHECK(readable != rawBlue);
    CHECK(readablePixels > 0);

    applyUiTheme(0, 0, 0, 0, 0);
}

void testPanelRowsOwnerAndEye()
{
    juce::ScopedJuceInitialiser_GUI gui;

    MidiGuidePanel panel;
    panel.setSize(300, 500);

    std::vector<MidiGuidePanel::Row> rows(2);
    rows[0].label = "Lead  take";
    rows[0].id = "reaper:{A}:take";
    rows[0].role = "lead";
    rows[0].colour = midiGuideColour(juce::String(kBlue));
    rows[0].visible = true;
    rows[0].host = true;
    rows[1].label = "Harmony  take";
    rows[1].id = "reaper:{B}:take";
    rows[1].role = "harmony";
    rows[1].colour = midiGuideColour(juce::String(kOrange));
    rows[1].visible = true;
    rows[1].host = false;

    int selected = -1;
    int toggledIndex = -1;
    bool toggledValue = true;
    panel.onSelectionChanged = [&](int index) { selected = index; };
    panel.onGuideVisibilityToggled = [&](int index, bool visible)
    {
        toggledIndex = index;
        toggledValue = visible;
    };

    panel.setRows(rows, 0);
    CHECK(panel.getRowCount() == 2);
    CHECK(panel.isApplyEnabled());
    CHECK(panel.getApplyDisabledReason().isEmpty());

    // A row of another track: read-only, with a reason.
    panel.handleRowClickAt(panel.getRowBounds(1).getCentre());
    CHECK(panel.getSelectedIndex() == 1);
    CHECK(selected == 1);
    CHECK(!panel.isApplyEnabled());
    CHECK(panel.getApplyDisabledReason().isNotEmpty());

    // Back to the owner's row: apply enabled again.
    panel.handleRowClickAt(panel.getRowBounds(0).getCentre());
    CHECK(panel.getSelectedIndex() == 0);
    CHECK(panel.isApplyEnabled());
    CHECK(panel.getApplyDisabledReason().isEmpty());

    // Eye on row 1: flips its own visibility without moving the selection.
    CHECK(panel.isRowVisible(1));
    CHECK(panel.handleRowClickAt(panel.getEyeBounds(1).getCentre()));
    CHECK(!panel.isRowVisible(1));
    CHECK(toggledIndex == 1);
    CHECK(toggledValue == false);
    CHECK(panel.getSelectedIndex() == 0);

    // Legacy one-guide wrapper still behaves as the owner's row.
    juce::StringArray labels{"a", "b"};
    juce::StringArray ids{"id1", "id2"};
    panel.setGuides(labels, ids, 0);
    CHECK(panel.getRowCount() == 2);
    CHECK(panel.isApplyEnabled());
    CHECK(panel.getRows()[0].host);
}
} // namespace

int main()
{
    testBuildLayersOrderFlagsAndVisibility();
    testDrawCapIsEight();
    testCanvasPaintsEveryVisibleSource();
    testGreyThemeGuideContrast();
    testPanelRowsOwnerAndEye();

    std::printf("MidiGuideLayersTests passed (V3: N capas, painted == in_view)\n");
    return 0;
}
