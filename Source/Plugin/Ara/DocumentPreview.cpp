// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "../ARADocumentController.h"
#include "../../Models/Project.h"
#include "../PitchNetAudioModification.h"
#include "PitchNetPlaybackRenderer.h"
#include "../../App/Interfaces/IMainView.h"
#include "../../Utils/Diagnostics/AraDiagnostics.h"

#include <algorithm>
#include <cmath>

#if JucePlugin_Enable_ARA

namespace {
juce::AudioBuffer<float> resampleAuditionBuffer(
    const juce::AudioBuffer<float> &source, double sourceRate,
    double destinationRate) {
  if (source.getNumSamples() <= 0 || !std::isfinite(sourceRate) ||
      !std::isfinite(destinationRate) || sourceRate <= 0.0 ||
      destinationRate <= 0.0 ||
      juce::approximatelyEqual(sourceRate, destinationRate)) {
    juce::AudioBuffer<float> copy;
    copy.makeCopyOf(source);
    return copy;
  }

  const int outputSamples = std::max(
      1, static_cast<int>(std::lround(source.getNumSamples() *
                                       destinationRate / sourceRate)));
  juce::AudioBuffer<float> output(source.getNumChannels(), outputSamples);
  for (int channel = 0; channel < source.getNumChannels(); ++channel) {
    const auto *input = source.getReadPointer(channel);
    auto *destination = output.getWritePointer(channel);
    for (int sample = 0; sample < outputSamples; ++sample) {
      const double inputPosition = std::min(
          static_cast<double>(source.getNumSamples() - 1),
          sample * sourceRate / destinationRate);
      const int left = static_cast<int>(inputPosition);
      const int right = std::min(source.getNumSamples() - 1, left + 1);
      const float fraction = static_cast<float>(inputPosition - left);
      const float leftSample = std::isfinite(input[left]) ? input[left] : 0.0f;
      const float rightSample = std::isfinite(input[right]) ? input[right] : 0.0f;
      const float value = leftSample + fraction * (rightSample - leftSample);
      destination[sample] = std::isfinite(value) ? value : 0.0f;
    }
  }
  return output;
}
} // namespace


// Takes MODIFICATION seconds, because that is the space the Project - and so
// the piano roll the user is selecting in - lives in. Previously it took
// playback seconds while its only caller passed modification seconds, so the
// two agreed only while a region sat at timeline zero. Move the event and
// auditioning a span before the region start found no region at all (silence),
// while a span after it played audio offset by the region's timeline position.
void PitchNetDocumentController::startPreviewRange(
    double previewStartInModificationSeconds,
    double previewEndInModificationSeconds) {
  if (!currentDocument)
    return;

  // No time-stretching is supported, so a region's modification span and its
  // playback span have the same length.
  const auto regionSpanInModification = [](const juce::ARAPlaybackRegion *r) {
    const double start = r->getStartInAudioModificationTime();
    return std::pair<double, double>{
        start, start + (r->getEndInPlaybackTime() - r->getStartInPlaybackTime())};
  };

  const auto coversRequestedSpan = [&](const juce::ARAPlaybackRegion *r) {
    if (r == nullptr)
      return false;
    if (currentRegionSequence && r->getRegionSequence() != currentRegionSequence)
      return false;
    const auto [startInMod, endInMod] = regionSpanInModification(r);
    return previewEndInModificationSeconds > startInMod &&
           previewStartInModificationSeconds < endInMod;
  };

  // Prefer the region the user actually selected in the host. Splitting an
  // event produces several playback regions aliasing ONE audio modification,
  // so they all share a persistent ID and cannot be told apart by key - but the
  // host reports the selection through ARAViewSelection, and the editor stores
  // the resolved region here. Without this the search below simply takes the
  // first region that happens to overlap, which for duplicates means auditioning
  // through whichever copy the document enumerates first rather than the one
  // being edited.
  juce::ARAPlaybackRegion *previewRegion = nullptr;
  if (auto *selected = getCurrentPlaybackRegion(); coversRequestedSpan(selected))
    previewRegion = selected;

  // Nothing selected, or the selection does not cover the requested span: fall
  // back to whichever region overlaps it.
  if (previewRegion == nullptr) {
    for (auto *source : currentDocument->getAudioSources<juce::ARAAudioSource>()) {
      if (!source)
        continue;
      for (auto *modification : source->getAudioModifications()) {
        if (!modification)
          continue;
        for (auto *region : modification->getPlaybackRegions()) {
          if (!region ||
              (currentRegionSequence &&
               region->getRegionSequence() != currentRegionSequence))
            continue;
          const auto [regionStartInMod, regionEndInMod] =
              regionSpanInModification(region);
          if (previewEndInModificationSeconds > regionStartInMod &&
              previewStartInModificationSeconds < regionEndInMod) {
            previewRegion = region;
            break;
          }
        }
        if (previewRegion)
          break;
      }
      if (previewRegion)
        break;
    }
  }

  ARA_DIAG("previewRange start=" + juce::String(previewStartInModificationSeconds) +
           " end=" + juce::String(previewEndInModificationSeconds) +
           " region=" + ARA_DIAG_PTR(previewRegion));
  if (!previewRegion)
    return;

  // Clamp in modification space, then convert to the playback time the render
  // path downstream expects.
  const auto [regionStartInMod, regionEndInMod] =
      regionSpanInModification(previewRegion);
  const double startInMod = juce::jlimit(regionStartInMod, regionEndInMod,
                                         previewStartInModificationSeconds);
  const double endInMod = juce::jlimit(regionStartInMod, regionEndInMod,
                                       previewEndInModificationSeconds);
  if (endInMod <= startInMod)
    return;

  // Which editor renderer plays this region? Hosts assign editor renderers
  // either playback regions or region sequences (tracks). With several
  // instances (a lead track and its duplicated harmony track) only the one
  // whose assignment covers the region may play the preview; otherwise the
  // audition comes out of another track and can be inaudible.
  PitchNetEditorRenderer *owner = nullptr;
  juce::String rendererReport;
  {
    auto *sequence = previewRegion->getRegionSequence();
    int index = 0;
    for (auto *renderer :
         getDocumentController()->getEditorRenderers<PitchNetEditorRenderer>()) {
      if (renderer == nullptr)
        continue;
      const auto &regions = renderer->getPlaybackRegions<juce::ARAPlaybackRegion>();
      const auto &sequences = renderer->getRegionSequences<juce::ARARegionSequence>();
      const bool hasRegion =
          std::find(regions.begin(), regions.end(), previewRegion) != regions.end();
      const bool hasSequence =
          sequence != nullptr &&
          std::find(sequences.begin(), sequences.end(), sequence) != sequences.end();
      if ((hasRegion || hasSequence) && owner == nullptr)
        owner = renderer;
      rendererReport << " r" << index++ << "=" << ARA_DIAG_PTR(renderer)
                     << "(regions=" << static_cast<int>(regions.size())
                     << " sequences=" << static_cast<int>(sequences.size())
                     << (hasRegion ? " ownsRegion" : "")
                     << (hasSequence ? " ownsSequence" : "") << ")";
    }
  }
  previewState.previewOwnerRenderer.store(owner);
  ARA_DIAG("previewOwner owner=" + ARA_DIAG_PTR(owner) + rendererReport);

  const double modificationToPlayback =
      previewRegion->getStartInPlaybackTime() - regionStartInMod;
  previewState.previewStartTime.store(startInMod + modificationToPlayback);
  previewState.previewEndTime.store(endInMod + modificationToPlayback);
  previewState.previewClaimedRenderer.store(nullptr);
  previewState.previewedRegion.store(previewRegion);
  // Last, so a render thread that observes the bump also sees the new range.
  previewState.previewGeneration.fetch_add(1, std::memory_order_release);

  // Model thread. A host may preview a region it never assigned to an editor
  // renderer, in which case no assignment callback fires and the renderer has
  // no reader for it. Ask for one now; the renderer does the thread bridging.
  for (auto *renderer :
       getDocumentController()->getEditorRenderers<PitchNetEditorRenderer>())
    if (renderer != nullptr)
      renderer->requestReaderConfiguration();

  // V4 (D-404): the preview audio is prepared here, on the model thread, and
  // published for the render callback. When the reader does not exist yet the
  // renderer's configure() retries once it does.
  for (auto *renderer :
       getDocumentController()->getEditorRenderers<PitchNetEditorRenderer>())
    if (renderer != nullptr)
      renderer->preparePreviewNow();
}

void PitchNetDocumentController::startPreviewAudio(
    const juce::AudioBuffer<float> &buffer, double sampleRate, bool wholeSegment) {
  previewState.auditionSeamless.store(!wholeSegment);
  if (buffer.getNumSamples() <= 0)
    return;
  const double sourceRate = sampleRate > 0.0 ? sampleRate : 44100.0;
  const double rendererRate = previewState.editorRendererSampleRate.load();
  auto preview = std::make_shared<juce::AudioBuffer<float>>(
      resampleAuditionBuffer(buffer, sourceRate,
                             rendererRate > 0.0 ? rendererRate : sourceRate));
  if (preview->getNumSamples() <= 0 || preview->getNumChannels() <= 0)
    return;
  std::atomic_store(&previewState.auditionBuffer, std::move(preview));
  // startPreviewRange() has already selected a region and caused the host's
  // normal preview signal flow to run. Keep that selection intact while the
  // editor renderer substitutes this temporary resampled audition buffer.
  // Do not release the selected renderer for each drag update: another ARA
  // renderer may claim it and leave this editor's output silent.
  if (!previewState.auditionActive.exchange(true))
    previewState.previewClaimedRenderer.store(nullptr);
}

void PitchNetDocumentController::stopPreview() {
  if (previewState.auditionActive.load())
    ARA_DIAG("auditionStop blocksWritten=" +
             juce::String(previewState.auditionBlocksWritten.load()) +
             " skippedNotOwner=" +
             juce::String(previewState.auditionBlocksSkippedNotOwner.load()) +
             " region=" + ARA_DIAG_PTR(previewState.previewedRegion.load()) +
             " owner=" + ARA_DIAG_PTR(previewState.previewOwnerRenderer.load()) +
             " claimed=" + ARA_DIAG_PTR(previewState.previewClaimedRenderer.load()) +
             " editorRenderers=" +
             juce::String((int)getDocumentController()
                              ->getEditorRenderers<PitchNetEditorRenderer>()
                              .size()));
  previewState.auditionBlocksWritten.store(0);
  previewState.auditionBlocksSkippedNotOwner.store(0);
  previewState.auditionActive.store(false);
  std::atomic_store(&previewState.auditionBuffer,
                    std::shared_ptr<juce::AudioBuffer<float>>{});
  previewState.previewStartTime.store(0.0);
  previewState.previewEndTime.store(0.0);
  previewState.previewedRegion.store(nullptr);
  previewState.previewClaimedRenderer.store(nullptr);
  previewState.previewOwnerRenderer.store(nullptr);
}

// V4 (D-404): the playback renderers publish their host-sync state; the
// message thread (editor 60 Hz timer) delivers it here. The audio thread never
// posts a message nor dereferences the view.
void PitchNetDocumentController::drainRendererUiNotices(IMainView *view) {
  if (view == nullptr)
    return;
  for (auto *renderer :
       getDocumentController()->getPlaybackRenderers<PitchNetPlaybackRenderer>())
    if (renderer != nullptr)
      renderer->drainHostUi(view);
}

#endif // JucePlugin_Enable_ARA

