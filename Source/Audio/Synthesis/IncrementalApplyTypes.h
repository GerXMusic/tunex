#pragma once

// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V2 (D-402): tipos compartidos entre el pase del sintetizador y la tuberia
// asincrona que los mueve entre el worker del apply y el hilo de mensajes.
// Vivieron en el anonimo de IncrementalSynthesizer.cpp; se extraen aqui para
// que el plan del pase y su commit puedan definirse fuera de ese fichero sin
// duplicar tipos.

#include <vector>

namespace synthesisApply
{

/// Un tramo de frames que este pase commitea (D-239/D-292).
struct CommitFrameRange
{
  int start = 0;
  int end = 0;
};

/// Audio desplazado por una edicion de tiempo, con su hueco original.
struct AudioMovePatch
{
  int destinationStartSample = 0;
  std::vector<float> samples;
  int clearStartSample = -1;
  int clearEndSample = -1;
  bool releaseBeforeClear = false;
  bool attackAfterClear = false;
};

} // namespace synthesisApply
