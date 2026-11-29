// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "PitchNetPlaybackRenderer.h"
#include "../ARADocumentController.h"
#include "../../Models/Project.h"
#include "../../App/Interfaces/IMainView.h"
#include "../PitchNetAudioModification.h"
#include "../../Utils/Diagnostics/AraDiagnostics.h"

#include <algorithm>
#include <cmath>
#include <limits>

#if JucePlugin_Enable_ARA

PitchNetDocumentController *
PitchNetPlaybackRenderer::getDocController() const {
  auto *docController = getDocumentController();
  return juce::ARADocumentControllerSpecialisation::
      getSpecialisedDocumentController<PitchNetDocumentController>(
          docController);
}

void PitchNetPlaybackRenderer::prepareToPlay(
    double sampleRateIn, int maxBlockSize, int numChannelsIn,
    juce::AudioProcessor::ProcessingPrecision,
    AlwaysNonRealtime alwaysNonRealtime) {
  sampleRate = sampleRateIn;
  numChannels = numChannelsIn;
  offlineRendering = (alwaysNonRealtime == AlwaysNonRealtime::yes);
  preparedBlockSize = std::max(1, maxBlockSize);
  tempBuffer =
      std::make_unique<juce::AudioBuffer<float>>(numChannels, maxBlockSize);
  // Fallback slot only: see the member comment. 8x covers source rates up to
  // 352.8 kHz at 44.1 kHz without ever growing from the render callback.
  ara_src::prepareResamplingState(
      fallbackResamplingState, numChannels,
      ara_src::sourceSamplesForWindow(preparedBlockSize, 8.0),
      preparedBlockSize);
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  // D-136: reference buffers for the per-block comparison. Pre-allocated here
  // so the render thread never allocates.
  diagRawBuffer =
      std::make_unique<juce::AudioBuffer<float>>(numChannels, maxBlockSize);
  diagProcessedBuffer =
      std::make_unique<juce::AudioBuffer<float>>(numChannels, maxBlockSize);
  diagTempBuffer =
      std::make_unique<juce::AudioBuffer<float>>(numChannels, maxBlockSize);
  ara_src::prepareResamplingState(
      diagFallbackRawState, numChannels,
      ara_src::sourceSamplesForWindow(preparedBlockSize, 8.0),
      preparedBlockSize);
  ara_src::prepareResamplingState(
      diagFallbackProcessedState, numChannels,
      ara_src::sourceSamplesForWindow(preparedBlockSize, 8.0),
      preparedBlockSize);
#endif

  bool useBuffered = (alwaysNonRealtime == AlwaysNonRealtime::no);
  juce::ignoreUnused(useBuffered);

  if (auto *docCtrl = getDocController()) {
    docCtrl->ensureHeadlessPlaybackBinding();
    docCtrl->prepareDocumentPlayback(sampleRate, maxBlockSize);
    docCtrl->processPlaybackRegions(getPlaybackRegions(), sampleRate);
  }

  // Readers and resampler slots for the regions assigned so far. Regions the
  // host assigns later arrive via didAddPlaybackRegion(), also on the model
  // thread, so processBlock() never has to allocate.
  for (auto *region : getPlaybackRegions<juce::ARAPlaybackRegion>())
    ensureRenderResourcesFor(region);
}

void PitchNetPlaybackRenderer::releaseResources() {
  readers.clear();
  rawResamplingStates.clear();
  processedResamplingStates.clear();
  fallbackResamplingState = AraResamplingState{};
  tempBuffer.reset();
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  diagRawResamplingStates.clear();
  diagProcessedResamplingStates.clear();
  diagFallbackRawState = AraResamplingState{};
  diagFallbackProcessedState = AraResamplingState{};
#endif
  preparedBlockSize = 0;
}

void PitchNetPlaybackRenderer::ensureRenderResourcesFor(
    juce::ARAPlaybackRegion *region) {
  // Model thread only (prepareToPlay and region assignment). Allocating the
  // reader and both resampler slots here is what keeps processBlock()
  // allocation-free.
  if (region == nullptr)
    return;

  auto rawSlot = rawResamplingStates.try_emplace(region).first;
  auto processedSlot = processedResamplingStates.try_emplace(region).first;
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  // D-136: mirror slots, so a reference render can reuse the very same
  // resampler state the real path uses.
  auto diagRawSlot = diagRawResamplingStates.try_emplace(region).first;
  auto diagProcessedSlot =
      diagProcessedResamplingStates.try_emplace(region).first;
#endif

  auto *modification = region->getAudioModification();
  auto *source =
      modification != nullptr ? modification->getAudioSource() : nullptr;
  if (source != nullptr && readers.find(source) == readers.end())
    readers.emplace(source,
                    std::make_unique<juce::ARAAudioSourceReader>(source));

  // V3 (D-403): size the scratch from the rates this region can reach, here on
  // the model thread. The render callback only reuses this capacity.
  const int block = std::max(1, preparedBlockSize);
  const int channels = std::max(1, numChannels);
  double highestInputRate =
      std::max(sampleRate, source != nullptr ? source->getSampleRate()
                                             : sampleRate);
  if (auto *pitchModification =
          dynamic_cast<PitchNetAudioModification *>(modification)) {
    // The processed publication can carry the project's rate; include it so a
    // publication never needs a resize from the audio thread.
    if (const auto *snapshot =
            pitchModification->getProcessedDataForAudio()) {
      if (snapshot->sampleRate > 0.0)
        highestInputRate = std::max(highestInputRate, snapshot->sampleRate);
    }
  }
  const double ratio =
      sampleRate > 0.0 ? std::max(1.0, highestInputRate / sampleRate) : 1.0;
  const int sourceSamples = ara_src::sourceSamplesForWindow(block, ratio);
  ara_src::prepareResamplingState(rawSlot->second, channels, sourceSamples,
                                  block);
  ara_src::prepareResamplingState(processedSlot->second, channels,
                                  sourceSamples, block);
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  ara_src::prepareResamplingState(diagRawSlot->second, channels, sourceSamples,
                                  block);
  ara_src::prepareResamplingState(diagProcessedSlot->second, channels,
                                  sourceSamples, block);
#endif

  ARA_DIAG("renderResources region=" + ARA_DIAG_PTR(region) +
           " mod=" + ARA_DIAG_PTR(modification) + " readerOk=" +
           juce::String(source != nullptr &&
                        readers.find(source) != readers.end() ? 1 : 0));
}

void PitchNetPlaybackRenderer::didAddPlaybackRegion(
    ARA::PlugIn::PlaybackRegion *playbackRegion) noexcept {
  ensureRenderResourcesFor(
      static_cast<juce::ARAPlaybackRegion *>(playbackRegion));
}

void PitchNetPlaybackRenderer::willRemovePlaybackRegion(
    ARA::PlugIn::PlaybackRegion *playbackRegion) noexcept {
  // Drop resampler state keyed by this pointer so a later region that reuses
  // the address cannot inherit it. Readers are keyed by audio source and are
  // cleared in releaseResources().
  auto *region = static_cast<juce::ARAPlaybackRegion *>(playbackRegion);
  rawResamplingStates.erase(region);
  processedResamplingStates.erase(region);
}

#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
// D-136: analysis frames of a block window whose pitch ratio differs from 1.
//
// The ratio is the one the synthesiser builds
// (IncrementalSynthesizer::buildPitchRatioCurve): target F0 (project base pitch
// + delta + global pitch offset) over source F0, with the same 1e-3 tolerance.
// Returns -1 when the project cannot be reached (editor closed) or the window
// cannot be mapped to project frames.
static int diagCountRatioNotOneFrames(const Project *project,
                                      const juce::ARAPlaybackRegion &region,
                                      juce::int64 timeInSamples, int numSamples,
                                      double outputSampleRate) {
  if (project == nullptr || region.getAudioModification() == nullptr)
    return -1;
  auto *source = region.getAudioModification()->getAudioSource();
  if (source == nullptr)
    return -1;
  const double sourceRate = source->getSampleRate();
  if (sourceRate <= 0.0 || outputSampleRate <= 0.0)
    return -1;

  const auto &audioData = project->getAudioData();
  const auto &srcF0 =
      audioData.denseF0.empty() ? audioData.f0 : audioData.denseF0;
  if (srcF0.empty() || audioData.basePitch.empty())
    return -1;

  // Playback time of the block -> source (modification) samples.
  const double blockStartSeconds =
      static_cast<double>(timeInSamples) / outputSampleRate;
  const double offsetSeconds =
      blockStartSeconds - region.getStartInPlaybackTime();
  const auto modStart =
      region.getStartInAudioModificationSamples() +
      static_cast<juce::int64>(std::llround(offsetSeconds * sourceRate));
  const auto modEnd =
      modStart + static_cast<juce::int64>(
                      std::llround(static_cast<double>(numSamples) /
                                   outputSampleRate * sourceRate));

  // Modification samples -> project analysis frames (hop 512 at project rate).
  const double projectRate = static_cast<double>(audioData.sampleRate);
  const int frameStart = static_cast<int>(
      std::floor(static_cast<double>(modStart) * projectRate / sourceRate /
                 HOP_SIZE));
  const int frameEnd = static_cast<int>(
      std::ceil(static_cast<double>(modEnd) * projectRate / sourceRate /
                HOP_SIZE));
  const int clampedStart = std::max(frameStart, 0);
  const int clampedEnd =
      std::min(frameEnd, static_cast<int>(audioData.basePitch.size()));
  if (clampedEnd <= clampedStart)
    return 0;

  const auto target = project->getAdjustedF0ForRange(clampedStart, clampedEnd);
  int count = 0;
  for (size_t i = 0; i < target.size(); ++i) {
    const int frame = clampedStart + static_cast<int>(i);
    if (frame < 0 || frame >= static_cast<int>(srcF0.size()))
      continue;
    const float sourceF0 = srcF0[static_cast<size_t>(frame)];
    const float targetF0 = target[i];
    if (sourceF0 > 0.0f && targetF0 > 0.0f) {
      const float ratio = targetF0 / sourceF0;
      if (std::abs(ratio - 1.0f) > 1e-3f)
        ++count;
    }
  }
  return count;
}
#endif


bool PitchNetPlaybackRenderer::processBlock(
    juce::AudioBuffer<float> &buffer, juce::AudioProcessor::Realtime realtime,
    const juce::AudioPlayHead::PositionInfo &posInfo) noexcept {
  // Get document controller for accessing MainComponent
  auto *docCtrl = getDocController();
  if (!docCtrl) {
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
    araBlockTracePushExit(1, posInfo.getTimeInSamples().orFallback(0),
                           buffer.getNumSamples(), araDiagThreadId(), 0);
#endif
    buffer.clear();
    return true;
  }

  // D-285: el render pendiente ya NO es una puerta de audio. Mientras el nuevo
  // render llega se oye el ultimo audio publicado (criterio de Melodyne: nunca
  // silencio, como mucho el audio anterior). Este mute era el que dejaba la
  // region muda para siempre cuando un cierre se perdia.
  //
  // Produce nothing while the host is mutating the model graph: any region
  // this block would read may be freed before the block finishes.
  //
  // "Nothing" has to mean silence, not passthrough. Every other exit from this
  // function clears, and neither processBlockForARA() nor the processor's ARA
  // branch clears afterwards, so returning early without clearing would hand
  // the host's own input buffer to the output for the length of an editing
  // cycle.
  const auto processingLock = docCtrl->getProcessingLock();
  if (!processingLock.isLocked()) {
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
    araBlockTracePushExit(2, posInfo.getTimeInSamples().orFallback(0),
                           buffer.getNumSamples(), araDiagThreadId(),
                           docCtrl->diagDocumentHydrated() ? 1 : 0);
#endif
    buffer.clear();
    return true;
  }

  // P1b: mientras la modificacion tenga un render pendiente ya no se silencia
  // (D-285): se oye el ultimo audio publicado y, al llegar el render, el nuevo.
  // El mute por `renderPending` convertia un cierre perdido en un mute eterno.

  auto timeInSamples = posInfo.getTimeInSamples().orFallback(0);
  bool isPlaying = posInfo.getIsPlaying();
  int numSamples = buffer.getNumSamples();
  const bool shouldSyncUi = (realtime == juce::AudioProcessor::Realtime::yes);
  const bool hasPlaybackRegions = !getPlaybackRegions().empty();

  syncHostLoopState(docCtrl, posInfo, shouldSyncUi);

  auto notifyHostStopped = [&]() {
    if (shouldSyncUi && docCtrl && docCtrl->getMainComponent()) {
      auto state = hostUiSyncState;
      if (!state->stoppedPending.exchange(true)) {
        juce::Component::SafePointer<juce::Component> safeMain(
            docCtrl->getMainComponent()->getComponent());
        juce::MessageManager::callAsync([safeMain, state]() {
          state->stoppedPending.store(false);
          if (auto *view = dynamic_cast<IMainView *>(safeMain.getComponent()))
            view->notifyHostStopped();
        });
      }
    }
  };

  auto notifyHostPlayState = [&](bool playing) {
    if (shouldSyncUi && docCtrl && docCtrl->getMainComponent()) {
      auto state = hostUiSyncState;
      if (state->latestPlaying.exchange(playing) == playing)
        return;

      if (!state->playStatePending.exchange(true)) {
        juce::Component::SafePointer<juce::Component> safeMain(
            docCtrl->getMainComponent()->getComponent());
        juce::MessageManager::callAsync([safeMain, state]() {
          state->playStatePending.store(false);
          if (auto *view = dynamic_cast<IMainView *>(safeMain.getComponent()))
            view->updateHostPlaybackState(state->latestPlaying.load());
        });
      }
    }
  };

  if (!isPlaying) {
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
    araBlockTracePushExit(3, timeInSamples, numSamples, araDiagThreadId(),
                           docCtrl->diagDocumentHydrated() ? 1 : 0);
#endif
    notifyHostPlayState(false);
    notifyHostStopped();
    buffer.clear();
    return true;
  }

  if (!hasPlaybackRegions) {
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
    araBlockTracePushExit(4, timeInSamples, numSamples, araDiagThreadId(),
                           docCtrl->diagDocumentHydrated() ? 1 : 0);
#endif
    notifyHostPlayState(true);
    buffer.clear();
    return true;
  }

  notifyHostPlayState(true);

  // ARA transport playback is strictly per-region (VocalNet's model): a region
  // plays either the processed audio stored on its AudioModification (if it
  // was changed) or its raw ARA source (if not). The realtime playback engine
  // is deliberately NOT part of this path — it holds a single (edited/composite)
  // project shared across all plugin instances, so voicing it here bled the
  // wrong audio across tracks and masked publication bugs.
  buffer.clear();
  renderProcessedRegions(buffer, timeInSamples, numSamples);
  return true;
}

void PitchNetPlaybackRenderer::syncHostLoopState(
    PitchNetDocumentController *docCtrl,
    const juce::AudioPlayHead::PositionInfo &posInfo, bool shouldSyncUi) {
  if (!shouldSyncUi || !docCtrl || !docCtrl->getMainComponent())
    return;

  HostLoopState loopState;
  loopState.enabled = posInfo.getIsLooping();

  if (auto loopPoints = posInfo.getLoopPoints()) {
    if (auto bpm = posInfo.getBpm()) {
      if (*bpm > 0.0) {
        loopState.startSeconds = loopPoints->ppqStart * 60.0 / *bpm;
        loopState.endSeconds = loopPoints->ppqEnd * 60.0 / *bpm;
        loopState.hasRange = loopState.endSeconds > loopState.startSeconds;
      }
    }
  }

  if (hasPreviousLoopState && loopState == previousLoopState)
    return;

  previousLoopState = loopState;
  hasPreviousLoopState = true;
  auto state = hostUiSyncState;
  state->latestLoopStartSeconds.store(loopState.startSeconds);
  state->latestLoopEndSeconds.store(loopState.endSeconds);
  state->latestLoopEnabled.store(loopState.enabled);
  state->latestLoopHasRange.store(loopState.hasRange);

  if (!state->loopPending.exchange(true)) {
    juce::Component::SafePointer<juce::Component> safeMain(
        docCtrl->getMainComponent()->getComponent());
    juce::MessageManager::callAsync([safeMain, state]() {
      state->loopPending.store(false);
      if (auto *view = dynamic_cast<IMainView *>(safeMain.getComponent())) {
        view->updateHostLoopRange(
            state->latestLoopStartSeconds.load(),
            state->latestLoopEndSeconds.load(),
            state->latestLoopEnabled.load(),
            state->latestLoopHasRange.load());
      }
    });
  }
}

#endif // JucePlugin_Enable_ARA

