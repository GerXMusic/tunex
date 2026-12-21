// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

// 0.5.20: Level Notes macro. Computes the level plan over the selection (or
// the active item/track when empty), applies one AmplitudeAction per project
// and registers one document-level undo step.

#include "../../PianoRollComponent.h"
#include "../../../Domain/NoteLeveling.h"
#include "../../../Undo/AmplitudeAction.h"
#include "../../../Undo/AmplitudeBatchAction.h"

#include <memory>
#include <utility>
#include <vector>

bool PianoRollComponent::levelNotes(int strengthPercent, NoteLeveling::Mode mode)
{
  auto targetNotes = getInspectorTargets();
  auto targetProjects = inspectorTargetProjects();
  if (targetNotes.empty())
    return false;
  if (targetProjects.size() != targetNotes.size())
    targetProjects.resize(targetNotes.size(), project);

  std::vector<std::pair<Project *, Note *>> targets;
  targets.reserve(targetNotes.size());
  for (size_t i = 0; i < targetNotes.size(); ++i)
    if (targetNotes[i] != nullptr && targetProjects[i] != nullptr)
      targets.push_back({targetProjects[i], targetNotes[i]});

  const auto plans = NoteLeveling::computePlans(targets, strengthPercent, mode);
  if (plans.empty())
    return false;

  std::vector<Project *> projects;
  projects.reserve(plans.size());
  for (const auto &plan : plans)
    if (plan.project != nullptr && !plan.changes.empty())
      projects.push_back(plan.project);
  if (projects.empty())
    return false;

  if (!batchRenderPathAvailable(projects))
  {
    if (onBatchNotice)
      onBatchNotice(TR("notice.batch_render_pending"));
    return false;
  }

  std::vector<std::unique_ptr<AmplitudeAction>> actions;
  actions.reserve(plans.size());
  for (const auto &plan : plans)
  {
    if (plan.project == nullptr || plan.changes.empty())
      continue;
    std::vector<Note *> notes;
    std::vector<float> before;
    std::vector<float> after;
    notes.reserve(plan.changes.size());
    before.reserve(plan.changes.size());
    after.reserve(plan.changes.size());
    for (const auto &change : plan.changes)
    {
      notes.push_back(change.note);
      before.push_back(change.beforeDb);
      after.push_back(change.afterDb);
    }
    auto action = std::make_unique<AmplitudeAction>(
        *plan.project, std::move(notes), std::move(before), std::move(after),
        std::function<void()>{}, "Level Notes");
    action->redo();
    actions.push_back(std::move(action));
  }
  if (actions.empty())
    return false;

  auto safe = juce::Component::SafePointer<PianoRollComponent>(this);
  auto notify = [safe](const std::vector<Project *> &touched)
  {
    if (safe == nullptr)
      return;
    safe->invalidateWaveformCache();
    bool activeTouched = false;
    for (auto *owner : touched)
      if (owner != nullptr && owner == safe->project)
        activeTouched = true;
    if (activeTouched)
    {
      if (safe->onAmplitudeEdited)
        safe->onAmplitudeEdited();
      else if (safe->onPitchEdited)
        safe->onPitchEdited();
    }
    safe->queueBatchRenders(touched);
    safe->flushBatchRenders();
    safe->updatePitchToolHandlesFromSelection();
    safe->updatePreviewButtonBounds();
    safe->repaint();
  };

  if (undoManager)
    undoManager->addAction(std::make_unique<AmplitudeBatchAction>(
        std::move(actions), projects, notify, "Level Notes"));
  notify(projects);
  return true;
}
