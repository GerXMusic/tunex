// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "../../Models/Project.h"

#include <cmath>

inline bool projectAppearsToCoverRegion(const Project &project, double regionStart,
                                 double regionEnd) {
  const auto &audioData = project.getAudioData();
  if (audioData.f0.empty())
    return false;

  constexpr double epsilon = 1.0e-3;
  if (std::abs(audioData.timelineOffsetSeconds - regionStart) <= epsilon)
    return true;

  for (const auto &[start, end] : audioData.playbackRegionRanges)
    if (std::abs(start - regionStart) <= epsilon &&
        std::abs(end - regionEnd) <= epsilon)
      return true;

  return false;
}

// 0.6.3: when a processor adopts a newer shared archive, the archive carries
// the edited model and rendered waveform but intentionally omits the immutable
// source buffers. Reuse those buffers from the Project this processor already
// hydrated instead of forcing a source reanalysis.
inline bool adoptSourceDerivedProjectData(Project &dst, const Project &src) {
  if (&dst == &src)
    return false;
  auto &d = dst.getAudioData();
  const auto &s = src.getAudioData();
  if (d.sampleRate <= 0 || d.sampleRate != s.sampleRate || d.f0.empty() ||
      d.f0.size() != s.f0.size() || s.originalWaveform.getNumSamples() <= 0)
    return false;
  bool adopted = false;
  if (d.originalWaveform.getNumSamples() == 0) {
    d.originalWaveform.makeCopyOf(s.originalWaveform);
    adopted = true;
  }
  if (d.melSpectrogram.empty() && !s.melSpectrogram.empty()) {
    d.melSpectrogram = s.melSpectrogram;
    adopted = true;
  }
  // An unedited host-backed archive omits waveform too: the pristine source is
  // the correct view. Edited archives carry their rendered waveform.
  if (d.waveform.getNumSamples() == 0 &&
      d.originalWaveform.getNumSamples() > 0 && !dst.hasRegionEdits()) {
    d.waveform.makeCopyOf(d.originalWaveform);
    adopted = true;
  }
  return adopted;
}

inline bool projectHasRestorableAnalysisData(const Project &project) {
  const auto &audioData = project.getAudioData();
  // Host-backed ARA region archives contain the analysis/edit shell but omit
  // project-level audio and mel buffers. Those are rebuilt from the ARA source
  // plus the processed-region render before the project becomes editable.
  if (audioData.f0.empty())
    return false;

  const int f0Size = static_cast<int>(audioData.f0.size());
  for (const auto &note : project.getNotes()) {
    if (note.getStartFrame() < 0 || note.getEndFrame() > f0Size)
      return false;
  }

  return true;
}
