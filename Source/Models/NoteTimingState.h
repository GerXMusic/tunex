// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "Project.h"
#include "../Domain/PitchCurveProcessor.h"
#include "../Domain/TimingRegionUtils.h"

#include <algorithm>
#include <limits>
#include <vector>

/**
 * V8 (D-408): el estado de timing de una nota y su aplicacion, movidos fuera de
 * Undo/TimingAction.h.
 *
 * Son una copia de VALORES de las fronteras de una nota y la escritura que las
 * devuelve, con el mismo rango sucio y la misma base reconstruida que antes. No
 * son una accion de undo: la accion (TimingAction) sigue en Undo y es la unica
 * que las usa para deshacer y rehacer. Al vivir en Models, la edicion en lote
 * del documento (Models/DocumentNoteBatch.cpp) puede aplicarlas sin que Models
 * dependa de Undo.
 */
struct NoteTimingState
{
    Note* note = nullptr;
    int startFrame = 0;
    int endFrame = 0;

    static NoteTimingState capture(Note& note)
    {
        return {&note, note.getStartFrame(), note.getEndFrame()};
    }
};

inline void applyNoteTimingStates(Project& project,
                                  const std::vector<NoteTimingState>& states)
{
    int dirtyStart = std::numeric_limits<int>::max();
    int dirtyEnd = std::numeric_limits<int>::min();

    for (const auto& state : states)
    {
        if (!state.note)
            continue;

        const bool leftEdgeChanged =
            state.note->getStartFrame() != state.startFrame;
        const bool rightEdgeChanged =
            state.note->getEndFrame() != state.endFrame;
        if (!leftEdgeChanged && !rightEdgeChanged)
            continue;

        if (leftEdgeChanged &&
            timingRegions::isFirstNote(project, *state.note))
        {
            const auto region =
                timingRegions::getSourceRegion(project, *state.note);
            const int currentRegionStart =
                region.start + state.note->getStartFrame() -
                state.note->getSrcStartFrame();
            const int destinationRegionStart =
                region.start + state.startFrame -
                state.note->getSrcStartFrame();
            dirtyStart = std::min({dirtyStart, region.start,
                                   currentRegionStart,
                                   destinationRegionStart});
        }

        if (rightEdgeChanged &&
            timingRegions::isLastNote(project, *state.note))
        {
            const auto region =
                timingRegions::getSourceRegion(project, *state.note);
            const int currentRegionEnd =
                region.end + state.note->getEndFrame() -
                state.note->getSrcEndFrame();
            const int destinationRegionEnd =
                region.end + state.endFrame - state.note->getSrcEndFrame();
            dirtyEnd = std::max({dirtyEnd, region.end,
                                 currentRegionEnd,
                                 destinationRegionEnd});
        }

        dirtyStart = std::min({dirtyStart, state.note->getStartFrame(),
                               state.startFrame});
        dirtyEnd = std::max({dirtyEnd, state.note->getEndFrame(),
                             state.endFrame});
        state.note->setStartFrame(state.startFrame);
        state.note->setEndFrame(state.endFrame);
        state.note->markDirty();
        state.note->markSynthDirty();
    }

    PitchCurveProcessor::rebuildBaseFromNotes(project);
    if (dirtyStart <= dirtyEnd)
    {
        const int frameCount = project.getAudioData().getNumFrames();
        project.setF0DirtyRange(std::max(0, dirtyStart - 24),
                                std::min(frameCount, dirtyEnd + 24));
    }
    project.setModified(true);
}
