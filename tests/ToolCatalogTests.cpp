// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.3.0 (V2) - las dos barras comparten catalogo y herramienta activa.
//
// Criterio escrito antes de medir:
//   1. Seis grupos en el orden Melodyne (Mouse, Afinacion, Curva, Formante,
//      Amplitud, Tiempo) con sus variantes: Mano/Lupa, Modulacion/Inclinacion,
//      Lapiz, Separacion/Separacion con espacio.
//   2. Barra superior y tarjeta flotante marcan el MISMO grupo activo, aunque
//      la herramienta activa sea una variante.
//   3. El submenu del flotante se abre al pasar el raton y cabe dentro de la
//      tarjeta (tambien con la ventana estrecha / cerca del borde).
//   4. El Lapiz esta visible y deshabilitado; no se activa por ningun camino.
//   5. Mano y Lupa no tocan notas, seleccion ni historial.

#include "../Source/UI/Components/CanvasPopupMenu.h"
#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/ToolbarComponent.h"
#include "../Source/UI/GuiTypes.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "TestAssert.h"

#include <cstdio>

namespace {

constexpr int kSampleRate = 48000;

Project makeProject() {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  juce::AudioBuffer<float> buffer(1, 1200 * HOP_SIZE);
  double phase = 0.0;
  for (int i = 0; i < buffer.getNumSamples(); ++i) {
    const int frame = i / HOP_SIZE;
    float value = 0.0f;
    if (frame >= 40 && frame < 1140) {
      phase += 2.0 * 3.14159265358979323846 * 261.6 / kSampleRate;
      value = 0.3f * static_cast<float>(std::sin(phase));
    } else {
      phase = 0.0;
    }
    buffer.setSample(0, i, value);
  }
  audio.originalWaveform.makeCopyOf(buffer);
  audio.waveform.makeCopyOf(buffer);
  audio.melSpectrogram.assign(1200, std::vector<float>(NUM_MELS, 1.0f));
  audio.denseF0.assign(1200, 0.0f);
  audio.voicedMask.assign(1200, false);
  for (int f = 40; f < 1140; ++f) {
    audio.voicedMask[static_cast<size_t>(f)] = true;
    audio.denseF0[static_cast<size_t>(f)] = 261.6f;
  }
  Note note(40, 1140, 60.0f);
  note.setOriginalMidiNote(60.0f);
  note.setDeltaPitch(std::vector<float>(1100, 0.0f));
  project.addNote(note);
  return project;
}

juce::MouseEvent makeEvent(const juce::Component &c, juce::Point<float> at,
                           bool dragged) {
  static auto source = juce::Desktop::getInstance().getMainMouseSource();
  return juce::MouseEvent(
      source, at, juce::ModifierKeys::leftButtonModifier, 1.0f, 0.0f, 0.0f,
      0.0f, 0.0f, const_cast<juce::Component *>(&c),
      const_cast<juce::Component *>(&c), juce::Time::getCurrentTime(), at,
      juce::Time::getCurrentTime(), 1, dragged);
}

void catalogOrderAndVariants() {
  const auto &groups = editorToolGroups();
  CHECK(groups.size() == 6);
  CHECK(groups[0].tool == EditorTool::Main);
  CHECK(groups[1].tool == EditorTool::Pitch);
  CHECK(groups[2].tool == EditorTool::CurveNodes);
  CHECK(groups[3].tool == EditorTool::Formant);
  CHECK(groups[4].tool == EditorTool::Amplitude);
  CHECK(groups[5].tool == EditorTool::Timing);

  CHECK(groups[0].submenuCount == 2);
  CHECK(groups[0].submenu[0] == EditorTool::Pan);
  CHECK(groups[0].submenu[1] == EditorTool::Zoom);
  CHECK(groups[1].submenuCount == 2);
  CHECK(groups[1].submenu[0] == EditorTool::PitchModulation);
  CHECK(groups[1].submenu[1] == EditorTool::PitchTilt);
  CHECK(groups[2].submenuCount == 1);
  CHECK(groups[2].submenu[0] == EditorTool::Pencil);
  CHECK(groups[5].submenuCount == 2);
  CHECK(groups[5].submenu[0] == EditorTool::Separation);
  CHECK(groups[5].submenu[1] == EditorTool::SeparationWithSpace);

  // Cada variante pertenece a su grupo.
  CHECK(groupToolOf(EditorTool::Pan) == EditorTool::Main);
  CHECK(groupToolOf(EditorTool::Zoom) == EditorTool::Main);
  CHECK(groupToolOf(EditorTool::PitchModulation) == EditorTool::Pitch);
  CHECK(groupToolOf(EditorTool::PitchTilt) == EditorTool::Pitch);
  CHECK(groupToolOf(EditorTool::Pencil) == EditorTool::CurveNodes);
  CHECK(groupToolOf(EditorTool::Separation) == EditorTool::Timing);
  CHECK(groupToolOf(EditorTool::SeparationWithSpace) == EditorTool::Timing);
  CHECK(toolGroupIndexOf(EditorTool::PitchTilt) == 1);
  CHECK(toolGroupIndexOf(EditorTool::SeparationWithSpace) == 5);

  // Solo Formante y Amplitud son de Avanzado.
  CHECK(isAdvancedOnlyTool(EditorTool::Formant));
  CHECK(isAdvancedOnlyTool(EditorTool::Amplitude));
  for (auto tool : {EditorTool::Main, EditorTool::Pan, EditorTool::Zoom,
                    EditorTool::Pitch, EditorTool::CurveNodes,
                    EditorTool::Timing, EditorTool::Separation})
    CHECK(!isAdvancedOnlyTool(tool));

  // V3: los cuatro parametros ya tienen gesto; V6: Separacion con espacio
  // tambien; el Lapiz nunca.
  CHECK(isToolAvailable(EditorTool::Main));
  CHECK(isToolAvailable(EditorTool::Pan));
  CHECK(isToolAvailable(EditorTool::Zoom));
  CHECK(isToolAvailable(EditorTool::Pitch));
  CHECK(isToolAvailable(EditorTool::CurveNodes));
  CHECK(isToolAvailable(EditorTool::Timing));
  CHECK(isToolAvailable(EditorTool::Separation));
  CHECK(isToolAvailable(EditorTool::Formant));
  CHECK(isToolAvailable(EditorTool::Amplitude));
  CHECK(isToolAvailable(EditorTool::PitchModulation));
  CHECK(isToolAvailable(EditorTool::PitchTilt));
  CHECK(!isToolAvailable(EditorTool::Pencil));
  CHECK(isToolAvailable(EditorTool::SeparationWithSpace));

  CHECK(editModeForTool(EditorTool::CurveNodes) == EditMode::PitchDrawing);
  CHECK(editModeForTool(EditorTool::Separation) == EditMode::Split);
  CHECK(editModeForTool(EditorTool::SeparationWithSpace) == EditMode::Split);
  CHECK(editModeForTool(EditorTool::Timing) == EditMode::Timing);
  CHECK(editModeForTool(EditorTool::Pan) == EditMode::Select);
  CHECK(editModeForTool(EditorTool::Zoom) == EditMode::Select);

  std::printf("catalogo: 6 grupos y variantes en orden\n");
}

void topBarMarksTheActiveGroup() {
  ToolbarComponent bar;
  bar.setSize(1495, 60);
  bar.setUiMode(EditorUiMode::Advanced);
  bar.resized();

  for (int i = 0; i < 6; ++i)
    CHECK(!bar.getToolButtonBounds(i).isEmpty());

  EditorTool picked = EditorTool::Main;
  bar.onToolSelected = [&](EditorTool tool) { picked = tool; };

  // Click en Afinacion: selecciona el grupo y avisa.
  bar.activateTool(EditorTool::Pitch);
  CHECK(picked == EditorTool::Pitch);
  CHECK(bar.getActiveTool() == EditorTool::Pitch);
  CHECK(bar.isToolGroupActive(1));
  CHECK(!bar.isToolGroupActive(0));

  // Una variante se marca en su grupo: ambas barras leen lo mismo. En V2 las
  // variantes utilizables son Mano/Lupa y Separacion; Modulacion/Tilt llegan
  // en V3.
  bar.activateTool(EditorTool::Pan);
  CHECK(bar.getActiveTool() == EditorTool::Pan);
  CHECK(bar.isToolGroupActive(0));
  bar.activateTool(EditorTool::Zoom);
  CHECK(bar.getActiveTool() == EditorTool::Zoom);
  CHECK(bar.isToolGroupActive(0));
  CHECK(!bar.isToolGroupActive(1));

  // Variantes de Tiempo.
  bar.activateTool(EditorTool::Separation);
  CHECK(bar.isToolGroupActive(5));
  CHECK(bar.getActiveTool() == EditorTool::Separation);

  // El Lapiz no se activa por ningun camino.
  picked = EditorTool::Main;
  bar.activateTool(EditorTool::Pencil);
  CHECK(bar.getActiveTool() == EditorTool::Separation);

  // Submenus con sus etiquetas, y el Lapiz ahi visible pero deshabilitado.
  CHECK(bar.toolGroupHasSubmenu(0));
  CHECK(bar.toolGroupHasSubmenu(1));
  CHECK(bar.toolGroupHasSubmenu(2));
  CHECK(!bar.toolGroupHasSubmenu(3));
  const auto pitchMenu = bar.getToolGroupSubmenuLabels(1);
  CHECK(pitchMenu.size() == 2);
  CHECK(bar.isToolButtonEnabled(1));
  CHECK(bar.isToolButtonEnabled(3)); // Formante: V3
  CHECK(bar.isToolButtonEnabled(4)); // Amplitud: V3

  std::printf("barra: mismo grupo activo con variantes, submenus y Lapiz "
              "deshabilitado\n");
}

void floatingCardFlyout() {
  canvasPopupMenu::Content::State state;
  state.hasNote = true;
  state.showAdvancedTools = true;
  state.activeTool = static_cast<int>(EditorTool::PitchTilt);
  auto choice = std::make_shared<int>(0);
  canvasPopupMenu::Content content(choice, state);

  int width = 0;
  int height = 0;
  content.getIdealSize(width, height);
  content.setSize(width, height);
  content.resized();
  CHECK(content.getVisibleGroupCountForTest() == 6);

  // Sin hover no hay fila de variantes.
  CHECK(content.getOpenFlyoutGroup() == -1);

  // Pasar el raton por Afinacion abre sus variantes en la misma tarjeta.
  content.hoverGroupForTest(1);
  CHECK(content.getOpenFlyoutGroup() == 1);
  CHECK(content.getFlyoutLabel(0).isNotEmpty());
  // V3: modulacion e inclinacion ya tienen gesto.
  CHECK(content.isFlyoutLabelEnabled(0));
  CHECK(content.isFlyoutLabelEnabled(1));

  // La fila cabe entera dentro de la tarjeta (tambien cerca del borde).
  for (int i = 0; i < 2; ++i) {
    const auto b = content.getFlyoutButtonBounds(i);
    CHECK(!b.isEmpty());
    CHECK(b.getX() >= 0);
    CHECK(b.getRight() <= content.getWidth());
    CHECK(b.getBottom() <= content.getHeight());
  }

  // Mouse: Mano y Lupa, ambas utilizables.
  content.hoverGroupForTest(0);
  CHECK(content.getOpenFlyoutGroup() == 0);
  CHECK(content.isFlyoutLabelEnabled(0));
  CHECK(content.isFlyoutLabelEnabled(1));

  // Curva: el Lapiz se ve y esta deshabilitado.
  content.hoverGroupForTest(2);
  CHECK(content.getFlyoutLabel(0).isNotEmpty());
  CHECK(!content.isFlyoutLabelEnabled(0));

  // Tiempo: Separacion y Separacion con espacio usables desde V6.
  content.hoverGroupForTest(5);
  CHECK(content.isFlyoutLabelEnabled(0));
  CHECK(content.isFlyoutLabelEnabled(1));

  // Basico oculta Formante y Amplitud en la misma tarjeta.
  canvasPopupMenu::Content::State basic = state;
  basic.showAdvancedTools = false;
  canvasPopupMenu::Content basicContent(choice, basic);
  basicContent.getIdealSize(width, height);
  basicContent.setSize(width, height);
  CHECK(basicContent.getVisibleGroupCountForTest() == 4);

  std::printf("flotante: submenu al pasar el raton, dentro de la tarjeta y "
              "Avanzado oculta Formante/Amplitud\n");
}

void viewToolsDoNotEdit() {
  Project project = makeProject();
  PianoRollComponent roll;
  PitchUndoManager history;
  roll.setSize(900, 420);
  roll.setProject(&project);
  roll.setUndoManager(&history);
  roll.resized();

  const float pitchBefore = project.getNotes()[0].getMidiNote();
  const int selectionBefore =
      static_cast<int>(project.getSelectedNotes().size());

  // Mano: arrastrar solo mueve la vista.
  roll.setCurrentEditorTool(EditorTool::Pan);
  const auto panPoint = juce::Point<float>(300.0f, 200.0f);
  const double scrollBefore = roll.getScrollX();
  roll.mouseDown(makeEvent(roll, panPoint, false));
  roll.mouseDrag(makeEvent(roll, panPoint.translated(-120.0f, 0.0f), true));
  roll.mouseUp(makeEvent(roll, panPoint.translated(-120.0f, 0.0f), true));
  CHECK(std::abs(roll.getScrollX() - scrollBefore) > 1.0);
  CHECK(project.getNotes()[0].getMidiNote() == pitchBefore);
  CHECK(static_cast<int>(project.getSelectedNotes().size()) == selectionBefore);
  CHECK(!history.canUndo());

  // Lupa: el arrastre horizontal cambia el zoom temporal, no las notas.
  roll.setCurrentEditorTool(EditorTool::Zoom);
  const float ppsBefore = roll.getPixelsPerSecond();
  roll.mouseDown(makeEvent(roll, panPoint, false));
  roll.mouseDrag(makeEvent(roll, panPoint.translated(-60.0f, 0.0f), true));
  roll.mouseUp(makeEvent(roll, panPoint.translated(-60.0f, 0.0f), true));
  CHECK(std::abs(roll.getPixelsPerSecond() - ppsBefore) > 0.01f);
  CHECK(project.getNotes()[0].getMidiNote() == pitchBefore);
  CHECK(static_cast<int>(project.getSelectedNotes().size()) == selectionBefore);
  CHECK(!history.canUndo());

  std::printf("mano/lupa: vista si, notas/seleccion/historial no\n");
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  catalogOrderAndVariants();
  topBarMarksTheActiveGroup();
  floatingCardFlyout();
  viewToolsDoNotEdit();
  std::printf("ToolCatalogTests passed\n");
  return 0;
}
