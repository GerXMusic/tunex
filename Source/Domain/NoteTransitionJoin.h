// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "../Models/Project.h"
#include <algorithm>

// 0.5.20: one rule for the editable join between two notes, shared by the
// connector hit test and the inspector's multi-selection transition edits.
namespace noteTransitionJoin
{
inline int regionForNote(const Project &project, const Note &note)
{
  const auto &ranges = project.getAudioData().segmentChunkRanges;
  if (ranges.empty())
    return 0;
  const int midpoint = note.getSrcStartFrame() +
                       std::max(0, note.getSrcDurationFrames()) / 2;
  for (size_t i = 0; i < ranges.size(); ++i)
    if (midpoint >= ranges[i].first && midpoint < ranges[i].second)
      return static_cast<int>(i);
  return -1;
}

inline bool isEditableJoin(const Project &project, const Note &left,
                           const Note &right)
{
  if (left.isRest() || right.isRest() || left.isDeleted() || right.isDeleted())
    return false;
  if (std::abs(right.getStartFrame() - left.getEndFrame()) > 1)
    return false;
  return regionForNote(project, left) == regionForNote(project, right);
}

// The right note of the valid outgoing join owned by `left`. The union
// belongs to the left note and the next note in the project's list, exactly
// like the connector. Returns nullptr for a rest, a gap or a region edge.
inline Note *outgoingJoinNote(Project &project, Note &left)
{
  auto &notes = project.getNotes();
  for (size_t i = 0; i + 1 < notes.size(); ++i)
    if (&notes[i] == &left)
      return isEditableJoin(project, notes[i], notes[i + 1])
                 ? &notes[i + 1]
                 : nullptr;
  return nullptr;
}

inline const Note *outgoingJoinNote(const Project &project, const Note &left)
{
  const auto &notes = project.getNotes();
  for (size_t i = 0; i + 1 < notes.size(); ++i)
    if (&notes[i] == &left)
      return isEditableJoin(project, notes[i], notes[i + 1])
                 ? &notes[i + 1]
                 : nullptr;
  return nullptr;
}
} // namespace noteTransitionJoin
