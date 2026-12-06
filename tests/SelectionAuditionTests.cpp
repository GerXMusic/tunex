// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.4.0 (V2) - vocal audition on an explicit single-note selection.
//
// Criterion fixed in D-444 before measuring:
//   1. Only an explicit single-note click with the Main tool, when the
//      transport is stopped, asks for the preview. Drags, multi-selections,
//      modifier clicks, the pencil and empty canvas never do.
//   2. The preview is one short pass of the edited take (source slice as the
//      explicit fallback), at most 600 ms, with soft 5 ms edges; it never
//      starts the transport, edits or resynthesises.
//   3. A second click replaces the previous pass (one audible voice), and
//      transport play cancels it.

#include "../Source/Audio/EditorController.h"
#include "../Source/UI/MainComponent.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/PianoRoll/PianoRollInteractionContext.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/Core/OnnxRuntime.h"
#include "TestAssert.h"
#include <onnxruntime_cxx_api.h>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

namespace
{
std::vector<std::string> calls;
std::vector<juce::AudioBuffer<float>> auditionBuffers;

int count(const std::string &call)
{
    int n = 0;
    for (const auto &c : calls)
        n += c == call ? 1 : 0;
    return n;
}

void pump(int ms)
{
    const auto end = juce::Time::getMillisecondCounterHiRes() + ms;
    while (juce::Time::getMillisecondCounterHiRes() < end)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(5);
}

Note makeNote(int start, int end, float midi)
{
    Note note(start, end, midi);
    note.setSrcStartFrame(start);
    note.setSrcEndFrame(end);
    note.setOriginalMidiNote(midi);
    note.setDeltaPitch(std::vector<float>(static_cast<size_t>(end - start), 0.0f));
    return note;
}

void fillSine(juce::AudioBuffer<float> &buffer, float amplitude)
{
    for (int i = 0; i < buffer.getNumSamples(); ++i)
        buffer.setSample(0, i,
                         amplitude * static_cast<float>(std::sin(
                                         juce::MathConstants<double>::twoPi * 261.6 * i /
                                         SAMPLE_RATE)));
}

void setUpProject(Project &project)
{
    constexpr int frames = 800;
    auto &audio = project.getAudioData();
    audio.sampleRate = SAMPLE_RATE;
    audio.waveform.setSize(1, frames * HOP_SIZE);
    fillSine(audio.waveform, 0.8f);
    audio.originalWaveform.setSize(1, frames * HOP_SIZE);
    fillSine(audio.originalWaveform, 0.2f);
    audio.f0.assign(frames, 261.6f);
    audio.basePitch.assign(frames, 60.0f);
    audio.deltaPitch.assign(frames, 0.0f);
    audio.voicedMask.assign(frames, true);
    audio.melSpectrogram.assign(frames, std::vector<float>(1, 0.0f));
    project.addNote(makeNote(100, 140, 60.0f));
    project.addNote(makeNote(200, 290, 64.0f));
}
} // namespace

// Friend of MainComponent (see there).
struct MainComponentTestAccess
{
    MainComponent &mc;
    using Source = AuditionOutput::Source;

    Source owner() const { return mc.auditionOutput.owner(); }
    bool active() const { return mc.selectionAuditionActive; }
    void enable(bool on) { mc.selectionAuditionEnabled = on; }
    bool enabled() const { return mc.selectionAuditionEnabled; }
    void setPlaying(bool playing) { mc.isPlaying = playing; }
    void select(const Note &note) { mc.auditionSelectedNote(note); }
    void cancel() { mc.cancelSelectionAudition(); }
    void play() { mc.play(); }

    static void wire(MainComponent &mc, EditorController &controller,
                     PitchUndoManager &history)
    {
        mc.editorController = &controller;
        mc.undoManager = &history;
        mc.pianoRoll.setProject(controller.getProject());
        mc.pianoRoll.setUndoManager(&history);
    }
};

namespace
{
juce::MouseEvent makeEvent(const juce::Component &c, juce::Point<float> at,
                           bool dragged, juce::ModifierKeys mods)
{
    static auto source = juce::Desktop::getInstance().getMainMouseSource();
    return juce::MouseEvent(source, at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                            const_cast<juce::Component *>(&c),
                            const_cast<juce::Component *>(&c),
                            juce::Time::getCurrentTime(), at,
                            juce::Time::getCurrentTime(), 1, dragged);
}

// Piano roll click path: real mouseDown / mouseDrag / mouseUp on the canvas.
struct RollFixture
{
    Project project;
    PianoRollComponent roll;
    PitchUndoManager history;
    int auditionCalls = 0;
    int cancelCalls = 0;
    float auditionMidi = 0.0f;

    RollFixture()
    {
        setUpProject(project);
        roll.setSize(900, 420);
        roll.setProject(&project);
        roll.setUndoManager(&history);
        roll.resized();
        // Keep midi 60 in the middle of the canvas (the default view opens
        // higher up, for these small synthetic projects).
        roll.setScrollY((MAX_MIDI_NOTE - 60.0f) * roll.getPixelsPerSemitone() +
                        roll.getPixelsPerSemitone() * 0.5f -
                        (roll.getHeight() - PianoRollComponent::headerHeight) * 0.5);
        roll.onNoteSelectedAudition = [this](const Note &note)
        {
            ++auditionCalls;
            auditionMidi = note.getAdjustedMidiNote();
        };
        roll.onProjectAuditionCancelRequested = [this]() { ++cancelCalls; };
    }

    Note &note() { return project.getNotes().front(); }

    juce::Point<float> pointForNote(float midi)
    {
        const Note *target = &note();
        for (const auto &candidate : project.getNotes())
            if (std::abs(candidate.getAdjustedMidiNote() - midi) < 0.01f)
                target = &candidate;
        const float x = framesToSeconds(target->getStartFrame() +
                                        target->getDurationFrames() / 2) *
                        roll.getPixelsPerSecond();
        const float y = (MAX_MIDI_NOTE - midi) * roll.getPixelsPerSemitone() +
                        roll.getPixelsPerSemitone() * 0.5f;
        return {x + PianoRollComponent::pianoKeysWidth -
                    static_cast<float>(roll.getScrollX()),
                y + PianoRollComponent::headerHeight -
                    static_cast<float>(roll.getScrollY())};
    }

    void click(float midi, juce::ModifierKeys mods = juce::ModifierKeys::leftButtonModifier)
    {
        mouseDown(midi, mods);
        mouseUp(midi, mods);
    }

    void mouseDown(float midi, juce::ModifierKeys mods = juce::ModifierKeys::leftButtonModifier)
    {
        const auto down = makeEvent(roll, pointForNote(midi), false, mods);
        roll.mouseDown(down);
    }

    void mouseUp(float midi, juce::ModifierKeys mods = juce::ModifierKeys::leftButtonModifier)
    {
        const auto up = makeEvent(roll, pointForNote(midi), false, mods);
        roll.mouseUp(up);
    }

    void drag(float midi, float deltaY)
    {
        const auto at = pointForNote(midi);
        const auto down = makeEvent(roll, at, false, juce::ModifierKeys::leftButtonModifier);
        roll.mouseDown(down);
        const auto moved = makeEvent(roll, at.translated(0.0f, deltaY), true,
                                     juce::ModifierKeys::leftButtonModifier);
        roll.mouseDrag(moved);
        roll.mouseUp(moved);
    }
};
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    CHECK(OnnxRuntime::useLinkedRuntimeForTesting());
    using Source = AuditionOutput::Source;

    auto run = [](const char *name, auto scenario)
    {
        EditorController controller(false);
        PitchUndoManager history(100);
        MainComponent mc(false);
        setUpProject(*controller.getProject());
        MainComponentTestAccess::wire(mc, controller, history);
        mc.setOnRequestBackendPreview(
            [](const Project &, int start, int end)
            { calls.push_back("preview " + std::to_string(start) + "-" + std::to_string(end)); });
        mc.setOnStopBackendPreview([] { calls.push_back("preview stop"); });
        mc.setOnRequestDragAudition(
            [](const juce::AudioBuffer<float> &buffer, double, bool whole, int)
            {
                calls.push_back(whole ? "loop whole" : "loop seamless");
                auditionBuffers.push_back(buffer);
            });
        mc.setOnStopDragAudition([] { calls.push_back("loop stop"); });
        calls.clear();
        auditionBuffers.clear();
        MainComponentTestAccess access{mc};
        std::cout << name << "\n";
        scenario(access, *controller.getProject());
    };

    // ---- The click filter (real piano roll mouse path) ----
    {
        std::cout << "selection click filter\n";
        RollFixture f;
        f.click(60.0f);
        CHECK(f.auditionCalls == 1 && std::abs(f.auditionMidi - 60.0f) < 0.01f);

        // Pencil tool: selection clicks never preview.
        f.auditionCalls = 0;
        f.roll.setCurrentEditorTool(EditorTool::Pencil);
        f.click(60.0f);
        CHECK(f.auditionCalls == 0);
        f.roll.setCurrentEditorTool(EditorTool::Main);

        // A new plain click on the selected note previews again; a shift-click
        // that builds a multi-selection does not.
        f.auditionCalls = 0;
        f.click(60.0f);
        CHECK(f.auditionCalls == 1);
        f.auditionCalls = 0;
        f.click(64.0f, juce::ModifierKeys::leftButtonModifier |
                           juce::ModifierKeys::shiftModifier);
        CHECK(f.auditionCalls == 0);

        // 0.4.1 (V2): the pass starts on mouse down, before mouse up, and
        // mouse up neither restarts nor cuts it.
        f.roll.getInteractionContext().clearNoteSelection();
        f.auditionCalls = 0;
        f.cancelCalls = 0;
        f.mouseDown(60.0f);
        CHECK(f.auditionCalls == 1);
        f.mouseUp(60.0f);
        CHECK(f.auditionCalls == 1 && f.cancelCalls == 0);

        // A drag starts the voice on the press and cancels it once the
        // threshold is passed, handing over to the drag feedback.
        f.auditionCalls = 0;
        f.cancelCalls = 0;
        f.drag(60.0f, -24.0f);
        CHECK(f.auditionCalls == 1 && f.cancelCalls == 1);
    }

    // ---- Controller: opt-in, transport and material exclusions ----
    run("opt-in and exclusions", [](MainComponentTestAccess &a, Project &project)
    {
        a.enable(false);
        Note &note = project.getNotes().front();
        a.select(note);
        CHECK(calls.empty() && a.owner() == Source::None);

        a.enable(true);
        a.setPlaying(true);
        a.select(note);
        CHECK(calls.empty() && a.owner() == Source::None);

        a.setPlaying(false);
        Note muted = note;
        muted.setMuted(true);
        a.select(muted);
        CHECK(calls.empty());
        muted.setMuted(false);
        muted.setDeleted(true);
        a.select(muted);
        CHECK(calls.empty());
        muted.setDeleted(false);
        muted.setRest(true);
        a.select(muted);
        CHECK(calls.empty());
    });

    // ---- Controller: edited take vs explicit source fallback ----
    run("edited take and fallback", [](MainComponentTestAccess &a, Project &project)
    {
        a.enable(true);
        Note &note = project.getNotes().front();
        a.select(note);
        CHECK(count("preview 100-140") == 1 && count("loop whole") == 1);
        CHECK(a.owner() == Source::NoteSelection && a.active());
        CHECK(auditionBuffers.size() == 1);
        const auto &fallback = auditionBuffers.back();
        // Fallback uses originalWaveform (0.2), not the composite (0.8).
        float fallbackPeak = 0.0f;
        for (int i = 0; i < fallback.getNumSamples(); ++i)
            fallbackPeak = std::max(fallbackPeak, std::abs(fallback.getSample(0, i)));
        CHECK(fallbackPeak > 0.15f && fallbackPeak < 0.25f);

        // Edited take: the composite at the note's rendered range wins.
        auditionBuffers.clear();
        calls.clear();
        note.setRenderedEdit(true);
        a.select(note);
        CHECK(auditionBuffers.size() == 1);
        const auto &edited = auditionBuffers.back();
        float editedPeak = 0.0f;
        for (int i = 0; i < edited.getNumSamples(); ++i)
            editedPeak = std::max(editedPeak, std::abs(edited.getSample(0, i)));
        CHECK(editedPeak > 0.7f);
        CHECK(edited.getSample(0, 0) < 0.05f);
        CHECK(edited.getSample(0, edited.getNumSamples() - 1) == 0.0f);
        a.cancel();
        CHECK(a.owner() == Source::None && !a.active());
    });

    // ---- Controller: a stereo take keeps its L/R pair ----
    run("stereo fallback keeps channels", [](MainComponentTestAccess &a, Project &project)
    {
        auto &audio = project.getAudioData();
        const int samples = audio.originalWaveform.getNumSamples();
        audio.originalWaveform.setSize(2, samples);
        for (int i = 0; i < samples; ++i)
        {
            const float wave = static_cast<float>(std::sin(
                juce::MathConstants<double>::twoPi * 261.6 * i / SAMPLE_RATE));
            audio.originalWaveform.setSample(0, i, 0.30f * wave);
            audio.originalWaveform.setSample(1, i, 0.10f * wave);
        }
        a.enable(true);
        a.select(project.getNotes().front());
        CHECK(auditionBuffers.size() == 1);
        const auto &fragment = auditionBuffers.back();
        CHECK(fragment.getNumChannels() == 2);
        float leftPeak = 0.0f, rightPeak = 0.0f;
        for (int i = 0; i < fragment.getNumSamples(); ++i)
        {
            leftPeak = std::max(leftPeak, std::abs(fragment.getSample(0, i)));
            rightPeak = std::max(rightPeak, std::abs(fragment.getSample(1, i)));
        }
        CHECK(leftPeak > 0.29f && leftPeak < 0.31f);
        CHECK(rightPeak > 0.09f && rightPeak < 0.11f);
        CHECK(fragment.getSample(0, 0) < 0.05f);
        a.cancel();
    });

    // ---- Controller: one pass cap, replacement and transport ----
    run("one pass, replacement and play", [](MainComponentTestAccess &a, Project &project)
    {
        a.enable(true);
        Note &note = project.getNotes()[1];
        a.select(note);
        const int samples = auditionBuffers.back().getNumSamples();
        const int maxFragment = static_cast<int>(0.6 * SAMPLE_RATE);
        CHECK(samples <= maxFragment + static_cast<int>(0.31 * SAMPLE_RATE));

        // A new click replaces the previous pass in the same single output.
        calls.clear();
        a.select(note);
        CHECK(count("loop stop") == 1 && count("loop whole") == 1);
        CHECK(a.owner() == Source::NoteSelection);

        // Transport play cancels it.
        calls.clear();
        a.play();
        CHECK(count("loop stop") == 1 && a.owner() == Source::None && !a.active());
    });

    // ---- The selected preview stops by itself inside the silent tail ----
    run("auto stop", [](MainComponentTestAccess &a, Project &project)
    {
        a.enable(true);
        a.select(project.getNotes().front());
        CHECK(a.active());
        pump(700);
        CHECK(!a.active() && a.owner() == Source::None);
    });

    std::cout << "SelectionAuditionTests: ok\n";
    return 0;
}
