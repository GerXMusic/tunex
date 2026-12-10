// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// Region, dragged-note and piano-key auditions, extracted from
// MainComponent.cpp without changing their behaviour or their routing.

#include "AuditionController.h"

#include "../MainComponent.h"
#include "../../Audio/AuditionPublication.h"
#include "../../Utils/Core/Constants.h"

void AuditionController::previewNoteRegion(int startFrame, int endFrame)
{
  if (endFrame <= startFrame)
    return;
  // 0.4.2 (V1.3): a drag rendering still in flight does not own the output, so
  // the claim below cannot stop it; drop it instead of letting it start later
  // over the region preview.
  if (owner.noteDragAuditionActive &&
      owner.auditionOutput.owner() != AuditionOutput::Source::DraggedSegment)
    owner.abandonDragAudition(true);
  owner.auditionOutput.claim(AuditionOutput::Source::RegionPreview);

  const double startTime = framesToSeconds(startFrame);
  const double endTime = framesToSeconds(endFrame);
  if (endTime <= startTime)
    return;

  if (owner.isPluginMode())
  {
    owner.previewRegionActive = true;
    owner.previewRegionStartTime = startTime;
    owner.previewRegionEndTime = endTime;
    owner.previewRegionReturnTime = owner.pianoRoll.getCursorTime();
    owner.previewRegionWallClockStartMs = juce::Time::getMillisecondCounterHiRes();
    owner.previewRegionWasProjectPlaying = owner.isPlaying;
    owner.pianoRoll.setPreviewPlaybackState(true, startFrame, endFrame);
    owner.pianoRoll.setPreviewPlaybackPosition(startTime);

    if (auto *project = owner.getProject())
      owner.auditionOutput.startHostPreview(AuditionOutput::Source::RegionPreview,
                                            *project, startFrame, endFrame);

    return;
  }

  auto *audioEngine = owner.editorController ? owner.editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;

  owner.previewRegionActive = true;
  owner.previewRegionStartTime = startTime;
  owner.previewRegionEndTime = endTime;
  owner.previewRegionReturnTime = owner.pianoRoll.getCursorTime();
  owner.previewRegionWallClockStartMs = juce::Time::getMillisecondCounterHiRes();
  owner.previewRegionWasProjectPlaying = owner.isPlaying;
  owner.pianoRoll.setPreviewPlaybackState(true, startFrame, endFrame);
  owner.pianoRoll.setPreviewPlaybackPosition(startTime);

  audioEngine->seek(startTime);
  audioEngine->play();
}

void AuditionController::finishPreviewRegion(bool restorePosition)
{
  if (!owner.previewRegionActive)
    return;

  owner.auditionOutput.release(AuditionOutput::Source::RegionPreview);
  const double returnTime = owner.previewRegionReturnTime;
  const bool shouldResumeProjectPlayback =
      owner.previewRegionWasProjectPlaying && restorePosition;
  owner.previewRegionActive = false;
  owner.previewRegionStartTime = 0.0;
  owner.previewRegionWallClockStartMs = 0.0;
  owner.previewRegionWasProjectPlaying = false;
  owner.pianoRoll.setPreviewPlaybackState(false, 0, 0);

  if (owner.isPluginMode())
  {
    owner.auditionOutput.stopHostPreview();

    juce::ignoreUnused(shouldResumeProjectPlayback);
    owner.hasPendingCursorUpdate.store(false);
    return;
  }

  if (auto *audioEngine = owner.editorController ? owner.editorController->getAudioEngine() : nullptr)
  {
    audioEngine->pause();
    if (restorePosition)
      audioEngine->seek(returnTime);
    if (shouldResumeProjectPlayback)
      audioEngine->play();
  }

  owner.pendingCursorTime.store(returnTime);
  owner.hasPendingCursorUpdate.store(false);
}

void AuditionController::auditionDraggedNote(const Note &note)
{
  // 0.4.2 (V1.3): a simple drag that began as a selection audition may sound
  // even with the drag-only opt-in off. The click voice stays the output owner
  // until the first rendering is ready (the ready callback claims it).
  const bool handoff = owner.selectionAuditionHoldsForDrag;
  if ((!owner.dragAuditionEnabled && !handoff) ||
      owner.noteDragAuditionSuppressed || !owner.resampledLoopAudition ||
      note.isRest())
    return;

  // VariAudio acoustic feedback: while a segment is dragged its whole audio
  // repeats from the start; a new rendering is needed only when the pitch
  // (or the dragged segment) changes. The player keeps its position across
  // the swap, so the repetition does not restart on every pitch step.
  if (owner.noteDragAuditionActive && &note == owner.lastAuditionedNote &&
      std::abs(note.getAdjustedMidiNote() - owner.lastAuditionedMidi) < 0.01f)
    return;
  if (owner.noteDragAuditionActive && &note != owner.lastAuditionedNote)
    owner.noteDragAuditionBackendPreviewStarted = false; // new segment, new range
  owner.lastAuditionedNote = &note;
  owner.lastAuditionedMidi = note.getAdjustedMidiNote();

  std::vector<float> source;
  if (auto *project = owner.getProject())
  {
    // Use the same timeline audio that the normal note-preview signal path
    // reads, rather than depending on optional/stale per-note clip caches.
    const auto &audioData = project->getAudioData();
    const auto &waveform = audioData.originalWaveform.getNumSamples() > 0
                               ? audioData.originalWaveform
                               : audioData.waveform;
    const int startFrame = note.getSrcStartFrame() >= 0
                               ? note.getSrcStartFrame()
                               : note.getStartFrame();
    const int endFrame = note.getSrcEndFrame() > startFrame
                             ? note.getSrcEndFrame()
                             : note.getEndFrame();
    const int startSample = juce::jlimit(0, waveform.getNumSamples(),
                                         startFrame * HOP_SIZE);
    const int endSample = juce::jlimit(startSample, waveform.getNumSamples(),
                                       endFrame * HOP_SIZE);
    if (endSample > startSample)
    {
      const auto *samples = waveform.getReadPointer(0);
      source.assign(samples + startSample, samples + endSample);
    }
  }

  if (source.empty())
    return;

  if (!owner.noteDragAuditionActive)
  {
    owner.noteDragAuditionActive = true;
    owner.noteDragAuditionBackendPreviewStarted = false;
    owner.noteDragAuditionDispatchedThisGesture = false;
    owner.noteDragAuditionLastDispatchMs = 0;
    // 0.4.2 (V1.3): do not claim the output yet. The click voice must remain
    // the one audible source until the first drag rendering is ready; the
    // ready callback claims, binds the range and plays the buffer together.
    if (!owner.isPluginMode())
    {
      auto *engine = owner.editorController ? owner.editorController->getAudioEngine() : nullptr;
      if (!engine)
      {
        owner.noteDragAuditionActive = false;
        return;
      }
      owner.noteDragAuditionWasPlaying = engine->isPlaying();
      owner.noteDragAuditionReturnTime = engine->getPosition();
    }
  }

  const float shift = note.getAdjustedMidiNote() - note.getOriginalMidiNote();
  owner.noteDragAuditionStartFrame = note.getStartFrame();
  owner.noteDragAuditionEndFrame = note.getEndFrame();
  owner.pendingNoteDragAuditionSource = std::move(source);
  owner.pendingNoteDragAuditionShift = shift;
  owner.pendingNoteDragAuditionMidiNote = note.getAdjustedMidiNote();
  owner.noteDragAuditionPending = true;

  // 0.4.2 (V1.3): the first update of a gesture goes out immediately, without
  // waiting for the mouse to rest. Later updates are bounded by the timer.
  if (!owner.noteDragAuditionDispatchedThisGesture)
  {
    owner.noteDragAuditionDispatchedThisGesture = true;
    dispatchPendingDragAudition(/*force*/ true);
  }
}

void AuditionController::dispatchPendingDragAudition(bool force)
{
  if (!owner.noteDragAuditionActive || !owner.noteDragAuditionPending ||
      !owner.resampledLoopAudition)
    return;

  const auto now = juce::Time::currentTimeMillis();
  // A cadence, not a debounce: a moving mouse must not starve the update. The
  // latest pending pitch is what goes out, so no progress is lost.
  if (!force &&
      now - owner.noteDragAuditionLastDispatchMs <
          owner.noteDragAuditionCadenceMs)
    return;

  owner.noteDragAuditionPending = false;
  owner.noteDragAuditionLastDispatchMs = now;
  owner.resampledLoopAudition->request(std::move(owner.pendingNoteDragAuditionSource),
                                       owner.pendingNoteDragAuditionShift,
                                       owner.pendingNoteDragAuditionMidiNote,
                                       /*wholeSegment*/ true);
}

void AuditionController::abandonDragAudition(bool stopSound)
{
  if (!owner.noteDragAuditionActive)
    return;
  // The feedback lives only while the mouse is down, so an active audition
  // means a drag is in progress: keep it silent for the rest of that drag
  // (otherwise the next mouse move would start it again over the transport).
  owner.noteDragAuditionSuppressed = true;
  owner.auditionOutput.release(AuditionOutput::Source::DraggedSegment);
  if (stopSound)
    owner.auditionOutput.stopLoop();
  if (owner.resampledLoopAudition)
    owner.resampledLoopAudition->cancel();
  owner.noteDragAuditionActive = false;
  owner.noteDragAuditionPending = false;
  owner.noteDragAuditionBackendPreviewStarted = false;
  owner.noteDragAuditionWasPlaying = false;
  owner.noteDragAuditionDispatchedThisGesture = false;
  owner.lastAuditionedNote = nullptr;
  owner.pendingNoteDragAuditionSource.clear();
}

void AuditionController::finishDraggedNoteAudition()
{
  // Mouse up ends the feedback, as in VariAudio.
  owner.noteDragAuditionSuppressed = false;
  const bool dragWasSounding =
      owner.auditionOutput.owner() == AuditionOutput::Source::DraggedSegment;
  const bool handoffNeverSounded =
      owner.selectionAuditionHoldsForDrag && !dragWasSounding;
  owner.selectionAuditionHoldsForDrag = false;
  cancelDraggedNoteAudition();
  // The gesture ended as a drag before its first rendering could replace the
  // click voice: do not leave that pass running after the mouse.
  if (handoffNeverSounded)
    cancelSelectionAudition();
}

void AuditionController::cancelDraggedNoteAudition()
{
  if (!owner.noteDragAuditionActive)
    return;
  owner.lastAuditionedNote = nullptr;
  owner.auditionOutput.release(AuditionOutput::Source::DraggedSegment);

  if (owner.resampledLoopAudition)
    owner.resampledLoopAudition->cancel();
  owner.noteDragAuditionPending = false;
  owner.noteDragAuditionDispatchedThisGesture = false;
  owner.pendingNoteDragAuditionSource.clear();

  owner.auditionOutput.stopLoop();
  if (owner.isPluginMode())
  {
    owner.noteDragAuditionActive = false;
    owner.noteDragAuditionBackendPreviewStarted = false;
    return;
  }

  if (auto *engine = owner.editorController ? owner.editorController->getAudioEngine() : nullptr)
  {
    if (owner.noteDragAuditionWasPlaying)
      engine->play();
    else
      engine->pause();
  }

  owner.noteDragAuditionActive = false;
  owner.noteDragAuditionBackendPreviewStarted = false;
  owner.noteDragAuditionWasPlaying = false;
}

void AuditionController::auditionSelectedNote(const Note &note)
{
  // 0.4.0 (V2): explicit selection preview. It never edits, never requests a
  // resynthesis and never starts the project transport: it only feeds a short
  // buffer to the same AuditionOutput every other preview uses.
  //
  // 0.5.9 (D-501): cada puerta deja su motivo medible. La regla no cambia: con
  // el host reproduciendo no hay audición de selección.
  owner.auditionRequests.fetch_add(1, std::memory_order_relaxed);
  MainComponent &ownerRef = owner;
  const auto reject = [&ownerRef](const char *reason)
  { ownerRef.lastAuditionGate = reason; };
  if (!owner.selectionAuditionEnabled)
  {
    reject("setting_off");
    return;
  }
  if (note.isRest() || note.isMuted() || note.isDeleted() || note.isGap())
  {
    reject("note_not_playable");
    return;
  }
  // 0.5.9 (D-501): el flag cacheado puede quedar viejo si un callback del host
  // se pierde. En plugin se pregunta al host en el momento del clic; la regla
  // (sin audición de selección mientras el host reproduce) no cambia.
  if (owner.isPlaying ||
      (owner.isPluginMode() && owner.queryHostPlaying()))
  {
    reject("host_playing");
    return;
  }
  if (!owner.isPluginMode())
  {
    if (auto *engine = owner.editorController ? owner.editorController->getAudioEngine()
                                               : nullptr;
        engine && engine->isPlaying())
    {
      reject("engine_playing");
      return;
    }
  }

  auto *project = owner.getProject();
  if (project == nullptr)
  {
    reject("no_project");
    return;
  }
  const auto &audioData = project->getAudioData();
  const double sampleRate =
      audioData.sampleRate > 0 ? static_cast<double>(audioData.sampleRate) : 44100.0;
  constexpr double maxSeconds = 0.6;
  constexpr int maxSamples = 1 << 22;

  const juce::AudioBuffer<float> *source = nullptr;
  int startFrame = 0;
  int endFrame = 0;
  if (note.hasRenderedEdit() && audioData.waveform.getNumSamples() > 0 &&
      note.getRenderedEndFrame() > note.getRenderedStartFrame())
  {
    // Edited take: the composite already carries the current pitch edits.
    source = &audioData.waveform;
    startFrame = note.getRenderedStartFrame();
    endFrame = note.getRenderedEndFrame();
  }
  else
  {
    // Explicit fallback: the note's source audio, pitched as recorded.
    const auto &original = audioData.originalWaveform.getNumSamples() > 0
                               ? audioData.originalWaveform
                               : audioData.waveform;
    if (original.getNumSamples() <= 0)
    {
      reject("no_audio");
      return;
    }
    source = &original;
    startFrame = note.getSrcStartFrame() >= 0 ? note.getSrcStartFrame() : note.getStartFrame();
    endFrame = note.getSrcEndFrame() > startFrame ? note.getSrcEndFrame() : note.getEndFrame();
  }

  const int startSample = juce::jlimit(0, source->getNumSamples(), startFrame * HOP_SIZE);
  int endSample = juce::jlimit(startSample, source->getNumSamples(), endFrame * HOP_SIZE);
  endSample = juce::jmin(endSample, startSample + static_cast<int>(maxSeconds * sampleRate));
  endSample = juce::jmin(endSample, startSample + maxSamples);
  if (endSample <= startSample)
  {
    reject("empty_range");
    return;
  }

  const int fragmentSamples = endSample - startSample;
  // A short silent tail keeps the single pass audible once even though the
  // shared audition output loops; the timer stops the output inside the tail.
  const int tailSamples = juce::jmax(1, static_cast<int>(0.30 * sampleRate));
  // 0.4.1 (V1): keep the vocal fragment's stereo image. A mono take is copied
  // to both output channels by the render path; a stereo take keeps its L/R
  // pair with one common, stable gain instead of collapsing to channel 0.
  const int fragmentChannels = juce::jlimit(1, 2, source->getNumChannels());
  juce::AudioBuffer<float> fragment(fragmentChannels, fragmentSamples + tailSamples);
  fragment.clear();
  for (int ch = 0; ch < fragmentChannels; ++ch)
    fragment.copyFrom(ch, 0, *source, ch, startSample, fragmentSamples);

  const int fadeSamples =
      juce::jlimit(1, fragmentSamples / 2, static_cast<int>(0.005 * sampleRate));
  for (int ch = 0; ch < fragmentChannels; ++ch)
  {
    for (int i = 0; i < fadeSamples; ++i)
    {
      const float gain =
          0.5f - 0.5f * std::cos(juce::MathConstants<float>::pi *
                                static_cast<float>(i) / static_cast<float>(fadeSamples));
      fragment.setSample(ch, i, fragment.getSample(ch, i) * gain);
      fragment.setSample(ch, fragmentSamples - 1 - i,
                         fragment.getSample(ch, fragmentSamples - 1 - i) * gain);
    }
  }

  constexpr auto sourceTag = AuditionOutput::Source::NoteSelection;
  // A new click replaces the previous selection instead of layering over it.
  owner.cancelSelectionAudition();
  owner.auditionOutput.claim(sourceTag);
  if (owner.isPluginMode())
  {
    // 0.4.1 (V1): bind the request to the region and range it actually came
    // from. The old fixed 0..1 range could resolve to a different region (or
    // none) when the modification did not start at timeline zero, so the
    // preview owner renderer was wrong and the pass could be inaudible.
    owner.auditionOutput.startHostPreview(sourceTag, *project, startFrame, endFrame);
    if (!owner.auditionOutput.playLoop(sourceTag, fragment, sampleRate,
                                       /*wholeSegment*/ true))
    {
      reject("playloop_failed");
      return;
    }
  }
  else if (auto *engine = owner.editorController ? owner.editorController->getAudioEngine()
                                                  : nullptr)
  {
    if (!owner.auditionOutput.playLoop(sourceTag, fragment, sampleRate,
                                       /*wholeSegment*/ true))
    {
      reject("playloop_failed");
      return;
    }
    juce::ignoreUnused(engine);
  }
  else
  {
    owner.auditionOutput.release(sourceTag);
    reject("no_engine");
    return;
  }

  owner.auditionPlayed.fetch_add(1, std::memory_order_relaxed);
  owner.lastAuditionGate = "played";
  owner.selectionAuditionActive = true;
  const int token = ++owner.selectionAuditionGeneration;
  const int stopMs = static_cast<int>(1000.0 * static_cast<double>(fragmentSamples) /
                                          sampleRate) +
                     200;
  juce::Component::SafePointer<MainComponent> safeOwner(&owner);
  juce::Timer::callAfterDelay(stopMs, [safeOwner, token]()
  {
    if (safeOwner != nullptr && safeOwner->selectionAuditionGeneration == token)
      safeOwner->cancelSelectionAudition();
  });
}

void AuditionController::cancelSelectionAudition()
{
  // 0.4.2 (V1.3): while a selection-driven drag holds the stage, its first
  // rendering has not necessarily replaced the click voice yet. Being taken
  // over by that drag keeps the gesture alive; any other cancel (transport,
  // region, project, close) also drops the pending drag.
  const bool dragOwnsOutput =
      owner.auditionOutput.owner() == AuditionOutput::Source::DraggedSegment;
  if (!dragOwnsOutput)
    owner.selectionAuditionHoldsForDrag = false;
  const bool cancelPendingDrag =
      !dragOwnsOutput && owner.noteDragAuditionActive;

  if (!owner.selectionAuditionActive)
  {
    owner.auditionOutput.release(AuditionOutput::Source::NoteSelection);
    if (cancelPendingDrag)
      cancelDraggedNoteAudition();
    return;
  }
  ++owner.selectionAuditionGeneration; // invalidates a pending stop timer
  owner.selectionAuditionActive = false;
  owner.auditionOutput.release(AuditionOutput::Source::NoteSelection);
  owner.auditionOutput.stopLoop();
  if (cancelPendingDrag)
    cancelDraggedNoteAudition();
}

void AuditionController::auditionPianoKey(int midiNote)
{
  // 0.4.1 (V1): a dry, phase-continuous tone tuned to the active reference.
  // The buffer holds a whole number of cycles, so looping it keeps the phase
  // and the amplitude steady for as long as the key is held (no per-loop fades
  // and no periodic tremolo). The render path supplies the short attack and
  // release. No reverb, no repeat.
  constexpr double bufferDurationSeconds = 1.0;
  constexpr double fallbackSampleRate = 44100.0;
  constexpr float amplitude = 0.18f;

  const double sampleRate =
      owner.getProject() && owner.getProject()->getAudioData().sampleRate > 0
          ? static_cast<double>(owner.getProject()->getAudioData().sampleRate)
          : fallbackSampleRate;
  // 0.4.0 (V3): the key follows the active tuning reference (A4 = 440 Hz by
  // default), not a fixed 440. The same clamp as ScaleUtils keeps a corrupt
  // stored value inside the supported range.
  const int referenceHz = owner.getProject()
                              ? juce::jlimit(420, 450,
                                             owner.getProject()->getPitchReferenceHz())
                              : 440;
  const double frequency =
      static_cast<double>(referenceHz) * std::pow(2.0, (midiNote - 69) / 12.0);

  const int toneSamples =
      dryToneLengthSamples(frequency, sampleRate, bufferDurationSeconds);
  // 0.4.2 (V1.2): the tone is deterministic for a (key, reference, rate) pair.
  // Keep the last one so a repeated or alternating key press does not rebuild
  // a second of samples on the press path.
  const bool toneCached =
      owner.pianoKeyToneCacheMidi == midiNote &&
      owner.pianoKeyToneCacheReferenceHz == referenceHz &&
      juce::approximatelyEqual(owner.pianoKeyToneCacheSampleRate, sampleRate) &&
      owner.pianoKeyToneCache.getNumSamples() == juce::jmax(2, toneSamples);
  if (!toneCached)
  {
    owner.pianoKeyToneCache.setSize(1, juce::jmax(2, toneSamples));
    writeDryTone(owner.pianoKeyToneCache, frequency, sampleRate, amplitude);
    owner.pianoKeyToneCacheMidi = midiNote;
    owner.pianoKeyToneCacheReferenceHz = referenceHz;
    owner.pianoKeyToneCacheSampleRate = sampleRate;
  }
  const auto &tone = owner.pianoKeyToneCache;

  // The key's tone replaces a still-sounding segment audition; take over its
  // transport state rather than reading the audition's own "playing" flag.
  const bool takeOverDrag = owner.noteDragAuditionActive;
  const bool dragWasPlaying = owner.noteDragAuditionWasPlaying;
  constexpr auto source = AuditionOutput::Source::PianoKey;
  // 0.4.2 (V1.2): a key replacing another key already owns the bound preview
  // range. Re-running the region scan and the reader reconfiguration on every
  // press only delays the first block; publish the new tone on the existing
  // route instead.
  const bool routeAlreadyBound = owner.auditionOutput.owner() == source;
  owner.auditionOutput.claim(source);

  if (owner.isPluginMode())
  {
    // ARA starts the host preview signal flow for a range; the temporary tone
    // buffer then replaces that source in the established audition path.
    // 0.4.1 (V1): bind the request to the active region's own modification
    // span instead of the old fixed 0..1 range. With a region trimmed at its
    // start the fixed range fell outside the region, so no editor renderer
    // owned the preview and the key could be silent or come out of another
    // track.
    int startFrame = 0;
    int endFrame = 1;
    if (auto *project = owner.getProject())
    {
      const auto &audio = project->getAudioData();
      const double projectRate =
          audio.sampleRate > 0 ? static_cast<double>(audio.sampleRate)
                               : fallbackSampleRate;
      auto frameForSeconds = [projectRate](double seconds) {
        return juce::roundToInt(seconds * projectRate /
                                static_cast<double>(HOP_SIZE));
      };
      if (!audio.playbackRegionRanges.empty())
      {
        startFrame = frameForSeconds(audio.playbackRegionRanges.front().first);
        endFrame = juce::jmax(startFrame + 1,
                              frameForSeconds(audio.playbackRegionRanges.front().second));
      }
      else
      {
        const int totalFrames =
            audio.waveform.getNumSamples() > 0
                ? audio.waveform.getNumSamples() / HOP_SIZE
                : audio.originalWaveform.getNumSamples() / HOP_SIZE;
        endFrame = juce::jmax(1, totalFrames);
      }
    }
    if (!routeAlreadyBound)
      owner.auditionOutput.startHostPreview(source, *owner.getProject(), startFrame,
                                            endFrame);
    owner.auditionOutput.playLoop(source, tone, sampleRate, /*wholeSegment*/ true);
  }
  else if (auto *engine = owner.editorController ? owner.editorController->getAudioEngine()
                                                  : nullptr)
  {
    owner.pianoKeyAuditionWasPlaying = takeOverDrag ? dragWasPlaying : engine->isPlaying();
    owner.pianoKeyAuditionReturnTime = engine->getPosition();
    owner.auditionOutput.playLoop(source, tone, sampleRate, /*wholeSegment*/ true);
  }
  else
  {
    owner.auditionOutput.release(source);
    return;
  }

  owner.pianoKeyAuditionActive = true;
}

void AuditionController::finishPianoKeyAudition()
{
  if (!owner.pianoKeyAuditionActive)
    return;
  owner.auditionOutput.release(AuditionOutput::Source::PianoKey);

  owner.auditionOutput.stopLoop();
  if (auto *engine = !owner.isPluginMode() && owner.editorController
                         ? owner.editorController->getAudioEngine()
                         : nullptr)
  {
    if (owner.pianoKeyAuditionWasPlaying)
      engine->play();
    else
    {
      engine->pause();
      engine->seek(owner.pianoKeyAuditionReturnTime);
    }
  }

  owner.pianoKeyAuditionActive = false;
  owner.pianoKeyAuditionWasPlaying = false;
}
