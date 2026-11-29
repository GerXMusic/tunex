// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "DeferredRenderQueue.h"
#include "RenderState.h"

#include <atomic>
#include <cstdint>
#include <utility>
#include <vector>

// V7 (D-407): el estado que coordina el render de la UI tiene dueno.
//
// Hasta V6, `RenderUiController` no tenia estado: cada fachada de
// MainComponent construia un controlador temporal y los flags, la cola, las
// revisiones y las instantaneas vivian sueltos en MainComponent. El controlador
// no podia retener nada entre dos llamadas (el flag de resintesis pendiente se
// prestaba desde la vista) y el estado no viajaba con quien lo coordina.
//
// Este tipo agrupa exactamente los mismos campos, con el mismo significado y la
// misma vida (D-261/D-266). No cambia ninguna decision: los cuerpos de
// `RenderUiController.cpp` y `RenderCompletion.cpp` siguen en el mismo orden y
// solo cambian de sitio donde leen y escriben.
//
// Hilos: todo esto es del hilo de mensajes (UI, timer, MCP). Nada de aqui se
// toca desde el hilo de audio; `pendingIncrementalResynth` es el unico atomico
// y lo consume la cadena asincrona del backend, que ya lo recibia prestado.
struct RenderUiState
{
    // D-266: estado derivado del render (fase, pase en vuelo, vigilante).
    RenderState render;
    // P1b fase 6: cola de bloques sucios que esperan a Play o al guardado.
    DeferredRenderQueue deferredRenders;

    // D-227: revision de edicion vigente y la que pidio el pase en vuelo.
    std::uint64_t dirtyRevision = 0;
    std::uint64_t flushRenderRevision = 0;
    // D-287: revision que representa el audio ya publicado.
    std::uint64_t publishedRevision = 0;
    std::uint64_t lastCatchUpRevision = 0;

    // D-290: contabilidad de pases de la cadena de Play/carga.
    int chainPassesForRevision = 0;
    std::uint64_t chainPassesRevision = 0;
    static constexpr int kMaxChainPassesPerRevision = 8;
    int chainPassesTotal = 0;
    static constexpr int kMaxChainPassesTotal = 32;

    // D-285: presupuesto de reintento tras un cierre fallido, por revision.
    std::uint64_t lastRetryRevision = 0;
    int retryAttemptsForRevision = 0;
    static constexpr double kRetryBackoffMs = 1500.0;
    static constexpr int kMaxRetryAttempts = 3;

    // D-254: lo que el pase en vuelo incluyo, por revision de nota.
    std::vector<std::pair<int, std::uint64_t>> flushDirtyNoteSnapshot;
    // D-292: identidad estructural de la instantanea (split/merge la invalida).
    int flushSnapshotNoteCount = 0;
    int flushF0SnapshotStart = -1;
    int flushF0SnapshotEnd = -1;
    std::uint64_t flushF0SnapshotRevision = 0;
    bool flushSnapshotValid = false;

    // D-249: instante en que se agendo el render de la edicion (debounce).
    double editRenderRequestedAtMs = 0.0;

    // P1b: el Play espera al flush; el guardado se reanuda al cerrar la cadena.
    bool playAfterFlush = false;
    double flushResumePosition = 0.0;
    bool resumeSaveAfterFlush = false;
    bool saveAsAfterFlush = false;

    // Coalescing del render asincrono del backend (ya era atomico).
    std::atomic<bool> pendingIncrementalResynth { false };

    RenderUiState() = default;
    RenderUiState(const RenderUiState &) = delete;
    RenderUiState &operator=(const RenderUiState &) = delete;
};

// Lectura de solo valor: el timer, el canal MCP y los tests consumen esto.
// Es una copia, no una vista: mutar el controlador despues no cambia un
// snapshot ya tomado, y leerlo no puede observar media secuencia de campos.
struct RenderUiSnapshot
{
    RenderState::Phase phase = RenderState::Phase::Idle;
    std::uint32_t generation = 0;
    std::uint64_t passRevision = 0;
    int passStartFrame = 0;
    int passEndFrame = 0;

    bool editRenderScheduled = false;
    bool editRenderInFlight = false;
    bool mcpRenderPending = false;
    bool flushChainActive = false;
    bool deferredRenderPending = false;
    int deferredBlocks = 0;

    std::uint64_t dirtyRevision = 0;
    std::uint64_t publishedRevision = 0;
    // D-290: 0 cuando el contador pertenece a otra revision.
    std::uint64_t chainPassesForRevision = 0;
    std::uint64_t lastRetryRevision = 0;
    int retryAttemptsForRevision = 0;

    bool playAfterFlush = false;
    bool resumeSaveAfterFlush = false;

    bool renderPending() const
    {
        return editRenderInFlight || mcpRenderPending || flushChainActive;
    }

    bool audioStale() const { return publishedRevision < dirtyRevision; }

    bool isQuiescent(bool hasDirtyNotes, bool hasF0DirtyRange,
                     bool backendFlushActive) const
    {
        return !hasDirtyNotes && !hasF0DirtyRange && !renderPending() &&
               !backendFlushActive;
    }
};
