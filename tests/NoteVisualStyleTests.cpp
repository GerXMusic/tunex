// D-452 (0.4.7): the note body is the real sample waveform, not an invented
// envelope. The checks here measure what the user saw: amplitude edits must
// change the height, silence must stay flat and F0 needs voice + observation.
#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRoll/CoordinateMapper.h"
#include "../Source/UI/PianoRoll/NoteRenderer.h"
#include "../Source/UI/PianoRoll/PitchCurveRenderer.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace
{
constexpr int kFrames = 86; // ~1 s
constexpr int kSamples = kFrames * HOP_SIZE;

std::string readFile(const std::string &path)
{
  std::ifstream file(path);
  std::ostringstream out;
  out << file.rdbuf();
  return out.str();
}

Project makeProject(float amplitude, bool silentSecondHalf)
{
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.waveform.setSize(1, kSamples);
  float *samples = audio.waveform.getWritePointer(0);
  const int half = kSamples / 2;
  for (int i = 0; i < kSamples; ++i)
  {
    if (silentSecondHalf && i >= half)
      samples[i] = 0.0f;
    else
      samples[i] = amplitude * static_cast<float>(
                                     std::sin(2.0 * 3.14159265358979323846 * 220.0 *
                                              static_cast<double>(i) / SAMPLE_RATE));
  }

  audio.f0.assign(kFrames, 220.0f);
  audio.rawF0.assign(kFrames, 220.0f);
  audio.voicedMask.assign(kFrames, true);
  project.addNote(Note(0, kFrames, 60.0f));
  return project;
}

struct Canvas : juce::Component
{
  NoteRenderer *renderer = nullptr;
  void paint(juce::Graphics &g) override
  {
    g.fillAll(juce::Colours::black);
    if (renderer != nullptr)
      renderer->draw(g, NoteRenderer::Pass::Body, false, getWidth());
  }
};

juce::Image render(Project &project)
{
  CoordinateMapper mapper;
  mapper.setPixelsPerSecond(300.0f);
  mapper.setPixelsPerSemitone(16.0f);
  mapper.setScrollX(0.0);

  NoteRenderer renderer;
  renderer.setCoordinateMapper(&mapper);
  renderer.setProject(&project);
  renderer.setNoteColours(juce::Colours::white, juce::Colours::white);
  renderer.setSelectionDecoration(false);

  Canvas canvas;
  canvas.renderer = &renderer;
  canvas.setSize(340, 500);
  return canvas.createComponentSnapshot(canvas.getLocalBounds(), true, 1.0f);
}

constexpr int kNoteY = (89 - 60) * 16; // MAX_MIDI_NOTE - midi 60
constexpr int kCentreRow = kNoteY + 8;

int topNonBlack(const juce::Image &image, int centreX)
{
  for (int y = 455; y <= 490; ++y)
    for (int x = centreX - 3; x <= centreX + 3; ++x)
      if (image.getPixelAt(x, y).getBrightness() > 0.3f)
        return y;
  return 999;
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI juceInitialiser;

  // --- F0 needs both voice and a real detector observation ----------------
  CHECK(PitchCurveRenderer::isFrameVisible(true, true, 60.0f));
  CHECK(!PitchCurveRenderer::isFrameVisible(true, false, 60.0f));
  CHECK(!PitchCurveRenderer::isFrameVisible(false, true, 60.0f));
  CHECK(!PitchCurveRenderer::isFrameVisible(true, true, 0.0f));

  // --- Amplitude edits change the drawn height -----------------------------
  {
    auto project = makeProject(0.3f, false);
    auto image = render(project);
    const int loudTop = topNonBlack(image, 100);

    project.getNotes()[0].setVolumeDb(-12.0f);
    image = render(project);
    const int quietTop = topNonBlack(image, 100);

    CHECK(loudTop < 999);
    CHECK(quietTop < 999);
    CHECK(quietTop >= loudTop + 2); // -12 dB is visibly lower, not normalised
  }

  // --- Silence is a flat line, not a blob ---------------------------------
  {
    auto project = makeProject(0.3f, true);
    const auto image = render(project);
    const int loudTop = topNonBlack(image, 50);
    const int silentTop = topNonBlack(image, 250);
    CHECK(loudTop < 999);
    // A zero-height path may not paint a line at all (pure silence) or leave a
    // one-pixel centre line. Both are honest; a blob is not.
    CHECK(silentTop == 999 || silentTop >= loudTop + 2);
    CHECK(silentTop == 999 || std::abs(silentTop - kCentreRow) <= 1);
  }

  // --- The old invented envelope / sibilant style is gone ------------------
  {
    const std::string noteSource =
        readFile(std::string(PITCHNET_SOURCE_DIR) + "/UI/PianoRoll/NoteRenderer.cpp");
    CHECK(!noteSource.empty());
    CHECK(noteSource.find("VisualWaveformPeaks::build") != std::string::npos);
    CHECK(noteSource.find("noteVolumeGain(note)") != std::string::npos);
    CHECK(noteSource.find("sibilantLines") == std::string::npos);
    CHECK(noteSource.find("SibilantLine") == std::string::npos);
    CHECK(noteSource.find("SilenceGate") == std::string::npos);
    CHECK(noteSource.find("classifyPoint") == std::string::npos);

    const std::string curveSource =
        readFile(std::string(PITCHNET_SOURCE_DIR) +
                 "/UI/PianoRoll/PitchCurveRenderer.cpp");
    CHECK(curveSource.find("observedFrame") != std::string::npos);
  }

  std::cout << "Note visual style tests passed\n";
  return 0;
}
