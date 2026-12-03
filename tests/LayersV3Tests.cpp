// V3 0.2.x (D-421) - capas: ojo independiente, onda de otra pista, scroll y
// acceso desde Armonia.
//
// Criterio escrito antes de medir (DECISIONES.md, D-421):
//   - Cambiar de pista activa no modifica el ojo de ninguna fila: la anterior
//     queda como capa visible (pin) y la nueva es el lienzo.
//   - La capa de otra pista muestra notas y su propia onda; sin analizar,
//     "pendiente".
//   - Con 20 filas y poca altura el scroll llega al final y no salta al
//     republicar ni al cambiar la seleccion.
//   - El boton de Armonia abre Capas (callback), sin tocar el proyecto.
//     0.3.0 (V1): ese boton desaparece; el bloque de guias pasa ENTERO a la
//     parte superior de Armonia, encima de los controles por intervalos, y
//     sigue habiendo acceso lateral a Capas.

#include "../Source/App/Interfaces/IMainView.h"
#include "../Source/UI/HarmonyPanel.h"
#include "../Source/UI/LayerRowList.h"
#include "../Source/UI/MainComponent.h"
#include "../Source/UI/MidiGuidePanel.h"
#include "../Source/UI/TrackListPanel.h"
#include "../Source/Utils/Core/Localization.h"
#include "TestAssert.h"

#include <cstdio>

// Friend of MainComponent (see its header), the same hook the other UI tests
// use to reach the piano roll without a host.
struct MainComponentTestAccess {
  static void fit(MainComponent &mc, Project &project, bool force) {
    mc.fitAnalyzedPitchRangeToView(project, force);
  }
  static PianoRollComponent &roll(MainComponent &mc) { return mc.pianoRoll; }
};

namespace {

MainViewTrackEntry track(const char* key) {
  MainViewTrackEntry entry;
  entry.key = key;
  entry.name = key;
  return entry;
}

void activeChangeKeepsEveryEye() {
  const std::vector<MainViewTrackEntry> tracks{track("A"), track("B"),
                                               track("C")};
  std::set<juce::String> pins;

  // A -> B with no pins: the switch must not invent a pin for A (the ghosts
  // the user rejected). A's row simply stops being the active one.
  pins = pinsAfterActiveChange(pins, "A", "B", tracks);
  CHECK(pins.empty());

  // A pin the user set survives every switch.
  pins.insert("A");
  pins = pinsAfterActiveChange(pins, "B", "C", tracks);
  CHECK(pins.count("A") == 1);

  // A track that becomes active keeps its pin (the old code erased it).
  pins.insert("C");
  const auto same = pinsAfterActiveChange(pins, "C", "A", tracks);
  CHECK(same.count("C") == 1);
  CHECK(same.count("A") == 1);

  // A track that no longer exists drops out.
  const std::vector<MainViewTrackEntry> left{track("B"), track("C")};
  const auto pruned = pinsAfterActiveChange(pins, "A", "A", left);
  CHECK(pruned.count("A") == 0);
  CHECK(pruned.count("C") == 1);
}

void panelShowsPinsAndKeepsTheActiveEyeInert() {
  TrackListPanel panel;
  panel.setSize(260, 120);
  panel.setTracks({track("A"), track("B")}, "A");
  CHECK(panel.getRowCount() == 2);
  CHECK(panel.getRows()[0].visible);
  CHECK(!panel.getRows()[0].eyeEnabled);
  CHECK(!panel.getRows()[1].visible);
  CHECK(panel.getRows()[1].eyeEnabled);

  bool toggled = false;
  juce::String toggledKey;
  panel.onTrackPinChanged = [&](const juce::String& key, bool visible) {
    toggled = true;
    toggledKey = key;
    CHECK(visible);
  };
  CHECK(panel.handleRowClickAt(panel.getEyeBounds(1).getCentre()));
  CHECK(toggled);
  CHECK(toggledKey == "B");
  CHECK(panel.getRows()[1].visible);

  // Republish after the switch: B is now active and A is pinned by the rule.
  panel.setTracks({track("A"), track("B")}, "B");
  // The panel derives "visible" from pin state it receives; the controller is
  // the one that kept A pinned. Here B was pinned before becoming active, so
  // its eye is preserved and disabled as the canvas row.
  CHECK(panel.getRows()[1].visible);
  CHECK(!panel.getRows()[1].eyeEnabled);
}

void guideEyesSurviveRepublish() {
  MidiGuidePanel guides;
  guides.setSize(300, 400);
  std::vector<MidiGuidePanel::Row> rows(2);
  rows[0].label = "A";
  rows[0].id = "a";
  rows[0].visible = true;
  rows[1].label = "B";
  rows[1].id = "b";
  rows[1].visible = false;
  guides.setRows(rows, 0);
  CHECK(guides.isRowVisible(0));
  CHECK(!guides.isRowVisible(1));

  // The publisher republishes after an active-track change; the stored eye
  // values are what travel, so the rows keep them.
  guides.setRows(rows, 0);
  CHECK(guides.isRowVisible(0));
  CHECK(!guides.isRowVisible(1));

  bool flipped = false;
  guides.onGuideVisibilityToggled = [&](int index, bool visible) {
    flipped = true;
    CHECK(index == 0);
    CHECK(!visible);
  };
  CHECK(guides.handleRowClickAt(guides.getEyeBounds(0).getCentre()));
  CHECK(flipped);
}

void twentyRowsScrollToTheEndWithoutJumping() {
  LayerRowList list;
  std::vector<LayerRow> rows;
  for (int i = 0; i < 20; ++i) {
    LayerRow row;
    row.id = juce::String(i);
    row.label = "Track " + juce::String(i + 1);
    rows.push_back(row);
  }
  list.setRows(rows);
  list.setSize(200, 100);
  CHECK(list.getContentHeight() > list.getHeight());
  CHECK(list.getScrollOffset() == 0);

  list.scrollBy(10000);
  const int atEnd = list.getScrollOffset();
  CHECK(atEnd == list.getContentHeight() - list.getHeight());

  // Republishing the same rows keeps the offset; selecting another row does
  // not scroll either.
  list.setRows(rows);
  CHECK(list.getScrollOffset() == atEnd);
  list.setSelectedIndex(15);
  CHECK(list.getScrollOffset() == atEnd);
  CHECK(list.getRowBounds(19).getBottom() <= list.getHeight());

  // And the first row is reachable again.
  list.scrollBy(-10000);
  CHECK(list.getScrollOffset() == 0);
  CHECK(list.getRowBounds(0).getY() >= 0);
}

void harmonyHostsTheGuidesAboveTheIntervals() {
  HarmonyPanel harmony;
  MidiGuidePanel guides;
  harmony.setGuidesSection(&guides);
  harmony.setSize(280, 760);

  // 0.3.0 (V1): el bloque entero de guias cuelga de Armonia, por encima de la
  // tarjeta de intervalos.
  CHECK(guides.getParentComponent() == &harmony);
  CHECK(harmony.getGuidesSection() == &guides);
  CHECK(!harmony.getGuidesBounds().isEmpty());
  CHECK(!harmony.getIntervalsCardBounds().isEmpty());
  CHECK(harmony.getGuidesBounds().getBottom() <=
        harmony.getIntervalsCardBounds().getY());

  // Sin boton "Capas": el acceso lateral sigue en el rail.
  bool layersButtonFound = false;
  for (auto *child : harmony.getChildren()) {
    if (auto *button = dynamic_cast<juce::Button *>(child)) {
      if (button->getButtonText() == TR("harmony.open_layers"))
        layersButtonFound = true;
    }
  }
  CHECK(!layersButtonFound);

  // Las guias conservan Importar, Quitar, Aplicar y Mostrar/Ocultar: el bloque
  // es el mismo MidiGuidePanel de 0.2.4, solo cambia de padre.

  // Con seis filas y poca altura se llega a todas: la lista hace scroll y el
  // cajon puede mostrar el bloque completo.
  std::vector<MidiGuidePanel::Row> many;
  for (int i = 0; i < 6; ++i) {
    MidiGuidePanel::Row row;
    row.label = "Guide " + juce::String(i + 1);
    row.id = "reaper:{G" + juce::String(i) + "}";
    row.host = true;
    many.push_back(row);
  }
  guides.setRows(many, 0);
  // El cajon da al contenido su altura natural (mayor que la ventana si hace
  // falta) y el viewport hace scroll: con la altura preferida se ven las seis.
  harmony.setSize(280, harmony.getPreferredHeight());
  harmony.resized();
  CHECK(guides.getPreferredHeight() > 6 * LayerRowList::rowHeight);
  CHECK(guides.getListBounds().getHeight() >= 6 * LayerRowList::rowHeight);

  // Con menos altura que el contenido natural el bloque se recorta y la lista
  // conserva su scroll; la tarjeta de intervalos sigue por debajo.
  harmony.setSize(280, 520);
  harmony.resized();
  CHECK(!harmony.getGuidesBounds().isEmpty());
  CHECK(harmony.getGuidesBounds().getHeight() < guides.getPreferredHeight());
  CHECK(harmony.getGuidesBounds().getBottom() <=
        harmony.getIntervalsCardBounds().getY());

  std::printf("armonia: guias encima de intervalos, scroll y sin boton Capas\n");
}

void pinnedLayerStateIsExplicit() {
  MainViewRegionPreview preview;
  preview.hasContent = false;
  CHECK(pinnedLayerContent(preview) == PinnedLayerContent::Pending);

  preview.hasContent = true;
  CHECK(pinnedLayerContent(preview) == PinnedLayerContent::Ready);
}

void pitchViewIsSharedAcrossLayers() {
  MainComponent mc(false);
  mc.setSize(900, 600);
  CHECK(MainComponentTestAccess::roll(mc).getVisibleContentHeight() > 0);

  Project low;
  low.addNote(Note(0, 100, 48.0f));
  MainComponentTestAccess::fit(mc, low, false);
  const float pps = MainComponentTestAccess::roll(mc).getPixelsPerSemitone();
  const double scrollY = MainComponentTestAccess::roll(mc).getScrollY();

  // Another layer must not re-frame the vertical view on its own.
  Project high;
  high.addNote(Note(0, 100, 84.0f));
  MainComponentTestAccess::fit(mc, high, false);
  CHECK(juce::approximatelyEqual(
      MainComponentTestAccess::roll(mc).getPixelsPerSemitone(), pps));
  CHECK(std::abs(MainComponentTestAccess::roll(mc).getScrollY() - scrollY) <
        0.01);

  // An explicit fit still works.
  MainComponentTestAccess::fit(mc, high, true);
  const bool moved =
      !juce::approximatelyEqual(
          MainComponentTestAccess::roll(mc).getPixelsPerSemitone(), pps) ||
      std::abs(MainComponentTestAccess::roll(mc).getScrollY() - scrollY) >= 0.01;
  CHECK(moved);
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  Localization::getInstance().setLanguage("es");

  activeChangeKeepsEveryEye();
  panelShowsPinsAndKeepsTheActiveEyeInert();
  guideEyesSurviveRepublish();
  twentyRowsScrollToTheEndWithoutJumping();
  harmonyHostsTheGuidesAboveTheIntervals();
  pinnedLayerStateIsExplicit();
  pitchViewIsSharedAcrossLayers();

  std::printf("LayersV3Tests passed\n");
  return 0;
}

