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
  spaceAnchorLeft = nullptr;
  spaceAnchorRight = nullptr;
  spaceAnchorFrame = -1;
  spaceStartFrame = -1;
  spaceEndFrame = -1;
  if (had)
    owner_.repaint();
}

void SplitHandler::updateSpaceSpan(int frame) {
  if (spaceNote == nullptr)
    return;

  // At a shared bar the side dragged toward owns the hole. A click (release
  // on the bar itself) keeps the note under the pointer.
  if (spaceAnchorLeft != nullptr && spaceAnchorRight != nullptr) {
    if (frame < spaceAnchorFrame)
      spaceNote = spaceAnchorLeft;
    else if (frame > spaceAnchorFrame)
      spaceNote = spaceAnchorRight;
  }

  const int noteStart = spaceNote->getStartFrame();
  const int noteEnd = spaceNote->getEndFrame();
  int start = std::min(spaceAnchorFrame, frame);
  int end = std::max(spaceAnchorFrame, frame);
  start = juce::jlimit(noteStart, noteEnd, start);
  end = juce::jlimit(noteStart, noteEnd, end);

  // A click or a sub-frame drag opens the minimum analysis frame.
  if (end - start < 1) {
    if (frame <= noteStart) {
      start = noteStart;
      end = std::min(noteEnd, noteStart + 1);
    } else if (frame >= noteEnd) {
      end = noteEnd;
      start = std::max(noteStart, noteEnd - 1);
    } else {
      start = juce::jlimit(noteStart, noteEnd - 1, spaceAnchorFrame);
      end = start + 1;
    }
  }

  // Never swallow the whole note: one half must remain, never a zero-frame
  // fragment.
  if (start == noteStart && end == noteEnd) {
    if (frame >= spaceAnchorFrame)
      end = noteEnd - 1;
    else
      start = noteStart + 1;
  }

  spaceStartFrame = start;
  spaceEndFrame = end;
}

void SplitHandler::finishSpaceGesture() {
  Note *note = spaceNote;
  const int start = spaceStartFrame;
  const int end = spaceEndFrame;
  spaceNote = nullptr;
  spaceAnchorLeft = nullptr;
  spaceAnchorRight = nullptr;
  spaceAnchorFrame = -1;
  spaceStartFrame = -1;
  spaceEndFrame = -1;

  if (note == nullptr || owner_.project == nullptr || end <= start)
    return;
  if (!owner_.noteSplitter->splitNoteWithSpace(note, start, end))
    return;

  owner_.repaint();
  if (owner_.onPitchEditFinished)
    owner_.onPitchEditFinished();
}

bool SplitHandler::mouseDown(const juce::MouseEvent &e, float worldX,
                             float worldY) {
  if (!owner_.isCanvasPoint(e))
    return false;

  // 0.3.0 (V6): Separation with space. V6 (0.3.7) accepts any point of the
  // note, its two borders included; at a shared bar the drag direction picks
  // the note. A click uses the note under the pointer.
  if (owner_.currentEditorTool == EditorTool::SeparationWithSpace) {
    if (owner_.project == nullptr)
      return false;
    const int frame = frameAtX(worldX);
    spaceNote = nullptr;
    spaceAnchorLeft = nullptr;
    spaceAnchorRight = nullptr;
    for (auto &note : owner_.project->getNotes()) {
      if (note.isRest() || note.isDeleted())
        continue;
      const float noteY =
          (MAX_MIDI_NOTE - note.getAdjustedMidiNote()) *
          owner_.pixelsPerSemitone;
      if (worldY < noteY || worldY > noteY + owner_.pixelsPerSemitone)
        continue;
      if (frame < note.getStartFrame() || frame > note.getEndFrame())
        continue;
      if (frame == note.getStartFrame())
        spaceAnchorRight = &note;
      if (frame == note.getEndFrame())
        spaceAnchorLeft = &note;
      if (frame > note.getStartFrame() && frame < note.getEndFrame())
        spaceNote = &note;
    }
    if (spaceNote == nullptr)
      spaceNote =
          spaceAnchorRight != nullptr ? spaceAnchorRight : spaceAnchorLeft;
    if (spaceNote == nullptr)
      return false;
    spaceAnchorFrame = frame;
    updateSpaceSpan(frame);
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
    // D-459: a cut changes the boundaries, so the block has to be re-rendered.
    // Without the request the editor showed two notes and the audio kept the
    // original one (the leftover «s» in the body came from this).
    if (owner_.noteSplitter->splitNoteAtX(note, worldX) &&
        owner_.onPitchEditFinished)
      owner_.onPitchEditFinished();
    return true;
  }
  return false;
}

bool SplitHandler::mouseDrag(const juce::MouseEvent &e, float worldX,
                             float worldY) {
  juce::ignoreUnused(e, worldY);
  if (spaceNote == nullptr)
    return false;
  updateSpaceSpan(frameAtX(worldX));
  owner_.repaint();
  return true;
}

bool SplitHandler::mouseUp(const juce::MouseEvent &e, float worldX,
                           float worldY) {
  juce::ignoreUnused(e, worldY);
  if (spaceNote == nullptr)
    return false;
  // The release edge is the truth; updateSpaceSpan clamps it to the target.
  updateSpaceSpan(frameAtX(worldX));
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
