#pragma once

// 0.3.13: one undo step for a gain-fade gesture.
//
// The fade lives in the note model and in the rendered envelope, so unlike a
// volume edit it cannot be folded into the composite with a gain ratio. The
// action marks the note dirty and lets the normal render path re-synthesize
// it; undo and redo therefore restore the audio through the same path and the
// history reports that a resynthesis is required.

#include "UndoableAction.h"
#include "../Models/Project.h"

#include <algorithm>
#include <limits>
#include <utility>
#include <vector>

class FadeAction : public UndoableAction
{
public:
    struct Values
    {
        int inFrames = 0;
        int outFrames = 0;
        float inCurve = 0.0f;
        float outCurve = 0.0f;

        static Values capture(const Note& note)
        {
            return {note.getFadeInFrames(), note.getFadeOutFrames(),
                    note.getFadeInCurve(), note.getFadeOutCurve()};
        }

        bool operator==(const Values& other) const
        {
            return inFrames == other.inFrames && outFrames == other.outFrames &&
                   inCurve == other.inCurve && outCurve == other.outCurve;
        }
        bool operator!=(const Values& other) const { return !(*this == other); }
    };

    struct Entry
    {
        Note* note = nullptr;
        Values before;
        Values after;
    };

    FadeAction(Project& project, std::vector<Entry> entries,
               juce::String name = "Change Fade")
        : project(project), entries(std::move(entries)), name(std::move(name))
    {
    }

    void undo() override { apply(false); }
    void redo() override { apply(true); }
    bool requiresAudioResynthesis() const override { return true; }
    juce::String getName() const override { return name; }

private:
    void apply(bool toAfter)
    {
        int dirtyStart = std::numeric_limits<int>::max();
        int dirtyEnd = std::numeric_limits<int>::min();
        for (auto& entry : entries)
        {
            if (entry.note == nullptr)
                continue;
            const auto& values = toAfter ? entry.after : entry.before;
            entry.note->setFadeInFrames(values.inFrames);
            entry.note->setFadeOutFrames(values.outFrames);
            entry.note->setFadeInCurve(values.inCurve);
            entry.note->setFadeOutCurve(values.outCurve);
            entry.note->markDirty();
            entry.note->markSynthDirty();
            dirtyStart = std::min(dirtyStart, entry.note->getStartFrame());
            dirtyEnd = std::max(dirtyEnd, entry.note->getEndFrame());
        }
        if (dirtyStart <= dirtyEnd)
            project.markNoteEditDirtyRange(dirtyStart, dirtyEnd);
        project.setModified(true);
    }

    Project& project;
    std::vector<Entry> entries;
    juce::String name;
};
