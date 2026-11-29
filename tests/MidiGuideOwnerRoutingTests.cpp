// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// V5 (multi-guia, D-405): la guia live pertenece a su pista de ORIGEN.
//
// Medido en `Haru Teto` (TuneX sobre `Lead`, 485 notas): las guias de
// `Principal` (427) y `Armonia1` (173) entraban en el bucket del anfitrion,
// salian marcadas `host` y aplicar una melodia ajena movia las notas cantadas.
// Aqui se mide, sin host:
//  (a) syncLive reparte cada guia al bucket de su `track_name` y solo la del
//      anfitrion se puede aplicar;
//  (b) borrar una guia ajena se rechaza;
//  (c) renombrar la pista (mismo id y mismas notas) refresca: el hash cambia y
//      la guia cambia de bucket;
//  (d) quitar una guia live borra su JSON de guides/live; el de otra pista no;
//  (e) el sidecar que el sync anterior lleno con guias de otras pistas se
//      limpia y la limpieza se reporta;
//  (f) tres fuentes publicadas tienen tres colores distintos;
//  (g) JSON viejo sin `track_name` conserva el comportamiento anterior.
#include "TestAssert.h"

#include "../Source/Models/Project.h" // pulls JuceHeader first
#include "../Source/Models/DocumentMidiGuides.h"
#include "../Source/Models/MidiGuideLive.h"
#include "../Source/Models/MidiGuidePersistence.h"
#include "../Source/Models/MidiGuideSourceStyle.h"

#include <cstdio>
#include <set>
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
            .getChildFile("tunex-midi-guide-owner-" +
                          juce::String::toHexString(
                              juce::Random::getSystemRandom().nextInt64()));
    const auto dir = root.getChildFile(name);
    dir.deleteRecursively();
    dir.createDirectory();
    return dir;
}

GuideSource leadGuide()
{
    return guideWith("reaper:{GLEAD}:Lead", "Lead Lead", "Lead", 6);
}

GuideSource principalGuide()
{
    return guideWith("reaper:{GPRIN}:Principal", "Principal Principal",
                     "Principal", 9);
}

GuideSource armoniaGuide()
{
    return guideWith("reaper:{GARM}:Armonia1", "Armonia1 Armonia1", "Armonia1",
                     4);
}

int indexOfId(const DocumentMidiGuidesPtr& snapshot, const std::string& id)
{
    return snapshot != nullptr ? snapshot->indexOf(id) : -1;
}

// (a) y (b): enrutado por pista de origen y propiedad de aplicar.
void testLiveGoesToItsOriginBucket()
{
    DocumentMidiGuideStore store;
    CHECK(!store.bindTrack("name:Lead"));
    CHECK(store.syncLive({leadGuide(), principalGuide(), armoniaGuide()},
                         true));
    CHECK(store.size() == 3);

    const auto snapshot = store.publish();
    CHECK(snapshot->guideCount() == 3);

    const int leadIndex = indexOfId(snapshot, "reaper:{GLEAD}:Lead");
    const int principalIndex = indexOfId(snapshot, "reaper:{GPRIN}:Principal");
    const int armoniaIndex = indexOfId(snapshot, "reaper:{GARM}:Armonia1");
    CHECK(leadIndex >= 0);
    CHECK(principalIndex >= 0);
    CHECK(armoniaIndex >= 0);

    // Cada guia vive en el bucket de SU pista (formato `name:`, el mismo que
    // TrackIdentity), no en el del anfitrion.
    CHECK(snapshot->guides[static_cast<size_t>(leadIndex)].trackKey ==
          "name:Lead");
    CHECK(snapshot->guides[static_cast<size_t>(principalIndex)].trackKey ==
          "name:Principal");
    CHECK(snapshot->guides[static_cast<size_t>(armoniaIndex)].trackKey ==
          "name:Armonia1");

    // Solo la del anfitrion es aplicable: es el fallo grave medido.
    CHECK(snapshot->guides[static_cast<size_t>(leadIndex)].host);
    CHECK(snapshot->canApplyAt(leadIndex));
    CHECK(!snapshot->guides[static_cast<size_t>(principalIndex)].host);
    CHECK(!snapshot->canApplyAt(principalIndex));
    CHECK(!snapshot->canApplyAt(armoniaIndex));
    CHECK(store.canApplyAt(leadIndex));
    CHECK(!store.canApplyAt(principalIndex));

    // Roles de los nombres reales (D-405 §6).
    CHECK(snapshot->guides[static_cast<size_t>(principalIndex)].role == "lead");
    CHECK(snapshot->guides[static_cast<size_t>(armoniaIndex)].role ==
          "harmony");

    // Borrar una guia ajena se rechaza y no se lleva nada por delante.
    CHECK(!store.removeAt(principalIndex));
    CHECK(store.size() == 3);
    CHECK(store.findById("reaper:{GPRIN}:Principal") != nullptr);

    // Reconocer otra pista enlazada mueve la marca, no las guias.
    CHECK(store.bindTrack("name:Armonia1"));
    const auto rebound = store.publish();
    CHECK(rebound->guideCount() == 3);
    CHECK(rebound->canApplyAt(indexOfId(rebound, "reaper:{GARM}:Armonia1")));
    CHECK(!rebound->canApplyAt(indexOfId(rebound, "reaper:{GLEAD}:Lead")));
    std::printf("routing: cada guia en su pista, aplicar solo la duena\n");
}

// (g) JSON viejo (sin track_name): sigue yendo al bucket del anfitrion.
void testLegacyJsonWithoutTrackNameStaysOnHost()
{
    DocumentMidiGuideStore store;
    store.bindTrack("name:Lead");
    const auto legacy = guideWith("reaper:{GOLD}:03-Lead-MIDI", "Lead 03-Lead",
                                  "", 3);
    CHECK(store.syncLive({legacy}, true));
    const auto snapshot = store.publish();
    CHECK(snapshot->guideCount() == 1);
    CHECK(snapshot->guides[0].trackKey == "name:Lead");
    CHECK(snapshot->guides[0].host);
    std::printf("legacy: sin track_name -> bucket del anfitrion\n");
}

// (c) Renombrar la pista refresca la guia aunque las notas no cambien.
void testRenameRefreshesWithoutNoteChange()
{
    DocumentMidiGuideStore store;
    store.bindTrack("name:Lead");
    const auto before = leadGuide();
    CHECK(store.syncLive({before}, true));
    CHECK(!store.syncLive({before}, true)); // sin cambios: no refresca

    auto renamed = before;
    renamed.trackName = "Lead 2";
    renamed.label = "Lead 2 Lead";
    CHECK(midiGuideLive::contentHash(before) !=
          midiGuideLive::contentHash(renamed));
    CHECK(store.syncLive({renamed}, true));

    CHECK(store.size() == 1); // se movio, no se duplico
    const auto* at = store.findById(before.id);
    CHECK(at != nullptr);
    CHECK(at->trackName == "Lead 2");

    const auto snapshot = store.publish();
    const int index = indexOfId(snapshot, before.id);
    CHECK(index >= 0);
    CHECK(snapshot->guides[static_cast<size_t>(index)].trackKey ==
          "name:Lead 2");
    CHECK(!snapshot->guides[static_cast<size_t>(index)].host);
    CHECK(snapshot->guideCount() == 1); // el bucket viejo no la conserva

    // Solo la etiqueta tambien es un cambio (el hash la incluye).
    auto relabelled = renamed;
    relabelled.label = "Lead 2 (nuevo)";
    CHECK(midiGuideLive::contentHash(renamed) !=
          midiGuideLive::contentHash(relabelled));
    CHECK(store.syncLive({relabelled}, true));
    std::printf("rename: mismo id y notas -> bucket nuevo, sin duplicar\n");
}

// (d) Quitar una guia live borra su JSON; el de otra pista no se toca.
void testRemoveTakesTheLiveFile()
{
    const auto liveDirectory = freshDirectory("d");
    // El archivo de la guia propia y el de otra pista, como los deja el .lua.
    const auto lead = leadGuide();
    const auto principal = principalGuide();
    const auto leadFile =
        midiGuideLive::liveFileFor(liveDirectory, juce::String(lead.id));
    const auto principalFile = midiGuideLive::liveFileFor(
        liveDirectory, juce::String(principal.id));
    leadFile.replaceWithText("{\"schema\":1}");
    principalFile.replaceWithText("{\"schema\":1}");
    CHECK(leadFile.existsAsFile());
    CHECK(principalFile.existsAsFile());

    DocumentMidiGuideStore store;
    store.setLiveDirectory(liveDirectory);
    store.bindTrack("name:Lead");
    CHECK(store.syncLive({lead, principal}, true));

    // Otra pista: ni se borra del store ni del disco.
    CHECK(!store.removeAt(indexOfId(store.publish(),
                                    "reaper:{GPRIN}:Principal")));
    CHECK(principalFile.existsAsFile());

    // La propia: se va del store y del disco (si no, el siguiente scan la
    // traia de vuelta).
    CHECK(store.removeAt(indexOfId(store.publish(),
                                   "reaper:{GLEAD}:Lead")));
    CHECK(!leadFile.existsAsFile());
    CHECK(principalFile.existsAsFile());
    CHECK(store.size() == 1);
    CHECK(store.findById("reaper:{GLEAD}:Lead") == nullptr);

    // Y el siguiente scan no la resucita: el archivo ya no esta.
    CHECK(!store.syncLive({principal}, true));
    CHECK(store.size() == 1);
    std::printf("remove: archivo live borrado, el de otra pista intacto\n");
}

// (d2) JSON viejo sin track_name: se trata como del anfitrion y su archivo
// tambien se borra (lo documento D-405 §4: no hay dueno que comparar).
void testRemoveLegacyLiveFile()
{
    const auto liveDirectory = freshDirectory("d2");
    auto legacy = guideWith("reaper:{GOLD}:03-Lead-MIDI", "Lead 03-Lead", "", 2);
    const auto file =
        midiGuideLive::liveFileFor(liveDirectory, juce::String(legacy.id));
    file.replaceWithText("{\"schema\":1}");

    DocumentMidiGuideStore store;
    store.setLiveDirectory(liveDirectory);
    store.bindTrack("name:Lead");
    CHECK(store.syncLive({legacy}, true));
    CHECK(store.removeAt(0));
    CHECK(!file.existsAsFile());
    std::printf("remove: JSON viejo tambien se borra\n");
}

// (e) El sidecar que el sync anterior lleno con guias de otras pistas se
// limpia al repararlas el scan, y queda reportado.
void testMisroutedSidecarIsCleaned()
{
    MidiGuidePersistence persistence(freshDirectory("e"));
    const juce::String documentKey = "doc:owner-routing";
    const auto lead = leadGuide();
    const auto principal = principalGuide();

    // Estado pre-V5 medido: `name:Lead` con la guia de Principal dentro.
    CHECK(persistence.save(documentKey, "name:Lead", {lead, principal}));

    DocumentMidiGuideStore store;
    store.setPersistence(&persistence);
    store.setDocumentKey(documentKey);
    store.bindTrack("name:Lead");
    CHECK(store.isFromDisk());
    CHECK(store.size() == 2);

    // El scan trae las dos: cada una vuelve a su bucket.
    CHECK(store.syncLive({lead, principal}, true));
    const auto snapshot = store.publish();
    CHECK(snapshot->guideCount() == 2);
    const int principalIndex = indexOfId(snapshot, principal.id);
    CHECK(principalIndex >= 0);
    CHECK(snapshot->guides[static_cast<size_t>(principalIndex)].trackKey ==
          "name:Principal");
    CHECK(!snapshot->canApplyAt(principalIndex));

    // La limpieza se reporta (guide_debug la publica).
    const auto& pruned = store.getLastPrunedLiveIds();
    CHECK(pruned.size() == 1);
    CHECK(pruned[0] == principal.id);

    // Y el sidecar del anfitrion ya no lleva la guia ajena; la duena tiene el
    // suyo.
    const auto leadSidecar = persistence.load(documentKey, "name:Lead");
    CHECK(leadSidecar.usable());
    CHECK(leadSidecar.guides.size() == 1);
    CHECK(leadSidecar.guides[0].id == lead.id);
    const auto principalSidecar =
        persistence.load(documentKey, "name:Principal");
    CHECK(principalSidecar.usable());
    CHECK(principalSidecar.guides.size() == 1);
    CHECK(principalSidecar.guides[0].id == principal.id);
    std::printf("migracion: sidecar del anfitrion limpio y reportado\n");
}

// (f) Tres fuentes publicadas, tres colores distintos: la paleta va por orden
// estable y no por hash (D-405 §5).
void testThreeSourcesHaveThreeColours()
{
    DocumentMidiGuideStore store;
    store.bindTrack("name:Lead");
    CHECK(store.syncLive({principalGuide(), armoniaGuide(), leadGuide()},
                         true));

    const auto snapshot = store.publish();
    CHECK(snapshot->guideCount() == 3);
    std::set<std::string> colours;
    std::set<std::string> identities;
    for (const auto& ref : snapshot->guides)
    {
        colours.insert(ref.colour.toStdString());
        identities.insert(ref.trackName.toStdString());
    }
    CHECK(identities.size() == 3);
    CHECK(colours.size() == 3);
    for (const auto& ref : snapshot->guides)
        CHECK(midiGuideSource::palette().contains(ref.colour));

    // Estable: republicar el mismo conjunto da los mismos colores.
    const auto again = store.publish();
    for (size_t i = 0; i < snapshot->guides.size(); ++i)
        CHECK(again->guides[i].colour == snapshot->guides[i].colour);
    std::printf("colour: 3 fuentes -> 3 colores distintos\n");
}
} // namespace

int main()
{
    testLiveGoesToItsOriginBucket();
    testLegacyJsonWithoutTrackNameStaysOnHost();
    testRenameRefreshesWithoutNoteChange();
    testRemoveTakesTheLiveFile();
    testRemoveLegacyLiveFile();
    testMisroutedSidecarIsCleaned();
    testThreeSourcesHaveThreeColours();

    std::printf("MidiGuideOwnerRoutingTests: all checks passed\n");
    return 0;
}
