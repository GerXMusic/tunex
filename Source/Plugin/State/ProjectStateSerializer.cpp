// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "../PluginProcessor.h"
#include "../../Models/Project.h"
#include "../../Models/ProjectSerializer.h"
#include "../../App/Interfaces/IMainView.h"

#include <cstring>
#include <limits>

namespace {
constexpr std::uint32_t kPluginStateMagic = 0x504E5053u; // PNPS
constexpr int kPluginStateBinaryVersion = 1;

bool writeStateString(juce::OutputStream &out, const juce::String &text) {
  const auto bytes = text.getNumBytesAsUTF8();
  return out.writeInt64(static_cast<juce::int64>(bytes)) &&
         out.write(text.toRawUTF8(), bytes);
}

juce::String readStateString(juce::InputStream &in) {
  const auto bytes = in.readInt64();
  if (bytes < 0 || bytes > std::numeric_limits<int>::max())
    return {};

  juce::MemoryBlock data(static_cast<size_t>(bytes));
  if (bytes > 0 && in.read(data.getData(), static_cast<int>(bytes)) != bytes)
    return {};

  return juce::String(
      juce::CharPointer_UTF8(static_cast<const char *>(data.getData())),
      static_cast<size_t>(bytes));
}
} // namespace


const Project *PitchNetAudioProcessor::projectForPersistentState() const {
  if (mainComponent) {
    if (auto *project = mainComponent->getProject())
      return project;
  }

  if (araAnalysisProjectSnapshot)
    return araAnalysisProjectSnapshot.get();

  if (araAnalysisController && araAnalysisController->getProject())
    return araAnalysisController->getProject();

  return nullptr;
}

bool PitchNetAudioProcessor::serializePersistentProjectState(
    juce::MemoryBlock &destData, bool hostBackedARA) const {
  destData.setSize(0);
  juce::MemoryOutputStream out(destData, false);
  return serializePersistentProjectState(out, hostBackedARA);
}

bool PitchNetAudioProcessor::serializePersistentProjectState(
    juce::OutputStream &out, bool hostBackedARA) const {
  const auto archiveMode =
      hostBackedARA
          ? ProjectSerializer::BinaryArchiveMode::hostBackedARA
          : ProjectSerializer::BinaryArchiveMode::selfContained;

  if (const auto *project = projectForPersistentState())
    return ProjectSerializer::toBinaryArchive(*project, out, archiveMode);

  // Deliberately outside projectForPersistentState(): there is no Project here
  // to fingerprint, so computePersistentStateKey() returns its "nothing
  // cacheable" sentinel and this path is written fresh every time.
  if (pendingStateJson.isNotEmpty()) {
    Project pendingProject;
    if (ProjectSerializer::fromJson(
            pendingProject, juce::JSON::parse(pendingStateJson)))
      return ProjectSerializer::toBinaryArchive(pendingProject, out,
                                                archiveMode);

    return out.write(pendingStateJson.toRawUTF8(),
                     pendingStateJson.getNumBytesAsUTF8());
  }

  return false;
}

std::uint64_t PitchNetAudioProcessor::computePersistentStateKey(
    const juce::String &parametersXml, bool hostBackedARA) const {
  const Project *project = projectForPersistentState();
  if (project == nullptr)
    return 0;

  std::uint64_t hash = 0xcbf29ce484222325ull;

  const auto hashBytes = [&hash](const void *data, size_t bytes) {
    const auto *cursor = static_cast<const unsigned char *>(data);
    size_t i = 0;
    for (; i + sizeof(std::uint64_t) <= bytes; i += sizeof(std::uint64_t)) {
      std::uint64_t word = 0;
      std::memcpy(&word, cursor + i, sizeof(word));
      hash = (hash ^ word) * 0x100000001b3ull;
    }
    for (; i < bytes; ++i)
      hash = (hash ^ cursor[i]) * 0x100000001b3ull;
  };
  const auto hashValue = [&hash](std::uint64_t value) {
    hash = (hash ^ value) * 0x100000001b3ull;
  };
  const auto hashFloats = [&hashValue,
                           &hashBytes](const std::vector<float> &values) {
    hashValue(values.size());
    if (!values.empty())
      hashBytes(values.data(), values.size() * sizeof(float));
  };
  const auto hashBools = [&hashValue](const std::vector<bool> &values) {
    hashValue(values.size());
    for (bool value : values)
      hashValue(value ? 1u : 0u);
  };

  hashValue(project->uiWidth);
  hashValue(project->uiHeight);
  hashValue(project->thumbnailVisible ? 1u : 0u);
  hashValue(hostBackedARA ? 1u : 0u);
  hashBytes(parametersXml.toRawUTF8(), parametersXml.getNumBytesAsUTF8());

  // Everything the archive's metadata carries - global parameters, note
  // positions, gains, macros, and the modification-time region span - in
  // exactly the shape toBinaryArchive() writes it, so this cannot drift as
  // fields are added.
  const auto metadataJson = juce::JSON::toString(
      ProjectSerializer::toJson(*project, false, false), false);
  hashBytes(metadataJson.toRawUTF8(), metadataJson.getNumBytesAsUTF8());

  // The pitch curves are hashed in full: they are ~1MB for a long take and
  // every edit moves one of them. The waveform buffers are deliberately
  // fingerprinted by shape only. They are tens of MB, originalWaveform never
  // changes after capture, and the rendered waveform cannot change without a
  // resynthesis that moved the curves or metadata hashed above.
  const auto &audioData = project->getAudioData();
  hashValue(static_cast<std::uint64_t>(audioData.sampleRate));
  hashBytes(&audioData.timelineOffsetSeconds,
            sizeof(audioData.timelineOffsetSeconds));
  for (const auto *buffer : {&audioData.waveform, &audioData.originalWaveform}) {
    hashValue(static_cast<std::uint64_t>(buffer->getNumChannels()));
    hashValue(static_cast<std::uint64_t>(buffer->getNumSamples()));
  }

  // A self-contained archive writes every sample of BOTH buffers, so the key
  // has to represent their contents, not just their shape. Shape alone is not
  // enough: an asynchronous resynthesis can land after the edit that triggered
  // it, leaving curves and metadata identical across two saves while the
  // rendered samples differ - the second save would then be handed the first
  // one's blob and persist pre-render audio. Host-backed archives omit both
  // buffers, so they are not scanned there.
  //
  // This is a full memory scan, deliberately. It is still cheaper than the
  // re-archive it avoids, and the alternative - a revision counter bumped at
  // every waveform mutation - would be a correctness invariant that has to be
  // found and maintained at every future write site.
  if (!hostBackedARA) {
    for (const auto *buffer :
         {&audioData.waveform, &audioData.originalWaveform})
      for (int channel = 0; channel < buffer->getNumChannels(); ++channel)
        hashBytes(buffer->getReadPointer(channel),
                  static_cast<size_t>(buffer->getNumSamples()) * sizeof(float));
  }

  hashFloats(audioData.f0);
  hashFloats(audioData.rawF0);
  hashFloats(audioData.cleanedF0);
  hashFloats(audioData.denseF0);
  hashFloats(audioData.baseF0);
  hashFloats(audioData.basePitch);
  hashFloats(audioData.deltaPitch);
  hashBools(audioData.voicedMask);
  hashBools(audioData.vadMask);

  // toBinaryArchive() writes the segment chunks as their own binary section,
  // outside the metadata JSON hashed above, so they need hashing explicitly -
  // otherwise a re-segmentation could be served from the cache as unchanged.
  hashValue(audioData.segmentDebugChunks.size());
  for (const auto &chunk : audioData.segmentDebugChunks) {
    hashValue(static_cast<std::uint64_t>(chunk.chunkIndex));
    hashValue(static_cast<std::uint64_t>(chunk.startFrame));
    hashValue(static_cast<std::uint64_t>(chunk.endFrame));
    hashValue(static_cast<std::uint64_t>(chunk.shortRestThreshold));
    hashValue(chunk.events.size());
    for (const auto &event : chunk.events) {
      hashValue(static_cast<std::uint64_t>(event.startFrame));
      hashValue(static_cast<std::uint64_t>(event.endFrame));
      hashValue(static_cast<std::uint64_t>(event.attachedStartFrame));
      hashBytes(&event.midiNote, sizeof(event.midiNote));
      hashValue(event.isRest ? 1u : 0u);
      hashBytes(&event.durationSeconds, sizeof(event.durationSeconds));
      hashValue(static_cast<std::uint64_t>(event.durationFrames));
    }
  }

  for (const auto &note : project->getNotes()) {
    hashFloats(note.getOriginalDeltaPitch());
    hashFloats(note.getDeltaPitch());
    hashFloats(note.getBakedDeltaPitch());
    hashFloats(note.getF0Values());
  }

  // 0 is the "nothing to cache" sentinel.
  return hash == 0 ? 1 : hash;
}

const juce::String &PitchNetAudioProcessor::getAraAnalysisProjectJson() const {
  if (!araAnalysisProjectJsonValid) {
    araAnalysisProjectJson =
        araAnalysisProjectSnapshot
            ? juce::JSON::toString(
                  ProjectSerializer::toJson(*araAnalysisProjectSnapshot), false)
            : juce::String();
    araAnalysisProjectJsonValid = true;
  }
  return araAnalysisProjectJson;
}

void PitchNetAudioProcessor::invalidateAraAnalysisProjectJson() {
  araAnalysisProjectJson.clear();
  araAnalysisProjectJsonValid = false;
}

void PitchNetAudioProcessor::setAraAnalysisProjectJson(juce::String json) {
  araAnalysisProjectJson = std::move(json);
  araAnalysisProjectJsonValid = true;
}

bool PitchNetAudioProcessor::restoreProjectJsonToProcessorState(
    const juce::String &projectJson) {
  if (projectJson.isEmpty())
    return false;

  auto parsed = juce::JSON::parse(projectJson);
  if (!parsed.isObject())
    return false;

  auto restoredProject = std::make_unique<Project>();
  if (!ProjectSerializer::fromJson(*restoredProject, parsed))
    return false;
  adoptMacroParameters(*restoredProject);
  applyDocumentSynthesisEngine(*restoredProject);

  araAnalysisTimelineOffsetSeconds =
      restoredProject->getAudioData().timelineOffsetSeconds;
  // The JSON this project was restored from, so
  // there is no need to rebuild it from the
  // snapshot on the next read.
  setAraAnalysisProjectJson(projectJson);
  araAnalysisProjectSnapshot = std::make_unique<Project>(*restoredProject);
  araAnalysisLoading = false;
  araAnalysisReady =
      restoredProject->getAudioData().waveform.getNumSamples() > 0 &&
      !restoredProject->getAudioData().f0.empty();

  if (!araAnalysisController)
    araAnalysisController = makeRenderController();
  araAnalysisController->setProject(std::move(restoredProject));
  if (araAnalysisProjectSnapshot)
    publishPersistentProjectSnapshot(*araAnalysisProjectSnapshot);
  return true;
}

bool PitchNetAudioProcessor::restorePersistentProjectState(
    const void *data, size_t sizeInBytes) {
  if (!data || sizeInBytes == 0)
    return false;

  auto restoredProject = std::make_unique<Project>();
  if (ProjectSerializer::fromBinaryArchive(*restoredProject, data,
                                            sizeInBytes)) {
    adoptMacroParameters(*restoredProject);
    applyDocumentSynthesisEngine(*restoredProject);
    pendingStateJson.clear();
    araAnalysisTimelineOffsetSeconds =
        restoredProject->getAudioData().timelineOffsetSeconds;
    invalidateAraAnalysisProjectJson();
    araAnalysisProjectSnapshot = std::make_unique<Project>(*restoredProject);
    araAnalysisLoading = false;
    araAnalysisReady =
        restoredProject->getAudioData().waveform.getNumSamples() > 0 &&
        !restoredProject->getAudioData().f0.empty();
    cachedPitchOffset = restoredProject->getGlobalPitchOffset();
    cachedFormantShift = restoredProject->getFormantShift();

    if (!araAnalysisController)
      araAnalysisController = makeRenderController();
    araAnalysisController->setProject(
        std::make_unique<Project>(*restoredProject));
    publishPersistentProjectSnapshot(*restoredProject);

    if (mainComponent) {
      mainComponent->restoreProjectSnapshot(*restoredProject);
      mainComponent->bindRealtimeProcessor(realtimeProcessor);
    } else {
      // Loaded with the UI closed: bind the realtime processor to the restored
      // snapshot so ARA playback works without ever opening the editor. The
      // document-controller pointer is established in didBindToARA().
      bindRealtimeProcessorHeadless();
    }
#if JucePlugin_Enable_ARA
    if (!isPlaybackRenderer())
#endif
      realtimeProcessor.waitForPendingUpdate();
    return true;
  }

  juce::String projectJson(
      juce::CharPointer_UTF8(static_cast<const char *>(data)), sizeInBytes);
  if (!restoreProjectJsonToProcessorState(projectJson))
    return false;

  pendingStateJson = projectJson;

  if (mainComponent && mainComponent->restoreProjectJson(projectJson)) {
    pendingStateJson.clear();
    if (auto *project = mainComponent->getProject()) {
      cachedPitchOffset = project->getGlobalPitchOffset();
      cachedFormantShift = project->getFormantShift();
      araAnalysisProjectSnapshot = std::make_unique<Project>(*project);
      invalidateAraAnalysisProjectJson();
      publishPersistentProjectSnapshot(*project);
    }
    mainComponent->bindRealtimeProcessor(realtimeProcessor);
  } else if (araAnalysisProjectSnapshot) {
    // JSON state can also be restored before an editor is ever opened.
    bindRealtimeProcessorHeadless();
  }

#if JucePlugin_Enable_ARA
  if (!isPlaybackRenderer())
#endif
    realtimeProcessor.waitForPendingUpdate();

  return true;
}

// ============================================================================
// State Save / Load (versioned envelope)
// ============================================================================

void PitchNetAudioProcessor::getStateInformation(
    juce::MemoryBlock &destData) {
  destData.setSize(0);
  juce::MemoryOutputStream out(destData, false);

  auto apvtsState = apvts.copyState();
  auto apvtsXml = apvtsState.createXml();
  const juce::String parametersXml = apvtsXml ? apvtsXml->toString()
                                              : juce::String();

  bool hostBackedARA = false;
#if JucePlugin_Enable_ARA
  // When this processor is attached to an ARA document, the host already owns
  // the immutable source and the ARA object stream persists ProcessedRegionData
  // for edited playback. Keep ordinary/non-ARA plugin state self-contained.
  hostBackedARA = araDocumentController != nullptr;
#endif

  // Hosts ask for plug-in state far more often than the project changes: every
  // project save, every track duplicate, editor close and offline bounce.
  // Re-archiving a multi-minute take each time is what makes saving stall, so
  // hand back the previous blob when nothing moved. The key is a content
  // fingerprint rather than Project::isModified(), which not every edit path
  // sets - a missed invalidation here would silently persist stale audio.
  const auto stateKey = computePersistentStateKey(parametersXml, hostBackedARA);
  if (stateKey != 0 && stateKey == cachedPluginStateKey &&
      cachedPluginStateBlock.getSize() > 0) {
    destData = cachedPluginStateBlock;
    return;
  }

  // Write the archive straight into the host's block and back-patch its length
  // rather than staging it in a second MemoryBlock first, which doubled both
  // the peak footprint and the copying.
  out.writeInt(static_cast<int>(kPluginStateMagic));
  out.writeInt(kPluginStateBinaryVersion);
  writeStateString(out, parametersXml);

  const auto lengthFieldPosition = out.getPosition();
  out.writeInt64(0);
  const auto archiveStart = out.getPosition();
  serializePersistentProjectState(out, hostBackedARA);
  const auto archiveEnd = out.getPosition();

  out.setPosition(lengthFieldPosition);
  out.writeInt64(archiveEnd - archiveStart);
  out.setPosition(archiveEnd);
  out.flush();

  cachedPluginStateKey = stateKey;
  cachedPluginStateBlock = destData;
}

void PitchNetAudioProcessor::setStateInformation(const void *data,
                                                   int sizeInBytes) {
  if (!data || sizeInBytes <= 0)
    return;

  const auto clearUndoHistories = [this]() {
    // Incoming state replaces whatever this processor held, so the blob
    // cached for the previous project must not outlive it - a later save
    // could otherwise hand the host the state we just replaced.
    cachedPluginStateKey = 0;
    cachedPluginStateBlock.reset();

    undoManager->clear();
    for (auto &[regionKey, regionState] : araRegions) {
      juce::ignoreUnused(regionKey);
      // N10 (D-350): every Project is about to go; the publications that point
      // into them must go first.
      if (mainComponent != nullptr && regionState.project)
        mainComponent->releaseBorrowedProject(regionState.project.get());
      if (regionState.undoManager)
        regionState.undoManager->clear();
    }
    araRegions.clear();
#if JucePlugin_Enable_ARA
    activeRegionKey.clear();
  activeRegionSelector.clear();
    activeModification = nullptr;
    canvasShowsActiveAraRegion = false;
#endif
    if (mainComponent)
      mainComponent->bindUndoManager(undoManager.get());
  };

  {
    juce::MemoryInputStream in(data, static_cast<size_t>(sizeInBytes), false);
    if (static_cast<std::uint32_t>(in.readInt()) == kPluginStateMagic) {
      if (in.readInt() != kPluginStateBinaryVersion)
        return;

      clearUndoHistories();

      auto parametersXml = readStateString(in);
      if (parametersXml.isNotEmpty()) {
        auto xml = juce::parseXML(parametersXml);
        if (xml) {
          auto tree = juce::ValueTree::fromXml(*xml);
          if (tree.isValid())
            apvts.replaceState(tree);
        }
      }

      const auto projectBytes = in.readInt64();
      if (projectBytes > 0 &&
          projectBytes <= std::numeric_limits<int>::max()) {
        juce::MemoryBlock projectArchive(static_cast<size_t>(projectBytes));
        if (in.read(projectArchive.getData(), static_cast<int>(projectBytes)) ==
            projectBytes)
          restorePersistentProjectState(projectArchive.getData(),
                                        projectArchive.getSize());
      }
      return;
    }
  }

  juce::String rawString(
      juce::CharPointer_UTF8(static_cast<const char *>(data)),
      static_cast<size_t>(sizeInBytes));

  auto parsed = juce::JSON::parse(rawString);
  if (!parsed.isObject())
    return;

  clearUndoHistories();

  // Check if this is a versioned envelope or legacy project JSON
  if (parsed.hasProperty("pluginStateVersion")) {
    // New versioned format
    // Restore APVTS parameters
    auto parametersXml = parsed.getProperty("parametersXml", "").toString();
    if (parametersXml.isNotEmpty()) {
      auto xml = juce::parseXML(parametersXml);
      if (xml) {
        auto tree = juce::ValueTree::fromXml(*xml);
        if (tree.isValid())
          apvts.replaceState(tree);
      }
    }

    // Restore project state
    auto projectState = parsed.getProperty("projectState", {});
    if (projectState.isObject()) {
      auto projectJson = juce::JSON::toString(projectState, false);
      if (restorePersistentProjectState(projectJson.toRawUTF8(),
                                        projectJson.getNumBytesAsUTF8())) {
        // Sync project values to cached state
        if (auto *project =
                mainComponent ? mainComponent->getProject()
                              : araAnalysisController->getProject()) {
          cachedPitchOffset = project->getGlobalPitchOffset();
          cachedFormantShift = project->getFormantShift();
        }
        return;
      }
    }
  } else {
    // Legacy format: raw project JSON (backward compatibility)
    if (restorePersistentProjectState(rawString.toRawUTF8(),
                                      rawString.getNumBytesAsUTF8())) {
      // Sync legacy project values to APVTS
      if (auto *project =
              mainComponent ? mainComponent->getProject()
                            : araAnalysisController->getProject()) {
        apvts.getParameter(PARAM_PITCH_OFFSET)
            ->setValueNotifyingHost(apvts.getParameter(PARAM_PITCH_OFFSET)
                                       ->convertTo0to1(
                                           project->getGlobalPitchOffset()));
        apvts.getParameter(PARAM_FORMANT_SHIFT)
            ->setValueNotifyingHost(apvts.getParameter(PARAM_FORMANT_SHIFT)
                                       ->convertTo0to1(
                                           project->getFormantShift()));
        cachedPitchOffset = project->getGlobalPitchOffset();
        cachedFormantShift = project->getFormantShift();
      }
      return;
    }
  }
}
