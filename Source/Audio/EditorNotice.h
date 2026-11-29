// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include <juce_core/juce_core.h>

/**
 * V8 (D-408): un aviso del editor, no un dialogo.
 *
 * El analisis corre en un hilo de fondo y no puede presentar nada: publica este
 * estado en el `EditorController` y el timer del editor (60 Hz, hilo de
 * mensajes) lo recoge. El rail del motor pinta `summary` y guarda `detail`
 * (rutas y pasos, multilinea) para el log y el tooltip. Ningun camino de
 * `EditorController` abre ya una ventana modal.
 *
 * V6 (D-406) hizo lo mismo con los modelos GAME; V8 generaliza el mismo canal a
 * los fallos de modelo, de inferencia y de runtime. Las clases de `Kind` son
 * solo para que quien consume sepa que cambio; el texto ya viene traducido.
 */
struct EditorNotice
{
    enum class Kind
    {
        None = 0,          // nothing pending (take() returns false)
        Clear,             // the condition went away: clear the rail
        GameModels,        // GAME detector unavailable (the V6 path)
        RuntimeUnavailable,// the bundled ONNX Runtime could not be loaded
        ModelMissing,      // a model file does not exist
        ModelLoadFailed,   // the file is there but the detector did not load
        InferenceFailed,   // F0 extraction produced nothing
        VocoderLoadFailed  // the vocoder model did not load
    };

    Kind kind = Kind::None;
    // One line, already translated: the headline of the rail.
    juce::String summary;
    // The full text the old modal carried: paths, file-by-file state, fix hint.
    juce::String detail;

    bool isClear() const { return kind == Kind::Clear; }
    bool isProblem() const { return kind != Kind::None && kind != Kind::Clear; }
};
