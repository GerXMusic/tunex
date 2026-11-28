// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "RenderSafety.h"

#include <cstdint>

/**
 * V2 / D-395: el scheduler del render, explicito.
 *
 * Hoy el orden de una cadena vive repartido entre cinco flags de `RenderState`
 * (D-261), el plan inmutable de D-292 y los contadores de re-lanzamiento de
 * `RenderUiController` (D-290). Este tipo no los sustituye ni cambia su orden:
 * es el registro de UNA cadena —que plan corre, que bloque se publico, cual se
 * descarto, cuantas veces se reintento— y la politica de admision de la
 * siguiente (coalescing y latest-plan-wins).
 *
 * Reglas (D-393/D-395):
 *   - Una cola. Un solo job en vuelo y, como mucho, uno en espera.
 *   - Coalescing: una peticion identica (misma revision estructural y mismo
 *     `sourceEpoch`) al job en vuelo no crea trabajo nuevo.
 *   - Latest-plan-wins: una peticion con revision mayor reemplaza al job en
 *     espera. La cadena en vuelo no se reescribe: termina su plan (D-292).
 *   - Reintento con presupuesto: solo `DspFailure` se reintenta, y como mucho
 *     `kRetryBudget` veces por revision.
 *   - `StalePlan` no se reintenta: el bloque se descarta entero y se pide un
 *     plan nuevo (la nota sigue sucia y el cierre ya re-lanza la cadena).
 */
namespace renderScheduler {

enum class State
{
    Idle = 0,
    Queued,
    Running,
    Published,
    Failed,
    Cancelled
};

const char *describe(State state);

struct Job
{
    // Revision estructural del proyecto de la que salio el plan.
    std::uint64_t revision = 0;
    std::uint64_t sourceEpoch = 0;
    int blockCount = 0;
    int firstBlock = 0;
};

class Scheduler
{
public:
    static constexpr int kRetryBudget = 2;

    enum class Admission
    {
        // No habia nada en vuelo: el job arranca.
        Run,
        // Identico al que ya corre: se cuenta y no se duplica el trabajo.
        Coalesce,
        // Revision nueva: reemplaza al job en espera (latest-plan-wins).
        Supersede
    };

    Admission request(const Job &job);

    // Un pase de la cadena en vuelo empieza por `blockIndex`.
    bool beginPass(int blockIndex);
    void passPublished(int blockIndex);
    // El bloque es viejo: se descarta entero, no se publica y pide plan nuevo.
    void passDropped(renderSafety::RenderError error);
    // El bloque fallo y, si el presupuesto lo permite, se reintenta.
    void passFailed(renderSafety::RenderError error);
    void passCancelled();
    // Cierre de la cadena. `success` es el del ultimo pase del plan.
    void endChain(bool success);

    State state() const { return state_; }
    const Job &job() const { return job_; }
    bool hasQueuedJob() const { return hasQueued_; }
    Job takeQueuedJob();
    int blockIndex() const { return blockIndex_; }

    int requests() const { return requests_; }
    int coalesced() const { return coalesced_; }
    int publishedBlocks() const { return publishedBlocks_; }
    int droppedBlocks() const { return droppedBlocks_; }
    int retriesUsed() const { return retriesUsed_; }
    bool retryAllowed() const;
    bool needsNewPlan() const { return needsNewPlan_; }
    renderSafety::RenderError lastError() const { return lastError_; }

    void reset();

private:
    State state_ = State::Idle;
    Job job_;
    Job queued_;
    bool hasQueued_ = false;
    int blockIndex_ = -1;

    int requests_ = 0;
    int coalesced_ = 0;
    int publishedBlocks_ = 0;
    int droppedBlocks_ = 0;
    int retriesUsed_ = 0;
    // Revision a la que pertenecen los reintentos ya gastados.
    std::uint64_t retryRevision_ = 0;
    bool needsNewPlan_ = false;
    renderSafety::RenderError lastError_ = renderSafety::RenderError::None;
};

} // namespace renderScheduler
