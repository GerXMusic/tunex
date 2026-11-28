// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V1 (D-393): orden de transiciones de D-261 en los tres caminos.
//
// D-261 documentó cinco flags en vez de unificarlos porque cada uno cubre un
// borde distinto y unificarlos cambiaba el orden de tres caminos: edición
// (política A), Play/carga (cadena de flush) y MCP (canal de control).
// `RenderState` (D-266) los agrupa sin cambiar esos significados. Este test
// fija, camino por camino, el ORDEN observable de fases y la independencia
// entre caminos; V2 puede mover la implementación del borde pero no este orden.
//
// Criterio escrito ANTES de medir:
//   - Edición: Idle -> Dirty -> Rendering -> Dirty (cola) -> Published.
//   - Play: con la cadena activa nunca se sale de Rendering, aunque la cola se
//     vacíe; Published solo después de cerrar la cadena.
//   - MCP: Rendering desde la petición; encadenar peticiones no reinicia el
//     reloj del vigilante D-285; Published al cerrar.
//   - Ningún cierre de un camino publica si otro camino sigue pendiente.
//   - Un render descartado no publica: sin generación nueva no hay Published.

#include "../Source/UI/Main/RenderState.h"
#include "TestAssert.h"

#include <iostream>
#include <string>
#include <vector>

namespace {

using Phase = RenderState::Phase;

std::string name(Phase phase) { return RenderState::phaseName(phase); }

void checkOrder(const RenderState &state, Phase expected, const char *label,
                int line) {
  if (state.phase() != expected) {
    std::fprintf(stderr, "FAILED: %s en %s:%d (fase %s, esperada %s)\n", label,
                 __FILE__, line, name(state.phase()).c_str(),
                 name(expected).c_str());
    std::exit(1);
  }
}

#define CHECK_PHASE(state, expected, label)                                    \
  checkOrder((state), (expected), (label), __LINE__)

// Camino de edición: el gesto programa el render (debounce D-249), el backend
// lo lanza, publica y deja la cola de bloques sucios hasta vaciarla.
void pathEdit() {
  RenderState state;
  CHECK_PHASE(state, Phase::Idle, "edicion/reposo");
  CHECK(state.isQuiescent(false, false, false));

  state.editRenderScheduled = true;
  CHECK_PHASE(state, Phase::Dirty, "edicion/programada");
  // El debounce no cuenta para el reposo de D-261: lo que cuenta es el Project
  // (notas y rango F0 sucios) y el render en vuelo.
  CHECK(state.isQuiescent(false, false, false));

  state.editRenderScheduled = false;
  state.editRenderInFlight = true;
  state.noteRenderInFlight(100.0);
  CHECK_PHASE(state, Phase::Rendering, "edicion/en vuelo");

  // Cierre bueno: se publica la revisión y quedan bloques en la cola.
  state.editRenderInFlight = false;
  state.noteRenderClosed();
  state.passRevision = 4;
  state.generation = 1;
  state.deferredRenderPending = true;
  CHECK_PHASE(state, Phase::Dirty, "edicion/publicada con cola");
  CHECK(!state.isQuiescent(false, true, false)); // rango F0 sucio

  state.deferredRenderPending = false;
  CHECK_PHASE(state, Phase::Published, "edicion/reposo tras la cola");
  CHECK(state.isQuiescent(false, false, false));
  std::cout << "edicion: Idle -> Dirty -> Rendering -> Dirty -> Published\n";
}

// Camino de Play/carga: la cadena renderiza bloque a bloque. Mientras la
// cadena vive no se publica, ni siquiera con la cola vacía entre bloques.
void pathPlay() {
  RenderState state;
  state.flushChainActive = true;
  state.deferredRenderPending = true;
  CHECK_PHASE(state, Phase::Rendering, "play/primer bloque");

  state.deferredRenderPending = false;
  CHECK_PHASE(state, Phase::Rendering, "play/cola vacia, cadena viva");

  state.deferredRenderPending = true;
  CHECK_PHASE(state, Phase::Rendering, "play/siguiente bloque");

  state.deferredRenderPending = false;
  state.flushChainActive = false;
  state.generation = 2;
  CHECK_PHASE(state, Phase::Published, "play/fin de cadena");
  CHECK(state.isQuiescent(false, false, false));
  std::cout << "play: Rendering durante toda la cadena, Published al cerrar\n";
}

// Camino MCP: una petición del canal de control. El vigilante D-285 no reinicia
// su reloj al encadenar bloques ni dispara con una petición viva.
void pathMcp() {
  RenderState state;
  state.mcpRenderPending = true;
  state.noteRenderInFlight(50.0);
  CHECK_PHASE(state, Phase::Rendering, "mcp/peticion");
  CHECK(state.inFlightSinceMs == 50.0);
  CHECK(!state.shouldRescueStall(9000.0, 1)); // hay render vivo

  state.noteRenderInFlight(500.0);
  CHECK(state.inFlightSinceMs == 50.0); // el primer instante se conserva
  CHECK(!state.shouldRescueStall(3000.0, 1));

  state.mcpRenderPending = false;
  state.noteRenderClosed();
  state.generation = 3;
  CHECK_PHASE(state, Phase::Published, "mcp/cierre");
  CHECK(!state.shouldRescueStall(9000.0, 1)); // ya no hay nada pendiente
  std::cout << "mcp: Rendering con peticion viva; Published al cerrar\n";
}

// Los tres caminos comparten el tipo pero no se pisan: el cierre de uno no
// publica mientras otro sigue pendiente, y Rendering gana a Dirty siempre.
void crossPath() {
  RenderState state;
  state.editRenderScheduled = true;
  state.mcpRenderPending = true;
  CHECK_PHASE(state, Phase::Rendering, "cruce/edicion+MCP");

  // Cierra la edición con el MCP vivo: sigue Rendering.
  state.editRenderScheduled = false;
  state.editRenderInFlight = true;
  state.editRenderInFlight = false;
  state.noteRenderClosed();
  state.generation = 1;
  CHECK_PHASE(state, Phase::Rendering, "cruce/edicion cerrada, MCP vivo");

  // Cierra MCP con bloques en la cola: queda Dirty, no Published.
  state.mcpRenderPending = false;
  state.deferredRenderPending = true;
  CHECK_PHASE(state, Phase::Dirty, "cruce/MCP cerrado, cola viva");

  state.deferredRenderPending = false;
  CHECK_PHASE(state, Phase::Published, "cruce/todo cerrado");

  // Un render descartado no avanza la generación: no hay Published.
  RenderState discarded;
  discarded.editRenderInFlight = true;
  discarded.noteRenderClosed();
  discarded.editRenderInFlight = false;
  CHECK_PHASE(discarded, Phase::Idle, "cruce/descartado sin generacion");
  discarded.editRenderScheduled = true;
  CHECK_PHASE(discarded, Phase::Dirty, "cruce/descartado con cola");
  std::cout << "cruce: ningun camino publica mientras otro esta pendiente\n";
}

} // namespace

int main() {
  pathEdit();
  pathPlay();
  pathMcp();
  crossPath();
  std::printf("RenderTransitionCharTests: los tres caminos conservan su orden "
              "(D-261)\n");
  return 0;
}
