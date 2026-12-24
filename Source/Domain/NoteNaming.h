// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU Affero
// General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../JuceHeader.h"

// 0.6.4: C-D-E (Anglo) / Do-Re-Mi (Latin/solfege) note spelling. One global
// flag, set from Settings > General; every key, scale and ghost label reads it
// so they can never disagree.
namespace NoteNaming
{
inline bool &solfegeFlag()
{
    static bool enabled = false;
    return enabled;
}

inline void setSolfege(bool enabled) { solfegeFlag() = enabled; }
inline bool useSolfege() { return solfegeFlag(); }

inline juce::String pitchClassName(int pitchClass)
{
    static const char *anglo[12] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    static const char *solfege[12] = {
        "Do", "Do#", "Re", "Re#", "Mi", "Fa",
        "Fa#", "Sol", "Sol#", "La", "La#", "Si"};
    const int pc = ((pitchClass % 12) + 12) % 12;
    return useSolfege() ? juce::String::fromUTF8(solfege[pc])
                        : juce::String(anglo[pc]);
}

inline juce::String nameForMidi(int midi)
{
    return pitchClassName(midi) + juce::String(midi / 12 - 1);
}
} // namespace NoteNaming
