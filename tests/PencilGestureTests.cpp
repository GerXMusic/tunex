// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.4.0 (V6) - pencil gesture and eraser.
//
// Criterion fixed in D-444 before measuring: left drag paints fractional pitch
// with no snap, interpolates skipped frames and lightly smooths in time; a
// pass crosses tied notes of the same region and stops at gaps/unvoiced; a
// right hold erases under a 6 px brush and a brief right click outside the
// drawing opens the menu on release. One gesture = one undo + one render.

#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Domain/PencilCoverage.h"
#include "../Source/Models/Project.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/PianoRoll/PitchCurveRenderer.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "TestAssert.h"

#include <cmath>
#include <iostream>
#include <vector>

namespace
{
constexpr int kFrames = 400;

Note makeNote(int start, int end, float midi)
{
    Note note(start, end, midi);
    note.setSrcStartFrame(start);
    note.setSrcEndFrame(end);
    note.setOriginalMidiNote(midi);
    note.setDeltaPitch(std::vector<float>(static_cast<size_t>(end - start), 0.0f));
    note.setOriginalDeltaPitch(
        std::vector<float>(static_cast<size_t>(end - start), 0.0f));
    return note;
}

Project makeProject()
{
    Project project;
    auto &audio = project.getAudioData();
    audio.sampleRate = SAMPLE_RATE;
    audio.f0.assign(kFrames, midiToFreq(60.0f));
    audio.basePitch.assign(kFrames, 60.0f);
    audio.baseF0.assign(kFrames, midiToFreq(60.0f));
    audio.deltaPitch.assign(kFrames, 0.0f);
    audio.voicedMask.assign(kFrames, true);
    audio.melSpectrogram.assign(kFrames, std::vector<float>(NUM_MELS, 0.0f));
    // Two tied notes (same region) and a third after a real gap.
    project.addNote(makeNote(40, 90, 60.0f));
    project.addNote(makeNote(90, 140, 60.0f));
    project.addNote(makeNote(170, 210, 60.0f));
    PitchCurveProcessor::rebuildBaseFromNotes(project);
    return project;
}

// 0.4.16 (D-463) fixture: short notes whose edge frames the detector marks
// unvoiced while the audio is still a vowel, plus one real consonant and one
// silence inside the stroke. Shared with the partial-stroke case of D-469.
Project makeAcousticStrokeProject()
{
    Project project;
    auto &audio = project.getAudioData();
    audio.sampleRate = SAMPLE_RATE;
    audio.f0.assign(kFrames, midiToFreq(60.0f));
    audio.basePitch.assign(kFrames, 60.0f);
    audio.baseF0.assign(kFrames, midiToFreq(60.0f));
    audio.deltaPitch.assign(kFrames, 0.0f);
    audio.voicedMask.assign(kFrames, true);
    audio.melSpectrogram.assign(kFrames,
                                std::vector<float>(NUM_MELS, 0.0f));
    audio.waveform.setSize(1, kFrames * HOP_SIZE);
    auto *samples = audio.waveform.getWritePointer(0);
    for (int i = 0; i < audio.waveform.getNumSamples(); ++i)
        samples[i] = 0.1f * std::sin(
            juce::MathConstants<float>::twoPi * 220.0f *
            static_cast<float>(i) / static_cast<float>(SAMPLE_RATE));

    const int starts[] = {40, 70, 100, 130};
    const float midis[] = {60.0f, 62.0f, 61.0f, 63.0f};
    for (int i = 0; i < 4; ++i)
        project.addNote(makeNote(starts[i], starts[i] + 30, midis[i]));

    // Detector dropouts at every note edge, plus one real consonant
    // and one silence inside the stroke. The acoustic content decides
    // which ones the pencil may cover.
    for (int i = 0; i < 4; ++i)
    {
        audio.voicedMask[static_cast<size_t>(starts[i])] = false;
        audio.voicedMask[static_cast<size_t>(starts[i] + 29)] = false;
    }
    audio.voicedMask[85] = false;  // consonant
    audio.voicedMask[115] = false; // silence
    for (int i = 85 * HOP_SIZE; i < 86 * HOP_SIZE; ++i)
        samples[i] = (i % 2 == 0) ? 0.1f : -0.1f;
    for (int i = 115 * HOP_SIZE; i < 116 * HOP_SIZE; ++i)
        samples[i] = 0.0f;

    PitchCurveProcessor::rebuildBaseFromNotes(project);
    return project;
}

float targetAt(const Project &project, int frame)
{
    const auto &audio = project.getAudioData();
    return audio.basePitch[static_cast<size_t>(frame)] +
           audio.deltaPitch[static_cast<size_t>(frame)];
}

juce::MouseEvent makeEvent(const juce::Component &c, juce::Point<float> at,
                           juce::ModifierKeys mods, bool dragged = false)
{
    static auto source = juce::Desktop::getInstance().getMainMouseSource();
    return juce::MouseEvent(source, at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                            const_cast<juce::Component *>(&c),
                            const_cast<juce::Component *>(&c),
                            juce::Time::getCurrentTime(), at,
                            juce::Time::getCurrentTime(), 1, dragged);
}

struct Fixture
{
    Project project;
    PianoRollComponent roll;
    PitchUndoManager history{100};
    int renderRequests = 0;
    int previewRequests = 0;
    int menus = 0;
    juce::Rectangle<int> lastMenuTarget;

    Fixture()
    {
        project = makeProject();
        roll.setSize(1000, 460);
        roll.setProject(&project);
        roll.setUndoManager(&history);
        roll.resized();
        roll.setScrollY((MAX_MIDI_NOTE - 60.0f) * roll.getPixelsPerSemitone() +
                        roll.getPixelsPerSemitone() * 0.5f -
                        (roll.getHeight() - PianoRollComponent::headerHeight) * 0.5);
        roll.setCurrentEditorTool(EditorTool::Pencil);
        roll.onPitchEditFinished = [this] { ++renderRequests; };
        roll.onPitchPreviewRenderRequested = [this] { ++previewRequests; };
        roll.onCanvasMenuRequested = [this](juce::Point<int> at, Note *)
        {
            ++menus;
            lastMenuTarget = {at.x, at.y, 1, 1};
        };
    }

    juce::Point<float> pointFor(int frame, float midi)
    {
        const float x = framesToSeconds(frame) * roll.getPixelsPerSecond();
        // Row centre: yToMidi() maps the top edge, and the pencil subtracts
        // half a row to read the row under the pointer.
        const float y = (MAX_MIDI_NOTE - midi + 0.5f) *
                        roll.getPixelsPerSemitone();
        return {x + PianoRollComponent::pianoKeysWidth -
                    static_cast<float>(roll.getScrollX()),
                y + PianoRollComponent::headerHeight -
                    static_cast<float>(roll.getScrollY())};
    }

    void leftDown(int frame, float midi)
    {
        const auto at = pointFor(frame, midi);
        roll.mouseDown(makeEvent(roll, at, juce::ModifierKeys::leftButtonModifier));
    }
    void leftDrag(int frame, float midi)
    {
        const auto at = pointFor(frame, midi);
        roll.mouseDrag(makeEvent(roll, at, juce::ModifierKeys::leftButtonModifier,
                                 true));
    }
    void leftUp(int frame, float midi)
    {
        const auto at = pointFor(frame, midi);
        roll.mouseUp(makeEvent(roll, at, juce::ModifierKeys::leftButtonModifier));
    }
    void leftClick(int frame, float midi)
    {
        leftDown(frame, midi);
        leftUp(frame, midi);
    }
    void rightDown(int frame, float midi)
    {
        const auto at = pointFor(frame, midi);
        roll.mouseDown(makeEvent(
            roll, at,
            juce::ModifierKeys::rightButtonModifier));
    }
    void rightDrag(int frame, float midi)
    {
        const auto at = pointFor(frame, midi);
        roll.mouseDrag(makeEvent(
            roll, at,
            juce::ModifierKeys::rightButtonModifier,
            true));
    }
    void rightUp(int frame, float midi)
    {
        const auto at = pointFor(frame, midi);
        roll.mouseUp(makeEvent(
            roll, at,
            juce::ModifierKeys::rightButtonModifier));
    }

    Note &note(size_t index) { return project.getNotes()[index]; }

    // 0.4.1 (V3): two different pitches joined by an active transition.
    void loadTransitionProject()
    {
        project = Project{};
        auto &audio = project.getAudioData();
        audio.sampleRate = SAMPLE_RATE;
        audio.f0.assign(kFrames, midiToFreq(60.0f));
        audio.basePitch.assign(kFrames, 60.0f);
        audio.baseF0.assign(kFrames, midiToFreq(60.0f));
        audio.deltaPitch.assign(kFrames, 0.0f);
        audio.voicedMask.assign(kFrames, true);
        audio.melSpectrogram.assign(kFrames, std::vector<float>(NUM_MELS, 0.0f));
        project.addNote(makeNote(40, 100, 60.0f));
        project.addNote(makeNote(100, 180, 64.0f));
        project.getNotes()[0].setTransitionOutMs(120);
        PitchCurveProcessor::rebuildBaseFromNotes(project);
        roll.setProject(&project);
        roll.setScrollY((MAX_MIDI_NOTE - 62.0f) * roll.getPixelsPerSemitone() +
                        roll.getPixelsPerSemitone() * 0.5f -
                        (roll.getHeight() - PianoRollComponent::headerHeight) * 0.5);
    }
    float paintedMidi(size_t index, int frame)
    {
        const Note &n = note(index);
        const int local = frame - n.getStartFrame();
        if (local < 0 || local >= static_cast<int>(n.getPencilPitch().size()))
            return 0.0f;
        return n.getRenderAdjustedMidiNote() +
               n.getPencilPitch()[static_cast<size_t>(local)];
    }

    // 0.4.3 (V2): two notes four semitones apart with a long transition, so
    // revealing the underlying curve after an erase moves it far from the
    // drawn height (the eraser must not chase that move).
    void loadWideTransitionProject()
    {
        project = Project{};
        auto &audio = project.getAudioData();
        audio.sampleRate = SAMPLE_RATE;
        audio.f0.assign(kFrames, midiToFreq(60.0f));
        audio.basePitch.assign(kFrames, 60.0f);
        audio.baseF0.assign(kFrames, midiToFreq(60.0f));
        audio.deltaPitch.assign(kFrames, 0.0f);
        audio.voicedMask.assign(kFrames, true);
        audio.melSpectrogram.assign(kFrames, std::vector<float>(NUM_MELS, 0.0f));
        project.addNote(makeNote(40, 100, 60.0f));
        project.addNote(makeNote(100, 180, 69.0f));
        project.getNotes()[0].setTransitionOutMs(200);
        PitchCurveProcessor::rebuildBaseFromNotes(project);
        roll.setProject(&project);
        roll.setScrollY((MAX_MIDI_NOTE - 64.5f) * roll.getPixelsPerSemitone() +
                        roll.getPixelsPerSemitone() * 0.5f -
                        (roll.getHeight() - PianoRollComponent::headerHeight) * 0.5);
    }

    std::vector<std::vector<std::uint8_t>> masks() const
    {
        std::vector<std::vector<std::uint8_t>> result;
        for (const auto &n : project.getNotes())
            result.push_back(n.getPencilMask());
        return result;
    }
};
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;

    // ---- Left drag: fractional pitch, interpolation, smoothing, one undo ----
    {
        std::cout << "left drag\n";
        Fixture f;
        f.leftDown(50, 60.0f);
        f.leftDrag(70, 64.0f);
        // Preview equals the target the commit will leave.
        const float previewMid = targetAt(f.project, 60);
        f.leftUp(70, 64.0f);
        CHECK(std::abs(targetAt(f.project, 60) - previewMid) < 1.0e-6f);
        CHECK(std::abs(targetAt(f.project, 60) - 62.0f) < 0.2f);
        CHECK(f.note(0).hasPencilFrames());
        CHECK(f.renderRequests == 1);
        CHECK(f.previewRequests == 0);
        CHECK(f.history.canUndo());

        // A linear ramp is preserved (the 1-2-1 kernel does not flatten it).
        const float a = f.paintedMidi(0, 55);
        const float b = f.paintedMidi(0, 60);
        const float c = f.paintedMidi(0, 65);
        CHECK(std::abs((b - a) - (c - b)) < 1.0e-3f);

        // Undo restores the previous state; redo would reapply.
        CHECK(f.history.undo());
        CHECK(!f.note(0).hasPencilFrames());
        CHECK(std::abs(targetAt(f.project, 60) - 60.0f) < 1.0e-4f);
        CHECK(f.history.redo());
        CHECK(std::abs(targetAt(f.project, 60) - 62.0f) < 0.2f);
    }

    // ---- No semitone snap and skipped-frame interpolation ----
    {
        std::cout << "fractional and interpolation\n";
        Fixture f;
        f.leftClick(60, 61.37f);
        const int local = 60 - f.note(0).getStartFrame();
        // One pixel is ~1/45 semitone here; the key point is that it is not
        // snapped to 1 or 2.
        CHECK(std::abs(f.note(0).getPencilPitch()[static_cast<size_t>(local)] -
                       1.37f) < 0.03f);

        Fixture g;
        g.leftDown(50, 60.0f);
        g.leftDrag(54, 60.8f); // four frames in one event, no intermediate ones
        g.leftUp(54, 60.8f);
        for (int frame = 51; frame <= 53; ++frame)
            CHECK(g.note(0).getPencilMask()[static_cast<size_t>(
                      frame - g.note(0).getStartFrame())] != 0);
        const float mid = g.paintedMidi(0, 52);
        CHECK(mid > 60.0f && mid < 60.8f);
    }

    // ---- One pass crosses tied notes and stops at a gap ----
    {
        std::cout << "notes and gap\n";
        Fixture f;
        f.leftDown(70, 60.0f);
        f.leftDrag(110, 63.0f);
        f.leftUp(110, 63.0f);
        CHECK(f.note(0).hasPencilFrames());
        CHECK(f.note(1).hasPencilFrames());

        Fixture g;
        g.leftDown(60, 60.0f);
        g.leftDrag(180, 64.0f);
        g.leftUp(180, 64.0f);
        // The first two notes carry the pass; after the gap the third one has
        // its own run (no coverage exists in the gap at all).
        CHECK(g.note(0).hasPencilFrames());
        CHECK(g.note(1).hasPencilFrames());
        CHECK(g.note(2).hasPencilFrames());
    }

    // ---- Eraser: brief right click on the drawing erases; outside opens menu ----
    {
        std::cout << "eraser and menu\n";
        Fixture f;
        f.leftDown(50, 60.0f);
        f.leftDrag(70, 64.0f);
        f.leftUp(70, 64.0f);
        const int local = 60 - f.note(0).getStartFrame();
        CHECK(f.note(0).getPencilMask()[static_cast<size_t>(local)] != 0);
        const float drawn = f.paintedMidi(0, 60);
        const int undoBefore = f.history.canUndo() ? 1 : 0;

        f.rightDown(60, drawn);
        f.rightUp(60, drawn);
        CHECK(f.note(0).getPencilMask()[static_cast<size_t>(local)] == 0);
        CHECK(f.renderRequests == 2); // one more gesture, one more request
        CHECK(f.menus == 0);
        juce::ignoreUnused(undoBefore);

        // Right click outside the drawing opens the menu on release.
        f.menus = 0;
        f.rightDown(300, 60.0f);
        f.rightUp(300, 60.0f);
        CHECK(f.menus == 1);

        // A right drag never opens the menu.
        f.menus = 0;
        f.rightDown(60, drawn);
        f.rightDrag(65, drawn);
        f.rightUp(65, drawn);
        CHECK(f.menus == 0);
    }

    // ---- A right drag erases when it touches the drawing ----
    {
        std::cout << "right drag erases\n";
        Fixture f;
        f.leftDown(50, 60.0f);
        f.leftDrag(70, 64.0f);
        f.leftUp(70, 64.0f);
        const float drawn = f.paintedMidi(0, 65);
        f.rightDown(200, 60.0f); // outside any note
        f.rightDrag(65, drawn);
        f.rightUp(65, drawn);
        CHECK(f.menus == 0);
        CHECK(f.renderRequests == 2);
    }

    // ---- Empty gesture and cancel: no undo, no render ----
    {
        std::cout << "empty and cancel\n";
        Fixture f;
        f.leftClick(300, 60.0f); // no note at that frame
        CHECK(!f.history.canUndo());
        CHECK(f.renderRequests == 0);

        f.leftDown(50, 60.0f);
        f.leftDrag(60, 62.0f);
        f.roll.setCurrentEditorTool(EditorTool::CurveNodes);
        CHECK(!f.note(0).hasPencilFrames());
        CHECK(!f.history.canUndo());
        CHECK(f.renderRequests == 0);
    }

    // ---- 0.4.2 (V2.1): a ±1 contact is the same join the connector shows ----
    {
        std::cout << "plus/minus one join\n";
        Fixture f;
        f.note(1).setStartFrame(91); // one frame after note 0's end (90)
        PitchCurveProcessor::rebuildBaseFromNotes(f.project);
        f.leftDown(70, 60.0f);
        f.leftDrag(110, 63.0f);
        f.leftUp(110, 63.0f);
        CHECK(f.note(0).hasPencilFrames() && f.note(1).hasPencilFrames());
        CHECK(f.renderRequests == 1);
        // The left note's last frame follows the stroke instead of ramping to
        // the transition: the ±1 contact is joined.
        const float paintedLeft = f.paintedMidi(0, 89);
        CHECK(std::abs(targetAt(f.project, 89) - paintedLeft) < 1.0e-3f);
    }

    // ---- 0.4.2 (V2.2): a fast right sweep erases the whole path ----
    {
        std::cout << "fast eraser sweep\n";
        Fixture f;
        f.leftDown(50, 60.0f);
        f.leftDrag(70, 64.0f);
        f.leftUp(70, 64.0f);
        const int midLocal = 60 - f.note(0).getStartFrame();
        CHECK(f.note(0).getPencilMask()[static_cast<size_t>(midLocal)] != 0);

        // A single large drag: the old code only erased under the final event.
        f.rightDown(50, 60.0f);
        f.rightDrag(70, 64.0f);
        f.rightUp(70, 64.0f);
        CHECK(f.note(0).getPencilMask()[static_cast<size_t>(midLocal)] == 0);
        CHECK(f.renderRequests == 2);
        CHECK(f.menus == 0);
    }

    // ---- 0.4.2 (V2.2): a right drag that never touches the drawing is empty ----
    {
        std::cout << "empty eraser drag\n";
        Fixture f;
        f.rightDown(250, 80.0f);
        f.rightDrag(300, 80.0f);
        f.rightUp(300, 80.0f);
        CHECK(f.menus == 0); // a drag never opens the menu
        CHECK(f.renderRequests == 0);
        CHECK(!f.history.canUndo());
    }

    // ---- Pencil across an active transition (V3) ----
    {
        std::cout << "transition join gesture\n";
        Fixture f;
        f.loadTransitionProject();
        const Project control = f.project;
        f.leftDown(70, 61.0f);
        f.leftDrag(120, 62.5f);
        // Preview during the drag is the target the commit will leave, over the
        // whole affected span (not only the join).
        std::vector<float> preview;
        for (int frame = 70; frame <= 120; ++frame)
            preview.push_back(targetAt(f.project, frame));
        f.leftUp(120, 62.5f);
        const float previewAtJoin = preview[100 - 70];
        for (int frame = 70; frame <= 120; ++frame)
            CHECK(std::abs(targetAt(f.project, frame) -
                           preview[static_cast<size_t>(frame - 70)]) < 1.0e-4f);
        const float paintedLeft = f.paintedMidi(0, 99);
        const float paintedRight = f.paintedMidi(1, 100);
        CHECK(f.renderRequests == 1);
        CHECK(f.history.canUndo());
        CHECK(f.note(0).hasPencilFrames() && f.note(1).hasPencilFrames());
        CHECK(std::abs(targetAt(f.project, 100) - previewAtJoin) < 1.0e-4f);
        CHECK(std::abs(targetAt(f.project, 99) - paintedLeft) < 1.0e-3f);
        CHECK(std::abs(targetAt(f.project, 100) - paintedRight) < 1.0e-3f);
        // The join follows the stroke instead of fading to the transition.
        CHECK(std::abs((paintedRight - paintedLeft) -
                       (control.getAudioData().basePitch[100] -
                        control.getAudioData().basePitch[99])) > 0.5f);

        // Undo removes both sides in one step.
        CHECK(f.history.undo());
        CHECK(!f.note(0).hasPencilFrames() && !f.note(1).hasPencilFrames());
        CHECK(std::abs(targetAt(f.project, 100) - targetAt(control, 100)) <
              1.0e-4f);
        CHECK(f.history.redo());

        // The eraser at the join reveals the original transition on both
        // sides and still counts as one gesture and one render.
        const float drawnJoin = targetAt(f.project, 100);
        f.rightDown(100, drawnJoin);
        f.rightUp(100, drawnJoin);
        CHECK(f.renderRequests == 2);
        CHECK(f.note(0).getPencilMask()[59] == 0);
        CHECK(f.note(1).getPencilMask()[0] == 0);
        // With the whole stroke erased the join is the original transition
        // again (the local brush only removed the covered frames it touched).
        f.note(0).clearPencil();
        f.note(1).clearPencil();
        PitchCurveProcessor::rebuildBaseFromNotes(f.project);
        CHECK(std::abs(targetAt(f.project, 100) - targetAt(control, 100)) <
              1.0e-4f);
    }

    // ---- 0.4.3 (V2): exact/±1 join, shared overlap frame, attack start ----
    {
        std::cout << "0.4.3 join and overlap gestures\n";
        // A gesture that starts before the attack paints from the first voiced
        // frame of the note.
        {
            Fixture f;
            f.leftDown(30, 60.0f);
            f.leftDrag(60, 62.0f);
            f.leftUp(60, 62.0f);
            CHECK(f.note(0).hasPencilFrames());
            CHECK(f.note(0).getPencilMask()[0] != 0);
            CHECK(targetAt(f.project, 40) > 60.0f);
        }

        // Exact, +1 and -1 contact: both sides carry the stroke and the
        // renderer keeps one polyline (the geometry rule draw uses).
        for (int shift : {-1, 0, 1})
        {
            Fixture f;
            f.note(1).setStartFrame(90 + shift);
            PitchCurveProcessor::rebuildBaseFromNotes(f.project);
            f.leftDown(60, 60.0f);
            f.leftDrag(120, 63.0f);
            f.leftUp(120, 63.0f);
            CHECK(f.note(0).hasPencilFrames());
            CHECK(f.note(1).hasPencilFrames());
            const int leftEdge = f.note(0).getEndFrame() - 1;
            CHECK(f.note(0).getPencilMask().back() != 0);
            CHECK(f.note(1).getPencilMask().front() != 0);
            CHECK(!PitchCurveRenderer::shouldBreakPolyline(
                true, static_cast<float>(f.note(0).getEndFrame()),
                static_cast<float>(f.note(1).getStartFrame()), 0, 0));
            CHECK(std::abs(targetAt(f.project, leftEdge) -
                           f.paintedMidi(0, leftEdge)) < 1.0e-3f);
            CHECK(std::abs(targetAt(f.project,
                                    f.note(1).getStartFrame()) -
                           f.paintedMidi(1, f.note(1).getStartFrame())) < 1.0e-3f);
        }

        // Overlap: getNoteAtFrame used to return the first note and leave the
        // second note's first frame uncovered. The shared frame covers both.
        {
            Fixture f;
            f.project = Project{};
            auto &audio = f.project.getAudioData();
            audio.sampleRate = SAMPLE_RATE;
            audio.f0.assign(kFrames, midiToFreq(60.0f));
            audio.basePitch.assign(kFrames, 60.0f);
            audio.baseF0.assign(kFrames, midiToFreq(60.0f));
            audio.deltaPitch.assign(kFrames, 0.0f);
            audio.voicedMask.assign(kFrames, true);
            audio.melSpectrogram.assign(
                kFrames, std::vector<float>(NUM_MELS, 0.0f));
            f.project.addNote(makeNote(40, 91, 60.0f));
            f.project.addNote(makeNote(90, 140, 62.0f));
            PitchCurveProcessor::rebuildBaseFromNotes(f.project);
            f.roll.setProject(&f.project);

            f.leftDown(70, 60.0f);
            f.leftDrag(120, 63.0f);
            f.leftUp(120, 63.0f);
            CHECK(f.note(0).hasPencilFrames());
            CHECK(f.note(1).hasPencilFrames());
            CHECK(f.note(1).getPencilMask().front() != 0);
            CHECK(f.note(0).getPencilMask().back() != 0);
            CHECK(std::abs(targetAt(f.project, 90) - targetAt(f.project, 89)) <
                  0.6f);
            CHECK(std::abs(targetAt(f.project, 91) - targetAt(f.project, 90)) <
                  0.6f);

            // One gesture, one undo, one render; undo/redo restore both notes.
            CHECK(f.renderRequests == 1);
            const auto after = f.masks();
            CHECK(f.history.undo());
            CHECK(!f.note(0).hasPencilFrames() && !f.note(1).hasPencilFrames());
            CHECK(f.history.redo());
            CHECK(f.masks() == after);

            // Reopen keeps the existing trace.
            const auto json = ProjectSerializer::toJson(f.project, false, true);
            Project reopened;
            CHECK(ProjectSerializer::fromJson(reopened, json));
            CHECK(reopened.getNotes()[0].getPencilMask() == after[0]);
            CHECK(reopened.getNotes()[1].getPencilMask() == after[1]);
        }
    }

    // ---- 0.4.3 (V2): a real gap and an unvoiced edge split the stroke ----
    {
        std::cout << "0.4.3 gap and unvoiced edge\n";
        Fixture f;
        const Project control = f.project;
        f.project.getAudioData().voicedMask[100] = false;
        f.project.getAudioData().voicedMask[101] = false;
        f.leftDown(70, 60.0f);
        f.leftDrag(180, 63.0f);
        f.leftUp(180, 63.0f);
        for (int frame : {100, 101})
        {
            const int local = frame - f.note(1).getStartFrame();
            CHECK(f.note(1).getPencilMask()[static_cast<size_t>(local)] == 0);
            CHECK(std::abs(targetAt(f.project, frame) -
                           targetAt(control, frame)) < 1.0e-6f);
        }
        // The real gap after the second note is not bridged by a painted run.
        CHECK(f.note(2).getPencilMask().front() != 0);

        // A region change paints each side but does not join them: the run
        // ramps at the boundary, unlike the same gesture inside one region.
        {
            Fixture region;
            region.project.getAudioData().segmentChunkRanges = {{0, 90},
                                                                {90, 400}};
            region.leftDown(70, 60.0f);
            region.leftDrag(110, 62.0f);
            region.leftUp(110, 62.0f);
            CHECK(region.note(0).getPencilMask().back() != 0);
            CHECK(region.note(1).getPencilMask().front() != 0);
            CHECK(PitchCurveRenderer::shouldBreakPolyline(
                true, static_cast<float>(region.note(0).getEndFrame()),
                static_cast<float>(region.note(1).getStartFrame()), 0, 1));
            const float regionEdge = targetAt(region.project, 89);

            Fixture sameRegion;
            sameRegion.leftDown(70, 60.0f);
            sameRegion.leftDrag(110, 62.0f);
            sameRegion.leftUp(110, 62.0f);
            const float joinedEdge = targetAt(sameRegion.project, 89);
            CHECK(joinedEdge - regionEdge > 0.5f);
        }
    }

    // ---- 0.4.3 (V2.3): the eraser uses the visible composite curve ----
    {
        std::cout << "0.4.3 eraser ramp click\n";
        Fixture f;
        f.leftDown(46, 62.0f);
        f.leftDrag(56, 62.0f);
        f.leftUp(56, 62.0f);
        const int local = 46 - f.note(0).getStartFrame();
        CHECK(f.note(0).getPencilMask()[static_cast<size_t>(local)] != 0);
        const float visible = targetAt(f.project, 46);
        const float raw = f.paintedMidi(0, 46);
        // The visible ramp sits away from the raw pencil height.
        CHECK(std::abs(raw - visible) > 0.5f);

        // A brief right click on the visible ramp erases, no menu.
        f.menus = 0;
        f.rightDown(46, visible);
        f.rightUp(46, visible);
        CHECK(f.menus == 0);
        CHECK(f.note(0).getPencilMask()[static_cast<size_t>(local)] == 0);
    }

    // ---- 0.4.3 (V2.3): one long sweep == several short sweeps ----
    {
        std::cout << "0.4.3 eraser long vs short\n";
        auto erased = [](bool shortSegments)
        {
            Fixture f;
            f.loadWideTransitionProject();
            // A flat stroke at 64.5 st, four and a half semitones from either
            // note, so erasing moves the visible curve far away.
            f.leftDown(50, 64.5f);
            f.leftDrag(150, 64.5f);
            f.leftUp(150, 64.5f);
            CHECK(std::abs(targetAt(f.project, 80) - 64.5f) < 1.0e-2f);

            f.rightDown(66, 64.5f);
            if (shortSegments)
            {
                for (int frame = 70; frame <= 140; frame += 4)
                    f.rightDrag(frame, 64.5f);
                f.rightDrag(140, 64.5f);
                f.rightUp(140, 64.5f);
            }
            else
            {
                f.rightDrag(140, 64.5f);
                f.rightUp(140, 64.5f);
            }
            CHECK(f.renderRequests == 2);
            CHECK(f.menus == 0);
            return f.masks();
        };
        const auto single = erased(false);
        const auto many = erased(true);
        if (single != many)
        {
            for (size_t n = 0; n < single.size() && n < many.size(); ++n)
            {
                for (size_t i = 0; i < single[n].size(); ++i)
                    if (single[n][i] != many[n][i])
                        std::printf("mask diff note %zu frame %zu: long %u short %u\n",
                                    n, i, unsigned(single[n][i]),
                                    unsigned(many[n][i]));
            }
        }
        CHECK(single == many);
        // The whole interior of the stroke is gone, not a comb of teeth.
        for (int frame = 70; frame <= 99; ++frame)
            CHECK(single[0][static_cast<size_t>(frame - 40)] == 0);
        for (int frame = 100; frame <= 136; ++frame)
            CHECK(single[1][static_cast<size_t>(frame - 100)] == 0);
    }

    // ---- 0.4.3 (V2): preview and a real full rebuild agree after a gesture ----
    {
        std::cout << "0.4.3 gesture rebuild parity\n";
        Fixture f;
        f.loadWideTransitionProject();
        f.leftDown(50, 64.5f);
        f.leftDrag(150, 64.5f);
        f.leftUp(150, 64.5f);
        f.rightDown(66, 64.5f);
        f.rightDrag(140, 64.5f);
        f.rightUp(140, 64.5f);

        Project rebuilt = f.project;
        PitchCurveProcessor::rebuildBaseFromNotes(rebuilt);
        float worst = 0.0f;
        int worstFrame = -1;
        for (int frame = 0; frame < kFrames; ++frame)
        {
            const float difference = std::abs(targetAt(f.project, frame) -
                                              targetAt(rebuilt, frame));
            if (difference > worst)
            {
                worst = difference;
                worstFrame = frame;
            }
        }
        std::printf("gesto vs reconstruccion completa: peor %.6f st en %d\n",
                    worst, worstFrame);
        CHECK(worst < 1.0e-4f);
        // The erased span recovered the underlying transition, not the stroke.
        CHECK(std::abs(targetAt(f.project, 80) - 60.0f) < 0.2f);
        CHECK(std::abs(targetAt(f.project, 100) -
                       targetAt(rebuilt, 100)) < 1.0e-4f);
    }

    // ---- 0.4.4: two touching gestures at different heights keep both ramps ----
    {
        std::cout << "0.4.4 touching strokes gesture\n";
        Fixture f;
        // First stroke ends at the shared edge at 62 st.
        f.leftDown(60, 62.0f);
        f.leftDrag(89, 62.0f);
        f.leftUp(89, 62.0f);
        // Second stroke starts at the next note at 59 st.
        f.leftDown(90, 59.0f);
        f.leftDrag(120, 59.0f);
        f.leftUp(120, 59.0f);

        CHECK(f.note(0).getPencilMask().back() != 0);
        CHECK(f.note(1).getPencilMask().front() != 0);
        const float leftEdge = targetAt(f.project, 89);
        const float rightEdge = targetAt(f.project, 90);
        std::printf("gestos que se tocan: %.3f -> %.3f st (salto %.3f)\n",
                    leftEdge, rightEdge, std::abs(rightEdge - leftEdge));
        // Each stroke keeps its own ramp instead of a 3 st vertical cut.
        CHECK(leftEdge < 61.9f);
        CHECK(rightEdge > 59.1f);
        CHECK(std::abs(rightEdge - leftEdge) < 0.6f);
        CHECK(f.renderRequests == 2); // two gestures, two commits
    }

    // ---- 0.4.16: one continuous stroke covers the note edges ----
    {
        std::cout << "0.4.16 stroke coverage\n";
        // The same shape as the reported case: short notes whose first and
        // last analysis frames are marked unvoiced by the detector, while the
        // audio under them is still a vowel. A continuous pencil line must
        // not return to the note centre at every edge.
        Fixture f;
        f.project = makeAcousticStrokeProject();
        f.roll.setProject(&f.project);
        f.leftDown(40, 61.5f);
        f.leftDrag(160, 61.5f);
        f.leftUp(160, 61.5f);
        CHECK(f.renderRequests == 1);

        // Every edge of the line is painted, including the first and last
        // note edges and each shared boundary.
        CHECK(f.note(0).getPencilMask().front() != 0);
        CHECK(f.note(3).getPencilMask().back() != 0);
        for (int k = 0; k < 3; ++k)
        {
            const int boundary = f.note(static_cast<size_t>(k + 1))
                                     .getStartFrame();
            CHECK(f.note(static_cast<size_t>(k)).getPencilMask().back() != 0);
            CHECK(f.note(static_cast<size_t>(k + 1)).getPencilMask().front() !=
                  0);
            std::printf("boundary %d: raw %.3f/%.3f target %.3f/%.3f\n",
                        boundary,
                        f.paintedMidi(static_cast<size_t>(k), boundary - 1),
                        f.paintedMidi(static_cast<size_t>(k + 1), boundary),
                        targetAt(f.project, boundary - 1),
                        targetAt(f.project, boundary));
            CHECK(std::abs(targetAt(f.project, boundary - 1) - 61.5f) < 0.02f);
            CHECK(std::abs(targetAt(f.project, boundary) - 61.5f) < 0.02f);
        }
        for (int frame : {55, 65, 75, 95, 105, 125, 145, 155})
            CHECK(std::abs(targetAt(f.project, frame) - 61.5f) < 0.05f);

        // A consonant and a silence are not invented: the mask stays open and
        // the curve shows the underlying contour there.
        const int consonantLocal = 85 - f.note(1).getStartFrame();
        const int silenceLocal = 115 - f.note(2).getStartFrame();
        CHECK(f.note(1).getPencilMask()[static_cast<size_t>(consonantLocal)] ==
              0);
        CHECK(f.note(2).getPencilMask()[static_cast<size_t>(silenceLocal)] ==
              0);
        CHECK(std::abs(targetAt(f.project, 85) - 61.5f) > 0.2f);
        CHECK(std::abs(targetAt(f.project, 115) - 61.5f) > 0.2f);

        // 0.4.17: la F0 termina en la ultima vocal; el borde del consonant o
        // del silencio no rampa el objetivo hacia la base. El primer y el
        // ultimo frame de vocal conservan el trazo completo.
        CHECK(std::abs(targetAt(f.project, 84) - 61.5f) < 0.02f);
        CHECK(std::abs(targetAt(f.project, 86) - 61.5f) < 0.02f);
        CHECK(std::abs(targetAt(f.project, 114) - 61.5f) < 0.02f);
        CHECK(std::abs(targetAt(f.project, 116) - 61.5f) < 0.02f);

        // A pencil-covered frame is drawn even when the detector left it out;
        // without coverage the old voice rule still cuts it.
        CHECK(!PitchCurveRenderer::isFrameVisible(false, true, 61.5f));
        CHECK(PitchCurveRenderer::isFrameVisible(false, true, 61.5f, true));
        CHECK(!PitchCurveRenderer::isFrameVisible(false, false, 61.5f, true));
        // 0.4.18: en una nota con lapiz, la trama audible que el lapiz no
        // cubrio y que tampoco es una vocal cubrible (la cola que muere) no
        // dibuja la base; la linea termina en la ultima cubierta.
        CHECK(!PitchCurveRenderer::isFrameVisible(true, true, 64.7f, false,
                                                  false, true));
        CHECK(PitchCurveRenderer::isFrameVisible(true, true, 61.5f, true,
                                                 false, true));
        // 0.5.0 patch (D-469): la vocal que el lapiz no cubrio sigue mostrando
        // su curva; el trazo parcial no borra el resto de la nota.
        CHECK(PitchCurveRenderer::isFrameVisible(true, true, 61.5f, false,
                                                 false, true, true));
        CHECK(!PitchCurveRenderer::isFrameVisible(true, true, 64.7f, false,
                                                  false, true, false));
    }

    // ---- D-469: un trazo parcial conserva el resto de la nota ----
    {
        std::cout << "D-469 partial stroke keeps the rest\n";
        Fixture f;
        f.project = makeAcousticStrokeProject();
        f.roll.setProject(&f.project);
        // Paint only the middle of the first note, away from its edges.
        f.leftDown(45, 61.5f);
        f.leftDrag(65, 61.5f);
        f.leftUp(65, 61.5f);
        CHECK(f.note(0).hasPencilFrames());
        CHECK(!f.project.getNotes()[1].hasPencilFrames());

        // The painted part is the stroke; the unpainted vowel frames of the
        // same note are still part of the visible curve (D-469) while the
        // consonant and the silence keep ending it (D-465/D-464).
        CHECK(PencilCoverage::frameCoverable(f.project, f.note(0), 42));
        CHECK(PitchCurveRenderer::isFrameVisible(
            true, true, targetAt(f.project, 42), false, false, true, true));
        CHECK(PencilCoverage::frameCoverable(f.project, f.note(0), 68));
        CHECK(PitchCurveRenderer::isFrameVisible(
            true, true, targetAt(f.project, 68), false, false, true, true));
        CHECK(!PencilCoverage::frameCoverable(f.project, f.note(1), 85));
        CHECK(!PitchCurveRenderer::isFrameVisible(
            true, true, targetAt(f.project, 85), false, false, true, false));
        CHECK(!PencilCoverage::frameCoverable(f.project, f.note(2), 115));
        CHECK(!PitchCurveRenderer::isFrameVisible(
            true, true, targetAt(f.project, 115), false, false, true, false));
    }

    // ---- 0.4.16: the pencil centre is the visible one, not the render one ----
    {
        std::cout << "0.4.16 pencil centre\n";
        Fixture f;
        auto &note = f.note(0);
        note.setPitchOffset(0.4f);
        note.markDirty();
        PitchCurveProcessor::rebuildBaseFromNotes(f.project);
        f.leftDown(50, 61.5f);
        f.leftDrag(90, 61.5f);
        f.leftUp(90, 61.5f);
        CHECK(std::abs(targetAt(f.project, 70) - 61.5f) < 0.02f);
    }

    // ---- 0.4.16: the voice mask is read at the source frame ----
    {
        std::cout << "0.4.16 source frame\n";
        Fixture f;
        auto &audio = f.project.getAudioData();
        audio.waveform.setSize(1, kFrames * HOP_SIZE);
        auto *samples = audio.waveform.getWritePointer(0);
        for (int i = 0; i < audio.waveform.getNumSamples(); ++i)
            samples[i] = 0.1f * std::sin(
                juce::MathConstants<float>::twoPi * 220.0f *
                static_cast<float>(i) / static_cast<float>(SAMPLE_RATE));
        Note &note = f.note(0);
        note.setEndFrame(70);
        note.setSrcStartFrame(50);
        note.setSrcEndFrame(80);
        // The destination edge is voiced, the source frame under it is silent.
        // Reading the destination (old) painted it; reading the source (new)
        // must leave it open.
        audio.voicedMask[69] = true;
        audio.voicedMask[79] = false;
        for (int i = 79 * HOP_SIZE; i < 80 * HOP_SIZE; ++i)
            samples[i] = 0.0f;
        PitchCurveProcessor::rebuildBaseFromNotes(f.project);
        f.leftDown(50, 61.5f);
        f.leftDrag(69, 61.5f);
        f.leftUp(69, 61.5f);
        const int local = 69 - note.getStartFrame();
        CHECK(note.getPencilMask()[static_cast<size_t>(local)] == 0);
    }

    // ---- 0.4.17: el hueco real no rampa las vocales de los extremos ----
    {
        std::cout << "0.4.17 gap edges\n";
        Fixture f;
        auto &audio = f.project.getAudioData();
        audio.waveform.setSize(1, kFrames * HOP_SIZE);
        auto *samples = audio.waveform.getWritePointer(0);
        for (int i = 0; i < audio.waveform.getNumSamples(); ++i)
            samples[i] = 0.1f * std::sin(
                juce::MathConstants<float>::twoPi * 220.0f *
                static_cast<float>(i) / static_cast<float>(SAMPLE_RATE));
        f.project.getNotes().clear();
        f.project.addNote(makeNote(40, 70, 60.0f));
        f.project.addNote(makeNote(80, 110, 62.0f));
        PitchCurveProcessor::rebuildBaseFromNotes(f.project);
        f.roll.setProject(&f.project);
        f.leftDown(40, 61.5f);
        f.leftDrag(110, 61.5f);
        f.leftUp(110, 61.5f);

        CHECK(f.project.getNoteAtFrame(75) == nullptr);
        CHECK(std::abs(targetAt(f.project, 69) - 61.5f) < 0.02f);
        CHECK(std::abs(targetAt(f.project, 80) - 61.5f) < 0.02f);
        CHECK(std::abs(targetAt(f.project, 75) - 61.5f) > 0.2f);
    }

    std::cout << "PencilGestureTests: ok\n";
    return 0;
}
