// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "../../JuceHeader.h"
#include "../../Utils/Core/ImmutableSnapshot.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>

// V4 (D-404): the ARA editor preview used to be rendered *inside* the render
// callback (renderPreviewBuffer): it allocated a buffer, read the host's audio
// source through an ARA reader, resampled with a per-block LagrangeInterpolator
// and built a second input buffer. Now the model thread prepares the whole
// preview and publishes it here; the callback only adopts the publication for
// its generation and copies numSamples.
//
// The class has no ARA dependency, so its render half is tested directly
// (tests/V4PreviewTests.cpp) without linking the plug-in.
namespace ara_preview {

struct Payload {
  std::uint32_t generation = 0;
  std::shared_ptr<const juce::AudioBuffer<float>> audio;
};

class Player {
public:
  static constexpr size_t kRetainedPayloads = 3;
  // Writer-side retention: the audio thread may still hold a preview it adopted
  // while later publications retire it. Keeping the last few payloads alive
  // means the audio thread never destroys one.
  static constexpr size_t kKeepAlive = 8;

  // Message thread (prepareToPlay / releaseResources): drop everything.
  void reset() {
    slot.clear();
    for (auto &payload : keepAlive)
      payload.reset();
    nextKeepAlive = 0;
    active.reset();
    activeGeneration = 0;
    cursor = 0;
  }

  // Message thread: publish a fully prepared preview. A null `audio` publishes
  // "this generation has nothing to play" (preparation failed); the audio path
  // then stays silent until a later publication for the same generation.
  void publish(std::uint32_t generation,
               std::shared_ptr<const juce::AudioBuffer<float>> audio) {
    auto payload = std::make_shared<const Payload>(
        Payload{generation, std::move(audio)});
    keepAlive[nextKeepAlive] = payload;
    nextKeepAlive = (nextKeepAlive + 1) % keepAlive.size();
    slot.publish(std::move(payload));
  }

  // Message thread: is there a publication for this generation?
  bool hasPublication(std::uint32_t generation) const noexcept {
    const auto *payload = slot.loadForAudio();
    return payload != nullptr && payload->generation == generation &&
           payload->audio != nullptr;
  }

  // Audio thread: adopt the publication for `generation` once. Restarts the play
  // cursor only when the generation changes. Returns true when audio was
  // adopted (or is already playing) for that generation.
  bool tryAdopt(std::uint32_t generation) noexcept {
    if (active != nullptr && activeGeneration == generation)
      return true;

    const auto *payload = slot.loadForAudio();
    if (payload == nullptr || payload->generation != generation)
      return false;

    active = payload->audio;
    activeGeneration = generation;
    cursor = 0;
    return active != nullptr;
  }

  // Audio thread: write the pending part of the preview into the host buffer.
  // Returns true when it wrote audio; a finished preview reports false and the
  // buffer is left silent.
  bool render(juce::AudioBuffer<float> &buffer) noexcept {
    buffer.clear();
    if (active == nullptr)
      return false;

    const int samples = active->getNumSamples();
    if (cursor >= samples)
      return false;

    const int toCopy = std::min(buffer.getNumSamples(), samples - cursor);
    const int sourceChannels = active->getNumChannels();
    if (sourceChannels <= 0 || buffer.getNumChannels() <= 0)
      return false;

    const int channels = sourceChannels == 1
                             ? buffer.getNumChannels()
                             : std::min(buffer.getNumChannels(), sourceChannels);
    for (int ch = 0; ch < channels; ++ch) {
      const int sourceChannel = sourceChannels == 1 ? 0 : ch;
      buffer.copyFrom(ch, 0, *active, sourceChannel, cursor, toCopy);
    }
    cursor += toCopy;
    return true;
  }

  // Message thread diagnostics.
  bool hasActivePreview() const noexcept { return active != nullptr; }

private:
  snapshot_publication::SnapshotSlot<Payload> slot;
  std::array<std::shared_ptr<const Payload>, kKeepAlive> keepAlive;
  size_t nextKeepAlive = 0;

  // Audio thread only. `active` is a shared_ptr because the preview plays across
  // many blocks; the writer's keepAlive ring holds the payload, so releasing it
  // here is not the last reference in normal operation.
  std::shared_ptr<const juce::AudioBuffer<float>> active;
  std::uint32_t activeGeneration = 0;
  int cursor = 0;
};

} // namespace ara_preview
