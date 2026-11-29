// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "DocumentNoteIndex.h"
#include "DocumentNoteSelection.h"
#include "../Domain/TransformParams.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

/**
 * Document-level batch edits (N3, decision D-343).
 *
 * One operation over the selection of the whole track: every selected note is
 * edited in its own item (its own Project), in a deterministic order (region,
 * note index). The notes stay the same ones the index publishes: this layer
 * copies nothing and keeps no second set of edits.
 *
 * Rules of the phase:
 *   - pitch goes through NotePitch::editTarget (the same function the drag and
 *     the arrow keys use), never through a raw setter and never through a
 *     second copy of the clamping/reference maths;
 *   - an operation plans the whole selection before writing, so a rejected one
 *     leaves every note of every item exactly as it was (no half batch);
 *   - no undo is registered here. The document-level single undo step is N4;
 *     the single-item paths keep their own actions.
 */
namespace documentNoteBatch
{
// One selected note, with the window the set attached it to.
struct Target
{
    Project* project = nullptr; // not owned; the note's own item
    Note* note = nullptr;       // inside project->getNotes(); never copied
    juce::String regionKey;     // lowest-index window that shows the note
    double offsetSeconds = 0.0; // host = source + offset, for a track grid
};

enum class TiltLayer
{
    General = 0, // D-308: the general layer (the body is the centre)
    FineLeft,
    FineRight
};

struct Result
{
    enum class Status
    {
        Nothing,  // nothing to do: the operation is a no-op
        Applied,  // at least one note changed
        Rejected  // refused as a whole; nothing was written
    };

    Status status = Status::Nothing;
    int notes = 0;                 // notes the operation changed
    std::vector<Project*> projects; // touched items, in (region, note) order
    juce::String reason;           // machine token when rejected

    bool applied() const { return status == Status::Applied; }
    bool rejected() const { return status == Status::Rejected; }
};

/** The selection as targets, deduplicated by (Project*, Note*) and sorted by
    (region key, index of the note in its project): the deterministic order of
    the batch. A note of a project the index does not show is left out. */
std::vector<Target> targetsOf(const DocumentNoteSelection& selection,
                              const DocumentNoteIndex& index);

/** Relative pitch move. `semitonesFor` gets the note's own project, so each
    item uses its own reference Hz and scale. */
Result shiftPitch(
    const std::vector<Target>& targets,
    const std::function<std::optional<float>(const Project&, const Note&)>&
        semitonesFor);

/** One tilt layer for the whole selection, written field by field. */
Result setTilt(const std::vector<Target>& targets, TiltLayer layer, float value);

/** Mute/unmute the whole selection. */
Result setMuted(const std::vector<Target>& targets, bool muted);

/** Delete (tombstone + rest) the whole selection. */
Result deleteNotes(const std::vector<Target>& targets);

/** Quantize the timing of the selection to the host grid, one grid for the
    track: each item's phase comes from the window offset of its notes. Rejected
    (nothing written) when sibling windows of one item disagree on the phase or
    when the quantized plan of any item would collapse or overlap a note. */
Result quantize(const std::vector<Target>& targets, double gridSeconds,
                int strengthPercent);

// ---------------------------------------------------------------------------
// V8 (D-408): el registro de valores de un gesto en lote.
//
// Antes vivia en Undo/DocumentBatchAction.h, con lo que Models (la guia MIDI
// por pista) tenia que incluir Undo para nombrar StateChange. Son DTO y
// helpers puros sobre Models, no una accion: la accion (DocumentBatchAction) se
// queda en Undo y es la unica que los convierte en undo. Nada de lo que se
// guarda ni de como se compara cambio.
// ---------------------------------------------------------------------------

// The values of one note at one point of the gesture.
struct NoteState
{
    Note *note = nullptr;
    TransformParams params; // pitch + reference + the three tilt layers + the
                            // rest of the smart controls (D-308)
    bool muted = false;
    bool deleted = false;
    bool rest = false;
    bool selected = false;
    int startFrame = 0;
    int endFrame = 0;

    static NoteState capture(Note &source)
    {
        NoteState state;
        state.note = &source;
        state.params = TransformParams::fromNote(source);
        state.muted = source.isMuted();
        state.deleted = source.isDeleted();
        state.rest = source.isRest();
        state.selected = source.isSelected();
        state.startFrame = source.getStartFrame();
        state.endFrame = source.getEndFrame();
        return state;
    }

    static bool noteStillLive(const Project *project, const Note *note)
    {
        if (project == nullptr || note == nullptr)
            return false;
        const auto &notes = project->getNotes();
        return std::any_of(notes.begin(), notes.end(),
                           [note](const Note &candidate)
                           { return &candidate == note; });
    }

    void applyTo(Note &target) const
    {
        // Pitch and reference only through NotePitch (inside TransformParams).
        params.applyToNote(target);
        target.setMuted(muted);
        target.setDeleted(deleted);
        target.setRest(rest);
        // N9 (D-349): the selection flag is not written here; the caller routes
        // it through DocumentNoteSelection::setNoteSelected.
        target.setStartFrame(startFrame);
        target.setEndFrame(endFrame);
    }

    bool sameValuesAs(const NoteState &other) const
    {
        return params == other.params && muted == other.muted &&
               deleted == other.deleted && rest == other.rest &&
               selected == other.selected && startFrame == other.startFrame &&
               endFrame == other.endFrame;
    }
};

// One note of the record, with the item it belongs to.
struct TrackedState
{
    Project *project = nullptr;
    NoteState state;
};

// One note that the gesture actually changed.
struct StateChange
{
    Project *project = nullptr;
    NoteState before;
    NoteState after;
};

// The items of a batch, deduplicated, in the order the targets arrive (which
// targetsOf() already sorted by region and note).
inline std::vector<Project *> projectsOf(const std::vector<Target> &targets)
{
    std::vector<Project *> projects;
    for (const auto &target : targets)
        if (target.project != nullptr &&
            std::find(projects.begin(), projects.end(), target.project) ==
                projects.end())
            projects.push_back(target.project);
    return projects;
}

/**
 * Every live note of the given items, item by item. The whole item is recorded,
 * not only the selection: a quantize moves shared boundaries and therefore can
 * change an unselected neighbour, and undo has to put that back too.
 */
inline std::vector<TrackedState> captureStates(
    const std::vector<Project *> &projects)
{
    std::vector<TrackedState> states;
    for (auto *project : projects)
    {
        if (project == nullptr)
            continue;
        for (auto &note : project->getNotes())
            states.push_back({project, NoteState::capture(note)});
    }
    return states;
}

// The notes whose values are not `before` anymore, with their current values.
inline std::vector<StateChange> changedSince(
    const std::vector<TrackedState> &before)
{
    std::vector<StateChange> changes;
    for (const auto &tracked : before)
    {
        if (!NoteState::noteStillLive(tracked.project, tracked.state.note))
            continue;
        auto after = NoteState::capture(*tracked.state.note);
        if (tracked.state.sameValuesAs(after))
            continue;
        changes.push_back({tracked.project, tracked.state, after});
    }
    return changes;
}

// The item of every change, deduplicated, in the record order.
inline std::vector<Project *> projectsOfChanges(
    const std::vector<StateChange> &changes)
{
    std::vector<Project *> projects;
    for (const auto &change : changes)
        if (change.project != nullptr &&
            std::find(projects.begin(), projects.end(), change.project) ==
                projects.end())
            projects.push_back(change.project);
    return projects;
}
} // namespace documentNoteBatch
