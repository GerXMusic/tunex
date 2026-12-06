#pragma once

#include "../../JuceHeader.h"
#include "../../Models/Project.h"
#include "../../Domain/ScaleUtils.h"
#include "CoordinateMapper.h"
#include "PianoRollViewHelpers.h"

/**
 * Draws the left-gutter piano keys panel with scale-aware neutral shading.
 * Stateless beyond the CoordinateMapper pointer; the component owns the
 * scale-mode state and resolves preview vs selected before passing it in.
 */
class PianoKeysRenderer
{
public:
  PianoKeysRenderer() = default;

  void setCoordinateMapper(CoordinateMapper *mapper) { coordMapper = mapper; }

  // 0.4.1 (V4): what the keyboard row for a pitch class shows. The estimated
  // tonic is independent of the snap and of a manual key; a manual scale keeps
  // its own overlay and root, and a manual root that differs from the estimate
  // is marked separately.
  struct Appearance
  {
    bool manualScaleVisible = false;
    bool inManualScale = true;
    bool isManualRoot = false;
    bool isEstimatedTonic = false;
  };

  static Appearance appearanceFor(int pitchClass, ScaleMode manualMode,
                                  int manualRoot, int estimatedRoot)
  {
    Appearance look;
    const int pc = (pitchClass % 12 + 12) % 12;
    look.manualScaleVisible =
        manualMode != ScaleMode::None && manualMode != ScaleMode::Chromatic &&
        manualRoot >= 0;
    if (look.manualScaleVisible)
    {
      const int root = (manualRoot % 12 + 12) % 12;
      look.isManualRoot = pc == root;
      look.inManualScale =
          pianoRollView::getScaleToneState(manualMode, pc, root) !=
          pianoRollView::ScaleToneState::OutOfScale;
    }
    if (estimatedRoot >= 0)
      look.isEstimatedTonic = pc == ((estimatedRoot % 12 + 12) % 12);
    return look;
  }

  void draw(juce::Graphics &g,
            int componentHeight,
            int scrollBarSize,
            ScaleMode manualScaleMode,
            int manualScaleRootNote,
            int estimatedTonicRootNote,
            float pitchAxisOffsetSemitones);

private:
  CoordinateMapper *coordMapper = nullptr;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PianoKeysRenderer)
};
