// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

// 0.6.3: several processor instances can reference the same ARA modification
// (for example the two halves of a split take item, or take FX clones). The
// modification owns the authoritative edit archive; these helpers keep each
// processor's cached Project tied to that archive revision.

#include "../PluginProcessor.h"
#include "../../App/Interfaces/IMainView.h"
#include "../../Models/Project.h"
#include "../PitchNetAudioModification.h"
#include "../ARADocumentController.h"

#if JucePlugin_Enable_ARA

std::uint64_t PitchNetAudioProcessor::publishAraRegionArchive(
    PitchNetAudioModification *modification, const juce::String &regionKey,
    const void *data, size_t sizeInBytes) {
  if (modification == nullptr)
    return 0;
  if (data == nullptr || sizeInBytes == 0)
    return modification->getProjectArchiveRevision();

  const auto sharedRevision = modification->getProjectArchiveRevision();
  const auto it = araRegions.find(regionKey);
  const auto localRevision =
      it != araRegions.end() ? it->second.sharedArchiveRevision : 0;
  // A processor whose cache was based on an older archive revision must not
  // overwrite an edit published by another instance. It has to sync first.
  if (localRevision != 0 && sharedRevision != 0 &&
      localRevision != sharedRevision)
    return sharedRevision;

  const auto revision = modification->setProjectArchive(data, sizeInBytes);
  if (regionKey.isNotEmpty()) {
    auto &state = araRegions[regionKey];
    state.modification = modification;
    state.sharedArchiveRevision = revision;
  }
  return revision;
}

bool PitchNetAudioProcessor::syncAraRegionWithSharedArchive(
    const juce::String &regionKey, PitchNetAudioModification *modification) {
  if (regionKey.isEmpty() || modification == nullptr)
    return false;

  auto &state = araRegions[regionKey];
  state.modification = modification;
  const auto sharedRevision = modification->getProjectArchiveRevision();
  if (sharedRevision == 0 || state.sharedArchiveRevision == sharedRevision)
    return false;

  juce::MemoryBlock archive;
  std::uint64_t archiveRevision = 0;
  if (!modification->copyProjectArchive(archive, &archiveRevision) ||
      archive.getSize() == 0)
    return false;
  if (archiveRevision == state.sharedArchiveRevision)
    return false;

  restoreAraRegionProject(regionKey, archive.getData(), archive.getSize(),
                          archiveRevision);
  return true;
}

bool PitchNetAudioProcessor::flushActiveAraRegionToSharedArchive(
    const juce::String &regionKey, PitchNetAudioModification *modification) {
  if (regionKey.isEmpty() || modification == nullptr || !canvasShowsActiveAraRegion ||
      regionKey != activeRegionKey || activeModification != modification ||
      mainComponent == nullptr || mainComponent->getProject() == nullptr)
    return false;

  const auto sharedRevision = modification->getProjectArchiveRevision();
  const auto it = araRegions.find(regionKey);
  const auto localRevision =
      it != araRegions.end() ? it->second.sharedArchiveRevision : 0;
  if (localRevision != 0 && sharedRevision != 0 &&
      localRevision != sharedRevision)
    return false; // another instance published a newer archive

  juce::MemoryBlock archive;
  if (!serializeAraRegionProject(regionKey, archive) || archive.getSize() == 0)
    return false;
  publishAraRegionArchive(modification, regionKey, archive.getData(),
                          archive.getSize());
  return true;
}

bool PitchNetAudioProcessor::activeAraProjectIsStaleForSharedArchive() const {
  if (!canvasShowsActiveAraRegion || activeModification == nullptr ||
      activeRegionKey.isEmpty())
    return false;
  const auto sharedRevision = activeModification->getProjectArchiveRevision();
  if (sharedRevision == 0)
    return false;
  const auto it = araRegions.find(activeRegionKey);
  const auto localRevision =
      it != araRegions.end() ? it->second.sharedArchiveRevision : 0;
  return localRevision != 0 && localRevision != sharedRevision;
}

#endif // JucePlugin_Enable_ARA
