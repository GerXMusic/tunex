// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

// 0.5.12 (D-503): quien manda en el zoom vertical.
//
// Orden: mientras el usuario arrastra el slider, manda el slider (el piano
// roll aplica su recorte y no se le devuelve el valor al pulgar). En cambios
// programaticos (fit, MCP, restauracion) manda el piano roll y el slider se
// actualiza. El timer solo sincroniza cuando nadie esta arrastrando.
inline bool shouldWriteSliderFromPianoRoll(bool draggingSlider,
                                           bool applyingFromSlider)
{
    return !draggingSlider && !applyingFromSlider;
}
