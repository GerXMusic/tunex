#pragma once

#include "InteractionHandler.h"
#include "../../../Undo/TimingAction.h"

#include <utility>
#include <vector>

class Note;

class TimingHandler final : public InteractionHandler
{
public:
  explicit TimingHandler(PianoRollComponent& owner);

  bool mouseDown(const juce::MouseEvent& e, float worldX,
                 float worldY) override;
  bool mouseDrag(const juce::MouseEvent& e, float worldX,
                 float worldY) override;
  bool mouseUp(const juce::MouseEvent& e, float worldX,
               float worldY) override;
  void mouseMove(const juce::MouseEvent& e, float worldX,
                 float worldY) override;
  void draw(juce::Graphics& g) override;
  bool isActive() const override { return dragging || selecting; }
  void cancel() override;
  bool isHoveringStretchForTest() const { return hoverStretchActive; }

  // 0.3.9: the pointer (Main) tool can grab a note's lateral border and
  // stretch the shared boundary, exactly like the Timing tool. `isStretchAt`
  // is the hover test used for the cursor; `beginStretchAt` starts the same
  // drag the Timing tool would start.
  bool isStretchAt(float worldX, float worldY) const;
  bool beginStretchAt(float worldX, float worldY);

private:
  struct Boundary
  {
    float frame = 0.0f;
    Note* left = nullptr;
    Note* right = nullptr;
    Note* restCompanion = nullptr;
    float top = 0.0f;
    float bottom = 0.0f;
  };

  struct BoundaryKey
  {
    Note* left = nullptr;
    Note* right = nullptr;
  };

  std::vector<Boundary> buildBoundaries() const;
  int findBoundary(float worldX, float worldY,
                   const std::vector<Boundary>& boundaries) const;
  // V6 (0.3.7): one resolver for hover and press. A lateral border of the
  // note under the pointer wins over the frontier gesture, even on a shared
  // bar. Away from a note border the frontier keeps its gesture; inside the
  // note, the nearest edge still stretches. `stretchNote`/`movesEnd` identify
  // the exact note and side so hover and press agree.
  int resolveBoundaryIndex(float worldX, float worldY,
                           const std::vector<Boundary>& boundaries,
                           bool& stretch, Note*& stretchNote,
                           bool& movesEnd) const;
  // 0.3.9: only the 6 px lateral border (step 1), without the frontier or the
  // "nearest edge inside the note" fallbacks. The Main tool uses this so a
  // normal body drag never becomes a timing stretch.
  int resolveNoteBorderAt(float worldX, float worldY,
                          const std::vector<Boundary>& boundaries,
                          bool& stretch, Note*& stretchNote,
                          bool& movesEnd) const;
  std::vector<Note*> collectAffectedNotes(const Boundary& boundary) const;
  std::vector<Note*> collectAffectedNotes(
      const std::vector<Boundary>& boundaries) const;
  std::vector<NoteTimingState> captureAffected(
      const std::vector<Boundary>& boundaries) const;
  std::pair<float, float> getGroupDeltaRange(
      const std::vector<Boundary>& boundaries) const;
  void applyPreviewDelta(float delta);
  void clearAffectedPreviews();
  static BoundaryKey keyFor(const Boundary& boundary);
  static bool keysMatch(const BoundaryKey& a, const BoundaryKey& b);
  bool isSelected(const Boundary& boundary) const;
  void addSelected(const Boundary& boundary);
  void removeSelected(const Boundary& boundary);
  std::vector<Boundary> resolveSelection(
      const std::vector<Boundary>& boundaries) const;
  void updateMarqueeSelection(float worldX);

  Boundary activeBoundary;
  std::vector<Boundary> dragBoundaries;
  std::vector<BoundaryKey> selectedBoundaries;
  std::vector<BoundaryKey> selectionBaseline;
  std::vector<NoteTimingState> before;
  float previewDelta = 0.0f;
  float dragStartFrame = 0.0f; // V6: delta measured from the press, no jump
  float minimumDelta = 0.0f;
  float maximumDelta = 0.0f;
  float hoveredBoundaryFrame = -1.0f;
  bool hoverStretchActive = false;
  float selectionStartX = 0.0f;
  float selectionCurrentX = 0.0f;
  bool dragging = false;
  bool selecting = false;
};
