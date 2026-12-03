// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

// 0.3.0 (V4): the contextual Transition.
//
// With the Pitch tool active, every editable join between two contiguous notes
// of the region shows a Bezier connector. The very same bounds function feeds
// the painter and the pointer hit test, so what is seen is what can be taken.
// Hovering a connector shows the Transition state and the cursor; pressing it
// edits the LEFT note's transitionOutMs (D-225) through the inspector pipeline,
// so the connector and the inspector slider share the value and one undo step.
// Hovering alone never edits, and outside the connector the Pitch tool keeps
// its normal body drag.

#include "../../PianoRollComponent.h"
#include "../../GuiTypes.h"
#include "../../../Utils/UI/Theme.h"

namespace
{
constexpr float kJoinHalfWidth = 7.0f;
constexpr float kJoinMinHeight = 12.0f;
} // namespace

bool PianoRollComponent::isEditableJoinBetween(const Note &left,
                                               const Note &right) const
{
  if (left.isRest() || right.isRest() || left.isDeleted() || right.isDeleted())
    return false;
  // Contiguous: the right note starts where the left one ends. A zero-length
  // join still counts (V4 asks for 0 ms to be editable).
  return std::abs(right.getStartFrame() - left.getEndFrame()) <= 1;
}

juce::Rectangle<float>
PianoRollComponent::joinConnectorBounds(const Note &left,
                                        const Note &right) const
{
  const float x = timeToX(framesToSeconds(left.getEndFrame()));
  const float leftY = midiToY(left.getAdjustedMidiNote());
  const float rightY = midiToY(right.getAdjustedMidiNote());
  const float top = std::min(leftY, rightY);
  const float bottom = std::max(leftY, rightY) + pixelsPerSemitone;
  const float height = std::max(kJoinMinHeight, bottom - top);
  return {x - kJoinHalfWidth, top, kJoinHalfWidth * 2.0f, height};
}

std::optional<PianoRollComponent::TransitionJoin>
PianoRollComponent::transitionJoinAt(float worldX, float worldY) const
{
  if (project == nullptr)
    return std::nullopt;
  const auto &notes = project->getNotes();
  for (size_t i = 0; i + 1 < notes.size(); ++i)
  {
    const Note &left = notes[i];
    const Note &right = notes[i + 1];
    if (!isEditableJoinBetween(left, right))
      continue;
    if (joinConnectorBounds(left, right).contains(worldX, worldY))
      return TransitionJoin{static_cast<int>(i)};
  }
  return std::nullopt;
}

int PianoRollComponent::getEditableJoinCountForTest() const
{
  if (project == nullptr)
    return 0;
  const auto &notes = project->getNotes();
  int count = 0;
  for (size_t i = 0; i + 1 < notes.size(); ++i)
    if (isEditableJoinBetween(notes[i], notes[i + 1]))
      ++count;
  return count;
}

int PianoRollComponent::findTransitionJoinAtForTest(float worldX,
                                                    float worldY) const
{
  const auto hit = transitionJoinAt(worldX, worldY);
  return hit.has_value() ? hit->leftIndex : -1;
}

void PianoRollComponent::drawTransitionConnectors(juce::Graphics &g)
{
  if (project == nullptr || currentEditorTool != EditorTool::Pitch)
    return;
  const auto &notes = project->getNotes();
  for (size_t i = 0; i + 1 < notes.size(); ++i)
  {
    const Note &left = notes[i];
    const Note &right = notes[i + 1];
    if (!isEditableJoinBetween(left, right))
      continue;
    const auto bounds = joinConnectorBounds(left, right);
    const bool hovered =
        hoveredTransitionJoinIndex == static_cast<int>(i);
    const float x = bounds.getCentreX();
    const float top = bounds.getY();
    const float bottom = bounds.getBottom();
    // The amount of transition curves the connector: more ms, deeper S.
    const float amount = juce::jlimit(0.0f, 1.0f,
                                      static_cast<float>(left.getTransitionOutMs()) /
                                          250.0f);
    juce::Path path;
    path.startNewSubPath(x, top);
    path.cubicTo(x + 8.0f + amount * 10.0f, top + (bottom - top) * 0.33f,
                 x + 8.0f + amount * 10.0f, top + (bottom - top) * 0.66f,
                 x, bottom);

    g.setColour(hovered ? APP_COLOR_PRIMARY : APP_COLOR_PRIMARY.withAlpha(0.45f));
    g.strokePath(path, juce::PathStrokeType(hovered ? 2.0f : 1.3f,
                                            juce::PathStrokeType::curved,
                                            juce::PathStrokeType::rounded));

    // Grip: the point the pointer takes.
    g.fillEllipse(juce::Rectangle<float>(0.0f, 0.0f, 6.0f, 6.0f)
                      .withCentre({x, bounds.getCentreY()}));
  }
}

void PianoRollComponent::setTransitionJoinHover(float worldX, float worldY)
{
  if (currentEditorTool != EditorTool::Pitch)
  {
    hoveredTransitionJoinIndex = -1;
    return;
  }
  const auto hit = transitionJoinAt(worldX, worldY);
  const int next = hit.has_value() ? hit->leftIndex : -1;
  if (next == hoveredTransitionJoinIndex)
    return;
  hoveredTransitionJoinIndex = next;
  if (next >= 0)
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
  else
    updateMouseCursorForEditMode();
  repaint();
}

bool PianoRollComponent::beginTransitionJoinGestureAt(float worldX,
                                                     float worldY)
{
  if (currentEditorTool != EditorTool::Pitch || project == nullptr)
    return false;
  const auto hit = transitionJoinAt(worldX, worldY);
  if (!hit.has_value())
    return false;
  auto &notes = project->getNotes();
  const int leftIndex = hit->leftIndex;
  if (leftIndex < 0 || leftIndex + 1 >= static_cast<int>(notes.size()))
    return false;
  Note &left = notes[static_cast<size_t>(leftIndex)];

  // Transition needs an explicit selection; it belongs to the left note's
  // union with the right one.
  auto selected = getSelectedNotes();
  const bool inSelection = std::any_of(
      selected.begin(), selected.end(),
      [&left](const Note *n) { return n == &left; });
  if (!inSelection)
  {
    selectOnlyNote(project, &left);
    updatePitchToolHandlesFromSelection();
  }

  beginInspectorEdit(InspectorParam::Transition);
  const auto current = getInspectorValue(InspectorParam::Transition);
  if (!current.has_value())
  {
    endInspectorEdit();
    return false;
  }
  transitionJoinIndex = leftIndex;
  transitionDragStartX = worldX;
  transitionDragBaseMs = *current;
  transitionJoinDragActive = true;
  setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
  repaint();
  return true;
}

void PianoRollComponent::updateTransitionJoinGestureAt(float worldX)
{
  if (!transitionJoinDragActive)
    return;
  // Horizontal drag: right grows the transition, 1 ms per pixel.
  const float value = juce::jlimit(
      0.0f, 250.0f, transitionDragBaseMs + (worldX - transitionDragStartX));
  setInspectorEditValue(value);
  repaint();
}

void PianoRollComponent::endTransitionJoinGesture()
{
  if (!transitionJoinDragActive)
    return;
  transitionJoinDragActive = false;
  transitionJoinIndex = -1;
  endInspectorEdit();
  updateMouseCursorForEditMode();
  repaint();
}
