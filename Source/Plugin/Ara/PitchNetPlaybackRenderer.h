// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "AraRenderHelpers.h"

#include <map>
#include <memory>
#include <unordered_map>

#if JucePlugin_Enable_ARA

class PitchNetDocumentController;
class IMainView;

class PitchNetPlaybackRenderer : public juce::ARAPlaybackRenderer {
public:
  using ARAPlaybackRenderer::ARAPlaybackRenderer;

  void prepareToPlay(double sampleRateIn, int maxBlockSize, int numChannelsIn,
                     juce::AudioProcessor::ProcessingPrecision,
                     AlwaysNonRealtime alwaysNonRealtime) override;
  void releaseResources() override;
  bool processBlock(
      juce::AudioBuffer<float> &buffer, juce::AudioProcessor::Realtime realtime,
      const juce::AudioPlayHead::PositionInfo &positionInfo) noexcept override;

  // Public so the processor can reach the document controller when binding to
  // ARA without an open editor (e.g. loading a saved project with the UI
  // closed).
  PitchNetDocumentController *getDocController() const;

  // V4 (D-404): message thread. Delivers the state processBlock() published
  // (play state, host stop, loop range). The render thread never posts a
  // message nor dereferences the editor.
  void drainHostUi(IMainView *view);

  // D-153: per-track bypass is the host's responsibility. The plugin does not
  // read a bypass flag in the playback renderer; disabling the FX in the host
  // removes this renderer from the chain instead.

private:

  struct HostUiSyncState {
    std::atomic<bool> latestPlaying{false};
    std::atomic<double> latestLoopStartSeconds{0.0};
    std::atomic<double> latestLoopEndSeconds{0.0};
    std::atomic<bool> latestLoopEnabled{false};
    std::atomic<bool> latestLoopHasRange{false};
    std::atomic<bool> playStatePending{false};
    std::atomic<bool> stoppedPending{false};
    std::atomic<bool> loopPending{false};
  };

  struct HostLoopState {
    double startSeconds = 0.0;
    double endSeconds = 0.0;
    bool enabled = false;
    bool hasRange = false;

    bool operator==(const HostLoopState &other) const {
      constexpr double epsilon = 0.0001;
      return std::abs(startSeconds - other.startSeconds) < epsilon &&
             std::abs(endSeconds - other.endSeconds) < epsilon &&
             enabled == other.enabled && hasRange == other.hasRange;
    }

    bool operator!=(const HostLoopState &other) const {
      return !(*this == other);
    }
  };

  // Per-region playback: mix each region's processed audio (from its ARA
  // modification), falling back to its raw source. Returns true if any region
  // rendered. Output buffer must be pre-cleared. This is the ONLY source of
  // ARA transport playback — no realtime-engine fallback.
  bool renderProcessedRegions(juce::AudioBuffer<float> &buffer,
                              juce::int64 timeInSamples, int numSamples);
  void syncHostLoopState(PitchNetDocumentController *docCtrl,
                         const juce::AudioPlayHead::PositionInfo &posInfo,
                         bool shouldSyncUi);

  // Region assignment happens on the model thread, so readers and resampler
  // slots are allocated there rather than lazily inside processBlock().
  void ensureRenderResourcesFor(juce::ARAPlaybackRegion *region);
  void didAddPlaybackRegion(
      ARA::PlugIn::PlaybackRegion *playbackRegion) noexcept override;
  void willRemovePlaybackRegion(
      ARA::PlugIn::PlaybackRegion *playbackRegion) noexcept override;

  std::map<juce::ARAAudioSource *, std::unique_ptr<juce::ARAAudioSourceReader>>
      readers;
  // Persistent resampler state per region, split by source so a failed processed
  // render cannot poison the raw-source fallback state. Each state carries the
  // preallocated resampling scratch: the render thread never grows a buffer.
  std::unordered_map<juce::ARAPlaybackRegion *, AraResamplingState>
      rawResamplingStates;
  std::unordered_map<juce::ARAPlaybackRegion *, AraResamplingState>
      processedResamplingStates;
  // Used only when a region has no slot (should not happen: resources are
  // created on the model thread). Keeps the RT path allocation-free instead of
  // silently allocating a temporary state.
  AraResamplingState fallbackResamplingState;
  std::unique_ptr<juce::AudioBuffer<float>> tempBuffer;
  int preparedBlockSize = 0;
  // Explicit offline policy: a host bounce (AlwaysNonRealtime::yes) may size
  // the resampling scratch on demand; the live callback never grows it.
  bool offlineRendering = false;
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  // D-136: scratch buffers for the per-block reference renders (raw source and
  // processed audio of the SAME window), used only to measure the block output.
  // They never feed the output path. The resampler states below MIRROR the
  // ones the real paths use, so a reference render produces the very same
  // samples the real path would have produced in that block.
  std::unique_ptr<juce::AudioBuffer<float>> diagRawBuffer;
  std::unique_ptr<juce::AudioBuffer<float>> diagProcessedBuffer;
  std::unique_ptr<juce::AudioBuffer<float>> diagTempBuffer;
  std::unordered_map<juce::ARAPlaybackRegion *, AraResamplingState>
      diagRawResamplingStates;
  std::unordered_map<juce::ARAPlaybackRegion *, AraResamplingState>
      diagProcessedResamplingStates;
  AraResamplingState diagFallbackRawState;
  AraResamplingState diagFallbackProcessedState;
#endif
  std::shared_ptr<HostUiSyncState> hostUiSyncState =
      std::make_shared<HostUiSyncState>();
  HostLoopState previousLoopState;
  bool hasPreviousLoopState = false;
  double sampleRate = 44100.0;
  int numChannels = 2;
};

#endif // JucePlugin_Enable_ARA

