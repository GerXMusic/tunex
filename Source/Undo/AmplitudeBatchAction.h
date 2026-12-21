// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "AmplitudeAction.h"
#include "UndoableAction.h"
#include <functional>
#include <memory>
#include <utility>
#include <vector>

// 0.5.20: one document-level undo step for a leveling gesture that crosses
// items. Each item keeps its own AmplitudeAction (gain ratio through
// NoteGainCurve/volumeDb); this wrapper runs them together and asks once for
// the publication of every touched project.
class AmplitudeBatchAction final : public UndoableAction
{
public:
  using Notify = std::function<void(const std::vector<Project *> &)>;

  AmplitudeBatchAction(std::vector<std::unique_ptr<AmplitudeAction>> actions,
                       std::vector<Project *> projects, Notify notify,
                       juce::String name)
      : actions(std::move(actions)), projects(std::move(projects)),
        notify(std::move(notify)), name(std::move(name))
  {
  }

  void undo() override
  {
    for (auto it = actions.rbegin(); it != actions.rend(); ++it)
      if (*it)
        (*it)->undo();
    if (notify)
      notify(projects);
  }

  void redo() override
  {
    for (auto &action : actions)
      if (action)
        action->redo();
    if (notify)
      notify(projects);
  }

  bool requiresAudioResynthesis() const override { return false; }
  bool ownsProjectContext() const override { return true; }
  juce::String getName() const override { return name; }

private:
  std::vector<std::unique_ptr<AmplitudeAction>> actions;
  std::vector<Project *> projects;
  Notify notify;
  juce::String name;
};
