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

  // 0.4.1 (V3): the 0.75 st outlier filter must not cut a line the user drew.
  static bool shouldBreakForJump(float previousMidi, float finalMidi,
                                 bool previousCoveredByPencil,
                                 bool currentCoveredByPencil)
  {
    if (previousCoveredByPencil || currentCoveredByPencil)
      return false;
    return previousMidi > 0.0f &&
           std::abs(finalMidi - previousMidi) > 0.75f;
  }

  // D-461 (0.4.14): la continuidad de la curva principal depende del ORIGEN,
  // nunca del objetivo editado. 0.4.13 decidia con `audioData.f0`, que se
  // recompone al mover Modulacion; con la modulacion al 100 % el salto entre
  // dos tramas superaba 75 c y la linea se abria, y al cerrarla a 28 % volvia
  // a unirse. Mover la modulacion tiene que mover la curva en vertical sin
  // abrir ni cerrar huecos.
  //
  // Se corta solo si el DETECTOR salta entre dos tramas de origen CONSECUTIVAS
  // (un valor erroneo que, dibujado, seria un trazo vertical). Si las tramas se
  // saltan (nota muy estirada) o no hay observacion, no se corta: no se puede
  // juzgar.
  static bool shouldBreakForSourceJump(float previousSourceMidi,
                                       int previousSourceFrame,
                                       float sourceMidi, int sourceFrame,
                                       bool previousCoveredByPencil,
                                       bool currentCoveredByPencil)
  {
    if (previousSourceFrame < 0 || sourceFrame <= previousSourceFrame)
      return false;
    if (sourceFrame != previousSourceFrame + 1)
      return false;
    if (sourceMidi <= 0.0f || previousSourceMidi <= 0.0f)
      return false;
    return shouldBreakForJump(previousSourceMidi, sourceMidi,
                              previousCoveredByPencil,
                              currentCoveredByPencil);
  }

  // D-450/D-453 (0.4.5/0.4.8): the main curve only exists where the source is
  // voiced AND the frame has real audio energy. A silent or sibilant frame
  // breaks the path, like the bypass curve. Empty masks mean "available" for
  // compatibility with non-ARA projects.
  static bool isFrameVisible(bool voiced, bool audible, float midi)
  {
    return voiced && audible && midi > 0.0f;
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
