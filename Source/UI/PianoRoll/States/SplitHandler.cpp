#include "SplitHandler.h"
#include "../../PianoRollComponent.h"
#include "../NoteSplitter.h"
#include "../../../Utils/Core/Constants.h"

#include <algorithm>
#include <cmath>

SplitHandler::SplitHandler(PianoRollComponent &owner)
    : InteractionHandler(owner) {}

bool SplitHandler::isSpaceMode() const {
  return owner_.currentEditorTool == EditorTool::SeparationWithSpace;
}

int SplitHandler::frameAtX(float worldX) const {
  const double time = owner_.xToTime(worldX);
  return static_cast<int>(std::llround(
      time * static_cast<double>(SAMPLE_RATE) / static_cast<double>(HOP_SIZE)));
}

void SplitHandler::clearSpaceGesture() {
  const bool had = spaceNote != nullptr;
  spaceNote = nullptr;
  spaceAnchorFrame = -1;
  spaceStartFrame = -1;
  spaceEndFrame = -1;
  if (had)
    owner_.repaint();
}

void SplitHandler::finishSpaceGesture() {
  Note *note = spaceNote;
  const int anchor = spaceAnchorFrame;
  const int start = spaceStartFrame;
  const int end = spaceEndFrame;
  // Copy the identity before the split: the project vector may move.
  const int noteStart = note != nullptr ? note->getStartFrame() : -1;
  const int noteEnd = note != nullptr ? note->getEndFrame() : -1;
  spaceNote = nullptr;
  spaceAnchorFrame = -1;
  spaceStartFrame = -1;
  spaceEndFrame = -1;

  if (note == nullptr || owner_.project == nullptr || noteStart < 0 ||
      end - start < 2)
    return;
  // The gesture must stay inside ONE note. A drag whose release is on (or
  // beyond) a frontier is rejected without editing.
  if (anchor <= noteStart || anchor >= noteEnd || start <= noteStart ||
      end >= noteEnd)
    return;

  // Re-find the note: nothing should have moved, but the vector is the owner.
  Note *target = nullptr;
  for (auto &candidate : owner_.project->getNotes())
    if (candidate.getStartFrame() == noteStart &&
        candidate.getEndFrame() == noteEnd)
    {
      target = &candidate;
      break;
    }
  if (target == nullptr)
    return;

  if (owner_.noteSplitter->splitNoteWithSpace(target, start, end)) {
    owner_.repaint();
    if (owner_.onPitchEditFinished)
      owner_.onPitchEditFinished();
  }
}

bool SplitHandler::mouseDown(const juce::MouseEvent &e, float worldX,
                             float worldY) {
  if (!owner_.isCanvasPoint(e))
    return false;

  // 0.3.0 (V6): Separation with space is a drag inside one note.
  if (owner_.currentEditorTool == EditorTool::SeparationWithSpace) {
    Note *note = owner_.noteSplitter->findNoteAt(worldX, worldY);
    if (note == nullptr || note->isRest())
      return false;
    const int frame = frameAtX(worldX);
    if (frame <= note->getStartFrame() || frame >= note->getEndFrame())
      return false;
    spaceNote = note;
    spaceAnchorFrame = frame;
    spaceStartFrame = frame;
    spaceEndFrame = frame;
    owner_.repaint();
    return true;
  }

  if (mergeFirstNote && mergeSecondNote &&
      owner_.noteSplitter->mergeNotes(mergeFirstNote, mergeSecondNote))
  {
    clearGuide();
    return true;
  }

  Note *note = owner_.noteSplitter->findNoteAt(worldX, worldY);
  if (note) {
    owner_.noteSplitter->splitNoteAtX(note, worldX);
    return true;
  }
  return false;
}

bool SplitHandler::mouseDrag(const juce::MouseEvent &e, float worldX,
                             float worldY) {
  juce::ignoreUnused(e, worldY);
  if (spaceNote == nullptr)
    return false;
  const int frame = frameAtX(worldX);
  spaceStartFrame = std::min(spaceAnchorFrame, frame);
  spaceEndFrame = std::max(spaceAnchorFrame, frame);
  owner_.repaint();
  return true;
}

bool SplitHandler::mouseUp(const juce::MouseEvent &e, float worldX,
                           float worldY) {
  juce::ignoreUnused(e, worldY);
  if (spaceNote == nullptr)
    return false;
  // The release edge is the truth: a crossing beyond the note is rejected in
  // finishSpaceGesture, even if the drag preview clamped it.
  const int releaseFrame = frameAtX(worldX);
  spaceStartFrame = std::min(spaceAnchorFrame, releaseFrame);
  spaceEndFrame = std::max(spaceAnchorFrame, releaseFrame);
  finishSpaceGesture();
  return true;
}

void SplitHandler::mouseMove(const juce::MouseEvent &e, float worldX,
                             float worldY) {
  if (!owner_.isCanvasPoint(e)) {
    clearGuide();
    return;
  }

  if (!owner_.project) {
    clearGuide();
    return;
  }

  const auto mergeNotes =
      owner_.noteSplitter->findMergeableNotesAt(worldX, worldY);
  Note *const nextMergeFirst = mergeNotes.first;
  Note *const nextMergeSecond = mergeNotes.second;
  Note *const nextGuideNote = nextMergeFirst
                                  ? nullptr
                                  : owner_.noteSplitter->findNoteAt(worldX,
                                                                    worldY);
  const float nextGuideX = nextGuideNote ? worldX : -1.0f;

  const bool hoverChanged =
      nextMergeFirst != mergeFirstNote || nextMergeSecond != mergeSecondNote ||
      nextGuideNote != splitGuideNote || nextGuideX != splitGuideX;

  mergeFirstNote = nextMergeFirst;
  mergeSecondNote = nextMergeSecond;
  splitGuideNote = nextGuideNote;
  splitGuideX = nextGuideX;

  if (hoverChanged)
    owner_.repaint();
}

void SplitHandler::cancel() { clearGuide(); }

void SplitHandler::clearGuide() {
  const bool hadHover = splitGuideX >= 0 || splitGuideNote != nullptr ||
                        mergeFirstNote != nullptr || mergeSecondNote != nullptr;
  splitGuideX = -1.0f;
  splitGuideNote = nullptr;
  mergeFirstNote = nullptr;
  mergeSecondNote = nullptr;
  if (hadHover)
    owner_.repaint();
}
