#include "TimingHandler.h"

#include "../../PianoRollComponent.h"
#include "../VisiblePitch.h"
#include "../../../Utils/Core/Constants.h"
#include "../../../Domain/TimingRegionUtils.h"
#include "../../../Utils/UI/Theme.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

TimingHandler::TimingHandler(PianoRollComponent& owner)
    : InteractionHandler(owner) {}

std::vector<TimingHandler::Boundary> TimingHandler::buildBoundaries() const
{
  std::vector<Note*> notes;
  if (!owner_.project)
    return {};

  for (auto& note : owner_.project->getNotes())
    if (!note.isRest())
      notes.push_back(&note);
  std::sort(notes.begin(), notes.end(), [](const Note* a, const Note* b)
  {
    return a->getStartFrame() < b->getStartFrame();
  });

  std::vector<Boundary> result;
  auto addEdge = [&](float frame, Note* left, Note* right)
  {
    auto existing = std::find_if(result.begin(), result.end(),
                                 [frame](const Boundary& b)
                                 { return std::abs(b.frame - frame) < 0.001f; });
    if (existing == result.end())
    {
      result.push_back({frame, left, right, nullptr, 0.0f, 0.0f});
      return;
    }
    if (left)
      existing->left = left;
    if (right)
      existing->right = right;
  };

  for (auto* note : notes)
  {
    addEdge(note->getVisualStartFrame(), nullptr, note);
    addEdge(note->getVisualEndFrame(), note, nullptr);
  }

  for (auto& boundary : result)
  {
    std::vector<Note*> drawnNotes;
    if (boundary.left)
      drawnNotes.push_back(boundary.left);
    if (boundary.right)
      drawnNotes.push_back(boundary.right);

    if (!boundary.left && boundary.right)
    {
      for (auto* note : notes)
        if (note->getVisualEndFrame() < boundary.frame &&
            (!boundary.restCompanion ||
             note->getVisualEndFrame() >
                 boundary.restCompanion->getVisualEndFrame()))
          boundary.restCompanion = note;
    }
    else if (boundary.left && !boundary.right)
    {
      for (auto* note : notes)
        if (note->getVisualStartFrame() > boundary.frame &&
            (!boundary.restCompanion ||
             note->getVisualStartFrame() <
                 boundary.restCompanion->getVisualStartFrame()))
          boundary.restCompanion = note;
    }

    float top = std::numeric_limits<float>::max();
    float bottom = std::numeric_limits<float>::lowest();
    for (auto* note : drawnNotes)
    {
      const float y = owner_.midiToY(pianoRollPitch::visibleNoteMidi(
          owner_.project, *note));
      top = std::min(top, y);
      bottom = std::max(bottom, y + owner_.pixelsPerSemitone);
    }
    boundary.top = top;
    boundary.bottom = bottom;
  }

  std::sort(result.begin(), result.end(), [](const Boundary& a,
                                             const Boundary& b)
  { return a.frame < b.frame; });
  return result;
}

int TimingHandler::findBoundary(float worldX, float,
                                const std::vector<Boundary>& boundaries) const
{
  constexpr float hitPadding = 6.0f;
  int best = -1;
  float bestDistance = hitPadding + 1.0f;
  for (size_t i = 0; i < boundaries.size(); ++i)
  {
    const auto& boundary = boundaries[i];
    const float x = static_cast<float>(framesToSeconds(boundary.frame) *
                                       owner_.pixelsPerSecond);
    const float distance = std::abs(worldX - x);
    if (distance <= hitPadding && distance < bestDistance)
    {
      best = static_cast<int>(i);
      bestDistance = distance;
    }
  }
  return best;
}

int TimingHandler::resolveNoteBorderAt(
    float worldX, float worldY, const std::vector<Boundary>& boundaries,
    bool& stretch, Note*& stretchNote, bool& movesEnd) const
{
  stretch = false;
  stretchNote = nullptr;
  movesEnd = false;
  if (owner_.project == nullptr)
    return -1;

  constexpr float kBorderZone = 6.0f;
  constexpr float kEdgeTolerance = 1.0f;
  const auto boundaryIndexFor = [&](float frame) {
    for (size_t i = 0; i < boundaries.size(); ++i)
      if (std::abs(boundaries[i].frame - frame) < 0.5f)
        return static_cast<int>(i);
    return -1;
  };

  // A lateral border of the note under the pointer. Equal distances prefer the
  // start side, so at the exact bar hover and press both resolve to the right
  // note's start. 0.3.9: the returned boundary carries both sides on a shared
  // bar, so the drag moves the two notes.
  float bestDistance = kBorderZone + 1.0f;
  for (auto &note : owner_.project->getNotes())
  {
    if (note.isRest() || note.isDeleted())
      continue;
    const float startX = static_cast<float>(
        framesToSeconds(note.getVisualStartFrame()) * owner_.pixelsPerSecond);
    const float endX = static_cast<float>(
        framesToSeconds(note.getVisualEndFrame()) * owner_.pixelsPerSecond);
    const float noteY =
        (MAX_MIDI_NOTE - note.getAdjustedMidiNote()) * owner_.pixelsPerSemitone;
    if (worldX < startX - kEdgeTolerance || worldX > endX + kEdgeTolerance ||
        worldY < noteY || worldY > noteY + owner_.pixelsPerSemitone)
      continue;
    const float startDistance = std::abs(worldX - startX);
    if (startDistance <= kBorderZone &&
        startDistance <= bestDistance + kEdgeTolerance)
    {
      bestDistance = startDistance;
      stretchNote = &note;
      movesEnd = false;
    }
    const float endDistance = std::abs(worldX - endX);
    if (endDistance <= kBorderZone &&
        endDistance < bestDistance - kEdgeTolerance)
    {
      bestDistance = endDistance;
      stretchNote = &note;
      movesEnd = true;
    }
  }
  if (stretchNote == nullptr)
    return -1;

  stretch = true;
  const float frame = movesEnd
                          ? static_cast<float>(stretchNote->getVisualEndFrame())
                          : static_cast<float>(
                                stretchNote->getVisualStartFrame());
  return boundaryIndexFor(frame);
}

int TimingHandler::resolveBoundaryIndex(
    float worldX, float worldY, const std::vector<Boundary>& boundaries,
    bool& stretch, Note*& stretchNote, bool& movesEnd) const
{
  stretch = false;
  stretchNote = nullptr;
  movesEnd = false;
  if (owner_.project == nullptr)
    return -1;

  // 1. A lateral border of the note under the pointer wins, even when it
  // coincides with a shared bar.
  const int border = resolveNoteBorderAt(worldX, worldY, boundaries, stretch,
                                         stretchNote, movesEnd);
  if (border >= 0)
    return border;

  // 2. Away from a note border the frontier gesture keeps its behaviour.
  const int edge = findBoundary(worldX, worldY, boundaries);
  if (edge >= 0)
    return edge;

  // 3. Inside the note, the nearest edge still stretches (legacy V6).
  const auto boundaryIndexFor = [&boundaries](float frame) {
    for (size_t i = 0; i < boundaries.size(); ++i)
      if (std::abs(boundaries[i].frame - frame) < 0.5f)
        return static_cast<int>(i);
    return -1;
  };
  Note *under = nullptr;
  for (auto &note : owner_.project->getNotes())
  {
    if (note.isRest() || note.isDeleted())
      continue;
    const float startX = static_cast<float>(
        framesToSeconds(note.getVisualStartFrame()) * owner_.pixelsPerSecond);
    const float endX = static_cast<float>(
        framesToSeconds(note.getVisualEndFrame()) * owner_.pixelsPerSecond);
    const float noteY =
        (MAX_MIDI_NOTE - note.getAdjustedMidiNote()) * owner_.pixelsPerSemitone;
    if (worldX >= startX && worldX <= endX && worldY >= noteY &&
        worldY <= noteY + owner_.pixelsPerSemitone)
    {
      under = &note;
      break;
    }
  }
  if (under == nullptr)
    return -1;

  const float startX = static_cast<float>(
      framesToSeconds(under->getVisualStartFrame()) * owner_.pixelsPerSecond);
  const float endX = static_cast<float>(
      framesToSeconds(under->getVisualEndFrame()) * owner_.pixelsPerSecond);
  const float edgeFrame =
      (worldX - startX <= endX - worldX)
          ? static_cast<float>(under->getVisualStartFrame())
          : static_cast<float>(under->getVisualEndFrame());
  const int index = boundaryIndexFor(edgeFrame);
  if (index >= 0)
  {
    stretch = true;
    stretchNote = under;
    movesEnd = std::abs(edgeFrame -
                        static_cast<float>(under->getVisualEndFrame())) < 0.5f;
  }
  return index;
}

std::vector<Note*> TimingHandler::collectAffectedNotes(
    const Boundary& boundary) const
{
  std::vector<Note*> notes;
  for (auto* note : {boundary.left, boundary.right, boundary.restCompanion})
    if (note && std::find(notes.begin(), notes.end(), note) == notes.end())
      notes.push_back(note);
  return notes;
}

std::vector<Note*> TimingHandler::collectAffectedNotes(
    const std::vector<Boundary>& boundaries) const
{
  std::vector<Note*> notes;
  for (const auto& boundary : boundaries)
    for (auto* note : collectAffectedNotes(boundary))
      if (std::find(notes.begin(), notes.end(), note) == notes.end())
        notes.push_back(note);
  return notes;
}

std::vector<NoteTimingState> TimingHandler::captureAffected(
    const std::vector<Boundary>& boundaries) const
{
  std::vector<NoteTimingState> states;
  for (auto* note : collectAffectedNotes(boundaries))
    states.push_back(NoteTimingState::capture(*note));
  return states;
}

std::pair<float, float> TimingHandler::getGroupDeltaRange(
    const std::vector<Boundary>& boundaries) const
{
  if (!owner_.project || boundaries.empty())
    return {0.0f, 0.0f};

  const auto movesStart = [&](const Note* note)
  {
    return std::any_of(boundaries.begin(), boundaries.end(),
                       [note](const Boundary& boundary)
                       { return boundary.right == note; });
  };
  const auto movesEnd = [&](const Note* note)
  {
    return std::any_of(boundaries.begin(), boundaries.end(),
                       [note](const Boundary& boundary)
                       { return boundary.left == note; });
  };

  const float frameCount = static_cast<float>(
      owner_.project->getAudioData().getNumFrames());
  float minimum = std::numeric_limits<float>::lowest();
  float maximum = std::numeric_limits<float>::max();

  for (const auto& boundary : boundaries)
  {
    minimum = std::max(minimum, -boundary.frame);
    maximum = std::min(maximum, frameCount - boundary.frame);

    if (boundary.left && !movesStart(boundary.left))
      minimum = std::max(
          minimum,
          boundary.left->getVisualStartFrame() + 1.0f - boundary.frame);
    if (boundary.right && !movesEnd(boundary.right))
      maximum = std::min(
          maximum,
          boundary.right->getVisualEndFrame() - 1.0f - boundary.frame);

    // A boundary next to a rest may approach the neighboring region/note, but
    // never cross it or remove the required one-frame rest. If both sides are
    // selected, their shared translation preserves the rest length.
    if (!boundary.left && boundary.restCompanion &&
        !movesEnd(boundary.restCompanion))
      minimum = std::max(
          minimum,
          boundary.restCompanion->getVisualEndFrame() + 1.0f -
              boundary.frame);
    if (!boundary.right && boundary.restCompanion &&
        !movesStart(boundary.restCompanion))
      maximum = std::min(
          maximum,
          boundary.restCompanion->getVisualStartFrame() - 1.0f -
              boundary.frame);

    // The unpitched audio attached to a region's first/last note moves without
    // changing length. Constraints between two selected regions cancel out;
    // only the project edge or an unselected neighboring region limits them.
    if (boundary.right &&
        timingRegions::isFirstNote(*owner_.project, *boundary.right))
    {
      const auto region =
          timingRegions::getSourceRegion(*owner_.project, *boundary.right);
      const float leadLength = static_cast<float>(
          boundary.right->getSrcStartFrame() - region.start);
      float earliestRegionStart = 0.0f;
      if (region.index > 0)
      {
        const auto previousRegion =
            timingRegions::regionAt(*owner_.project, region.index - 1);
        const auto* previousLast =
            timingRegions::lastNote(*owner_.project, previousRegion);
        if (!previousLast || !movesEnd(previousLast))
          earliestRegionStart =
              timingRegions::visualEnd(*owner_.project, previousRegion) +
              1.0f;
      }
      minimum = std::max(
          minimum,
          earliestRegionStart + leadLength - boundary.frame);
    }

    if (boundary.left &&
        timingRegions::isLastNote(*owner_.project, *boundary.left))
    {
      const auto region =
          timingRegions::getSourceRegion(*owner_.project, *boundary.left);
      const float tailLength = static_cast<float>(
          region.end - boundary.left->getSrcEndFrame());
      float latestRegionEnd = frameCount;
      if (region.index + 1 < timingRegions::regionCount(*owner_.project))
      {
        const auto nextRegion =
            timingRegions::regionAt(*owner_.project, region.index + 1);
        const auto* nextFirst =
            timingRegions::firstNote(*owner_.project, nextRegion);
        if (!nextFirst || !movesStart(nextFirst))
          latestRegionEnd =
              timingRegions::visualStart(*owner_.project, nextRegion) -
              1.0f;
      }
      maximum = std::min(
          maximum,
          latestRegionEnd - tailLength - boundary.frame);
    }
  }

  return minimum <= maximum ? std::pair<float, float>{minimum, maximum}
                            : std::pair<float, float>{0.0f, 0.0f};
}

void TimingHandler::applyPreviewDelta(float delta)
{
  previewDelta = std::clamp(delta, minimumDelta, maximumDelta);
  for (const auto& boundary : dragBoundaries)
  {
    const float frame = boundary.frame + previewDelta;
    if (boundary.left)
      boundary.left->setTimingPreviewEndFrame(frame);
    if (boundary.right)
      boundary.right->setTimingPreviewStartFrame(frame);
  }
  owner_.repaint();
}

void TimingHandler::clearAffectedPreviews()
{
  for (auto* note : collectAffectedNotes(dragBoundaries))
    note->clearTimingPreview();
}

TimingHandler::BoundaryKey TimingHandler::keyFor(const Boundary& boundary)
{
  return {boundary.left, boundary.right};
}

bool TimingHandler::keysMatch(const BoundaryKey& a, const BoundaryKey& b)
{
  return a.left == b.left && a.right == b.right;
}

bool TimingHandler::isSelected(const Boundary& boundary) const
{
  const auto key = keyFor(boundary);
  return std::any_of(selectedBoundaries.begin(), selectedBoundaries.end(),
                     [&](const BoundaryKey& selected)
                     { return keysMatch(selected, key); });
}

void TimingHandler::addSelected(const Boundary& boundary)
{
  if (!isSelected(boundary))
    selectedBoundaries.push_back(keyFor(boundary));
}

void TimingHandler::removeSelected(const Boundary& boundary)
{
  const auto key = keyFor(boundary);
  selectedBoundaries.erase(
      std::remove_if(selectedBoundaries.begin(), selectedBoundaries.end(),
                     [&](const BoundaryKey& selected)
                     { return keysMatch(selected, key); }),
      selectedBoundaries.end());
}

std::vector<TimingHandler::Boundary> TimingHandler::resolveSelection(
    const std::vector<Boundary>& boundaries) const
{
  std::vector<Boundary> result;
  for (const auto& boundary : boundaries)
    if (isSelected(boundary))
      result.push_back(boundary);
  return result;
}

void TimingHandler::updateMarqueeSelection(float worldX)
{
  selectionCurrentX = worldX;
  selectedBoundaries = selectionBaseline;
  const float left = std::min(selectionStartX, selectionCurrentX);
  const float right = std::max(selectionStartX, selectionCurrentX);
  for (const auto& boundary : buildBoundaries())
  {
    const float x = static_cast<float>(framesToSeconds(boundary.frame) *
                                       owner_.pixelsPerSecond);
    if (x >= left && x <= right)
      addSelected(boundary);
  }
  owner_.repaint();
}

bool TimingHandler::mouseDown(const juce::MouseEvent& e, float worldX,
                              float worldY)
{
  if (!owner_.isCanvasPoint(e))
    return false;

  const auto boundaries = buildBoundaries();
  bool stretchHit = false;
  Note *stretchNote = nullptr;
  bool stretchMovesEnd = false;
  const int index = resolveBoundaryIndex(worldX, worldY, boundaries,
                                         stretchHit, stretchNote,
                                         stretchMovesEnd);

  if (index < 0)
  {
    selecting = true;
    selectionStartX = selectionCurrentX = worldX;
    selectionBaseline = e.mods.isShiftDown()
                            ? selectedBoundaries
                            : std::vector<BoundaryKey>{};
    selectedBoundaries = selectionBaseline;
    owner_.repaint();
    return true;
  }

  activeBoundary = boundaries[static_cast<size_t>(index)];
  const bool stretchGesture = stretchHit && stretchNote != nullptr;
  if (e.mods.isShiftDown() && isSelected(activeBoundary))
  {
    removeSelected(activeBoundary);
    owner_.repaint();
    return true;
  }

  if (!e.mods.isShiftDown() && !isSelected(activeBoundary))
    selectedBoundaries.clear();
  addSelected(activeBoundary);
  if (stretchGesture)
  {
    // 0.3.9: a shared bar always moves BOTH adjacent notes. The resolved
    // boundary already carries its left and right side; an outer edge or a
    // gap has only one side and therefore only moves that side. This removes
    // the V6 asymmetry where grabbing the bar from the right moved only the
    // right note's start.
    dragBoundaries = {activeBoundary};
  }
  else
  {
    dragBoundaries = resolveSelection(boundaries);
  }
  before = captureAffected(dragBoundaries);
  const auto deltaRange = getGroupDeltaRange(dragBoundaries);
  minimumDelta = deltaRange.first;
  maximumDelta = deltaRange.second;
  dragStartFrame = worldX / std::max(1.0f, owner_.pixelsPerSecond) *
                   SAMPLE_RATE / static_cast<float>(HOP_SIZE);
  previewDelta = 0.0f;
  dragging = true;
  owner_.repaint();
  return true;
}

bool TimingHandler::isStretchAt(float worldX, float worldY) const
{
  if (owner_.project == nullptr)
    return false;
  const auto boundaries = buildBoundaries();
  bool stretchHit = false;
  Note *stretchNote = nullptr;
  bool stretchMovesEnd = false;
  const int index = resolveNoteBorderAt(worldX, worldY, boundaries, stretchHit,
                                        stretchNote, stretchMovesEnd);
  return index >= 0 && stretchHit && stretchNote != nullptr;
}

bool TimingHandler::beginStretchAt(float worldX, float worldY)
{
  if (owner_.project == nullptr || dragging || selecting)
    return false;
  const auto boundaries = buildBoundaries();
  bool stretchHit = false;
  Note *stretchNote = nullptr;
  bool stretchMovesEnd = false;
  const int index = resolveNoteBorderAt(worldX, worldY, boundaries, stretchHit,
                                        stretchNote, stretchMovesEnd);
  if (index < 0 || !stretchHit || stretchNote == nullptr)
    return false;

  // 0.3.9: the pointer tool reuses the timing drag. The full boundary moves,
  // so a shared bar stretches both notes and an outer edge only its own side.
  activeBoundary = boundaries[static_cast<size_t>(index)];
  selectedBoundaries.clear();
  addSelected(activeBoundary);
  dragBoundaries = {activeBoundary};
  before = captureAffected(dragBoundaries);
  const auto deltaRange = getGroupDeltaRange(dragBoundaries);
  minimumDelta = deltaRange.first;
  maximumDelta = deltaRange.second;
  dragStartFrame = worldX / std::max(1.0f, owner_.pixelsPerSecond) *
                   SAMPLE_RATE / static_cast<float>(HOP_SIZE);
  previewDelta = 0.0f;
  dragging = true;
  owner_.repaint();
  return true;
}

bool TimingHandler::mouseDrag(const juce::MouseEvent&, float worldX, float)
{
  if (selecting)
  {
    updateMarqueeSelection(worldX);
    return true;
  }
  if (!dragging || !owner_.project)
    return false;

  const float seconds = worldX / std::max(1.0f, owner_.pixelsPerSecond);
  const float frame = seconds * SAMPLE_RATE / static_cast<float>(HOP_SIZE);
  // V6: the delta is measured from where the drag started, not from the
  // boundary, so taking a stretch inside the note never jumps on the first
  // move (edge gestures keep their exact pointer delta too).
  applyPreviewDelta(frame - dragStartFrame);
  if (owner_.onPitchEdited)
    owner_.onPitchEdited();
  return true;
}

bool TimingHandler::mouseUp(const juce::MouseEvent&, float, float)
{
  if (selecting)
  {
    selecting = false;
    selectionBaseline.clear();
    owner_.repaint();
    return true;
  }
  if (!dragging || !owner_.project)
    return false;

  dragging = false;
  const float snappedDelta = std::clamp(
      static_cast<float>(std::lround(previewDelta)), minimumDelta,
      maximumDelta);
  clearAffectedPreviews();
  for (const auto& boundary : dragBoundaries)
  {
    const int committedFrame = static_cast<int>(
        std::lround(boundary.frame + snappedDelta));
    if (boundary.left)
      boundary.left->setEndFrame(committedFrame);
    if (boundary.right)
      boundary.right->setStartFrame(committedFrame);
  }
  auto after = captureAffected(dragBoundaries);
  bool changed = before.size() == after.size();
  if (changed)
  {
    changed = false;
    for (size_t i = 0; i < before.size(); ++i)
      if (before[i].startFrame != after[i].startFrame ||
          before[i].endFrame != after[i].endFrame)
      {
        changed = true;
        break;
      }
  }

  if (changed)
  {
    // Preview commits stage the snapped frames directly on the notes. Restore
    // the captured state first so applyNoteTimingStates can distinguish notes
    // that actually moved from unchanged rest companions. Otherwise a prior
    // inward region edit can clear audio written by this edit.
    for (const auto& state : before)
    {
      if (!state.note)
        continue;
      state.note->setStartFrame(state.startFrame);
      state.note->setEndFrame(state.endFrame);
    }
    applyNoteTimingStates(*owner_.project, after);
    owner_.invalidateBasePitchCache();
    if (owner_.undoManager)
      owner_.undoManager->addAction(std::make_unique<TimingAction>(
          *owner_.project, before, after));
  }
  if (changed && owner_.onPitchEditFinished)
    owner_.onPitchEditFinished();
  before.clear();
  dragBoundaries.clear();
  owner_.repaint();
  return true;
}

void TimingHandler::mouseMove(const juce::MouseEvent& e, float worldX,
                              float worldY)
{
  if (!owner_.isCanvasPoint(e))
  {
    hoverStretchActive = false;
    if (hoveredBoundaryFrame >= 0.0f)
    {
      hoveredBoundaryFrame = -1.0f;
      owner_.repaint();
    }
    owner_.setMouseCursor(juce::MouseCursor::NormalCursor);
    return;
  }

  const auto boundaries = buildBoundaries();
  bool stretchHit = false;
  Note *stretchNote = nullptr;
  bool stretchMovesEnd = false;
  const int index = resolveBoundaryIndex(worldX, worldY, boundaries,
                                         stretchHit, stretchNote,
                                         stretchMovesEnd);
  hoverStretchActive = stretchHit && index >= 0;
  const float nextHover = index >= 0
                              ? boundaries[static_cast<size_t>(index)].frame
                              : -1.0f;
  if (std::abs(nextHover - hoveredBoundaryFrame) > 0.001f)
  {
    hoveredBoundaryFrame = nextHover;
    owner_.repaint();
  }
  owner_.setMouseCursor(index >= 0 ? owner_.stretchCursor()
                                   : owner_.canvasCursorForCurrentTool());
}

void TimingHandler::draw(juce::Graphics& g)
{
  const float canvasHeight =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * owner_.pixelsPerSemitone;
  for (const auto& boundary : buildBoundaries())
  {
    const float x = static_cast<float>(framesToSeconds(boundary.frame) *
                                       owner_.pixelsPerSecond);
    const bool selected = isSelected(boundary);
    const bool hovered = std::abs(boundary.frame -
                                  hoveredBoundaryFrame) < 0.001f;
    const bool highlighted = hovered || (dragging && selected);
    g.setColour(highlighted
                    ? juce::Colour(0xFFFFFFFFu)
                    : selected ? juce::Colour(0xFFFFFFFFu)
                               : APP_COLOR_TEXT_PRIMARY.withAlpha(0.72f));
    const float width = highlighted || selected ? 2.0f : 1.0f;
    g.fillRect(x - width * 0.5f, 0.0f, width, canvasHeight);
  }

  if (selecting)
  {
    const float left = std::min(selectionStartX, selectionCurrentX);
    const float width = std::abs(selectionCurrentX - selectionStartX);
    g.setColour(juce::Colours::white.withAlpha(0.12f));
    g.fillRect(left, 0.0f, width, canvasHeight);
    g.setColour(juce::Colours::white.withAlpha(0.75f));
    g.drawRect(left, 0.0f, width, canvasHeight, 1.0f);
  }
}

void TimingHandler::cancel()
{
  if (dragging && owner_.project)
    clearAffectedPreviews();
  dragging = false;
  selecting = false;
  before.clear();
  dragBoundaries.clear();
  selectedBoundaries.clear();
  selectionBaseline.clear();
  hoveredBoundaryFrame = -1.0f;
  owner_.repaint();
}

