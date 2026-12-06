// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.4.0 (V5) - manual pencil model and composition.
//
// Criterion fixed in D-444 before measuring: inside the painted run the target
// F0 is renderCentre + pencil; the first/last 3 frames ramp to the underlying
// contour; outside the run and its joins the F0 is identical to a pass without
// pencil. Removing pencil reveals the current controls; transpose, timing,
// split/merge, undo, reset and save/reopen keep the trace and its layer.

#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Models/Project.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/UI/PianoRoll/PitchCurveRenderer.h"
#include "../Source/UI/PianoRoll/States/NoteEditState.h"
#include "../Source/UI/PianoRoll/NoteSplitter.h"
#include "../Source/Undo/PencilAction.h"
#include "TestAssert.h"

#include <cmath>
#include <iostream>
#include <tuple>
#include <vector>

namespace
{
constexpr int kFrames = 400;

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
    // getNumFrames() is the mel frame count; the reconstruction paths use it.
    audio.melSpectrogram.assign(kFrames, std::vector<float>(NUM_MELS, 0.0f));
    Note note(40, 140, 60.0f);
    note.setSrcStartFrame(40);
    note.setSrcEndFrame(140);
    note.setOriginalMidiNote(60.0f);
    note.setDeltaPitch(std::vector<float>(100, 0.0f));
    note.setOriginalDeltaPitch(std::vector<float>(100, 0.0f));
    project.addNote(std::move(note));
    PitchCurveProcessor::rebuildBaseFromNotes(project);
    return project;
}

std::vector<float> targets(const Project &project)
{
    std::vector<float> result;
    const auto &audio = project.getAudioData();
    for (size_t i = 0; i < audio.basePitch.size(); ++i)
        result.push_back(audio.basePitch[i] + audio.deltaPitch[i]);
    return result;
}

void paint(Note &note, int first, int last, float offset)
{
    const int frames = note.getDurationFrames();
    std::vector<float> pitch(static_cast<size_t>(std::max(0, frames)), 0.0f);
    std::vector<std::uint8_t> mask(static_cast<size_t>(std::max(0, frames)), 0);
    for (int i = first; i < last && i < frames; ++i)
    {
        pitch[static_cast<size_t>(i)] = offset;
        mask[static_cast<size_t>(i)] = 1;
    }
    note.setPencil(std::move(pitch), std::move(mask));
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    using pianoRollEditState::NoteEditState;

    // ---- Pencil wins inside; edges ramp; outside is bit-identical ----
    {
        std::cout << "composition\n";
        Project control = makeProject();
        Project painted = makeProject();
        Note &note = painted.getNotes().front();
        paint(note, 30, 70, 2.0f);
        PitchCurveProcessor::rebuildBaseFromNotes(painted);
        PitchCurveProcessor::rebuildBaseFromNotes(control);
        const auto t = targets(painted);
        const auto c = targets(control);
        // Frames 40..109 are the note body (local 0..69).
        CHECK(std::abs(t[40 + 50] - 62.0f) < 1.0e-4f);
        CHECK(std::abs(t[40 + 34] - 62.0f) < 1.0e-3f); // full after the ramp
        CHECK(t[40 + 30] > c[40 + 30] && t[40 + 30] < 61.0f); // ramped
        // 0.4.2 (V2.1): the edge ramp is applied exactly once. The first
        // covered frame blends with the cosine factor of a single layer; a
        // second application (the old early layer + the final over-window pass)
        // squared the ramp and changed this value.
        const float singleRamp =
            0.5f - 0.5f * std::cos(juce::MathConstants<float>::pi * 1.0f / 4.0f);
        CHECK(std::abs(t[40 + 30] - (60.0f + 2.0f * singleRamp)) < 1.0e-3f);
        for (int i = 0; i < kFrames; ++i)
        {
            if (i >= 40 + 30 && i < 40 + 70)
                continue;
            CHECK(t[i] == c[i]); // bit identical outside the covered run
        }
    }

    // ---- Underlying contour: nodes/tilt/vibrato stay, erasing reveals them ----
    {
        std::cout << "underlying contour\n";
        Project control = makeProject();
        Note &cn = control.getNotes().front();
        cn.setBakedDeltaPitch(std::vector<float>(100, 0.75f));
        cn.setTilt(0.4f);
        cn.setVibrato(0.8f);
        cn.setRenderCenterOffset(0.25f);
        PitchCurveProcessor::rebuildBaseFromNotes(control);

        Project painted = makeProject();
        Note &note = painted.getNotes().front();
        note.setBakedDeltaPitch(std::vector<float>(100, 0.75f));
        note.setTilt(0.4f);
        note.setVibrato(0.8f);
        note.setRenderCenterOffset(0.25f);
        paint(note, 30, 70, 2.0f);
        PitchCurveProcessor::rebuildBaseFromNotes(painted);
        CHECK(std::abs(targets(painted)[40 + 50] -
                       (60.25f + 2.0f)) < 1.0e-4f);

        // Erasing the pencil does not reset the other controls.
        note.clearPencil();
        CHECK(note.getTilt() == 0.4f && note.getVibrato() == 0.8f &&
              note.getRenderCenterOffset() == 0.25f);
        PitchCurveProcessor::rebuildBaseFromNotes(painted);
        const auto a = targets(painted);
        const auto b = targets(control);
        for (int i = 0; i < kFrames; ++i)
            CHECK(a[i] == b[i]);
    }

    // ---- Transpose follows the render centre; timing resamples ----
    {
        std::cout << "transpose and timing\n";
        Project project = makeProject();
        Note &note = project.getNotes().front();
        paint(note, 30, 70, 2.0f);
        PitchCurveProcessor::rebuildBaseFromNotes(project);
        CHECK(std::abs(targets(project)[40 + 50] - 62.0f) < 1.0e-3f);

        note.setMidiNote(72.0f);
        PitchCurveProcessor::rebuildBaseFromNotes(project);
        CHECK(std::abs(targets(project)[40 + 50] - 74.0f) < 1.0e-3f);

        // Stretch: the stored 100-frame trace covers the new 150-frame note;
        // its interior still lands on renderCentre + offset.
        note.setEndFrame(190);
        PitchCurveProcessor::rebuildBaseFromNotes(project);
        CHECK(std::abs(targets(project)[40 + 75] - 74.0f) < 1.0e-2f);
    }

    // ---- Split and merge preserve the trace ----
    {
        std::cout << "split and merge\n";
        Project project = makeProject();
        NoteSplitter splitter;
        splitter.setProject(&project);
        Note &parent = project.getNotes().front();
        paint(parent, 20, 80, 1.5f);
        PitchCurveProcessor::rebuildBaseFromNotes(project);
        const auto before = targets(project);

        CHECK(splitter.splitNoteAtFrame(&parent, 90, /*addUndoAction=*/false));
        CHECK(project.getNotes().size() == 2);
        Note *first = project.getNoteAtFrame(50);
        Note *second = project.getNoteAtFrame(100);
        CHECK(first != nullptr && second != nullptr);
        CHECK(first->getPencilPitch().size() ==
              static_cast<size_t>(first->getDurationFrames()));
        CHECK(second->getPencilPitch().size() ==
              static_cast<size_t>(second->getDurationFrames()));
        CHECK(first->hasPencilFrames() && second->hasPencilFrames());
        PitchCurveProcessor::rebuildBaseFromNotes(project);
        // Away from the new cut the target is the parent's.
        CHECK(std::abs(targets(project)[60] - before[60]) < 1.0e-3f);
        CHECK(std::abs(targets(project)[120] - before[120]) < 1.0e-3f);

        Note *left = project.getNoteAtFrame(50);
        Note *right = project.getNoteAtFrame(100);
        CHECK(splitter.mergeNotes(left, right));
        CHECK(project.getNotes().size() == 1);
        PitchCurveProcessor::rebuildBaseFromNotes(project);
        const auto after = targets(project);
        for (int i = 0; i < kFrames; ++i)
            CHECK(std::abs(after[i] - before[i]) < 1.0e-3f);
    }

    // ---- Pencil over an active transition join (V3) ----
    {
        std::cout << "transition join\n";
        auto makeJoin = []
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
            for (auto [start, end, midi] :
                 {std::tuple<int, int, float>{40, 140, 60.0f},
                  std::tuple<int, int, float>{140, 240, 64.0f}})
            {
                Note note(start, end, midi);
                note.setSrcStartFrame(start);
                note.setSrcEndFrame(end);
                note.setOriginalMidiNote(midi);
                note.setDeltaPitch(std::vector<float>(
                    static_cast<size_t>(end - start), 0.0f));
                note.setOriginalDeltaPitch(std::vector<float>(
                    static_cast<size_t>(end - start), 0.0f));
                project.addNote(std::move(note));
            }
            project.getNotes()[0].setTransitionOutMs(100);
            PitchCurveProcessor::rebuildBaseFromNotes(project);
            return project;
        };
        auto expectedTarget = [](int global)
        {
            const float t = static_cast<float>(global - 100) / 80.0f;
            return 61.0f + 2.0f * juce::jlimit(0.0f, 1.0f, t);
        };
        auto paintAbsoluteRamp = [&](Note &note, int firstLocal, int lastLocal)
        {
            const int frames = note.getDurationFrames();
            std::vector<float> pitch(static_cast<size_t>(frames), 0.0f);
            std::vector<std::uint8_t> mask(static_cast<size_t>(frames), 0);
            for (int local = firstLocal; local < lastLocal && local < frames;
                 ++local)
            {
                const int global = note.getStartFrame() + local;
                pitch[static_cast<size_t>(local)] =
                    expectedTarget(global) - note.getRenderMidiNote();
                mask[static_cast<size_t>(local)] = 1;
            }
            note.setPencil(std::move(pitch), std::move(mask));
        };

        Project control = makeJoin();
        Project painted = makeJoin();
        paintAbsoluteRamp(painted.getNotes()[0], 60, 100);
        paintAbsoluteRamp(painted.getNotes()[1], 0, 40);
        PitchCurveProcessor::rebuildBaseFromNotes(painted);
        const auto t = targets(painted);
        const auto c = targets(control);

        // The joined run keeps the drawn line through the boundary: no
        // internal ramp and no step between the two notes.
        for (int global = 104; global < 176; ++global)
            CHECK(std::abs(t[global] - expectedTarget(global)) < 1.0e-3f);
        CHECK(std::abs((t[140] - t[139]) - 0.025f) < 1.0e-3f);
        CHECK(std::abs(t[140] - expectedTarget(140)) < 1.0e-3f);
        // The active transition really moved the control away from the drawn
        // line somewhere in its window.
        float controlDifference = 0.0f;
        for (int global = 130; global <= 150; ++global)
            controlDifference = std::max(
                controlDifference,
                std::abs(c[global] - expectedTarget(global)));
        CHECK(controlDifference > 0.1f);

        // The visual outlier filter never cuts a line the user drew, on either
        // side of the join.
        CHECK(!PitchCurveRenderer::shouldBreakForJump(60.0f, 62.0f, true, true));
        CHECK(!PitchCurveRenderer::shouldBreakForJump(60.0f, 62.0f, true, false));
        CHECK(!PitchCurveRenderer::shouldBreakForJump(60.0f, 62.0f, false, true));
        CHECK(PitchCurveRenderer::shouldBreakForJump(60.0f, 62.0f, false, false));
        CHECK(!PitchCurveRenderer::shouldBreakForJump(60.0f, 60.2f, false, false));
        // Outside coverage the F0 is bit-identical to the control.
        for (int global = 0; global < kFrames; ++global)
        {
            if (global >= 100 && global < 180)
                continue;
            CHECK(t[global] == c[global]);
        }

        // Erasing both sides of the stroke reveals the original transition.
        painted.getNotes()[0].clearPencil();
        painted.getNotes()[1].clearPencil();
        PitchCurveProcessor::rebuildBaseFromNotes(painted);
        const auto erased = targets(painted);
        for (int global = 0; global < kFrames; ++global)
            CHECK(std::abs(erased[global] - c[global]) < 1.0e-4f);
    }

    // ---- 0.4.2 (V2.1): one eligibility rule for exact/±1, real gaps and
    //      a silent end that must not cancel the other join ----
    {
        std::cout << "join eligibility\n";
        auto makeTwo = [&](int rightStart, float leftTransitionMs)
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
            for (auto [start, end, midi] :
                 {std::tuple<int, int, float>{40, 140, 60.0f},
                  std::tuple<int, int, float>{rightStart, 240, 64.0f}})
            {
                Note note(start, end, midi);
                note.setSrcStartFrame(start);
                note.setSrcEndFrame(end);
                note.setOriginalMidiNote(midi);
                note.setDeltaPitch(std::vector<float>(
                    static_cast<size_t>(end - start), 0.0f));
                note.setOriginalDeltaPitch(std::vector<float>(
                    static_cast<size_t>(end - start), 0.0f));
                project.addNote(std::move(note));
            }
            project.getNotes()[0].setTransitionOutMs(leftTransitionMs);
            return project;
        };
        auto paintEdges = [](Project &project, float targetMidi)
        {
            for (auto &note : project.getNotes())
            {
                const int frames = note.getDurationFrames();
                const float offset = targetMidi - note.getRenderMidiNote();
                std::vector<float> pitch(static_cast<size_t>(frames), offset);
                std::vector<std::uint8_t> mask(static_cast<size_t>(frames), 1);
                // Leave a gap in the middle of each note so only the joins are
                // covered; the run then reaches the shared edge.
                pitch[0] = offset;
                mask[frames / 3] = 0;
                pitch[frames / 3] = 0.0f;
                note.setPencil(std::move(pitch), std::move(mask));
            }
        };

        // Exact contact: the left note's right edge follows the stroke.
        {
            Project exact = makeTwo(140, 100.0f);
            paintEdges(exact, 62.0f);
            PitchCurveProcessor::rebuildBaseFromNotes(exact);
            CHECK(std::abs(targets(exact)[139] - 62.0f) < 1.0e-3f);
        }

        // ±1 contact: the same rule as the connector, not an exact equality.
        {
            for (int shift : {-1, 1})
            {
                Project shifted = makeTwo(140 + shift, 100.0f);
                paintEdges(shifted, 62.0f);
                PitchCurveProcessor::rebuildBaseFromNotes(shifted);
                // The shifted right note may overlap the last left frame; take
                // a frame that belongs only to the left note in both cases.
                const int leftEdge = shift > 0 ? 139 : 138;
                CHECK(std::abs(targets(shifted)[leftEdge] - 62.0f) <
                      1.0e-3f);
            }
        }

        // A real gap cuts the join: the covered end still ramps.
        {
            Project gap = makeTwo(145, 100.0f);
            paintEdges(gap, 62.0f);
            PitchCurveProcessor::rebuildBaseFromNotes(gap);
            const int leftEdge = 139;
            CHECK(targets(gap)[leftEdge] < 62.0f - 1.0e-3f);
        }

        // A silent left end must not cancel the right join of the same note.
        {
            Project silentEnd = makeTwo(140, 100.0f);
            silentEnd.getAudioData().voicedMask[40] = false; // its own left edge
            paintEdges(silentEnd, 62.0f);
            PitchCurveProcessor::rebuildBaseFromNotes(silentEnd);
            CHECK(std::abs(targets(silentEnd)[139] - 62.0f) < 1.0e-3f);
            // The unconnected left end keeps its own ramp: the first covered
            // frame after the interior hole is blended, not at full target.
            CHECK(targets(silentEnd)[74] < 62.0f - 1.0e-3f);
        }
    }

    // ---- 0.4.3 (V2.4): a partial rebuild keeps a neighbour transition whole ----
    {
        std::cout << "partial rebuild neighbour transition\n";
        auto makeChain = []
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
            for (auto [start, end, midi] :
                 {std::tuple<int, int, float>{40, 90, 60.0f},
                  std::tuple<int, int, float>{90, 113, 60.0f},
                  std::tuple<int, int, float>{113, 170, 67.0f}})
            {
                Note note(start, end, midi);
                note.setSrcStartFrame(start);
                note.setSrcEndFrame(end);
                note.setOriginalMidiNote(midi);
                note.setDeltaPitch(std::vector<float>(
                    static_cast<size_t>(end - start), 0.0f));
                note.setOriginalDeltaPitch(std::vector<float>(
                    static_cast<size_t>(end - start), 0.0f));
                project.addNote(std::move(note));
            }
            // 350 ms transition between the second and third notes: its window
            // is [102, 124], wider than the first note's padded window (122).
            project.getNotes()[1].setTransitionOutMs(350);
            PitchCurveProcessor::rebuildBaseFromNotes(project);
            return project;
        };

        Project project = makeChain();
        Note *first = &project.getNotes()[0];
        // An edit that changes only the first note's delta layer.
        first->setBakedDeltaPitch(std::vector<float>(50, 0.4f));
        PitchCurveProcessor::rebuildDeltaForNotes(project, {first});

        Project full = project;
        PitchCurveProcessor::rebuildBaseFromNotes(full);

        const auto partialTargets = targets(project);
        const auto fullTargets = targets(full);
        float worst = 0.0f;
        int worstFrame = -1;
        for (int i = 0; i < kFrames; ++i)
        {
            const float difference =
                std::abs(partialTargets[static_cast<size_t>(i)] -
                         fullTargets[static_cast<size_t>(i)]);
            if (difference > worst)
            {
                worst = difference;
                worstFrame = i;
            }
        }
        std::printf("recomposicion parcial: peor %.6f st en %d (ventana vecina "
                    "102..124)\n", worst, worstFrame);
        CHECK(worst < 1.0e-4f);
        // The neighbour transition really is active in that window, so the
        // parity above is not comparing two flat curves.
        CHECK(std::abs(fullTargets[113] - fullTargets[112]) > 0.5f);
    }

    // ---- 0.4.4: two touching strokes at different heights keep their ramps ----
    {
        std::cout << "touching strokes at different heights\n";
        Project project;
        auto &audio = project.getAudioData();
        audio.sampleRate = SAMPLE_RATE;
        audio.f0.assign(kFrames, midiToFreq(60.0f));
        audio.basePitch.assign(kFrames, 60.0f);
        audio.baseF0.assign(kFrames, midiToFreq(60.0f));
        audio.deltaPitch.assign(kFrames, 0.0f);
        audio.voicedMask.assign(kFrames, true);
        audio.melSpectrogram.assign(kFrames, std::vector<float>(NUM_MELS, 0.0f));
        for (auto [start, end] : {std::tuple<int, int>{40, 90},
                                  std::tuple<int, int>{90, 140}})
        {
            Note note(start, end, 60.0f);
            note.setSrcStartFrame(start);
            note.setSrcEndFrame(end);
            note.setOriginalMidiNote(60.0f);
            note.setDeltaPitch(std::vector<float>(
                static_cast<size_t>(end - start), 0.0f));
            note.setOriginalDeltaPitch(std::vector<float>(
                static_cast<size_t>(end - start), 0.0f));
            project.addNote(std::move(note));
        }

        // The first stroke ends at the shared edge at +2 st; the second starts
        // at the shared edge at -1 st. They touch but are not one contour.
        auto paintRun = [](Note &note, int first, int last, float offset)
        {
            const int frames = note.getDurationFrames();
            std::vector<float> pitch(static_cast<size_t>(frames), 0.0f);
            std::vector<std::uint8_t> mask(static_cast<size_t>(frames), 0);
            for (int i = first; i < last && i < frames; ++i)
            {
                pitch[static_cast<size_t>(i)] = offset;
                mask[static_cast<size_t>(i)] = 1;
            }
            note.setPencil(std::move(pitch), std::move(mask));
        };
        paintRun(project.getNotes()[0], 25, 50, 2.0f);
        paintRun(project.getNotes()[1], 0, 25, -1.0f);
        PitchCurveProcessor::rebuildBaseFromNotes(project);

        const auto t = targets(project);
        const float leftEdge = t[89];
        const float rightEdge = t[90];
        std::printf("trazos que se tocan: %.3f -> %.3f st (salto %.3f)\n",
                    leftEdge, rightEdge, std::abs(rightEdge - leftEdge));
        CHECK(std::abs(leftEdge - 62.0f) > 0.2f);  // the end ramps
        CHECK(std::abs(rightEdge - 59.0f) > 0.2f); // the start ramps
        CHECK(std::abs(rightEdge - leftEdge) < 0.5f);
    }

    // ---- Undo/redo is exact ----
    {
        std::cout << "undo and redo\n";
        Project project = makeProject();
        Note &note = project.getNotes().front();
        const auto beforePitch = note.getPencilPitch();
        const auto beforeMask = note.getPencilMask();
        paint(note, 30, 70, 2.0f);
        PencilAction::Entry entry;
        entry.note = &note;
        entry.beforePitch = beforePitch;
        entry.beforeMask = beforeMask;
        entry.afterPitch = note.getPencilPitch();
        entry.afterMask = note.getPencilMask();
        PencilAction action(project, {entry});
        action.redo();
        CHECK(std::abs(targets(project)[40 + 50] - 62.0f) < 1.0e-3f);
        action.undo();
        CHECK(note.getPencilPitch().empty());
        CHECK(std::abs(targets(project)[40 + 50] - 60.0f) < 1.0e-3f);
        action.redo();
        CHECK(std::abs(targets(project)[40 + 50] - 62.0f) < 1.0e-3f);
    }

    // ---- Reset: pitch reset clears pencil; hasPitchEdits sees it ----
    {
        std::cout << "reset\n";
        Project project = makeProject();
        Note &note = project.getNotes().front();
        paint(note, 30, 70, 2.0f);
        CHECK(pianoRollEditState::hasPitchEdits(note));
        NoteEditState::defaultsFor(note).applyTo(note);
        CHECK(!note.hasPencilFrames());
        CHECK(!pianoRollEditState::hasPitchEdits(note));
    }

    // ---- JSON and binary archive ----
    {
        std::cout << "persistence\n";
        Project project = makeProject();
        paint(project.getNotes().front(), 20, 80, -1.25f);
        PitchCurveProcessor::rebuildBaseFromNotes(project);

        const auto json = ProjectSerializer::toJson(project, false, true);
        Project loadedJson;
        CHECK(ProjectSerializer::fromJson(loadedJson, json));
        CHECK(loadedJson.getNotes().front().hasPencilFrames());
        CHECK(std::abs(loadedJson.getNotes().front().getPencilPitch()[50] + 1.25f) <
              1.0e-3f);

        auto old = json;
        if (auto *notes = old.getProperty("notes", juce::var()).getArray())
        {
            for (auto &noteVar : *notes)
                if (auto *noteObj = noteVar.getDynamicObject())
                {
                    noteObj->removeProperty("pencilPitch");
                    noteObj->removeProperty("pencilMask");
                }
        }
        Project legacy;
        CHECK(ProjectSerializer::fromJson(legacy, old));
        CHECK(!legacy.getNotes().front().hasPencilFrames());

        juce::MemoryBlock archive;
        CHECK(ProjectSerializer::toBinaryArchive(project, archive));
        Project loadedArchive;
        CHECK(ProjectSerializer::fromBinaryArchive(
            loadedArchive, archive.getData(), archive.getSize()));
        CHECK(loadedArchive.getNotes().front().hasPencilFrames());
        CHECK(std::abs(loadedArchive.getNotes().front().getPencilPitch()[50] +
                       1.25f) < 1.0e-3f);
    }

    std::cout << "PencilModelTests: ok\n";
    return 0;
}
