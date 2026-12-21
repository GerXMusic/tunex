// 0.5.21 (V1/V2): el Pitch Offset global desplaza por igual los blobs y la
// curva F0 del piano roll, y las conversiones de edicion descuentan el offset
// una sola vez. El modelo de notas, la persistencia y la F0 objetivo no
// cambian.
//
// Criterios escritos ANTES de medir:
//   - Proyecto sintetico con nota estable (MIDI 60), F0 real, voz, energia y
//     frames no vacios.
//   - Se mide por la ruta real de dibujo (snapshot de PianoRollComponent):
//     centro del blob azul y centro de la curva blanca en el frame central.
//   - 0 -> -12 -> +12 -> +3.25 -> 0: blob y curva se mueven juntos dentro de
//     1 px y siguen el desplazamiento visible esperado (-offset * px/st).
//   - Clic en la fila visible selecciona; arrastre relativo +2 st cambia el
//     modelo en +2 st; undo lo restaura. Destino absoluto con snap a semitono
//     descuenta el offset una vez.
//   - El lapiz no resta dos veces el offset.
//   - Bypass con offset activo muestra la fuente (identico a offset 0).
//   - Item vecino cacheado y pinned se invalidan al cambiar el offset, sin
//     republicar previews ni reabrir el editor.
//   - La nota guardada y la F0 objetivo para el mismo estado quedan iguales.

#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Domain/ScaleUtils.h"
#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRoll/OverviewPanel.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Utils/Core/Constants.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace {

constexpr int kSampleRate = 48000;
constexpr int kHop = HOP_SIZE;
constexpr int kTotalFrames = 240;
constexpr int kNoteStart = 50;
constexpr int kNoteEnd = 150;
constexpr int kProbeFrame = 100;
constexpr float kMidi = 60.0f;

float midiHz(float midi) {
  return 440.0f * std::pow(2.0f, (midi - 69.0f) / 12.0f);
}

Project makeProject() {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  juce::AudioBuffer<float> buffer(1, kTotalFrames * kHop);
  double phase = 0.0;
  for (int i = 0; i < buffer.getNumSamples(); ++i) {
    const int frame = i / kHop;
    float value = 0.0f;
    if (frame >= kNoteStart && frame < kNoteEnd) {
      phase += 2.0 * 3.14159265358979323846 * midiHz(kMidi) / kSampleRate;
      value = 0.3f * static_cast<float>(std::sin(phase));
    } else {
      phase = 0.0;
    }
    buffer.setSample(0, i, value);
  }
  audio.originalWaveform.makeCopyOf(buffer);
  audio.waveform.makeCopyOf(buffer);
  audio.melSpectrogram.assign(static_cast<size_t>(kTotalFrames),
                              std::vector<float>(NUM_MELS, 1.0f));
  audio.denseF0.assign(static_cast<size_t>(kTotalFrames), 0.0f);
  audio.rawF0.assign(static_cast<size_t>(kTotalFrames), 0.0f);
  audio.cleanedF0.assign(static_cast<size_t>(kTotalFrames), 0.0f);
  audio.voicedMask.assign(static_cast<size_t>(kTotalFrames), false);
  for (int f = kNoteStart; f < kNoteEnd; ++f) {
    audio.voicedMask[static_cast<size_t>(f)] = true;
    audio.denseF0[static_cast<size_t>(f)] = midiHz(kMidi);
    audio.rawF0[static_cast<size_t>(f)] = midiHz(kMidi);
    audio.cleanedF0[static_cast<size_t>(f)] = midiHz(kMidi);
  }
  Note note(kNoteStart, kNoteEnd, kMidi);
  note.setSrcStartFrame(kNoteStart);
  note.setSrcEndFrame(kNoteEnd);
  note.setOriginalMidiNote(kMidi);
  note.setDeltaPitch(std::vector<float>(kNoteEnd - kNoteStart, 0.0f));
  note.setOriginalDeltaPitch(note.getDeltaPitch());
  project.addNote(note);
  PitchCurveProcessor::rebuildBaseFromNotes(project);
  return project;
}

Project makeEmptyProject() {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  audio.waveform.setSize(1, kTotalFrames * kHop);
  audio.originalWaveform.setSize(1, kTotalFrames * kHop);
  audio.melSpectrogram.assign(static_cast<size_t>(kTotalFrames),
                              std::vector<float>(NUM_MELS, 1.0f));
  audio.f0.assign(static_cast<size_t>(kTotalFrames), 0.0f);
  audio.denseF0.assign(static_cast<size_t>(kTotalFrames), 0.0f);
  audio.voicedMask.assign(static_cast<size_t>(kTotalFrames), false);
  return project;
}

struct Measured {
  bool blobFound = false;
  bool curveFound = false;
  float blobCentreY = -1.0f;
  float curveCentreY = -1.0f;
};

bool isBlobPixel(juce::Colour c) {
  return c.getBlue() > 70 && c.getBlue() > c.getRed() + 25 &&
         c.getBlue() >= c.getGreen();
}

bool isCurvePixel(juce::Colour c) {
  return c.getRed() > 200 && c.getGreen() > 200 && c.getBlue() > 200;
}

Measured measure(PianoRollComponent &roll, int probeFrame = kProbeFrame,
                 bool verbose = false) {
  Measured result;
  const auto image =
      roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f);
  const int x = static_cast<int>(std::lround(
      PianoRollComponent::pianoKeysWidth +
      framesToSeconds(probeFrame) * roll.getPixelsPerSecond() -
      roll.getScrollX()));

  int blobTop = 1000000;
  int blobBottom = -1;
  int curveTop = 1000000;
  int curveBottom = -1;
  double curveSum = 0.0;
  int curveCount = 0;
  for (int y = PianoRollComponent::headerHeight; y < image.getHeight(); ++y) {
    const auto colour = image.getPixelAt(x, y);
    if (isBlobPixel(colour)) {
      blobTop = std::min(blobTop, y);
      blobBottom = std::max(blobBottom, y);
    }
    if (isCurvePixel(colour)) {
      curveTop = std::min(curveTop, y);
      curveBottom = std::max(curveBottom, y);
      curveSum += static_cast<double>(y);
      ++curveCount;
    }
  }
  if (blobBottom >= blobTop) {
    result.blobFound = true;
    result.blobCentreY = 0.5f * static_cast<float>(blobTop + blobBottom);
  }
  if (curveCount > 0) {
    result.curveFound = true;
    result.curveCentreY = static_cast<float>(curveSum / curveCount);
  }
  if (verbose)
    std::printf("x=%d blob=%d..%d (centro %.2f) curva=%d..%d (centro %.2f)\n",
                x, blobTop, blobBottom, result.blobCentreY, curveTop,
                curveBottom, result.curveCentreY);
  return result;
}

juce::MouseEvent makeEvent(const juce::Component &c, juce::Point<float> at,
                           juce::ModifierKeys mods, int clicks = 1,
                           bool dragged = false) {
  static auto source = juce::Desktop::getInstance().getMainMouseSource();
  return juce::MouseEvent(source, at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                          const_cast<juce::Component *>(&c),
                          const_cast<juce::Component *>(&c),
                          juce::Time::getCurrentTime(), at,
                          juce::Time::getCurrentTime(), clicks, dragged);
}

float screenYForVisibleMidi(const PianoRollComponent &roll, float visibleMidi) {
  return static_cast<float>(PianoRollComponent::headerHeight) +
         (MAX_MIDI_NOTE - visibleMidi) * roll.getPixelsPerSemitone() +
         roll.getPixelsPerSemitone() * 0.5f -
         static_cast<float>(roll.getScrollY());
}

float screenXForFrame(const PianoRollComponent &roll, int frame) {
  return static_cast<float>(PianoRollComponent::pianoKeysWidth) +
         framesToSeconds(frame) * roll.getPixelsPerSecond() -
         static_cast<float>(roll.getScrollX());
}

void clickAt(PianoRollComponent &roll, juce::Point<float> at) {
  const auto mods = juce::ModifierKeys::leftButtonModifier;
  roll.mouseDown(makeEvent(roll, at, mods, 1));
  roll.mouseUp(makeEvent(roll, at, mods, 1));
}

void dragBySemitones(PianoRollComponent &roll, juce::Point<float> start,
                     float semitones) {
  const auto mods = juce::ModifierKeys::leftButtonModifier;
  const juce::Point<float> end{
      start.x, start.y - semitones * roll.getPixelsPerSemitone()};
  roll.mouseDown(makeEvent(roll, start, mods, 1));
  roll.mouseDrag(makeEvent(
      roll, start + juce::Point<float>(0.0f, -std::min(3.0f, semitones *
          roll.getPixelsPerSemitone())), mods, 1, true));
  roll.mouseDrag(makeEvent(roll, end, mods, 1, true));
  roll.mouseUp(makeEvent(roll, end, mods, 1));
}

int changedPixels(const juce::Image &a, const juce::Image &b) {
  int changed = 0;
  for (int y = 0; y < std::min(a.getHeight(), b.getHeight()); ++y)
    for (int x = 0; x < std::min(a.getWidth(), b.getWidth()); ++x)
      if (a.getPixelAt(x, y) != b.getPixelAt(x, y))
        ++changed;
  return changed;
}

int maxChannelDiff(const juce::Image &a, const juce::Image &b) {
  if (a.getWidth() != b.getWidth() || a.getHeight() != b.getHeight())
    return 1000000;
  int worst = 0;
  for (int y = 0; y < a.getHeight(); ++y)
    for (int x = 0; x < a.getWidth(); ++x) {
      const auto ca = a.getPixelAt(x, y);
      const auto cb = b.getPixelAt(x, y);
      worst = std::max(worst, std::abs(ca.getRed() - cb.getRed()));
      worst = std::max(worst, std::abs(ca.getGreen() - cb.getGreen()));
      worst = std::max(worst, std::abs(ca.getBlue() - cb.getBlue()));
      worst = std::max(worst, std::abs(ca.getAlpha() - cb.getAlpha()));
    }
  return worst;
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  std::setvbuf(stdout, nullptr, _IONBF, 0);

  // ---- Offset sequence on a flat note: blob and curve move together -------
  {
    Project project = makeProject();
    PianoRollComponent roll;
    roll.setSize(900, 520);
    roll.setProject(&project);
    roll.setPixelsPerSecond(100.0f);
    roll.fitPitchRangeToView(34.0f, 78.0f);
    roll.setScrollX(0.0);
    const float pps = roll.getPixelsPerSemitone();
    std::printf("pixelsPerSemitone=%.3f\n", pps);

    project.setGlobalPitchOffset(0.0f);
    const Measured base = measure(roll, kProbeFrame, true);
    CHECK(base.blobFound);
    CHECK(base.curveFound);
    const float diff0 = base.curveCentreY - base.blobCentreY;
    std::printf("offset=0 st: curva - blob = %.2f px (lim 1 px)\n", diff0);
    CHECK(std::abs(diff0) <= 1.0f);

    const float offsets[] = {-12.0f, 12.0f, 3.25f, 0.0f};
    for (float offset : offsets) {
      project.setGlobalPitchOffset(offset);
      roll.notifyGlobalPitchOffsetChanged();
      const Measured m = measure(roll, kProbeFrame, true);
      CHECK(m.blobFound && m.curveFound);
      const float expectedShift = -offset * pps;
      const float blobShift = m.blobCentreY - base.blobCentreY;
      const float curveShift = m.curveCentreY - base.curveCentreY;
      const float mutual = m.curveCentreY - m.blobCentreY;
      std::printf("offset=%+.2f st: blob %.2f px, curva %.2f px, esperado "
                  "%.2f px, curva-blob %.2f px (lim 1 px)\n",
                  offset, blobShift, curveShift, expectedShift, mutual);
      CHECK(std::abs(blobShift - expectedShift) <= 1.0f);
      CHECK(std::abs(curveShift - expectedShift) <= 1.0f);
      CHECK(std::abs(mutual) <= 1.0f);
    }
  }

  // ---- Click on visible row, relative drag and undo -----------------------
  {
    Project project = makeProject();
    PitchUndoManager history;
    PianoRollComponent roll;
    roll.setSize(900, 520);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    roll.setPixelsPerSecond(100.0f);
    roll.fitPitchRangeToView(40.0f, 70.0f);
    roll.setScrollX(0.0);
    const float pps = roll.getPixelsPerSemitone();
    project.setGlobalPitchOffset(-12.0f);
    roll.notifyGlobalPitchOffsetChanged();

    Note &note = project.getNotes()[0];
    const float x = screenXForFrame(roll, kProbeFrame);
    // Old (model) row is no longer the visible blob row.
    project.deselectAllNotes();
    clickAt(roll, {x, screenYForVisibleMidi(roll, 60.0f)});
    CHECK(project.getSelectedNotes().empty());

    // Clicking the visible row (model 60 + (-12) = 48) selects the note.
    clickAt(roll, {x, screenYForVisibleMidi(roll, 48.0f)});
    std::printf("clic -12 st en fila visible: seleccionadas=%d\n",
                static_cast<int>(project.getSelectedNotes().size()));
    CHECK(project.getSelectedNotes().size() == 1);
    CHECK(note.isSelected());

    // Relative drag +2 st: model changes +2, the visible height follows.
    const juce::Point<float> start{
        x, screenYForVisibleMidi(roll, 48.0f)};
    dragBySemitones(roll, start, 2.0f);
    std::printf("arrastre relativo +2 st a -12: midi modelo %.3f -> %.3f\n",
                kMidi, note.getMidiNote());
    CHECK(std::abs(note.getMidiNote() - 62.0f) <= 0.05f);
    const Measured afterDrag = measure(roll);
    CHECK(afterDrag.blobFound && afterDrag.curveFound);
    CHECK(std::abs(afterDrag.curveCentreY - afterDrag.blobCentreY) <= 1.0f);

    CHECK(history.canUndo());
    CHECK(history.undo());
    std::printf("undo: midi modelo %.3f, offset global %.2f\n",
                note.getMidiNote(), project.getGlobalPitchOffset());
    CHECK(std::abs(note.getMidiNote() - kMidi) <= 1.0e-4f);
    CHECK(std::abs(project.getGlobalPitchOffset() + 12.0f) <= 1.0e-4f);
    const Measured afterUndo = measure(roll);
    CHECK(afterUndo.blobFound && afterUndo.curveFound);
    CHECK(std::abs(afterUndo.curveCentreY - afterUndo.blobCentreY) <= 1.0f);
    (void)pps;
  }

  // ---- Absolute snap target converts back to model discounting offset once -
  {
    Project project = makeProject();
    PitchUndoManager history;
    PianoRollComponent roll;
    roll.setSize(900, 520);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    roll.setPixelsPerSecond(100.0f);
    roll.fitPitchRangeToView(40.0f, 70.0f);
    roll.setScrollX(0.0);
    roll.setSnapToSemitoneDrag(true);
    project.setGlobalPitchOffset(3.25f);
    roll.notifyGlobalPitchOffsetChanged();
    Note &note = project.getNotes()[0];
    const float visibleStart = 60.0f + 3.25f;
    const float x = screenXForFrame(roll, kProbeFrame);
    const juce::Point<float> start{x, screenYForVisibleMidi(roll, visibleStart)};
    const float rawDelta = 0.30f;
    dragBySemitones(roll, start, rawDelta);
    const float targetVisible = ScaleUtils::snapMidiToSemitone(
        visibleStart + rawDelta, project.getPitchReferenceHz());
    const float expectedModel = targetVisible - 3.25f;
    std::printf("snap absoluto +3.25: visible %.2f + %.2f -> %.2f, modelo "
                "esperado %.2f, obtenido %.3f\n",
                visibleStart, rawDelta, targetVisible, expectedModel,
                note.getMidiNote());
    CHECK(std::abs(note.getMidiNote() - expectedModel) <= 0.05f);
    CHECK(history.undo());
    CHECK(std::abs(note.getMidiNote() - kMidi) <= 1.0e-4f);
  }

  // ---- Pencil subtracts the global offset exactly once --------------------
  {
    Project project = makeProject();
    PianoRollComponent roll;
    roll.setSize(900, 520);
    roll.setProject(&project);
    roll.setPixelsPerSecond(100.0f);
    roll.fitPitchRangeToView(40.0f, 70.0f);
    roll.setScrollX(0.0);
    project.setGlobalPitchOffset(3.25f);
    roll.notifyGlobalPitchOffsetChanged();
    roll.setCurrentEditorTool(EditorTool::Pencil);
    const float x = screenXForFrame(roll, 80);
    const float y = screenYForVisibleMidi(roll, 60.0f + 3.25f);
    clickAt(roll, {x, y});
    Note &note = project.getNotes()[0];
    const int local = 80 - note.getStartFrame();
    CHECK(note.hasPencilFrames());
    CHECK(local >= 0 && local < static_cast<int>(note.getPencilPitch().size()));
    const float pencil = note.getPencilPitch()[static_cast<size_t>(local)];
    std::printf("lapiz +3.25 en fila visible 63.25: pencilPitch=%.4f "
                "(esperado ~0, no -3.25)\n", pencil);
    CHECK(std::abs(pencil) <= 0.05f);
  }

  // ---- Bypass with active offset shows the source, not the shifted edit ---
  {
    Project base = makeProject();
    PianoRollComponent rollBase;
    rollBase.setSize(900, 520);
    rollBase.setProject(&base);
    rollBase.setPixelsPerSecond(100.0f);
    rollBase.fitPitchRangeToView(40.0f, 70.0f);
    rollBase.setScrollX(0.0);
    rollBase.setBypassView(true);

    Project edited = makeProject();
    edited.getNotes()[0].setMidiNote(62.0f);
    PitchCurveProcessor::rebuildBaseFromNotes(edited);
    edited.setGlobalPitchOffset(-12.0f);
    PianoRollComponent rollEdited;
    rollEdited.setSize(900, 520);
    rollEdited.setProject(&edited);
    rollEdited.setPixelsPerSecond(100.0f);
    rollEdited.fitPitchRangeToView(40.0f, 70.0f);
    rollEdited.setScrollX(0.0);
    rollEdited.setBypassView(true);

    const auto a = rollBase.createComponentSnapshot(rollBase.getLocalBounds(),
                                                    true, 1.0f);
    const auto b = rollEdited.createComponentSnapshot(
        rollEdited.getLocalBounds(), true, 1.0f);
    const int diff = maxChannelDiff(a, b);
    std::printf("bypass con offset -12 y modelo 62 vs fuente 60/0: max diff "
                "%d\n", diff);
    CHECK(diff <= 1);
  }

  // ---- Cached neighbour item updates when its Pitch Offset changes --------
  {
    Project active = makeEmptyProject();
    Project neighbour = makeProject();
    auto previews = std::make_shared<std::vector<MainViewRegionPreview>>();
    MainViewRegionPreview preview;
    preview.key = "neighbour";
    preview.active = false;
    preview.pinned = false;
    preview.hasContent = true;
    preview.project = &neighbour;
    preview.startSeconds = 0.0;
    preview.endSeconds = 10.0;
    preview.sourceStartSeconds = 0.0;
    preview.sourceEndSeconds = 10.0;
    preview.projectHostOffsetSeconds = 0.0;
    previews->push_back(preview);

    PianoRollComponent roll;
    roll.setSize(900, 520);
    roll.setProject(&active);
    roll.setPixelsPerSecond(100.0f);
    roll.fitPitchRangeToView(40.0f, 70.0f);
    roll.setScrollX(0.0);
    roll.setRegionPreviews(previews);
    const float pps = roll.getPixelsPerSemitone();

    neighbour.setGlobalPitchOffset(0.0f);
    const Measured m0 = measure(roll);
    CHECK(m0.blobFound && m0.curveFound);
    CHECK(std::abs(m0.curveCentreY - m0.blobCentreY) <= 1.0f);

    // No setRegionPreviews and no editor reopen: the cached layer key must
    // include the project's global offset.
    neighbour.setGlobalPitchOffset(-12.0f);
    const Measured m1 = measure(roll);
    CHECK(m1.blobFound && m1.curveFound);
    const float shift = m1.blobCentreY - m0.blobCentreY;
    std::printf("vecino cacheado -12 st: desplazamiento %.2f px (esperado "
                "%.2f), curva-blob %.2f px\n",
                shift, 12.0f * pps, m1.curveCentreY - m1.blobCentreY);
    CHECK(std::abs(shift - 12.0f * pps) <= 1.0f);
    CHECK(std::abs(m1.curveCentreY - m1.blobCentreY) <= 1.0f);
  }

  // ---- Cached pinned item updates when its Pitch Offset changes -----------
  {
    Project active = makeEmptyProject();
    Project pinned = makeProject();
    auto previews = std::make_shared<std::vector<MainViewRegionPreview>>();
    MainViewRegionPreview preview;
    preview.key = "pinned";
    preview.active = false;
    preview.pinned = true;
    preview.hasContent = true;
    preview.project = &pinned;
    preview.startSeconds = 0.0;
    preview.endSeconds = 10.0;
    preview.sourceStartSeconds = 0.0;
    preview.sourceEndSeconds = 10.0;
    preview.projectHostOffsetSeconds = 0.0;
    previews->push_back(preview);

    PianoRollComponent roll;
    roll.setSize(900, 520);
    roll.setProject(&active);
    roll.setPixelsPerSecond(100.0f);
    roll.fitPitchRangeToView(40.0f, 70.0f);
    roll.setScrollX(0.0);
    roll.setRegionPreviews(previews);
    const auto before =
        roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f);
    pinned.setGlobalPitchOffset(-12.0f);
    const auto after =
        roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f);
    const int moved = changedPixels(before, after);
    std::printf("pinned cacheado -12 st: pixeles cambiados=%d\n", moved);
    CHECK(moved > 100);
  }

  // ---- Model and target F0 unchanged for the same state -------------------
  {
    Project project = makeProject();
    const float midiBefore = project.getNotes()[0].getMidiNote();
    const auto f0Before = project.getAdjustedF0ForRange(kNoteStart, kNoteEnd);
    const auto baseBefore = project.getAudioData().basePitch;
    const auto deltaBefore = project.getAudioData().deltaPitch;
    for (float offset : {-12.0f, 12.0f, 3.25f, 0.0f})
      project.setGlobalPitchOffset(offset);
    const auto f0After = project.getAdjustedF0ForRange(kNoteStart, kNoteEnd);
    float worstF0 = 0.0f;
    for (size_t i = 0; i < f0Before.size() && i < f0After.size(); ++i)
      worstF0 = std::max(worstF0, std::abs(f0Before[i] - f0After[i]));
    float worstBase = 0.0f;
    for (size_t i = 0; i < baseBefore.size() && i < baseBefore.size(); ++i)
      worstBase = std::max(worstBase,
                           std::abs(baseBefore[i] - project.getAudioData().basePitch[i]));
    float worstDelta = 0.0f;
    for (size_t i = 0; i < deltaBefore.size() && i < deltaBefore.size(); ++i)
      worstDelta = std::max(worstDelta,
                            std::abs(deltaBefore[i] - project.getAudioData().deltaPitch[i]));
    std::printf("modelo y F0 tras 0/-12/+12/+3.25/0: midi %.3f->%.3f, "
                "base %.6f, delta %.6f, F0 %.6f\n",
                midiBefore, project.getNotes()[0].getMidiNote(), worstBase,
                worstDelta, worstF0);
    CHECK(std::abs(project.getNotes()[0].getMidiNote() - midiBefore) <= 1.0e-6f);
    CHECK(std::abs(project.getNotes()[0].getPitchOffset()) <= 1.0e-6f);
    CHECK(worstBase <= 1.0e-6f);
    CHECK(worstDelta <= 1.0e-6f);
    CHECK(worstF0 <= 1.0e-3f);
  }

  std::printf("PitchOffsetUiTests: en verde\n");
  return 0;
}
