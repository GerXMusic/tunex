// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "RenderScheduler.h"

namespace renderScheduler {

const char *describe(State state)
{
    switch (state)
    {
    case State::Queued:    return "Queued";
    case State::Running:   return "Running";
    case State::Published: return "Published";
    case State::Failed:    return "Failed";
    case State::Cancelled: return "Cancelled";
    case State::Idle:
    default:               return "Idle";
    }
}

bool Scheduler::retryAllowed() const
{
    if (!renderSafety::isRetryable(lastError_))
        return false;
    if (retryRevision_ != job_.revision)
        return true; // el presupuesto de esta revision todavia no se gasto
    return retriesUsed_ < kRetryBudget;
}

Scheduler::Admission Scheduler::request(const Job &job)
{
    ++requests_;

    if (state_ == State::Running || state_ == State::Queued)
    {
        if (job.revision == job_.revision && job.sourceEpoch == job_.sourceEpoch)
        {
            ++coalesced_;
            return Admission::Coalesce;
        }
        // Latest-plan-wins: solo una revision mas nueva reemplaza al job en
        // espera. Un plan viejo que llegue tarde no pisa al nuevo.
        if (hasQueued_ && job.revision <= queued_.revision)
        {
            ++coalesced_;
            return Admission::Coalesce;
        }
        queued_ = job;
        hasQueued_ = true;
        return Admission::Supersede;
    }

    job_ = job;
    state_ = State::Queued;
    hasQueued_ = false;
    blockIndex_ = -1;
    publishedBlocks_ = 0;
    droppedBlocks_ = 0;
    retriesUsed_ = 0;
    retryRevision_ = job_.revision;
    needsNewPlan_ = false;
    lastError_ = renderSafety::RenderError::None;
    return Admission::Run;
}

bool Scheduler::beginPass(int blockIndex)
{
    if (state_ != State::Queued && state_ != State::Running)
        return false;
    if (blockIndex < 0)
        return false;
    state_ = State::Running;
    blockIndex_ = blockIndex;
    return true;
}

void Scheduler::passPublished(int /*blockIndex*/)
{
    if (state_ != State::Running)
        return;
    ++publishedBlocks_;
}

void Scheduler::passDropped(renderSafety::RenderError error)
{
    if (state_ != State::Running)
        return;
    ++droppedBlocks_;
    lastError_ = error;
    // El plan ya no describe el proyecto: hay que reconstruirlo. La cadena en
    // vuelo sigue con sus otros bloques (D-292: no se reescribe a mitad).
    needsNewPlan_ = true;
}

void Scheduler::passFailed(renderSafety::RenderError error)
{
    if (state_ != State::Running)
        return;
    lastError_ = error;
    if (!renderSafety::isRetryable(error))
    {
        state_ = State::Failed;
        return;
    }
    if (retryRevision_ != job_.revision)
    {
        retryRevision_ = job_.revision;
        retriesUsed_ = 0;
    }
    if (retriesUsed_ < kRetryBudget)
    {
        ++retriesUsed_;
        return; // el llamador repite este bloque
    }
    state_ = State::Failed;
}

void Scheduler::passCancelled()
{
    lastError_ = renderSafety::RenderError::Cancelled;
    state_ = State::Cancelled;
}

void Scheduler::endChain(bool success)
{
    blockIndex_ = -1;
    if (state_ == State::Failed || state_ == State::Cancelled)
        return;
    if (needsNewPlan_)
    {
        // Cadena cerrada sin poder publicar todo: el plan se reconstruye con el
        // estado vivo. El cierre del render ya re-lanza si queda trabajo; aqui
        // solo se deja el estado listo para esa peticion.
        state_ = State::Queued;
        return;
    }
    state_ = success ? State::Published : State::Failed;
}

Job Scheduler::takeQueuedJob()
{
    if (!hasQueued_)
        return job_;
    job_ = queued_;
    hasQueued_ = false;
    state_ = State::Queued;
    blockIndex_ = -1;
    publishedBlocks_ = 0;
    droppedBlocks_ = 0;
    retriesUsed_ = 0;
    retryRevision_ = job_.revision;
    needsNewPlan_ = false;
    lastError_ = renderSafety::RenderError::None;
    return job_;
}

void Scheduler::reset()
{
    state_ = State::Idle;
    job_ = Job{};
    queued_ = Job{};
    hasQueued_ = false;
    blockIndex_ = -1;
    requests_ = 0;
    coalesced_ = 0;
    publishedBlocks_ = 0;
    droppedBlocks_ = 0;
    retriesUsed_ = 0;
    retryRevision_ = 0;
    needsNewPlan_ = false;
    lastError_ = renderSafety::RenderError::None;
}

} // namespace renderScheduler
