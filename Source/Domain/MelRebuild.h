// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

struct AudioData;

/**
 * Rebuilds analysis data that an archive may omit.
 *
 * The declaration lives in Domain so Models can ask for the restore without
 * including Audio; the implementation is the DSP code that knows how to
 * compute a mel spectrogram (Audio/DSP/MelRebuild.cpp).
 */
namespace melRebuild
{
/**
 * v10+ archives omit the mel spectrogram, which is a deterministic function of
 * the pristine source waveform; this rebuilds it with the same parameters the
 * analyser used. Host-backed ARA archives carry no originalWaveform and are
 * hydrated from the host instead, so they are left untouched.
 */
void rebuildIfMissing(AudioData& audioData);
} // namespace melRebuild
