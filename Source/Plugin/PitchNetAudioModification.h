#pragma once

#include "../JuceHeader.h"
#include "../Models/SynthesisEngineType.h"
#include "Ara/AudioPublication.h"
#include <limits>

#if JucePlugin_Enable_ARA

#include <atomic>
#include <memory>

#include "../Utils/Diagnostics/AraDiagnostics.h"

// PROCESSED audio and project archive owned by the ARA audio modification, so
// the analysed/processed result lives independently of the editor: the timeline
// draws each clip from here and the playback renderer mixes from here, both of
// which work with the UI closed.
//
// State is held in single slots, not keyed containers. ARA gives persistent
// identity to the audio modification, and every playback region referencing one
// is a window onto the same edit layer, so a modification owns exactly one
// project archive and one processed-audio buffer. A key would carry no
// information.
//
// The modification's host-assigned persistent ID is deliberately NOT used as an
// identity here. ARA treats it as an archive-reconnection token and a mutable
// model property - hosts may adjust it on restore or import, and REAPER changes
// it from an absolute to a project-relative path on a project's first save. It
// belongs in the archive stream and in diagnostics, nowhere else. Live identity
// is getLiveKey(), a process-local serial minted at construction.
class PitchNetAudioModification final : public juce::ARAAudioModification {
public:
  struct ProcessedRegionData {
    juce::AudioBuffer<float> audio;
    double sampleRate = 0.0;
    juce::int64 startSampleInModification = 0;

    juce::AudioFormatManager thumbnailFormatManager;
    juce::AudioThumbnailCache thumbnailCache{8};
    juce::AudioThumbnail thumbnail;

    ProcessedRegionData() : thumbnail(128, thumbnailFormatManager, thumbnailCache) {
      thumbnailFormatManager.registerBasicFormats();
    }

    void setAudio(const juce::AudioBuffer<float> &buffer, double sampleRateIn,
                  juce::int64 startSampleInModificationIn) {
      audio.makeCopyOf(buffer);
      sampleRate = sampleRateIn;
      startSampleInModification = startSampleInModificationIn;
      thumbnail.reset(audio.getNumChannels(), sampleRate, audio.getNumSamples());
      thumbnail.addBlock(0, audio, 0, audio.getNumSamples());
    }

    void clear() {
      audio.setSize(0, 0);
      sampleRate = 0.0;
      startSampleInModification = 0;
      thumbnail.clear();
    }

    bool hasAudio() const {
      return audio.getNumSamples() > 0 && sampleRate > 0.0;
    }
  };

  PitchNetAudioModification(
      juce::ARAAudioSource *audioSource,
      ARA::ARAAudioModificationHostRef hostRef,
      const juce::ARAAudioModification *optionalModificationToClone)
      : juce::ARAAudioModification(audioSource, hostRef,
                                   optionalModificationToClone),
        liveKey("mod:" + juce::String(nextLiveKeySerial().fetch_add(1))) {
    // ARA defines the source passed here as the object whose internal state the
    // clone must copy, and the host assigns the clone's own properties straight
    // afterwards. Copying synchronously here is therefore complete: nothing can
    // arrive on the source in between, and later edits to the source correctly
    // do not bleed into an existing clone.
    if (const auto *sourceModification =
            dynamic_cast<const PitchNetAudioModification *>(
                optionalModificationToClone)) {
      if (const auto snapshot = sourceModification->processedAudio.acquire();
          snapshot != nullptr && snapshot->hasAudio()) {
        auto copy = std::make_shared<ProcessedRegionData>();
        copy->setAudio(snapshot->audio, snapshot->sampleRate,
                       snapshot->startSampleInModification);
        processedAudio.publish(std::move(copy));
      }
      juce::MemoryBlock archive;
      if (sourceModification->projectArchive.copyTo(archive))
        projectArchive.set(archive.getData(), archive.getSize());
    }
  }

  //============================================================================
  // Live identity
  //
  // Stable for this object's lifetime and unique within the process. A raw
  // address would also be lifetime-stable, but destruction lets the allocator
  // reuse it, so a stale key could come to equal a live object's key. A serial
  // cannot collide.
  //
  // MUST NEVER be written to any archive. It is meaningless across runs.
  const juce::String &getLiveKey() const noexcept { return liveKey; }

  // P1b: bloque pendiente de render. Lo marca el editor al editar y lo baja la
  // publicacion del render; el playback renderer lo usa para no sonar el audio
  // anterior en el primer Play tras la edicion.
  std::atomic<bool> renderPending{false};


#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  // D-152: restored state received for this modification. Diagnostic only;
  // the flag never feeds the audio path.
  bool wasRestoredFromArchive() const noexcept {
    return restoredFromArchive.load(std::memory_order_relaxed);
  }

  bool markRestoredFromArchive() noexcept {
    return !restoredFromArchive.exchange(true, std::memory_order_relaxed);
  }
#endif

  //============================================================================
  // Mutators
  //
  // V3 (D-403): the audio + thumbnail payload is built here, outside any shared
  // section, and published with one immutable swap. The previous publication
  // stays alive until the retention window of the slot has passed, so a render
  // block that loaded it can finish without a lock and without a wait.
  void setProcessedAudio(const juce::AudioBuffer<float> &buffer,
                         double sampleRateIn,
                         juce::int64 startSampleInModificationIn) {
    auto next = std::make_shared<ProcessedRegionData>();
    next->setAudio(buffer, sampleRateIn, startSampleInModificationIn);
    processedAudio.publish(std::move(next));
  }

  void clearProcessedAudio() { processedAudio.publish(nullptr); }

  void setDocumentSynthesisEngine(
      std::optional<SynthesisEngineType> engine) const {
    documentSynthesisEngine.store(
        engine ? static_cast<int>(*engine) : -1, std::memory_order_relaxed);
  }

  std::optional<SynthesisEngineType> getDocumentSynthesisEngine() const {
    const int value =
        documentSynthesisEngine.load(std::memory_order_relaxed);
    if (value < 0)
      return std::nullopt;
    return static_cast<SynthesisEngineType>(value);
  }

  // The archive is message-thread data with its own lock: the render callback
  // never touches it, so serialising a project can no longer stall audio.
  void setProjectArchive(const void *data, size_t sizeInBytes) const {
    if (data == nullptr || sizeInBytes == 0)
      return;
    projectArchive.set(data, sizeInBytes);
  }

  //============================================================================
  // Queries
  bool copyProjectArchive(juce::MemoryBlock &dest) const {
    return projectArchive.copyTo(dest);
  }

  bool hasProjectArchive() const { return projectArchive.hasValue(); }

  bool hasProcessedAudio() const {
    const auto snapshot = processedAudio.acquire();
    return snapshot != nullptr && snapshot->hasAudio();
  }

  bool copyProcessedAudio(juce::AudioBuffer<float> &buffer,
                          double &sampleRateOut,
                          juce::int64 &startSampleOut) const {
    const auto snapshot = processedAudio.acquire();
    if (snapshot == nullptr || !snapshot->hasAudio())
      return false;

    buffer.makeCopyOf(snapshot->audio);
    sampleRateOut = snapshot->sampleRate;
    startSampleOut = snapshot->startSampleInModification;
    return true;
  }

  // RT read of the published audio. The payload is immutable and the slot
  // keeps its last publications alive, so the returned pointer is valid for the
  // duration of the block that loaded it. No lock, no wait, no allocation.
  const ProcessedRegionData *getProcessedDataForAudio() const noexcept {
    return processedAudio.loadForAudio();
  }

  // Every playback region referencing this modification shares its edit layer,
  // so they all serve the same processed audio. This reverses the earlier
  // per-region rule, which existed when state was owned by regions rather than
  // by the modification.

  //============================================================================
  // Persistence. Stream this modification's processed audio.
  //
  // V3 (D-403): take a strong snapshot first and stream it outside every lock.
  // Persistence no longer holds the audio publication while writing megabytes
  // to the host archive, so it cannot delay a render block.
  bool writeProcessedAudioToStream(juce::OutputStream &output) const {
    const auto snapshot = processedAudio.acquire();
    if (snapshot == nullptr || !snapshot->hasAudio())
      return false;

    const auto &data = *snapshot;
    output.writeDouble(data.sampleRate);
    output.writeInt64(data.startSampleInModification);
    output.writeInt(data.audio.getNumChannels());
    output.writeInt(data.audio.getNumSamples());
    for (int ch = 0; ch < data.audio.getNumChannels(); ++ch)
      if (!output.write(data.audio.getReadPointer(ch),
                        static_cast<size_t>(data.audio.getNumSamples()) *
                            sizeof(float)))
        return false;
    return true;
  }

  bool readProcessedAudioFromStream(juce::InputStream &input) {
    const auto sampleRateIn = input.readDouble();
    const auto startSampleIn = input.readInt64();
    const auto numChannels = input.readInt();
    const auto numSamples = input.readInt();
    const int bytesPerSample = sizeof(float);
    if (!std::isfinite(sampleRateIn) || sampleRateIn <= 0.0 ||
        numChannels < 0 ||
        numSamples < 0 || numSamples > std::numeric_limits<int>::max() / bytesPerSample)
      return false;

    juce::AudioBuffer<float> restored(numChannels, numSamples);
    const int channelBytes = numSamples * bytesPerSample;
    for (int ch = 0; ch < numChannels; ++ch)
      if (input.read(restored.getWritePointer(ch), channelBytes) != channelBytes)
        return false;

    setProcessedAudio(restored, sampleRateIn, startSampleIn);
    return true;
  }

  static bool skipProcessedAudioFromStream(juce::InputStream &input) {
    input.readDouble();
    input.readInt64();
    const auto numChannels = input.readInt();
    const auto numSamples = input.readInt();
    const int bytesPerSample = sizeof(float);
    if (numChannels < 0 || numSamples < 0 ||
        numSamples > std::numeric_limits<int>::max() / bytesPerSample)
      return false;
    juce::HeapBlock<char> skip(static_cast<size_t>(numSamples) * sizeof(float));
    const int channelBytes = numSamples * bytesPerSample;
    for (int ch = 0; ch < numChannels; ++ch)
      if (input.read(skip.get(), channelBytes) != channelBytes)
        return false;
    return true;
  }

private:
  static std::atomic<juce::uint64> &nextLiveKeySerial() {
    static std::atomic<juce::uint64> serial{1};
    return serial;
  }

  const juce::String liveKey;
  ara_publication::SnapshotSlot<ProcessedRegionData> processedAudio;
  mutable ara_publication::ProjectArchiveSlot projectArchive;
  // D-179: latest engine written for this modification by any instance. The
  // per-instance Project copies are caches; this is the shared value the other
  // windows read when they switch to the region.
  mutable std::atomic<int> documentSynthesisEngine{-1};
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  std::atomic<bool> restoredFromArchive{false};
#endif
};

#endif // JucePlugin_Enable_ARA
