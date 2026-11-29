// V2 (multi-guia, D-401/D-402) y V5 (D-405): rol y color de una FUENTE de guia.
//
// El rol sale del nombre de la pista de ORIGEN (`track_name`), no del duenio
// del sidecar: en B2 la guia viene de `Lead` (rol lead) y se guarda en la pista
// `v2 - stem` (rol otra). JSON viejo sin `track_name` cae a la etiqueta.
//
// El color publicado (D-405 §5) sale del ORDEN ESTABLE de las fuentes, no de un
// hash: las ocho primeras pistas de origen distintas tienen ocho colores
// distintos. Aqui se fija la paleta por rango; la no-colision con fuentes
// reales se mide en MidiGuideOwnerRoutingTests. El selector FNV antiguo queda
// solo como API heredada (`colourForSourceId`).
#include "TestAssert.h"

#include "../Source/Models/MidiGuideSourceStyle.h"

#include <cstdint>
#include <cstdio>
#include <set>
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

// V5/D-405 §6: los nombres que usa el proyecto real. Medido: `Principal` y
// `Armonia1` caian en `otra` y el panel no decia que papel tenian.
void testSpanishRoleTokens()
{
    CHECK(roleOf("Principal") == "lead");
    CHECK(roleOf("principal") == "lead");
    CHECK(roleOf("Voz Principal") == "lead");
    CHECK(roleOf("Armonia1") == "harmony");
    CHECK(roleOf("armonia") == "harmony");
    CHECK(roleOf("Harmonia") == "harmony");
    CHECK(roleOf("Coro") == "harmony");
    CHECK(roleOf("coro 1") == "harmony");
    // Lo que no es de la tabla sigue igual. Los acentos no se normalizan (el
    // token se corta en la vocal acentuada); el proyecto real escribe
    // `Armonia1` sin tilde y eso es lo que se fija aqui (D-405 §6).
    CHECK(roleOf("Armonizador") == "otra");
    CHECK(roleOf("Principal 2") == "lead");
    std::printf("role: nombres espanoles -> lead/harmony\n");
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

    // Dos tomas de la misma pista comparten IDENTIDAD (lo que agrupa el color
    // desde D-405) y, por tanto, color en la paleta heredada.
    GuideSource first;
    first.id = take1.toStdString();
    first.label = "Lead take1";
    first.trackName = "Lead";
    GuideSource second = first;
    second.id = take2.toStdString();
    second.label = "Lead take2";
    CHECK(midiGuideSource::identityFor(first) == "name:Lead");
    CHECK(midiGuideSource::identityFor(first) ==
          midiGuideSource::identityFor(second));

    // Sin track_name la identidad es el GUID de la pista: tambien comparten.
    GuideSource oldFirst = first;
    oldFirst.trackName.clear();
    GuideSource oldSecond = oldFirst;
    oldSecond.id = take2.toStdString();
    CHECK(midiGuideSource::identityFor(oldFirst) == "reaper:" + guid);
    CHECK(midiGuideSource::identityFor(oldFirst) ==
          midiGuideSource::identityFor(oldSecond));

    // Paleta heredada (FNV): sigue siendo determinista por pista.
    const auto colour1 = midiGuideSource::colourForSourceId(take1);
    const auto colour2 = midiGuideSource::colourForSourceId(take2);
    CHECK(colour1 == colour2);
    CHECK(colours.contains(colour1));
    CHECK(colour1.startsWith("#"));
    CHECK(colour1.length() == 7);

    const auto expectedIndex = static_cast<int>(
        fnv1a32("reaper:" + guid) % 8u);
    CHECK(colour1 == colours[expectedIndex]);

    // Id no parseable: la identidad es el nombre de pista.
    const auto fallback = midiGuideSource::colourForSourceId("live:Lead", "Lead");
    CHECK(colours.contains(fallback));
    CHECK(midiGuideSource::colourForSourceId("live:otro", "Lead") == fallback);

    std::printf("colour: dos tomas comparten identidad, FNV %d (heredado)\n",
                expectedIndex);
}

// V5/D-405 §5: la paleta por rango. Los ocho primeros rangos son ocho colores
// distintos; el noveno vuelve al primero (limite documentado: la paleta tiene 8).
void testColourByStableRank()
{
    const auto colours = midiGuideSource::palette();
    std::set<std::string> distinct;
    for (int rank = 0; rank < 8; ++rank)
    {
        const auto colour = midiGuideSource::colourForRank(rank);
        CHECK(colours.contains(colour));
        distinct.insert(colour.toStdString());
    }
    CHECK(distinct.size() == 8);
    CHECK(midiGuideSource::colourForRank(8) ==
          midiGuideSource::colourForRank(0));
    CHECK(midiGuideSource::colourForRank(9) ==
          midiGuideSource::colourForRank(1));
    std::printf("colour: 8 rangos -> 8 colores distintos, sin hash\n");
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

// V6/D-407: la regla unica del switch de color, compartida por las dos
// secciones del panel de capas. Con el switch apagado manda el color local
// (paleta por orden en las guias; neutro en las instancias); encendido manda el
// color de la pista del DAW cuando lo hay; sin color del DAW no se inventa uno.
void testColourForRowSwitch()
{
    const auto local = midiGuideSource::colourForRank(2);
    CHECK(midiGuideSource::colourForRow(false, "#A37EFF", local) == local);
    CHECK(midiGuideSource::colourForRow(false, {}, local) == local);
    // Encendido con color del DAW (con y sin '#'): gana el del DAW.
    CHECK(midiGuideSource::colourForRow(true, "#A37EFF", local) == "#A37EFF");
    CHECK(midiGuideSource::colourForRow(true, "57B7FF", local) == "#57B7FF");
    // Encendido sin color del DAW: se queda el color local, no uno inventado.
    CHECK(midiGuideSource::colourForRow(true, {}, local) == local);
    CHECK(midiGuideSource::colourForRow(true, "   ", local) == local);
    std::printf("colour: el switch manda y sin color del DAW no hay color\n");
}
} // namespace

int main()
{
    testRoleTokens();
    testRolePrecedence();
    testRoleIgnoresTake();
    testRoleFallsBackToLabel();
    testSpanishRoleTokens();
    testColourIsDeterministicPerTrack();
    testColourByStableRank();
    testColourHandlesOddIds();
    testColourForRowSwitch();

    std::printf("MidiGuideSourceStyleTests: all checks passed\n");
    return 0;
}
