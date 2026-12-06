// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "PitchNetEditorRenderer.h"
#include "../ARADocumentController.h"
#include "../../Models/Project.h"
#include "../../App/Interfaces/IMainView.h"
#include "../PitchNetAudioModification.h"
#include "../../Utils/Diagnostics/AraDiagnostics.h"
#include "AraRenderHelpers.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#if JucePlugin_Enable_ARA

PitchNetDocumentController *PitchNetEditorRenderer::getDocController() const {
  auto *docController = getDocumentController();
  return juce::ARADocumentControllerSpecialisation::
      getSpecialisedDocumentController<PitchNetDocumentController>(
          docController);
}

PitchNetEditorRenderer::~PitchNetEditorRenderer() {
  for (auto *sequence : listenedRegionSequences)
    sequence->removeListener(this);

  // A preview that this renderer owned or claimed must not stay bound to it:
  // nobody else would play it. Clearing the owner lets any renderer claim.
  if (auto *docCtrl = getDocController()) {
    auto &previewState = docCtrl->getPreviewState();
    PitchNetEditorRenderer *self = this;
    previewState.previewOwnerRenderer.compare_exchange_strong(self, nullptr);
    self = this;
    previewState.previewClaimedRenderer.compare_exchange_strong(self, nullptr);
  }
}

void PitchNetEditorRenderer::prepareToPlay(
    double sampleRateIn, int, int numChannelsIn,
    juce::AudioProcessor::ProcessingPrecision,
    AlwaysNonRealtime alwaysNonRealtime) {
  sampleRate = sampleRateIn;
  numChannels = numChannelsIn;
  {
    auto scratch = std::make_shared<juce::AudioBuffer<float>>(
        numChannels, static_cast<int>(std::ceil(sampleRate)));
    scratch->clear();
    previewBuffer = std::move(scratch);
  }
  previousPreviewBuffer.reset();
  lastAuditionClip.reset();
  previousPreviewLoopPosition = 0;
  previousPreviewLoopSeamless = true;
  previewLoopRange = {};
  previewLoopPosition = 0;
  previewTransitionRemaining = 0;
  previewTransitionTotal = 0;
  previewReleaseRemaining = 0;
  lastPreviewStartTime = -1.0;
  lastPreviewEndTime = -1.0;
  lastPreviewRegion = nullptr;
  lastPreviewRenderProducedAudio = false;
  wasPreviewing = false;
  if (auto *docCtrl = getDocController())
    docCtrl->getPreviewState().editorRendererSampleRate.store(sampleRate);

  readers.clear();
  mayCreateReadersWhileRendering = (alwaysNonRealtime == AlwaysNonRealtime::yes);
  if (alwaysNonRealtime == AlwaysNonRealtime::yes)
    return;

  for (auto *region : getPlaybackRegions<juce::ARAPlaybackRegion>())
    ensureReaderFor(region);

  // Readers may have appeared. Release last, after every reader is in place, so
  // a render thread that observes the new generation also observes the readers.
  readerConfigGeneration.fetch_add(1, std::memory_order_release);
}

void PitchNetEditorRenderer::ensureReaderFor(juce::ARAPlaybackRegion *region) {
  // Model thread only (prepareToPlay and region assignment).
  if (region == nullptr || region->getAudioModification() == nullptr)
    return;

  auto *source = region->getAudioModification()->getAudioSource();
  if (source != nullptr && readers.find(source) == readers.end())
    readers.emplace(source,
                    std::make_unique<juce::ARAAudioSourceReader>(source));
}

void PitchNetEditorRenderer::didAddPlaybackRegion(
    ARA::PlugIn::PlaybackRegion *) noexcept {
  // Do not touch the reader map here: this call is allowed while rendering, so
  // processBlock() may be reading it right now. Defer to configure().
  asyncConfigCallback.startConfigure();
}

void PitchNetEditorRenderer::didAddRegionSequence(
    ARA::PlugIn::RegionSequence *regionSequence) noexcept {
  auto *sequence = static_cast<juce::ARARegionSequence *>(regionSequence);
  if (sequence != nullptr && listenedRegionSequences.insert(sequence).second)
    sequence->addListener(this);
  asyncConfigCallback.startConfigure();
}

void PitchNetEditorRenderer::willRemoveRegionSequence(
    ARA::PlugIn::RegionSequence *regionSequence) noexcept {
  auto *sequence = static_cast<juce::ARARegionSequence *>(regionSequence);
  if (sequence != nullptr && listenedRegionSequences.erase(sequence) > 0)
    sequence->removeListener(this);
}

void PitchNetEditorRenderer::didAddPlaybackRegionToRegionSequence(
    juce::ARARegionSequence *, juce::ARAPlaybackRegion *) {
  // A region appearing in a sequence this renderer already previews needs a
  // reader too, and arrives without didAddPlaybackRegion() being called.
  asyncConfigCallback.startConfigure();
}

void PitchNetEditorRenderer::configure() {
  // Message thread, holding asyncConfigCallback's lock exclusively, so
  // processBlock() cannot be inside the reader map while it is rewritten.
  if (mayCreateReadersWhileRendering)
    return;

  forEachAssignedPlaybackRegion([this](juce::ARAPlaybackRegion *region) {
    ensureReaderFor(region);
    return true;
  });

  // REAPER can ask for a preview of a region it never assigned to this
  // renderer, and processBlock() honours that (see previewRegionIsAssigned).
  // Such a region is in neither list above, so prepare its reader explicitly.
  if (auto *docCtrl = getDocController())
    ensureReaderFor(docCtrl->getPreviewState().previewedRegion.load());

  // Readers may have appeared. Released last, after every reader is in place,
  // so a render thread that observes the new generation also observes the
  // readers. This is the late-reader path a silent preview waits on -
  // prepareToPlay() bumps it too, but a preview requested after that point is
  // only rescued from here.
  readerConfigGeneration.fetch_add(1, std::memory_order_release);
}

void PitchNetEditorRenderer::releaseResources() {
  readers.clear();
  previewBuffer.reset();
}

bool PitchNetEditorRenderer::readPlaybackRangeIntoBuffer(
    juce::Range<double> playbackRange, juce::ARAPlaybackRegion *region,
    juce::AudioBuffer<float> &buffer) {
  if (!region || !region->getAudioModification())
    return false;

  auto *audioModification = region->getAudioModification();
  auto *source = audioModification->getAudioSource();
  if (!source || source->getSampleRate() <= 0.0 || source->getChannelCount() <= 0)
    return false;

  auto sourceRange = juce::Range<double>(region->getStartInPlaybackTime(),
                                         region->getEndInPlaybackTime())
                         .getIntersectionWith(playbackRange);
  if (sourceRange.isEmpty())
    return false;

  auto it = readers.find(source);
  if (it == readers.end()) {
    // Reached from processBlock() via renderPreviewBuffer(). On a realtime
    // thread a miss means this region has no reader yet: give up rather than
    // allocate. Offline rendering is not realtime and has no pre-made readers,
    // so it is allowed to create one here.
    if (!mayCreateReadersWhileRendering)
      return false;
    it = readers.emplace(source, std::make_unique<juce::ARAAudioSourceReader>(
                                     source))
             .first;
  }

  const auto sourceSampleRate = source->getSampleRate();
  const int sourceChannels = source->getChannelCount();
  const auto inputOffset =
      static_cast<juce::int64>(std::llround(
          (sourceRange.getStart() - region->getStartInPlaybackTime()) *
          sourceSampleRate)) +
      region->getStartInAudioModificationSamples();
  const auto outputOffset = static_cast<juce::int64>(std::llround(
      (sourceRange.getStart() - playbackRange.getStart()) * sampleRate));
  const auto readLength = std::min(
      static_cast<juce::int64>(buffer.getNumSamples()) - outputOffset,
      static_cast<juce::int64>(
          std::llround(sourceRange.getLength() * sampleRate)));

  if (readLength <= 0 || outputOffset < 0)
    return false;

  if (juce::approximatelyEqual(sourceSampleRate, sampleRate)) {
    return it->second->read(&buffer, static_cast<int>(outputOffset),
                            static_cast<int>(readLength), inputOffset, true,
                            sourceChannels > 1);
  }

  const double ratio = sourceSampleRate / sampleRate;
  const int sourceSamplesToRead =
      std::max(1, static_cast<int>(std::ceil(readLength * ratio)) + 16);
  juce::AudioBuffer<float> sourceBuffer(buffer.getNumChannels(),
                                        sourceSamplesToRead);
  sourceBuffer.clear();
  if (!it->second->read(&sourceBuffer, 0, sourceSamplesToRead, inputOffset,
                        true, sourceChannels > 1))
    return false;

  for (int ch = 0; ch < buffer.getNumChannels(); ++ch) {
    juce::LagrangeInterpolator interpolator;
    interpolator.process(
        ratio, sourceBuffer.getReadPointer(std::min(ch, sourceChannels - 1)),
        buffer.getWritePointer(ch, static_cast<int>(outputOffset)),
        static_cast<int>(readLength));
  }

  return true;
}

void PitchNetEditorRenderer::renderPreviewBuffer(
    juce::ARAPlaybackRegion *region, double previewStartTime,
    double previewEndTime) {
  if (region == nullptr || region->getAudioModification() == nullptr)
    return;

  if (!previewBuffer) {
    if (auto *source = region->getAudioModification()->getAudioSource()) {
      if (source->getSampleRate() > 0.0)
        sampleRate = source->getSampleRate();
      if (source->getChannelCount() > 0)
        numChannels = source->getChannelCount();
    }
    previewLoopRange = {};
    previewLoopPosition = 0;
  }

  const juce::Range<double> regionRange(region->getStartInPlaybackTime(),
                                        region->getEndInPlaybackTime());
  const auto previewRange =
      regionRange.getIntersectionWith({previewStartTime, previewEndTime});
  if (previewRange.isEmpty()) {
    previewLoopRange = {};
    return;
  }

  const auto previewSamples = static_cast<int>(
      std::max<juce::int64>(1, std::llround(previewRange.getLength() *
                                            sampleRate)));

  juce::AudioBuffer<float> input(numChannels, previewSamples);
  input.clear();

  bool renderedPreview = false;
  if (auto *modification =
          region->getAudioModification<PitchNetAudioModification>()) {
    const auto lock = modification->tryLockProcessedAudio();
    if (lock.isLocked()) {
      // One modification, one processed buffer - see the playback renderer.
      const auto *data = modification->getProcessedData();
      if (data != nullptr && data->hasAudio()) {
        auto *source = modification->getAudioSource();
        const double modificationRate =
            source != nullptr ? source->getSampleRate() : 0.0;
        const auto previewStartSample = static_cast<juce::int64>(
            std::llround(previewRange.getStart() * sampleRate));
        renderedPreview = mixProcessedRegionAudio(
            input, *region, data->audio, data->sampleRate,
            data->startSampleInModification, modificationRate, sampleRate,
            previewStartSample);
      }
    }
  }

  if (!renderedPreview &&
      !readPlaybackRangeIntoBuffer(previewRange, region, input)) {
    previewLoopRange = {};
    return;
  }

  auto rendered = std::make_shared<juce::AudioBuffer<float>>(numChannels,
                                                             previewSamples);
  rendered->makeCopyOf(input);
  previewBuffer = std::move(rendered);

  previewLoopRange = juce::Range<juce::int64>::withStartAndLength(
      0, previewBuffer->getNumSamples());
  previewLoopPosition = previewLoopRange.getStart();
}

void PitchNetEditorRenderer::writePreviewOnce(
    juce::AudioBuffer<float> &buffer) {
  buffer.clear();

  if (!previewBuffer || previewLoopRange.isEmpty()) {
    return;
  }

  const int sourceChannels = previewBuffer->getNumChannels();
  const int channelsToCopy = sourceChannels == 1
                                 ? buffer.getNumChannels()
                                 : std::min(buffer.getNumChannels(), sourceChannels);
  int written = 0;
  while (written < buffer.getNumSamples()) {
    const int available =
        static_cast<int>(previewLoopRange.getEnd() - previewLoopPosition);
    const int toCopy = std::min(buffer.getNumSamples() - written, available);
    for (int ch = 0; ch < channelsToCopy; ++ch) {
      const int sourceChannel =
          auditionSourceChannelForOutput(sourceChannels, ch);
      buffer.copyFrom(ch, written, *previewBuffer, sourceChannel,
                      static_cast<int>(previewLoopPosition), toCopy);
    }
    written += toCopy;
    previewLoopPosition += toCopy;
    if (previewLoopPosition >= previewLoopRange.getEnd()) {
      previewLoopRange = {};
      break;
    }
  }

  juce::ignoreUnused(written);
}

void PitchNetEditorRenderer::writePreviewLoop(
    juce::AudioBuffer<float> &buffer) {
  buffer.clear();
  if (!previewBuffer || previewLoopRange.isEmpty())
    return;

  const int sourceChannels = previewBuffer->getNumChannels();
  const int channelsToCopy = sourceChannels == 1
                                 ? buffer.getNumChannels()
                                 : std::min(buffer.getNumChannels(), sourceChannels);
  const int loopStart = static_cast<int>(previewLoopRange.getStart());
  const int loopEnd = static_cast<int>(previewLoopRange.getEnd());
  const int loopLength = loopEnd - loopStart;
  // Drag feedback repeats the whole segment (its silent gap separates the
  // repetitions); only sustained tones crossfade their tail into the head.
  const int crossfade =
      previewLoopSeamless ? std::min(8192, std::max(1, loopLength / 2)) : 0;
  const int crossfadeStart = loopEnd - crossfade;
  auto renderLoopSample = [](const juce::AudioBuffer<float> &source,
                             juce::int64 position, int channel, bool seamless) {
    const int length = source.getNumSamples();
    if (length <= 0 || channel < 0 || channel >= source.getNumChannels())
      return 0.0f;
    position %= length;
    if (position < 0)
      position += length;
    const int overlap = seamless ? std::min(8192, std::max(1, length / 2)) : 0;
    const int overlapStart = length - overlap;
    float value = source.getSample(channel, static_cast<int>(position));
    if (overlap > 0 && position >= overlapStart) {
      const float t = static_cast<float>(position - overlapStart) / overlap;
      value = value * std::cos(t * juce::MathConstants<float>::halfPi) +
              source.getSample(channel, static_cast<int>(position - overlapStart)) *
                  std::sin(t * juce::MathConstants<float>::halfPi);
    }
    return value;
  };
  auto advanceLoopPosition = [](const juce::AudioBuffer<float> &source,
                                juce::int64 &position, bool seamless) {
    const int length = source.getNumSamples();
    if (length <= 0) {
      position = 0;
      return;
    }
    position %= length;
    if (position < 0)
      position += length;
    const int overlap = seamless ? std::min(8192, std::max(1, length / 2)) : 0;
    if (++position >= length)
      position -= length - overlap;
  };
  for (int sample = 0; sample < buffer.getNumSamples(); ++sample) {
    const int position = static_cast<int>(previewLoopPosition);
    const bool inCrossfade = crossfade > 0 && position >= crossfadeStart;
    const float t = inCrossfade
                        ? static_cast<float>(position - crossfadeStart) /
                              static_cast<float>(crossfade)
                        : 0.0f;
    const float tailGain = std::cos(t * juce::MathConstants<float>::halfPi);
    const float headGain = std::sin(t * juce::MathConstants<float>::halfPi);
    for (int ch = 0; ch < channelsToCopy; ++ch) {
      const int sourceChannel =
          auditionSourceChannelForOutput(sourceChannels, ch);
      float value = previewBuffer->getSample(sourceChannel, position);
      if (inCrossfade)
        value = value * tailGain +
                previewBuffer->getSample(sourceChannel,
                                         loopStart + position - crossfadeStart) *
                    headGain;
      if (previewTransitionRemaining > 0 && previousPreviewBuffer &&
          (previousPreviewBuffer->getNumChannels() == 1 ||
           ch < previousPreviewBuffer->getNumChannels())) {
        const int previousSourceChannel =
            auditionSourceChannelForOutput(
                previousPreviewBuffer->getNumChannels(), ch);
        const float oldValue = renderLoopSample(
            *previousPreviewBuffer, previousPreviewLoopPosition,
            previousSourceChannel, previousPreviewLoopSeamless);
        const float handoff = 1.0f - static_cast<float>(previewTransitionRemaining) /
                                           static_cast<float>(previewTransitionTotal);
        value = oldValue * std::cos(handoff * juce::MathConstants<float>::halfPi) +
                value * std::sin(handoff * juce::MathConstants<float>::halfPi);
      }
      buffer.setSample(ch, sample, std::isfinite(value) ? value : 0.0f);
    }
    ++previewLoopPosition;
    if (previewLoopPosition >= loopEnd)
      previewLoopPosition -= loopLength - crossfade;
    if (previewTransitionRemaining > 0 && previousPreviewBuffer &&
        previousPreviewBuffer->getNumSamples() > 0) {
      advanceLoopPosition(*previousPreviewBuffer, previousPreviewLoopPosition,
                          previousPreviewLoopSeamless);
      --previewTransitionRemaining;
    }
  }
}

bool PitchNetEditorRenderer::readFromARARegions(
    juce::AudioBuffer<float> &buffer, juce::int64 timeInSamples,
    int numSamples) {
  buffer.clear();
  bool didRender = false;
  for (auto *region : getPlaybackRegions()) {
    if (!region || !region->getAudioModification())
      continue;

    auto *source = region->getAudioModification()->getAudioSource();
    auto it = readers.find(const_cast<juce::ARAAudioSource *>(source));
    if (it == readers.end() && source)
      it = readers.emplace(const_cast<juce::ARAAudioSource *>(source),
                           std::make_unique<juce::ARAAudioSourceReader>(
                               const_cast<juce::ARAAudioSource *>(source)))
               .first;
    if (it == readers.end())
      continue;

    juce::AudioBuffer<float> regionBuffer(buffer.getNumChannels(), numSamples);
    regionBuffer.clear();
    if (!readPlaybackRegionIntoBlock(region, *it->second, sampleRate,
                                     timeInSamples, regionBuffer))
      continue;

    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
      buffer.addFrom(ch, 0, regionBuffer, ch, 0, numSamples);
    didRender = true;
  }

  return didRender;
}

bool PitchNetEditorRenderer::processBlock(
    juce::AudioBuffer<float> &buffer, juce::AudioProcessor::Realtime realtime,
    const juce::AudioPlayHead::PositionInfo &posInfo) noexcept {
  juce::ignoreUnused(realtime);

  auto *docCtrl = getDocController();
  if (!docCtrl)
    return true;

  // See PitchNetPlaybackRenderer::processBlock(): the editor renderer reads
  // the same regions and needs the same exclusion during host graph edits.
  const auto processingLock = docCtrl->getProcessingLock();
  if (!processingLock.isLocked())
    return true;

  // Editor-renderer region assignment is allowed while rendering, so the
  // editing lock above does not cover it (see AraAsyncConfigurationCallback).
  // This second try-lock excludes the reader rebuild in configure().
  //
  // Deliberately no buffer.clear() on either early return: the playback
  // renderer has already written this block into the same buffer
  // (processBlockForARA calls it first), and clearing would silence it.
  const auto configLock = asyncConfigCallback.tryLockForRender();
  if (!configLock.isLocked())
    return true;

  auto &previewState = docCtrl->getPreviewState();
  const bool previewRequested = previewState.auditionActive.load() ||
                                previewState.previewedRegion.load() != nullptr;
  // Some ARA hosts momentarily report a playing transport while asking the
  // editor renderer for a stopped-preview block. Honour an explicit preview
  // request in that case; normal transport playback still takes the path
  // below when no preview is active.
  if (!posInfo.getIsPlaying() || previewRequested) {
    auto *previewRegion = previewState.previewedRegion.load();
    auto *previewOwner = previewState.previewOwnerRenderer.load();
    const auto previewRegionIsAssigned = [&]() {
      if (previewRegion == nullptr)
        return false;

      // Resolved on the model thread from region and region-sequence
      // assignments (see startPreviewRange()).
      if (previewOwner != nullptr)
        return previewOwner == this;

      const auto &assignedRegions = getPlaybackRegions();
      // REAPER can request an editor preview before assigning this renderer a
      // region. The document-level preview selection is authoritative there.
      if (assignedRegions.empty())
        return true;

      for (auto *region : assignedRegions)
        if (region == previewRegion)
          return true;

      return false;
    }();

    auto audition = std::atomic_load(&previewState.auditionClip);
    if (previewState.auditionActive.load() && audition) {
      auto *claimedRenderer = previewState.previewClaimedRenderer.load();
      // With several instances (a lead track and its duplicated harmony
      // track) every editor renderer sees the same document-level audition.
      // Only the renderer that owns the edited region may claim it; otherwise
      // the audition plays through another track, which is silent when that
      // track is muted or the harmony track is soloed. Without a known owner
      // any renderer may claim it, as before.
      if (claimedRenderer == nullptr && previewOwner != nullptr &&
          previewOwner != this) {
        previewState.auditionBlocksSkippedNotOwner.fetch_add(1);
        buffer.clear();
        return true;
      }
      if (claimedRenderer == nullptr) {
        PitchNetEditorRenderer *expected = nullptr;
        previewState.previewClaimedRenderer.compare_exchange_strong(expected,
                                                                     this);
        claimedRenderer = previewState.previewClaimedRenderer.load();
      }
      if (claimedRenderer != this) {
        buffer.clear();
        return true;
      }
      if (audition != lastAuditionClip) {
        // Allocated storage is not necessarily rendered audio. Only hand off
        // from an audition that is still playing.
        const bool hasActivePreview = wasPreviewing && previewBuffer &&
                                      !previewLoopRange.isEmpty();
        const AuditionKind previousKind =
            lastAuditionClip ? lastAuditionClip->kind : AuditionKind::None;
        const int previousLength =
            previousPreviewBuffer && hasActivePreview
                ? previousPreviewBuffer->getNumSamples()
                : 0;
        previousPreviewBuffer = hasActivePreview ? std::move(previewBuffer)
                                                 : nullptr;
        previousPreviewLoopPosition = hasActivePreview ? previewLoopPosition : 0;
        previousPreviewLoopSeamless = previewLoopSeamless;
        // 0.4.1 (V1): only a drag rendering replaced by another drag rendering
        // keeps the repetition point and crossfades. A new key, a new selection
        // or a voice<->key switch starts at the first sample with no mix from
        // the audition it replaces.
        const bool keepDragContinuity =
            hasActivePreview &&
            previousKind == AuditionKind::DraggedSegment &&
            audition->kind == AuditionKind::DraggedSegment;
        previewTransitionTotal = 4096;
        previewTransitionRemaining =
            keepDragContinuity ? previewTransitionTotal : 0;
        previewBuffer = std::shared_ptr<const juce::AudioBuffer<float>>(
            audition, &audition->buffer);
        previewLoopRange = juce::Range<juce::int64>::withStartAndLength(
            0, previewBuffer->getNumSamples());
        previewLoopSeamless = audition->seamless;
        previewLoopPosition =
            keepDragContinuity
                ? auditionStartCursor(previousKind, audition->kind,
                                      previousPreviewLoopPosition,
                                      previousLength,
                                      previewBuffer->getNumSamples())
                : 0;
        previewReleaseRemaining = 0;
        lastAuditionClip = audition;
      }
      writePreviewLoop(buffer);
      previewState.auditionBlocksWritten.fetch_add(1);
      if (!std::exchange(wasPreviewing, true))
        buffer.applyGainRamp(0, std::min(
                                      static_cast<int>(std::round(0.001 * sampleRate)),
                                      buffer.getNumSamples()),
                              0.0f, 1.0f);
      return true;
    }
    if (!previewRegion || !previewRegionIsAssigned) {
      buffer.clear();
      const bool wasSounding = std::exchange(wasPreviewing, false);
      // 0.4.1 (V1): short release. Keep the last rendered audition for a few
      // milliseconds and fade it out instead of cutting it at the block edge.
      if (wasSounding && previewBuffer && !previewLoopRange.isEmpty()) {
        writePreviewOnce(buffer);
        const int release = std::min(
            buffer.getNumSamples(), auditionReleaseSamples(sampleRate));
        buffer.applyGainRamp(0, release, 1.0f, 0.0f);
        if (release < buffer.getNumSamples())
          buffer.clear(release, buffer.getNumSamples() - release);
      }
      lastAuditionClip.reset();
      lastPreviewStartTime = -1.0;
      lastPreviewEndTime = -1.0;
      lastPreviewRegion = nullptr;
      previewLoopRange = {};
      previewLoopPosition = 0;
      return true;
    }

    auto *claimedRenderer = previewState.previewClaimedRenderer.load();
    if (claimedRenderer != this) {
      if (claimedRenderer != nullptr) {
        buffer.clear();
        return true;
      }

      PitchNetEditorRenderer *expected = nullptr;
      if (!previewState.previewClaimedRenderer.compare_exchange_strong(
              expected, this)) {
        buffer.clear();
        return true;
      }
    }

    const auto previewGeneration =
        previewState.previewGeneration.load(std::memory_order_acquire);
    const auto readerConfig =
        readerConfigGeneration.load(std::memory_order_acquire);
    const double previewStartTime = previewState.previewStartTime.load();
    const double previewEndTime = previewState.previewEndTime.load();

    // Two independent reasons to render, and they must not be merged. An
    // explicit request always renders, even for the span that just played -
    // pressing audition again has to make sound. A reader-configuration change
    // renders only a preview that produced nothing, so readers appearing while
    // a preview is playing cannot restart it.
    //
    // The outcome is recorded from the render itself rather than inferred
    // later: writePreviewOnce() empties previewLoopRange when playback finishes
    // normally, which would make a completed preview indistinguishable from a
    // failed one and retry it on the next reader change.
    const bool explicitRequest = previewGeneration != lastPreviewGeneration;
    const bool spanChanged =
        !juce::approximatelyEqual(previewStartTime, lastPreviewStartTime) ||
        !juce::approximatelyEqual(previewEndTime, lastPreviewEndTime) ||
        previewRegion != lastPreviewRegion;
    const bool retryFailedRender = readerConfig != lastReaderConfigGeneration &&
                                   !lastPreviewRenderProducedAudio;
    lastReaderConfigGeneration = readerConfig;

    if (explicitRequest || spanChanged || retryFailedRender) {
      renderPreviewBuffer(previewRegion, previewStartTime, previewEndTime);
      lastPreviewRenderProducedAudio = !previewLoopRange.isEmpty();
      lastPreviewGeneration = previewGeneration;
      lastPreviewStartTime = previewStartTime;
      lastPreviewEndTime = previewEndTime;
      lastPreviewRegion = previewRegion;
    }

    writePreviewOnce(buffer);
    if (!std::exchange(wasPreviewing, true))
      buffer.applyGainRamp(0, std::min(50, buffer.getNumSamples()), 0.0f,
                           1.0f);
    return true;
  }

  // During host playback the PlaybackRenderer already renders the program into
  // this buffer. The host calls both renderers with the same buffer
  // (processBlockForARA: playbackRenderer->processBlock then
  // editorRenderer->processBlock), so if we render and add the program here as
  // well, the two identical copies sum and the output is +6 dB too loud (for a
  // stereo source each channel doubles, which sounds like L and R were summed).
  // The editor renderer only auditions edits via the preview path above while
  // the transport is stopped; during playback it must contribute nothing.
  lastPreviewStartTime = -1.0;
  lastPreviewEndTime = -1.0;
  lastPreviewRegion = nullptr;
  previewLoopRange = {};
  previewLoopPosition = 0;
  wasPreviewing = false;
  return true;
}

#endif // JucePlugin_Enable_ARA

