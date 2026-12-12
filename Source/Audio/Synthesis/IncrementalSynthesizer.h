#pragma once

#include "../../JuceHeader.h"
#include "../../Models/Project.h"
#include "../../Models/RenderPlan.h"
#include "../../Models/SynthesisEngineType.h"
#include "../Render/BlockRenderCache.h"
#include "../Vocoder.h"
#include "PsolaSynthesizer.h"
#include "PitchcoreSynthesizer.h"
#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

/**
 * Voiced-Only Blend synthesizer.
 * Resynthesizes dirty regions using the selected engine, then blends:
 *   voiced frames  → synthesized audio
 *   unvoiced frames → original audio (preserves breathing)
 *
 * Two engines produce that synthesized audio. Vocoder regenerates the region
 * from its mel spectrogram; PsolaSynthesizer transforms the original waveform
 * instead. Everything after the render - blending, splicing, the audio move
 * patches - is identical for both.
 */
class IncrementalSynthesizer {
public:
  // D-291: pases que tuvieron que commitear el tramo de cada nota sucia porque
  // el commit por bloque salia vacio (override obsoleto). Instrumento de
  // medida: si sube, el recorrido D-197 esta pidiendo un rango que ya no cubre
  // ninguna nota.
  static int getFallbackCommitCount();
  static void resetFallbackCommitCount();
  using ProgressCallback = std::function<void(const juce::String &message)>;
  using CompleteCallback = std::function<void(bool success)>;

  IncrementalSynthesizer();
  ~IncrementalSynthesizer();

  void setVocoder(Vocoder *v) { vocoder = v; }
  void setProject(Project *p) { project = p; }
  void setSynthesisEngine(SynthesisEngineType type) { synthesisEngine = type; }
  SynthesisEngineType getSynthesisEngine() const { return synthesisEngine; }

  // D-197/D-292: un pase renderiza UN bloque del plan inmutable de la cadena.
  // El rango y las notas (con su dirtyRevision) vienen del plan, no del
  // Project; el cierre limpia solo esas notas por revisión.
  void setRenderPlanBlock(const renderPlan::Block &block)
  {
    planBlock = block;
    hasPlanBlock = true;
  }
  void clearRenderPlanBlock() { hasPlanBlock = false; }

  // Obsoleto (D-292): red del recorrido anterior, se conserva para el test de
  // D-291 y para llamadores sueltos. El camino de producción no lo usa: la
  // cadena de EditorController pasa siempre un bloque del plan.
  void setRenderRangeOverride(int startFrame, int endFrame)
  {
    renderRangeOverrideStart = startFrame;
    renderRangeOverrideEnd = endFrame;
    hasRenderRangeOverride = true;
  }
  void clearRenderRangeOverride() { hasRenderRangeOverride = false; }
  bool hasRenderRangeOverrideValue() const { return hasRenderRangeOverride; }

  void synthesizeRegion(ProgressCallback onProgress,
                        CompleteCallback onComplete);

  void cancel();
  bool isSynthesizing() const { return isBusy.load(); }

  // D-509: estadisticas de la cache de bloques (solo lectura, para pruebas y
  // diagnostico; no cambia el render).
  blockCache::Stats getBlockCacheStats() const { return blockCache.stats(); }

private:
  /// Compute synthesis range: find voiced segments overlapping dirty range,
  /// expand to include complete segments + padding frames.
  std::pair<int, int> computeSynthesisRange(int dirtyStart, int dirtyEnd);

  /// Generate per-sample blend mask from voicedMask.
  /// 1.0 = use synthesized, 0.0 = use original, smooth ramps at transitions.
  std::vector<float> generateBlendMask(int startFrame, int endFrame,
                                       int hopSize);

  /// Per-output-frame map into the original audio: which source frame each
  /// rendered frame reads from. Identity unless a note has been retimed.
  /// Mirrors what applyNoteTimingToMel() does for the vocoder path.
  std::vector<double> buildSourceFrameMap(int startFrame, int endFrame) const;

  /// Per-output-frame target-over-source frequency ratio for the phase
  /// vocoder, given the already-retimed target F0 for the range.
  std::vector<float> buildPitchRatioCurve(int startFrame, int endFrame,
                                          const std::vector<double> &sourceFrameMap,
                                          const std::vector<float> &targetF0) const;

  Vocoder *vocoder = nullptr;
  Project *project = nullptr;
  SynthesisEngineType synthesisEngine = SynthesisEngineType::Vocoder;
  PsolaSynthesizer psola;
  PitchcoreSynthesizer pitchcore;

  std::shared_ptr<std::atomic<bool>> cancelFlag;
  std::atomic<uint64_t> jobId{0};
  std::atomic<bool> isBusy{false};

  std::thread applyThread;

  bool hasRenderRangeOverride = false;
  int renderRangeOverrideStart = 0;
  int renderRangeOverrideEnd = 0;

  // D-292: bloque del plan inmutable de la cadena en curso.
  bool hasPlanBlock = false;
  renderPlan::Block planBlock;

  // D-509: cache en memoria por bloque del motor Vocoder. Vive entre renders de
  // esta instancia; se vacia al cambiar modelo, dispositivo, sample rate o
  // fuente. La identidad se refresca en el hilo del mensaje al empezar el pase.
  void prepareBlockCache(std::uint64_t sourceHash);
  std::uint64_t computeBlockParamsHash(int blockStartFrame,
                                       int blockEndFrame) const;
  blockCache::Key makeBlockCacheKey(int blockStartFrame, int blockEndFrame,
                                    int commitStartFrame, int commitEndFrame,
                                    int sampleOffset, int numSamples,
                                    std::uint64_t sourceHash,
                                    std::uint64_t melHash,
                                    std::uint64_t f0Hash) const;

  blockCache::BlockRenderCache blockCache;
  std::uint64_t cacheModelId = 0;
  std::uint64_t cacheSourceHash = 0;
  juce::String cacheDevice;
  int cacheDeviceId = 0;
  int cacheSampleRate = 0;
  int cacheHopSize = 0;
  bool cacheIdentityValid = false;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(IncrementalSynthesizer)
};
