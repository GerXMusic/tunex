// P1b fase 6 - indicador de barrido.
//
// El barrido se dibuja desde la cola de bloques pendientes: que bloque se esta
// renderizando y cuantos quedan. Sin cola, o con la cola llena pero sin render
// en curso, no hay barrido. El estado vive en sweep::fromQueue (Source/UI/Main/
// DeferredRenderQueue.h) y el renderer del blob (NoteRenderer) lo recibe ya
// resuelto; el invariante comprueba ademas que MainComponent tiene la cola como
// miembro y que la alimenta al marcar.
#include "../Source/UI/Main/DeferredRenderQueue.h"
#include "TestAssert.h"
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

std::string readFile(const std::string &path) {
  std::ifstream file(path, std::ios::binary);
  std::ostringstream out;
  out << file.rdbuf();
  return out.str();
}

// Sin bloques pendientes: el indicador no se dibuja.
void testNoQueueNoSweep() {
  DeferredRenderQueue queue;
  const auto state = sweep::fromQueue(queue, true);
  CHECK(!state.active);
  CHECK(state.remaining == 0);
  CHECK(state.blockEnd == state.blockStart);
}

// Con un bloque pendiente y un render en curso: barrido activo, con ese bloque
// y 1 restante.
void testPendingBlockIsSwept() {
  DeferredRenderQueue queue;
  queue.markBlock(120, 260);
  const auto state = sweep::fromQueue(queue, true);
  CHECK(state.active);
  CHECK(state.remaining == 1);
  CHECK(state.blockStart == 120);
  CHECK(state.blockEnd == 260);
}

// Un bloque sucio esperando a Play no es actividad: no hay barrido sobre las
// notas aunque la cola tenga bloques.
void testPendingWithoutRenderNoSweep() {
  DeferredRenderQueue queue;
  queue.markBlock(120, 260);
  const auto state = sweep::fromQueue(queue, false);
  CHECK(!state.active);
  CHECK(state.remaining == 1);
}

// Varios bloques: se barre el primero de la cola y se cuenta el resto.
void testRemainingCount() {
  DeferredRenderQueue queue;
  queue.markBlock(0, 80);
  queue.markBlock(400, 480);
  queue.markBlock(900, 980);
  auto state = sweep::fromQueue(queue, true);
  CHECK(state.active);
  CHECK(state.remaining == 3);
  CHECK(state.blockStart == 0);
  CHECK(state.blockEnd == 80);

  // Al vaciarse la cola el barrido desaparece.
  int rendered = 0;
  queue.flush([&rendered](int, int) { ++rendered; });
  CHECK(rendered == 3);
  state = sweep::fromQueue(queue, true);
  CHECK(!state.active);
  CHECK(state.remaining == 0);
}

// El borde brillante avanza en ciclos de 0 a 1 y vuelve a empezar.
void testPhaseCycles() {
  CHECK(sweep::phaseAt(0.0) == 0.0f);
  CHECK(sweep::phaseAt(0.45) > 0.4f);
  CHECK(sweep::phaseAt(0.45) < 0.6f);
  CHECK(sweep::phaseAt(0.9) < 0.01f);      // one full period
  CHECK(sweep::phaseAt(1.8) < 0.01f);      // two periods
  CHECK(sweep::phaseAt(-0.45) > 0.4f);     // negative time wraps forward
  CHECK(sweep::phaseAt(0.45, 0.0) == 0.0f); // degenerate period
}

std::string windowAfter(const std::string &text, const std::string &anchor,
                        std::size_t length) {
  const auto pos = text.find(anchor);
  if (pos == std::string::npos)
    return {};
  return text.substr(pos, length);
}

// Invariante sobre el codigo real: la cola es del controlador persistente, se
// alimenta al marcar, y el renderer del blob recibe el barrido.
void testWiring() {
  const std::string mainHeader =
      readFile(std::string(P1B_SOURCE_DIR) + "/UI/MainComponent.h");
  // V7 (D-407): la cola ya no es miembro de la vista; la posee el controlador.
  CHECK(mainHeader.find("RenderUiController renderUi") != std::string::npos);
  const std::string renderStateHeader =
      readFile(std::string(P1B_SOURCE_DIR) + "/UI/Main/RenderUiState.h");
  CHECK(!renderStateHeader.empty());
  CHECK(renderStateHeader.find("DeferredRenderQueue deferredRenders;") !=
        std::string::npos);

  const std::string mainSource =
      readFile(std::string(P1B_SOURCE_DIR) + "/UI/Main/RenderUiController.cpp");
  const std::string mark =
      windowAfter(mainSource, "RenderUiController::markRenderDirty()", 1200);
  CHECK(!mark.empty());
  std::cout << "markRenderDirty: " << mark.substr(0, 260) << "\n";
  CHECK(mark.find("deferredRenders.markBlock(") != std::string::npos);
  CHECK(mark.find("pushSweepState(") != std::string::npos);

  const std::string noteRenderer =
      readFile(std::string(P1B_SOURCE_DIR) + "/UI/PianoRoll/NoteRenderer.h");
  CHECK(noteRenderer.find("setSweepState(") != std::string::npos);

  const std::string noteRendererBody =
      readFile(std::string(P1B_SOURCE_DIR) + "/UI/PianoRoll/NoteRenderer.cpp");
  CHECK(windowAfter(noteRendererBody, "void NoteRenderer::draw(", 1600)
            .find("sweepActive") != std::string::npos);

  const std::string pianoRoll =
      readFile(std::string(P1B_SOURCE_DIR) + "/UI/PianoRollComponent.h");
  CHECK(pianoRoll.find("setSweepState(") != std::string::npos);
}

// D-309: con el cajon Motor abierto no hay linea blanca; el rango sucio se
// expande a la primera/ultima nota del bloque visual y varios bloques dan un
// barrido neutro. El estado sigue saliendo de sweep::fromQueue.
// A1 (D-410): la linea blanca del Overlay se retiro en TODAS las vistas; el
// pase Overlay ya no pinta el barrido. La prueba de pixeles vive en
// RenderIndicatorTests; aqui solo se pina que no vuelva la rama vieja.
void testEngineViewSweepWiring() {
  const std::string noteRendererBody =
      readFile(std::string(P1B_SOURCE_DIR) + "/UI/PianoRoll/NoteRenderer.cpp");
  CHECK(noteRendererBody.find("pass == Pass::Overlay && sweepActive") ==
        std::string::npos);
  CHECK(noteRendererBody.find("engineSweepBarX") != std::string::npos);
  // El barrido de borde se calcula en coordenadas de mundo, como la nota; el
  // scroll lo aplica el Graphics, no la barra.
  const std::string engineSweep = windowAfter(
      noteRendererBody, "D-309: where the border sweep", 1200);
  CHECK(!engineSweep.empty());
  CHECK(engineSweep.find("startSeconds * pixelsPerSecond") != std::string::npos);
  CHECK(engineSweep.find("viewStart") == std::string::npos);

  // La animacion necesita el tick de 60 Hz: la cadena de render solo repinta
  // en los bordes y el barrido se quedaba en el primer frame (fase 0).
  // T2/U3: el tick de 60 Hz vive en TimerController; MainComponent delega.
  const std::string timerSource =
      readFile(std::string(P1B_SOURCE_DIR) + "/UI/Main/TimerController.cpp");
  CHECK(timerSource.find("if (owner.pianoRoll.isSweepActive())") !=
        std::string::npos);
  CHECK(timerSource.find("owner.pianoRoll.repaint();") != std::string::npos);

  const std::string pianoRoll =
      readFile(std::string(P1B_SOURCE_DIR) + "/UI/PianoRollComponent.cpp");
  const std::string sweep =
      windowAfter(pianoRoll, "void PianoRollComponent::setSweepState(", 2600);
  CHECK(!sweep.empty());
  // Expansion al bloque visual y color neutro cuando toca varios.
  CHECK(sweep.find("block.startFrame < sweepEnd") != std::string::npos);
  CHECK(sweep.find("sweepStart = firstFrame") != std::string::npos);
  CHECK(sweep.find("neutral = true") != std::string::npos);
  CHECK(sweep.find("engineColours::forEngine") != std::string::npos);
}

} // namespace

int main() {
  std::cout << std::unitbuf;
  testNoQueueNoSweep();
  testPendingBlockIsSwept();
  testPendingWithoutRenderNoSweep();
  testRemainingCount();
  testPhaseCycles();
  testWiring();
  testEngineViewSweepWiring();
  std::cout << "P1b fase 6 passed\n";
  return 0;
}
