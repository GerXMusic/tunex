// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "UndoableAction.h"
#include "../Models/NoteTimingState.h"

#include <utility>
#include <vector>

// V8 (D-408): NoteTimingState y applyNoteTimingStates viven en
// Models/NoteTimingState.h; aqui queda solo la accion reversible. El criterio
// (que se captura, cuando se mueve el rango sucio y cuando se reconstruye la
// base) es exactamente el de antes.
class TimingAction final : public UndoableAction
{
public:
    TimingAction(Project& project,
                 std::vector<NoteTimingState> before,
                 std::vector<NoteTimingState> after,
                 juce::String name = "Edit Timing")
        : project(project), before(std::move(before)), after(std::move(after)),
          name(std::move(name)) {}

    void undo() override { applyNoteTimingStates(project, before); }
    void redo() override { applyNoteTimingStates(project, after); }
    juce::String getName() const override { return name; }

private:
    Project& project;
    std::vector<NoteTimingState> before;
    std::vector<NoteTimingState> after;
    juce::String name;
};
