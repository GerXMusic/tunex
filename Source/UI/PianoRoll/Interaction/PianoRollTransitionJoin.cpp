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

int PianoRollComponent::transitionRegionForNote(const Note &note) const
{
  if (project == nullptr)
    return -1;
  const auto &ranges = project->getAudioData().segmentChunkRanges;
  if (ranges.empty())
    return 0;
  const int midpoint = note.getSrcStartFrame() +
                       std::max(0, note.getSrcDurationFrames()) / 2;
  for (size_t i = 0; i < ranges.size(); ++i)
    if (midpoint >= ranges[i].first && midpoint < ranges[i].second)
      return static_cast<int>(i);
  return -1;
}

float PianoRollComponent::transitionCurveY(const Note &note, int frame) const
{
  float midi = note.getAdjustedMidiNote();
  if (project != nullptr)
  {
    const auto &audioData = project->getAudioData();
    if (frame >= 0 && frame < static_cast<int>(audioData.basePitch.size()) &&
        frame < static_cast<int>(audioData.deltaPitch.size()))
    {
      const float base = audioData.basePitch[static_cast<size_t>(frame)];
      const float delta = audioData.deltaPitch[static_cast<size_t>(frame)];
      if (base > 0.0f)
        midi = base + delta + project->getGlobalPitchOffset();
    }
  }
  return midiToY(midi) + pixelsPerSemitone * 0.5f;
}

bool PianoRollComponent::isEditableJoinBetween(const Note &left,
                                               const Note &right) const
{
  if (left.isRest() || right.isRest() || left.isDeleted() || right.isDeleted())
    return false;
  // Contiguous: the right note starts where the left one ends. A zero-length
  // join still counts (V4 asks for 0 ms to be editable).
  if (std::abs(right.getStartFrame() - left.getEndFrame()) > 1)
    return false;
  // V4: no connector over a gap or between different source regions.
  return transitionRegionForNote(left) == transitionRegionForNote(right);
}

juce::Path PianoRollComponent::transitionJoinPath(const Note &left,
                                                 const Note &right) const
{
  juce::Path path;
  if (!isEditableJoinBetween(left, right))
    return path;

  const float joinX = timeToX(framesToSeconds(left.getEndFrame()));
  const float ms =
      juce::jlimit(0.0f, static_cast<float>(Note::kMaxTransitionOutMs),
                   static_cast<float>(left.getTransitionOutMs()));
  // At 0 ms the connector keeps a visible 16 px grip; longer transitions
  // extend the Bezier with their effective duration.
  const float span = juce::jmax(16.0f, ms * pixelsPerSecond / 1000.0f * 2.0f);
  const float leftEdge =
      timeToX(framesToSeconds(left.getStartFrame())) + 4.0f;
  const float rightEdge =
      timeToX(framesToSeconds(right.getEndFrame())) - 4.0f;
  // V4 (0.3.7): the endpoints may be displaced in X by the transition span
  // and by short notes. Clamp them inside each note (never invert the path)
  // and take each Y from the SAME visual mapping at the endpoint's own X.
  const float x0 =
      juce::jlimit(juce::jmin(leftEdge, joinX), joinX, joinX - span * 0.5f);
  const float x1 =
      juce::jlimit(joinX, juce::jmax(rightEdge, joinX), joinX + span * 0.5f);
  const int startFrame = secondsToFrames(xToTime(x0));
  const int endFrame = secondsToFrames(xToTime(x1));
  const float y0 = transitionCurveY(left, startFrame);
  const float y1 = transitionCurveY(right, endFrame);

  const float dx = juce::jmax(1.0f, x1 - x0);
  path.startNewSubPath(x0, y0);
  path.cubicTo(x0 + dx * 0.38f, y0, x1 - dx * 0.38f, y1, x1, y1);
  return path;
}

juce::Path PianoRollComponent::transitionJoinHitPath(const Note &left,
                                                     const Note &right) const
{
  juce::Path hit;
  const auto path = transitionJoinPath(left, right);
  if (path.isEmpty())
    return hit;
  juce::PathStrokeType(14.0f, juce::PathStrokeType::curved,
                       juce::PathStrokeType::rounded)
      .createStrokedPath(hit, path);
  const auto grip = path.getPointAlongPath(path.getLength() * 0.5f);
  hit.addEllipse(grip.x - 8.0f, grip.y - 8.0f, 16.0f, 16.0f);
  return hit;
}

juce::Path PianoRollComponent::getTransitionJoinPathForTest(int leftIndex) const
{
  if (project == nullptr)
    return {};
  const auto &notes = project->getNotes();
  if (leftIndex < 0 || leftIndex + 1 >= static_cast<int>(notes.size()))
    return {};
  return transitionJoinPath(notes[static_cast<size_t>(leftIndex)],
                            notes[static_cast<size_t>(leftIndex + 1)]);
}

juce::Rectangle<float>
PianoRollComponent::joinConnectorBounds(const Note &left,
                                        const Note &right) const
{
  const auto path = transitionJoinPath(left, right);
  if (!path.isEmpty())
    return path.getBounds().expanded(10.0f);
  const float x = timeToX(framesToSeconds(left.getEndFrame()));
  return {x - kJoinHalfWidth, 0.0f, kJoinHalfWidth * 2.0f,
          std::max(kJoinMinHeight, pixelsPerSemitone)};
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
    if (transitionJoinHitPath(left, right).contains(worldX, worldY))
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
    const auto path = transitionJoinPath(left, right);
    if (path.isEmpty())
      continue;
    const bool hovered =
        hoveredTransitionJoinIndex == static_cast<int>(i);
    if (hovered)
    {
      g.setColour(APP_COLOR_PRIMARY.withAlpha(0.20f));
      g.strokePath(path, juce::PathStrokeType(8.0f,
                                              juce::PathStrokeType::curved,
                                              juce::PathStrokeType::rounded));
    }
    g.setColour(hovered ? APP_COLOR_PRIMARY_GLOW
                        : APP_COLOR_PRIMARY.withAlpha(0.80f));
    g.strokePath(path, juce::PathStrokeType(hovered ? 2.8f : 1.8f,
                                            juce::PathStrokeType::curved,
                                            juce::PathStrokeType::rounded));

    // Grip: the point the pointer takes. At 0 ms it is the whole visible
    // connector, so the ring makes it explicit.
    const auto grip = path.getPointAlongPath(path.getLength() * 0.5f);
    g.fillEllipse(juce::Rectangle<float>(0.0f, 0.0f, hovered ? 9.0f : 7.0f,
                                         hovered ? 9.0f : 7.0f)
                      .withCentre(grip));
    if (left.getTransitionOutMs() <= 0)
    {
      g.setColour(APP_COLOR_PRIMARY.withAlpha(0.55f));
      g.drawEllipse(juce::Rectangle<float>(0.0f, 0.0f, 14.0f, 14.0f)
                        .withCentre(grip),
                    1.0f);
    }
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

  // V4: one join is edited even when several notes are selected. The left
  // note becomes the only selection so the inspector edit touches exactly
  // this union and not the rest of the selection.
  auto selected = getSelectedNotes();
  if (selected.size() != 1 || selected.front() != &left)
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
      0.0f, static_cast<float>(Note::kMaxTransitionOutMs),
      transitionDragBaseMs + (worldX - transitionDragStartX));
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
