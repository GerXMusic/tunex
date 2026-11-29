// V2 (multi-guia, D-401/D-402): compatibilidad de fuentes y contrato de ejes.
//
// Un JSON live VIEJO (sin `track_name`) sigue entrando: el rol cae a la
// etiqueta y el color a la parte de pista de `source_id`. Un sidecar viejo (sin
// `visible`) carga con `visible=true`. Los campos informativos que el emisor
// podria anadir (`project_name`/`project_path`) se ignoran: la identidad de
// proyecto sigue siendo la huella de audio del plugin.
//
// Y el contrato de siempre: la guia vive en host-seconds; el canvas la pasa a
// project-seconds con el offset de la vista, y el recorte por ventana se mide
// en project-seconds.
#include "TestAssert.h"

#include "../Source/Models/DocumentMidiGuides.h"
#include "../Source/Models/MidiGuideGhosts.h"
#include "../Source/Models/MidiGuideImporter.h"
#include "../Source/Models/MidiGuidePersistence.h"
#include "../Source/Models/MidiGuideSourceStyle.h"

#include <cstdio>
#include <fstream>
#include <string>

namespace
{
const char* kGuid = "reaper:{5F05AA6E-2AF4-4B34-B772-7C516AD5476C}";

std::string fixturePath(const char* name)
{
    std::string path = __FILE__;
    const std::size_t slash = path.find_last_of("/\\");
    return path.substr(0, slash) + "/fixtures/" + name;
}

// JSON live viejo, tal como lo escribian las builds de R10/D-363: sin
// track_name, con track_id, y con los campos que el parser ignora.
void testOldLiveJsonIsStillAccepted()
{
    const juce::File file(fixturePath("midi_guide_live_legacy.json"));
    CHECK(file.existsAsFile());

    GuideSource source;
    juce::String error;
    const bool ok = MidiGuideImporter::importJsonFile(file, source, error);
    CHECK(ok);
    CHECK(error.isEmpty());
    CHECK(source.id == std::string(kGuid) + ":03-Lead-MIDI");
    CHECK(source.label == "Lead 03-Lead-MIDI");
    CHECK(source.kind == "reascript");
    CHECK(source.trackName.empty()); // no traia el campo
    CHECK(source.visible);
    CHECK(source.notes.size() == 3);
    CHECK(source.importedAt == "2026-11-27T13:38:01Z");

    // Rol y clave de origen derivados sin track_name (D-401 §3).
    CHECK(midiGuideSource::roleFor(source) == "lead");
    CHECK(midiGuideSource::trackKeyFor(source).isEmpty());
    CHECK(midiGuideSource::colourForSourceId(juce::String(source.id)) ==
          midiGuideSource::colourForSourceId(juce::String(source.id) +
                                             ":otra-toma"));
    std::printf("legacy live: 3 notas, rol %s\n",
                midiGuideSource::roleFor(source).toRawUTF8());
}

// JSON nuevo: `track_name` se lee, manda el rol, y los campos de proyecto
// (informativos) no cambian la identidad ni rompen el parseo.
void testNewLiveJsonCarriesTrackName()
{
    const auto text = juce::String(
        "{\"schema\": 1, "
        "\"source_id\": \"reaper:{AAAAAAAA-0000-0000-0000-000000000001}:take\", "
        "\"label\": \"Voz 2 take\", \"track_name\": \"Harmony 2\", "
        "\"project_name\": \"Love like you\", "
        "\"project_path\": \"C:/tmp/Love like you.rpp\", "
        "\"track_id\": \"{AAAAAAAA-0000-0000-0000-000000000001}\", "
        "\"take\": \"take\", \"kind\": \"reascript\", "
        "\"created_utc\": \"2026-11-29T12:00:00Z\", "
        "\"notes\": [[0.0, 1.0, 60, 0.8]]}");

    juce::var json;
    CHECK(juce::JSON::parse(text, json).wasOk());
    GuideSource source;
    juce::String error;
    CHECK(MidiGuideImporter::fromJson(json, source, error));
    CHECK(source.trackName == "Harmony 2");
    CHECK(source.kind == "reascript");
    CHECK(source.notes.size() == 1);
    CHECK(midiGuideSource::roleFor(source) == "harmony");
    CHECK(midiGuideSource::trackKeyFor(source) == "name:Harmony 2");

    // El rol del nombre de origen manda sobre el de la etiqueta: si la etiqueta
    // dijera "Lead", sigue siendo harmony (el origen manda, D-401 §4).
    source.label = "Lead take";
    CHECK(midiGuideSource::roleFor(source) == "harmony");
    std::printf("new live: track_name manda el rol\n");
}

// Sidecar viejo (D-370) sin `visible` ni `trackName`: carga con los valores por
// defecto y la guia sigue siendo aplicable (es del anfitrion).
void testOldSidecarDefaultsAreCompatible()
{
    const auto directory =
        juce::File::getSpecialLocation(juce::File::tempDirectory)
            .getChildFile("tunex-midi-guide-legacy-sidecar-" +
                          juce::String::toHexString(
                              juce::Random::getSystemRandom().nextInt64()));
    directory.createDirectory();
    MidiGuidePersistence persistence(directory);

    const juce::String documentKey = "doc:legacy";
    const juce::String trackKey = "name:Lead";
    const auto file = persistence.fileFor(trackKey);
    file.getParentDirectory().createDirectory();
    file.replaceWithText(
        juce::String("{\"format\": 1, \"projectKey\": \"") + documentKey +
        "\", \"trackKey\": \"" + trackKey +
        "\", \"guides\": [{\"id\": \"reaper:{G}:03-Lead-MIDI\", "
        "\"label\": \"Lead 03-Lead-MIDI\", \"kind\": \"reascript\", "
        "\"importedAt\": \"2026-11-27T13:38:01Z\", "
        "\"notes\": [[0.0, 1.0, 60, 0.8], [1.0, 2.0, 62, 0.8]]}]}");

    const auto loaded = persistence.load(documentKey, trackKey);
    CHECK(loaded.usable());
    CHECK(loaded.guides.size() == 1);
    CHECK(loaded.guides.front().trackName.empty());
    CHECK(loaded.guides.front().visible); // ausente = visible (D-401 §6)

    DocumentMidiGuideStore store;
    store.setPersistence(&persistence);
    store.setDocumentKey(documentKey);
    store.bindTrack(trackKey);
    CHECK(store.isFromDisk());
    CHECK(store.size() == 1);
    const auto snapshot = store.publish();
    CHECK(snapshot->guides[0].visible);
    CHECK(snapshot->guides[0].host);
    CHECK(snapshot->guides[0].role == "lead"); // rol desde la etiqueta
    CHECK(snapshot->totalNotes == 2);
    std::printf("legacy sidecar: visible=true, rol %s\n",
                snapshot->guides[0].role.toRawUTF8());
}

// Ejes: host-seconds -> project-seconds con el offset, y recorte por ventana.
// Dos fuentes de dos pistas no cambian el contrato; cada una se recorta igual.
void testHostToProjectWindowContract()
{
    const auto tempo = HostTempoMap::constant(120.0, 4, 4); // q * 0.5 s

    GuideSource early;
    early.id = "reaper:{G1}:take";
    early.label = "Lead";
    early.trackName = "Lead";
    early.notes.push_back({0.0, 4.0, 60.0f, 0.8f});   // host 0.0 - 2.0 s
    early.notes.push_back({4.0, 8.0, 62.0f, 0.8f});   // host 2.0 - 4.0 s

    GuideSource late = early;
    late.id = "reaper:{G2}:take";
    late.label = "Double";
    late.trackName = "Double";
    late.notes.clear();
    late.notes.push_back({20.0, 24.0, 64.0f, 0.8f}); // host 10.0 - 12.0 s

    const auto earlyGhosts = midiGuideGhostsFor(early, tempo);
    const auto lateGhosts = midiGuideGhostsFor(late, tempo);
    CHECK(earlyGhosts.size() == 2);
    CHECK(lateGhosts.size() == 1);
    CHECK(earlyGhosts.front().startHostSeconds == 0.0);
    CHECK(earlyGhosts.back().endHostSeconds == 4.0);
    CHECK(lateGhosts.front().startHostSeconds == 10.0);

    // project = host - offset (5.0 s en esta vista).
    MidiGuideGhostLayer layer;
    layer.set(earlyGhosts);
    CHECK(midiGuideGhostProjectSeconds(earlyGhosts[1].startHostSeconds, 5.0) ==
          -3.0);
    CHECK(countMidiGuideGhostsInProjectWindow(layer, -5.0, 0.0, 5.0) == 2);
    CHECK(countMidiGuideGhostsInProjectWindow(layer, 0.0, 5.0, 5.0) == 0);

    layer.set(lateGhosts);
    CHECK(countMidiGuideGhostsInProjectWindow(layer, 4.0, 8.0, 5.0) == 1);
    CHECK(countMidiGuideGhostsInProjectWindow(layer, 0.0, 4.0, 5.0) == 0);
    std::printf("axes: host->project con offset y recorte por ventana\n");
}
} // namespace

int main()
{
    testOldLiveJsonIsStillAccepted();
    testNewLiveJsonCarriesTrackName();
    testOldSidecarDefaultsAreCompatible();
    testHostToProjectWindowContract();

    std::printf("MidiGuideLegacySourceTests: all checks passed\n");
    return 0;
}
