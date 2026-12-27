// V7 (guia por pista, D-406): la unidad de una guia es la PISTA.
//
// Antes de V7 el id llevaba la toma (`reaper:<GUID>:<take>`), asi que un autor
// que parte una guia en items espaciados producia una fila por item. Aqui se
// mide, sin host y sin GUI:
//  (a) dos items con hueco -> una guia y las notas de los dos (total = suma);
//  (b) partir o mover no cambia el id ni el contenido -> una sola fila;
//  (c) nota duplicada exacta -> una sola nota (el final mas largo gana);
//  (d) item/nota muteados no entran (contrato del JSON y del ReaScript);
//  (e) el fichero viejo por item se retira cuando llega el de pista;
//  (f) el id no lleva posicion;
//  (g) los nombres reales (Harm 1, Harm 2, Low Harm, High Harm) son harmony;
//  (h) companion > reaper > file entre fuentes live; un .mid importado conserva
//      su fila y el modelo publica `sourceOrigin` para que el companero enchufe
//      sin reescribir nada.
#include "TestAssert.h"

#include "../Source/Models/DocumentMidiGuides.h"
#include "../Source/Models/MidiGuideLive.h"
#include "../Source/Models/MidiGuideSourceStyle.h"

#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace
{
constexpr const char* kGuid = "{7B2C0D11-0000-4000-8000-TUNEXV70001}";
constexpr const char* kTrackName = "Lead";

GuideNote note(double start, double end, float pitch)
{
    GuideNote n;
    n.startQuarter = start;
    n.endQuarter = end;
    n.pitch = pitch;
    n.velocity = 0.8f;
    return n;
}

juce::File freshDirectory(const juce::String& name)
{
    auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                   .getChildFile("tunex-midi-guide-track-" +
                                 juce::String::toHexString(
                                     juce::Random::getSystemRandom().nextInt64()))
                   .getChildFile(name);
    dir.deleteRecursively();
    dir.createDirectory();
    return dir;
}

juce::String notesJson(const std::vector<GuideNote>& notes)
{
    juce::StringArray parts;
    for (const auto& n : notes)
    {
        juce::String one;
        one << "[" << juce::String(n.startQuarter, 9) << ","
            << juce::String(n.endQuarter, 9) << ","
            << juce::String(static_cast<int>(std::llround(n.pitch))) << ","
            << juce::String(n.velocity, 5) << "]";
        parts.add(one);
    }
    return "[" + parts.joinIntoString(",") + "]";
}

// Exactly what the ReaScript writes for one track: one JSON, one id.
juce::File writeTrackGuide(const juce::File& directory,
                           const juce::String& sourceId,
                           const juce::String& trackName,
                           const std::vector<GuideNote>& notes)
{
    const auto file = midiGuideLive::liveFileFor(directory, sourceId);
    juce::String text;
    text << "{\n  \"schema\": 1,\n  \"source_id\": \"" << sourceId
         << "\",\n  \"label\": \"" << trackName << "\",\n"
         << "  \"track_name\": \"" << trackName << "\",\n"
         << "  \"track_id\": \"" << kGuid << "\",\n  \"take\": \"\",\n"
         << "  \"kind\": \"reascript\",\n  \"host\": \"REAPER\",\n"
         << "  \"created_utc\": \"2026-11-29T12:00:00Z\",\n  \"notes\": "
         << notesJson(notes) << "\n}\n";
    file.replaceWithText(text);
    return file;
}

GuideSource trackGuide(int noteCount, double firstStart, const char* trackName,
                       const char* id = nullptr)
{
    GuideSource guide;
    guide.id = id != nullptr
                   ? std::string(id)
                   : midiGuideLive::stableSourceId(kGuid).toStdString();
    guide.label = trackName;
    guide.kind = "reascript";
    guide.trackName = trackName;
    guide.importedAt = "2026-11-29T12:00:00Z";
    for (int i = 0; i < noteCount; ++i)
    {
        guide.notes.push_back(
            note(firstStart + static_cast<double>(i),
                 firstStart + static_cast<double>(i) + 0.5,
                 60.0f + static_cast<float>(i)));
    }
    return guide;
}

// (a) Dos items con un hueco entre ellos: UNA guia con las notas de los dos.
void testTwoItemsWithGapAreOneGuide()
{
    const auto dir = freshDirectory("a");
    const auto id = midiGuideLive::stableSourceId(kGuid);
    CHECK(midiGuideLive::isTrackLevelReaperSourceId(id));

    // Item 1: compases 0..3. Item 2: compases 8..10 (el hueco no aporta).
    std::vector<GuideNote> item1 = {note(0.0, 1.0, 60.0f),
                                    note(1.0, 2.0, 62.0f),
                                    note(2.0, 3.0, 64.0f)};
    std::vector<GuideNote> item2 = {note(8.0, 9.5, 67.0f), note(9.5, 10.0, 65.0f)};
    std::vector<GuideNote> both = item1;
    both.insert(both.end(), item2.begin(), item2.end());
    writeTrackGuide(dir, id, kTrackName, both);

    midiGuideLive::LiveDirectoryScanner scanner;
    const auto scan = scanner.scan(dir);
    CHECK(scan.directoryExists);
    CHECK(scan.guides.size() == 1);
    CHECK(scan.guides.front().notes.size() == item1.size() + item2.size());

    DocumentMidiGuideStore store;
    CHECK(store.syncLive(scan.guides, true));
    CHECK(store.size() == 1);
    const auto snapshot = store.publish();
    CHECK(snapshot->guideCount() == 1);
    CHECK(snapshot->totalNotes == 5); // suma de items, no el item mas largo
    CHECK(snapshot->guides.front().id == id);
    CHECK(snapshot->guides.front().sourceOrigin == "reaper");
    std::printf("agregacion: 3+2 notas de 2 items con hueco -> %d\n",
                snapshot->totalNotes);
}

// (b) Partir el item o moverlo no cambia el id ni el contenido: una fila.
void testSplitAndMoveKeepIdAndContent()
{
    const auto dir = freshDirectory("b");
    const auto id = midiGuideLive::stableSourceId(kGuid);
    const std::vector<GuideNote> notes = {note(0.0, 1.0, 60.0f),
                                          note(4.0, 5.0, 62.0f)};
    auto file = writeTrackGuide(dir, id, kTrackName, notes);

    DocumentMidiGuideStore store;
    midiGuideLive::LiveDirectoryScanner scanner;
    store.syncLive(scanner.scan(dir).guides, true);
    CHECK(store.size() == 1);
    const auto before = midiGuideLive::contentHash(*store.at(0));

    // A split writes the same note list again, to the same path (the name comes
    // from the id, never from a position); the second item moves in time but
    // its notes are already in project quarters.
    const auto moved = writeTrackGuide(dir, id, kTrackName, notes);
    CHECK(moved.getFullPathName() == file.getFullPathName());
    file = moved;
    file.setLastModificationTime(juce::Time::getCurrentTime());
    const auto again = scanner.scan(dir);
    CHECK(again.guides.size() == 1);
    CHECK(!store.syncLive(again.guides, true)); // mismo contenido: sin cambio
    CHECK(store.size() == 1);
    CHECK(midiGuideLive::contentHash(*store.at(0)) == before);

    // Old per-item files of the same track land on a DIFFERENT path, so the
    // track id is the only one that can ever be "the" guide of the track.
    const auto perItem = midiGuideLive::stableSourceId(kGuid, "Lead take");
    CHECK(midiGuideLive::liveFileFor(dir, perItem).getFullPathName() !=
          file.getFullPathName());
    std::printf("partir/mover: mismo id, mismo hash, una sola fila\n");
}

// (c) Un duplicado exacto (dos items solapados) es una nota; gana el final
// mas largo, igual que GuideSource::normalise().
void testExactDuplicateIsOneNote()
{
    const auto dir = freshDirectory("c");
    const auto id = midiGuideLive::stableSourceId(kGuid);
    std::vector<GuideNote> notes = {note(0.0, 1.0, 60.0f),
                                    note(0.0, 2.0, 60.0f), // same start+pitch
                                    note(4.0, 5.0, 62.0f)};
    writeTrackGuide(dir, id, kTrackName, notes);

    midiGuideLive::LiveDirectoryScanner scanner;
    const auto scan = scanner.scan(dir);
    CHECK(scan.guides.size() == 1);
    CHECK(scan.guides.front().notes.size() == 2);
    CHECK(scan.guides.front().notes.front().endQuarter == 2.0); // longest wins
    std::printf("duplicado exacto: 3 notas escritas -> %d\n",
                static_cast<int>(scan.guides.front().notes.size()));
}

// (d) Contrato: el JSON del ReaScript no lleva items ni notas muteados, y el
// script los filtra (contrato estatico del fichero que se envia a REAPER).
void testMutedItemAndNoteStayOutOfTheGuide()
{
    const auto dir = freshDirectory("d");
    const auto id = midiGuideLive::stableSourceId(kGuid);
    // What the script writes for a track whose item 2 is muted and one note of
    // item 1 is muted: the two audible notes only.
    writeTrackGuide(dir, id, kTrackName,
                    {note(0.0, 1.0, 60.0f), note(2.0, 3.0, 64.0f)});

    midiGuideLive::LiveDirectoryScanner scanner;
    const auto scan = scanner.scan(dir);
    CHECK(scan.guides.size() == 1);
    CHECK(scan.guides.front().notes.size() == 2);

#ifdef TUNEX_REPO_DIR
    const auto script = juce::File(TUNEX_REPO_DIR)
                            .getChildFile("tools/reaper/tunex_send_midi_guide.lua");
    CHECK(script.existsAsFile());
    const auto text = script.loadFileAsString();
    // Un item ya no es la unidad: la pista es.
    CHECK(!text.contains("GetSelectedMediaItem"));
    CHECK(text.contains("GetSelectedTrack"));
    CHECK(text.contains("CountTrackMediaItems"));
    // Muteados: item (B_MUTE), toma y nota.
    CHECK(text.contains("B_MUTE"));
    CHECK(text.contains("if muted then"));
    // Un id por pista, sin toma y sin posicion.
    CHECK(text.contains("reaper:\" .. trackGuid"));
    // Limpieza de los ficheros viejos por item de la MISMA pista.
    CHECK(text.contains("removeOtherGuidesOfTrack"));
    CHECK(text.contains("reaper:\" .. trackGuid"));
    // V8/D-409-D-410: identidad del proyecto en el estado del proyecto, purga
    // del resto de proyectos y orden de pista en el JSON.
    CHECK(text.contains("SetProjExtState"));
    CHECK(text.contains("GetProjExtState"));
    CHECK(text.contains("reaper.genGuid"));
    CHECK(text.contains("purgeForeignGuides"));
    CHECK(text.contains("project.json"));
    CHECK(text.contains("\"project_id\""));
    CHECK(text.contains("\"project_name\""));
    CHECK(text.contains("\"project_path\""));
    CHECK(text.contains("\"track_ordinal\""));
    std::printf("muteados: contrato del JSON y del .lua OK\n");
#else
    std::printf("muteados: contrato del JSON OK (sin TUNEX_REPO_DIR)\n");
#endif
}

// (e) V8/D-409 §4: el id por item ya no se conserva "para no perder notas". El
// escaner lo descarta (contador `obsolete`), y el store no lo publica ni aunque
// sea el unico de su pista; queda la guia de pista.
void testLegacyPerItemGuideIsRetired()
{
    const auto dir = freshDirectory("e");
    const auto perItem = midiGuideLive::stableSourceId(kGuid, "Lead take");
    const auto trackLevel = midiGuideLive::stableSourceId(kGuid);
    writeTrackGuide(dir, perItem, kTrackName, {note(0.0, 1.0, 60.0f),
                                               note(1.0, 2.0, 62.0f)});
    writeTrackGuide(dir, trackLevel, kTrackName,
                    {note(0.0, 1.0, 60.0f), note(1.0, 2.0, 62.0f),
                     note(4.0, 5.0, 64.0f)});

    midiGuideLive::LiveDirectoryScanner scanner;
    const auto scan = scanner.scan(dir);
    CHECK(scan.guides.size() == 1);
    CHECK(scan.guides.front().id == trackLevel.toStdString());
    CHECK(scan.obsolete == 1);
    CHECK(scan.superseded == 0);
    // El escaner no borra el fichero del usuario: lo retira de la publicacion.
    // Borrarlo es del .lua (removeOtherGuidesOfTrack), que lo mide (d).
    CHECK(midiGuideLive::liveFileFor(dir, perItem).existsAsFile());

    DocumentMidiGuideStore store;
    store.bindTrack(std::string("name:") + kTrackName);
    // Un sidecar viejo puede traer el id por item: no es una fila, ni solo ni
    // acompanado (V8).
    store.syncLive({trackGuide(2, 0.0, kTrackName, perItem.toRawUTF8())}, false);
    CHECK(store.size() == 0);
    CHECK(store.findById(perItem.toStdString()) != nullptr); // sigue en el store

    store.syncLive(scan.guides, true);
    CHECK(store.size() == 1);
    CHECK(store.findById(trackLevel.toStdString()) != nullptr);
    const auto& retired = store.getLastSupersededLiveIds();
    CHECK(retired.size() == 1);
    CHECK(retired.front() == perItem.toStdString());
    CHECK(store.publish()->guides.front().id == trackLevel);
    CHECK(store.publish()->guides.front().notes == 3);
    std::printf("migracion: id por item descartado, queda el de pista\n");
}

// (f) El id de pista no lleva posicion ni toma.
void testTrackIdHasNoPosition()
{
    const auto id = midiGuideLive::stableSourceId(kGuid);
    CHECK(id == juce::String("reaper:") + kGuid);
    CHECK(!id.contains("13.704"));
    CHECK(id.indexOfChar(':') == 6);
    CHECK(id.indexOfChar(7, ':') < 0); // exactly two fields
    CHECK(midiGuideLive::trackGuidOfReaperSourceId(id) == kGuid);

    // The old shapes are still understood (a project whose script was not
    // re-run keeps working) and the pre-R10 positional one is still ignored.
    const auto oldPerItem = juce::String("reaper:") + kGuid + ":Lead";
    CHECK(!midiGuideLive::isTrackLevelReaperSourceId(oldPerItem));
    CHECK(midiGuideLive::trackGuidOfReaperSourceId(oldPerItem) == kGuid);
    CHECK(!midiGuideLive::isLegacyReaperSourceId(oldPerItem));
    CHECK(midiGuideLive::isLegacyReaperSourceId(juce::String("reaper:") + kGuid +
                                                ":13.704374:Lead"));
    CHECK(midiGuideLive::trackGuidOfReaperSourceId("file:abc").isEmpty());
    CHECK(!midiGuideLive::isTrackLevelReaperSourceId("reaper:"));
    std::printf("id: reaper:<GUID>, sin toma ni posicion\n");
}

// (g) Los cuatro nombres reales son harmony; la pista (no el rol) los distingue.
void testRealHarmonyNames()
{
    CHECK(midiGuideSource::roleForName("Harm 1") == "harmony");
    CHECK(midiGuideSource::roleForName("Harm 2") == "harmony");
    CHECK(midiGuideSource::roleForName("Low Harm") == "harmony");
    CHECK(midiGuideSource::roleForName("High Harm") == "harmony");
    CHECK(midiGuideSource::roleForName("Lead") == "lead");
    CHECK(midiGuideSource::roleForName("Doubler") == "double");

    // Dos harms son DOS pistas (dos identidades, dos colores), no una.
    DocumentMidiGuideStore store;
    store.bindTrack("name:Lead");
    store.upsert(trackGuide(3, 0.0, "Harm 1", "reaper:{HARM1}"), "live");
    store.upsert(trackGuide(2, 0.0, "Harm 2", "reaper:{HARM2}"), "live");
    const auto snapshot = store.publish();
    CHECK(snapshot->guideCount() == 2);
    CHECK(snapshot->totalNotes == 5);
    CHECK(snapshot->guides[0].role == "harmony");
    CHECK(snapshot->guides[1].role == "harmony");
    CHECK(snapshot->guides[0].colour != snapshot->guides[1].colour);
    std::printf("roles: Harm 1/Harm 2/Low Harm/High Harm -> harmony, 2 filas\n");
}

// (h) Un origen por pista: companion > reaper > file. El modelo expone el
// origen publicado.
void testOneOriginPerTrackByPrecedence()
{
    DocumentMidiGuideStore store;
    store.bindTrack(std::string("name:") + kTrackName);

    auto fromReaper = trackGuide(5, 0.0, kTrackName);
    CHECK(store.upsert(fromReaper, "live") >= 0);
    CHECK(store.publish()->guides.front().sourceOrigin == "reaper");

    // The same track from a .mid export keeps its own row (0.6.6): a file id
    // names its own source/track/channel and is not collapsed into the live one.
    auto fromFile = trackGuide(3, 0.0, kTrackName, "file:abc123");
    fromFile.kind = "file";
    store.upsert(fromFile, "file");
    CHECK(store.size() == 2);
    CHECK(store.publish()->guideCount() == 2);
    CHECK(store.publish()->indexOf(fromReaper.id) == 0);
    CHECK(store.publish()->indexOf(fromFile.id) == 1);
    CHECK(store.publish()->guides.front().notes == 5);

    // The companion wins over the live reaper source; the file row stays.
    auto fromCompanion = trackGuide(7, 0.0, kTrackName, "companion:{C0M1}");
    fromCompanion.kind = "companion";
    CHECK(store.upsert(fromCompanion, "live") >= 0);
    auto snapshot = store.publish();
    CHECK(snapshot->guideCount() == 2);
    const int companionIndex = snapshot->indexOf(fromCompanion.id);
    const int fileIndex = snapshot->indexOf(fromFile.id);
    CHECK(companionIndex >= 0);
    CHECK(fileIndex >= 0);
    CHECK(snapshot->indexOf(fromReaper.id) < 0);
    CHECK(snapshot->guides[static_cast<std::size_t>(companionIndex)].sourceOrigin ==
          "companion");
    CHECK(snapshot->guides[static_cast<std::size_t>(fileIndex)].notes == 3);
    CHECK(snapshot->totalNotes == 10);

    // Without the companion the reaper guide is the row again (nothing lost).
    CHECK(store.removeAt(companionIndex));
    snapshot = store.publish();
    CHECK(snapshot->guideCount() == 2);
    const int reaperIndex = snapshot->indexOf(fromReaper.id);
    CHECK(reaperIndex >= 0);
    CHECK(snapshot->indexOf(fromFile.id) >= 0);
    CHECK(snapshot->guides[static_cast<std::size_t>(reaperIndex)].sourceOrigin ==
          "reaper");
    CHECK(snapshot->guides[static_cast<std::size_t>(reaperIndex)].notes == 5);
    std::printf("origen: companion > reaper > file, una fila; origen publicado\n");
}
} // namespace

int main()
{
    testTwoItemsWithGapAreOneGuide();
    testSplitAndMoveKeepIdAndContent();
    testExactDuplicateIsOneNote();
    testMutedItemAndNoteStayOutOfTheGuide();
    testLegacyPerItemGuideIsRetired();
    testTrackIdHasNoPosition();
    testRealHarmonyNames();
    testOneOriginPerTrackByPrecedence();

    std::printf("MidiGuideTrackSourceTests: all checks passed\n");
    return 0;
}
