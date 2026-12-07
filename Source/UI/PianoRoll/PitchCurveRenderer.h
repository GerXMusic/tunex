#pragma once

#include "../../JuceHeader.h"
#include "../../Models/Project.h"
#include "CoordinateMapper.h"

#include <vector>
#include <unordered_map>

class SelectHandler;
class PitchEditor;

/**
 * Draws the F0 / delta / base pitch curves over the grid, and owns the
 * generated-base-pitch cache. Cache is regenerated on demand when notes change
 * (detected by note-count + total-frame mismatch) or when externally
 * invalidated.
 */
class PitchCurveRenderer
{
public:
  struct Params
  {
    bool showDeltaPitch;
    bool showBasePitch;
    bool showUvInterpolationDebug;
    bool showActualF0Debug;
    bool showCleanedF0Debug;
    bool showVocoderF0Debug;
    bool hidePitchCurves = false;
    float pitchCurveAlpha = 1.0f;
    const std::vector<float>* midiCurveOverride = nullptr;
    int componentWidth;
  };

  PitchCurveRenderer() = default;

  void setCoordinateMapper(CoordinateMapper *m) { coordMapper = m; }
  void setProject(Project *p)
  {
    project = p;
    invalidateBasePitchCache();
  }
  void setSelectHandler(SelectHandler *h) { selectHandler = h; }
  void setPitchEditor(PitchEditor *e) { pitchEditor = e; }
  // Inactive regions in Track mode: draw the curves in grey.
  void setGreyscale(bool shouldUseGreyscale) { greyscale = shouldUseGreyscale; }

  void draw(juce::Graphics &g, const Params &params);

  // D-304: la curva compuesta es una sola polilinea mientras las notas sean
  // contiguas y de la misma region. Se corta en un hueco, al cambiar de region
  // o cuando la nota anterior no se dibujo (culling). Regla pura y publica para
  // poder medirla sin dibujar.
  // 0.4.3 (V2): the connector and the pencil join exact contact and ±1, so the
  // renderer must not cut a 1-frame contact either (tolerance 1.5 > 1).
  static bool shouldBreakPolyline(bool hasPreviousNote,
                                  float previousVisualEndFrame,
                                  float visualStartFrame,
                                  int previousRegion,
                                  int currentRegion,
                                  float toleranceFrames = 1.5f);

  // D-450/D-453 (0.4.5/0.4.8): the main curve only exists where the source is
  // voiced AND the frame has real audio energy. A silent or sibilant frame
  // breaks the path, like the bypass curve. Empty masks mean "available" for
  // compatibility with non-ARA projects.
  //
  // 0.4.16 (D-463): a frame the user painted with the pencil is an explicit
  // edit. If it has audio energy, the curve is drawn even when the detector
  // left it unvoiced; otherwise a stroke across an onset would still be cut
  // in two on screen while its target is connected in the model.
  //
  // 0.4.17 (D-464): a consonant/sibilant has no sung pitch even when a
  // false-positive voice mask says otherwise. The main curve ends at the last
  // vowel instead of drawing the base through it; the pencil coverage does not
  // override that.
  //
  // 0.4.18 (D-465): in a note edited with the pencil, an audible frame the
  // gesture did not cover (a short tail, an onset below the coverage
  // threshold) does not draw the underlying base.
  //
  // 0.5.0 patch (D-469): that rule is limited to frames the pencil could NOT
  // paint. A partial stroke must keep the rest of the note: an uncovered frame
  // that is a genuine vowel (the same acoustic rule the gesture uses) draws
  // the underlying curve. A dies-out tail, a consonant or a silence stays
  // hidden, so the D-465 base jump does not come back.
  static bool isFrameVisible(bool voiced, bool audible, float midi,
                             bool pencilCovered = false,
                             bool noisy = false,
                             bool pencilEdited = false,
                             bool pencilBaseCoverable = false)
  {
    if (pencilEdited && !pencilCovered && !pencilBaseCoverable)
      return false;
    return (voiced || pencilCovered) && audible && !noisy && midi > 0.0f;
  }

  void beginMacroPreview(const std::vector<Note*>& notes);
  void endMacroPreview() { macroPreview.clear(); macroNotes.clear(); }

  // Public to allow external invalidation (State handlers, undo operations).
  void invalidateBasePitchCache();

private:
  void updateBasePitchCacheIfNeeded();

  CoordinateMapper *coordMapper = nullptr;
  Project *project = nullptr;
  SelectHandler *selectHandler = nullptr;
  PitchEditor *pitchEditor = nullptr;

  struct MacroPreview
  {
    float midi;
    float drift;
    std::vector<float> driftResponse;
    float displayMidi;
    float displayDrift;
  };
  std::unordered_map<const Note*, MacroPreview> macroPreview;
  std::vector<const Note*> macroNotes;
  double lastMacroPreviewUpdate = 0.0;
  float macroOffset(const Note& note, int frame, bool includeDrift) const;
  std::vector<float> cachedBasePitch;
  size_t cachedNoteCount = 0;
  int cachedTotalFrames = 0;
  bool cacheInvalidated = true;
  bool greyscale = false;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PitchCurveRenderer)
};
