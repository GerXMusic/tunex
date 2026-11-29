// V2 (multi-guia, D-401/D-402): el store publica N fuentes de N pistas.
//
// Antes de V2 el store tenia UN trackKey y bindTrack() descartaba la lista al
// enlazar otra pista. Aqui se mide el registro multi-pista: buckets por pista
// duenia, union publicada, marca de anfitrion, carga de varios sidecars,
// dedupe por source_id entre pistas, visibilidad y orden por fuente y el
// permiso de aplicar. Sin UI: la vista no cambia en V2.
#include "TestAssert.h"

#include "../Source/Models/Project.h" // pulls JuceHeader first
#include "../Source/Models/DocumentMidiGuides.h"
#include "../Source/Models/MidiGuidePersistence.h"
#include "../Source/Models/MidiGuideSourceStyle.h"

#include <cstdio>
#include <string>
#include <vector>

namespace
{
GuideSource guideWith(const char* id, const char* label, const char* trackName,
                      int notes)
{
    GuideSource guide;
    guide.id = id;
    guide.label = label;
    guide.kind = "reascript";
    guide.trackName = trackName;
    guide.importedAt = "2026-11-29T00:00:00Z";
    for (int i = 0; i < notes; ++i)
    {
        GuideNote note;
        note.startQuarter = 4.0 * static_cast<double>(i);
        note.endQuarter = note.startQuarter + 1.5;
        note.pitch = 60.0f + static_cast<float>(i % 12);
        note.velocity = 0.7f;
        guide.notes.push_back(note);
    }
    return guide;
}

juce::File freshDirectory(const char* name)
{
    static const auto root =
        juce::File::getSpecialLocation(juce::File::tempDirectory)
            .getChildFile("tunex-midi-guide-multisource-" +
                          juce::String::toHexString(
                              juce::Random::getSystemRandom().nextInt64()));
    const auto dir = root.getChildFile(name);
    dir.deleteRecursively();
    dir.createDirectory();
    return dir;
}

// (a) bindTrack deja de descartar: dos pistas, union publicada, la ultima
// enlazada es el anfitrion y el orden es el de la clave del duenio.
void testUnionOfTwoTracks()
{
    DocumentMidiGuideStore store;
    CHECK(!store.bindTrack("name:A"));
    store.upsert(guideWith("reaper:{G1}:take", "Lead take", "Lead", 3));
    CHECK(store.size() == 1);

    CHECK(store.bindTrack("name:B")); // habia anfitrion
    store.upsert(guideWith("reaper:{G2}:take", "Harmony 1 take",
                           "Harmony 1", 2));
    CHECK(store.size() == 2); // antes de V2: 1 (solo la pista actual)

    const auto snapshot = store.publish();
    CHECK(snapshot->guideCount() == 2);
    CHECK(snapshot->guides[0].id == "reaper:{G1}:take");
    CHECK(snapshot->guides[0].trackKey == "name:A");
    CHECK(!snapshot->guides[0].host);
    CHECK(snapshot->guides[0].role == "lead");
    CHECK(snapshot->guides[1].id == "reaper:{G2}:take");
    CHECK(snapshot->guides[1].trackKey == "name:B");
    CHECK(snapshot->guides[1].host);
    CHECK(snapshot->guides[1].role == "harmony");
    CHECK(snapshot->totalNotes == 5);
    CHECK(snapshot->trackKey == "name:B"); // clave del anfitrion (compat)
    CHECK(store.getTrackKey() == "name:B");
    CHECK(store.at(0) == snapshot->guides[0].guide.get());
    CHECK(store.findById("reaper:{G2}:take") == store.at(1));

    // Volver a A no borra B: solo cambian las marcas de anfitrion.
    const auto generationBefore = store.generation();
    CHECK(store.bindTrack("name:A"));
    const auto rebound = store.publish();
    CHECK(rebound->guideCount() == 2);
    CHECK(rebound->guides[0].host);
    CHECK(!rebound->guides[1].host);
    CHECK(store.generation() > generationBefore);
    std::printf("union: A+B publicadas, anfitrion sigue al bind\n");
}

// (b) El bucket "" (sync en clip mode, antes de conocer la pista) se adopta en
// el primer bind y no se duplica; el historial del scan viaja con el.
// V5/D-405 §2: una guia CON `track_name` ya no cae en "" (va al bucket de su
// pista de origen; lo mide MidiGuideOwnerRoutingTests). Este caso es el limite
// documentado: JSON viejo sin `track_name`, que conserva el comportamiento
// anterior.
void testOrphanBucketIsAdoptedOnce()
{
    DocumentMidiGuideStore store;
    CHECK(store.syncLive({guideWith("reaper:{G1}:take", "Lead", "", 4)}, true));
    CHECK(store.size() == 1);
    CHECK(store.publish()->guides[0].host); // "" es el anfitrion sin pista
    CHECK(store.getLastLiveIds().size() == 1);

    CHECK(!store.bindTrack("name:X")); // primer anfitrion
    CHECK(store.size() == 1);
    const auto snapshot = store.publish();
    CHECK(snapshot->guides[0].host);
    CHECK(snapshot->guides[0].trackKey == "name:X");
    CHECK(store.getLastLiveIds().size() == 1);

    // Un segundo bind no mueve nada; la guia sigue siendo de X.
    CHECK(store.bindTrack("name:Y"));
    CHECK(store.size() == 1);
    CHECK(!store.publish()->guides[0].host);
    CHECK(store.publish()->guides[0].trackKey == "name:X");
    std::printf("orphan: adoptada una vez, no duplicada\n");
}

// (c) Sidecar por pista (D-370): enlazar dos pistas carga los dos ficheros y
// la union tiene las dos fuentes.
void testSidecarsOfSeveralTracks()
{
    MidiGuidePersistence persistence(freshDirectory("c"));
    const juce::String documentKey = "doc:multisource";

    {
        DocumentMidiGuideStore seed;
        seed.setPersistence(&persistence);
        seed.setDocumentKey(documentKey);
        seed.bindTrack("name:A");
        seed.upsert(guideWith("reaper:{G1}:take", "Lead", "Lead", 3));
    }
    {
        DocumentMidiGuideStore seed;
        seed.setPersistence(&persistence);
        seed.setDocumentKey(documentKey);
        seed.bindTrack("name:B");
        seed.upsert(guideWith("reaper:{G2}:take", "Double", "Double", 2));
    }

    DocumentMidiGuideStore store;
    store.setPersistence(&persistence);
    store.setDocumentKey(documentKey);
    store.bindTrack("name:A");
    CHECK(store.size() == 1);
    CHECK(store.isFromDisk());
    store.bindTrack("name:B");
    CHECK(store.size() == 2);
    CHECK(store.isFromDisk());
    CHECK(store.publish()->guides[1].origin == "document");
    CHECK(store.publish()->guides[1].role == "double");

    // Los dos ficheros siguen ahi (uno por pista, D-370).
    CHECK(persistence.load(documentKey, "name:A").guides.size() == 1);
    CHECK(persistence.load(documentKey, "name:B").guides.size() == 1);
    std::printf("sidecars: 2 pistas -> %d fuentes\n", store.size());
}

// (d) Dedupe entre pistas: el mismo source_id en dos sidecars es UNA guia; dos
// tomas de la misma pista son DOS guias que no se colapsan.
void testDedupeBetweenTracksAndTakes()
{
    MidiGuidePersistence persistence(freshDirectory("d"));
    const juce::String documentKey = "doc:dedupe";
    const auto shared = guideWith("reaper:{G1}:03-Lead-MIDI",
                                  "Lead 03-Lead-MIDI", "Lead", 5);

    {
        DocumentMidiGuideStore seed;
        seed.setPersistence(&persistence);
        seed.setDocumentKey(documentKey);
        seed.bindTrack("name:A");
        seed.upsert(shared);
        seed.upsert(guideWith("reaper:{G1}:04-Lead-MIDI",
                              "Lead 04-Lead-MIDI", "Lead", 2));
    }
    {
        DocumentMidiGuideStore seed;
        seed.setPersistence(&persistence);
        seed.setDocumentKey(documentKey);
        seed.bindTrack("name:B");
        seed.upsert(shared); // mismo source_id que A: el real de B2 (4 sidecars)
    }

    DocumentMidiGuideStore store;
    store.setPersistence(&persistence);
    store.setDocumentKey(documentKey);
    store.bindTrack("name:A");
    CHECK(store.size() == 2); // dos tomas de Lead
    store.bindTrack("name:B");
    CHECK(store.size() == 2); // el mismo id de B no suma una tercera
    const auto snapshot = store.publish();
    CHECK(snapshot->guideCount() == 2);
    CHECK(snapshot->totalNotes == 7); // sin duplicar la compartida
    const int sharedIndex = snapshot->indexOf("reaper:{G1}:03-Lead-MIDI");
    CHECK(sharedIndex >= 0);
    CHECK(snapshot->guides[static_cast<size_t>(sharedIndex)].host);
    CHECK(snapshot->guides[static_cast<size_t>(sharedIndex)].trackKey ==
          "name:B"); // la copia del anfitrion manda
    // Las dos tomas comparten pista de origen, rol y color; no son una.
    for (const auto& ref : snapshot->guides)
    {
        CHECK(ref.trackName == juce::String("Lead"));
        CHECK(ref.role == "lead");
        CHECK(ref.colour == snapshot->guides[0].colour);
    }
    std::printf("dedupe: 2 tomas de Lead, 1 sola guia compartida A/B\n");
}

// (e) Visibilidad por fuente (no global) y persistida en el sidecar.
void testVisibilityPerSourcePersists()
{
    MidiGuidePersistence persistence(freshDirectory("e"));
    const juce::String documentKey = "doc:visible";
    const auto lead = guideWith("reaper:{G1}:take", "Lead", "Lead", 3);
    const auto harm = guideWith("reaper:{G2}:take", "Harmony", "Harmony", 2);

    DocumentMidiGuideStore store;
    store.setPersistence(&persistence);
    store.setDocumentKey(documentKey);
    store.bindTrack("name:A");
    store.upsert(lead);
    store.upsert(harm);
    CHECK(store.publish()->guides[0].visible); // por defecto visible
    CHECK(store.publish()->guides[1].visible);

    CHECK(store.setGuideVisible("reaper:{G1}:take", false));
    const auto snapshot = store.publish();
    CHECK(!snapshot->guides[0].visible);
    CHECK(snapshot->guides[1].visible);
    CHECK(!store.setGuideVisible("reaper:{G1}:take", false)); // sin cambio

    // Persistida con el documento (D-401 §6): al reabrir sigue oculta.
    DocumentMidiGuideStore reopened;
    reopened.setPersistence(&persistence);
    reopened.setDocumentKey(documentKey);
    reopened.bindTrack("name:A");
    CHECK(reopened.size() == 2);
    const auto loaded = reopened.publish();
    const int index = loaded->indexOf("reaper:{G1}:take");
    CHECK(index >= 0);
    CHECK(!loaded->guides[static_cast<size_t>(index)].visible);
    CHECK(loaded->guides[1].visible);
    std::printf("visible: por fuente y persistida (lado sidecar)\n");
}

// (f) Orden estable: clave del duenio lexicografica; actualizar no reordena.
void testOrderIsStable()
{
    DocumentMidiGuideStore store;
    store.bindTrack("name:C");
    store.upsert(guideWith("reaper:{G3}:take", "C", "C", 1));
    store.bindTrack("name:A");
    store.upsert(guideWith("reaper:{G1}:take", "A", "A", 1));
    store.bindTrack("name:B");
    store.upsert(guideWith("reaper:{G2}:take", "B", "B", 1));

    auto snapshot = store.publish();
    CHECK(snapshot->guideCount() == 3);
    CHECK(snapshot->guides[0].trackKey == "name:A");
    CHECK(snapshot->guides[1].trackKey == "name:B");
    CHECK(snapshot->guides[2].trackKey == "name:C");
    for (int i = 0; i < snapshot->guideCount(); ++i)
        CHECK(snapshot->guides[static_cast<size_t>(i)].order == i);

    // Actualizar una guia no mueve su sitio.
    store.bindTrack("name:A");
    store.upsert(guideWith("reaper:{G1}:take", "A", "A", 4));
    snapshot = store.publish();
    CHECK(snapshot->guides[0].id == "reaper:{G1}:take");
    CHECK(snapshot->guides[0].notes == 4);
    CHECK(snapshot->guides[0].order == 0);
    std::printf("order: A,B,C estables y sin reordenar al actualizar\n");
}

// (g) Propiedad de aplicar: solo la fuente del anfitrion; el resto es solo
// lectura, y borrar tampoco sale de la pista propia.
void testApplyOwnership()
{
    DocumentMidiGuideStore store;
    store.bindTrack("name:A");
    store.upsert(guideWith("reaper:{G1}:take", "Lead", "Lead", 3));
    store.bindTrack("name:B");
    store.upsert(guideWith("reaper:{G2}:take", "Harmony", "Harmony", 2));

    const auto snapshot = store.publish();
    CHECK(!store.canApplyAt(0));
    CHECK(store.canApplyAt(1));
    CHECK(!snapshot->canApplyAt(0));
    CHECK(snapshot->canApplyAt(1));
    CHECK(!snapshot->canApplyAt(-1));
    CHECK(!snapshot->canApplyAt(2));

    // Borrar una guia de otra pista: rechazado y nada cambia.
    CHECK(!store.removeAt(0));
    CHECK(store.size() == 2);
    CHECK(store.findById("reaper:{G1}:take") != nullptr);

    // Importar va al bucket del anfitrion, nunca al de la otra pista.
    const auto added = store.upsert(
        guideWith("reaper:{G2}:second", "Harmony second", "Harmony", 1));
    CHECK(added >= 0);
    const auto after = store.publish();
    CHECK(after->guides[static_cast<size_t>(added)].trackKey == "name:B");
    CHECK(after->guides[static_cast<size_t>(added)].host);

    // Borrar la propia si funciona.
    CHECK(store.removeAt(1));
    CHECK(store.size() == 2); // 3 - 1
    CHECK(store.findById("reaper:{G2}:take") == nullptr);
    std::printf("apply: solo el anfitrion puede aplicar y borrar\n");
}
} // namespace

int main()
{
    testUnionOfTwoTracks();
    testOrphanBucketIsAdoptedOnce();
    testSidecarsOfSeveralTracks();
    testDedupeBetweenTracksAndTakes();
    testVisibilityPerSourcePersists();
    testOrderIsStable();
    testApplyOwnership();

    std::printf("MidiGuideMultiSourceTests: all checks passed\n");
    return 0;
}
