// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

// 0.7.1: proteccion automatica de subgraves en la salida editada.
//
// Los motores de resintesis (PSOLA, PitchCore, vocoder) pueden dejar energia
// subsonica nueva en los bordes de nota o en los empalmes con el original.
// En una voz editada esa energia no pertenece a la toma y se ve como bandas
// lentas en el espectrograma. protect():
//   - solo mira los tramos donde el audio editado difiere de la fuente;
//   - detecta si en ese tramo la banda subsconica (por debajo de 35 Hz, filtro
//     Butterworth de 4.o orden en fase cero) supera en >= 6 dB a la del original
//     y supera -105 dBFS;
//   - si no hay exceso, devuelve el audio intacto (applied == false);
//   - si lo hay, resta solo la parte subsconica anadida y conserva la del
//     original, con una rampa de 5 ms en los bordes del tramo.
// No es un paso alto fijo a toda la pista: el material sin editar y las voces
// limpias no se tocan.
namespace lowEndGuard
{
struct Result
{
    juce::AudioBuffer<float> audio;
    bool applied = false;
    int cleanedSpans = 0;
};

// processed: audio editado a publicar. original: fuente sin editar, a la misma
// tasa y en el mismo eje temporal (o mas corta). sampleRate > 0.
Result protect(const juce::AudioBuffer<float> &processed,
               const juce::AudioBuffer<float> &original,
               double sampleRate);

// 0.7.1: migracion de audio ya procesado guardado por versiones anteriores
// (archivo ARA <= 5), donde no hay una fuente viva a mano. Si el buffer tiene
// subgrave audible (RMS < 35 Hz por encima de -105 dBFS), le aplica el mismo
// pasa-alto de 35 Hz en fase cero. Si no, lo devuelve intacto.
Result cleanLegacy(const juce::AudioBuffer<float> &processed,
                   double sampleRate);
} // namespace lowEndGuard
