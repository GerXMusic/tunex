// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.3.2 (V2) - las dos barras comparten catalogo, fila de iconos y
// herramienta activa.
//
// Criterio escrito antes de medir:
//   1. Seis grupos en el orden Melodyne (Mouse, Afinacion, Curva, Formante,
//      Amplitud, Tiempo). Cada grupo con desplegable lista PRIMERO su
//      herramienta principal y despues sus variantes:
//      Seleccion/Mano/Lupa, Afinacion/Modulacion/Inclinacion,
//      Curva de nodos/Lapiz, Tiempo/Separacion/Separacion con espacio.
//   2. La barra superior dibuja dos filas de iconos con el mismo componente
//      que la tarjeta flotante: grupos arriba y la fila del grupo hovereado
//      abajo. No hay PopupMenu de texto: hover abre, clic activa.
//   3. El clic real en cualquier icono (ambas barras) despacha la herramienta
//      EXACTA. El filtro 20..25 ya no recorta Mano/Lupa ni las variantes.
//   4. F1..F6 y los iconos usan la misma tabla (editorToolForFunctionKey).
//   5. Basico oculta Formante y Amplitud; Avanzado las muestra. Mano y Lupa
//      solo cambian la vista, nunca notas, seleccion ni historial.

#include "../Source/UI/Components/CanvasPopupMenu.h"
#include "../Source/UI/Components/ToolIconStrip.h"
#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/ToolbarComponent.h"
#include "../Source/UI/ToolPill.h"
#include "../Source/UI/GuiTypes.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "TestAssert.h"

#include <cstdio>
#include <vector>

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

  // La herramienta principal va PRIMERO en cada grupo con desplegable.
  CHECK(groups[0].submenuCount == 3);
  CHECK(groups[0].submenu[0] == EditorTool::Main);
  CHECK(groups[0].submenu[1] == EditorTool::Pan);
  CHECK(groups[0].submenu[2] == EditorTool::Zoom);
  CHECK(groups[1].submenuCount == 3);
  CHECK(groups[1].submenu[0] == EditorTool::Pitch);
  CHECK(groups[1].submenu[1] == EditorTool::PitchModulation);
  CHECK(groups[1].submenu[2] == EditorTool::PitchTilt);
  CHECK(groups[2].submenuCount == 2);
  CHECK(groups[2].submenu[0] == EditorTool::CurveNodes);
  CHECK(groups[2].submenu[1] == EditorTool::Pencil);
  CHECK(groups[3].submenuCount == 0);
  // 0.3.12: one Fade tool edits both sides. The Amplitude group keeps its own
  // tool first and lists Fade as the only variant.
  CHECK(groups[4].submenuCount == 2);
  CHECK(groups[4].submenu[0] == EditorTool::Amplitude);
  CHECK(groups[4].submenu[1] == EditorTool::Fade);
  CHECK(groups[5].submenuCount == 3);
  CHECK(groups[5].submenu[0] == EditorTool::Timing);
  CHECK(groups[5].submenu[1] == EditorTool::Separation);
  CHECK(groups[5].submenu[2] == EditorTool::SeparationWithSpace);

  // Cada variante pertenece a su grupo.
  CHECK(groupToolOf(EditorTool::Pan) == EditorTool::Main);
  CHECK(groupToolOf(EditorTool::Zoom) == EditorTool::Main);
  CHECK(groupToolOf(EditorTool::PitchModulation) == EditorTool::Pitch);
  CHECK(groupToolOf(EditorTool::PitchTilt) == EditorTool::Pitch);
  CHECK(groupToolOf(EditorTool::Pencil) == EditorTool::CurveNodes);
  CHECK(groupToolOf(EditorTool::Separation) == EditorTool::Timing);
  CHECK(groupToolOf(EditorTool::SeparationWithSpace) == EditorTool::Timing);
  CHECK(groupToolOf(EditorTool::Fade) == EditorTool::Amplitude);
  CHECK(toolGroupIndexOf(EditorTool::PitchTilt) == 1);
  CHECK(toolGroupIndexOf(EditorTool::SeparationWithSpace) == 5);
  CHECK(toolGroupIndexOf(EditorTool::Fade) == 4);

  // Solo Formante, Amplitud y Fade son de Avanzado.
  CHECK(isAdvancedOnlyTool(EditorTool::Formant));
  CHECK(isAdvancedOnlyTool(EditorTool::Amplitude));
  CHECK(isAdvancedOnlyTool(EditorTool::Fade));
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
  CHECK(isToolAvailable(EditorTool::Fade));
  CHECK(isToolAvailable(EditorTool::Pencil));
  CHECK(isToolAvailable(EditorTool::SeparationWithSpace));

  CHECK(editModeForTool(EditorTool::CurveNodes) == EditMode::PitchDrawing);
  CHECK(editModeForTool(EditorTool::Separation) == EditMode::Split);
  CHECK(editModeForTool(EditorTool::SeparationWithSpace) == EditMode::Split);
  CHECK(editModeForTool(EditorTool::Timing) == EditMode::Timing);
  CHECK(editModeForTool(EditorTool::Pan) == EditMode::Select);
  CHECK(editModeForTool(EditorTool::Zoom) == EditMode::Select);
  CHECK(editModeForTool(EditorTool::Fade) == EditMode::Select);

  // El despacho acepta TODO el enum, no el tramo 20..25.
  for (int i = 0; i < kEditorToolCount; ++i)
    CHECK(isEditorToolChoice(kEditorToolChoiceBase + i));
  CHECK(!isEditorToolChoice(kEditorToolChoiceBase - 1));
  CHECK(!isEditorToolChoice(kEditorToolChoiceBase + kEditorToolCount));

  // F1..F6 -> herramienta exacta del grupo.
  struct KeyCase {
    int key;
    EditorTool tool;
  };
  const KeyCase keyCases[] = {
      {juce::KeyPress::F1Key, EditorTool::Main},
      {juce::KeyPress::F2Key, EditorTool::Pitch},
      {juce::KeyPress::F3Key, EditorTool::Formant},
      {juce::KeyPress::F4Key, EditorTool::Amplitude},
      {juce::KeyPress::F5Key, EditorTool::Timing},
      {juce::KeyPress::F6Key, EditorTool::Separation},
  };
  for (const auto &entry : keyCases) {
    EditorTool mapped = EditorTool::CurveNodes;
    CHECK(editorToolForFunctionKey(entry.key, mapped));
    CHECK(mapped == entry.tool);
  }
  EditorTool unused = EditorTool::Main;
  CHECK(!editorToolForFunctionKey(juce::KeyPress::F7Key, unused));

  std::printf("catalogo: 6 grupos, principal primero, enum completo y F1-F6\n");
}

void topBarSubmenuAndExactDispatch() {
  ToolbarComponent bar;
  bar.setSize(1495, 60);
  bar.setUiMode(EditorUiMode::Advanced);
  bar.resized();

  for (int i = 0; i < 6; ++i)
    CHECK(!bar.getToolButtonBounds(i).isEmpty());

  EditorTool picked = EditorTool::CurveNodes;
  bar.onToolSelected = [&](EditorTool tool) { picked = tool; };

  // Hover de Afinacion: la columna cuelga del icono, dentro del bloque.
  CHECK(bar.hoverToolGroup(1));
  CHECK(bar.getOpenSubmenuGroup() == 1);
  CHECK(bar.isSubmenuVisible());
  // El icono muestra Afinacion (default del grupo): no se repite.
  CHECK(bar.getSubmenuToolCount() == 2);
  CHECK(bar.getSubmenuToolAt(0) == EditorTool::PitchModulation);
  CHECK(bar.getSubmenuToolAt(1) == EditorTool::PitchTilt);
  const auto pitchIcon = bar.getToolButtonBounds(1);
  const auto pitchMenu = bar.getSubmenuBounds();
  CHECK(!pitchMenu.isEmpty());
  // La columna empieza justo bajo el bloque y queda centrada en su icono.
  CHECK(pitchMenu.getY() >= pitchIcon.getBottom());
  CHECK(std::abs(pitchMenu.getCentreX() - pitchIcon.getCentreX()) <= 2);
  for (int i = 0; i < bar.getSubmenuToolCount(); ++i) {
    CHECK(bar.getSubmenuTooltipAt(i).isNotEmpty());
    const auto b = bar.getSubmenuButtonBounds(i);
    CHECK(!b.isEmpty());
    CHECK(b.getX() >= 0);
    CHECK(b.getRight() <= bar.getWidth());
  }

  // Clic real en la variante Inclinacion. Melodyne: la herramienta elegida
  // pasa al icono del grupo y deja de repetirse en la columna.
  CHECK(bar.clickSubmenu(1));
  CHECK(picked == EditorTool::PitchTilt);
  CHECK(bar.getActiveTool() == EditorTool::PitchTilt);
  CHECK(bar.isToolGroupActive(1));
  CHECK(bar.isSubmenuVisible());
  CHECK(bar.getDisplayedToolForGroup(1) == EditorTool::PitchTilt);
  CHECK(bar.getSubmenuToolCount() == 2);
  CHECK(bar.getSubmenuToolAt(0) == EditorTool::Pitch);
  CHECK(bar.getSubmenuToolAt(1) == EditorTool::PitchModulation);

  // Mouse muestra su default (Seleccion) en el icono: la columna trae Mano
  // y Lupa, tampoco repite la principal de un grupo no activo.
  CHECK(bar.hoverToolGroup(0));
  CHECK(bar.getSubmenuToolCount() == 2);
  CHECK(bar.getSubmenuToolAt(0) == EditorTool::Pan);
  CHECK(bar.getSubmenuToolAt(1) == EditorTool::Zoom);
  const auto mouseIcon = bar.getToolButtonBounds(0);
  const auto mouseMenu = bar.getSubmenuBounds();
  // En el borde izquierdo la columna se recorta al ancho de la barra, pero
  // sigue colgando de su icono.
  CHECK(mouseMenu.getX() >= 0);
  CHECK(mouseMenu.getX() <= mouseIcon.getCentreX());
  CHECK(mouseMenu.getRight() >= mouseIcon.getCentreX());
  CHECK(bar.clickSubmenu(0));
  CHECK(picked == EditorTool::Pan);
  CHECK(bar.getActiveTool() == EditorTool::Pan);
  CHECK(bar.isToolGroupActive(0));
  CHECK(bar.getDisplayedToolForGroup(0) == EditorTool::Pan);
  // Ahora la columna de Mouse omite Mano y deja Seleccion y Lupa.
  CHECK(bar.getSubmenuToolCount() == 2);
  CHECK(bar.getSubmenuToolAt(0) == EditorTool::Main);
  CHECK(bar.getSubmenuToolAt(1) == EditorTool::Zoom);
  CHECK(bar.clickSubmenu(1));
  CHECK(picked == EditorTool::Zoom);
  CHECK(bar.getDisplayedToolForGroup(0) == EditorTool::Zoom);

  // Clic real en el icono de grupo: herramienta que muestra el icono.
  CHECK(bar.clickToolGroup(1));
  CHECK(picked == EditorTool::Pitch);
  CHECK(bar.getActiveTool() == EditorTool::Pitch);
  CHECK(bar.getDisplayedToolForGroup(1) == EditorTool::Pitch);
  CHECK(bar.getSubmenuToolCount() == 2); // Modulacion e Inclinacion
  CHECK(bar.getSubmenuToolAt(0) == EditorTool::PitchModulation);
  CHECK(bar.getSubmenuToolAt(1) == EditorTool::PitchTilt);

  // Tiempo: el icono pasa a la herramienta elegida y la columna lista el resto.
  CHECK(bar.clickToolGroup(5));
  CHECK(picked == EditorTool::Timing);
  CHECK(bar.getSubmenuToolCount() == 2);
  CHECK(bar.getSubmenuToolAt(0) == EditorTool::Separation);
  CHECK(bar.getSubmenuToolAt(1) == EditorTool::SeparationWithSpace);
  CHECK(bar.clickSubmenu(0));
  CHECK(picked == EditorTool::Separation);
  CHECK(bar.getDisplayedToolForGroup(5) == EditorTool::Separation);
  CHECK(bar.getSubmenuToolCount() == 2); // Tiempo y Separacion con espacio
  CHECK(bar.getSubmenuToolAt(0) == EditorTool::Timing);
  CHECK(bar.getSubmenuToolAt(1) == EditorTool::SeparationWithSpace);
  CHECK(bar.clickSubmenu(1));
  CHECK(picked == EditorTool::SeparationWithSpace);
  CHECK(bar.getActiveTool() == EditorTool::SeparationWithSpace);
  CHECK(bar.getDisplayedToolForGroup(5) == EditorTool::SeparationWithSpace);
  CHECK(bar.getSubmenuToolCount() == 2); // Tiempo y Separacion
  CHECK(bar.getSubmenuToolAt(0) == EditorTool::Timing);
  CHECK(bar.getSubmenuToolAt(1) == EditorTool::Separation);

  // 0.4.0 (V6): the Pencil is enabled. Curva de nodos stays on the group icon,
  // so the column carries the Pencil and clicking it selects the Pencil.
  CHECK(bar.hoverToolGroup(2));
  CHECK(bar.getSubmenuToolCount() == 1);
  CHECK(bar.getSubmenuToolAt(0) == EditorTool::Pencil);
  CHECK(bar.clickSubmenu(0));
  CHECK(picked == EditorTool::Pencil);
  CHECK(bar.getActiveTool() == EditorTool::Pencil);
  CHECK(bar.getDisplayedToolForGroup(2) == EditorTool::Pencil);
  bar.activateTool(EditorTool::CurveNodes);
  CHECK(bar.getActiveTool() == EditorTool::CurveNodes);
  CHECK(bar.getDisplayedToolForGroup(2) == EditorTool::CurveNodes);
  bar.activateTool(EditorTool::Pencil);
  CHECK(bar.getActiveTool() == EditorTool::Pencil);

  // F1..F6 por el mismo camino de activacion que los iconos.
  struct KeyCase {
    int key;
    EditorTool tool;
  };
  const KeyCase keyCases[] = {
      {juce::KeyPress::F1Key, EditorTool::Main},
      {juce::KeyPress::F2Key, EditorTool::Pitch},
      {juce::KeyPress::F3Key, EditorTool::Formant},
      {juce::KeyPress::F4Key, EditorTool::Amplitude},
      {juce::KeyPress::F5Key, EditorTool::Timing},
      {juce::KeyPress::F6Key, EditorTool::Separation},
  };
  for (const auto &entry : keyCases) {
    EditorTool mapped = EditorTool::CurveNodes;
    CHECK(editorToolForFunctionKey(entry.key, mapped));
    bar.activateTool(mapped);
    CHECK(bar.getActiveTool() == mapped);
  }

  // Basico oculta Formante y Amplitud; Avanzado las muestra. Formante no
  // tiene desplegable: al hoverearlo la columna se cierra.
  bar.setUiMode(EditorUiMode::Basic);
  CHECK(!bar.isToolGroupVisible(3));
  CHECK(!bar.isToolGroupVisible(4));
  CHECK(bar.isToolGroupVisible(5));
  CHECK(!bar.clickToolGroup(3));
  CHECK(!bar.clickToolGroup(4));
  bar.hoverToolGroup(3);
  CHECK(!bar.isSubmenuVisible());
  CHECK(bar.getOpenSubmenuGroup() == -1);

  bar.setUiMode(EditorUiMode::Advanced);
  CHECK(bar.isToolGroupVisible(3));
  CHECK(bar.isToolGroupVisible(4));
  CHECK(bar.clickToolGroup(3));
  CHECK(bar.getActiveTool() == EditorTool::Formant);
  CHECK(bar.clickToolGroup(4));
  CHECK(bar.getActiveTool() == EditorTool::Amplitude);
  // 0.3.12: the Amplitude group lists one Fade tool, not the old pair. The
  // icon shows the active sub-tool and the column lists the other one.
  CHECK(bar.hoverToolGroup(4));
  CHECK(bar.getSubmenuToolCount() == 1);
  CHECK(bar.getSubmenuToolAt(0) == EditorTool::Fade);
  CHECK(bar.clickSubmenu(0));
  CHECK(picked == EditorTool::Fade);
  CHECK(bar.getActiveTool() == EditorTool::Fade);
  CHECK(bar.isToolGroupActive(4));
  CHECK(bar.getDisplayedToolForGroup(4) == EditorTool::Fade);
  CHECK(bar.getSubmenuToolCount() == 1);
  CHECK(bar.getSubmenuToolAt(0) == EditorTool::Amplitude);
  CHECK(bar.clickSubmenu(0));
  CHECK(picked == EditorTool::Amplitude);
  CHECK(bar.getDisplayedToolForGroup(4) == EditorTool::Amplitude);

  std::printf("barra: submenu vertical bajo el icono, clic exacto, F1-F6 y "
              "Basico/Avanzado\n");
}

void narrowWindowAndEdge() {
  ToolbarComponent bar;
  bar.setSize(960, 60); // minimo real de la ventana principal
  bar.setUiMode(EditorUiMode::Advanced);
  bar.resized();

  for (int i = 0; i < 6; ++i) {
    const auto b = bar.getToolButtonBounds(i);
    CHECK(!b.isEmpty());
    CHECK(b.getX() >= 0);
    CHECK(b.getRight() <= bar.getWidth());
    CHECK(b.getBottom() <= bar.getHeight());
  }

  // El ultimo grupo y su columna caben cerca del borde derecho.
  CHECK(bar.hoverToolGroup(5));
  CHECK(bar.isSubmenuVisible());
  const auto timingIcon = bar.getToolButtonBounds(5);
  CHECK(bar.getSubmenuBounds().getY() >= timingIcon.getBottom());
  CHECK(bar.getSubmenuBounds().getRight() <= bar.getWidth());
  CHECK(bar.getSubmenuBounds().getX() >= 0);
  for (int i = 0; i < bar.getSubmenuToolCount(); ++i) {
    const auto b = bar.getSubmenuButtonBounds(i);
    CHECK(!b.isEmpty());
    CHECK(b.getRight() <= bar.getWidth());
  }
  CHECK(bar.getSubmenuToolCount() == 2);
  CHECK(bar.getSubmenuToolAt(0) == EditorTool::Separation);
  CHECK(bar.getSubmenuToolAt(1) == EditorTool::SeparationWithSpace);
  CHECK(bar.clickSubmenu(1));
  CHECK(bar.getActiveTool() == EditorTool::SeparationWithSpace);

  // La tarjeta flotante tambien cabe entera cerca del borde.
  canvasPopupMenu::Content::State state;
  state.hasNote = true;
  state.showAdvancedTools = true;
  auto choice = std::make_shared<int>(0);
  canvasPopupMenu::Content content(choice, state);
  int width = 0;
  int height = 0;
  content.getIdealSize(width, height);
  content.setSize(width, height);
  content.resized();
  for (int i = 0; i < 6; ++i) {
    const auto b = content.getGroupButtonBounds(i);
    CHECK(!b.isEmpty());
    CHECK(b.getX() >= 0);
    CHECK(b.getRight() <= content.getWidth());
    CHECK(b.getBottom() <= content.getHeight());
  }
  content.hoverGroupForTest(5);
  for (int i = 0; i < content.getFlyoutCountForTest(); ++i) {
    const auto b = content.getFlyoutButtonBounds(i);
    CHECK(!b.isEmpty());
    CHECK(b.getX() >= 0);
    CHECK(b.getRight() <= content.getWidth());
    CHECK(b.getBottom() <= content.getHeight());
  }

  std::printf("estrecho: 960 px y borde derecho caben en ambas barras\n");
}

void floatingCardDispatch() {
  for (bool hasNote : {false, true}) {
    canvasPopupMenu::Content::State state;
    state.hasNote = hasNote;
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
    // La fila del grupo activo ya esta abierta al construir. El icono del
    // grupo muestra Inclinacion y la fila omite la herramienta activa.
    CHECK(content.getOpenFlyoutGroup() == 1);
    CHECK(content.getGroupToolAt(1) == EditorTool::PitchTilt);
    CHECK(content.getFlyoutLabel(0).isNotEmpty());
    CHECK(content.getFlyoutToolAt(0) == EditorTool::Pitch);
    CHECK(content.getFlyoutToolAt(1) == EditorTool::PitchModulation);
    CHECK(content.getFlyoutToolAt(2) != EditorTool::PitchTilt); // ya en el icono
    // La columna cuelga del icono: misma x y hacia abajo.
    const auto group1 = content.getGroupButtonBounds(1);
    const auto fly0 = content.getFlyoutButtonBounds(0);
    const auto fly1 = content.getFlyoutButtonBounds(1);
    CHECK(!fly0.isEmpty());
    CHECK(!fly1.isEmpty());
    CHECK(fly0.getX() == fly1.getX());
    CHECK(fly0.getBottom() <= fly1.getY());
    CHECK(fly0.getY() >= group1.getBottom() - 4);
    CHECK(std::abs(fly0.getCentreX() - group1.getCentreX()) <= 4);

    // Hover real sobre el icono de Tiempo: el icono muestra Tiempo, asi que
    // la columna trae Separacion y Separacion con espacio (no repite Tiempo).
    CHECK(content.hoverGroupIconAt(5));
    CHECK(content.getOpenFlyoutGroup() == 5);
    CHECK(content.getFlyoutCountForTest() == 2);
    CHECK(content.getFlyoutToolAt(0) == EditorTool::Separation);
    CHECK(content.getFlyoutToolAt(1) == EditorTool::SeparationWithSpace);

    // Evidencia visual de la tarjeta (sin host) en un grupo NO activo: la
    // columna tampoco repite la herramienta que muestra su icono.
    const auto snapshot =
        content.createComponentSnapshot(content.getLocalBounds(), true, 1.0f);
    const auto dir = juce::File::getSpecialLocation(
                         juce::File::tempDirectory)
                         .getChildFile("opencode")
                         .getChildFile("v2-gate");
    dir.createDirectory();
    juce::FileOutputStream stream(dir.getChildFile("card-v2-time.png"));
    if (stream.openedOk())
        juce::PNGImageFormat().writeImageToStream(snapshot, stream);

    // Clic real en la variante Separacion con espacio: codigo completo.
    *choice = 0;
    CHECK(content.clickFlyoutAt(1));
    CHECK(*choice == kEditorToolChoiceBase +
                          static_cast<int>(EditorTool::SeparationWithSpace));
    CHECK(isEditorToolChoice(*choice));

    // Mano (grupo 0) ya no cae fuera del filtro 20..25; Seleccion esta en el
    // icono del grupo, asi que la columna trae Mano y Lupa.
    CHECK(content.hoverGroupIconAt(0));
    CHECK(content.getFlyoutCountForTest() == 2);
    CHECK(content.getFlyoutToolAt(0) == EditorTool::Pan);
    CHECK(content.getFlyoutToolAt(1) == EditorTool::Zoom);
    *choice = 0;
    CHECK(content.clickFlyoutAt(0));
    CHECK(*choice == kEditorToolChoiceBase +
                          static_cast<int>(EditorTool::Pan));

    // Clic real en el icono de grupo: la herramienta que muestra el icono
    // (Inclinacion, la activa), no el default del grupo.
    *choice = 0;
    CHECK(content.clickGroupAt(1));
    CHECK(*choice == kEditorToolChoiceBase +
                          static_cast<int>(EditorTool::PitchTilt));

    // 0.3.12: the Amplitude group exposes the single Fade tool in the card.
    CHECK(content.hoverGroupIconAt(4));
    CHECK(content.getOpenFlyoutGroup() == 4);
    CHECK(content.getFlyoutCountForTest() == 1);
    CHECK(content.getFlyoutToolAt(0) == EditorTool::Fade);
    *choice = 0;
    CHECK(content.clickFlyoutAt(0));
    CHECK(*choice == kEditorToolChoiceBase + static_cast<int>(EditorTool::Fade));

    // 0.4.0 (V6): the Pencil column entry is enabled and selects the tool.
    CHECK(content.hoverGroupIconAt(2));
    CHECK(content.getFlyoutCountForTest() == 1);
    CHECK(content.getFlyoutToolAt(0) == EditorTool::Pencil);
    CHECK(content.isFlyoutLabelEnabled(0));
    *choice = 0;
    CHECK(content.clickFlyoutAt(0));
    CHECK(*choice == kEditorToolChoiceBase +
                          static_cast<int>(EditorTool::Pencil));
  }

  // Basico: cuatro grupos y sin Formante/Amplitud.
  canvasPopupMenu::Content::State basic;
  basic.hasNote = true;
  basic.showAdvancedTools = false;
  auto choice = std::make_shared<int>(0);
  canvasPopupMenu::Content basicContent(choice, basic);
  int width = 0;
  int height = 0;
  basicContent.getIdealSize(width, height);
  basicContent.setSize(width, height);
  basicContent.resized();
  CHECK(basicContent.getVisibleGroupCountForTest() == 4);
  CHECK(!basicContent.clickGroupAt(3));

  std::printf("flotante: fila compartida, hover/clic reales y despacho "
              "completo con y sin nota\n");
}

void floatingPillMatchesTopBar() {
  ToolPill pill;
  pill.setEditorMode(EditorUiMode::Advanced);
  pill.setCurrentTool(EditorTool::Main);
  const juce::Rectangle<int> host(0, 0, 1400, 900);
  pill.showAt({700, 500}, host);
  CHECK(pill.isOpen());
  CHECK(pill.getDisplayedToolAt(0) == EditorTool::Main);

  // Seleccion activa: la columna trae Mano y Lupa, sin repetir Seleccion.
  CHECK(pill.hoverSlotForTest(0));
  CHECK(pill.getOpenSubmenuSlot() == 0);
  CHECK(pill.getSubmenuCount() == 2);
  CHECK(pill.getSubmenuToolAt(0) == EditorTool::Pan);
  CHECK(pill.getSubmenuToolAt(1) == EditorTool::Zoom);
  const auto column = pill.getSubmenuBoundsForTest();
  const auto row0 = pill.getSlotBoundsForTest(0);
  CHECK(!column.isEmpty());
  CHECK(column.getX() == row0.getX());
  CHECK(column.getY() >= row0.getBottom() - 4);

  // Afinacion: el icono muestra Pitch; la columna trae Modulacion y Tilt.
  CHECK(pill.hoverSlotForTest(1));
  CHECK(pill.getSubmenuCount() == 2);
  CHECK(pill.getSubmenuToolAt(0) == EditorTool::PitchModulation);
  CHECK(pill.getSubmenuToolAt(1) == EditorTool::PitchTilt);

  EditorTool picked = EditorTool::Main;
  pill.onToolSelected = [&](EditorTool tool) { picked = tool; };
  CHECK(pill.clickSubmenuForTest(0));
  CHECK(picked == EditorTool::PitchModulation);
  CHECK(!pill.isOpen());

  // Al reabrir, el icono del grupo muestra Modulacion y la columna omite la
  // herramienta activa.
  pill.showAt({700, 500}, host);
  CHECK(pill.getDisplayedToolAt(1) == EditorTool::PitchModulation);
  CHECK(pill.hoverSlotForTest(1));
  CHECK(pill.getSubmenuCount() == 2);
  CHECK(pill.getSubmenuToolAt(0) == EditorTool::Pitch);
  CHECK(pill.getSubmenuToolAt(1) == EditorTool::PitchTilt);
  CHECK(pill.clickSlotForTest(1));
  CHECK(picked == EditorTool::PitchModulation);
  CHECK(!pill.isOpen());

  // Tiempo: Tiempo esta en el icono; la columna trae Separacion y con espacio.
  pill.showAt({700, 500}, host);
  CHECK(pill.hoverSlotForTest(5));
  CHECK(pill.getSubmenuCount() == 2);
  CHECK(pill.getSubmenuToolAt(0) == EditorTool::Separation);
  CHECK(pill.getSubmenuToolAt(1) == EditorTool::SeparationWithSpace);
  CHECK(pill.clickSubmenuForTest(1));
  CHECK(picked == EditorTool::SeparationWithSpace);
  CHECK(!pill.isOpen());

  // 0.4.0 (V6): the Pencil column entry selects it and closes the pill.
  pill.showAt({700, 500}, host);
  CHECK(pill.getDisplayedToolAt(5) == EditorTool::SeparationWithSpace);
  CHECK(pill.hoverSlotForTest(2));
  CHECK(pill.getSubmenuCount() == 1);
  CHECK(pill.getSubmenuToolAt(0) == EditorTool::Pencil);
  CHECK(pill.clickSubmenuForTest(0));
  CHECK(picked == EditorTool::Pencil);
  CHECK(!pill.isOpen());
  pill.showAt({700, 500}, host);
  CHECK(pill.hoverSlotForTest(2));
  CHECK(pill.getSubmenuToolAt(0) == EditorTool::CurveNodes);
  CHECK(pill.clickSubmenuForTest(0));
  CHECK(picked == EditorTool::CurveNodes);
  CHECK(!pill.isOpen());

  // Basico: cuatro grupos; el indice visible 3 es Tiempo.
  pill.setEditorMode(EditorUiMode::Basic);
  pill.showAt({700, 500}, host);
  CHECK(pill.getDisplayedToolAt(3) == EditorTool::Timing);
  CHECK(pill.hoverSlotForTest(3));
  CHECK(pill.getSubmenuCount() == 2); // Separacion y Separacion con espacio
  CHECK(!pill.hoverSlotForTest(4));

  // 0.3.12: Amplitud abre la unica herramienta Fade en la pildora (Avanzado).
  pill.setEditorMode(EditorUiMode::Advanced);
  pill.showAt({700, 500}, host);
  CHECK(pill.hoverSlotForTest(4));
  CHECK(pill.getSubmenuCount() == 1);
  CHECK(pill.getSubmenuToolAt(0) == EditorTool::Fade);
  CHECK(pill.clickSubmenuForTest(0));
  CHECK(picked == EditorTool::Fade);
  CHECK(!pill.isOpen());

  std::printf("flotante: mismo catalogo, icono activo y columna sin duplicar\n");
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

void saveCursorImage(const juce::Image &image, const juce::String &name) {
  auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("opencode")
                 .getChildFile("v0310");
  dir.createDirectory();
  // 4x so the 32 px figures are readable in the review.
  const auto big = image.rescaled(128, 128, juce::Graphics::highResamplingQuality);
  auto file = dir.getChildFile(name);
  file.deleteFile();
  juce::FileOutputStream stream(file);
  if (stream.openedOk())
    juce::PNGImageFormat().writeImageToStream(big, stream);
}

void saveToolIconStrip() {
  // 0.3.11: the same glyph the fixed and floating bars draw, on the dark bar.
  constexpr int cell = 64;
  constexpr int count = kEditorToolCount;
  juce::Image image(juce::Image::ARGB, cell * count, cell, true);
  {
    juce::Graphics g(image);
    g.fillAll(juce::Colours::black);
    for (int i = 0; i < count; ++i) {
      drawGuiIcon(g, iconForTool(static_cast<EditorTool>(i)),
                  juce::Rectangle<float>(static_cast<float>(i * cell + 12),
                                         12.0f,
                                         static_cast<float>(cell - 24),
                                         static_cast<float>(cell - 24)),
                  juce::Colours::white, 2.2f);
    }
  }
  auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("opencode")
                 .getChildFile("v0310");
  dir.createDirectory();
  auto file = dir.getChildFile("toolbar-icons.png");
  file.deleteFile();
  juce::FileOutputStream stream(file);
  if (stream.openedOk())
    juce::PNGImageFormat().writeImageToStream(image, stream);
}

void everyToolHasItsOwnCursorImage() {
  // 0.3.9: the piano-roll cursor of each catalog tool is drawn from the same
  // vector icon as the toolbar; the two contextual gestures have their own.
  for (const auto &group : editorToolGroups()) {
    for (int i = 0; i < juce::jmax(1, group.submenuCount); ++i) {
      const EditorTool tool = i == 0 ? group.tool : group.submenu[static_cast<size_t>(i)];
      const auto image = makeToolCursorImage(
          iconForTool(tool), 32, tool == EditorTool::Formant);
      CHECK(image.isValid());
      CHECK(image.getWidth() == 32 && image.getHeight() == 32);
      saveCursorImage(image, "cursor-badge-" +
                                 juce::String(static_cast<int>(tool)) + "-" +
                                 juce::String(toolLabelKey(tool)) + ".png");
      const auto outlined = makeOutlinedToolCursorImage(iconForTool(tool));
      CHECK(outlined.isValid());
      CHECK(outlined.getWidth() == 32 && outlined.getHeight() == 32);
      saveCursorImage(outlined, "cursor-outline-" +
                                    juce::String(static_cast<int>(tool)) + "-" +
                                    juce::String(toolLabelKey(tool)) + ".png");
    }
  }
  const auto stretch = makeStretchCursorImage();
  CHECK(stretch.isValid());
  CHECK(stretch.getWidth() == 32 && stretch.getHeight() == 32);
  saveCursorImage(stretch, "cursor-stretch.png");
  const auto transition = makeTransitionCursorImage();
  CHECK(transition.isValid());
  CHECK(transition.getWidth() == 32 && transition.getHeight() == 32);
  saveCursorImage(transition, "cursor-transition.png");
  std::printf("cursores: un icono propio por herramienta y dos gestos\n");
}

} // namespace

void contextMenuTrimmedAndResetHover() {
  canvasPopupMenu::Content::State state;
  state.hasNote = true;
  state.showAdvancedTools = true;
  state.canRestore = true;
  state.canRestorePitch = true;
  state.canRestoreTiming = true;
  auto choice = std::make_shared<int>(0);
  canvasPopupMenu::Content content(choice, state);
  int width = 0;
  int height = 0;
  content.getIdealSize(width, height);
  content.setSize(width, height);
  content.resized();

  // 0.6.4: no macros in the context menu; 7 remaining actions.
  CHECK(content.getMainActionCount() == 7);
  const auto restore = content.getMainActionLabel(6);
  CHECK(restore.containsIgnoreCase("Restablecer"));
  for (int i = 0; i < content.getMainActionCount(); ++i) {
    const auto label = content.getMainActionLabel(i);
    CHECK(!label.containsIgnoreCase("Corregir"));
    CHECK(!label.containsIgnoreCase("Cuantizar"));
    CHECK(!label.containsIgnoreCase("Nivelar"));
  }
  // Hover (not click) opens the second card beside the main one.
  CHECK(!content.isResetOpen());
  content.hoverRestoreForTest();
  CHECK(content.isResetOpen());
  CHECK(content.getMainCardBoundsForTest().getRight() <=
        content.getResetCardBoundsForTest().getX());
  CHECK(!content.getResetCardBoundsForTest().intersects(
      content.getMainCardBoundsForTest()));
  for (int i = 0; i < 5; ++i) {
    CHECK(content.isResetButtonVisibleForTest(i));
    CHECK(!content.getResetButtonBoundsForTest(i).isEmpty());
  }
  CHECK(content.getResetLabel(0) == TR("restore.pitch"));
  CHECK(content.getResetLabel(4) == TR("restore.all"));
  CHECK(content.isResetLabelEnabled(0));
  CHECK(!content.isResetLabelEnabled(1));
  CHECK(content.isResetLabelEnabled(3));
  std::printf("contextual: sin macros, Restablecer abre al lado por hover\n");
}

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  Localization::getInstance().setLanguage("es");
  catalogOrderAndVariants();
  topBarSubmenuAndExactDispatch();
  narrowWindowAndEdge();
  floatingCardDispatch();
  contextMenuTrimmedAndResetHover();
  floatingPillMatchesTopBar();
  viewToolsDoNotEdit();
  saveToolIconStrip();
  everyToolHasItsOwnCursorImage();
  std::printf("ToolCatalogTests passed\n");
  return 0;
}



