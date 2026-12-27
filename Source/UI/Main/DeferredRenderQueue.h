#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

// P1b (render al Play): coalescing queue for dirty render blocks.
//
// Every editing trigger (pitch edit, parameter change, engine change, MCP,
// undo/redo, DAW automation) marks the blocks it changed here. The edit render
// runs after the debounce (D-249); the Play flush and the save path drain the
// same queue once per dirty block.
//
// Blocks are frame ranges [start, end). Overlapping or adjacent ranges are
// merged, so two edits inside the same silence-bounded block cost one render.
// The queue never decides *how* a block is rendered: the flush callback does,
// and it is called exactly once per pending block.
class DeferredRenderQueue {
public:
  void markBlock(int startFrame, int endFrame) {
    if (endFrame <= startFrame)
      return;
    for (auto &block : blocks) {
      if (startFrame <= block.second && endFrame >= block.first) {
        // Overlap or touch: merge in place, then re-check against the others.
        block.first = std::min(block.first, startFrame);
        block.second = std::max(block.second, endFrame);
        mergeOverlapping();
        return;
      }
    }
    blocks.emplace_back(startFrame, endFrame);
  }

  void clear() { blocks.clear(); }

  bool hasDirty() const { return !blocks.empty(); }

  int dirtyBlockCount() const { return static_cast<int>(blocks.size()); }

  const std::vector<std::pair<int, int>> &pendingBlocks() const {
    return blocks;
  }

  // Renders every pending block exactly once and empties the queue.
  // Returns how many blocks were rendered. Templated so the callback is taken
  // by reference: a std::function would copy the caller's render counter and
  // the test could not see the renders.
  template <typename RenderBlock> int flush(RenderBlock &&renderBlock) {
    const auto pending = blocks;
    blocks.clear();
    for (const auto &block : pending)
      renderBlock(block.first, block.second);
    return static_cast<int>(pending.size());
  }

private:
  void mergeOverlapping() {
    bool merged = true;
    while (merged) {
      merged = false;
      for (std::size_t i = 0; i < blocks.size() && !merged; ++i)
        for (std::size_t j = i + 1; j < blocks.size(); ++j) {
          if (blocks[i].first <= blocks[j].second &&
              blocks[j].first <= blocks[i].second) {
            blocks[i].first = std::min(blocks[i].first, blocks[j].first);
            blocks[i].second = std::max(blocks[i].second, blocks[j].second);
            blocks.erase(blocks.begin() + static_cast<std::ptrdiff_t>(j));
            merged = true;
            break;
          }
        }
    }
    std::sort(blocks.begin(), blocks.end());
  }

  std::vector<std::pair<int, int>> blocks;
};

// P1b fase 6: barrido de render. El estado del indicador sale de esta cola
// (que bloque se esta renderizando y cuantos quedan), nunca del recorrido de
// bloques sucios del proyecto.
namespace sweep {

struct State {
  bool active = false;
  int blockStart = 0;
  int blockEnd = 0;
  int remaining = 0;
};

// Sin bloques pendientes no hay barrido: el indicador no se dibuja. Tampoco
// con la cola llena pero sin render en curso: un bloque sucio espera a Play y
// no es actividad, asi que el barrido no debe quedarse sobre las notas.
inline State fromQueue(const DeferredRenderQueue &queue, bool rendering) {
  State state;
  state.remaining = queue.dirtyBlockCount();
  if (state.remaining == 0 || !rendering)
    return state;

  const auto &blocks = queue.pendingBlocks();
  state.active = true;
  state.blockStart = blocks.front().first;
  state.blockEnd = blocks.front().second;
  return state;
}

// Posicion del borde brillante dentro del bloque, 0..1, en ciclos.
inline float phaseAt(double elapsedSeconds, double periodSeconds = 0.9) {
  if (periodSeconds <= 0.0)
    return 0.0f;
  double phase = std::fmod(elapsedSeconds / periodSeconds, 1.0);
  if (phase < 0.0)
    phase += 1.0;
  return static_cast<float>(phase);
}

} // namespace sweep
