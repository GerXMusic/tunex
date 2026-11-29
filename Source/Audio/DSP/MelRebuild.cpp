// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "../../Domain/MelRebuild.h"

#include "MelSpectrogram.h"
#include "../../Models/Project.h"
#include "../../Utils/Core/Constants.h"

#include <algorithm>
#include <cmath>

namespace melRebuild
{
void rebuildIfMissing(AudioData& audioData)
{
    if (audioData.melSpectrogram.empty() &&
        audioData.originalWaveform.getNumChannels() > 0 &&
        audioData.originalWaveform.getNumSamples() > 0) {
        const int melSampleRate =
            audioData.sampleRate > 0 ? audioData.sampleRate : 44100;
        MelSpectrogram melComputer(melSampleRate, N_FFT, HOP_SIZE, NUM_MELS,
                                   FMIN, FMAX);
        audioData.melSpectrogram = melComputer.compute(
            audioData.originalWaveform.getReadPointer(0),
            audioData.originalWaveform.getNumSamples());
        // V5 (D-405): analisis nuevo (aunque la onda sea la misma).
        audioData.bumpAnalysisGeneration();

        // MainComponent's repadMel() zero-fills the frames ahead of the
        // timeline offset rather than computing them over the silent padding.
        // Match that, or the synthesizer sees different leading frames after a
        // save than it did before one.
        const int offsetFrames = juce::jlimit(
            0, static_cast<int>(audioData.melSpectrogram.size()),
            static_cast<int>(std::llround(audioData.timelineOffsetSeconds *
                                          melSampleRate /
                                          static_cast<double>(HOP_SIZE))));
        for (int i = 0; i < offsetFrames; ++i)
            std::fill(audioData.melSpectrogram[static_cast<size_t>(i)].begin(),
                      audioData.melSpectrogram[static_cast<size_t>(i)].end(),
                      0.0f);
    }
}
} // namespace melRebuild
