// D-417: lectura de la toma MIDI para "Importar del proyecto".
// Misma regla que tools/reaper/tunex_send_midi_guide.lua: notas silenciadas
// fuera, orden por inicio/altura y duplicado por inicio (6 decimales) + altura
// conservando el fin mayor. La conversion PPQ -> cuartos la aporta el host.
#include "TestAssert.h"

#include "../Source/Models/MidiGuideProjectImport.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

namespace
{
bool near(double a, double b, double tolerance = 1.0e-12)
{
    return std::abs(a - b) <= tolerance;
}

void testSortAndDedupe()
{
    std::vector<midiGuideProjectImport::Note> notes = {
        {10.0, 11.0, 64, 0.5f},
        {2.0, 3.0, 60, 0.8f},
        {2.0, 4.0, 60, 0.1f},          // mismo inicio/altura: gana el fin mayor
        {2.0, 3.5, 62, 0.2f},
        {2.0000001, 3.2, 60, 0.9f},    // misma clave %.6f que 2.0
    };
    const auto out = midiGuideProjectImport::normalise(notes);
    CHECK(out.size() == 3);
    CHECK(near(out[0].startQuarter, 2.0));
    CHECK(out[0].pitch == 60);
    CHECK(near(out[0].endQuarter, 4.0));
    CHECK(near(out[1].startQuarter, 2.0));
    CHECK(out[1].pitch == 62);
    CHECK(near(out[2].startQuarter, 10.0));
    CHECK(out[2].pitch == 64);
    std::printf("sort/dedupe: inicio+altura, fin mayor\n");
}

void testMutedSkippedAndConversion()
{
    std::vector<midiGuideProjectImport::RawNote> raw = {
        {0.0, 480.0, 60, 96, false},
        {480.0, 960.0, 62, 100, true},
        {960.0, 1920.0, 64, 80, false},
    };
    const double offset = 2.0, playrate = 0.5;
    const auto read = midiGuideProjectImport::fromTake(
        raw, [offset, playrate](double ppq) { return offset + ppq * playrate / 480.0; });
    CHECK(read.ok);
    CHECK(read.mutedNotes == 1);
    CHECK(read.notes.size() == 2);
    CHECK(near(read.notes[0].startQuarter, 2.0));
    CHECK(near(read.notes[0].endQuarter, 2.5));
    CHECK(near(read.notes[0].velocity, 96.0 / 127.0, 1.0e-6));
    CHECK(near(read.notes[1].startQuarter, 3.0));
    CHECK(near(read.notes[1].endQuarter, 4.0));
    std::printf("muted: una nota fuera, offset/playrate aplicados\n");
}

void testTempoMapConversion()
{
    // Dos tramos de tempo: el segundo dobla la densidad de cuartos.
    const auto toQuarter = [](double ppq) {
        return ppq <= 480.0 ? ppq / 480.0 : 1.0 + (ppq - 480.0) / 240.0;
    };
    std::vector<midiGuideProjectImport::RawNote> raw = {
        {240.0, 480.0, 60, 64, false},
        {480.0, 720.0, 61, 64, false},
    };
    const auto read = midiGuideProjectImport::fromTake(raw, toQuarter);
    CHECK(read.ok);
    CHECK(read.notes.size() == 2);
    CHECK(near(read.notes[0].startQuarter, 0.5));
    CHECK(near(read.notes[0].endQuarter, 1.0));
    CHECK(near(read.notes[1].startQuarter, 1.0));
    CHECK(near(read.notes[1].endQuarter, 2.0));
    std::printf("tempo: el mapa del host manda, no un BPM fijo\n");
}

void testDuplicatesAcrossTakes()
{
    const auto toQuarter = [](double ppq) { return ppq / 480.0; };
    const auto first = midiGuideProjectImport::fromTake(
        {{0.0, 480.0, 60, 90, false}}, toQuarter);
    const auto second = midiGuideProjectImport::fromTake(
        {{0.0, 960.0, 60, 90, false}, {0.0, 480.0, 67, 90, false}}, toQuarter);
    CHECK(first.ok && second.ok);
    std::vector<midiGuideProjectImport::Note> both = first.notes;
    both.insert(both.end(), second.notes.begin(), second.notes.end());
    const auto out = midiGuideProjectImport::normalise(both);
    CHECK(out.size() == 2);
    CHECK(out[0].pitch == 60);
    CHECK(near(out[0].endQuarter, 2.0));
    CHECK(out[1].pitch == 67);
    std::printf("duplicados entre tomas: una nota, fin mayor\n");
}

void testNonFiniteRejectsWholeRead()
{
    const auto read = midiGuideProjectImport::fromTake(
        {{0.0, 480.0, 60, 90, false}},
        [](double) { return std::numeric_limits<double>::quiet_NaN(); });
    CHECK(!read.ok);
    CHECK(read.notes.empty());
    std::printf("conversion no finita: lectura entera rechazada\n");
}
} // namespace

int main()
{
    testSortAndDedupe();
    testMutedSkippedAndConversion();
    testTempoMapConversion();
    testDuplicatesAcrossTakes();
    testNonFiniteRejectsWholeRead();

    std::printf("MidiGuideProjectImportTests: all checks passed\n");
    return 0;
}
