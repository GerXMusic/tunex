// V6/D-407: un SOLO panel de capas con las dos secciones y un solo switch de
// color que manda en las dos.
//
// Se mide:
//  - estructura: instancias y guias cuelgan del mismo panel, con el switch al
//    pie; no hay dos paneles;
//  - filas: solo el nombre de la PISTA (sin nombre de toma, sin conteo de notas,
//    sin separador mal codificado) y el ojo, en las dos secciones;
//  - ojo en instancias: en la pista activa esta encendido y no responde (el
//    lienzo no se oculta); en otra pista alterna el pin y avisa;
//  - el switch manda en las dos: apagado usa cada color local (neutro en las
//    instancias, paleta por orden en las guias); encendido usa el color de la
//    pista del DAW, tambien en la fila de la guia (por nombre de pista);
//  - solo lectura: la guia de otra pista sigue deshabilitada y con motivo.
#include "TestAssert.h"

#include "../Source/Models/Project.h" // pulls JuceHeader first
#include "../Source/Models/MidiGuide.h"
#include "../Source/Models/MidiGuideLayers.h"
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

// Friend of MainComponent (see there): the editor without a host around it.
struct MainComponentTestAccess
{
    MainComponent &mc;

    void setSetting(bool use) { mc.settingsManager->setUseDawTrackColour(use); }
    void publishGuide(const GuideSource &guide)
    {
        mc.midiGuideStore->upsert(guide);
        mc.refreshMidiGuideUi();
    }
    void refresh() { mc.refreshMidiGuideUi(); }
    std::vector<MidiGuidePanel::Row> guideRows() { return mc.midiGuidePanel.getRows(); }
    const std::vector<LayerRow> &instanceRows() { return mc.trackListPanel.getRows(); }
    LayersPanel &layers() { return mc.layersPanel; }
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
    guide.kind = "reascript";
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

std::vector<MidiGuidePanel::Row> makeGuideRows()
{
    const auto palette = midiGuideSource::palette();
    std::vector<MidiGuidePanel::Row> rows(2);
    rows[0].label = "Lead";
    rows[0].id = "reaper:{LEAD}";
    rows[0].role = "lead";
    rows[0].colour = midiGuideColour(palette[0]);
    rows[0].host = true;
    rows[1].label = "Harm 1";
    rows[1].id = "reaper:{HARM}";
    rows[1].role = "harmony";
    rows[1].colour = midiGuideColour(palette[1]);
    rows[1].host = false;
    return rows;
}

void testSinglePanelRowsEyesAndSwitch()
{
    LayersPanel panel;
    TrackListPanel instances;
    MidiGuidePanel guides;
    panel.setSections(&instances, &guides);
    panel.setSize(300, 720);

    // Un solo panel: las dos secciones cuelgan de el y el switch esta al pie.
    // V8/D-410: GUIA arriba, instancias debajo; el switch, al pie de todo.
    CHECK(instances.getParentComponent() == &panel);
    CHECK(guides.getParentComponent() == &panel);
    CHECK(!panel.getInstancesSectionBounds().isEmpty());
    CHECK(!panel.getGuidesSectionBounds().isEmpty());
    CHECK(panel.getGuidesSectionBounds().getBottom() <=
          panel.getInstancesSectionBounds().getY());
    CHECK(panel.getSwitchRowBounds().getY() >
          panel.getInstancesSectionBounds().getBottom());

    auto lead = makeTrack("track:Lead", "Lead", kLeadColour);
    auto harm = makeTrack("track:Harm", "Harm", kHarmColour);
    harm.pinned = true;
    instances.setTracks({lead, harm}, lead.key);
    panel.resized(); // the section follows the row count

    CHECK(instances.getRowCount() == 2);
    // La fila es la pista: el nombre exacto, sin toma ni conteo detras.
    CHECK(instances.getRows()[0].label == "Lead");
    CHECK(instances.getRows()[1].label == "Harm");
    CHECK(!instances.getEyeBounds(0).isEmpty());
    CHECK(!instances.getEyeBounds(1).isEmpty());

    // Ojo en instancias: el de la pista activa esta encendido y no responde.
    std::string pinnedKey;
    bool pinnedValue = true;
    int pinCalls = 0;
    instances.onTrackPinChanged = [&](const juce::String &key, bool pinned)
    {
        pinnedKey = key.toStdString();
        pinnedValue = pinned;
        ++pinCalls;
    };
    CHECK(instances.getRows()[0].visible);
    CHECK(!instances.getRows()[0].eyeEnabled);
    instances.handleRowClickAt(instances.getEyeBounds(0).getCentre());
    CHECK(pinCalls == 0);
    CHECK(instances.getRows()[0].visible);

    // En otra pista el ojo es el pin de siempre: alterna y avisa.
    CHECK(instances.getRows()[1].visible);
    CHECK(instances.handleRowClickAt(instances.getEyeBounds(1).getCentre()));
    CHECK(pinCalls == 1);
    CHECK(pinnedKey == "track:Harm");
    CHECK(!pinnedValue);
    CHECK(!instances.getRows()[1].visible);

    // El cuerpo de una fila inactiva selecciona la pista, no oculta nada.
    std::string selectedKey;
    instances.onTrackSelected = [&](const juce::String &key)
    { selectedKey = key.toStdString(); };
    CHECK(instances.handleRowClickAt(instances.getRowBounds(1).getCentre()));
    CHECK(selectedKey == "track:Harm");

    // Switch apagado: cada seccion usa su color local, ninguno del DAW.
    panel.setUseDawTrackColour(false);
    CHECK(instances.getRows()[0].colour == juce::Colour(kDefaultTrackColour));
    CHECK(instances.getRows()[1].colour == juce::Colour(kDefaultTrackColour));
    CHECK(instances.getRows()[0].colour != lead.colour);

    // Switch encendido: color de la pista del DAW en las instancias.
    panel.setUseDawTrackColour(true);
    CHECK(instances.getRows()[0].colour == lead.colour);
    CHECK(instances.getRows()[1].colour == harm.colour);

    // Guias: mismas filas (nombre de pista) y ojo propio.
    guides.setRows(makeGuideRows(), 0);
    panel.resized();
    CHECK(guides.getRowCount() == 2);
    CHECK(guides.getRows()[0].label == "Lead");
    CHECK(guides.getRows()[1].label == "Harm 1");
    CHECK(!guides.getEyeBounds(1).isEmpty());

    bool guideEyeVisible = true;
    int guideEyeIndex = -1;
    guides.onGuideVisibilityToggled = [&](int index, bool visible)
    {
        guideEyeIndex = index;
        guideEyeVisible = visible;
    };
    CHECK(guides.isRowVisible(1));
    CHECK(guides.handleRowClickAt(guides.getEyeBounds(1).getCentre()));
    CHECK(guideEyeIndex == 1);
    CHECK(!guideEyeVisible);
    CHECK(!guides.isRowVisible(1));

    // Solo lectura: la guia de otra pista no se aplica y dice por que.
    guides.handleRowClickAt(guides.getRowBounds(1).getCentre());
    CHECK(guides.getSelectedIndex() == 1);
    CHECK(!guides.isApplyEnabled());
    CHECK(guides.getApplyDisabledReason().isNotEmpty());
    guides.handleRowClickAt(guides.getRowBounds(0).getCentre());
    CHECK(guides.isApplyEnabled());

    // El switch es uno solo y avisa con su estado nuevo.
    bool switchedTo = true;
    int switchCalls = 0;
    panel.onUseDawTrackColourChanged = [&](bool use)
    {
        switchedTo = use;
        ++switchCalls;
    };
    CHECK(panel.getUseDawTrackColour());
    // Mismo camino que el usuario: el toggle notifica a sus listeners (el
    // triggerClick de JUCE es asincrono y este test no corre el bucle).
    panel.getColourSwitch().setToggleState(false, juce::sendNotification);
    CHECK(switchCalls == 1);
    CHECK(!switchedTo);
    CHECK(!panel.getUseDawTrackColour());
    CHECK(instances.getRows()[0].colour == juce::Colour(kDefaultTrackColour));

    std::printf("single panel: 2 secciones, filas de pista, ojo y un switch\n");
}

// V8/D-410: las dos secciones se miden por sus filas. Con seis guias y una
// instancia, las guias no se comen el resto: cada una pide lo suyo y la lista
// que no cabe hace scroll (LayerRowList) en vez de desaparecer.
void testSectionsMeasureTheirRows()
{
    LayersPanel panel;
    TrackListPanel instances;
    MidiGuidePanel guides;
    panel.setSections(&instances, &guides);
    panel.setSize(320, 780);

    auto lead = makeTrack("track:Lead", "Lead", kLeadColour);
    instances.setTracks({lead}, lead.key);

    std::vector<MidiGuidePanel::Row> rows;
    for (int i = 0; i < 6; ++i)
    {
        MidiGuidePanel::Row row;
        row.label = "Guide " + juce::String(i + 1);
        row.id = "reaper:{G" + juce::String(i) + "}";
        row.host = true;
        rows.push_back(row);
    }
    guides.setRows(rows, 0);
    panel.resized();

    // Cada seccion mide sus filas (mismo contrato que las instancias).
    CHECK(guides.getPreferredHeight() > 6 * LayerRowList::rowHeight);
    CHECK(instances.getPreferredHeight() ==
          LayerRowList::rowHeight + 2 * LayerRowList::listInset);

    const auto guidesBox = panel.getGuidesSectionBounds();
    const auto instancesBox = panel.getInstancesSectionBounds();
    CHECK(guidesBox.getBottom() <= instancesBox.getY());
    // Las guias tienen sus seis filas; las instancias, su fila. Ninguna se come
    // el resto del cajon.
    CHECK(guidesBox.getHeight() >= 6 * LayerRowList::rowHeight);
    CHECK(instancesBox.getHeight() >=
          LayerRowList::rowHeight + 2 * LayerRowList::listInset);
    CHECK(guidesBox.getHeight() < panel.getHeight() - instancesBox.getHeight() -
                                      panel.getSwitchRowBounds().getHeight());

    // Con el cajon corto ninguna desaparece y la lista de guias hace scroll.
    panel.setSize(320, 380);
    panel.resized();
    const auto shortGuides = panel.getGuidesSectionBounds();
    const auto shortInstances = panel.getInstancesSectionBounds();
    CHECK(shortGuides.getHeight() >=
          LayerRowList::rowHeight + 2 * LayerRowList::listInset);
    CHECK(shortInstances.getHeight() >=
          LayerRowList::rowHeight + 2 * LayerRowList::listInset);
    CHECK(shortGuides.getBottom() <= shortInstances.getY());
    CHECK(shortGuides.getHeight() < guides.getPreferredHeight());

    std::printf("sections: cada una mide sus filas, corto = scroll\n");
}

// V8/D-410 (B.3): las filas de guias salen en orden de pista del DAW, arriba
// la primera, aunque se publiquen al reves.
void testGuideRowsFollowDawTrackOrder()
{
    MainComponent mc(false);
    mc.setSize(1000, 400);
    MainComponentTestAccess access{mc};

    auto lead = makeTrack("track:Lead", "Lead", kLeadColour);   // arriba
    auto harm = makeTrack("track:Harm", "Harm", kHarmColour);   // abajo
    mc.updateTrackList({lead, harm}, lead.key);

    auto harmGuide = makeGuide("reaper:{HARM}", "Harm");
    harmGuide.trackOrdinal = 2;
    auto leadGuide = makeGuide("reaper:{LEAD}", "Lead");
    leadGuide.trackOrdinal = 1;
    // Publicadas en el orden contrario al del DAW.
    access.publishGuide(harmGuide);
    access.publishGuide(leadGuide);

    const auto rows = access.guideRows();
    CHECK(rows.size() == 2);
    CHECK(rows[0].label == "Lead");
    CHECK(rows[1].label == "Harm");

    // Las instancias ya van en el orden que el DAW publica (getOrderIndex) y la
    // seccion lo conserva: las dos listas coinciden.
    const auto& instanceRows = access.instanceRows();
    CHECK(instanceRows.size() == 2);
    CHECK(instanceRows[0].label == "Lead");
    CHECK(instanceRows[1].label == "Harm");

    std::printf("order: filas de guias en orden de pista del DAW\n");
}

void testSwitchReachesBothSectionsInTheEditor()
{
    MainComponent mc(false);
    mc.setSize(1000, 400);
    MainComponentTestAccess access{mc};

    auto lead = makeTrack("track:Lead", "Lead", kLeadColour);
    auto harm = makeTrack("track:Harm", "Harm", kHarmColour);
    mc.updateTrackList({lead, harm}, lead.key);

    // Encendido: la guia hereda el color de la pista a afinar (por nombre) y la
    // instancia muestra el color de su propia pista.
    access.setSetting(true);
    access.layers().setUseDawTrackColour(true);
    access.publishGuide(makeGuide("reaper:{LEAD}", "Lead"));
    auto rows = access.guideRows();
    CHECK(rows.size() == 1);
    CHECK(rows[0].label == "Lead");
    CHECK(rows[0].colour == juce::Colour(kLeadColour));
    CHECK(access.instanceRows()[0].colour == juce::Colour(kLeadColour));

    // Apagado: la guia vuelve a la paleta por orden (sin hash) y la instancia
    // al neutro que usa el lienzo. Ni una de las dos usa el color del DAW.
    access.setSetting(false);
    access.layers().setUseDawTrackColour(false);
    access.refresh();
    rows = access.guideRows();
    CHECK(rows.size() == 1);
    const auto paletteColour =
        midiGuideColour(midiGuideSource::colourForRank(0));
    CHECK(rows[0].colour == paletteColour);
    CHECK(rows[0].colour != juce::Colour(kLeadColour));
    CHECK(access.instanceRows()[0].colour == juce::Colour(kDefaultTrackColour));

    // Y vuelve a encenderse sin reimportar la guia: el switch manda solo.
    access.setSetting(true);
    access.layers().setUseDawTrackColour(true);
    access.refresh();
    CHECK(access.guideRows()[0].colour == juce::Colour(kLeadColour));

    std::printf("switch: guia e instancia siguen el mismo control\n");
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    Localization::getInstance().setLanguage("en");
    testSinglePanelRowsEyesAndSwitch();
    testSectionsMeasureTheirRows();
    testGuideRowsFollowDawTrackOrder();
    testSwitchReachesBothSectionsInTheEditor();

    std::printf("LayersPanelTests passed (V8: guias arriba, orden del DAW, "
                "secciones por filas)\n");
    return 0;
}
