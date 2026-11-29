// P1b (render al Play) - fases 1 y 2.
//
// Grupo "deferred": la cola de bloques sucios. Cierra los cuatro criterios de
// P1b: editar -> 0 renders; Play con bloques sucios -> 1 render por bloque;
// Play sin ediciones -> 0; undo -> 0 hasta Play.
//
// Grupo "wiring": invariantes sobre el codigo real de MainComponent.cpp y del
// historial. Editar y undo no pueden volver a llamar a resynthesizeIncremental,
// y el Play de la UI tiene que vaciar los bloques sucios antes de arrancar.
#include "../Source/UI/Main/DeferredRenderQueue.h"
#include "TestAssert.h"
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

// Counts renders instead of producing audio: what the queue promises is the
// number of render calls, not their content.
struct RenderCounter {
  int renders = 0;
  std::vector<std::pair<int, int>> rendered;
  void operator()(int startFrame, int endFrame) {
    ++renders;
    rendered.emplace_back(startFrame, endFrame);
  }
};

std::string readFile(const std::string &path) {
  std::ifstream file(path, std::ios::binary);
  std::ostringstream out;
  out << file.rdbuf();
  return out.str();
}

int countOccurrences(const std::string &haystack, const std::string &needle) {
  if (needle.empty())
    return 0;
  int count = 0;
  for (std::size_t pos = haystack.find(needle); pos != std::string::npos;
       pos = haystack.find(needle, pos + needle.size()))
    ++count;
  return count;
}

// A single edit: mark the block it touched, render nothing.
void testEditRendersNothing() {
  DeferredRenderQueue queue;
  RenderCounter counter;
  queue.markBlock(100, 200); // pitch edit finished
  CHECK(queue.hasDirty());
  CHECK(counter.renders == 0);
  CHECK(queue.dirtyBlockCount() == 1);
}

// Play with dirty blocks: one render per block, no more, no fewer.
void testPlayRendersOnePerDirtyBlock() {
  DeferredRenderQueue queue;
  RenderCounter counter;
  queue.markBlock(0, 80);
  queue.markBlock(400, 480);
  queue.markBlock(900, 980);
  CHECK(counter.renders == 0);
  const int flushed = queue.flush(counter);
  CHECK(flushed == 3);
  CHECK(counter.renders == 3);
  CHECK(!queue.hasDirty());
}

// Two edits inside the same block cost one render, not two.
void testEditsInOneBlockCoalesce() {
  DeferredRenderQueue queue;
  RenderCounter counter;
  queue.markBlock(100, 160);
  queue.markBlock(120, 200);
  queue.markBlock(180, 220);
  CHECK(queue.dirtyBlockCount() == 1);
  queue.flush(counter);
  CHECK(counter.renders == 1);
  CHECK(counter.rendered[0].first == 100);
  CHECK(counter.rendered[0].second == 220);
}

// Play without edits: nothing queued, nothing rendered.
void testPlayWithoutEditsRendersNothing() {
  DeferredRenderQueue queue;
  RenderCounter counter;
  CHECK(!queue.hasDirty());
  const int flushed = queue.flush(counter);
  CHECK(flushed == 0);
  CHECK(counter.renders == 0);
}

// Undo also only marks: it stays at 0 renders until Play.
void testUndoRendersNothingUntilPlay() {
  DeferredRenderQueue queue;
  RenderCounter counter;
  queue.markBlock(100, 200); // edit
  queue.flush(counter);
  CHECK(counter.renders == 1);
  queue.markBlock(100, 200); // undo of that edit
  CHECK(counter.renders == 1);
  queue.flush(counter); // play
  CHECK(counter.renders == 2);
}

// An empty range is not a block.
void testEmptyRangeIgnored() {
  DeferredRenderQueue queue;
  RenderCounter counter;
  queue.markBlock(50, 50);
  queue.markBlock(80, 40);
  CHECK(!queue.hasDirty());
  CHECK(queue.flush(counter) == 0);
}

void testSourceWiring() {
  const std::string mainComponent =
      readFile(std::string(P1B_SOURCE_DIR) + "/UI/MainComponent.cpp");
  CHECK(!mainComponent.empty());
  // T2: el render vive en los controladores; MainComponent solo reenvia.
  const std::string renderUi =
      readFile(std::string(P1B_SOURCE_DIR) + "/UI/Main/RenderUiController.cpp");
  const std::string renderCompletion =
      readFile(std::string(P1B_SOURCE_DIR) + "/UI/Main/RenderCompletion.cpp");
  // U3: el constructor se partio; los disparadores viven tambien en el wiring.
  const std::string wiring =
      readFile(std::string(P1B_SOURCE_DIR) + "/UI/MainComponentWiring.cpp");
  CHECK(!renderUi.empty());
  CHECK(!renderCompletion.empty());
  CHECK(!wiring.empty());

  // Phase 1: every editing trigger only marks. The flush primitive is the
  // only remaining caller of resynthesizeIncremental.
  const int marks = countOccurrences(mainComponent, "markRenderDirty();") +
                    countOccurrences(wiring, "markRenderDirty();");
  const int renders =
      countOccurrences(renderUi, "resynthesizeIncremental();") +
      countOccurrences(renderCompletion, "resynthesizeIncremental();");
  std::cout << "markRenderDirty()=" << marks
            << " resynthesizeIncremental()=" << renders << "\n";
  CHECK(marks >= 7);
  // D-227 adds the third: the flush chain re-renders when an edit arrived
  // while the requested render was in flight. D-249 (politica A) adds the
  // fourth: the debounced edit render served from the UI timer. D-285/2 quito
  // el quinto (el reintento de un cierre fallido ya no arranca un render
  // inmediato: deja el pase agendado). T2: el recuento sigue a los cuatro
  // disparadores, que viven en los controladores (MainComponent solo reenvia).
  CHECK(renders == 4);

  // D-227/D-254: un cierre limpia solo la instantanea del pase (por revision);
  // lo que llego despues conserva su dirty y se renderiza en su propio pase.
  CHECK(renderUi.find("++pipeline.dirtyRevision;") != std::string::npos);
  const auto finishHook =
      renderCompletion.find("void RenderUiController::finishBackendRender");
  CHECK(finishHook != std::string::npos);
  const auto perPassClear =
      renderCompletion.find("->clearDirtyForPass(", finishHook);
  const auto stillGuard = renderCompletion.find("if (stillDirty)", finishHook);
  CHECK(perPassClear != std::string::npos);
  CHECK(stillGuard != std::string::npos);
  CHECK(perPassClear < stillGuard);
  // El barrido global ya no puede volver en el cierre del plugin.
  CHECK(renderCompletion.find("->clearAllDirty();", finishHook) ==
        std::string::npos);

  // Phase 2: the UI Play flushes the dirty blocks before starting playback.
  // U3: el cableado del transporte vive en MainComponentWiring.cpp.
  // V7 (D-407): el cableado delega en el controlador persistente; la secuencia
  // (vaciar y solo entonces arrancar) vive en su cuerpo, no en la vista.
  const auto playHook = wiring.find("toolbar.onPlay");
  CHECK(playHook != std::string::npos);
  const std::string playBody = wiring.substr(playHook, 300);
  std::cout << "onPlay body: " << playBody << "\n";
  CHECK(playBody.find("startPlaybackWithFlush()") != std::string::npos);
  const auto playbackStart =
      renderUi.find("RenderUiController::startPlaybackWithFlush");
  CHECK(playbackStart != std::string::npos);
  const std::string playback = renderUi.substr(playbackStart, 700);
  CHECK(playback.find("flushDirtyBlocks()") != std::string::npos);
  CHECK(playback.find("flushDirtyBlocks()") < playback.find("play();"));

  // D-292: la instantánea del cierre se casa por índice, así que un split/merge
  // durante el render la invalida: el cierre tiene que detectar el cambio de
  // estructura y no limpiar nada (la cadena siguiente reconstruye el plan).
  CHECK(renderCompletion.find("flushSnapshotNoteCount") != std::string::npos);
  CHECK(renderCompletion.find("structureChanged") != std::string::npos);

  // History: 100 steps, without renders of previous states.
  const std::string undoManager =
      readFile(std::string(P1B_SOURCE_DIR) + "/Undo/PitchUndoManager.h");
  CHECK(!undoManager.empty());
  CHECK(undoManager.find("maxHistory = 100") != std::string::npos);
}

} // namespace

int main(int argc, char **argv) {
  std::cout << std::unitbuf;
  const std::string group = argc > 1 ? argv[1] : "deferred";
  if (group == "wiring") {
    testSourceWiring();
    std::cout << "P1b wiring passed\n";
    return 0;
  }
  testEditRendersNothing();
  testPlayRendersOnePerDirtyBlock();
  testEditsInOneBlockCoalesce();
  testPlayWithoutEditsRendersNothing();
  testUndoRendersNothingUntilPlay();
  testEmptyRangeIgnored();
  std::cout << "P1b deferred passed\n";
  return 0;
}
