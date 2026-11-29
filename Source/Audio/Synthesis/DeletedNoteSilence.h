#pragma once

// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V2 (D-402): el silencio de las notas eliminadas (D-299/D-302) extraido de
// IncrementalSynthesizer.cpp. Es el ultimo paso del commit: se aplica cuando
// ya no queda ningun otro camino que pueda escribir encima del tramo.
//
// Se movio para que el fichero del pase no crezca (ratchet de
// tools/check-modularity.py) sin cambiar una linea del criterio.

#include "../../JuceHeader.h"

class Project;

namespace deletedNoteSilence
{
/// Apaga los tramos de las notas eliminadas dentro de
/// [startSample, startSample + samplesToWrite), con los bordes decididos por
/// energia sobre @p silenceSource (D-302). Escribe en @p waveform.
void apply(juce::AudioBuffer<float> &waveform,
           const juce::AudioBuffer<float> &silenceSource,
           const Project &project, int startSample, int samplesToWrite,
           int hopSize, int sampleRate);
} // namespace deletedNoteSilence
