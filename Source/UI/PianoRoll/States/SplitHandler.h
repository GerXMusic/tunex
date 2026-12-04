#pragma once

#include "InteractionHandler.h"

class Note;
class NoteSplitter;

/**
 * Handles note splitting interactions in Split edit mode.
 * Manages the split guide line and executes note splits on click.
 */
class SplitHandler : public InteractionHandler {
public:
  explicit SplitHandler(PianoRollComponent &owner);

  bool mouseDown(const juce::MouseEvent &e, float worldX,
                 float worldY) override;
  bool mouseDrag(const juce::MouseEvent &e, float worldX,
                 float worldY) override;
  bool mouseUp(const juce::MouseEvent &e, float worldX,
               float worldY) override;
  void mouseMove(const juce::MouseEvent &e, float worldX,
                 float worldY) override;
  bool isActive() const override { return spaceNote != nullptr; }
  void cancel() override;

  // 0.3.0 (V6): the dragged span of Separation with space, in frames, for the
  // canvas guide. -1 when no gesture is in progress.
  bool isSpaceDragging() const { return spaceNote != nullptr; }
  bool isSpaceMode() const;
  int getSpaceStartFrame() const { return spaceStartFrame; }
  int getSpaceEndFrame() const { return spaceEndFrame; }
  Note *getSpaceNote() const { return spaceNote; }
  void clearSpaceGesture();

  // Accessors for rendering
  float getSplitGuideX() const { return splitGuideX; }
  Note *getSplitGuideNote() const { return splitGuideNote; }
  bool isHoveringMergeBoundary() const { return mergeFirstNote != nullptr; }
  bool isMergeBoundary(const Note *first, const Note *second) const
  {
    return mergeFirstNote == first && mergeSecondNote == second;
  }
  void clearGuide();

private:
  float splitGuideX = -1.0f;
  Note *splitGuideNote = nullptr;
  Note *mergeFirstNote = nullptr;
  Note *mergeSecondNote = nullptr;

  // Separation with space: press anywhere in one note (borders included) and
  // drag. At a shared bar the drag direction picks the target note; a click
  // keeps the note under the pointer.
  Note *spaceNote = nullptr;
  Note *spaceAnchorLeft = nullptr;
  Note *spaceAnchorRight = nullptr;
  int spaceAnchorFrame = -1;
  int spaceStartFrame = -1;
  int spaceEndFrame = -1;

  int frameAtX(float worldX) const;
  void updateSpaceSpan(int frame);
  void finishSpaceGesture();
};
