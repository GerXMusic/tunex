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
#include "../Source/Utils/Core/Localization.h"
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

    std::cout << "TonicEstimationTests: ok\n";
    return 0;
}
