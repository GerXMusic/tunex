#include "HostSyncService.h"

HostSyncService::HostSyncService()
    : atomicState(std::make_shared<AtomicSyncState>())
{
}

HostSyncService::~HostSyncService()
{
    clearCallbacks();
}

// ========== Audio Thread Methods ==========

void HostSyncService::updateFromPlayHead(juce::AudioPlayHead* playHead, double sampleRate)
{
    if (playHead == nullptr)
        return;

    auto posInfo = playHead->getPosition();
    if (posInfo.hasValue())
        updateFromPositionInfo(*posInfo, sampleRate);
}

void HostSyncService::updateFromPositionInfo(const juce::AudioPlayHead::PositionInfo& info, double sampleRate)
{
    currentState.sampleRate = sampleRate;

    // Update transport state
    TransportState newTransport;
    newTransport.isPlaying = info.getIsPlaying();
    newTransport.isRecording = info.getIsRecording();
    newTransport.isLooping = info.getIsLooping();

    // Update position info
    PositionInfo newPosition;

    if (auto timeInSeconds = info.getTimeInSeconds())
    {
        newPosition.timeInSeconds = *timeInSeconds;
        newPosition.hasTimeInSeconds = true;
        newPosition.timeInSamples = static_cast<juce::int64>(*timeInSeconds * sampleRate);
        newPosition.hasTimeInSamples = true;
    }
    else if (auto timeInSamples = info.getTimeInSamples())
    {
        newPosition.timeInSamples = *timeInSamples;
        newPosition.hasTimeInSamples = true;
        newPosition.timeInSeconds = static_cast<double>(*timeInSamples) / sampleRate;
        newPosition.hasTimeInSeconds = true;
    }

    if (auto ppq = info.getPpqPosition())
    {
        newPosition.ppqPosition = *ppq;
        newPosition.hasPpqPosition = true;
    }

    if (auto ppqLastBar = info.getPpqPositionOfLastBarStart())
    {
        newPosition.ppqPositionOfLastBarStart = *ppqLastBar;
        newPosition.hasPpqPositionOfLastBarStart = true;
    }

    if (auto barCount = info.getBarCount())
    {
        newPosition.barCount = static_cast<int>(*barCount);
        newPosition.hasBarCount = true;
    }

    // Hosts may omit musical metadata in stopped or partial updates.
    // Keep the last valid values until the host supplies replacements.
    TempoInfo newTempo = currentState.tempo;

    if (auto bpm = info.getBpm(); bpm && std::isfinite(*bpm) && *bpm > 0.0)
    {
        newTempo.bpm = *bpm;
        newTempo.hasBpm = true;
    }

    if (auto timeSig = info.getTimeSignature();
        timeSig && timeSig->numerator > 0 && timeSig->denominator > 0)
    {
        newTempo.timeSigNumerator = timeSig->numerator;
        newTempo.timeSigDenominator = timeSig->denominator;
        newTempo.hasTimeSignature = true;
    }

    // Update loop info
    LoopInfo newLoop;
    newLoop.isLoopEnabled = info.getIsLooping();

    if (auto loopPoints = info.getLoopPoints())
    {
        newLoop.loopStartPpq = loopPoints->ppqStart;
        newLoop.loopEndPpq = loopPoints->ppqEnd;
        newLoop.hasLoopPoints = true;

        // Convert to seconds if we have tempo
        if (newTempo.hasBpm && newTempo.bpm > 0.0)
        {
            newLoop.loopStartSeconds = newLoop.loopStartPpq * 60.0 / newTempo.bpm;
            newLoop.loopEndSeconds = newLoop.loopEndPpq * 60.0 / newTempo.bpm;
        }
    }

    // Store in current state
    currentState.transport = newTransport;
    currentState.position = newPosition;
    currentState.tempo = newTempo;
    currentState.loop = newLoop;

    // Update atomic state for UI thread
    auto state = atomicState;
    state->positionSeconds.store(newPosition.timeInSeconds, std::memory_order_relaxed);
    state->bpm.store(newTempo.bpm, std::memory_order_relaxed);
    state->timeSigNumerator.store(newTempo.timeSigNumerator, std::memory_order_relaxed);
    state->timeSigDenominator.store(newTempo.timeSigDenominator, std::memory_order_relaxed);
    state->hasBpm.store(newTempo.hasBpm, std::memory_order_relaxed);
    state->hasTimeSignature.store(newTempo.hasTimeSignature, std::memory_order_relaxed);
    state->isPlaying.store(newTransport.isPlaying, std::memory_order_relaxed);
    state->isRecording.store(newTransport.isRecording, std::memory_order_relaxed);
    state->isLooping.store(newTransport.isLooping, std::memory_order_relaxed);
    state->loopStartSeconds.store(newLoop.loopStartSeconds, std::memory_order_relaxed);
    state->loopEndSeconds.store(newLoop.loopEndSeconds, std::memory_order_relaxed);
    state->loopHasPoints.store(newLoop.hasLoopPoints, std::memory_order_relaxed);
    state->loopEnabled.store(newLoop.isLoopEnabled, std::memory_order_relaxed);

    // Publish the whole snapshot for message-thread readers.
    publishSnapshot(currentState);

    // Notify UI thread of changes (publication only; drainUiCallbacks() on the
    // message thread delivers them).

    // Transport change notification
    if (newTransport != previousTransport)
    {
        previousTransport = newTransport;
        notifyTransportChange(newTransport);
    }

    // Tempo change notification
    bool tempoChanged = newTempo.hasBpm != previousTempo.hasBpm ||
                        newTempo.hasTimeSignature != previousTempo.hasTimeSignature ||
                        (newTempo.hasBpm && std::abs(newTempo.bpm - previousTempo.bpm) > 0.001) ||
                        (newTempo.hasTimeSignature &&
                         (newTempo.timeSigNumerator != previousTempo.timeSigNumerator ||
                          newTempo.timeSigDenominator != previousTempo.timeSigDenominator));

    if (tempoChanged)
    {
        previousTempo = newTempo;
        notifyTempoChange(newTempo);
    }

    if (newLoop != previousLoop)
    {
        previousLoop = newLoop;
        notifyLoopChange(newLoop);
    }

    const bool positionChanged =
        newPosition.hasTimeInSeconds &&
        (!previousPosition.hasTimeInSeconds ||
         std::abs(newPosition.timeInSeconds - previousPosition.timeInSeconds) >
             0.0001);

    // Position update notification. Playback is throttled; stopped host seek
    // moves are emitted on change so the UI follows manual playhead edits.
    if (positionCallbackEnabled.load(std::memory_order_relaxed) &&
        newPosition.hasTimeInSeconds)
    {
        auto now = juce::Time::getMillisecondCounter();
        const auto intervalMs = positionUpdateIntervalMs.load(std::memory_order_relaxed);
        const bool shouldNotifyPlaying =
            newTransport.isPlaying &&
            now - lastPositionCallbackTime >= static_cast<juce::int64>(intervalMs);
        const bool shouldNotifyStoppedSeek =
            !newTransport.isPlaying && positionChanged;

        if (shouldNotifyPlaying || shouldNotifyStoppedSeek)
        {
            lastPositionCallbackTime = now;
            notifyPositionUpdate(newPosition.timeInSeconds);
        }
    }

    previousPosition = newPosition;
}

void HostSyncService::publishSnapshot(const SyncState& state)
{
    // Seqlock: odd version marks the write in progress, even marks a complete
    // snapshot. Writers never wait; a reader that overlaps retries.
    const auto version = snapshot.version.load(std::memory_order_relaxed);
    snapshot.version.store(version + 1, std::memory_order_release);
    snapshot.state = state;
    snapshot.version.store(version + 2, std::memory_order_release);
}

HostSyncService::SyncState HostSyncService::getCurrentState() const
{
    SyncState copy;
    for (;;)
    {
        const auto before = snapshot.version.load(std::memory_order_acquire);
        if ((before & 1u) != 0)
            continue;
        copy = snapshot.state;
        const auto after = snapshot.version.load(std::memory_order_acquire);
        if (before == after)
            break;
    }
    return copy;
}

// ========== UI Thread Methods ==========

void HostSyncService::setTransportCallback(TransportCallback callback)
{
    std::atomic_store(&transportCallback, std::make_shared<TransportCallback>(std::move(callback)));
}

void HostSyncService::setPositionCallback(PositionCallback callback)
{
    std::atomic_store(&positionCallback, std::make_shared<PositionCallback>(std::move(callback)));
}

void HostSyncService::setTempoCallback(TempoCallback callback)
{
    std::atomic_store(&tempoCallback, std::make_shared<TempoCallback>(std::move(callback)));
}

void HostSyncService::setLoopCallback(LoopCallback callback)
{
    std::atomic_store(&loopCallback, std::make_shared<LoopCallback>(std::move(callback)));
}

void HostSyncService::setFullSyncCallback(FullSyncCallback callback)
{
    std::atomic_store(&fullSyncCallback, std::make_shared<FullSyncCallback>(std::move(callback)));
}

void HostSyncService::clearCallbacks()
{
    std::atomic_store(&transportCallback, std::shared_ptr<TransportCallback>());
    std::atomic_store(&positionCallback, std::shared_ptr<PositionCallback>());
    std::atomic_store(&tempoCallback, std::shared_ptr<TempoCallback>());
    std::atomic_store(&loopCallback, std::shared_ptr<LoopCallback>());
    std::atomic_store(&fullSyncCallback, std::shared_ptr<FullSyncCallback>());
}

// ========== Host Transport Control ==========

void HostSyncService::requestPlay(bool shouldPlay)
{
    requestedPlayState.store(shouldPlay, std::memory_order_relaxed);
    pendingPlayRequest.store(true, std::memory_order_release);
}

void HostSyncService::requestStop()
{
    pendingStopRequest.store(true, std::memory_order_release);
}

void HostSyncService::processPendingRequests(juce::AudioPlayHead* playHead)
{
    if (playHead == nullptr)
        return;

    if (!playHead->canControlTransport())
        return;

    // Process stop request first
    if (pendingStopRequest.exchange(false, std::memory_order_acquire))
    {
        playHead->transportPlay(false);
        playHead->transportRewind();
    }

    // Process play request
    if (pendingPlayRequest.exchange(false, std::memory_order_acquire))
    {
        bool shouldPlay = requestedPlayState.load(std::memory_order_relaxed);
        playHead->transportPlay(shouldPlay);
    }
}

// ========== Internal Notification Methods ==========

// V4 (D-404): the audio thread only publishes "there is something to deliver".
// drainUiCallbacks() is the message-thread half and the only place that invokes
// the callbacks.

void HostSyncService::notifyTransportChange(const TransportState& state)
{
    juce::ignoreUnused(state);
    atomicState->transportPending.store(true, std::memory_order_release);
}

void HostSyncService::notifyPositionUpdate(double seconds)
{
    juce::ignoreUnused(seconds);
    atomicState->positionPending.store(true, std::memory_order_release);
}

void HostSyncService::notifyTempoChange(const TempoInfo& tempo)
{
    juce::ignoreUnused(tempo);
    atomicState->tempoPending.store(true, std::memory_order_release);
}

void HostSyncService::notifyLoopChange(const LoopInfo& loop)
{
    juce::ignoreUnused(loop);
    atomicState->loopPending.store(true, std::memory_order_release);
}

void HostSyncService::drainUiCallbacks()
{
    auto state = atomicState;

    if (state->transportPending.exchange(false, std::memory_order_acq_rel))
    {
        TransportState latest;
        latest.isPlaying = state->isPlaying.load(std::memory_order_relaxed);
        latest.isRecording = state->isRecording.load(std::memory_order_relaxed);
        latest.isLooping = state->isLooping.load(std::memory_order_relaxed);
        if (auto cb = std::atomic_load(&transportCallback); cb && *cb)
            (*cb)(latest);
    }

    if (state->tempoPending.exchange(false, std::memory_order_acq_rel))
    {
        TempoInfo latest;
        latest.bpm = state->bpm.load(std::memory_order_relaxed);
        latest.timeSigNumerator = state->timeSigNumerator.load(std::memory_order_relaxed);
        latest.timeSigDenominator = state->timeSigDenominator.load(std::memory_order_relaxed);
        latest.hasBpm = state->hasBpm.load(std::memory_order_relaxed);
        latest.hasTimeSignature = state->hasTimeSignature.load(std::memory_order_relaxed);
        if (auto cb = std::atomic_load(&tempoCallback); cb && *cb)
            (*cb)(latest);
    }

    if (state->loopPending.exchange(false, std::memory_order_acq_rel))
    {
        LoopInfo latest;
        latest.loopStartSeconds = state->loopStartSeconds.load(std::memory_order_relaxed);
        latest.loopEndSeconds = state->loopEndSeconds.load(std::memory_order_relaxed);
        latest.hasLoopPoints = state->loopHasPoints.load(std::memory_order_relaxed);
        latest.isLoopEnabled = state->loopEnabled.load(std::memory_order_relaxed);
        if (auto cb = std::atomic_load(&loopCallback); cb && *cb)
            (*cb)(latest);
    }

    if (state->positionPending.exchange(false, std::memory_order_acq_rel))
    {
        const double latestSeconds =
            state->positionSeconds.load(std::memory_order_relaxed);
        if (auto cb = std::atomic_load(&positionCallback); cb && *cb)
            (*cb)(latestSeconds);
    }
}
