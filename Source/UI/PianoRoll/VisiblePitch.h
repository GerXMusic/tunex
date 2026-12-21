#pragma once

#include "../../Models/Project.h"

// 0.5.21: una sola regla de altura visible para el piano roll. El Pitch Offset
// global es solo representacion: la vista editada dibuja y acepta clics en
// midi del modelo + offset global; el modelo, la persistencia y el render no
// cambian. La vista de fuente (bypass) muestra el MIDI original sin offset.
namespace pianoRollPitch
{
inline float globalOffset(const Project *project)
{
  return project != nullptr ? project->getGlobalPitchOffset() : 0.0f;
}

inline float visibleMidi(float modelMidi, float globalPitchOffset)
{
  return modelMidi + globalPitchOffset;
}

inline float visibleMidiForModel(const Project *project, float modelMidi)
{
  return visibleMidi(modelMidi, globalOffset(project));
}

inline float modelMidiFromVisible(const Project *project, float visibleMidiValue)
{
  return visibleMidiValue - globalOffset(project);
}

inline float visibleNoteMidi(const Project *project, const Note &note,
                             bool sourceView = false)
{
  return sourceView ? note.getOriginalMidiNote()
                    : visibleMidiForModel(project, note.getAdjustedMidiNote());
}
} // namespace pianoRollPitch
