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

  // 0.4.2 (V1.1): full name and octave of a key, e.g. "D4" or "F#4". The
  // octave is the MIDI convention (C4 = 60, matching the old C labels).
  static juce::String noteNameForMidi(int midi)
  {
    static const char *noteNames[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                      "F#", "G",  "G#", "A",  "A#", "B"};
    const int pc = (midi % 12 + 12) % 12;
    return juce::String(noteNames[pc]) + juce::String(midi / 12 - 1);
  }

  // 0.4.3 (V1): only a marked tonic is named. C is no longer a label of its
  // own: with no manual/estimated tonic the keyboard stays unlabelled.
  static bool keyLabelVisible(bool isOctaveC, const Appearance &look)
  {
    juce::ignoreUnused(isOctaveC);
    return look.isManualRoot || look.isEstimatedTonic;
  }

  // 0.4.3 (V1): the single rule `draw` uses to decide the text of a row.
  // Public so a test can prove the label rule without reading pixels.
  static juce::String keyLabelForMidi(int midi, const Appearance &look)
  {
    const int pc = (midi % 12 + 12) % 12;
    if (!keyLabelVisible(pc == 0, look))
      return {};
    return noteNameForMidi(midi);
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
