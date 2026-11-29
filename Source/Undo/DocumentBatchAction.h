// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "UndoableAction.h"
#include "../Models/DocumentNoteBatch.h"
#include "../Models/DocumentNoteSelection.h"
#include "../Models/Project.h"
#include "../Domain/PitchCurveProcessor.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <utility>
#include <vector>

/**
 * N4 (D-344): one document-level undo step for a batch gesture.
 *
 * A batch edit (N3) writes the selected notes in the Project that owns each of
 * them. This action records, per note, the exact values it had before and after
 * the gesture, so one Ctrl+Z puts every item back and one Ctrl+Y redoes it.
 *
 * It is still one source of truth: what is stored per note is a record of
 * VALUES (like TrackDragAction keeps midi/reference), keyed by the live Note*.
 * The note itself is never copied, no note list is duplicated and no second set
 * of edits is created. A note that is no longer in its project (the item was
 * reloaded) is skipped instead of being written through a stale pointer.
 *
 * The pitch and its Correct Pitch reference only reach the note through
 * TransformParams::applyToNote(), which goes through NotePitch::restore: the
 * SourceGuard_pitch-writes rule holds for the undo path too.
 *
 * V8 (D-408): the record itself (NoteState, TrackedState, StateChange and the
 * capture/compare helpers) moved to Models/DocumentNoteBatch.h, so Models does
 * not need Undo to name a StateChange. This header keeps only the action.
 */
namespace documentNoteBatch
{
/**
 * The single undo step of a batch gesture. `notify` runs after undo and after
 * redo with the items it touched, so the editor can persist them and ask for
 * their render (D-247: whoever dirties the audio requests the render).
 */
class DocumentBatchAction final : public UndoableAction
{
public:
    using Notify = std::function<void(const std::vector<Project *> &)>;

    DocumentBatchAction(std::vector<StateChange> changes, Notify notify,
                        juce::String name)
        : changes(std::move(changes)), notify(std::move(notify)),
          name(std::move(name))
    {
    }

    void undo() override { apply(false); }
    void redo() override { apply(true); }

    juce::String getName() const override { return name; }

    // The action spans several items at once, so it owns its context: the
    // decorator must not wrap it in the single-region ContextUndoAction.
    bool ownsProjectContext() const override { return true; }

    int noteCount() const { return static_cast<int>(changes.size()); }

    std::vector<Project *> projects() const { return projectsOfChanges(changes); }

private:
    void apply(bool redo)
    {
        std::vector<Project *> touched;
        for (size_t i = 0; i < changes.size();)
        {
            Project *project = changes[i].project;
            size_t end = i;
            while (end < changes.size() && changes[end].project == project)
                ++end;

            std::vector<Note *> notes;
            int minFrame = std::numeric_limits<int>::max();
            int maxFrame = std::numeric_limits<int>::min();
            for (size_t j = i; j < end; ++j)
            {
                auto &change = changes[j];
                if (!NoteState::noteStillLive(project, change.before.note))
                    continue;
                const auto &state = redo ? change.after : change.before;
                const auto &other = redo ? change.before : change.after;
                state.applyTo(*state.note);
                // N9 (D-349): the selection travels through its owner, so undo
                // and redo restore it there instead of writing the flag.
                DocumentNoteSelection::setNoteSelected(*project, *state.note,
                                                       state.selected);
                state.note->markDirty();
                state.note->markSynthDirty();
                notes.push_back(state.note);
                minFrame = std::min({minFrame, state.startFrame,
                                     other.startFrame});
                maxFrame = std::max({maxFrame, state.endFrame,
                                     other.endFrame});
            }
            i = end;

            if (notes.empty() || minFrame > maxFrame)
                continue;

            // The same rebuilds the batch operation does after it writes: the
            // base carries pitch and timing, the delta carries the tilt and the
            // other smart controls.
            PitchCurveProcessor::rebuildBaseFromNotes(*project);
            PitchCurveProcessor::rebuildDeltaForNotes(*project, notes);
            project->markNoteEditDirtyRange(minFrame, maxFrame);
            const int frameCount = project->getAudioData().getNumFrames();
            project->setF0DirtyRange(std::max(0, minFrame - 24),
                                     std::min(frameCount, maxFrame + 24));
            project->setModified(true);
            touched.push_back(project);
        }

        if (!touched.empty() && notify)
            notify(touched);
    }

    std::vector<StateChange> changes;
    Notify notify;
    juce::String name;
};
} // namespace documentNoteBatch
