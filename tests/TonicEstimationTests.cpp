// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.4.0 (V4) - estimated key in the piano roll.
//
// Criterion fixed in D-444 before measuring: at least 4 valid analysed notes
// and 3 pitch classes; the winning major root fits >= 75 % and beats the second
// strictly; the relative minor needs a strictly larger tonic count; anything
// else is "no estimate". Do mayor by default is NOT a detection.

#include "../Source/Domain/ScaleUtils.h"
#include "../Source/Models/Project.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/PianoRoll/PianoKeysRenderer.h"
#include "../Source/UI/PianoRoll/CoordinateMapper.h"
#include "../Source/Utils/Core/Localization.h"
#include "../Source/Utils/UI/Theme.h"
#include "TestAssert.h"
#include <cmath>
#include <iostream>
#include <vector>

namespace
{
Note makeNote(float midi, int index)
{
    Note note(index * 100, index * 100 + 90, midi);
    note.setSrcStartFrame(index * 100);
    note.setSrcEndFrame(index * 100 + 90);
    note.setOriginalMidiNote(midi);
    return note;
}

void addChord(Project &project, std::initializer_list<float> pitches,
              int repeats = 1)
{
    int index = static_cast<int>(project.getNotes().size());
    for (int r = 0; r < repeats; ++r)
        for (float pitch : pitches)
            project.addNote(makeNote(pitch, index++));
}

Project makeProject(std::initializer_list<float> pitches, int repeats = 1)
{
    Project project;
    addChord(project, pitches, repeats);
    return project;
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    std::cout << "tonic estimation\n";

    // Major outside Do: F# major, tonic F# repeated.
    {
        Project project = makeProject({66, 68, 70, 71, 73, 75, 66}); // F# G# A# B C# D# F#
        int root = -1;
        ScaleMode mode = ScaleMode::Chromatic;
        CHECK(ScaleUtils::detectMajorOrRelativeMinor(project, root, mode));
        CHECK(root == 6 && mode == ScaleMode::Major);
        ScaleUtils::detectAndApplyScale(project);
        CHECK(project.hasDetectedKey() && project.getDetectedScaleRootNote() == 6);
        const auto label = PianoRollComponent::estimatedKeyLabel(&project);
        CHECK(label.contains("F#"));
        CHECK(label.startsWith(TR("scale.estimated")));
    }

    // Relative minor with its own tonic evidence: A minor over C major.
    {
        Project project = makeProject({57, 60, 64, 69, 72, 76, 81}); // A C E A C E A
        int root = -1;
        ScaleMode mode = ScaleMode::Chromatic;
        CHECK(ScaleUtils::detectMajorOrRelativeMinor(project, root, mode));
        CHECK(root == 9 && mode == ScaleMode::Minor);
    }

    // Ambiguous major fit: no estimate.
    {
        // The C/G major overlap: both keys fit all six notes and both tonics
        // are counted once, so the histogram carries no winner.
        Project project = makeProject({60, 67, 62, 69, 64, 71});
        int root = -1;
        ScaleMode mode = ScaleMode::Chromatic;
        CHECK(!ScaleUtils::detectMajorOrRelativeMinor(project, root, mode));
        ScaleUtils::detectAndApplyScale(project);
        CHECK(!project.hasDetectedKey());
        CHECK(PianoRollComponent::estimatedKeyLabel(&project) ==
              TR("scale.no_estimate"));
    }

    // Insufficient evidence: too few notes, rests and invalid values.
    {
        Project few = makeProject({60, 64, 67});
        int fewRoot = 0;
        ScaleMode fewMode = ScaleMode::Major;
        CHECK(!ScaleUtils::detectMajorOrRelativeMinor(few, fewRoot, fewMode));
        Project rests;
        Note a(0, 100, 60.0f);
        a.setRest(true);
        Note b(100, 200, 64.0f);
        b.setDeleted(true);
        Note c(200, 300, 67.0f);
        c.setGap(true);
        Note d(300, 400, 72.0f);
        rests.addNote(a);
        rests.addNote(b);
        rests.addNote(c);
        rests.addNote(d);
        int root = 0;
        ScaleMode mode = ScaleMode::Major;
        CHECK(!ScaleUtils::detectMajorOrRelativeMinor(rests, root, mode));
        Project invalid;
        Note bad(0, 100, 60.0f);
        bad.setMidiNote(std::nanf(""));
        invalid.addNote(bad);
        addChord(invalid, {60, 62, 64, 65, 67, 69, 71}); // full C major
        CHECK(ScaleUtils::detectMajorOrRelativeMinor(invalid, root, mode));
        CHECK(root == 0 && mode == ScaleMode::Major);
    }

    // A new project defaults to Do mayor but has no detection.
    {
        Project project;
        CHECK(!project.hasDetectedKey());
        CHECK(PianoRollComponent::estimatedKeyLabel(&project) ==
              TR("scale.no_estimate"));
    }

    // Manual key and detected suggestion stay independent.
    {
        Project project = makeProject({66, 68, 70, 71, 73, 75, 66});
        project.setUseProjectKey(true);
        project.getMacroParameters()->projectKeyInitialized = true;
        project.setProjectKey(2, ScaleMode::Major); // D major chosen by the user
        ScaleUtils::detectAndApplyScale(project);
        CHECK(project.hasDetectedKey() && project.getDetectedScaleRootNote() == 6);
        CHECK(project.getProjectKeyRoot() == 2);
        CHECK(project.getScaleRootNote() == 2);
    }

    // Persistence: new flag round-trips; an old JSON without it loads invalid.
    {
        Project project = makeProject({66, 68, 70, 71, 73, 75, 66});
        ScaleUtils::detectAndApplyScale(project);
        const auto json = ProjectSerializer::toJson(project, false, true);
        Project loaded;
        CHECK(ProjectSerializer::fromJson(loaded, json));
        CHECK(loaded.hasDetectedKey());
        CHECK(loaded.getDetectedScaleRootNote() == 6);
        CHECK(loaded.getDetectedScaleMode() == ScaleMode::Major);

        auto old = json;
        old.getDynamicObject()->removeProperty("detectedKeyValid");
        Project legacy;
        CHECK(ProjectSerializer::fromJson(legacy, old));
        CHECK(!legacy.hasDetectedKey());
    }

    // Two regions with different results.
    {
        Project first = makeProject({66, 68, 70, 71, 73, 75, 66});
        Project second = makeProject({57, 60, 64, 69, 72, 76, 81});
        ScaleUtils::detectAndApplyScale(first);
        ScaleUtils::detectAndApplyScale(second);
        const auto a = PianoRollComponent::estimatedKeyLabel(&first);
        const auto b = PianoRollComponent::estimatedKeyLabel(&second);
        CHECK(a != b);
        CHECK(a.contains("F#"));
        CHECK(b.contains("A"));
    }

    // 0.4.1 (V4): the tonic is drawn on the keys, not only in the badge.
    {
        std::cout << "keyboard tonic marks\n";
        using Keys = PianoKeysRenderer;
        const auto dMajor = Keys::appearanceFor(2, ScaleMode::Chromatic, -1, 2);
        CHECK(dMajor.isEstimatedTonic && !dMajor.isManualRoot);
        for (int midi = 0; midi < 128; ++midi)
        {
            const auto look = Keys::appearanceFor(
                midi % 12, ScaleMode::Chromatic, -1, 2);
            CHECK(look.isEstimatedTonic == (midi % 12 == 2));
        }
        // No estimate is shown as "none", never as a default C.
        const auto none = Keys::appearanceFor(0, ScaleMode::Chromatic, -1, -1);
        CHECK(!none.isEstimatedTonic && !none.isManualRoot);

        // 0.4.2 (V1.1): the keys name the marked tonic too, black keys
        // included; C keeps the octave reference and nothing else appears.
        CHECK(Keys::noteNameForMidi(60) == "C4");
        CHECK(Keys::noteNameForMidi(62) == "D4");
        CHECK(Keys::noteNameForMidi(30) == "F#1");
        CHECK(Keys::noteNameForMidi(59) == "B3");
        // 0.4.3 (V1): with no marked tonic there is no label, not even on C.
        CHECK(!Keys::keyLabelVisible(true, none));
        CHECK(!Keys::keyLabelVisible(false, none));
        CHECK(Keys::keyLabelForMidi(60, none).isEmpty());
        for (int midi = 0; midi < 128; ++midi)
        {
            const auto noTonic = Keys::appearanceFor(
                midi % 12, ScaleMode::Chromatic, -1, -1);
            CHECK(Keys::keyLabelForMidi(midi, noTonic).isEmpty());
        }

        // D major manual with "Sin estimación": D3/D4/D5 are named and no C.
        auto manualLabel = [](int midi)
        {
            return Keys::keyLabelForMidi(
                midi, Keys::appearanceFor((midi % 12 + 12) % 12,
                                          ScaleMode::Major, 2, -1));
        };
        CHECK(manualLabel(50) == "D3");
        CHECK(manualLabel(62) == "D4");
        CHECK(manualLabel(74) == "D5");
        CHECK(manualLabel(48).isEmpty());
        CHECK(manualLabel(60).isEmpty());
        CHECK(manualLabel(72).isEmpty());

        // A black tonic is labelled; C is labelled only when it is the tonic.
        auto labelFor = [](int midi, ScaleMode mode, int root)
        {
            return Keys::keyLabelForMidi(
                midi, Keys::appearanceFor((midi % 12 + 12) % 12, mode, root,
                                          -1));
        };
        CHECK(labelFor(30, ScaleMode::Major, 6) == "F#1");
        CHECK(labelFor(66, ScaleMode::Major, 6) == "F#4");
        CHECK(labelFor(60, ScaleMode::Major, 0) == "C4");
        CHECK(labelFor(72, ScaleMode::Major, 0) == "C5");
        CHECK(labelFor(61, ScaleMode::Major, 0).isEmpty());

        // Manual and estimated distinct: both pitch classes stay labelled.
        auto bothLabel = [](int midi)
        {
            return Keys::keyLabelForMidi(
                midi, Keys::appearanceFor((midi % 12 + 12) % 12,
                                          ScaleMode::Major, 2, 6));
        };
        CHECK(bothLabel(62) == "D4");
        CHECK(bothLabel(66) == "F#4");
        CHECK(bothLabel(64).isEmpty());

        const auto tonicDLabel =
            Keys::appearanceFor(2, ScaleMode::Chromatic, -1, 2);
        CHECK(Keys::keyLabelVisible(false, tonicDLabel));
        CHECK(!Keys::keyLabelVisible(
            false, Keys::appearanceFor(4, ScaleMode::Chromatic, -1, 2)));
        const auto manualDLabel = Keys::appearanceFor(2, ScaleMode::Major, 2, 6);
        const auto estimatedFSharpLabel =
            Keys::appearanceFor(6, ScaleMode::Major, 2, 6);
        // Different manual root and estimate keep two distinct labels.
        CHECK(Keys::keyLabelVisible(false, manualDLabel));
        CHECK(Keys::keyLabelVisible(false, estimatedFSharpLabel));
        CHECK(!Keys::keyLabelVisible(
            false, Keys::appearanceFor(4, ScaleMode::Major, 2, 6)));
        // A manual scale with no estimate stays a manual scale, not a detection.
        const auto manualOnly = Keys::appearanceFor(2, ScaleMode::Major, 2, -1);
        CHECK(!manualOnly.isEstimatedTonic && manualOnly.isManualRoot);

        // Black-key tonic.
        CHECK(Keys::appearanceFor(6, ScaleMode::Chromatic, -1, 6)
                  .isEstimatedTonic);
        CHECK(!Keys::appearanceFor(5, ScaleMode::Chromatic, -1, 6)
                   .isEstimatedTonic);

        // Manual key and a different estimate are marked separately.
        const auto manualD = Keys::appearanceFor(2, ScaleMode::Major, 2, 6);
        CHECK(manualD.manualScaleVisible && manualD.isManualRoot);
        CHECK(!manualD.isEstimatedTonic);
        const auto estimatedFSharp =
            Keys::appearanceFor(6, ScaleMode::Major, 2, 6);
        CHECK(estimatedFSharp.isEstimatedTonic &&
              !estimatedFSharp.isManualRoot);
        CHECK(estimatedFSharp.manualScaleVisible);

        // 0.6.7: drawn D rows in every visible octave follow the theme accent
        // (no fixed warm/gold mark), and changing accent changes the bar.
        CoordinateMapper mapper;
        mapper.setPixelsPerSemitone(4.0f);
        const float pps = mapper.getPixelsPerSemitone();
        const int height = CoordinateMapper::headerHeight +
                           static_cast<int>((MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) *
                                            pps) +
                           8;
        auto rowY = [&](int midi)
        {
            return static_cast<int>(mapper.midiToY(static_cast<float>(midi)) +
                                    CoordinateMapper::headerHeight) + 2;
        };
        auto closeTo = [](juce::Colour a, juce::Colour b, int tolerance = 8)
        {
            return std::abs(a.getRed() - b.getRed()) <= tolerance &&
                   std::abs(a.getGreen() - b.getGreen()) <= tolerance &&
                   std::abs(a.getBlue() - b.getBlue()) <= tolerance;
        };
        auto drawKeys = [&](ScaleMode mode, int manualRoot, int estimatedRoot)
        {
            juce::Image image(juce::Image::ARGB,
                              CoordinateMapper::pianoKeysWidth, height, true);
            juce::Graphics graphics(image);
            PianoKeysRenderer renderer;
            renderer.setCoordinateMapper(&mapper);
            renderer.draw(graphics, height, 0, mode, manualRoot, estimatedRoot,
                          0.0f);
            return image;
        };

        applyUiTheme(0, 0); // dark, blue accent
        const auto blueAccent = APP_COLOR_PRIMARY;
        const auto blueKeys = drawKeys(ScaleMode::Chromatic, -1, 2);
        for (int midi : {26, 38, 50, 62, 74, 86})
            CHECK(closeTo(blueKeys.getPixelAt(1, rowY(midi)), blueAccent));
        CHECK(!closeTo(blueKeys.getPixelAt(1, rowY(24)), blueAccent));
        CHECK(!closeTo(blueKeys.getPixelAt(1, rowY(28)), blueAccent));

        // Golden accent (id 7): the same tonic bars pick up the gold.
        applyUiTheme(0, 7);
        const auto goldAccent = APP_COLOR_PRIMARY;
        CHECK(!closeTo(goldAccent, blueAccent));
        const auto goldKeys = drawKeys(ScaleMode::Chromatic, -1, 2);
        for (int midi : {38, 62, 74})
            CHECK(closeTo(goldKeys.getPixelAt(1, rowY(midi)), goldAccent));

        // Manual root and estimate different: both marks stay accent-coloured
        // at their own positions (0 and 1 px), instead of a fixed warm one.
        const auto both = drawKeys(ScaleMode::Major, 2, 6);
        CHECK(closeTo(both.getPixelAt(0, rowY(26)), goldAccent));
        CHECK(closeTo(both.getPixelAt(1, rowY(30)), goldAccent));
        applyUiTheme(0, 0);

        // Reopen: the loaded estimate still drives the keys.
        Project saved = makeProject({66, 68, 70, 71, 73, 75, 66});
        ScaleUtils::detectAndApplyScale(saved);
        Project reopened;
        CHECK(ProjectSerializer::fromJson(
            reopened, ProjectSerializer::toJson(saved, false, true)));
        CHECK(reopened.hasDetectedKey());
        CHECK(Keys::appearanceFor(6, reopened.getScaleMode(),
                                  reopened.getScaleRootNote(),
                                  reopened.getDetectedScaleRootNote())
                  .isEstimatedTonic);
        // Region change: the second region's estimate replaces the first.
        Project regionA = makeProject({66, 68, 70, 71, 73, 75, 66});
        Project regionB = makeProject({57, 60, 64, 69, 72, 76, 81});
        ScaleUtils::detectAndApplyScale(regionA);
        ScaleUtils::detectAndApplyScale(regionB);
        CHECK(Keys::appearanceFor(9, regionB.getScaleMode(),
                                  regionB.getScaleRootNote(),
                                  regionB.getDetectedScaleRootNote())
                  .isEstimatedTonic);
        CHECK(!Keys::appearanceFor(6, regionB.getScaleMode(),
                                   regionB.getScaleRootNote(),
                                   regionB.getDetectedScaleRootNote())
                   .isEstimatedTonic);
    }

    std::cout << "TonicEstimationTests: ok\n";
    return 0;
}
