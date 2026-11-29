// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "RenderSafety.h"
#include "RenderScheduler.h"

#include <cstdint>

/**
 * V2 / D-395: el borde del render, en un solo sitio.
 *
 * `EditorController` es el unico productor que llama a `synthesizeRegion`
 * (VST3 y standalone). Este tipo envuelve esa llamada con la politica de
 * D-393 sin tocar el DSP:
 *
 *   beginChain   identidad de la fuente y job de la cadena.
 *   beginBlock   precondiciones del bloque (fuente, rango, frescura) y copia
 *                del tramo anterior para que publicar sea todo o nada.
 *   publishBlock postcondiciones (finitos, longitud, costura) y REVALIDACION:
 *                lo que el pase escribio se juzga tambien contra el proyecto de
 *                AHORA (notas, revision F0 y fuente, V5/D-405). Si algo cambio
 *                durante el pase o el audio no es publicable, el tramo vuelve a
 *                ser el anterior (RAM o vertido temporal) y el bloque y su
 *                vecino solapado quedan sucios: se re-renderizan enteros.
 *   endChain     cierre; deja el estado para la cadena siguiente.
 *
 * No decide el orden de la cadena (eso es D-261/D-292): solo dice si un pase
 * puede empezar y si lo que escribio se puede publicar. Se usa desde el hilo
 * de mensajes.
 */
namespace renderSafety {

class RenderEdge
{
public:
    struct BlockDecision
    {
        // El pase puede renderizar el bloque. Si es false, `error` dice por que.
        bool run = false;
        RenderError error = RenderError::None;
    };

    void beginChain(const Project &project, int blockCount);

    // Precondiciones + staging del bloque `blockIndex`. Si el bloque es viejo,
    // marca su tramo y el de su vecino solapado en `project`.
    BlockDecision beginBlock(const renderPlan::Plan &plan, int blockIndex,
                             Project &project);

    // Postcondiciones del bloque recien renderizado, revalidando antes contra
    // el proyecto vivo. Devuelve false si el audio no se pudo publicar (ya
    // restaurado y re-marcado).
    bool publishBlock(Project &project, const renderPlan::Plan &plan,
                      int blockIndex);

    void cancelChain();
    void endChain(bool success);

    const renderScheduler::Scheduler &scheduler() const { return scheduler_; }
    const SourceIdentity &source() const { return source_; }
    const LastGoodRegistry &lastGood() const { return lastGood_; }
    // V5: lo que el pase lleva copiado del tramo (RAM o vertido a disco).
    const BlockStaging &staging() const { return staging_; }

    void reset();

private:
    // Marca sucias (subiendo la revision) las notas del bloque y de los
    // bloques del plan que lo solapan por el padding D-248.
    static void markNeighborhoodDirty(const renderPlan::Plan &plan, int blockIndex,
                                      Project &project);

    renderScheduler::Scheduler scheduler_;
    SourceIdentity source_;
    LastGoodRegistry lastGood_;
    BlockStaging staging_;
    LastGoodRegistry::Stamp stamp_;
};

} // namespace renderSafety
