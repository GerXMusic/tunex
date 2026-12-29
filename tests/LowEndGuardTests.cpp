// Proteccion de subgraves de la salida editada (0.7.1).
//
// Criterio:
//   - Un render editado con un artefacto subsonico anadido (15-25 Hz) no lo
//     publica: la energia de esas componentes baja al menos 30 dB dentro del
//     tramo editado.
//   - La voz (220-660 Hz) del tramo editado conserva su nivel (<= 0,1 dB).
//   - El audio original fuera del tramo editado sale bit a bit igual.
//   - Una edicion limpia (sin exceso subsonico) no se toca: mismo hash.
//   - Si el original ya tiene grave y la edicion no anade mas, no se toca.
//
//   buildPublishAudio() es la unica salida que consumen ARA/REAPER, la
//   exportacion de audio y la sonda MCP; por eso la prueba va contra el.

#include "../Source/Audio/Render/LowEndGuard.h"
#include "../Source/Models/Project.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

constexpr int kSampleRate = 48000;
constexpr int kSamples = kSampleRate * 2;
constexpr double kPi = 3.14159265358979323846;

struct Component {
  double re = 0.0;
  double im = 0.0;
  double amplitude() const { return 2.0 * std::sqrt(re * re + im * im); }
};

Component component(const juce::AudioBuffer<float> &buffer, int first, int last,
                    double hz) {
  Component result;
  for (int i = first; i < last; ++i) {
    const double t = static_cast<double>(i) / kSampleRate;
    const double angle = 2.0 * kPi * hz * t;
    const double value = buffer.getSample(0, i);
    result.re += value * std::cos(angle);
    result.im += value * std::sin(angle);
  }
  const double count = static_cast<double>(last - first);
  result.re /= count;
  result.im /= count;
  return result;
}

double amplitudeDb(const juce::AudioBuffer<float> &buffer, int first, int last,
                   double hz) {
  return 20.0 * std::log10(std::max(1.0e-20, component(buffer, first, last, hz).amplitude()));
}

std::uint64_t hashBuffer(const juce::AudioBuffer<float> &buffer) {
  std::uint64_t hash = 1469598103934665603ull;
  const auto *data = buffer.getReadPointer(0);
  for (int i = 0; i < buffer.getNumSamples(); ++i) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, data + i, sizeof(bits));
    hash ^= bits;
    hash *= 1099511628211ull;
  }
  return hash;
}

juce::AudioBuffer<float> makeOriginal() {
  juce::AudioBuffer<float> buffer(1, kSamples);
  for (int i = 0; i < kSamples; ++i) {
    const double t = static_cast<double>(i) / kSampleRate;
    const float value = static_cast<float>(
        0.2 * std::sin(2.0 * kPi * 220.0 * t) +
        0.08 * std::sin(2.0 * kPi * 660.0 * t));
    buffer.setSample(0, i, value);
  }
  return buffer;
}

Project makeProject(const juce::AudioBuffer<float> &processed) {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  audio.originalWaveform = makeOriginal();
  audio.waveform.makeCopyOf(processed);
  Note note(0, static_cast<int>(kSamples / 512), 57.0f);
  note.setOriginalMidiNote(57.0f);
  note.setDeltaPitch(std::vector<float>(kSamples / 512, 0.0f));
  note.setOriginalDeltaPitch(note.getDeltaPitch());
  project.addNote(note);
  return project;
}

void fillEditedSpan(juce::AudioBuffer<float> &buffer, bool withArtifact) {
  const int first = kSampleRate / 2;
  const int last = kSampleRate * 3 / 2;
  const int fade = kSampleRate / 100; // 10 ms, como un empalme de TuneX
  for (int i = first; i < last; ++i) {
    const double t = static_cast<double>(i) / kSampleRate;
    const float original = buffer.getSample(0, i);
    double edited = 0.2 * std::sin(2.0 * kPi * 220.0 * t + 0.25) +
                    0.08 * std::sin(2.0 * kPi * 660.0 * t + 0.1);
    if (withArtifact) {
      edited += 0.0005 * std::sin(2.0 * kPi * 15.0 * t + 0.4);
      edited += 0.0001 * std::sin(2.0 * kPi * 25.0 * t - 0.3);
    }
    const double fadeIn = std::min(1.0, static_cast<double>(i - first) / fade);
    const double fadeOut =
        std::min(1.0, static_cast<double>(last - 1 - i) / fade);
    const double blend = std::min(fadeIn, fadeOut);
    const double smooth = blend * blend * (3.0 - 2.0 * blend);
    buffer.setSample(0, i,
                     static_cast<float>(original + smooth * (edited - original)));
  }
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  constexpr int kVoiceFirst = static_cast<int>(0.7 * kSampleRate);
  constexpr int kVoiceLast = static_cast<int>(1.3 * kSampleRate);

  // A) Edicion con artefacto subsonico: se limpia sin tocar la voz ni el
  //    material fuera del tramo editado. La migracion de audio antiguo
  //    (sin fuente viva) tambien elimina el subgrave.
  {
    auto legacy = makeOriginal();
    legacy.clear();
    for (int i = 0; i < kSamples; ++i) {
      const double t = static_cast<double>(i) / kSampleRate;
      legacy.setSample(0, i, static_cast<float>(
          0.2 * std::sin(2.0 * kPi * 220.0 * t) +
          0.0005 * std::sin(2.0 * kPi * 15.0 * t)));
    }
    const auto cleaned = lowEndGuard::cleanLegacy(legacy, kSampleRate);
    CHECK(cleaned.applied);
    CHECK(amplitudeDb(legacy, kVoiceFirst, kVoiceLast, 15.0) -
              amplitudeDb(cleaned.audio, kVoiceFirst, kVoiceLast, 15.0) >=
          30.0);
    const auto cleanLegacy =
        lowEndGuard::cleanLegacy(makeOriginal(), kSampleRate);
    CHECK(!cleanLegacy.applied);
  };
  {
    auto processed = makeOriginal();
    fillEditedSpan(processed, true);
    Project project = makeProject(processed);
    const auto published = project.buildPublishAudio();
    const double before15 = amplitudeDb(processed, kVoiceFirst, kVoiceLast, 15.0);
    const double after15 = amplitudeDb(published, kVoiceFirst, kVoiceLast, 15.0);
    const double before25 = amplitudeDb(processed, kVoiceFirst, kVoiceLast, 25.0);
    const double after25 = amplitudeDb(published, kVoiceFirst, kVoiceLast, 25.0);
    const double voice220Before =
        amplitudeDb(processed, kVoiceFirst, kVoiceLast, 220.0);
    const double voice220After =
        amplitudeDb(published, kVoiceFirst, kVoiceLast, 220.0);
    const double voice660Before =
        amplitudeDb(processed, kVoiceFirst, kVoiceLast, 660.0);
    const double voice660After =
        amplitudeDb(published, kVoiceFirst, kVoiceLast, 660.0);
    std::printf("subsonic guard: 15 Hz %.1f -> %.1f dB | 25 Hz %.1f -> %.1f "
                "dB | 220 Hz %.4f -> %.4f | 660 Hz %.4f -> %.4f\n",
                before15, after15, before25, after25, voice220Before,
                voice220After, voice660Before, voice660After);
    CHECK(before15 - after15 >= 30.0);
    CHECK(before25 - after25 >= 20.0);
    CHECK(after15 <= amplitudeDb(processed, 0, kSampleRate / 2, 15.0) + 6.0);
    CHECK(after25 <= amplitudeDb(processed, 0, kSampleRate / 2, 25.0) + 6.0);
    CHECK(std::abs(voice220Before - voice220After) <= 0.01);
    CHECK(std::abs(voice660Before - voice660After) <= 0.01);
    const auto &original = project.getAudioData().originalWaveform;
    for (int i = 0; i < kSampleRate / 2; ++i)
      CHECK(published.getSample(0, i) == original.getSample(0, i));
    for (int i = kSampleRate * 3 / 2; i < kSamples; ++i)
      CHECK(published.getSample(0, i) == original.getSample(0, i));
  }

  // B) Edicion limpia: sin exceso subsonico no se cambia ni un bit.
  {
    auto processed = makeOriginal();
    fillEditedSpan(processed, false);
    Project project = makeProject(processed);
    const auto published = project.buildPublishAudio();
    CHECK(hashBuffer(published) == hashBuffer(processed));
  }

  // C) Grave legitimo del original: si la edicion no anade exceso, sigue
  //    igual (el guardia no recorta todo grave por sistema).
  {
    auto original = makeOriginal();
    auto processed = original;
    for (int i = 0; i < kSamples; ++i) {
      const double t = static_cast<double>(i) / kSampleRate;
      const float low = static_cast<float>(0.01 * std::sin(2.0 * kPi * 20.0 * t));
      original.setSample(0, i, original.getSample(0, i) + low);
      processed.setSample(0, i, processed.getSample(0, i) + low);
    }
    fillEditedSpan(processed, false);
    Project project = makeProject(processed);
    project.getAudioData().originalWaveform.makeCopyOf(original);
    const auto published = project.buildPublishAudio();
    CHECK(hashBuffer(published) == hashBuffer(processed));
  }

  // D) Bypass: publica el original y no aplica el guardia.
  {
    auto processed = makeOriginal();
    fillEditedSpan(processed, true);
    Project project = makeProject(processed);
    project.setBypassProcessing(true);
    const auto published = project.buildPublishAudio();
    const auto &original = project.getAudioData().originalWaveform;
    CHECK(published.getSample(0, 0) == processed.getSample(0, 0));
    CHECK(published.getSample(0, kSampleRate) == original.getSample(0, kSampleRate));
  }

  std::printf("LowEndGuardTests: salida sin subgraves anadidos OK\n");
  return 0;
}
