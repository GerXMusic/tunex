#pragma once

#include "../JuceHeader.h"
#include <atomic>
#include <optional>
#include <vector>

// Live capture state machine for non-ARA hosts (V4, D-404).
//
// Threading contract
// ------------------
// The audio thread only ever *appends* to the storage and publishes the new
// length with a release store. The message thread copies only the interval that
// has already been published, so those samples are immutable while it reads
// them and no lock is needed.
//
// Storage itself (allocate / clear) is rewritten by the message thread during
// arm, stop and host prepare. Before touching it the writer publishes
// State::Idle and waits for the audio thread to leave processBlock()
// (`audioInside`), which happens within one block. The audio thread never waits
// for the writer: a block that observes Idle just returns. Before V4 the same
// guarantee cost a SpinLock taken *inside* processBlock(), so the render thread
// could spin behind a message-thread copy.
class NonAraCaptureController {
public:
  enum class State { Idle, WaitingForAudio, Capturing, Complete };

  enum class HoldReason { None, Capacity, TimelineJump };
  HoldReason getHoldReason() const { return holdReason.load(); }

  struct FinalizeResult {
    int numChannels = 0;
    int numSamples = 0;
    double sampleRate = 44100.0;
  };

  void prepare(double sampleRate, int numChannels, int maxCaptureSeconds);

  // Called when arming on the message thread, or during host preparation.
  // Allocates capture storage; never call from processBlock().
  void resetToWaiting();

  // Called from audio thread. Lock-free.
  void processBlock(const juce::AudioBuffer<float> &input, bool hostIsPlaying,
                    std::optional<juce::int64> hostSamplePosition = std::nullopt);

  // Called from the message thread (UI drain). Ends the take so the audio
  // thread stops appending; the storage stays readable until
  // onAnalysisDispatched().
  bool shouldFinalize() const { return shouldFinalizeFlag.load(); }
  bool finalizeCapture(double hostSampleRate, FinalizeResult &out);

  // Called from message thread
  juce::AudioBuffer<float> copyCapturedAudio(int numSamples) const;
  juce::AudioBuffer<float> copyCapturedAudioRange(int startSample,
                                                  int numSamples) const;
  int getCapturedSampleCount() const { return publishedCapturePosition.load(); }

  // Called from message thread after the captured audio has been copied out and
  // dispatched for analysis.
  void onAnalysisDispatched();

  // Called from message thread to stop capturing.
  void stop();

  bool isAnalysisPending() const { return analysisPending.load(); }
  State getState() const { return state.load(); }

  void setAudioThreshold(float t) { audioThreshold = t; }
  void setMinCaptureSeconds(double seconds) { minCaptureSeconds = seconds; }

private:
  // Message thread: quiesce the audio thread, then resize/clear the storage.
  // False means the audio thread did not leave in time and storage was left
  // untouched (it is retried on the next arm/stop).
  bool rewriteStorage(int channels, int samples);

  std::atomic<State> state{State::Idle};

  // Audio thread sets it on entry to processBlock(), clears it on exit.
  std::atomic<bool> audioInside{false};

  // Rewritten only while State::Idle and audioInside == false.
  juce::AudioBuffer<float> captureBuffer;
  // A buffer the audio thread may still have been inside when the writer gave
  // up waiting (pathological host). Kept alive instead of freed under it.
  std::vector<juce::AudioBuffer<float>> retiredStorage;

  int preparedChannels = 0;
  int preparedMaxSamples = 0;

  // Audio thread writes; message thread observes the published length.
  std::atomic<int> publishedCapturePosition{0};
  std::atomic<HoldReason> holdReason{HoldReason::None};

  // Audio-thread-only bookkeeping.
  int capturePosition = 0;
  std::optional<juce::int64> expectedHostPosition;

  int finalLength = 0;

  std::atomic<bool> analysisPending{false};
  std::atomic<bool> shouldFinalizeFlag{false};

  float audioThreshold = 0.001f;
  double minCaptureSeconds = 0.5;
};
