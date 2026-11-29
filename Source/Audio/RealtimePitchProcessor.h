#pragma once

#include "../JuceHeader.h"
#include "../Models/Project.h"
#include "../Utils/Core/ImmutableSnapshot.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>

/**
 * Real-time playback of the edited waveform.
 *
 * Does no synthesis of its own. IncrementalSynthesizer commits its render into
 * the project's composite waveform, and invalidate() snapshots that, resampling
 * to the host rate when they differ. Keeping the synthesis in one place is what
 * makes plugin playback agree with standalone, and with whichever engine
 * produced the composite.
 *
 * Threading (V4, D-404)
 * ---------------------
 * The host-rate cache is an immutable publication swapped through an atomic
 * pointer (snapshot_publication::SnapshotSlot). The render path performs one
 * acquire load and copies from it: no CriticalSection, no wait and no
 * allocation. Before V4 processBlock() took `bufferLock`, which invalidate()
 * held while it copied the whole project waveform (measured baseline: up to
 * 2,3182 ms of audio-thread wait, 5,3 MB copied per invalidation).
 *
 * The render path never owns the cache either: the ramp out of the outgoing
 * cache uses a scratch buffer preallocated in prepareToPlay(), so the audio
 * thread never frees the previous buffer when the fade ends.
 */
class RealtimePitchProcessor {
public:
  RealtimePitchProcessor();
  ~RealtimePitchProcessor();

  void setProject(Project* proj);
  void prepareToPlay(double sampleRate, int samplesPerBlock,
                     int numChannels = 2);

  /**
   * Process audio block. `input` and `output` may be the same buffer: the
   * non-ARA path writes straight into the host buffer instead of staging a
   * second copy per block.
   * @return true if processed audio was used, false if passthrough
   */
  bool processBlock(juce::AudioBuffer<float>& input,
                    juce::AudioBuffer<float>& output,
                    const juce::AudioPlayHead::PositionInfo* positionInfo);

  /**
   * Trigger re-computation (call when project data changes)
   */
  void invalidate();

  // Lifecycle/message thread only; never call from processBlock().
  // Complete pending SRC before the host can start an offline render.
  void waitForPendingUpdate();

  bool isReady() const { return ready.load(); }
  double getPosition() const { return position.load(); }
  void setPosition(double positionSeconds) { position.store(positionSeconds); }

  // V6 (D-406): diagnostico de mensajes. `invalidate()` construye UN snapshot
  // del waveform (una copia completa) por actualizacion; estos contadores
  // permiten fijar "una actualizacion, una copia" sin medir el heap. No los
  // toca el camino de audio.
  std::uint64_t snapshotCount() const {
    return snapshotsBuilt.load(std::memory_order_relaxed);
  }
  std::uint64_t snapshotBytes() const {
    return snapshotsBytesCopied.load(std::memory_order_relaxed);
  }

private:
  // An immutable host-rate cache. Once published it is never mutated.
  struct Cache {
    juce::AudioBuffer<float> audio;
  };

  // One publication: the audio now being served plus the cache it replaced,
  // so the render path can ramp between them without owning either.
  struct Publication {
    std::uint64_t serial = 0;
    std::shared_ptr<const Cache> audio;
    std::shared_ptr<const Cache> outgoing;
  };

  // Message thread / resampling worker. Builds and swaps the publication.
  void publishCache(std::shared_ptr<const Cache> next, bool crossfade);
  void publishNothing();

  // Audio thread: capture the outgoing cache's ramp window into the scratch
  // and blend it into the block.
  void startFade(const Publication& publication, juce::int64 posSamples);
  void applyFade(juce::AudioBuffer<float>& output, int channelsToCopy,
                 int toCopy, juce::int64 posSamples);

  // Message thread only (setProject, invalidate, prepareToPlay). The render
  // path never dereferences the project.
  Project* project = nullptr;
  double sampleRate = 44100.0;

  // Length of the ramp between an outgoing and an incoming cache. A
  // resynthesis commit that lands mid-playback used to drop straight to the
  // dry input until the new cache was built, which is an abrupt jump between
  // two unrelated signals at both edges.
  static constexpr int kBufferSwapFadeSamples = 512;

  snapshot_publication::SnapshotSlot<Publication> publications;
  std::atomic<std::uint64_t> publishSerial{0};
  std::atomic<bool> ready{false};
  std::atomic<std::uint64_t> invalidateGeneration{0};
  std::atomic<std::uint64_t> snapshotsBuilt{0};
  std::atomic<std::uint64_t> snapshotsBytesCopied{0};
  std::atomic<double> position{0.0};

  // Render-thread-only state.
  std::uint64_t activeSerial = 0;
  juce::AudioBuffer<float> fadeScratch;
  juce::int64 fadeOrigin = 0;
  int fadeSamples = 0;
  int fadeChannels = 0;

  // Continuous read cursor, touched only on the audio thread. Lets playback
  // follow the host position contiguously and ignore sub-sample jitter in the
  // host's reported time, which would otherwise cause boundary clicks.
  juce::int64 readPosition = 0;
  bool readPositionValid = false;

  // Protect worker ownership when a host lifecycle call overlaps an editor
  // cache update. Workers never acquire this lock, including while joining.
  juce::CriticalSection computeThreadLock;
  std::unique_ptr<std::thread> computeThread;
};
