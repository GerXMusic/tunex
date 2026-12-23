// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "../ARADocumentController.h"
#include "../../Models/Project.h"
#include "../PluginProcessor.h"
#include "../PitchNetAudioModification.h"
#include "../../App/Interfaces/IMainView.h"
#include "../../Utils/Core/AudioResampler.h"
#include "../../Utils/Core/Constants.h"
#include "../../Utils/Diagnostics/AraDiagnostics.h"
#include "../AraSourceIdentity.h"

#include <algorithm>
#include <cmath>
#include <limits>

#if JucePlugin_Enable_ARA

void PitchNetDocumentController::beginMidiGuideDocument() {
  if (midiGuideDocumentBegun)
    return;
  midiGuideDocumentBegun = true;
  // V9/D-411: the document's guides live in the project (the ARA archive).
  // The store reads no track-name sidecar any more, and a live folder written
  // before this moment belongs to whatever project the .lua last ran in, not
  // to this one.
  midiGuideStore.setDocumentTruthOnly(true);
  midiGuideStore.setDocumentOpenedAt(juce::Time::currentTimeMillis());
}

void PitchNetDocumentController::refreshMidiGuideDocumentKey() {
  beginMidiGuideDocument();
  if (!midiGuideFileBound) {
    midiGuideFileBound = true;
    midiGuideStore.setPersistence(&midiGuideFile);
  }

  // ARA exposes no host project path. The audio sources of the document are
  // the only stable per-project data it hands over, and the stable datum is
  // their NAME (the media the host restores with the project), not the
  // persistent ID: measured in R11, the IDs changed on every reopen and the
  // document key followed them, so the sidecar was written under a key that
  // never came back (D-365). Empty until the host creates the sources: nothing
  // is read or written then, and the key is retried on every source event.
  std::vector<juce::String> sourceIdentities;
  if (currentDocument != nullptr)
    sourceIdentities = araIdentity::documentSourceIdentities(*currentDocument);

  const auto key = sourceIdentities.empty()
                       ? juce::String()
                       : midiGuideDisk::projectKeyFromSources(sourceIdentities);
  if (key == midiGuideDocumentKey)
    return;
  midiGuideDocumentKey = key;
  midiGuideStore.setDocumentKey(key);
  // V3/D-374: a document fingerprint that arrives after the editor opened used
  // to load the sidecar into the store and leave the canvas showing the empty
  // publication from before the panel existed (measured as "opening the panel
  // loses the guide"): the view is told to republish. The view never writes to
  // the store, so this cannot feed back into setDocumentKey.
  if (mainComponent != nullptr)
    mainComponent->midiGuidesChanged();
}

bool PitchNetDocumentController::processExistingAudioSources(
    juce::ARADocument *document) {
  if (!document)
    return false;

  clearStaleRegionSequenceFilter(document);

  currentDocument = document;
  bool hasSource = false;
  currentPlaybackRegion = nullptr;
  currentPlaybackRegions.clear();
  for (auto *source : document->getAudioSources<juce::ARAAudioSource>()) {
    if (!source || source->getSampleCount() <= 0 ||
        source->getChannelCount() <= 0 || source->getSampleRate() <= 0.0)
      continue;

    if (!hasSource) {
      hasSource = true;
      currentAudioSource = source;
    }
    for (auto *modification : source->getAudioModifications()) {
      if (!modification || currentPlaybackRegion)
        continue;
      for (auto *region : modification->getPlaybackRegions()) {
        if (!shouldProcessPlaybackRegion(region))
          continue;
        currentPlaybackRegion = region;
        if (!currentRegionSequence)
          currentRegionSequence = region->getRegionSequence();
        break;
      }
    }
  }

  // A valid source alone is not enough to initialise a region-based editor.
  // Some hosts (notably Studio One Event FX) expose the source before a usable
  // playback region is found and do not send an initial selection callback.
  refreshMidiGuideDocumentKey();
  return currentPlaybackRegion != nullptr;
}

bool PitchNetDocumentController::processPlaybackRegions(
    const std::vector<juce::ARAPlaybackRegion *> &playbackRegions,
    double projectSampleRate) {
  ensureHeadlessPlaybackBinding();

  auto *firstRegion = playbackRegions.empty() ? nullptr : playbackRegions.front();
  if (!firstRegion || !firstRegion->getAudioModification())
    return false;

  currentPlaybackRegion = firstRegion;
  currentPlaybackRegions = playbackRegions;
  analysisTimelineSampleRate = projectSampleRate > 0.0 ? projectSampleRate
                                                       : 0.0;
  currentRegionSequence = firstRegion->getRegionSequence();
  currentAudioSource = firstRegion->getAudioModification()->getAudioSource();
  currentDocument = currentAudioSource ? currentAudioSource->getDocument()
                                       : nullptr;
  if (!currentDocument)
    return false;

  // R7 (D-360): the sources are known by now; the store can read its sidecar.
  refreshMidiGuideDocumentKey();
  return true;
}

void PitchNetDocumentController::requestRegionCanvasAnalysis(
    juce::ARAPlaybackRegion *region) {
  if (hostEditing)
    return;
  auto *processor = getRegionCanvasProcessor();
  if (region == nullptr || processor == nullptr)
    return;

  auto *modification = region->getAudioModification();
  auto *source = modification ? modification->getAudioSource() : nullptr;
  if (source == nullptr || !source->isSampleAccessEnabled() ||
      source->getSampleRate() <= 0.0)
    return; // Samples not ready yet; the sample-access handler will retry.

  const auto liveKey = pitchnetRegionKey(*region);
  if (auto *pitchModification =
          dynamic_cast<PitchNetAudioModification *>(modification))
    processor->syncAraRegionWithSharedArchive(liveKey, pitchModification);
  ARA_DIAG("canvasRequest key=" + liveKey + " hasProject=" +
           juce::String(processor->hasAraRegionProject(liveKey) ? 1 : 0) +
           " needsHydration=" +
           juce::String(processor->araRegionProjectNeedsSourceHydration(liveKey)
                            ? 1 : 0));
  if (processor->hasAraRegionProject(liveKey) &&
      !processor->araRegionProjectNeedsSourceHydration(liveKey)) {
    processor->showAraRegionProjectIfActive(liveKey);
    return;
  }
  if (!processor->hasAraRegionProject(liveKey)) {
    auto *pitchModification =
        region->getAudioModification<PitchNetAudioModification>();
    if (pitchModification != nullptr) {
      juce::MemoryBlock archive;
      std::uint64_t archiveRevision = 0;
      if (pitchModification->copyProjectArchive(archive, &archiveRevision)) {
        processor->restoreAraRegionProject(liveKey, archive.getData(),
                                           archive.getSize(), archiveRevision);
        if (!processor->araRegionProjectNeedsSourceHydration(liveKey) &&
            processor->showAraRegionProjectIfActive(liveKey))
          return;
      }
    }
  }

  // Analyse the whole audio modification rather than one region's slice. The
  // edits belong to the modification and every region referencing it is a
  // window onto the same material, so the project is stored in MODIFICATION
  // time with no leading timeline padding. Timeline placement is applied when
  // rendering and when drawing, not baked into the analysis.
  //
  // Hydration does not need the canvas worker, so it must not be refused while
  // a superseded analysis is still winding down. On project load the editor
  // asks for analysis before the host delivers the ARA archive; the restore
  // then installs the archived project and bumps the generation, which makes
  // that analysis inert, but its worker stays busy for a while. Refusing the
  // hydration request here left the restored project as an empty shell forever,
  // because nothing retried once the worker finished.
  const bool needsHydration = processor->hasAraRegionProject(liveKey);
  if (!needsHydration && processor->isAraCanvasWorkerRunning())
    return;

  const double sourceSampleRate = source->getSampleRate();
  const auto sourceSampleCount = source->getSampleCount();
  if (sourceSampleCount <= 0 ||
      sourceSampleCount > std::numeric_limits<int>::max())
    return;

  const int numSamples = static_cast<int>(sourceSampleCount);
  juce::AudioBuffer<float> buffer(1, numSamples);
  buffer.clear();

  juce::ARAAudioSourceReader reader(source);
  if (!reader.read(&buffer, 0, numSamples, 0, true, false))
    return;

  // ARA region archives retain edit data, but not project waveforms or mel.
  // Reattach the source and rebuild mel/rendered audio now, without running
  // pitch detection or note segmentation again.
  if (processor->hasAraRegionProject(liveKey) &&
      processor->hydrateAraRegionProject(liveKey, buffer,
                                         sourceSampleRate)) {
    processor->showAraRegionProjectIfActive(liveKey);
    return;
  }

  // Hydration failed or was not possible: only a fresh analysis remains, and it
  // cannot share the worker with the one already running.
  if (processor->isAraCanvasWorkerRunning())
    return;

  auto *pitchModification =
      region->getAudioModification<PitchNetAudioModification>();
  ARA_DIAG("canvasFallThroughToAnalyse key=" + liveKey + " hasProject=" +
           juce::String(processor->hasAraRegionProject(liveKey) ? 1 : 0) +
           " needsHydration=" +
           juce::String(processor->araRegionProjectNeedsSourceHydration(liveKey)
                            ? 1 : 0) +
           " sourceSamples=" + juce::String(numSamples));
  processor->analyzeAraRegionForCanvas(liveKey, pitchModification,
                                       /*startSampleInModification*/ 0,
                                       /*timelineOffsetSeconds*/ 0.0, buffer,
                                       sourceSampleRate);
}

#endif // JucePlugin_Enable_ARA

