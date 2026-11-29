#include "PluginProcessor.h"
#include "AraEnginePolicy.h"
#include "../Utils/Core/AudioResampler.h"
#include "../Audio/EditorController.h"
#include "../Undo/PitchUndoManager.h"
#include "../Models/ProjectSerializer.h"
#include "../App/Interfaces/IMainView.h"
#include "../Utils/Settings/SettingsManager.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/Core/Constants.h"
#include "../Audio/DSP/MelSpectrogram.h"
#include "../Utils/Core/OnnxRuntime.h"
#include "../Utils/Core/OnnxRuntimeLoader.h"
#include "ARADocumentController.h"
#include "../Utils/Diagnostics/AraDiagnostics.h"
#include "PitchNetAudioModification.h"
#include "PluginEditor.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>


namespace {
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
// D-138: identity of each plugin instance in this process, so a write to the
// static bypass flag can be attributed to the instance that made it.
std::atomic<int> diagProcessorInstanceCounter{0};
#endif

// Some AAX hosts deactivate an effect as soon as a rendered block contains an
// invalid or out-of-range sample. Keep this as the final ARA handoff so it
// covers both normal preview and temporary drag-audition output.
void sanitiseARAOutput(juce::AudioBuffer<float> &buffer) noexcept {
  for (int channel = 0; channel < buffer.getNumChannels(); ++channel) {
    auto *samples = buffer.getWritePointer(channel);
    for (int sample = 0; sample < buffer.getNumSamples(); ++sample) {
      const float value = samples[sample];
      samples[sample] = std::isfinite(value)
                            ? juce::jlimit(-1.0f, 1.0f, value)
                            : 0.0f;
    }
  }
}

} // namespace


// ============================================================================
// Parameter Layout
// ============================================================================

juce::AudioProcessorValueTreeState::ParameterLayout
PitchNetAudioProcessor::createParameterLayout() {
  std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

  // Output Gain — post-processing volume in dB
  params.push_back(std::make_unique<juce::AudioParameterFloat>(
      juce::ParameterID{PARAM_OUTPUT_GAIN, 1}, "Output Gain",
      juce::NormalisableRange<float>(-24.0f, 12.0f, 0.1f), 0.0f));

  // Dry/Wet — blend between original and processed (0-100%)
  params.push_back(std::make_unique<juce::AudioParameterFloat>(
      juce::ParameterID{PARAM_DRY_WET, 1}, "Dry/Wet",
      juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f));

  // Global Pitch Offset — semitone shift applied to entire project
  params.push_back(std::make_unique<juce::AudioParameterFloat>(
      juce::ParameterID{PARAM_PITCH_OFFSET, 1}, "Pitch Offset",
      juce::NormalisableRange<float>(-24.0f, 24.0f, 0.01f), 0.0f));

  // Formant Shift — formant preservation shift in semitones
  params.push_back(std::make_unique<juce::AudioParameterFloat>(
      juce::ParameterID{PARAM_FORMANT_SHIFT, 1}, "Formant Shift",
      juce::NormalisableRange<float>(-12.0f, 12.0f, 0.01f), 0.0f));

  return {params.begin(), params.end()};
}

// ============================================================================
// Constructor / Destructor
// ============================================================================

PitchNetAudioProcessor::PitchNetAudioProcessor()
#ifndef JucePlugin_PreferredChannelConfigurations
    : AudioProcessor(
          BusesProperties()
              .withInput("Input", juce::AudioChannelSet::stereo(), true)
              .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
#else
    :
#endif
      apvts(*this, nullptr, "PitchNetParameters", createParameterLayout()) {
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  // D-138: identity of this plugin instance, so a write to the static bypass
  // flag can be attributed to the instance that made it.
  diagInstanceId = ++diagProcessorInstanceCounter;
  // D-141: registry of live instances (key = id, never a controller pointer).
  araRegisterProcessor(diagInstanceId, this);
  ARA_DIAG("D141 instance created: " + juce::String(diagInstanceId));
#endif
  // The standalone app does this at startup; a plug-in instance has no such
  // entry point, so the saved (or system) language is applied here instead.
  Localization::loadFromSettings();

  // Loads the bundled ONNX Runtime once. If it cannot be loaded (on Windows
  // usually a missing Visual C++ Redistributable), the reason is logged,
  // analysis stays off and the editor tells the user; nothing may crash.
  OnnxRuntime::initialise();

  // Cache raw parameter pointers for lock-free audio-thread access
  outputGainParamValue = apvts.getRawParameterValue(PARAM_OUTPUT_GAIN);
  dryWetParamValue = apvts.getRawParameterValue(PARAM_DRY_WET);
  pitchOffsetParamValue = apvts.getRawParameterValue(PARAM_PITCH_OFFSET);
  formantShiftParamValue = apvts.getRawParameterValue(PARAM_FORMANT_SHIFT);
  {
    // Same file the editor reads, so a render that runs before the editor is
    // opened (restoring a saved project) uses the engine the editor will show.
    SettingsManager savedSettings;
    renderEngine->value.store(savedSettings.getSynthesisEngineType());
  }
  araAnalysisController = makeRenderController();
  undoManager = std::make_unique<PitchUndoManager>(100);
}

// Destructor is defined at the bottom of this file, after ARADocumentController.h
// is included, so the ARA build can detach the document-controller binding.

// ============================================================================
// AudioProcessor Info
// ============================================================================

const juce::String PitchNetAudioProcessor::getName() const {
  return JucePlugin_Name;
}

bool PitchNetAudioProcessor::acceptsMidi() const {
#if JucePlugin_WantsMidiInput
  return true;
#else
  return false;
#endif
}

bool PitchNetAudioProcessor::producesMidi() const {
#if JucePlugin_ProducesMidiOutput
  return true;
#else
  return false;
#endif
}

bool PitchNetAudioProcessor::isMidiEffect() const {
#if JucePlugin_IsMidiEffect
  return true;
#else
  return false;
#endif
}

#if JucePlugin_Enable_ARA
juce::AudioProcessorARAExtension *
PitchNetAudioProcessor::getARAClientExtensions() {
  return this;
}
#endif

// ============================================================================
// Prepare / Release
// ============================================================================

void PitchNetAudioProcessor::prepareToPlay(double sampleRate,
                                            int samplesPerBlock) {
  hostSampleRate = sampleRate;
  realtimeProcessor.prepareToPlay(sampleRate, samplesPerBlock,
                                  getMainBusNumOutputChannels());

  // V4 (D-404): block-sized scratch for the non-ARA render path, allocated here
  // because the host has the audio stopped. processBlock() only writes into
  // them; growing them there is the rare exception (host changed the block size
  // without a new prepareToPlay()).
  {
    const int channels = std::max(1, getMainBusNumOutputChannels());
    const int samples = std::max(1, samplesPerBlock);
    nonAraDryScratch.prepare(channels, samples);
    if (pluginPreviewSilentInput.getNumChannels() < channels ||
        pluginPreviewSilentInput.getNumSamples() < samples) {
      pluginPreviewSilentInput.setSize(
          std::max(channels, pluginPreviewSilentInput.getNumChannels()),
          std::max(samples, pluginPreviewSilentInput.getNumSamples()));
      pluginPreviewSilentInput.clear();
    }
  }
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  // D-146: instance identity for the processed-audio lock owner tracker.
  araDiagLockInstance = diagInstanceId;
#endif
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  // D-142 route (c): "the FX registers itself here" attempt. Only diagnostics:
  // the last registration wins, and the render trace records which instance
  // that is and what bypass value it holds.
  araPrepareInstance.store(diagInstanceId, std::memory_order_relaxed);
  araPrepareParamMilli.store(-2, std::memory_order_relaxed);
#endif

  // Report zero latency — PitchNet uses pre-computed audio buffers,
  // so output at time T corresponds to input at time T (no analysis delay).
  setLatencySamples(0);

#if JucePlugin_Enable_ARA
  prepareToPlayForARA(sampleRate, samplesPerBlock,
                      getMainBusNumOutputChannels(), getProcessingPrecision());

  // Rebuild the headless playback buffer now that the host sample rate is known
  // and the ARA renderers exist. This makes UI-closed playback ready at the
  // correct rate (fixing the buzz that came from falling back to the raw ARA
  // source) regardless of whether state restore ran before or after this.
  if (isPlaybackRenderer())
    ensureHeadlessAraBinding();
#endif
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  // D-143: which role is this instance, which region sequences (tracks) it
  // sees, and their host refs (the track identity used by key (b)).
  {
    juce::String roles;
    if (isPlaybackRenderer())
      roles += "P";
    if (isEditorRenderer())
      roles += "E";
    juce::String sequences;
    auto collect = [this, &sequences](auto *renderer) {
      for (auto *region : renderer->getPlaybackRegions()) {
        if (region == nullptr)
          continue;
        auto *sequence = region->getRegionSequence();
        if (sequence == nullptr)
          continue;
        const char *name = sequence->getName();
        const auto ref = static_cast<juce::uint64>(
            reinterpret_cast<juce::pointer_sized_int>(sequence->getHostRef()));
        sequences << " [" << (name != nullptr ? name : "?") << " ref="
                  << juce::String::toHexString(static_cast<juce::int64>(ref))
                  << " h=" << juce::String::toHexString(araHashName(name)) << "]";
        // D-143: only the FX role registers as the identity source; the
        // playback renderer just reports its own track. Registering from the
        // renderer would map the track to the renderer instance, not the FX.
      }
    };
    if (auto *playback = getPlaybackRenderer<PitchNetPlaybackRenderer>())
      collect(playback);
    if (auto *editor = getEditorRenderer<PitchNetEditorRenderer>()) {
      // The editor renderer may have no playback regions but it does have the
      // document's region sequences (tracks) - that is the key the FX instance
      // can read for itself.
      for (auto *sequence : editor->getRegionSequences()) {
        if (sequence == nullptr)
          continue;
        const char *name = sequence->getName();
        const auto ref = static_cast<juce::uint64>(
            reinterpret_cast<juce::pointer_sized_int>(sequence->getHostRef()));
        sequences << " [" << (name != nullptr ? name : "?") << " ref="
                  << juce::String::toHexString(static_cast<juce::int64>(ref))
                  << " h=" << juce::String::toHexString(araHashName(name)) << "]";
        araRegisterTrackRef(ref, diagInstanceId, this);
      }
      // Also the document's sequences (what the FX instance can reach through
      // its editor renderer's document controller): informational only, they
      // are NOT registered - the document is shared and would map a track id
      // to the wrong instance (D-143).
      if (auto *dc = editor->getDocumentController()) {
        if (auto *doc = dc->getDocument()) {
          for (auto *sequence : doc->getRegionSequences()) {
            if (sequence == nullptr)
              continue;
            const char *name = sequence->getName();
            const auto ref = static_cast<juce::uint64>(
                reinterpret_cast<juce::pointer_sized_int>(sequence->getHostRef()));
            sequences << " {doc:" << (name != nullptr ? name : "?") << " ref="
                      << juce::String::toHexString(static_cast<juce::int64>(ref))
                      << "}";
          }
        }
      }
    }
    ARA_DIAG("D143 role: instance=" + juce::String(diagInstanceId) + " roles=" +
             roles + " bypass=-2 seqs=" + sequences);

  }
#endif

  // Non-ARA capture controller.
  //
  // prepare() resizes the capture buffer and returns the controller to Idle,
  // which silently disarms a capture the user has already asked for. Hosts
  // call prepareToPlay whenever they (re)activate the plug-in, and several do
  // so between arming and the first block of audio - Audacity activates on
  // play, so an armed capture never saw a single sample there. Arming is the
  // user's intent, not DSP state, so carry it across.
  const bool wasArmed = isCaptureArmed();
  captureController->prepare(sampleRate, getMainBusNumOutputChannels(),
                             MAX_CAPTURE_SECONDS);
  if (wasArmed)
    captureController->resetToWaiting();
  lastCaptureUiState = captureController->getState();
  triggerAsyncUpdate();

  // Preparing the processor is a lifecycle operation, so this is the safe
  // place to rebuild a UI-closed playback buffer for the current host rate.
  // Never defer this to processBlock(): setProject() copies/resamples the
  // complete project waveform and takes a lock.
#if JucePlugin_Enable_ARA
  // ARA playback renderers were already handled by ensureHeadlessAraBinding()
  // above; this branch is for an ordinary/non-ARA instance of the same binary.
  if (!isPlaybackRenderer() && !mainComponent && araAnalysisProjectSnapshot)
    bindRealtimeProcessorHeadless();
#else
  if (!mainComponent && araAnalysisProjectSnapshot)
    bindRealtimeProcessorHeadless();
#endif

  // Non-ARA offline rendering may start immediately after preparation. The
  // cache worker only resamples a private waveform snapshot and never waits
  // for host/message-thread work, so it is safe to finish here, not in DSP.
#if JucePlugin_Enable_ARA
  if (!isPlaybackRenderer())
#endif
    realtimeProcessor.waitForPendingUpdate();
}

void PitchNetAudioProcessor::releaseResources() {
#if JucePlugin_Enable_ARA
  releaseResourcesForARA();
#endif
}

// ============================================================================
// Bus Layout
// ============================================================================

#if !JucePlugin_PreferredChannelConfigurations
bool PitchNetAudioProcessor::isBusesLayoutSupported(
    const BusesLayout &layouts) const {
  if (layouts.getMainOutputChannelSet() != layouts.getMainInputChannelSet())
    return false;
  auto out = layouts.getMainOutputChannelSet();
  return out == juce::AudioChannelSet::mono() ||
         out == juce::AudioChannelSet::stereo();
}
#endif

// ============================================================================
// Mode Detection
// ============================================================================

bool PitchNetAudioProcessor::isARAModeActive() const {
#if JucePlugin_Enable_ARA
  if (auto *editor = getActiveEditor()) {
    if (auto *araEditor =
            dynamic_cast<juce::AudioProcessorEditorARAExtension *>(editor)) {
      if (auto *editorView = araEditor->getARAEditorView()) {
        return editorView->getDocumentController() != nullptr;
      }
    }
  }
#endif
  return false;
}

HostCompatibility::HostInfo PitchNetAudioProcessor::getHostInfo() const {
  return HostCompatibility::detectHost(
      const_cast<PitchNetAudioProcessor *>(this));
}

juce::String PitchNetAudioProcessor::getHostStatusMessage() const {
  auto hostInfo = getHostInfo();
  bool araActive = isARAModeActive();

  if (hostInfo.type != HostCompatibility::HostType::Unknown) {
    if (araActive)
      return hostInfo.name + " - ARA Mode";
    if (hostInfo.supportsARA)
      return hostInfo.name + " - Non-ARA (ARA Available)";
    return hostInfo.name + " - Non-ARA Mode";
  }
  return araActive ? "ARA Mode" : "Non-ARA Mode";
}

// ============================================================================
// Output Processing (Bypass, Dry/Wet, Gain)
// ============================================================================


// ============================================================================
// Process Block
// ============================================================================

void PitchNetAudioProcessor::processBlock(juce::AudioBuffer<float> &buffer,
                                           juce::MidiBuffer &midiMessages) {
  juce::ignoreUnused(midiMessages);
  juce::ScopedNoDenormals noDenormals;
  bool didProcessHostSync = false;
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  // D-146: instance identity for the processed-audio lock owner tracker.
  araDiagLockInstance = diagInstanceId;
#endif

#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  // D-153: the plugin no longer reads an internal bypass parameter. Per-track
  // bypass is the host's job; this path is always the non-bypassed render.
  if (araDocumentController != nullptr)
    araDocumentController->setBypassIntentForDiagnostics(0.0f);
#endif

#if JucePlugin_Enable_ARA
  // ARA mode: let ARA renderer handle audio, then apply output processing.
  // Do not call isARAModeActive() here; it queries the editor and must only run
  // on the message thread.
  {
    transportController.processBlock(getPlayHead(), hostSampleRate);
    didProcessHostSync = true;
    checkParameterChanges();

    // D-285: `backendFlushActive` ya no es una puerta de audio; se queda como
    // estado (isQuiescent, D-266). Silenciar aqui ocultaba el audio viejo que
    // el usuario tiene que seguir oyendo mientras llega el render nuevo.

    const bool handled = processBlockForARA(buffer, isRealtime(), getPlayHead());
    if (handled) {
      // ARA playback has no meaningful input/dry buffer. The playback renderer
      // replaces the buffer from ARA audio modifications or original sources,
      // so mixing against the host input can mute playback when that input is
      // silent. Keep only the final output gain here.
      const float outputGainDb = outputGainParamValue->load();
      if (std::abs(outputGainDb) > 0.01f)
        buffer.applyGain(std::pow(10.0f, outputGainDb / 20.0f));
      sanitiseARAOutput(buffer);
      return;
    }
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
    // D-134: the block was not handled by ARA. Record whether the plugin is
    // bound at all, so "ARA not ready" can be told apart from a renderer that
    // ran and produced silence.
    {
      AraBlockTrace record;
      juce::int64 t = 0;
      if (auto *ph = getPlayHead())
        if (auto pos = ph->getPosition())
          t = pos->getTimeInSamples().orFallback(0);
      record.t = t;
      record.n = buffer.getNumSamples();
      record.exitCode = 5;
      record.bound = isBoundToARA() ? 1 : 0;
      record.thread = araDiagThreadId();
      araBlockTracePush(record);
    }
#endif
  }
#endif

  // Process transport control requests and update sync state. ARA reaches this
  // point only when the ARA path did not handle the block.
  if (!didProcessHostSync)
    transportController.processBlock(getPlayHead(), hostSampleRate);

  // Check for parameter automation changes (pitch offset, formant shift)
  checkParameterChanges();

  // Non-ARA mode
  juce::AudioPlayHead::PositionInfo posInfo;
  if (auto *playHead = getPlayHead()) {
    if (auto info = playHead->getPosition())
      posInfo = *info;
    else
      return; // Unknown transport is not evidence that recording stopped.
  } else {
    return;
  }

  processNonARAMode(buffer, posInfo,
                    isRealtime() == juce::AudioProcessor::Realtime::yes);
}

void PitchNetAudioProcessor::processBlockBypassed(
    juce::AudioBuffer<float> &buffer, juce::MidiBuffer &midiMessages) {
  juce::ignoreUnused(buffer, midiMessages);

#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  // D-153: per-track bypass is the host's job. If a host still calls the
  // plugin-level bypass, leave the input untouched; in ARA that means the host
  // must disable the FX, not the plugin, to hear the raw track.
  if (araDocumentController != nullptr)
    araDocumentController->setBypassIntentForDiagnostics(1.0f);
#endif

  // Keep the transport cursor in sync on this path too.
  transportController.processBlock(getPlayHead(), hostSampleRate);
}

void PitchNetAudioProcessor::bindRealtimeProcessorHeadless() {
  if (mainComponent != nullptr)
    return; // an open editor drives the binding
  if (!araAnalysisProjectSnapshot)
    return; // nothing analyzed yet
  realtimeProcessor.setProject(araAnalysisProjectSnapshot.get());
}

PitchUndoManager* PitchNetAudioProcessor::getTrackUndoManager(const juce::String& key)
{
  activeUndoTrackKey = key;
  auto& manager = trackUndoManagers[key];
  if (!manager) manager = std::make_unique<PitchUndoManager>(100);
  return manager.get();
}

void PitchNetAudioProcessor::bindAraUndoManager(PitchUndoManager* fallback)
{
  if (!mainComponent) return;
  auto* manager = onAraUndoManagerRequested ? onAraUndoManagerRequested(activeRegionKey) : nullptr;
  mainComponent->bindUndoManager(manager ? manager : fallback);
}

// ============================================================================
// Editor Connection
// ============================================================================

void PitchNetAudioProcessor::setMainComponent(IMainView *mc) {
#if JucePlugin_Enable_ARA
  if (mainComponent != mc) {
    cancelAraTrackAnalysisQueue();
    trackAnalysisCancelled = false;
    trackAnalysisAttempted.clear();
  }
#endif
#if JucePlugin_Enable_ARA
  // P1b: al cerrar el editor no debe quedar una region muda para siempre.
  if (mc == nullptr && activeModification != nullptr)
    activeModification->renderPending.store(false, std::memory_order_release);
#endif
  if (mainComponent != nullptr && mainComponent != mc) {
    if (auto *project = mainComponent->getProject())
      updateProjectStateFromEditor(*project);
    viewportState = mainComponent->getViewportState();
#if JucePlugin_Enable_ARA
    if (canvasShowsActiveAraRegion && activeRegionKey.isNotEmpty())
      araRegions[activeRegionKey].project =
          mainComponent->exchangeProject(nullptr);
#endif
    mainComponent->bindUndoManager(nullptr);
    mainComponent->bindBackendController(nullptr);
    // The editor is going away: stop its timer from draining into `this`.
    mainComponent->setHostUiDrain({});
  }

  // A new (or no) canvas starts without the active region's project loaded.
  if (mainComponent != mc)
    canvasShowsActiveAraRegion = false;

  mainComponent = mc;
  uiPresent.store(mc != nullptr, std::memory_order_release);
  if (mc) {
    uiAnalyzed.store(mc->hasAnalyzedProject(), std::memory_order_release);
    playbackSnapshotReady.store(
        araAnalysisReady && araAnalysisProjectSnapshot != nullptr,
        std::memory_order_release);
    // V4 (D-404): the editor's 60 Hz timer drains what the audio thread
    // publishes. The lambda only runs while the view is alive, and the
    // processor outlives the view, so `this` is safe here.
    mc->setHostUiDrain([this] { serviceHostUiNotices(); });
  } else {
    uiAnalyzed.store(false, std::memory_order_release);
    playbackSnapshotReady.store(
        araAnalysisReady && araAnalysisProjectSnapshot != nullptr,
        std::memory_order_release);
  }
  if (mc) {
    if (!araAnalysisController)
      araAnalysisController = makeRenderController();
    mc->bindBackendController(araAnalysisController.get());
    mc->bindUndoManager(undoManager.get());
    mc->bindRealtimeProcessor(realtimeProcessor);

    bool restoredPersistentProject = false;
#if JucePlugin_Enable_ARA
    if (regionCanvasAnalysisPending.load()) {
      // An ARA host may replace the editor while region analysis is running.
      // Recreate the same empty/modal state in the replacement editor and let
      // subsequent progress callbacks target this current binding.
      auto displaced = mc->exchangeProject(nullptr);
      juce::ignoreUnused(displaced);
      mc->setStatusMessage(TR("progress.analyzing"));
      mc->showAnalysisProgress(0.0);
      restoredPersistentProject = true;
    } else if (activeRegionKey.isNotEmpty()) {
      auto activeIt = araRegions.find(activeRegionKey);
      if (activeIt != araRegions.end() && activeIt->second.project) {
        auto displaced =
            mc->exchangeProject(std::move(activeIt->second.project));
        juce::ignoreUnused(displaced);
        bindAraUndoManager(activeIt->second.ensureUndoManager());
        mc->bindRealtimeProcessor(realtimeProcessor);
        canvasShowsActiveAraRegion = true;
        restoredPersistentProject = true;
      }
    }
#endif
    if (!restoredPersistentProject && pendingStateJson.isNotEmpty() &&
        mc->restoreProjectJson(pendingStateJson)) {
      pendingStateJson.clear();
      restoredPersistentProject = true;
    } else if (!restoredPersistentProject && araAnalysisProjectSnapshot) {
      restoredPersistentProject =
          mc->restoreProjectSnapshot(*araAnalysisProjectSnapshot);
    } else if (!restoredPersistentProject &&
               getAraAnalysisProjectJson().isNotEmpty()) {
      restoredPersistentProject =
          mc->restoreProjectJson(getAraAnalysisProjectJson());
    }

    // Sync current APVTS parameter values to project
    if (auto *project = mc->getProject()) {
      if (restoredPersistentProject)
        adoptMacroParameters(*project);
      else
        attachMacroParameters(*project);

      const float po = pitchOffsetParamValue->load();
      const float fs = formantShiftParamValue->load();
      if (std::abs(po) > 0.001f)
        project->setGlobalPitchOffset(po);
      if (std::abs(fs) > 0.001f)
        project->setFormantShift(fs);

      if (restoredPersistentProject) {
        apvts.getParameter(PARAM_PITCH_OFFSET)
            ->setValueNotifyingHost(apvts.getParameter(PARAM_PITCH_OFFSET)
                                       ->convertTo0to1(
                                           project->getGlobalPitchOffset()));
        apvts.getParameter(PARAM_FORMANT_SHIFT)
            ->setValueNotifyingHost(apvts.getParameter(PARAM_FORMANT_SHIFT)
                                       ->convertTo0to1(
                                           project->getFormantShift()));
        araAnalysisProjectSnapshot = std::make_unique<Project>(*project);
        invalidateAraAnalysisProjectJson();
        araAnalysisReady =
            project->getAudioData().waveform.getNumSamples() > 0 &&
            !project->getAudioData().f0.empty();
        publishPersistentProjectSnapshot(*project);
      }
    }

    mc->restoreViewportState(viewportState);

#if JucePlugin_Enable_ARA
    // The active region is normally set before the editor exists, so every
    // push on that path found mainComponent null and returned without doing
    // anything. Push once here so the ruler lines up with the host timeline
    // as soon as the canvas opens, rather than only after the clip is moved.
    pushTimelineDisplayOffset();
#endif
  } else {
    // The editor is closing, but ARA playback/bounce must keep working
    // headlessly. Re-point the realtime processor at the persistent backend
    // project snapshot (which holds the edited, synthesized waveform) and the
    // processor-owned vocoder, instead of nulling it and falling back to the
    // raw, unedited ARA source (which would lose edits and buzz from per-block
    // resampling).
    if (araAnalysisProjectSnapshot) {
      bindRealtimeProcessorHeadless();
    } else {
      realtimeProcessor.setProject(nullptr);
    }
  }
}

juce::AudioProcessorEditor *PitchNetAudioProcessor::createEditor() {
  return new PitchNetAudioProcessorEditor(*this);
}

// ============================================================================
// Plugin Filter Factory
// ============================================================================

juce::AudioProcessor *JUCE_CALLTYPE createPluginFilter() {
  return new PitchNetAudioProcessor();
}

#if JucePlugin_Enable_ARA

const ARA::ARAFactory *JUCE_CALLTYPE createARAFactory() {
  return juce::ARADocumentControllerSpecialisation::createARAFactory<
      PitchNetDocumentController>();
}

void PitchNetAudioProcessor::setAraDocumentController(
    PitchNetDocumentController *dc) {
  if (araDocumentController != nullptr && araDocumentController != dc)
    araDocumentController->releaseOwningProcessor(this);

  araDocumentController = dc;
  if (dc) {
    dc->setOwningProcessor(this);
    dc->setRealtimeProcessor(&realtimeProcessor);
    if (araAnalysisProjectSnapshot)
      dc->setDocumentProjectSnapshot(*araAnalysisProjectSnapshot, false);
  }
}

void PitchNetAudioProcessor::publishPersistentProjectSnapshot(
    const Project &project) {
  if (araDocumentController)
    araDocumentController->setDocumentProjectSnapshot(project);
}

void PitchNetAudioProcessor::ensureHeadlessAraBinding() {
  // Establish the document-controller binding (not only when the editor opens)
  // so loading a saved project with the UI closed still wires the playback
  // renderer to the realtime processor and can restore project state.
  if (auto *pr = getPlaybackRenderer<PitchNetPlaybackRenderer>()) {
    ARA_DIAG("D141 headless: instance=" + juce::String(diagInstanceId) +
             " renderer=" + ARA_DIAG_PTR(pr) + " dc=" +
             ARA_DIAG_PTR(pr->getDocController()));
    if (auto *dc = pr->getDocController()) {
      setAraDocumentController(dc);

      // Own the persistence callbacks at the processor (capturing the
      // processor, which outlives the editor) so an ARA archive can be restored
      // headlessly. If restore data arrived earlier, the controller applies it
      // synchronously here.
      dc->setPersistenceCallbacks(
          [this](juce::MemoryBlock &destData) {
            return serializePersistentProjectState(destData, true);
          },
          [this](const void *data, size_t sizeInBytes) {
            return restorePersistentProjectState(data, sizeInBytes);
          });
    }
  }

  // Build the headless playback buffer. Called from prepareToPlay too, so the
  // realtime processor's sample rate is already the host rate and invalidate()
  // resamples the snapshot correctly (otherwise playback walks off a wrong-rate
  // buffer and falls back to the buzzing raw-source path).
  bindRealtimeProcessorHeadless();
}

void PitchNetAudioProcessor::didBindToARA() noexcept {
  juce::AudioProcessorARAExtension::didBindToARA();
  ensureHeadlessAraBinding();
}

PitchNetAudioProcessor::~PitchNetAudioProcessor() {
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  ARA_DIAG("D141 instance destroyed: " + juce::String(diagInstanceId));
  araUnregisterProcessor(diagInstanceId);
#endif
  // Cancel every backend before member destruction starts joining workers.
  // V2 (D-402): retireAll invalida los handles y devuelve los controladores;
  // cada destructor corta su render y une sus hilos.
  {
    auto retired = modificationRenders.retireAll();
    for (auto& controller : retired)
      if (controller) controller->requestShutdown();
    retired.clear();
  }
  if (araAnalysisController)
    araAnalysisController->requestShutdown();
  if (araIncrementalAnalysisController)
    araIncrementalAnalysisController->requestShutdown();
  if (regionCanvasController)
    regionCanvasController->requestShutdown();

  cancelPendingUpdate();
  // The document controller can outlive this processor while the host releases
  // ARA objects. Drop only the binding that belongs to this processor so later
  // callbacks cannot use stale raw pointers or processor-capturing lambdas.
  if (araDocumentController) {
    araDocumentController->releaseEditorProcessor(this);
    araDocumentController->releaseOwningProcessor(this);
  }
}
#else
void PitchNetAudioProcessor::publishPersistentProjectSnapshot(
    const Project &) {}

PitchNetAudioProcessor::~PitchNetAudioProcessor() {
  {
    auto retired = modificationRenders.retireAll();
    for (auto& controller : retired)
      if (controller) controller->requestShutdown();
    retired.clear();
  }
  if (araAnalysisController)
    araAnalysisController->requestShutdown();
  if (araIncrementalAnalysisController)
    araIncrementalAnalysisController->requestShutdown();
  if (regionCanvasController)
    regionCanvasController->requestShutdown();
  cancelPendingUpdate();
}
#endif
