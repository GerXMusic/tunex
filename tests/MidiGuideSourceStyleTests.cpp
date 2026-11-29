// V2 (multi-guia, D-401/D-402): rol y color de una FUENTE de guia.
//
// El rol sale del nombre de la pista de ORIGEN (`track_name`), no del duenio
// del sidecar: en B2 la guia viene de `Lead` (rol lead) y se guarda en la pista
// `v2 - stem` (rol otra). JSON viejo sin `track_name` cae a la etiqueta.
//
// El color es determinista por identidad de pista (`reaper:<trackGUID>`), asi
// que las dos tomas de una pista comparten color y dos sesiones tambien. Aqui
// se reimplementa FNV-1a 32 en el test para fijar el algoritmo, no solo el
// resultado de hoy.
#include "TestAssert.h"

#include "../Source/Models/MidiGuideSourceStyle.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace
{
juce::String roleOf(const char* name)
{
    return midiGuideSource::roleForName(juce::String(name));
}

// Tabla D-401 §4, token exacto; `harm` + digitos cuenta como harmony.
void testRoleTokens()
{
    CHECK(roleOf("Lead") == "lead");
    CHECK(roleOf("03-Lead-MIDI") == "lead");
    CHECK(roleOf("lead vocal") == "lead");

    CHECK(roleOf("Harmony") == "harmony");
    CHECK(roleOf("harm") == "harmony");
    CHECK(roleOf("harm1") == "harmony");
    CHECK(roleOf("HARM12") == "harmony");
    CHECK(roleOf("harmony 2") == "harmony");

    CHECK(roleOf("Double") == "double");
    CHECK(roleOf("dbl") == "double");
    CHECK(roleOf("Doubler") == "double");

    CHECK(roleOf("Adlib") == "adlib");
    CHECK(roleOf("ad-lib") == "adlib");
    CHECK(roleOf("AD LIB") == "adlib");

    // Sin token de la tabla: otra (el caso real de `v2 - stem` en B2).
    CHECK(roleOf("v2 - stem") == "otra");
    CHECK(roleOf("") == "otra");
    CHECK(roleOf("  ") == "otra");
    CHECK(roleOf("leadless") == "otra"); // token exacto, no subcadena
    CHECK(roleOf("harm") != "otra");
    CHECK(roleOf("harmonica") == "otra"); // harm + no digitos no es harmony
    std::printf("role: tabla D-401 completa\n");
}

// Precedencia cuando hay varios tokens: lead > harmony > double > adlib.
void testRolePrecedence()
{
    CHECK(roleOf("Lead Harmony") == "lead");
    CHECK(roleOf("Harmony Double") == "harmony");
    CHECK(roleOf("Double Adlib") == "double");
    CHECK(roleOf("harm2 lead") == "lead");
    std::printf("role: precedencia lead > harmony > double > adlib\n");
}

// Una pista con dos tomas: mismo track_name, mismo rol (el take no manda).
void testRoleIgnoresTake()
{
    GuideSource first;
    first.id = "reaper:{GUID}:take1";
    first.label = "Lead take1";
    first.trackName = "Lead";
    GuideSource second = first;
    second.id = "reaper:{GUID}:take2";
    second.label = "Lead take2";
    CHECK(midiGuideSource::roleFor(first) == "lead");
    CHECK(midiGuideSource::roleFor(second) == "lead");
    CHECK(midiGuideSource::trackKeyFor(first) == "name:Lead");
    CHECK(midiGuideSource::trackKeyFor(second) == "name:Lead");
    std::printf("role: dos tomas de la misma pista comparten rol\n");
}

// JSON viejo: sin track_name, el rol sale de la etiqueta ("Lead 03-Lead").
void testRoleFallsBackToLabel()
{
    GuideSource legacy;
    legacy.id = "reaper:{GUID}:03-Lead-MIDI";
    legacy.label = "Lead 03-Lead-MIDI";
    CHECK(legacy.trackName.empty());
    CHECK(midiGuideSource::roleFor(legacy) == "lead");
    CHECK(midiGuideSource::trackKeyFor(legacy).isEmpty());
    std::printf("role: JSON viejo cae a la etiqueta\n");
}

juce::uint32 fnv1a32(const juce::String& text)
{
    juce::uint32 hash = 2166136261u;
    const auto utf8 = text.toUTF8();
    for (const char* p = utf8.getAddress(); p != nullptr && *p != '\0'; ++p)
    {
        hash ^= static_cast<juce::uint32>(static_cast<unsigned char>(*p));
        hash *= 16777619u;
    }
    return hash;
}

void testColourIsDeterministicPerTrack()
{
    const auto colours = midiGuideSource::palette();
    CHECK(colours.size() == 8);

    const juce::String guid = "{5F05AA6E-2AF4-4B34-B772-7C516AD5476C}";
    const juce::String take1 = "reaper:" + guid + ":take1";
    const juce::String take2 = "reaper:" + guid + ":take2";

    // Dos tomas de la misma pista: MISMO color (la identidad no lleva el take).
    const auto colour1 = midiGuideSource::colourForSourceId(take1);
    const auto colour2 = midiGuideSource::colourForSourceId(take2);
    CHECK(colour1 == colour2);
    CHECK(colours.contains(colour1));
    CHECK(colour1.startsWith("#"));
    CHECK(colour1.length() == 7);

    // Algoritmo fijado: FNV-1a 32 sobre `reaper:<GUID>` modulo 8.
    const auto expectedIndex = static_cast<int>(
        fnv1a32("reaper:" + guid) % 8u);
    CHECK(colour1 == colours[expectedIndex]);

    // Estable entre llamadas (y por tanto entre sesiones).
    CHECK(midiGuideSource::colourForSourceId(take1) == colour1);

    // Id no parseable: la identidad es el nombre de pista.
    const auto fallback = midiGuideSource::colourForSourceId("live:Lead", "Lead");
    CHECK(colours.contains(fallback));
    CHECK(midiGuideSource::colourForSourceId("live:otro", "Lead") == fallback);

    std::printf("colour: dos tomas comparten color, indice FNV %d\n",
                expectedIndex);
}

// Un id con el formato R10 pero GUID vacio no es parseable: no revienta y usa
// el nombre (o el id) como identidad.
void testColourHandlesOddIds()
{
    const auto colours = midiGuideSource::palette();
    CHECK(colours.contains(midiGuideSource::colourForSourceId("reaper:")));
    CHECK(colours.contains(
        midiGuideSource::colourForSourceId("reaper::take")));
    CHECK(colours.contains(midiGuideSource::colourForSourceId("")));
    std::printf("colour: ids raros no rompen la paleta\n");
}
} // namespace

int main()
{
    testRoleTokens();
    testRolePrecedence();
    testRoleIgnoresTake();
    testRoleFallsBackToLabel();
    testColourIsDeterministicPerTrack();
    testColourHandlesOddIds();

    std::printf("MidiGuideSourceStyleTests: all checks passed\n");
    return 0;
}
