// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// Region, dragged-note and piano-key auditions, extracted from
// MainComponent.cpp without changing their behaviour or their routing.

#include "AuditionController.h"

#include "../MainComponent.h"
#include "../../Utils/Core/Constants.h"

void AuditionController::previewNoteRegion(int startFrame, int endFrame)
{
  if (endFrame <= startFrame)
    return;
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
  if (!owner.dragAuditionEnabled || owner.noteDragAuditionSuppressed ||
      !owner.resampledLoopAudition || note.isRest())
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
    owner.auditionOutput.claim(AuditionOutput::Source::DraggedSegment);
    if (!owner.isPluginMode())
    {
      auto *engine = owner.editorController ? owner.editorController->getAudioEngine() : nullptr;
      if (!engine)
      {
        owner.noteDragAuditionActive = false;
        owner.auditionOutput.release(AuditionOutput::Source::DraggedSegment);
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
  owner.noteDragAuditionLastInputMs = juce::Time::currentTimeMillis();
  owner.noteDragAuditionPending = true;
}

void AuditionController::dispatchPendingDragAudition()
{
  if (!owner.noteDragAuditionActive || !owner.noteDragAuditionPending ||
      !owner.resampledLoopAudition)
    return;

  const auto now = juce::Time::currentTimeMillis();
  if (now - owner.noteDragAuditionLastInputMs < owner.noteDragAuditionDebounceMs)
    return;

  owner.noteDragAuditionPending = false;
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
  owner.lastAuditionedNote = nullptr;
  owner.pendingNoteDragAuditionSource.clear();
}

void AuditionController::finishDraggedNoteAudition()
{
  // Mouse up ends the feedback, as in VariAudio.
  owner.noteDragAuditionSuppressed = false;
  cancelDraggedNoteAudition();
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

void AuditionController::auditionPianoKey(int midiNote)
{
  constexpr double bufferDurationSeconds = 1.0;
  constexpr double fallbackSampleRate = 44100.0;
  constexpr float amplitude = 0.18f;
  constexpr int fadeSamples = 256;

  const double sampleRate =
      owner.getProject() && owner.getProject()->getAudioData().sampleRate > 0
          ? static_cast<double>(owner.getProject()->getAudioData().sampleRate)
          : fallbackSampleRate;
  const int samples =
      juce::jmax(2, juce::roundToInt(bufferDurationSeconds * sampleRate));
  juce::AudioBuffer<float> tone(1, samples);
  const double frequency = 440.0 * std::pow(2.0, (midiNote - 69) / 12.0);

  for (int sample = 0; sample < samples; ++sample)
  {
    const float fadeIn =
        juce::jmin(1.0f, static_cast<float>(sample) / fadeSamples);
    const float fadeOut = juce::jmin(
        1.0f, static_cast<float>(samples - 1 - sample) / fadeSamples);
    const float value = amplitude * fadeIn * fadeOut *
                        std::sin(juce::MathConstants<double>::twoPi * frequency *
                                 static_cast<double>(sample) / sampleRate);
    tone.setSample(0, sample, value);
  }

  // The key's tone replaces a still-sounding segment audition; take over its
  // transport state rather than reading the audition's own "playing" flag.
  const bool takeOverDrag = owner.noteDragAuditionActive;
  const bool dragWasPlaying = owner.noteDragAuditionWasPlaying;
  constexpr auto source = AuditionOutput::Source::PianoKey;
  owner.auditionOutput.claim(source);

  if (owner.isPluginMode())
  {
    // ARA starts the host preview signal flow for a range; the temporary tone
    // buffer then replaces that source in the established audition path.
    if (auto *project = owner.getProject())
      owner.auditionOutput.startHostPreview(source, *project, 0, 1);
    owner.auditionOutput.playLoop(source, tone, sampleRate, /*wholeSegment*/ false);
  }
  else if (auto *engine = owner.editorController ? owner.editorController->getAudioEngine()
                                                  : nullptr)
  {
    owner.pianoKeyAuditionWasPlaying = takeOverDrag ? dragWasPlaying : engine->isPlaying();
    owner.pianoKeyAuditionReturnTime = engine->getPosition();
    owner.auditionOutput.playLoop(source, tone, sampleRate, /*wholeSegment*/ false);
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
