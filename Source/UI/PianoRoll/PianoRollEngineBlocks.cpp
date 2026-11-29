// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// A1 (D-410): the engine a render pass shows in the top bar indicator. It lives
// in its own translation unit because PianoRollComponent.cpp is at the size
// ratchet and the guard forbids growing it (the rule is to split, not to raise).

#include "../PianoRollComponent.h"

SynthesisEngineType
PianoRollComponent::getRenderIndicatorEngine(int startFrame, int endFrame)
{
  // El indicador cuenta los MISMOS bloques visuales que pinta el cajon Motor,
  // asi que no puede discrepar con lo que el usuario ve. La cache de bloques
  // ya existe para el cajon: resolver el color de un pase no mide audio ni
  // reconstruye nada.
  std::vector<SynthesisEngineType> engines;
  if (project != nullptr && endFrame > startFrame)
  {
    const auto &map = ensureEngineBlockMap();
    for (const auto &block : map.blocks)
      if (block.startFrame < endFrame && block.endFrame > startFrame)
        engines.push_back(block.engine);
  }
  return engineBlocks::majorityEngineForIndicator(engines, globalSynthesisEngine);
}
