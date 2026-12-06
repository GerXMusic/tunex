// D-450 (0.4.5): the note drawing obeys the source span and the voiced mask.
//
// Two layers are checked here:
//  - the real NoteRenderer paints a sibilant run as vertical lines (not as the
//    normal vowel envelope), on a synthetic note with a half voiced / half
//    unvoiced (high-ZCR) waveform;
//  - PitchCurveRenderer::isFrameVisible cuts the main curve on unvoiced frames,
//    like the bypass curve, and the wiring in both sources is present.
#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRoll/CoordinateMapper.h"
#include "../Source/UI/PianoRoll/NoteRenderer.h"
#include "../Source/UI/PianoRoll/PitchCurveRenderer.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <cmath>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace
{
std::string readFile(const std::string &path)
{
  std::ifstream file(path);
  std::ostringstream out;
  out << file.rdbuf();
  return out.str();
}

constexpr int kFrames = 86; // 86 * 512 / 44100 ~= 1 s
constexpr int kSamples = kFrames * HOP_SIZE;

Project makeSibilantProject()
{
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.waveform.setSize(1, kSamples);
  float *samples = audio.waveform.getWritePointer(0);

  const int half = kSamples / 2;
  for (int i = 0; i < half; ++i)
    samples[i] = 0.3f * static_cast<float>(
                            std::sin(2.0 * 3.14159265358979323846 * 220.0 *
                                     static_cast<double>(i) / SAMPLE_RATE));

  std::mt19937 generator(450);
  std::uniform_real_distribution<float> noise(-0.15f, 0.15f);
  for (int i = half; i < kSamples; ++i)
    samples[i] = noise(generator);

  audio.f0.assign(kFrames, 220.0f);
  audio.voicedMask.assign(kFrames, false);
  for (int frame = 0; frame < kFrames / 2; ++frame)
    audio.voicedMask[static_cast<size_t>(frame)] = true;

  project.addNote(Note(0, kFrames, 60.0f));
  return project;
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI juceInitialiser;

  // --- PitchCurveRenderer: no F0 on unvoiced/silent frames ----------------
  CHECK(PitchCurveRenderer::isFrameVisible(true, 60.0f));
  CHECK(!PitchCurveRenderer::isFrameVisible(false, 60.0f));
  CHECK(!PitchCurveRenderer::isFrameVisible(true, 0.0f));
  CHECK(!PitchCurveRenderer::isFrameVisible(false, 0.0f));

  // --- Wiring: source span and mask checks exist in the real sources ------
  {
    const std::string noteSource =
        readFile(std::string(PITCHNET_SOURCE_DIR) + "/UI/PianoRoll/NoteRenderer.cpp");
    CHECK(!noteSource.empty());
    CHECK(noteSource.find("note.getSrcStartFrame()") != std::string::npos);
    CHECK(noteSource.find("classifyPoint(") != std::string::npos);
    CHECK(noteSource.find("sibilantBands") != std::string::npos);
    const auto sampleWindow =
        noteSource.find("const float sampleStartFrame");
    CHECK(sampleWindow != std::string::npos);
    CHECK(noteSource.substr(sampleWindow, 240).find("getSrcStartFrame()") !=
          std::string::npos);

    const std::string curveSource =
        readFile(std::string(PITCHNET_SOURCE_DIR) +
                 "/UI/PianoRoll/PitchCurveRenderer.cpp");
    CHECK(curveSource.find("isFrameVisible(voicedFrame, finalMidi)") !=
          std::string::npos);
    CHECK(curveSource.find("audioData.voicedMask") != std::string::npos);
  }

  // --- NoteRenderer: the sibilant half is drawn as vertical lines ---------
  {
    auto project = makeSibilantProject();
    CoordinateMapper mapper;
    mapper.setPixelsPerSecond(300.0f);
    mapper.setPixelsPerSemitone(16.0f);
    mapper.setScrollX(0.0);

    NoteRenderer renderer;
    renderer.setCoordinateMapper(&mapper);
    renderer.setProject(&project);
    renderer.setNoteColours(juce::Colours::white, juce::Colours::white);
    renderer.setSelectionDecoration(false);

    juce::Image image(juce::Image::ARGB, 340, 500, true);
    struct Canvas : juce::Component
    {
      NoteRenderer *renderer = nullptr;
      void paint(juce::Graphics &g) override
      {
        g.fillAll(juce::Colours::black);
        if (renderer != nullptr)
          renderer->draw(g, NoteRenderer::Pass::Body, false, getWidth());
      }
    } canvas;
    canvas.renderer = &renderer;
    canvas.setSize(340, 500);
    image = canvas.createComponentSnapshot(canvas.getLocalBounds(), true, 1.0f);
    const int noteY = static_cast<int>(MAX_MIDI_NOTE - 60) *
                      static_cast<int>(mapper.getPixelsPerSemitone());
    const int centreRow = noteY + 8;
    // getBrightness() is HSB brightness (max channel): the hatch is ~0.51 over
    // white, so 0.75 separates it from the envelope fill without a false red.
    auto darkPixels = [&](int firstX, int lastX)
    {
      int count = 0;
      for (int x = firstX; x <= lastX; ++x)
        if (image.getPixelAt(x, centreRow).getBrightness() < 0.75f)
          ++count;
      return count;
    };

    const int voicedDark = darkPixels(10, 140);
    const int sibilantDark = darkPixels(165, 290);
    CHECK(voicedDark <= 2);       // normal half: white envelope fill
    CHECK(sibilantDark >= 20);    // vertical lines every 2.5 px
    CHECK(sibilantDark > voicedDark + 15);
  }

  std::cout << "Note visual style tests passed\n";
  return 0;
}
