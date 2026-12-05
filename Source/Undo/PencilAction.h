#pragma once

// 0.4.0 (V5): one undo step for a manual-pencil gesture. The trace lives in
// the note model (relative to its render centre) and in the composed target
// curve, so the action stores both vectors before and after, rewrites the
// target and lets the normal render path resynthesise the note.

#include "UndoableAction.h"
#include "../Models/Project.h"
#include "../Domain/PitchCurveProcessor.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

class PencilAction : public UndoableAction
{
public:
    struct Entry
    {
        Note* note = nullptr;
        std::vector<float> beforePitch;
        std::vector<std::uint8_t> beforeMask;
        std::vector<float> afterPitch;
        std::vector<std::uint8_t> afterMask;
    };

    PencilAction(Project& project, std::vector<Entry> entries,
                 juce::String name = "Draw Pitch")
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
            entry.note->setPencil(toAfter ? entry.afterPitch : entry.beforePitch,
                                  toAfter ? entry.afterMask : entry.beforeMask);
            entry.note->markDirty();
            entry.note->markSynthDirty();
            dirtyStart = std::min(dirtyStart, entry.note->getStartFrame());
            dirtyEnd = std::max(dirtyEnd, entry.note->getEndFrame());
        }
        if (dirtyStart > dirtyEnd)
            return;
        PitchCurveProcessor::rebuildBaseFromNotes(project);
        project.markNoteEditDirtyRange(dirtyStart, dirtyEnd);
        project.setModified(true);
    }

    Project& project;
    std::vector<Entry> entries;
    juce::String name;
};
