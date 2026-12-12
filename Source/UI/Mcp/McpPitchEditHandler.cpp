// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// D-509 V6: el gesto MCP de pitch vive fuera de MainComponent.cpp (el guard de
// modularidad no deja crecer ese fichero) y entra en el historial con
// MultiNotePitchSetAction, para que undo/redo restaure el estado exacto.

#include "../MainComponent.h"
#include "../../Domain/NotePitch.h"
#include "../../Domain/PitchCurveProcessor.h"

#include <limits>
void MainComponent::handleMcpSetNoteMidi(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto &request = ctx.request;
  auto *response = &ctx.response;

  // D-182 measurement only: apply the same operation as a note drag
  // (NotePitch::applyEdit + rebuild + dirty range), so an inverted
  // contour is a real user edit, not a hand-written curve.
  const auto indicesVar = request.getProperty("indices", juce::var());
  const auto midiVar = request.getProperty("midi", juce::var());
  std::vector<int> indices;
  std::vector<float> midiValues;
  if (indicesVar.isArray())
    for (const auto &value : *indicesVar.getArray())
      indices.push_back(static_cast<int>(value));
  if (midiVar.isArray())
    for (const auto &value : *midiVar.getArray())
      midiValues.push_back(static_cast<float>(value));

  if (indices.empty() || indices.size() != midiValues.size())
    response->setProperty(
        "error", "set_note_midi necesita indices y midi del mismo tamano.");
  else
  {
    auto &notes = project->getNotes();
    int minFrame = std::numeric_limits<int>::max();
    int maxFrame = std::numeric_limits<int>::min();
    bool valid = true;
    juce::Array<juce::var> applied;
    std::vector<MultiNotePitchSetAction::Entry> undoEntries;
    undoEntries.reserve(indices.size());
    for (size_t i = 0; i < indices.size(); ++i)
    {
      const int index = indices[i];
      const float newMidi = midiValues[i];
      if (index < 0 || index >= static_cast<int>(notes.size()) ||
          notes[static_cast<size_t>(index)].isRest() ||
          !std::isfinite(newMidi))
      {
        valid = false;
        break;
      }
      auto &note = notes[static_cast<size_t>(index)];
      const float fromMidi = note.getMidiNote();
      const float sourceBefore = note.getLastNonMacroMidiNote();
      const float sourceAfter = NotePitch::applyEdit(
          note, *project, sourceBefore, fromMidi, newMidi);
      note.setPitchOffset(0.0f);
      note.markDirty();
      note.markSynthDirty();
      undoEntries.push_back({&note, fromMidi, newMidi, sourceBefore,
                             sourceAfter});
      minFrame = std::min(minFrame, note.getStartFrame());
      maxFrame = std::max(maxFrame, note.getEndFrame());
      auto entry = new juce::DynamicObject();
      entry->setProperty("index", index);
      entry->setProperty("from_midi", fromMidi);
      entry->setProperty("to_midi", newMidi);
      applied.add(juce::var(entry));
    }

    if (!valid)
      response->setProperty(
          "error", "set_note_midi: indice fuera de rango, nota rest o MIDI no finito; no se aplico nada.");
    else
    {
      PitchCurveProcessor::rebuildBaseFromNotes(*project);
      project->markNoteEditDirtyRange(minFrame, maxFrame);
      project->setModified(true);
      // D-509 V6: la edicion entra en el historial como un gesto del usuario,
      // para que undo/redo restaure exactamente el mismo estado y la cache
      // pueda acertar. Sin esto, `undo` no tenia nada que deshacer.
      auto action = std::make_unique<MultiNotePitchSetAction>(
          std::move(undoEntries),
          [project, minFrame, maxFrame](const std::vector<Note *> &)
          {
            PitchCurveProcessor::rebuildBaseFromNotes(*project);
            project->markNoteEditDirtyRange(minFrame, maxFrame);
          });
      if (undoManager)
        undoManager->addAction(std::move(action));
      pianoRoll.repaint();
      onPitchEdited();
      markRenderDirty();
      notifyProjectDataChanged();
      if (isPluginMode() && onPitchEditFinished)
        onPitchEditFinished();
      response->setProperty("applied", juce::var(applied));
      response->setProperty("dirty_start", minFrame);
      response->setProperty("dirty_end", maxFrame);
      response->setProperty("ok", true);
    }
  }
}

