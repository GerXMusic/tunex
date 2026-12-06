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
#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRollComponent.h"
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

    std::cout << "PencilGestureTests: ok\n";
    return 0;
}
