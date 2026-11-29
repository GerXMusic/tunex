// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V7 (D-407): ownership real de RenderUiController.
//
// Criterio escrito ANTES de medir:
//   - El estado que coordina el render (fase, cola, revisiones, instantaneas,
//     contadores) pertenece al controlador persistente, no a la vista. Una
//     fachada de MainComponent escribe en ESE estado y el snapshot lo ve.
//   - El snapshot es una copia de solo lectura: uno tomado antes de una edicion
//     no cambia despues, y consumirlo no muta el pipeline.
//   - El cierre del pase publica la revision y deja el estado como lo dejaba la
//     vista (mismas fases y revisiones de D-261/D-266/D-287/D-290), sin audio:
//     ese camino ya esta caracterizado en EditRenderCloseTests; aqui solo se
//     comprueba que el snapshot que consumen el timer y el canal MCP dice lo
//     mismo.
//   - La vista ya no declara el estado ni construye controladores temporales.
#include "../Source/Audio/EditorController.h"
#include "../Source/Models/Project.h"
#include "../Source/UI/Main/RenderUiState.h"
#include "../Source/UI/MainComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "TestAssert.h"
#include "V1Probes.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

Project makeProject() {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = 48000;
  juce::AudioBuffer<float> phrase(1, 4800);
  phrase.clear();
  audio.originalWaveform.makeCopyOf(phrase);
  audio.waveform.makeCopyOf(phrase);
  for (int i = 0; i < 3; ++i) {
    Note note(i * 10, i * 10 + 8, 60.0f + static_cast<float>(i));
    note.setOriginalMidiNote(60.0f + static_cast<float>(i));
    project.addNote(note);
  }
  return project;
}

std::string readFile(const std::string &path) {
  std::ifstream file(path, std::ios::binary);
  std::ostringstream out;
  out << file.rdbuf();
  return out.str();
}

} // namespace

// Friend of MainComponent (see there).
struct MainComponentTestAccess {
  MainComponent &mc;

  static void wire(MainComponent &mc, EditorController &controller,
                   PitchUndoManager &history) {
    mc.editorController = &controller;
    mc.undoManager = &history;
    mc.pianoRoll.setProject(controller.getProject());
    mc.pianoRoll.setUndoManager(&history);
  }

  void markRenderDirty() { mc.markRenderDirty(); }
  void serviceEditRender() { mc.serviceEditRender(); }
  void resynthesizeIncremental() { mc.resynthesizeIncremental(); }
  void bypassDebounce() {
    mc.getRenderUiController().state().editRenderRequestedAtMs =
        juce::Time::getMillisecondCounterHiRes() - 1000.0;
  }
};

namespace {

using Phase = RenderState::Phase;

// El estado que la fachada escribe es el del controlador persistente, y el
// snapshot por valor lo refleja. Si alguien devuelve el estado a la vista, la
// fachada escribiria en otro sitio y esta prueba lo delata.
void testPipelineStateBelongsToController() {
  EditorController controller(false);
  PitchUndoManager history(100);
  MainComponent mc(false);
  *controller.getProject() = makeProject();
  MainComponentTestAccess::wire(mc, controller, history);
  MainComponentTestAccess access{mc};

  auto &ui = mc.getRenderUiController();
  CHECK(ui.state().dirtyRevision == 0);
  CHECK(mc.getRenderSnapshot().phase == Phase::Idle);
  CHECK(mc.getRenderSnapshot().deferredBlocks == 0);

  auto &project = *controller.getProject();
  project.getNotes()[0].markDirty();
  project.getNotes()[0].markSynthDirty();
  access.markRenderDirty();

  const auto first = mc.getRenderSnapshot();
  std::printf("V7 fachada: rev=%llu fase=%s cola=%d\n",
              static_cast<unsigned long long>(first.dirtyRevision),
              RenderState::phaseName(first.phase), first.deferredBlocks);
  CHECK(first.dirtyRevision == 1);
  CHECK(first.editRenderScheduled);
  CHECK(first.phase == Phase::Dirty);
  CHECK(first.deferredBlocks == 1);
  // La fachada escribio en el estado de ESTE controlador.
  CHECK(ui.state().dirtyRevision == 1);
  CHECK(ui.state().render.editRenderScheduled);

  // Snapshot por valor: la copia tomada antes no se mueve.
  project.getNotes()[1].markDirty();
  project.getNotes()[1].markSynthDirty();
  access.markRenderDirty();
  CHECK(first.dirtyRevision == 1); // copia detenida
  CHECK(first.deferredBlocks == 1);
  CHECK(mc.getRenderSnapshot().dirtyRevision == 2);
  CHECK(mc.getRenderSnapshot().deferredBlocks == 1); // el rango se fusiono
  CHECK(ui.state().dirtyRevision == 2);
}

// El pase del backend y su cierre, sin audio: la revision publicada y la fase
// que ve el snapshot son las mismas que dejaba la vista (D-287/D-292).
void testBackendPassClosesThroughTheSnapshot() {
  EditorController controller(false);
  PitchUndoManager history(100);
  MainComponent mc(false);
  *controller.getProject() = makeProject();
  MainComponentTestAccess::wire(mc, controller, history);
  MainComponentTestAccess access{mc};

  int requested = 0;
  mc.setOnRequestBackendRender(
      [&requested](const Project &) { ++requested; });

  auto &project = *controller.getProject();
  project.getNotes()[0].markDirty();
  project.getNotes()[0].markSynthDirty();
  access.markRenderDirty();
  access.bypassDebounce();
  access.serviceEditRender();

  const auto inFlight = mc.getRenderSnapshot();
  std::printf("V7 pase: pedidos=%d rev=%llu pas=%llu gen=%u fase=%s\n", requested,
              static_cast<unsigned long long>(inFlight.dirtyRevision),
              static_cast<unsigned long long>(inFlight.passRevision),
              inFlight.generation, RenderState::phaseName(inFlight.phase));
  CHECK(requested == 1);
  CHECK(inFlight.mcpRenderPending);
  CHECK(inFlight.phase == Phase::Rendering);
  CHECK(inFlight.passRevision == inFlight.dirtyRevision);
  CHECK(inFlight.generation == 1);
  CHECK(!inFlight.isQuiescent(false, false, false));

  mc.finishBackendRender(true);

  const auto closed = mc.getRenderSnapshot();
  std::printf("V7 cierre: rev=%llu publicado=%llu fase=%s cola=%d\n",
              static_cast<unsigned long long>(closed.dirtyRevision),
              static_cast<unsigned long long>(closed.publishedRevision),
              RenderState::phaseName(closed.phase), closed.deferredBlocks);
  CHECK(!closed.mcpRenderPending);
  CHECK(!closed.renderPending());
  CHECK(closed.publishedRevision == closed.dirtyRevision);
  CHECK(!closed.audioStale());
  CHECK(closed.phase == Phase::Published);
  CHECK(closed.deferredBlocks == 0);
  CHECK(!project.getNotes()[0].isDirty());
  CHECK(closed.isQuiescent(false, false, false));
}

// D-290: el contador de pases solo cuenta para la revision vigente; el snapshot
// publica 0 cuando pertenece a otra (era lo que el heartbeat hacia en linea).
void testChainPassesFollowTheRevision() {
  EditorController controller(false);
  PitchUndoManager history(100);
  MainComponent mc(false);
  *controller.getProject() = makeProject();
  MainComponentTestAccess::wire(mc, controller, history);

  auto &state = mc.getRenderUiController().state();
  state.dirtyRevision = 9;
  state.chainPassesRevision = 7;
  state.chainPassesForRevision = 3;
  CHECK(mc.getRenderSnapshot().chainPassesForRevision == 0);
  state.chainPassesRevision = 9;
  CHECK(mc.getRenderSnapshot().chainPassesForRevision == 3);

  state.render.mcpRenderPending = true;
  CHECK(!mc.getRenderSnapshot().isQuiescent(false, false, false));
  state.render.mcpRenderPending = false;
  CHECK(mc.getRenderSnapshot().isQuiescent(false, false, false));
  state.lastRetryRevision = 5;
  state.retryAttemptsForRevision = 2;
  const auto retry = mc.getRenderSnapshot();
  CHECK(retry.lastRetryRevision == 5);
  CHECK(retry.retryAttemptsForRevision == 2);
}

// Guarda estructural del cambio de dueno: la vista no declara el pipeline ni
// construye controladores temporales, y el canal local lee el snapshot. No
// sustituye a las pruebas de comportamiento de arriba; fija que no vuelva el
// reparto anterior.
void testStateNoLongerLivesInTheView() {
  const std::string mainHeader =
      readFile(std::string(V7_SOURCE_DIR) + "/UI/MainComponent.h");
  const std::string controllerHeader =
      readFile(std::string(V7_SOURCE_DIR) + "/UI/Main/RenderUiController.h");
  const std::string stateHeader =
      readFile(std::string(V7_SOURCE_DIR) + "/UI/Main/RenderUiState.h");
  const std::string mainSource =
      readFile(std::string(V7_SOURCE_DIR) + "/UI/MainComponent.cpp");
  const std::string mcp =
      readFile(std::string(V7_SOURCE_DIR) + "/UI/Mcp/McpCommandController.cpp");
  CHECK(!mainHeader.empty());
  CHECK(!controllerHeader.empty());
  CHECK(!stateHeader.empty());
  CHECK(!mainSource.empty());
  CHECK(!mcp.empty());

  CHECK(mainHeader.find("RenderState renderState;") == std::string::npos);
  CHECK(mainHeader.find("std::uint64_t dirtyRevision") == std::string::npos);
  CHECK(mainHeader.find("DeferredRenderQueue deferredRenders;") ==
        std::string::npos);
  CHECK(mainHeader.find("RenderUiController renderUi") != std::string::npos);
  CHECK(mainHeader.find("RenderUiSnapshot getRenderSnapshot() const") !=
        std::string::npos);

  CHECK(controllerHeader.find("RenderUiState pipeline;") != std::string::npos);
  CHECK(stateHeader.find("RenderState render;") != std::string::npos);
  CHECK(stateHeader.find("DeferredRenderQueue deferredRenders;") !=
        std::string::npos);
  CHECK(stateHeader.find("std::uint64_t dirtyRevision = 0;") !=
        std::string::npos);

  CHECK(mainSource.find("RenderUiController(*this)") == std::string::npos);
  CHECK(mcp.find("getRenderSnapshot()") != std::string::npos);
  CHECK(mcp.find("owner.renderState") == std::string::npos);
}

// Medida con control: consumir el snapshot no asigna y no es una espera en el
// hilo de mensajes. Se mide contra el heap real (V1Probes) y con el peor
// tiempo por toma; no hay oraculo de rendimiento, solo cota superior.
void testSnapshotCost() {
  EditorController controller(false);
  PitchUndoManager history(100);
  MainComponent mc(false);
  *controller.getProject() = makeProject();
  MainComponentTestAccess::wire(mc, controller, history);
  MainComponentTestAccess access{mc};

  auto *project = controller.getProject();
  project->getNotes()[0].markDirty();
  access.markRenderDirty();

  const int iterations = 20000;
  const auto heapBefore = v1probe::sampleHeap();
  double worstMs = 0.0;
  const double startMs = juce::Time::getMillisecondCounterHiRes();
  RenderUiSnapshot last;
  for (int i = 0; i < iterations; ++i) {
    const double before = juce::Time::getMillisecondCounterHiRes();
    last = mc.getRenderSnapshot();
    const double elapsed = juce::Time::getMillisecondCounterHiRes() - before;
    worstMs = std::max(worstMs, elapsed);
  }
  const double totalMs = juce::Time::getMillisecondCounterHiRes() - startMs;
  const auto heapAfter = v1probe::sampleHeap();
  const auto delta = v1probe::between(heapBefore, heapAfter);

  std::printf("V7 snapshot: %d tomas, peor %.4f ms, media %.6f ms, "
              "sizeof(RenderUiState)=%d\n",
              iterations, worstMs, totalMs / iterations,
              static_cast<int>(sizeof(RenderUiState)));
  std::printf("V7 snapshot: rev=%llu cola=%d\n",
              static_cast<unsigned long long>(last.dirtyRevision),
              last.deferredBlocks);
  v1probe::printHeapDelta("V7 snapshot", delta);
  CHECK(last.dirtyRevision == 1);
  if (delta.available) {
    CHECK(delta.blocks == 0);
    CHECK(delta.bytes == 0);
  }
  CHECK(worstMs < 0.5); // una toma nunca es una espera del hilo de mensajes
}

} // namespace

int main() {
  std::cout << std::unitbuf;
  testPipelineStateBelongsToController();
  testBackendPassClosesThroughTheSnapshot();
  testChainPassesFollowTheRevision();
  testStateNoLongerLivesInTheView();
  testSnapshotCost();
  std::printf("V7RenderOwnershipTests: el pipeline es del controlador, la vista "
              "compone y el consumidor lee un snapshot (D-407)\n");
  return 0;
}
