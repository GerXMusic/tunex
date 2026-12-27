// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V9 (guia MIDI, D-411): las guias se guardan DENTRO del proyecto.
//
// El documento ARA es lo que el host guarda con el .rpp. Alli viaja el estado
// de las guias, y `guides\live` queda como canal de entrega del .lua, no como
// almacen. Aqui se mide, sin host ARA:
//  (a) ida y vuelta: el blob que se guarda vuelve con las mismas filas, pistas,
//      ordinales, visibilidad, rol, color y notas exactas (bit a bit);
//  (b) aislamiento A/B: restaurar A no trae B, y abrir B sin guias no adopta la
//      carpeta live de A;
//  (c) migracion: un documento vacio adopta una entrega fresca del .lua, una
//      sola vez (un marcador viejo ya no entra);
//  (d) la guia guardada gana a un live de la MISMA pista (sin fila duplicada);
//  (e) una fila por pista y precedencia companion > reaper > file entre fuentes
//      live; un .mid importado conserva su fila (0.6.6);
//  (f) un proyecto guardado sin guias (lista vacia) no adopta live ajeno;
//  (g) el formato se rechaza entero cuando no es su version.
//  (i) borrar una guia con su pista en el proyecto se queda borrado al
//      reabrir: se purga el id de todos los buckets y la seccion v5 manda
//      sobre la cache `midiGuides` (un archivo anterior a v5 si migra).
#include "TestAssert.h"

#include "../Source/Models/Project.h" // pulls JuceHeader first
#include "../Source/Models/DocumentMidiGuides.h"
#include "../Source/Models/MidiGuideDocumentState.h"
#include "../Source/Models/MidiGuideJson.h"

#include <cstdio>
#include <string>
#include <vector>

namespace
{
constexpr int kLeadNotes = 111;
constexpr const char* kProjectA = "{PROJ-A}";
constexpr const char* kProjectB = "{PROJ-B}";

// Una guia con forma de live real: el id es la pista (reaper:<GUID>) y la nota
// lleva fracciones, para que la ida y vuelta se mida exacta.
GuideSource makeGuide(const std::string& id, const std::string& trackName,
                      int ordinal, const std::string& projectId, int notes)
{
    GuideSource guide;
    guide.id = id;
    guide.label = trackName;
    guide.kind = id.rfind("companion:", 0) == 0 ? "companion" : "reascript";
    guide.importedAt = "2026-11-30T10:00:00Z";
    guide.trackName = trackName;
    guide.projectId = projectId;
    guide.projectName = projectId == kProjectA ? "A" : "B";
    guide.trackOrdinal = ordinal;
    guide.visible = true;
    const double span = 150.7 - 31.3;
    guide.notes.reserve(static_cast<std::size_t>(notes));
    for (int i = 0; i < notes; ++i)
    {
        GuideNote note;
        note.startQuarter =
            31.3 + span * static_cast<double>(i) / static_cast<double>(notes);
        note.endQuarter = note.startQuarter + 0.7123456789;
        note.pitch = 53.25f + static_cast<float>(i % 22) * 0.5f;
        note.velocity = 0.8f;
        guide.notes.push_back(note);
    }
    return guide;
}

// Dos pistas de A, publicadas al reves de su orden en el DAW: la fila debe
// salir ordenada por ordinal (D-410) y el color/rol viajan con la pista.
std::vector<GuideSource> projectAGuides()
{
    return {
        makeGuide("reaper:{LEAD-A}", "Lead", 2, kProjectA, kLeadNotes),
        makeGuide("reaper:{HARM-A}", "Harm", 1, kProjectA, 40),
    };
}

std::vector<GuideSource> projectBGuides()
{
    return {makeGuide("reaper:{LEAD-B}", "Lead", 1, kProjectB, 17)};
}

// Comprueba fila a fila lo que se publica: id, pista, origen, rol, color,
// visibilidad, ordinal y notas. Es la igualdad que pide G-V9 ("mismas filas y
// notas"), no solo el tamano.
bool samePublishedRows(const DocumentMidiGuidesPtr& a,
                       const DocumentMidiGuidesPtr& b)
{
    if (a == nullptr || b == nullptr)
        return a == b;
    if (a->guideCount() != b->guideCount())
        return false;
    for (int i = 0; i < a->guideCount(); ++i)
    {
        const auto& left = a->guides[static_cast<std::size_t>(i)];
        const auto& right = b->guides[static_cast<std::size_t>(i)];
        if (left.id != right.id || left.label != right.label ||
            left.sourceOrigin != right.sourceOrigin ||
            left.trackKey != right.trackKey ||
            left.trackName != right.trackName || left.role != right.role ||
            left.colour != right.colour || left.visible != right.visible ||
            left.order != right.order || left.projectId != right.projectId ||
            left.trackOrdinal != right.trackOrdinal ||
            left.host != right.host || left.notes != right.notes)
            return false;
        const auto* guideA = a->guideAt(i);
        const auto* guideB = b->guideAt(i);
        if (guideA == nullptr || guideB == nullptr ||
            guideA->notes.size() != guideB->notes.size())
            return false;
        for (std::size_t n = 0; n < guideA->notes.size(); ++n)
        {
            // Exacto: el render no puede derivar unas muestras por reabrir.
            if (guideA->notes[n].startQuarter != guideB->notes[n].startQuarter ||
                guideA->notes[n].endQuarter != guideB->notes[n].endQuarter ||
                guideA->notes[n].pitch != guideB->notes[n].pitch ||
                guideA->notes[n].velocity != guideB->notes[n].velocity)
                return false;
        }
    }
    return true;
}

// Store de un documento, como lo deja el controlador ARA: dueno del documento,
// momento de apertura y carpeta live con su marca.
void openDocument(DocumentMidiGuideStore& store, juce::int64 openedAtMs)
{
    store.setDocumentTruthOnly(true);
    store.setDocumentOpenedAt(openedAtMs);
}

// Publica A en un store y devuelve su blob, como haria doStoreObjectsToStream.
juce::String storeProjectA(DocumentMidiGuideStore& store)
{
    openDocument(store, 1000);
    store.bindTrack("name:Lead");
    store.setLiveProject(kProjectA, 2000); // entrega fresca
    CHECK(store.syncLive(projectAGuides(), true));
    const auto snapshot = store.publish();
    CHECK(snapshot->guideCount() == 2);
    // Orden del DAW: Harm (1) antes que Lead (2).
    CHECK(snapshot->guides[0].trackName == "Harm");
    CHECK(snapshot->guides[1].trackName == "Lead");
    CHECK(snapshot->guides[1].host);
    CHECK(!snapshot->guides[0].host);
    return store.serializeDocumentState();
}

// (a) Ida y vuelta exacta del estado guardado en el proyecto.
void testRoundTripKeepsRowsAndNotes()
{
    DocumentMidiGuideStore original;
    const auto blob = storeProjectA(original);
    CHECK(blob.contains("\"format\": 2"));
    CHECK(blob.contains("\"projectId\": \"{PROJ-A}\""));
    CHECK(blob.contains("\"trackKey\": \"name:Lead\""));

    DocumentMidiGuideStore reopened;
    openDocument(reopened, 5000);
    reopened.restoreDocumentState(blob);
    CHECK(reopened.hasDocumentState());
    CHECK(reopened.getDocumentProjectId() == kProjectA);
    reopened.bindTrack("name:Lead");

    const auto before = original.publish();
    const auto after = reopened.publish();
    CHECK(after->guideCount() == before->guideCount());
    CHECK(samePublishedRows(before, after));

    // Guardar otra vez el estado restaurado y volver a restaurarlo: el archivo
    // es estable (segunda ida y vuelta identica), sin duplicar filas.
    const auto blob2 = reopened.serializeDocumentState();
    DocumentMidiGuideStore again;
    openDocument(again, 8000);
    again.restoreDocumentState(blob2);
    again.bindTrack("name:Lead");
    CHECK(samePublishedRows(after, again.publish()));
    CHECK(again.serializeDocumentState() == blob2);
}

// (b) Aislamiento A/B: el estado de A no trae B, y abrir B (sin guias) no
// adopta la carpeta live de A aunque siga en disco.
void testProjectsDoNotLeak()
{
    DocumentMidiGuideStore a;
    const auto blobA = storeProjectA(a);

    DocumentMidiGuideStore b;
    openDocument(b, 9000);
    b.restoreDocumentState({}); // B: el proyecto abierto no tiene guias
    b.bindTrack("name:Lead");
    // La carpeta live sigue siendo la de A, y project.json es anterior a la
    // apertura de B: es la del proyecto anterior, no una entrega para B.
    b.setLiveProject(kProjectA, 3000);
    CHECK(!b.syncLive(projectAGuides(), true));
    CHECK(b.publish()->guideCount() == 0);

    // Y restaurar A en B no es posible: el blob es el de A, se aplica tal cual.
    DocumentMidiGuideStore c;
    openDocument(c, 12000);
    c.restoreDocumentState(blobA);
    c.bindTrack("name:Lead");
    const auto rows = c.publish();
    CHECK(rows->guideCount() == 2);
    CHECK(rows->guides[0].projectId == kProjectA);
    for (const auto& ref : rows->guides)
        CHECK(ref.projectId != kProjectB);
}

// C1 controls: V9's freshness is enough to admit A into TWO open documents.
// Characterise the legacy path; a new delivery protocol must reject this in B.
void testLegacyFreshDeliveryCanReachTwoOpenDocuments()
{
    DocumentMidiGuideStore a;
    DocumentMidiGuideStore b;
    openDocument(a, 1000);
    openDocument(b, 1100);
    a.bindTrack("name:Lead");
    b.bindTrack("name:Lead");
    for (auto* store : {&a, &b})
    {
        store->setLiveProject(kProjectA, 1200);
        CHECK(store->syncLive(projectAGuides(), true));
        CHECK(store->publish()->indexOf("reaper:{LEAD-A}") >= 0);
    }
}

void testLegacyPrecedenceCollapsesHomonyms()
{
    DocumentMidiGuideStore store;
    openDocument(store, 1000);
    store.bindTrack("name:Lead");
    store.setLiveProject(kProjectA, 2000);
    const auto script = makeGuide("reaper:{LEAD-A}", "Lead", 1, kProjectA, 4);
    const auto otherTrack = makeGuide("companion:{LEAD-C}", "Lead", 2, kProjectA, 2);
    CHECK(store.syncLive({script, otherTrack}, true));
    const auto rows = store.publish();
    CHECK(rows->guideCount() == 1);
    CHECK(rows->indexOf(script.id) < 0); // different GUID, lost via the name key
    CHECK(rows->indexOf(otherTrack.id) >= 0);
}

void testSnapshotReplacementAndEmptyRoundTrip()
{
    DocumentMidiGuideStore store;
    openDocument(store, 1000);
    store.bindTrack("name:Lead");
    store.setLiveProject(kProjectA, 2000);
    auto capture = makeGuide("companion:{LEAD-A}", "Lead", 1, kProjectA, 4);
    CHECK(store.syncLive({capture}, true));
    const auto first = store.publish();
    CHECK(first->guideAt(0)->notes.size() == 4);

    capture.notes = {{2.0, 3.0, 71.0f, 0.8f}};
    CHECK(store.syncLive({capture}, true));
    const auto second = store.publish();
    CHECK(second->guideCount() == 1);
    CHECK(second->guideAt(0)->notes.size() == 1);
    CHECK(second->guideAt(0)->notes[0].pitch == 71.0f);
    CHECK(first->guideAt(0)->notes.size() == 4);

    capture.notes.clear();
    CHECK(store.syncLive({capture}, true));
    CHECK(store.publish()->guideAt(0)->notes.empty());

    DocumentMidiGuideStore reopened;
    reopened.restoreDocumentState(store.serializeDocumentState());
    const auto rows = reopened.publish();
    CHECK(rows->guideCount() == 1);
    CHECK(rows->indexOf(capture.id) == 0);
    CHECK(rows->guideAt(0)->notes.empty());
}

juce::String verifiedCommit(const juce::String& session, const juce::String& guid,
                            const juce::String& instance, int revision,
                            const GuideSource& guide)
{
    using midiGuideJson::quoted;
    return "{\"format\":1,\"operation\":\"commit\",\"session\":" + quoted(session) +
           ",\"trackGuid\":" + quoted(guid) + ",\"instance\":" + quoted(instance) +
           ",\"revision\":" + juce::String(revision) +
           ",\"guide\":" + midiGuideJson::guideEntry(guide) + "}";
}

void testVerifiedCommitIsScopedAndRankedPerGuid()
{
    const juce::String leftGuid("{A95E553D-25E2-4C69-9EE0-405C11115B01}");
    const juce::String rightGuid("{FCAB553D-25E2-4C69-9EE0-405C11115B02}");
    const juce::String owner("reaper-track:" + leftGuid);
    DocumentMidiGuideStore a;
    DocumentMidiGuideStore b;
    openDocument(a, 1000);
    openDocument(b, 1000);
    a.setVerifiedGuideSession("A/open-1");
    b.setVerifiedGuideSession("B/open-1");
    a.bindTrack(owner);
    b.bindTrack(owner); // a copy of A can have the same GUIDs
    auto capture = makeGuide(("companion:" + leftGuid).toStdString(), "Coros", 1, kProjectA, 4);
    auto lua = makeGuide(("reaper:" + leftGuid).toStdString(), "Coros", 1, kProjectA, 8);
    const auto other = makeGuide(("reaper:" + rightGuid).toStdString(), "Coros", 2, kProjectA, 3);
    const auto first = verifiedCommit("A/open-1", leftGuid, "capture-A", 1, capture);
    CHECK(!b.acceptVerifiedGuideCommit(first, leftGuid));
    b.setLiveProject(kProjectA, 2000); // freshness cannot authorise the old path
    CHECK(!b.syncLive({capture, lua}, true));
    CHECK(b.publish()->guideCount() == 0);
    CHECK(!a.acceptVerifiedGuideCommit(first, rightGuid));
    CHECK(!a.acceptVerifiedGuideCommit(first, "Coros"));
    CHECK(!a.acceptVerifiedGuideCommit(first.replace("\"format\":1", "\"format\":2"), leftGuid));
    CHECK(!a.acceptVerifiedGuideCommit(first.replace("\"operation\":\"commit\"",
                                                    "\"operation\":\"presence\""), leftGuid));
    CHECK(!a.acceptVerifiedGuideCommit(first.dropLastCharacters(3), leftGuid));
    CHECK(a.publish()->guideCount() == 0);

    // The same precedence applies when the .lua row was saved before verified
    // delivery existed, under a name that has since changed.
    DocumentMidiGuideStore v9;
    v9.bindTrack("name:Nombre anterior");
    CHECK(v9.upsert(lua, "document") == 0);
    v9.restoreDocumentState(v9.serializeDocumentState(), true);
    v9.setVerifiedGuideSession("A/open-1");
    CHECK(v9.acceptVerifiedGuideCommit(first, leftGuid));
    CHECK(v9.publish()->guideCount() == 1);
    CHECK(v9.publish()->indexOf(capture.id) == 0);
    v9.bindTrack("name:Coros");
    CHECK(!v9.canApplyAt(0)); // display name cannot stand in for a Cockos GUID
    CHECK(!v9.removeAt(0));
    v9.bindTrack("reaper-track:" + rightGuid);
    CHECK(!v9.canApplyAt(0));
    v9.bindTrack(owner);
    CHECK(v9.canApplyAt(0));
    v9.bindTrack({});
    CHECK(!v9.canApplyAt(0));
    CHECK(!v9.removeAt(0));
    Project removedClip;
    v9.observeProjects({&removedClip});
    CHECK(!v9.releaseProject(&removedClip));
    CHECK(v9.publish()->guideCount() == 1);
    CHECK(!v9.acceptVerifiedGuideCommit(first, leftGuid));
    v9.bindTrack(owner);
    CHECK(v9.canApplyAt(0));

    auto file = makeGuide("file:local", "Coros", 1, kProjectA, 1);
    file.kind = "file";
    CHECK(a.upsert(file) == 0);
    CHECK(a.acceptVerifiedGuideCommit(verifiedCommit("A/open-1", leftGuid, "lua-A", 1, lua),
                                      leftGuid));
    // 0.6.6: a file guide keeps its own row while the live guide of the track
    // publishes beside it, so the file row is first and the live row second.
    {
        const auto rows = a.publish();
        CHECK(rows->guideCount() == 2);
        CHECK(rows->indexOf(file.id) == 0);
        CHECK(rows->indexOf(lua.id) == 1);
    }
    CHECK(a.acceptVerifiedGuideCommit(first, leftGuid));
    CHECK(a.acceptVerifiedGuideCommit(verifiedCommit("A/open-1", rightGuid, "lua-A", 1, other),
                                      rightGuid));
    const auto original = a.publish();
    CHECK(original->guideCount() == 3);
    CHECK(original->indexOf(file.id) == 0);
    CHECK(original->indexOf(capture.id) == 1);
    CHECK(original->indexOf(other.id) == 2);
    CHECK(original->canApplyAt(0));
    CHECK(original->canApplyAt(1));
    CHECK(!original->canApplyAt(2));

    capture.notes = {{2.0, 3.0, 71.0f, 0.8f}};
    CHECK(a.acceptVerifiedGuideCommit(verifiedCommit("A/open-1", leftGuid, "capture-A", 2, capture),
                                      leftGuid));
    CHECK(a.publish()->guideAt(1)->notes.size() == 1);
    CHECK(a.publish()->guideAt(1)->notes[0].pitch == 71.0f);
    CHECK(original->guideAt(1)->notes.size() == 4);
    auto duplicateInstance = capture;
    duplicateInstance.notes = {{4.0, 5.0, 73.0f, 0.8f}};
    CHECK(a.acceptVerifiedGuideCommit(
        verifiedCommit("A/open-1", leftGuid, "another-instance", 1, duplicateInstance), leftGuid));
    CHECK(a.publish()->guideCount() == 3);
    CHECK(a.publish()->guideAt(1)->notes.size() == 1);
    CHECK(a.publish()->guideAt(1)->notes[0].pitch == 73.0f);
    const auto pitchField = ", " + midiGuideJson::number(71.0) + ",";
    const auto malformed = verifiedCommit("A/open-1", leftGuid, "capture-A", 3, capture)
                               .replace(pitchField, ", null,");
    CHECK(!a.acceptVerifiedGuideCommit(malformed, leftGuid));
    CHECK(a.publish()->guideAt(1)->notes[0].pitch == 73.0f);

    capture.notes.clear();
    const auto empty = verifiedCommit("A/open-1", leftGuid, "capture-A", 3, capture);
    CHECK(a.acceptVerifiedGuideCommit(empty, leftGuid));
    CHECK(a.publish()->guideAt(1)->notes.empty());
    DocumentMidiGuideStore reopened;
    reopened.restoreDocumentState(a.serializeDocumentState(), true);
    reopened.setVerifiedGuideSession("A/open-2");
    reopened.bindTrack(owner);
    CHECK(!reopened.acceptVerifiedGuideCommit(empty, leftGuid));
    CHECK(reopened.publish()->guideCount() == 3);
    CHECK(reopened.publish()->guideAt(1)->notes.empty());

    CHECK(a.removeAt(1));
    CHECK(!a.acceptVerifiedGuideCommit(empty, leftGuid));
    CHECK(a.publish()->guideCount() == 1); // no resurrection through file/.lua
    CHECK(a.publish()->indexOf(other.id) == 0);
    reopened.restoreDocumentState(a.serializeDocumentState(), true);
    CHECK(!reopened.acceptVerifiedGuideCommit(empty, leftGuid)); // restore revokes session
    CHECK(reopened.publish()->guideCount() == 1);
}

// (c) Migracion / entrega: un documento vacio adopta una entrega FRESCA del
// .lua; el marcador viejo (otra sesion, otro proyecto) no entra.
void testMigrationOnlyFromAFreshDelivery()
{
    DocumentMidiGuideStore fresh;
    openDocument(fresh, 1000);
    fresh.bindTrack("name:Lead");
    fresh.setLiveProject(kProjectA, 2500); // el .lua corrio despues de abrir
    CHECK(fresh.syncLive(projectAGuides(), true));
    CHECK(fresh.publish()->guideCount() == 2);

    // Reabrir sin guardar: project.json ya es anterior a la apertura; no hay
    // estado en el proyecto, asi que no se adopta nada.
    DocumentMidiGuideStore reopened;
    openDocument(reopened, 6000);
    reopened.restoreDocumentState({});
    reopened.bindTrack("name:Lead");
    reopened.setLiveProject(kProjectA, 2500);
    CHECK(!reopened.syncLive(projectAGuides(), true));
    CHECK(reopened.publish()->guideCount() == 0);

    // Si el usuario vuelve a correr el .lua, la entrega es fresca y entra.
    reopened.setLiveProject(kProjectA, 7000);
    CHECK(reopened.syncLive(projectAGuides(), true));
    CHECK(reopened.publish()->guideCount() == 2);
}

// (d) La guia guardada es la fila de su pista: un live de la misma pista con
// otro id (una build vieja, otro fichero) no la sustituye ni anade fila.
void testStoredGuideWinsOverLiveOfSameTrack()
{
    DocumentMidiGuideStore a;
    const auto blobA = storeProjectA(a);

    DocumentMidiGuideStore reopened;
    openDocument(reopened, 5000);
    reopened.restoreDocumentState(blobA);
    reopened.bindTrack("name:Lead");
    // Entrega fresca del mismo proyecto, pero la pista Lead llega como
    // `companion:` (mayor precedencia): la guardada sigue siendo la fila.
    reopened.setLiveProject(kProjectA, 6000);
    auto live = projectAGuides();
    live[0].id = "companion:{LEAD-COMPANION}";
    live[0].kind = "companion";
    live[0].notes.resize(9);
    reopened.syncLive(live, true);

    const auto rows = reopened.publish();
    CHECK(rows->guideCount() == 2);
    const int lead = rows->indexOf("reaper:{LEAD-A}");
    CHECK(lead >= 0);
    CHECK(rows->guides[static_cast<std::size_t>(lead)].sourceOrigin == "reaper");
    CHECK(rows->indexOf("companion:{LEAD-COMPANION}") < 0);
    CHECK(rows->guides[static_cast<std::size_t>(lead)].notes == kLeadNotes);
}

// (e) Una fila por pista y precedencia companion > reaper > file cuando el
// documento aun no tiene estado (entrega fresca de varias fuentes).
void testOneRowPerTrackAndPrecedence()
{
    DocumentMidiGuideStore store;
    openDocument(store, 1000);
    store.bindTrack("name:Lead");
    store.setLiveProject(kProjectA, 2000);
    auto live = projectAGuides();
    auto companion = makeGuide("companion:{LEAD-A}", "Lead", 2, kProjectA, 12);
    auto file = makeGuide("file:abc", "Lead", 2, kProjectA, 5);
    file.kind = "file";
    live.push_back(companion);
    live.push_back(file);
    CHECK(store.syncLive(live, true));

    // A .mid import of the same name keeps its own row (0.6.6); live sources
    // of the track still collapse by precedence.
    const auto rows = store.publish();
    CHECK(rows->guideCount() == 3);
    CHECK(rows->indexOf("companion:{LEAD-A}") >= 0);
    CHECK(rows->indexOf("reaper:{LEAD-A}") < 0);
    CHECK(rows->indexOf("file:abc") >= 0);
    const int lead = rows->indexOf("companion:{LEAD-A}");
    CHECK(rows->guides[static_cast<std::size_t>(lead)].sourceOrigin ==
          "companion");
}

// (f) Un proyecto guardado sin guias (lista vacia explicita) no adopta live
// ajeno; el blob vacio es un documento valido con cero filas.
void testSavedWithoutGuidesIsAnEmptyList()
{
    DocumentMidiGuideStore saved;
    openDocument(saved, 1000);
    saved.bindTrack("name:Lead");
    const auto emptyBlob = saved.serializeDocumentState();
    CHECK(emptyBlob.contains("\"guides\": []"));
    CHECK(emptyBlob.contains("\"projectId\": \"\""));

    DocumentMidiGuideStore reopened;
    openDocument(reopened, 5000);
    reopened.restoreDocumentState(emptyBlob);
    reopened.bindTrack("name:Lead");
    reopened.setLiveProject(kProjectB, 4000); // carpeta de B, anterior
    CHECK(!reopened.syncLive(projectBGuides(), true));
    CHECK(reopened.publish()->guideCount() == 0);
    CHECK(reopened.getDocumentProjectId().isEmpty());

    // Sin marca (carpeta de antes de V8) tampoco es una entrega: no hay
    // proyecto con el que comparar.
    DocumentMidiGuideStore noMarker;
    openDocument(noMarker, 5000);
    noMarker.restoreDocumentState({});
    noMarker.bindTrack("name:Lead");
    noMarker.setLiveProject(kProjectA, 0);
    CHECK(!noMarker.syncLive(projectAGuides(), true));
    CHECK(noMarker.publish()->guideCount() == 0);
}

// (g) El formato no se interpreta a medias: otra version se rechaza entera y
// deja el documento vacio (nunca adopta live para "recuperar").
void testWrongFormatIsRejectedWhole()
{
    auto text = midiGuideDocument::serialize([] {
        midiGuideDocument::State state;
        state.projectId = kProjectA;
        midiGuideDocument::Record record;
        record.trackKey = "name:Lead";
        record.origin = "document";
        record.guide = makeGuide("reaper:{LEAD-A}", "Lead", 2, kProjectA, 4);
        state.records.push_back(std::move(record));
        return state;
    }());
    midiGuideDocument::State parsedOk;
    juce::String whyOk;
    CHECK(midiGuideDocument::parse(text, parsedOk, whyOk));
    CHECK(parsedOk.records.size() == 1);
    CHECK(parsedOk.records[0].trackKey == "name:Lead");
    auto future = text.replace("\"format\": 2", "\"format\": 3");
    midiGuideDocument::State parsed;
    juce::String why;
    CHECK(!midiGuideDocument::parse(future, parsed, why));

    DocumentMidiGuideStore store;
    openDocument(store, 5000);
    store.restoreDocumentState(future); // rechazado: documento vacio + aviso
    CHECK(store.publish()->guideCount() == 0);
    CHECK(store.takePersistenceWarning().contains("document guides rejected"));
}

// (h) El restore del host puede APLAZAR la seccion: stageDocumentState no
// publica nada hasta que el estado se usa (publish/serialize), que es lo que
// deja el callback de restauracion sin tocar el documento (medido en REAPER:
// publicar una fila dentro del callback impedia restaurar el proyecto).
void testStagedStateAppliesOnFirstUse()
{
    DocumentMidiGuideStore original;
    const auto blob = storeProjectA(original);

    DocumentMidiGuideStore staged;
    openDocument(staged, 5000);
    staged.stageDocumentState(blob);
    CHECK(staged.hasDocumentState());
    CHECK(staged.generation() == 0); // nada publicado todavia
    CHECK(staged.getDocumentProjectId().isEmpty());

    staged.bindTrack("name:Lead");
    const auto observed = staged.publish();
    CHECK(observed->guideCount() == 2);
    CHECK(observed->guides[0].trackName == "Harm");
    CHECK(observed->guides[1].trackName == "Lead");
    CHECK(staged.getDocumentProjectId() == kProjectA);
    // La seccion guardada tras aplicar conserva las dos filas y el proyecto.
    midiGuideDocument::State saved;
    juce::String why;
    CHECK(midiGuideDocument::parse(staged.serializeDocumentState(), saved, why));
    CHECK(saved.projectId == kProjectA);
    CHECK(saved.records.size() == 2);
    CHECK(saved.records[0].trackKey == "name:Harm");
    CHECK(saved.records[1].trackKey == "name:Lead");
    // Aplicado una sola vez: publicar otra vez no duplica.
    CHECK(staged.publish()->guideCount() == 2);
}

// (i) Borrar una guia con su pista TODAVIA en el proyecto tiene que quedarse
// borrada al guardar y reabrir. Medido en REAPER (12/2026): la fila volvia.
// Dos caminos de resurreccion, uno por defensa:
//  1) el mismo id en dos buckets (la sincronizacion anterior a V5 dejaba una
//     copia en el bucket del anfitrion): serializeDocumentState escribe TODOS
//     los buckets, asi que la copia superviviente reescribia la fila;
//  2) la seccion v5 del archivo es la verdad aunque venga vacia: la cache
//     `midiGuides` del Project no se vuelve a importar (solo migra un archivo
//     anterior a v5, que no tiene seccion).
void testRemovalSticksAcrossReopen()
{
    // Documento con el id de Harm en su pista Y en el bucket del anfitrion.
    midiGuideDocument::State duplicated;
    duplicated.projectId = kProjectA;
    for (const juce::String& trackKey :
         {juce::String("name:Harm"), juce::String("name:Lead")})
    {
        midiGuideDocument::Record record;
        record.trackKey = trackKey;
        record.origin = "document";
        record.guide = makeGuide("reaper:{HARM-A}", "Harm", 1, kProjectA, 40);
        duplicated.records.push_back(std::move(record));
    }
    midiGuideDocument::Record leadRecord;
    leadRecord.trackKey = "name:Lead";
    leadRecord.origin = "document";
    leadRecord.guide = makeGuide("reaper:{LEAD-A}", "Lead", 2, kProjectA,
                                 kLeadNotes);
    duplicated.records.push_back(std::move(leadRecord));

    DocumentMidiGuideStore store;
    openDocument(store, 5000);
    store.restoreDocumentState(midiGuideDocument::serialize(duplicated), true);
    store.bindTrack("name:Lead");
    auto rows = store.publish();
    CHECK(rows->guideCount() == 2); // una fila por id, no tres
    CHECK(rows->indexOf("reaper:{HARM-A}") >= 0);

    // Borrar la duplicada deja la otra intacta y borra las DOS copias.
    CHECK(store.removeAt(rows->indexOf("reaper:{HARM-A}")));
    rows = store.publish();
    CHECK(rows->guideCount() == 1);
    CHECK(rows->indexOf("reaper:{LEAD-A}") >= 0);

    midiGuideDocument::State saved;
    juce::String why;
    CHECK(midiGuideDocument::parse(store.serializeDocumentState(), saved, why));
    CHECK(saved.records.size() == 1);
    CHECK(saved.records[0].guide.id == "reaper:{LEAD-A}");

    // Borrar la ultima deja una seccion v5 valida y vacia.
    CHECK(store.removeAt(0));
    const auto emptySection = store.serializeDocumentState();
    CHECK(midiGuideDocument::parse(emptySection, saved, why));
    CHECK(saved.records.empty());

    // Reabrir con la cache vieja del Project (que sigue llevando las dos): la
    // seccion v5 presente manda y el cache no se importa.
    Project stale;
    stale.getMidiGuides() = projectAGuides();
    DocumentMidiGuideStore reopened;
    openDocument(reopened, 9000);
    reopened.observeProjects({&stale});
    reopened.restoreDocumentState(emptySection, true);
    reopened.bindTrack("name:Lead");
    CHECK(!reopened.importFromProject(stale));
    CHECK(reopened.publish()->guideCount() == 0);

    // Control: un archivo SIN seccion (anterior a v5) si migra el cache una vez,
    // que es el camino de actualizacion que no se puede perder.
    DocumentMidiGuideStore legacy;
    openDocument(legacy, 9000);
    legacy.observeProjects({&stale});
    legacy.restoreDocumentState(juce::String(), false);
    legacy.bindTrack("name:Lead");
    CHECK(legacy.publish()->guideCount() == 2); // migracion del cache

    std::printf("removal: la fila borrada no vuelve al reabrir (v5 manda)\n");
}

} // namespace

int main()
{
    testRoundTripKeepsRowsAndNotes();
    testProjectsDoNotLeak();
    testLegacyFreshDeliveryCanReachTwoOpenDocuments();
    testLegacyPrecedenceCollapsesHomonyms();
    testSnapshotReplacementAndEmptyRoundTrip();
    testVerifiedCommitIsScopedAndRankedPerGuid();
    testMigrationOnlyFromAFreshDelivery();
    testStoredGuideWinsOverLiveOfSameTrack();
    testOneRowPerTrackAndPrecedence();
    testSavedWithoutGuidesIsAnEmptyList();
    testWrongFormatIsRejectedWhole();
    testStagedStateAppliesOnFirstUse();
    testRemovalSticksAcrossReopen();
    std::printf("MidiGuideDocumentStateTests: all checks passed\n");
    return 0;
}
