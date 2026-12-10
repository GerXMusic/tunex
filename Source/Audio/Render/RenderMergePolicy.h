// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include <cstdint>

#include "../../Models/Project.h"

// 0.5.9 (D-496): decisión de aceptar el estado que devuelve un render.
//
// Un render se pidió sobre un modelo concreto; si el modelo vivo cambió
// mientras tanto, su copia no puede reemplazar ni el waveform ni las notas.
// Se compara la huella del modelo (notas + parámetros audibles), no la
// revisión de región: ésta no cambia con una edición de nota.
inline bool renderedStateIsCurrent(const std::uint64_t liveFingerprint,
                                   const std::uint64_t renderedFingerprint)
{
    return liveFingerprint == renderedFingerprint;
}

// Copia el estado renderizado al proyecto persistente solo si corresponde al
// modelo vivo. Devuelve false cuando el render quedó atrás y no se tocó nada.
inline bool mergeRenderedState(Project &target, const Project &rendered)
{
    if (!renderedStateIsCurrent(target.computeModelFingerprint(),
                                rendered.computeModelFingerprint()))
        return false;

    auto &targetAudio = target.getAudioData();
    const auto &renderedAudio = rendered.getAudioData();
    targetAudio.waveform.makeCopyOf(renderedAudio.waveform);
    targetAudio.timelineOffsetSeconds = renderedAudio.timelineOffsetSeconds;
    targetAudio.playbackRegionRanges = renderedAudio.playbackRegionRanges;

    target.applyRenderedNoteState(rendered);
    target.setAudioRevision(target.computeModelFingerprint());
    return true;
}
