#include "NonAraCaptureController.h"

#include <algorithm>
#include <cmath>

bool NonAraCaptureController::rewriteStorage(int channels, int samples) {
  // Quiesce the audio thread without making it wait: it enters through
  // audioInside and returns as soon as it sees State::Idle.
  state.store(State::Idle, std::memory_order_release);
  for (int spin = 0; spin < 500000 && audioInside.load(std::memory_order_acquire);
       ++spin)
    juce::Thread::yield();

  if (audioInside.load(std::memory_order_acquire)) {
    // Unreachable with a live host (a block is milliseconds). Do not touch
    // storage that a render thread is still inside; the next arm/stop retries
    // once that thread has left, and the published length stays readable.
    return false;
  }

  // Publish an empty interval before touching the storage, so a reader that is
  // about to copy can never combine a stale length with the resized buffer.
  publishedCapturePosition.store(0, std::memory_order_release);
  capturePosition = 0;
  holdReason.store(HoldReason::None);
  expectedHostPosition.reset();

  captureBuffer.setSize(std::max(0, channels), std::max(0, samples));
  captureBuffer.clear();
  return true;
}

void NonAraCaptureController::prepare(double sampleRate, int numChannels,
                                      int maxCaptureSeconds) {
  const int maxSamples = static_cast<int>(sampleRate * maxCaptureSeconds);

  preparedChannels = numChannels;
  preparedMaxSamples = maxSamples;
  // Playback-only instances (including duplicated/bounced tracks) need no
  // five-minute recording buffer. Allocate it only when capture is armed.
  rewriteStorage(0, 0);

  analysisPending.store(false);
  shouldFinalizeFlag.store(false);
}

void NonAraCaptureController::resetToWaiting() {
  rewriteStorage(preparedChannels, preparedMaxSamples);
  analysisPending.store(false);
  shouldFinalizeFlag.store(false);
  state.store(State::WaitingForAudio, std::memory_order_release);
}

void NonAraCaptureController::processBlock(
    const juce::AudioBuffer<float> &input, bool hostIsPlaying,
    std::optional<juce::int64> hostSamplePosition) {
  if (analysisPending.load(std::memory_order_acquire))
    return;

  // A take already ended (the host stopped before the UI drained the finalize):
  // do not append after the end, or a resumed transport would extend it.
  if (shouldFinalizeFlag.load(std::memory_order_acquire))
    return;

  if (state.load(std::memory_order_acquire) == State::WaitingForAudio &&
      hostIsPlaying) {
    capturePosition = 0;
    holdReason.store(HoldReason::None);
    expectedHostPosition.reset();
    shouldFinalizeFlag.store(false);
    state.store(State::Capturing, std::memory_order_release);
  }

  // Enter before looking at the state: the storage writer publishes Idle and
  // then waits for this flag, so it cannot resize while we are inside.
  audioInside.store(true, std::memory_order_release);
  if (state.load(std::memory_order_acquire) != State::Capturing) {
    audioInside.store(false, std::memory_order_release);
    return;
  }

  if (hostIsPlaying) {
    // A bounded take remains armed and passes audio through until transport
    // stops. Never launch analysis or switch to cached playback mid-song.
    if (holdReason.load() != HoldReason::None) {
      audioInside.store(false, std::memory_order_release);
      return;
    }

    if (hostSamplePosition && expectedHostPosition) {
      const auto gap = *hostSamplePosition - *expectedHostPosition;
      if (gap < -1) {
        holdReason.store(HoldReason::TimelineJump);
        audioInside.store(false, std::memory_order_release);
        return;
      }
      if (gap > 1) {
        // Storage is cleared when armed, so skipped timeline samples remain
        // silent rather than shifting every subsequent block earlier.
        const auto space = captureBuffer.getNumSamples() - capturePosition;
        capturePosition += static_cast<int>(std::min<juce::int64>(gap, space));
        publishedCapturePosition.store(capturePosition,
                                       std::memory_order_release);
      }
    }
    expectedHostPosition =
        hostSamplePosition
            ? std::optional<juce::int64>(*hostSamplePosition +
                                         input.getNumSamples())
            : std::nullopt;

    const int spaceLeft = captureBuffer.getNumSamples() - capturePosition;
    const int toCopy = std::min(input.getNumSamples(), spaceLeft);

    if (toCopy > 0) {
      const int channelsToCopy =
          std::min(input.getNumChannels(), captureBuffer.getNumChannels());
      for (int ch = 0; ch < channelsToCopy; ++ch)
        captureBuffer.copyFrom(ch, capturePosition, input, ch, 0, toCopy);
      capturePosition += toCopy;
      // Release: everything below this length is written and immutable, which
      // is what lets the UI copy it without a lock.
      publishedCapturePosition.store(capturePosition,
                                     std::memory_order_release);
    }

    if (capturePosition >= captureBuffer.getNumSamples())
      holdReason.store(HoldReason::Capacity);
  } else {
    // Freeze the take at the last published sample. finalizeCapture() runs on
    // the message thread and trims to exactly this length.
    shouldFinalizeFlag.store(true, std::memory_order_release);
  }

  audioInside.store(false, std::memory_order_release);
}

bool NonAraCaptureController::finalizeCapture(double hostSampleRate,
                                              FinalizeResult &out) {
  if (state.load() != State::Capturing)
    return false;

  const int minSamples = static_cast<int>(hostSampleRate * minCaptureSeconds);
  const int captured =
      publishedCapturePosition.load(std::memory_order_acquire);
  const int channels = captureBuffer.getNumChannels();

  if (captured < minSamples) {
    stop();
    return false;
  }

  finalLength = captured;

  analysisPending.store(true);
  shouldFinalizeFlag.store(false);
  state.store(State::Complete, std::memory_order_release);

  out.numChannels = channels;
  out.numSamples = finalLength;
  out.sampleRate = hostSampleRate;
  return true;
}

namespace {
// Copies an interval of storage that the audio thread may still be appending to
// above `published`. Everything below `published` was written before the release
// store that published it, so it is immutable here.
juce::AudioBuffer<float>
copyPublishedRange(const juce::AudioBuffer<float> &storage, int published,
                   int startSample, int numSamples) {
  juce::AudioBuffer<float> out;
  const int start = juce::jlimit(0, published, startSample);
  const int length =
      juce::jlimit(0, published - start, numSamples);
  if (length <= 0)
    return out;
  out.setSize(storage.getNumChannels(), length);
  for (int ch = 0; ch < storage.getNumChannels(); ++ch)
    out.copyFrom(ch, 0, storage, ch, start, length);
  return out;
}
} // namespace

juce::AudioBuffer<float>
NonAraCaptureController::copyCapturedAudio(int numSamples) const {
  const int published =
      publishedCapturePosition.load(std::memory_order_acquire);
  return copyPublishedRange(captureBuffer, published, 0,
                            std::min(numSamples, published));
}

juce::AudioBuffer<float> NonAraCaptureController::copyCapturedAudioRange(
    int startSample, int numSamples) const {
  const int published =
      publishedCapturePosition.load(std::memory_order_acquire);
  return copyPublishedRange(captureBuffer, published, startSample, numSamples);
}

void NonAraCaptureController::onAnalysisDispatched() {
  analysisPending.store(false);
  shouldFinalizeFlag.store(false);
  holdReason.store(HoldReason::None);
  state.store(State::Idle, std::memory_order_release);
}

void NonAraCaptureController::stop() {
  rewriteStorage(captureBuffer.getNumChannels(),
                 captureBuffer.getNumSamples());
  analysisPending.store(false);
  shouldFinalizeFlag.store(false);
  state.store(State::Idle, std::memory_order_release);
}
