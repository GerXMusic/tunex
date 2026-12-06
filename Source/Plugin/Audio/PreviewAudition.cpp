// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "../PluginProcessor.h"
#include <cmath>
#include <limits>

namespace {
// Renders one sample of an audition buffer following the same wrap rule as the
// ARA editor renderer: seamless survives crossfade the tail into the head, a
// whole-segment repeat wraps straight back to the start.
float renderAuditionLoopSample(const juce::AudioBuffer<float> &source,
                               juce::int64 cursor, int channel, bool seamless) {
  const int length = source.getNumSamples();
  if (length <= 0 || channel < 0 || channel >= source.getNumChannels())
    return 0.0f;
  juce::int64 position = cursor % length;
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
}

void advanceAuditionLoopCursor(const juce::AudioBuffer<float> &source,
                               juce::int64 &cursor, bool seamless) {
  const int length = source.getNumSamples();
  if (length <= 0) {
    cursor = 0;
    return;
  }
  const int overlap = seamless ? std::min(8192, std::max(1, length / 2)) : 0;
  if (++cursor >= length)
    cursor -= length - overlap;
}
} // namespace

void PitchNetAudioProcessor::startPluginPreview(double startSeconds,
                                                double endSeconds) {
  pluginPreview.startSeconds.store(std::max(0.0, startSeconds));
  pluginPreview.endSeconds.store(std::max(0.0, endSeconds));
  pluginPreview.restart.store(true);
  pluginPreview.active.store(true);
}

void PitchNetAudioProcessor::stopPluginPreview() {
  pluginPreview.active.store(false);
}

void PitchNetAudioProcessor::startPluginAudition(
    const juce::AudioBuffer<float> &buffer, double sampleRate,
    bool wholeSegment, AuditionKind kind) {
  if (buffer.getNumSamples() <= 0)
    return;

  // Drag and piano-key audition buffers are produced at the Project's sample
  // rate, which is not necessarily the current host rate (for example after a
  // session-rate change or when restoring captured state). The audio-thread
  // loop below deliberately uses integer cursors, so publish host-rate audio
  // here rather than letting one source sample incorrectly equal one host
  // sample.
  const double sourceRate =
      std::isfinite(sampleRate) && sampleRate > 0.0 ? sampleRate : 44100.0;
  const double targetRate =
      std::isfinite(hostSampleRate) && hostSampleRate > 0.0
          ? hostSampleRate
          : sourceRate;

  auto preview = std::make_shared<AuditionClip>();
  if (juce::approximatelyEqual(sourceRate, targetRate)) {
    preview->buffer.makeCopyOf(buffer);
  } else {
    const int sourceSamples = buffer.getNumSamples();
    const auto scaledLength = static_cast<juce::int64>(std::llround(
        static_cast<double>(sourceSamples) * targetRate / sourceRate));
    const int outputSamples = static_cast<int>(juce::jlimit<juce::int64>(
        1, std::numeric_limits<int>::max(), scaledLength));
    preview->buffer.setSize(buffer.getNumChannels(), outputSamples);

    const double sourceStep = sourceRate / targetRate;
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel) {
      const auto *source = buffer.getReadPointer(channel);
      auto *output = preview->buffer.getWritePointer(channel);
      for (int sample = 0; sample < outputSamples; ++sample) {
        const double sourcePosition = std::min(
            static_cast<double>(sourceSamples - 1), sample * sourceStep);
        const int left = static_cast<int>(sourcePosition);
        const int right = std::min(sourceSamples - 1, left + 1);
        const float fraction = static_cast<float>(sourcePosition - left);
        output[sample] =
            source[left] + fraction * (source[right] - source[left]);
      }
    }
  }

  preview->sampleRate = targetRate;
  preview->seamless = !wholeSegment;
  preview->kind = kind;
  static std::atomic<std::uint64_t> nextSerial{0};
  preview->serial = ++nextSerial;

  pluginAuditionReleaseRequested.store(false);
  // One coherent publication for the render thread.
  std::atomic_store(&pluginAuditionClip,
                    AuditionClipPtr(std::move(preview)));
  pluginPreview.restart.store(true);
  pluginPreview.active.store(true);
}

void PitchNetAudioProcessor::stopPluginAudition() {
  // The audio thread writes a short release from the still-published clip and
  // then clears it. Dropping the buffer here would cut the voice at the block
  // edge and click.
  pluginAuditionReleaseRequested.store(true);
  stopPluginPreview();
}

bool PitchNetAudioProcessor::processPluginPreview(
    juce::AudioBuffer<float> &buffer) {
  const int numSamples = buffer.getNumSamples();
  const int numChannels = buffer.getNumChannels();

  // 0.4.1 (V1): short release after a held audition stops.
  if (!pluginPreview.active.load()) {
    if (pluginAuditionReleaseRequested.exchange(false) &&
        pluginAuditionSounding && activePluginAuditionBuffer) {
      buffer.clear();
      const int sourceSamples = activePluginAuditionBuffer->getNumSamples();
      const int sourceChannels = activePluginAuditionBuffer->getNumChannels();
      const int channels = sourceChannels == 1
                               ? numChannels
                               : std::min(numChannels, sourceChannels);
      const int release = std::min(numSamples,
                                   auditionReleaseSamples(hostSampleRate));
      for (int sample = 0; sample < release; ++sample) {
        const float gain = 1.0f - static_cast<float>(sample) /
                                       static_cast<float>(release);
        for (int ch = 0; ch < channels; ++ch) {
          const int sourceChannel =
              auditionSourceChannelForOutput(sourceChannels, ch);
          buffer.setSample(
              ch, sample,
              gain * renderAuditionLoopSample(*activePluginAuditionBuffer,
                                              pluginAuditionCursor,
                                              sourceChannel,
                                              activePluginAuditionSeamless));
        }
        advanceAuditionLoopCursor(*activePluginAuditionBuffer,
                                  pluginAuditionCursor,
                                  activePluginAuditionSeamless);
      }
      pluginAuditionSounding = false;
      activePluginAuditionBuffer.reset();
      previousPluginAuditionBuffer.reset();
      lastPluginAuditionClip.reset();
      std::atomic_store(&pluginAuditionClip, AuditionClipPtr{});
      return true;
    }
    pluginAuditionSounding = false;
    return false;
  }

  // A fresh preview request restarts playback from the start of the range.
  if (pluginPreview.restart.exchange(false))
    pluginPreviewCursor = 0;

  auto audition = std::atomic_load(&pluginAuditionClip);
  if (audition) {
    buffer.clear();
    if (audition != lastPluginAuditionClip) {
      // Only hand off from an audition that is still sounding.
      const bool hasActivePreview = pluginAuditionSounding &&
                                    activePluginAuditionBuffer != nullptr;
      const AuditionKind previousKind =
          lastPluginAuditionClip ? lastPluginAuditionClip->kind
                                 : AuditionKind::None;
      const int previousLength =
          hasActivePreview ? activePluginAuditionBuffer->getNumSamples() : 0;
      previousPluginAuditionBuffer =
          hasActivePreview ? activePluginAuditionBuffer : nullptr;
      previousPluginAuditionCursor = hasActivePreview ? pluginAuditionCursor : 0;
      previousPluginAuditionSeamless = activePluginAuditionSeamless;

      // 0.4.1 (V1): only drag feedback replaced by another drag rendering keeps
      // the repetition point and crossfades. Every other request starts at the
      // first sample with no inherited cursor and no long mix.
      const bool keepDragContinuity =
          hasActivePreview && previousKind == AuditionKind::DraggedSegment &&
          audition->kind == AuditionKind::DraggedSegment;
      activePluginAuditionBuffer =
          std::shared_ptr<const juce::AudioBuffer<float>>(
              audition, &audition->buffer);
      activePluginAuditionSeamless = audition->seamless;
      pluginAuditionCursor =
          keepDragContinuity
              ? auditionStartCursor(previousKind, audition->kind,
                                    previousPluginAuditionCursor,
                                    previousLength,
                                    activePluginAuditionBuffer->getNumSamples())
              : 0;
      pluginAuditionTransitionTotal = 4096;
      pluginAuditionTransitionRemaining =
          keepDragContinuity ? pluginAuditionTransitionTotal : 0;
      pluginAuditionReleaseRemaining = 0;
      lastPluginAuditionClip = audition;
    }

    const int sourceSamples = activePluginAuditionBuffer->getNumSamples();
    const int sourceChannels = activePluginAuditionBuffer->getNumChannels();
    if (sourceSamples <= 0 || sourceChannels <= 0)
      return true;

    // Audition snippets are normally mono. A host still supplies a stereo
    // (or wider) output buffer, so mirror a mono snippet to every output
    // channel; a stereo snippet keeps its L/R pair with one common gain.
    const int channels = sourceChannels == 1
                             ? numChannels
                             : std::min(numChannels, sourceChannels);

    const bool firstBlock = !pluginAuditionSounding;
    for (int sample = 0; sample < numSamples; ++sample) {
      for (int ch = 0; ch < channels; ++ch) {
        const int sourceChannel =
            auditionSourceChannelForOutput(sourceChannels, ch);
        float value = renderAuditionLoopSample(
            *activePluginAuditionBuffer, pluginAuditionCursor, sourceChannel,
            activePluginAuditionSeamless);
        if (pluginAuditionTransitionRemaining > 0 &&
            previousPluginAuditionBuffer &&
            (previousPluginAuditionBuffer->getNumChannels() == 1 ||
             ch < previousPluginAuditionBuffer->getNumChannels())) {
          const int previousSourceChannel =
              auditionSourceChannelForOutput(
                  previousPluginAuditionBuffer->getNumChannels(), ch);
          const float oldValue = renderAuditionLoopSample(
              *previousPluginAuditionBuffer, previousPluginAuditionCursor,
              previousSourceChannel, previousPluginAuditionSeamless);
          const float t = 1.0f - static_cast<float>(pluginAuditionTransitionRemaining) /
                                      static_cast<float>(pluginAuditionTransitionTotal);
          value = oldValue * std::cos(t * juce::MathConstants<float>::halfPi) +
                  value * std::sin(t * juce::MathConstants<float>::halfPi);
        }
        buffer.setSample(ch, sample, value);
      }
      advanceAuditionLoopCursor(*activePluginAuditionBuffer,
                                pluginAuditionCursor,
                                activePluginAuditionSeamless);
      if (pluginAuditionTransitionRemaining > 0 && previousPluginAuditionBuffer)
        advanceAuditionLoopCursor(*previousPluginAuditionBuffer,
                                  previousPluginAuditionCursor,
                                  previousPluginAuditionSeamless);
      if (pluginAuditionTransitionRemaining > 0)
        --pluginAuditionTransitionRemaining;
    }
    // Short attack on the first block of a new request, so a steady tone has
    // clean edges without a per-loop fade.
    if (firstBlock) {
      const int attack =
          std::min(numSamples, auditionReleaseSamples(hostSampleRate));
      buffer.applyGainRamp(0, attack, 0.0f, 1.0f);
    }
    pluginAuditionSounding = true;
    return true;
  }
  pluginAuditionSounding = false;

  if (!realtimeProcessor.isReady())
    return false;

  const double sr = hostSampleRate > 0.0 ? hostSampleRate : 44100.0;
  const auto startSample = static_cast<juce::int64>(
      std::llround(pluginPreview.startSeconds.load() * sr));
  const auto endSample = static_cast<juce::int64>(
      std::llround(pluginPreview.endSeconds.load() * sr));
  const juce::int64 total = endSample - startSample;

  // Active but nothing (more) to play: hold silence until re-triggered or
  // stopped. This mirrors the ARA editor renderer's play-once behaviour.
  buffer.clear();
  if (total <= 0 || pluginPreviewCursor >= total)
    return true;

  // Read the synthesized timeline at the absolute preview position. isPlaying
  // is false so the realtime processor treats this as a one-shot render and
  // does not disturb its streaming cursor.
  const juce::int64 readStart = startSample + pluginPreviewCursor;
  juce::AudioPlayHead::PositionInfo pos;
  pos.setTimeInSamples(readStart);
  pos.setTimeInSeconds(static_cast<double>(readStart) / sr);
  pos.setIsPlaying(false);

  juce::AudioBuffer<float> silentInput(numChannels, numSamples);
  silentInput.clear();
  juce::AudioBuffer<float> rendered(numChannels, numSamples);
  rendered.clear();
  if (!realtimeProcessor.processBlock(silentInput, rendered, &pos))
    return true; // not ready / no data -> silence

  const int toCopy = static_cast<int>(
      std::min<juce::int64>(numSamples, total - pluginPreviewCursor));
  for (int ch = 0; ch < numChannels; ++ch)
    buffer.copyFrom(ch, 0, rendered, ch, 0, toCopy);

  pluginPreviewCursor += toCopy;
  return true;
}
