#pragma once

#include "../JuceHeader.h"
#include "../Models/SynthesisEngineType.h"
#include "../Audio/Render/LowEndGuard.h"
#include <limits>

#if JucePlugin_Enable_ARA

#include <atomic>
#include <cstring>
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
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  // D-146: the lock tracks its owner (thread, instance, kind) so a failed
  // tryLock can report who held it. Same semantics as juce::SpinLock.
  using ProcessedLockType = AraTrackedLock;
  using ProcessedScopedLock = juce::GenericScopedLock<ProcessedLockType>;
  using ProcessedScopedTryLock = juce::GenericScopedTryLock<ProcessedLockType>;
#else
  using ProcessedLockType = juce::SpinLock;
  using ProcessedScopedLock = juce::SpinLock::ScopedLockType;
  using ProcessedScopedTryLock = juce::SpinLock::ScopedTryLockType;
#endif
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
      const ProcessedScopedLock lock(
          sourceModification->processedAudioLock);
      if (sourceModification->processedAudio != nullptr &&
          sourceModification->processedAudio->hasAudio()) {
        processedAudio = std::make_unique<ProcessedRegionData>();
        processedAudio->setAudio(
            sourceModification->processedAudio->audio,
            sourceModification->processedAudio->sampleRate,
            sourceModification->processedAudio->startSampleInModification);
      }
      projectArchive = sourceModification->projectArchive;
      projectArchiveRevision.store(
          sourceModification->projectArchiveRevision.load(
              std::memory_order_acquire),
          std::memory_order_release);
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
  void setProcessedAudio(const juce::AudioBuffer<float> &buffer,
                         double sampleRateIn,
                         juce::int64 startSampleInModificationIn) {
    const ProcessedScopedLock lock(processedAudioLock);
    if (processedAudio == nullptr)
      processedAudio = std::make_unique<ProcessedRegionData>();
    processedAudio->setAudio(buffer, sampleRateIn, startSampleInModificationIn);
  }

  // 0.7.1: un archivo guardado por una version anterior puede traer subgraves
  // que la resintesis añadio. Se limpia una sola vez al restaurarlo; el
  // archivo nuevo (v6) ya guarda la publicacion limpia.
  void sanitizeLegacyProcessedAudio() {
    const ProcessedScopedLock lock(processedAudioLock);
    if (processedAudio == nullptr || !processedAudio->hasAudio())
      return;
    const auto cleaned = lowEndGuard::cleanLegacy(
        processedAudio->audio, processedAudio->sampleRate);
    if (cleaned.applied)
      processedAudio->setAudio(cleaned.audio, processedAudio->sampleRate,
                               processedAudio->startSampleInModification);
  }

  void clearProcessedAudio() {
    const ProcessedScopedLock lock(processedAudioLock);
    processedAudio.reset();
  }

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

  // 0.6.3: the archive is the shared source of truth for every processor
  // instance bound to this modification. The monotonic revision lets each
  // per-processor cache tell whether its Project is still current.
  std::uint64_t setProjectArchive(const void *data, size_t sizeInBytes) const {
    if (data == nullptr || sizeInBytes == 0)
      return getProjectArchiveRevision();

    const ProcessedScopedLock lock(processedAudioLock);
    const bool changed =
        projectArchive.getSize() != sizeInBytes ||
        (projectArchive.getSize() > 0 &&
         std::memcmp(projectArchive.getData(), data, sizeInBytes) != 0);
    if (!changed)
      return projectArchiveRevision.load(std::memory_order_acquire);
    projectArchive = juce::MemoryBlock(data, sizeInBytes);
    return projectArchiveRevision.fetch_add(1, std::memory_order_acq_rel) + 1;
  }

  std::uint64_t getProjectArchiveRevision() const noexcept {
    return projectArchiveRevision.load(std::memory_order_acquire);
  }

  //============================================================================
  // Queries
  bool copyProjectArchive(juce::MemoryBlock &dest,
                          std::uint64_t *revisionOut = nullptr) const {
    const ProcessedScopedLock lock(processedAudioLock);
    if (projectArchive.getSize() == 0)
      return false;

    dest = projectArchive;
    if (revisionOut != nullptr)
      *revisionOut = projectArchiveRevision.load(std::memory_order_acquire);
    return true;
  }

  bool hasProjectArchive() const {
    const ProcessedScopedLock lock(processedAudioLock);
    return projectArchive.getSize() > 0;
  }

  bool hasProcessedAudio() const {
    const ProcessedScopedLock lock(processedAudioLock);
    return processedAudio != nullptr && processedAudio->hasAudio();
  }

  // 0.5.9 (D-497): revisiones vivas para el renderer offline. live = modelo
  // actual de la edicion; published = modelo del audio que se sirve. En
  // tiempo real se sirve siempre; offline solo si coinciden (si no, la region
  // calla en vez de exportar la version vieja). 0 = legado.
  void setLiveModelRevision(juce::uint64 revision) {
    liveModelRevision.store(revision, std::memory_order_release);
  }
  juce::uint64 getLiveModelRevision() const {
    return liveModelRevision.load(std::memory_order_acquire);
  }
  void setPublishedModelRevision(juce::uint64 revision) {
    publishedModelRevision.store(revision, std::memory_order_release);
  }
  juce::uint64 getPublishedModelRevision() const {
    return publishedModelRevision.load(std::memory_order_acquire);
  }

  bool copyProcessedAudio(juce::AudioBuffer<float> &buffer,
                          double &sampleRateOut,
                          juce::int64 &startSampleOut) const {
    const ProcessedScopedLock lock(processedAudioLock);
    if (processedAudio == nullptr || !processedAudio->hasAudio())
      return false;

    buffer.makeCopyOf(processedAudio->audio);
    sampleRateOut = processedAudio->sampleRate;
    startSampleOut = processedAudio->startSampleInModification;
    return true;
  }

  // Read access must hold the lock while the returned pointer is used on the
  // audio thread. tryLockProcessedAudio() gives a try-lock for the renderer so
  // it never blocks; getProcessedData() returns the raw pointer.
  ProcessedScopedTryLock tryLockProcessedAudio() const {
    return ProcessedScopedTryLock(processedAudioLock);
  }

  const ProcessedRegionData *getProcessedData() const noexcept {
    return processedAudio.get();
  }

  ProcessedRegionData *getProcessedData() noexcept {
    return processedAudio.get();
  }

  // Every playback region referencing this modification shares its edit layer,
  // so they all serve the same processed audio. This reverses the earlier
  // per-region rule, which existed when state was owned by regions rather than
  // by the modification.

  //============================================================================
  // Persistence. Stream this modification's processed audio.
  bool writeProcessedAudioToStream(juce::OutputStream &output) const {
    const ProcessedScopedLock lock(processedAudioLock);
    if (processedAudio == nullptr || !processedAudio->hasAudio())
      return false;

    const auto &data = *processedAudio;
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
  mutable ProcessedLockType processedAudioLock;
  std::unique_ptr<ProcessedRegionData> processedAudio;
  std::atomic<juce::uint64> liveModelRevision{0};
  std::atomic<juce::uint64> publishedModelRevision{0};
  mutable juce::MemoryBlock projectArchive;
  mutable std::atomic<std::uint64_t> projectArchiveRevision{0};
  // D-179: latest engine written for this modification by any instance. The
  // per-instance Project copies are caches; this is the shared value the other
  // windows read when they switch to the region.
  mutable std::atomic<int> documentSynthesisEngine{-1};
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  std::atomic<bool> restoredFromArchive{false};
#endif
};

#endif // JucePlugin_Enable_ARA
