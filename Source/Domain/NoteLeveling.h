// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "../Models/Project.h"
#include "../Domain/NoteAmplitude.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

// 0.5.20: tempo/level macro math. Level = 20*log10(sourceAmplitude)+volumeDb,
// one note one vote; delta = (mean-level)*strength/100. The result is written
// back through volumeDb (AmplitudeAction / NoteGainCurve do the audio gain).
namespace NoteLeveling
{
enum class Mode { Both, Up, Down };

inline constexpr float kMinVolumeDb = -24.0f;
inline constexpr float kMaxVolumeDb = 12.0f;
inline constexpr float kSilenceAmplitude = 1.0e-5f; // about -100 dBFS
inline constexpr int kBriefNoiseMaxFrames = 4;      // under the 5-frame note minimum

struct NoteChange
{
  Note *note = nullptr;
  float beforeDb = 0.0f;
  float afterDb = 0.0f;
};

struct ProjectPlan
{
  Project *project = nullptr;
  std::vector<NoteChange> changes;
};

inline void recoverMissingAmplitude(Project &project, Note &note)
{
  if (note.getSourceAmplitude() > 0.0f)
    return;
  const auto &audio = project.getAudioData();
  if (audio.waveform.getNumSamples() > 0 ||
      audio.originalWaveform.getNumSamples() > 0)
    NoteAmplitude::update(note, audio);
}

inline bool briefWithoutVoice(const Project &project, const Note &note)
{
  const auto &audio = project.getAudioData();
  const int total = static_cast<int>(audio.voicedMask.size());
  int start = std::clamp(note.getSrcStartFrame(), 0, total);
  const int end = std::clamp(note.getSrcEndFrame(), 0, total);
  if (end - start > kBriefNoiseMaxFrames)
    return false;
  for (int frame = start; frame < end; ++frame)
    if (audio.voicedMask[static_cast<size_t>(frame)])
      return false;
  return true;
}

inline bool eligible(Project &project, Note &note)
{
  if (&note == nullptr)
    return false;
  if (note.isRest() || note.isDeleted() || note.isGap() || note.isMuted())
    return false;
  const auto &notes = project.getNotes();
  if (std::none_of(notes.begin(), notes.end(),
                   [&note](const Note &candidate)
                   { return &candidate == &note; }))
    return false;
  recoverMissingAmplitude(project, note);
  const float amplitude = note.getSourceAmplitude();
  if (!(amplitude > kSilenceAmplitude) || !std::isfinite(amplitude))
    return false;
  if (briefWithoutVoice(project, note))
    return false;
  return true;
}

inline float levelDb(const Note &note)
{
  const float amplitude = note.getSourceAmplitude();
  if (!(amplitude > 0.0f))
    return -std::numeric_limits<float>::infinity();
  return 20.0f * std::log10(amplitude) + note.getVolumeDb();
}

inline std::vector<ProjectPlan>
computePlans(const std::vector<std::pair<Project *, Note *>> &targets,
             int strengthPercent, Mode mode)
{
  struct Candidate
  {
    Project *project = nullptr;
    Note *note = nullptr;
    float level = 0.0f;
  };
  std::vector<Candidate> candidates;
  const int strength = std::clamp(strengthPercent, 0, 100);
  if (strength <= 0)
    return {};
  for (const auto &target : targets)
  {
    Project *project = target.first;
    Note *note = target.second;
    if (project == nullptr || note == nullptr)
      continue;
    if (!eligible(*project, *note))
      continue;
    if (std::any_of(candidates.begin(), candidates.end(),
                    [&](const Candidate &candidate)
                    { return candidate.note == note; }))
      continue;
    candidates.push_back({project, note, levelDb(*note)});
  }
  if (candidates.size() < 2)
    return {};
  float minLevel = candidates.front().level;
  float maxLevel = candidates.front().level;
  double sum = 0.0;
  for (const auto &candidate : candidates)
  {
    minLevel = std::min(minLevel, candidate.level);
    maxLevel = std::max(maxLevel, candidate.level);
    sum += candidate.level;
  }
  if (maxLevel - minLevel <= 1.0e-6f)
    return {};
  const double mean = sum / static_cast<double>(candidates.size());

  std::vector<ProjectPlan> plans;
  for (const auto &candidate : candidates)
  {
    double delta = (mean - candidate.level) * strength / 100.0;
    if (mode == Mode::Up && delta <= 0.0)
      delta = 0.0;
    else if (mode == Mode::Down && delta >= 0.0)
      delta = 0.0;
    if (std::abs(delta) <= 1.0e-9)
      continue;
    const float before = candidate.note->getVolumeDb();
    const float after = std::clamp(
        static_cast<float>(before + delta), kMinVolumeDb, kMaxVolumeDb);
    if (std::abs(after - before) <= 1.0e-6f)
      continue;
    auto found = std::find_if(plans.begin(), plans.end(),
                              [&](const ProjectPlan &plan)
                              { return plan.project == candidate.project; });
    if (found == plans.end())
    {
      plans.push_back({candidate.project, {}});
      found = plans.end() - 1;
    }
    found->changes.push_back({candidate.note, before, after});
  }
  return plans;
}
} // namespace NoteLeveling
