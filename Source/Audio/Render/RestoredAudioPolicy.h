// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include <cstdint>

// 0.5.9 (D-494): qué audio restaurado se acepta al abrir un proyecto ARA.
//
// modelRevision identifica el modelo guardado (notas + parámetros) y
// audioRevision identifica el modelo que produjo el audio persistido. Si no
// coinciden, el audio es de una edición anterior y no puede publicarse: se
// descarta y el proyecto queda marcado para re-render. Un archivo viejo
// (ambas cero) se sigue tratando como hoy: se confía en el audio guardado.
struct RestoredAudioDecision
{
    bool useProcessedAudio = false;
    bool needsRender = false;
};

inline RestoredAudioDecision decideRestoredAudio(std::uint64_t modelRevision,
                                                 std::uint64_t audioRevision,
                                                 bool hasProcessedAudio)
{
    RestoredAudioDecision decision;
    if (!hasProcessedAudio)
        return decision;

    if (audioRevision == 0 || audioRevision == modelRevision)
    {
        decision.useProcessedAudio = true;
        return decision;
    }

    decision.needsRender = true;
    return decision;
}
