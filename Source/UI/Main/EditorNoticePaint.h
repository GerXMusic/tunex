// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../Audio/EditorNotice.h"

/**
 * V8 (D-408): que hacer con el rail cuando llega un aviso del editor.
 *
 * Funcion pura para que la decision se pueda probar sin ventana: el timer la
 * aplica en `TimerController::tick` y nada mas la decide. Las dos reglas son las
 * que ya tenia el aviso de modelos GAME (V6): un problema se pinta con su
 * resumen y su detalle; "ya no hay problema" solo borra el aviso que este canal
 * pinto, nunca uno ajeno (motor, bloque).
 */
namespace editorNotices
{
struct RailUpdate
{
    bool touch = false;  // false: dejar el rail como esta
    bool clear = false;  // true: quitar el aviso de este canal
    juce::String summary;
    juce::String detail;
    // Lo que este canal recuerda como pintado; vacio cuando se limpia.
    juce::String shownText;
};

inline RailUpdate railUpdateFor(const EditorNotice &notice,
                                const juce::String &shownText,
                                const juce::String &panelText)
{
    RailUpdate update;
    if (notice.isClear())
    {
        if (shownText.isNotEmpty() && panelText == shownText)
        {
            update.touch = true;
            update.clear = true;
        }
        return update;
    }

    if (!notice.isProblem())
        return update;

    update.touch = true;
    update.summary = notice.summary;
    update.detail = notice.detail;
    update.shownText = notice.summary;
    return update;
}
} // namespace editorNotices
