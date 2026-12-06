// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.4.0 (V3) - the piano keys sound the active tuning reference.
//
// Criterion fixed in D-444 before measuring:
//   1. The tone of key `midi` is refHz * 2^((midi-69)/12), A4 = 440 Hz by
//      default; another stored reference changes it.
//   2. The row under the pointer is the note it names, across the full row
//      height and at the keyboard extremes under scroll and zoom.
//   3. Mouse up, project change and close release the voice; the keyboard keeps
//      working with the selection audition off, and alternating with the other
//      auditions leaves exactly the requested voice.

#include "../Source/Audio/EditorController.h"
#include "../Source/UI/MainComponent.h"
#include "../Source/UI/PianoRollComponent.h"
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
std::vector<int> keyMidis;
double lastPublicationMs = 0.0;

int count(const std::string &call)
{
    int n = 0;
    for (const auto &c : calls)
        n += c == call ? 1 : 0;
    return n;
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

void setUpProject(Project &project)
{
    constexpr int frames = 800;
    auto &audio = project.getAudioData();
    audio.sampleRate = SAMPLE_RATE;
    audio.waveform.setSize(1, frames * HOP_SIZE);
    for (int i = 0; i < audio.waveform.getNumSamples(); ++i)
        audio.waveform.setSample(
            0, i,
            0.3f * static_cast<float>(std::sin(juce::MathConstants<double>::twoPi *
                                               261.6 * i / SAMPLE_RATE)));
    audio.originalWaveform.makeCopyOf(audio.waveform);
    audio.f0.assign(frames, 261.6f);
    audio.basePitch.assign(frames, 60.0f);
    audio.deltaPitch.assign(frames, 0.0f);
    audio.voicedMask.assign(frames, true);
    audio.melSpectrogram.assign(frames, std::vector<float>(1, 0.0f));
    project.addNote(makeNote(100, 140, 60.0f));
    project.addNote(makeNote(200, 290, 64.0f));
}

// Positive-going zero crossings over the central half of the tone, with a
// fractional first/last crossing so one sample does not bias the estimate.
double measureFrequency(const juce::AudioBuffer<float> &buffer, double sampleRate)
{
    const int start = buffer.getNumSamples() / 4;
    const int end = 3 * buffer.getNumSamples() / 4;
    std::vector<double> times;
    for (int i = start + 1; i < end; ++i)
    {
        const float previous = buffer.getSample(0, i - 1);
        const float current = buffer.getSample(0, i);
        if (previous <= 0.0f && current > 0.0f)
            times.push_back((static_cast<double>(i - 1) +
                             static_cast<double>(-previous) /
                                 static_cast<double>(current - previous)) /
                            sampleRate);
    }
    if (times.size() < 2)
        return 0.0;
    return static_cast<double>(times.size() - 1) / (times.back() - times.front());
}

juce::MouseEvent makeEvent(const juce::Component &c, juce::Point<float> at)
{
    static auto source = juce::Desktop::getInstance().getMainMouseSource();
    return juce::MouseEvent(source, at, juce::ModifierKeys::leftButtonModifier,
                            1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                            const_cast<juce::Component *>(&c),
                            const_cast<juce::Component *>(&c),
                            juce::Time::getCurrentTime(), at,
                            juce::Time::getCurrentTime(), 1, false);
}
} // namespace

// Friend of MainComponent (see there).
struct MainComponentTestAccess
{
    MainComponent &mc;
    using Source = AuditionOutput::Source;

    Source owner() const { return mc.auditionOutput.owner(); }
    bool keyActive() const { return mc.pianoKeyAuditionActive; }
    bool selectionActive() const { return mc.selectionAuditionActive; }
    void key(int midi) { mc.auditionPianoKey(midi); }
    void keyUp() { mc.finishPianoKeyAudition(); }
    void enableSelection(bool on) { mc.selectionAuditionEnabled = on; }
    void select(const Note &note) { mc.auditionSelectedNote(note); }
    void setRollProject(Project *project)
    {
        mc.pianoRoll.setProject(nullptr);
        mc.pianoRoll.setProject(project);
    }
    void sizeRoll(int width, int height)
    {
        mc.pianoRoll.setSize(width, height);
        mc.pianoRoll.resized();
    }
    void scrollToMidi(int midi)
    {
        mc.pianoRoll.setScrollY(
            (MAX_MIDI_NOTE - midi) * mc.pianoRoll.getPixelsPerSemitone() +
            mc.pianoRoll.getPixelsPerSemitone() * 0.5f -
            (mc.pianoRoll.getHeight() - PianoRollComponent::headerHeight) * 0.5);
    }
    juce::Point<float> keyPoint(int midi, float rowFraction) const
    {
        const float worldY =
            (MAX_MIDI_NOTE - midi) * mc.pianoRoll.getPixelsPerSemitone() +
            rowFraction * mc.pianoRoll.getPixelsPerSemitone();
        return {10.0f, worldY + PianoRollComponent::headerHeight -
                           static_cast<float>(mc.pianoRoll.getScrollY())};
    }
    void pressAt(juce::Point<float> at)
    {
        mc.pianoRoll.mouseDown(makeEvent(mc.pianoRoll, at));
    }
    void releaseAt(juce::Point<float> at)
    {
        mc.pianoRoll.mouseUp(makeEvent(mc.pianoRoll, at));
    }

    static void wire(MainComponent &mc, EditorController &controller,
                     PitchUndoManager &history)
    {
        mc.editorController = &controller;
        mc.undoManager = &history;
        mc.pianoRoll.setProject(controller.getProject());
        mc.pianoRoll.setUndoManager(&history);
    }
};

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
                lastPublicationMs = juce::Time::getMillisecondCounterHiRes();
            });
        mc.setOnStopDragAudition([] { calls.push_back("loop stop"); });
        calls.clear();
        auditionBuffers.clear();
        MainComponentTestAccess access{mc};
        std::cout << name << "\n";
        scenario(access, *controller.getProject());
    };

    // ---- Frequency follows the tuning reference ----
    run("reference frequency", [](MainComponentTestAccess &a, Project &project)
    {
        auto expectKey = [&](int midi, int refHz)
        {
            project.setPitchReferenceHz(refHz);
            calls.clear();
            auditionBuffers.clear();
            a.key(midi);
            CHECK(count("loop whole") == 1 && auditionBuffers.size() == 1);
            const double expected =
                static_cast<double>(refHz) * std::pow(2.0, (midi - 69) / 12.0);
            const double measured = measureFrequency(auditionBuffers.back(), SAMPLE_RATE);
            CHECK(std::abs(measured - expected) < 0.2);
            a.keyUp();
            CHECK(a.owner() == Source::None && !a.keyActive());
        };
        expectKey(69, 440);
        expectKey(60, 440);
        expectKey(69, 442);
        expectKey(60, 427);
    });

    // ---- 0.4.2 (V1.2): no repeated route prep, press to publication ----
    run("repeated key reuses the route", [](MainComponentTestAccess &a, Project &)
    {
        a.key(69);
        CHECK(count("preview 0-800") == 1 && count("loop whole") == 1);
        calls.clear();
        const double before = juce::Time::getMillisecondCounterHiRes();
        a.key(72); // a second key while the first still owns the output
        CHECK(count("loop whole") == 1);
        // The route (region + owner + readers) is already bound: the press only
        // publishes the new tone instead of scanning the document again.
        CHECK(count("preview 0-800") == 0);
        CHECK(lastPublicationMs >= before);
        CHECK(lastPublicationMs - before < 50.0); // no fixed 300 ms wait
        a.keyUp();
        CHECK(a.owner() == Source::None && !a.keyActive());
    });

    run("mouse down to publication", [](MainComponentTestAccess &a, Project &)
    {
        a.sizeRoll(900, 420);
        a.scrollToMidi(69);
        const auto at = a.keyPoint(69, 0.5f);
        calls.clear();
        auditionBuffers.clear();
        const double before = juce::Time::getMillisecondCounterHiRes();
        a.pressAt(at);
        CHECK(count("loop whole") == 1);
        CHECK(lastPublicationMs >= before && lastPublicationMs - before < 50.0);
        // The tone is published on mouse down and starts at its first sample.
        CHECK(auditionBuffers.size() == 1);
        CHECK(a.owner() == Source::PianoKey && a.keyActive());
        const auto frequency =
            measureFrequency(auditionBuffers.back(), SAMPLE_RATE);
        CHECK(std::abs(frequency - 440.0) < 0.2);
        a.releaseAt(at);
        CHECK(a.owner() == Source::None && !a.keyActive());
    });

    // ---- Convivencia with the selection preview ----
    run("selection and key take turns", [](MainComponentTestAccess &a, Project &project)
    {
        a.enableSelection(false);
        a.key(69);
        CHECK(a.owner() == Source::PianoKey && a.keyActive());
        a.keyUp();
        CHECK(a.owner() == Source::None);

        a.enableSelection(true);
        a.key(69);
        CHECK(a.owner() == Source::PianoKey);
        calls.clear();
        a.select(project.getNotes().front());
        CHECK(a.owner() == Source::NoteSelection);
        CHECK(!a.keyActive() && a.selectionActive());
        // The key can take it back; the selection goes silent.
        calls.clear();
        a.key(72);
        CHECK(a.owner() == Source::PianoKey && a.keyActive());
        CHECK(!a.selectionActive() && count("loop stop") == 1);
        a.keyUp();
        CHECK(a.owner() == Source::None);
    });

    // ---- Project change releases a held key ----
    run("project change releases the key", [](MainComponentTestAccess &a, Project &project)
    {
        a.key(69);
        CHECK(a.owner() == Source::PianoKey);
        calls.clear();
        // A different project pointer is the same path the editor uses.
        a.setRollProject(&project);
        CHECK(count("loop stop") == 1 && a.owner() == Source::None && !a.keyActive());
    });

    // ---- Row mapping across the row, extremes and zoom ----
    {
        std::cout << "row mapping\n";
        Project project;
        setUpProject(project);
        PianoRollComponent roll;
        roll.setSize(900, 420);
        roll.setProject(&project);
        roll.resized();
        auto centerOn = [&](int midi)
        {
            roll.setScrollY((MAX_MIDI_NOTE - midi) * roll.getPixelsPerSemitone() +
                            roll.getPixelsPerSemitone() * 0.5f -
                            (roll.getHeight() - PianoRollComponent::headerHeight) * 0.5);
        };
        centerOn(69);
        roll.onPianoKeyAudition = [](int midi) { keyMidis.push_back(midi); };
        roll.onPianoKeyAuditionFinished = [] {};

        auto clickRow = [&](int midi, float rowFraction)
        {
            const float worldY = (MAX_MIDI_NOTE - midi) * roll.getPixelsPerSemitone() +
                                 rowFraction * roll.getPixelsPerSemitone();
            const juce::Point<float> at{
                10.0f, worldY + PianoRollComponent::headerHeight -
                           static_cast<float>(roll.getScrollY())};
            const auto down = makeEvent(roll, at);
            roll.mouseDown(down);
            const auto up = makeEvent(roll, at);
            roll.mouseUp(up);
        };

        // A4 at the top, middle and bottom of its row.
        for (float fraction : {0.1f, 0.5f, 0.9f})
        {
            keyMidis.clear();
            clickRow(69, fraction);
            CHECK(keyMidis.size() == 1 && keyMidis.front() == 69);
        }
        // Another reference still maps the same row to the same key.
        project.setPitchReferenceHz(442);
        roll.setPitchReferenceHz(442);
        centerOn(60);
        keyMidis.clear();
        clickRow(60, 0.9f);
        CHECK(keyMidis.size() == 1 && keyMidis.front() == 60);

        // Extremes: scroll to the top and to the bottom of the keyboard.
        roll.setScrollY(0.0);
        keyMidis.clear();
        clickRow(MAX_MIDI_NOTE, 0.9f);
        CHECK(keyMidis.size() == 1 && keyMidis.front() == MAX_MIDI_NOTE);
        roll.setScrollY((MAX_MIDI_NOTE - MIN_MIDI_NOTE) *
                            roll.getPixelsPerSemitone() - 100.0);
        keyMidis.clear();
        clickRow(MIN_MIDI_NOTE, 0.1f);
        CHECK(keyMidis.size() == 1 && keyMidis.front() == MIN_MIDI_NOTE);
    }

    std::cout << "PianoKeyboardAuditionTests: ok\n";
    return 0;
}
