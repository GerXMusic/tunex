#include "IncrementalSynthesizer.h"
#include "../../Models/EngineBlocks.h"
#include "../Render/BlockRenderChain.h"
#include "../DSP/MelSpectrogram.h"
#include "FormantShifter.h"
#include "OriginalWaveformRestore.h"
#include "RubberBandTimeStretch.h"
#include "../../Utils/Core/NoteGainCurve.h"
#include "../../Utils/Core/NoteFadeEnvelope.h"
#include "../../Domain/PitchCurveProcessor.h"
#include "../../Utils/Core/AppLogger.h"
#include "../../Utils/Core/Constants.h"
#include "../../Utils/Core/Localization.h"
#include "../../Domain/TimingRegionUtils.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace {
// D-291: instrumento de medida (ver IncrementalSynthesizer::getFallbackCommitCount).
std::atomic<int> gFallbackCommits{0};
constexpr int kAdjacentFrameTolerance = 1;
constexpr int kTimingClearFadeSamples = 128;

/**
 * D-299 + D-302: apaga de verdad los tramos de las notas eliminadas.
 *
 * Se llama al final del pase, despues del commit, del reset neutral y del
 * exact restore. Es deliberadamente el ultimo paso: cualquiera de esos caminos
 * puede copiar el original sobre el tramo de una lapida, y el silencio de una
 * nota eliminada tiene que ganar siempre. Se aplica a todos los canales y con
 * un fade corto en los bordes para no cortar en seco.
 *
 * D-302: los dos bordes los decide la energia sobre el waveform original en
 * coordenadas de destino.
 *   - Izquierdo: el ataque de la nota eliminada (la consonante) vive fuera de
 *     su [start, end), casi siempre dentro del tramo de la nota anterior,
 *     porque la expansion por VAD no lo alcanzo.
 *   - Derecho: el ataque de la nota SIGUIENTE puede empezar antes de su start,
 *     es decir, dentro del ultimo tramo de la eliminada.
 * Se trabaja con un perfil de nivel de 5 ms / 1 ms (criterio de D-129) pasado
 * por una mediana temporal de ~25 ms: un parpadeo de pocos ms por encima del
 * umbral no mueve el borde, y el suelo de estas tomas (a -45 dBFS) se mide de
 * verdad. Todo se calcula en muestras.
 */

/// D-302: "esto ya no es la nota" es 15 dB por debajo de su nivel de cuerpo.
/// En las tomas medidas el suelo de ruido esta 20-25 dB por debajo del cuerpo,
/// asi que un umbral absoluto (-55 dBFS de D-129) nunca lo detecta.
constexpr float kAttackBodyDropDb = 15.0f;

/// D-302: mediana temporal del perfil. Mata parpadeos de hasta ~12 ms (el
/// perfil de 5 ms oscila +/-2 dB sobre el umbral) sin borrar una consonante,
/// que en estas tomas dura 50-150 ms.
constexpr double kBoundaryMedianMs = 25.0;

/// D-302: cuanto puede adelantarse el ataque de la nota siguiente a su start.
/// Es la cabeza maxima de la expansion por VAD (14 frames) mas un margen.
constexpr int kNextAttackLookFrames = 16;

/**
 * Perfil de nivel en dBFS con la ventana y el hop de D-129 (5 ms / 1 ms),
 * muestreado sobre @p source entre dos muestras absolutas. Devuelve un valor
 * por frame de hop; el hop usado sale por @p hopOut.
 */
std::vector<float> levelProfileDbfs(const juce::AudioBuffer<float> &source,
                                    int sampleRate, int fromSample,
                                    int toSample, int &hopOut) {
  std::vector<float> levels;
  hopOut = 1;
  if (source.getNumChannels() <= 0 || sampleRate <= 0 ||
      source.getNumSamples() <= 0)
    return levels;
  const int totalSamples = source.getNumSamples();
  fromSample = std::clamp(fromSample, 0, totalSamples);
  toSample = std::clamp(toSample, fromSample, totalSamples);
  const int window =
      std::max(1, static_cast<int>(std::lround(
                      sampleRate * engineBlocks::kSilenceWindowMs / 1000.0)));
  const int hop =
      std::max(1, static_cast<int>(std::lround(
                      sampleRate * engineBlocks::kSilenceHopMs / 1000.0)));
  hopOut = hop;
  if (toSample - fromSample < window)
    return levels;

  const float *data = source.getReadPointer(0);
  const double floorLinear =
      std::pow(10.0, engineBlocks::kSilenceFloorDbfs / 20.0);
  for (int start = fromSample; start + window <= toSample; start += hop) {
    double energy = 0.0;
    for (int i = 0; i < window; ++i)
      energy += static_cast<double>(data[start + i]) *
                static_cast<double>(data[start + i]);
    const double rms = std::sqrt(energy / window);
    levels.push_back(
        static_cast<float>(20.0 * std::log10(std::max(rms, floorLinear))));
  }
  return levels;
}

/// Mediana movil de @p kernel muestras; en los extremos usa la ventana que
/// existe (no rellena).
std::vector<float> medianFiltered(const std::vector<float> &profile,
                                  int kernel) {
  if (kernel <= 1 || profile.empty())
    return profile;
  std::vector<float> out(profile.size());
  const int half = kernel / 2;
  std::vector<float> window;
  for (int i = 0; i < static_cast<int>(profile.size()); ++i) {
    const int first = std::max(0, i - half);
    const int last =
        std::min(static_cast<int>(profile.size()) - 1, i + half);
    window.assign(profile.begin() + first, profile.begin() + last + 1);
    auto middle = window.begin() + static_cast<std::ptrdiff_t>(window.size() / 2);
    std::nth_element(window.begin(), middle, window.end());
    out[static_cast<size_t>(i)] = *middle;
  }
  return out;
}

/**
 * D-302: nivel de cuerpo de una nota en dBFS: la mediana de las ventanas de
 * 5 ms sobre su tramo. La mediana ignora la cola y el ataque, que en estas
 * tomas ocupan media nota.
 */
float bodyLevelDbfs(const juce::AudioBuffer<float> &source, int sampleRate,
                    int fromSample, int toSample) {
  int hop = 1;
  auto levels = levelProfileDbfs(source, sampleRate, fromSample, toSample, hop);
  if (levels.empty())
    return engineBlocks::kSilenceFloorDbfs;
  auto middle = levels.begin() + static_cast<std::ptrdiff_t>(levels.size() / 2);
  std::nth_element(levels.begin(), middle, levels.end());
  return *middle;
}

/// D-302: borde IZQUIERDO. Devuelve la muestra (absoluta, en el buffer de
/// medida) donde empieza el silencio. @p fallbackSample si no hay evidencia.
int attackLeftBoundary(const juce::AudioBuffer<float> &source, int sampleRate,
                       int searchFrom, int noteStart, float thresholdDb,
                       int fadeSamples, int guardSamples, int floorSample,
                       int fallbackSample) {
  int hop = 1;
  auto profile = levelProfileDbfs(source, sampleRate, searchFrom, noteStart, hop);
  if (profile.empty())
    return fallbackSample;
  const int kernel = std::max(
      1, static_cast<int>(std::lround(kBoundaryMedianMs /
                                      engineBlocks::kSilenceHopMs)));
  profile = medianFiltered(profile, kernel);
  const int minQuietFrames = std::max(
      1, static_cast<int>(std::ceil(engineBlocks::kSilenceMinMs /
                                    engineBlocks::kSilenceHopMs)));

  int lastLoud = -1;
  for (int i = 0; i < static_cast<int>(profile.size()); ++i)
    if (profile[i] >= thresholdDb)
      lastLoud = i;
  if (lastLoud < 0)
    return fallbackSample; // todo el rango esta por debajo: no se extiende

  const int quietAfter = static_cast<int>(profile.size()) - 1 - lastLoud;
  int boundary = 0;
  if (quietAfter >= minQuietFrames) {
    // La nota de referencia ya dejo de sonar antes del onset: se apaga desde
    // la caida y el fade cae sobre el suelo.
    boundary = searchFrom + (lastLoud + 1) * hop;
  } else {
    // La region sonora llega al onset: es el ataque de la nota eliminada. Se
    // apaga desde su inicio, con el fade sobre el silencio anterior.
    int loudStart = lastLoud;
    while (loudStart > 0 && profile[static_cast<size_t>(loudStart - 1)] >= thresholdDb)
      --loudStart;
    if (loudStart == 0)
      return fallbackSample; // legato continuo: no hay caida medible
    boundary = searchFrom + loudStart * hop - fadeSamples - guardSamples;
  }
  return std::clamp(boundary, floorSample, noteStart);
}

/// D-302: borde DERECHO. Si el ataque de la nota siguiente empieza dentro del
/// ultimo tramo de la eliminada (una region sonora que llega al final del
/// tramo y esta precedida de silencio), el silencio termina donde empieza ese
/// ataque. Si no hay evidencia, el tramo acaba en @p noteEnd.
int nextAttackRightBoundary(const juce::AudioBuffer<float> &source,
                            int sampleRate, int noteStart, int noteEnd,
                            float bodyDb, int hopSize) {
  const int lookFrom =
      std::max(noteStart, noteEnd - kNextAttackLookFrames * hopSize);
  int hop = 1;
  auto profile = levelProfileDbfs(source, sampleRate, lookFrom, noteEnd, hop);
  if (profile.empty())
    return noteEnd;
  const int kernel = std::max(
      1, static_cast<int>(std::lround(kBoundaryMedianMs /
                                      engineBlocks::kSilenceHopMs)));
  profile = medianFiltered(profile, kernel);
  const int minQuietFrames = std::max(
      1, static_cast<int>(std::ceil(engineBlocks::kSilenceMinMs /
                                    engineBlocks::kSilenceHopMs)));
  const float thresholdDb =
      std::max(engineBlocks::kSilenceThresholdDbfs, bodyDb - kAttackBodyDropDb);

  int lastLoud = -1;
  for (int i = 0; i < static_cast<int>(profile.size()); ++i)
    if (profile[i] >= thresholdDb)
      lastLoud = i;
  if (lastLoud < 0)
    return noteEnd; // el tramo ya acaba en silencio

  const int quietAfter = static_cast<int>(profile.size()) - 1 - lastLoud;
  if (quietAfter >= minQuietFrames)
    return noteEnd; // la nota murio antes del final: nada que conservar

  int loudStart = lastLoud;
  while (loudStart > 0 && profile[static_cast<size_t>(loudStart - 1)] >= thresholdDb)
    --loudStart;
  if (loudStart < minQuietFrames)
    return noteEnd; // no hay silencio antes: es la cola de la eliminada
  return lookFrom + loudStart * hop;
}

void silenceDeletedNoteSpans(juce::AudioBuffer<float> &waveform,
                             const juce::AudioBuffer<float> &silenceSource,
                             const Project &project, int startSample,
                             int samplesToWrite, int hopSize, int sampleRate) {
  const auto &notes = project.getNotes();
  // D-302: todo el calculo va en MUESTRAS. El HOP son 11,6 ms a 44,1 kHz y el
  // fade 5,8 ms; redondear a frame deja la consonante a medias.
  const int fadeSamples = std::max(1, hopSize / 2);
  const int guardSamples = std::max(1, fadeSamples / 2);

  std::vector<std::pair<int, int>> spans; // relativos al bloque, en muestras
  for (size_t index = 0; index < notes.size(); ++index) {
    const Note &note = notes[index];
    if (!note.isDeleted())
      continue;
    // 0.3.0 V6: a gap has its own exact-span law (applySeparationGapShaping),
    // not the deleted-note energy search below.
    if (note.isGap())
      continue;

    const int noteStart = note.getStartFrame() * hopSize;
    const int noteEnd = note.getEndFrame() * hopSize;

    // Nota anterior: la que termina mas tarde sin pasarse del inicio.
    const Note *previous = nullptr;
    for (size_t other = 0; other < notes.size(); ++other) {
      if (other == index)
        continue;
      const Note &candidate = notes[other];
      if (candidate.getEndFrame() > note.getStartFrame())
        continue;
      if (previous == nullptr ||
          candidate.getEndFrame() > previous->getEndFrame())
        previous = &candidate;
    }
    const int prevEnd = previous ? previous->getEndFrame() * hopSize : 0;

    // Con notas contiguas (prevEnd == noteStart: lo normal, porque la
    // expansion por VAD las pega) el ataque de la nota eliminada cae dentro de
    // la nota anterior y la busqueda entra en su tramo. Sin nota anterior el
    // suelo es 0, que deja la primera nota del proyecto en left = 0.
    const int searchFrom =
        prevEnd < noteStart
            ? prevEnd
            : (previous ? previous->getStartFrame() * hopSize : 0);
    const Note &reference = previous ? *previous : note;

    // D-302: con retime el ataque vive en coordenadas de FUENTE y el hueco
    // audible en coordenadas de DESTINO. Mezclarlas mide otro audio, asi que
    // no se extiende: queda [start, end) como en 0.1.6.
    const bool retimed =
        note.getSrcStartFrame() != note.getStartFrame() ||
        note.getSrcEndFrame() != note.getEndFrame() ||
        (previous &&
         (previous->getSrcStartFrame() != previous->getStartFrame() ||
          previous->getSrcEndFrame() != previous->getEndFrame()));

    int left = noteStart;
    int right = noteEnd;
    if (!retimed) {
      // Sin evidencia se apaga el hueco entero hasta la nota anterior (D-299);
      // es lo que fija el caso C. Con retime, no: queda [start, end).
      left = std::min(prevEnd, noteStart);
      const float bodyDb =
          bodyLevelDbfs(silenceSource, sampleRate,
                        reference.getStartFrame() * hopSize,
                        reference.getEndFrame() * hopSize);
      const float thresholdDb = std::max(engineBlocks::kSilenceThresholdDbfs,
                                         bodyDb - kAttackBodyDropDb);
      left = attackLeftBoundary(silenceSource, sampleRate, searchFrom, noteStart,
                                thresholdDb, fadeSamples, guardSamples,
                                searchFrom, left);
      const float deletedBodyDb =
          bodyLevelDbfs(silenceSource, sampleRate, noteStart, noteEnd);
      right = nextAttackRightBoundary(silenceSource, sampleRate, noteStart,
                                      noteEnd, deletedBodyDb, hopSize);
    }

    const int first = std::max(0, left - startSample);
    const int last = std::min(samplesToWrite, right - startSample);
    if (last > first)
      spans.emplace_back(first, last);
  }
  if (spans.empty())
    return;

  std::sort(spans.begin(), spans.end());
  std::vector<std::pair<int, int>> merged;
  for (const auto &span : spans) {
    if (!merged.empty() && span.first <= merged.back().second)
      merged.back().second = std::max(merged.back().second, span.second);
    else
      merged.push_back(span);
  }

  const int totalSamples = waveform.getNumSamples();
  if (totalSamples <= 0)
    return;
  const int fadeLimit = fadeSamples;
  for (const auto &span : merged) {
    const int absFirst = std::clamp(startSample + span.first, 0, totalSamples);
    const int absLast = std::clamp(startSample + span.second, 0, totalSamples);
    const int count = absLast - absFirst;
    if (count <= 0)
      continue;
    const int fade = std::min(fadeLimit, std::max(1, count / 4));

    for (int channel = 0; channel < waveform.getNumChannels(); ++channel) {
      float *destination = waveform.getWritePointer(channel, absFirst);
      for (int i = 0; i < count; ++i) {
        float gain = 0.0f;
        if (i < fade) {
          const float t = static_cast<float>(i) / static_cast<float>(fade);
          gain = 1.0f - (t * t * (3.0f - 2.0f * t));
        } else if (i >= count - fade) {
          const float t = static_cast<float>(count - 1 - i) /
                          static_cast<float>(fade);
          gain = 1.0f - (t * t * (3.0f - 2.0f * t));
        }
        destination[i] *= gain;
      }
    }
  }
}

/**
 * 0.3.0 V6: Separacion con espacio.
 *
 * The middle segment is a `gap` tombstone. It is excluded from playback with
 * its EXACT duration - [gapStart, gapEnd) is written as zeros, nothing is
 * moved - and the two retained halves get a 2 ms linear fade on the edges that
 * touch the hole (fade-out before it, fade-in after it). Each fade is clipped
 * to the audio actually available in its half, so a very short half or a
 * neighbour that is itself a gap never writes outside its own samples.
 *
 * Called after silenceDeletedNoteSpans so this exact-span law wins over the
 * deleted-note energy search (gaps are skipped there).
 */
void applySeparationGapShaping(juce::AudioBuffer<float> &waveform,
                               const Project &project, int startSample,
                               int samplesToWrite, int hopSize,
                               int sampleRate) {
  const auto &notes = project.getNotes();
  if (notes.empty() || sampleRate <= 0 || hopSize <= 0)
    return;

  const int passEnd = startSample + samplesToWrite;
  const int totalSamples = waveform.getNumSamples();
  const int fadeSamples =
      std::max(1, static_cast<int>(std::lround(0.002 * sampleRate)));

  for (size_t index = 0; index < notes.size(); ++index) {
    const Note &gap = notes[index];
    if (!gap.isGap())
      continue;

    const int gapStart = gap.getStartFrame() * hopSize;
    const int gapEnd = gap.getEndFrame() * hopSize;
    if (gapEnd <= gapStart)
      continue;

    // Audio available on each side: the duration of the half that touches the
    // hole. Rests (including another gap) do not provide audio to fade.
    const Note *left = nullptr;
    const Note *right = nullptr;
    for (size_t other = 0; other < notes.size(); ++other) {
      if (other == index)
        continue;
      const Note &candidate = notes[other];
      if (candidate.isRest())
        continue;
      if (candidate.getEndFrame() <= gap.getStartFrame() &&
          (left == nullptr ||
           candidate.getEndFrame() > left->getEndFrame()))
        left = &candidate;
      if (candidate.getStartFrame() >= gap.getEndFrame() &&
          (right == nullptr ||
           candidate.getStartFrame() < right->getStartFrame()))
        right = &candidate;
    }
    const int leftAvailable =
        left != nullptr
            ? std::max(0, (left->getEndFrame() - left->getStartFrame()) * hopSize)
            : 0;
    const int rightAvailable =
        right != nullptr ? std::max(0, (right->getEndFrame() -
                                        right->getStartFrame()) *
                                           hopSize)
                         : 0;
    const int fadeOut = std::min(fadeSamples, leftAvailable);
    const int fadeIn = std::min(fadeSamples, rightAvailable);

    // Exact hole: silence, no extension, no attack search.
    const int silenceFirst = std::max(gapStart, startSample);
    const int silenceLast = std::min(gapEnd, passEnd);
    if (silenceLast > silenceFirst) {
      for (int channel = 0; channel < waveform.getNumChannels(); ++channel) {
        auto *destination = waveform.getWritePointer(channel);
        std::fill(destination + silenceFirst, destination + silenceLast, 0.0f);
      }
    }

    if (fadeOut > 0) {
      const int regionStart = gapStart - fadeOut;
      const int first = std::max(regionStart, startSample);
      const int last = std::min(gapStart, passEnd);
      const float denominator = static_cast<float>(std::max(1, fadeOut - 1));
      for (int channel = 0; channel < waveform.getNumChannels(); ++channel) {
        auto *destination = waveform.getWritePointer(channel);
        for (int sample = first; sample < last; ++sample) {
          const int offset = sample - regionStart;
          const float gain =
              static_cast<float>(fadeOut - 1 - offset) / denominator;
          destination[sample] *= std::clamp(gain, 0.0f, 1.0f);
        }
      }
    }

    if (fadeIn > 0) {
      const int regionEnd = gapEnd + fadeIn;
      const int first = std::max(gapEnd, startSample);
      const int last = std::min(regionEnd, passEnd);
      const float denominator = static_cast<float>(std::max(1, fadeIn - 1));
      for (int channel = 0; channel < waveform.getNumChannels(); ++channel) {
        auto *destination = waveform.getWritePointer(channel);
        for (int sample = first; sample < last; ++sample) {
          const int offset = sample - gapEnd;
          const float gain = static_cast<float>(offset) / denominator;
          destination[sample] *= std::clamp(gain, 0.0f, 1.0f);
        }
      }
    }
  }
}

struct EditedClusterSelection {
  std::vector<uint8_t> members;
  int startFrame = -1;
  int endFrame = -1;
};

struct PreservedTimingSpan {
  int sourceStart = 0;
  int sourceEnd = 0;
  int destinationStart = 0;
  int destinationEnd = 0;
  bool leading = false;
};

struct AudioMovePatch {
  int destinationStartSample = 0;
  std::vector<float> samples;
  int clearStartSample = -1;
  int clearEndSample = -1;
  bool releaseBeforeClear = false;
  bool attackAfterClear = false;
};

struct CommitFrameRange {
  int start = 0;
  int end = 0;
};

bool hasTimingEdit(const Note &note) {
  return note.getStartFrame() != note.getSrcStartFrame() ||
         note.getEndFrame() != note.getSrcEndFrame();
}

// A timing edit needs a broad waveform commit only while its output position
// differs from the position already represented in the composite waveform.
// A note can remain timing-edited after that render, so comparing against the
// immutable source bounds here would incorrectly broaden later pitch commits.
// (Kept for the audio-move patches: they need the same "has this move already
// been rendered?" question.)
bool hasPendingTimingPositionChange(const Note &note) {
  // Which position this note's audio currently occupies in the composite.
  //
  // The rendered frames only mean anything once something has actually been
  // rendered: they are stamped at construction and are not maintained by
  // setStartFrame, so on a note that has never been rendered they are a
  // stale snapshot of wherever the note was first created. Measured on a
  // freshly detected take: cur=[12,41) src=[12,41) rendered=[14,41) - two
  // frames of drift, no timing edit anywhere, yet the naive comparison
  // reported a pending move. That false positive sets needsF0RangeCommit,
  // which replaces the commit range for one note with the entire F0 dirty
  // range: a single pitch edit rewriting 1.74 s of a 2.4 s region.
  //
  // Before the first render the note's audio is still sitting at its source
  // position, so that is what a move has to be measured against. This keeps
  // the case the expansion exists for - a note retimed but not yet rendered
  // still reports the move, and both its old and new positions get
  // committed - while a pitch-only edit correctly reports none.
  const bool rendered = note.hasRenderedEdit();
  const int occupiedStart =
      rendered ? note.getRenderedStartFrame() : note.getSrcStartFrame();
  const int occupiedEnd =
      rendered ? note.getRenderedEndFrame() : note.getSrcEndFrame();

  return note.getStartFrame() != occupiedStart ||
         note.getEndFrame() != occupiedEnd;
}

std::vector<PreservedTimingSpan>
getPreservedTimingSpans(const Project &project, const Note &note) {
  std::vector<PreservedTimingSpan> spans;
  if (note.isRest())
    return spans;

  const auto region = timingRegions::getSourceRegion(project, note);
  if (note.getStartFrame() != note.getSrcStartFrame() &&
      timingRegions::isFirstNote(project, note)) {
    const int offset = note.getStartFrame() - note.getSrcStartFrame();
    if (region.start < note.getSrcStartFrame())
      spans.push_back({region.start, note.getSrcStartFrame(),
                       region.start + offset, note.getStartFrame(), true});
  }
  if (note.getEndFrame() != note.getSrcEndFrame() &&
      timingRegions::isLastNote(project, note)) {
    const int offset = note.getEndFrame() - note.getSrcEndFrame();
    if (note.getSrcEndFrame() < region.end)
      spans.push_back({note.getSrcEndFrame(), region.end, note.getEndFrame(),
                       region.end + offset, false});
  }
  return spans;
}

std::vector<float> interpolateMelFrame(
    const std::vector<std::vector<float>> &mel, double sourceFrame) {
  if (mel.empty())
    return {};

  sourceFrame = std::clamp(sourceFrame, 0.0,
                           static_cast<double>(mel.size() - 1));
  const int left = static_cast<int>(std::floor(sourceFrame));
  const int right = std::min(left + 1, static_cast<int>(mel.size()) - 1);
  const float amount = static_cast<float>(sourceFrame - left);
  const size_t bins = std::min(mel[static_cast<size_t>(left)].size(),
                               mel[static_cast<size_t>(right)].size());
  std::vector<float> frame(bins, 0.0f);
  for (size_t bin = 0; bin < bins; ++bin)
    frame[bin] = mel[static_cast<size_t>(left)][bin] * (1.0f - amount) +
                 mel[static_cast<size_t>(right)][bin] * amount;
  return frame;
}

void retimeMelInterval(const std::vector<std::vector<float>> &sourceMel,
                       int sourceStart, int sourceEnd, int destinationStart,
                       int destinationEnd, int rangeStart, int rangeEnd,
                       std::vector<std::vector<float>> &melRange) {
  const int sourceLength = sourceEnd - sourceStart;
  const int destinationLength = destinationEnd - destinationStart;
  if (sourceLength <= 0 || destinationLength <= 0)
    return;

  const int overlapStart = std::max(rangeStart, destinationStart);
  const int overlapEnd = std::min(rangeEnd, destinationEnd);
  for (int frame = overlapStart; frame < overlapEnd; ++frame) {
    const double normalized =
        (static_cast<double>(frame - destinationStart) + 0.5) /
        static_cast<double>(destinationLength);
    const double sourceFrame = static_cast<double>(sourceStart) +
                               normalized * sourceLength - 0.5;
    melRange[static_cast<size_t>(frame - rangeStart)] =
        interpolateMelFrame(sourceMel, sourceFrame);
  }

  // D-244: los frames que la nota deja libres al mover una frontera hacia
  // dentro reproducen el material que hay JUSTO FUERA de la nota, no una copia
  // de su propio ataque o cola. Sin esto, cuantizar un inicio hacia delante
  // deja el ataque original sonando en el hueco (y al reves con el fin).
  const int startDelta = destinationStart - sourceStart;
  const int endDelta = sourceEnd - destinationEnd; // > 0: fin movido antes
  if (startDelta > 0) {
    const int from = std::max(rangeStart, sourceStart);
    const int to = std::min(rangeEnd, destinationStart);
    for (int frame = from; frame < to; ++frame) {
      const int sourceFrame = std::max(0, frame - startDelta);
      if (sourceFrame < static_cast<int>(sourceMel.size()))
        melRange[static_cast<size_t>(frame - rangeStart)] =
            sourceMel[static_cast<size_t>(sourceFrame)];
    }
  }
  if (endDelta > 0) {
    const int from = std::max(rangeStart, destinationEnd);
    const int to = std::min(rangeEnd, sourceEnd);
    for (int frame = from; frame < to; ++frame) {
      const int sourceFrame = frame + endDelta;
      if (sourceFrame < static_cast<int>(sourceMel.size()))
        melRange[static_cast<size_t>(frame - rangeStart)] =
            sourceMel[static_cast<size_t>(sourceFrame)];
    }
  }
}

void moveMelInterval(const std::vector<std::vector<float>> &sourceMel,
                     const PreservedTimingSpan &span, int rangeStart,
                     int rangeEnd,
                     std::vector<std::vector<float>> &melRange) {
  const int overlapStart = std::max(rangeStart, span.destinationStart);
  const int overlapEnd = std::min(rangeEnd, span.destinationEnd);
  for (int frame = overlapStart; frame < overlapEnd; ++frame) {
    const int sourceFrame = span.sourceStart + frame - span.destinationStart;
    if (sourceFrame >= 0 && sourceFrame < static_cast<int>(sourceMel.size()))
      melRange[static_cast<size_t>(frame - rangeStart)] =
          sourceMel[static_cast<size_t>(sourceFrame)];
  }
}

void applyNoteTimingToMel(const Project &project, int rangeStart,
                          int rangeEnd,
                          std::vector<std::vector<float>> &melRange) {
  const auto &sourceMel = project.getAudioData().melSpectrogram;
  for (const auto &note : project.getNotes()) {
    if (note.isRest() || !hasTimingEdit(note))
      continue;

    for (const auto &span : getPreservedTimingSpans(project, note))
      moveMelInterval(sourceMel, span, rangeStart, rangeEnd, melRange);

    retimeMelInterval(sourceMel, note.getSrcStartFrame(),
                      note.getSrcEndFrame(), note.getStartFrame(),
                      note.getEndFrame(), rangeStart, rangeEnd, melRange);
  }
}

void moveSourceFrameInterval(const PreservedTimingSpan &span, int rangeStart,
                             int rangeEnd,
                             std::vector<double> &sourceFrameMap) {
  const int overlapStart = std::max(rangeStart, span.destinationStart);
  const int overlapEnd = std::min(rangeEnd, span.destinationEnd);
  for (int frame = overlapStart; frame < overlapEnd; ++frame)
    sourceFrameMap[static_cast<size_t>(frame - rangeStart)] =
        static_cast<double>(span.sourceStart + frame - span.destinationStart);
}

void retimeSourceFrameInterval(int sourceStart, int sourceEnd,
                               int destinationStart, int destinationEnd,
                               int rangeStart, int rangeEnd,
                               std::vector<double> &sourceFrameMap) {
  const int sourceLength = sourceEnd - sourceStart;
  const int destinationLength = destinationEnd - destinationStart;
  if (sourceLength <= 0 || destinationLength <= 0)
    return;

  const int overlapStart = std::max(rangeStart, destinationStart);
  const int overlapEnd = std::min(rangeEnd, destinationEnd);
  for (int frame = overlapStart; frame < overlapEnd; ++frame) {
    const double normalized =
        (static_cast<double>(frame - destinationStart) + 0.5) /
        static_cast<double>(destinationLength);
    sourceFrameMap[static_cast<size_t>(frame - rangeStart)] =
        static_cast<double>(sourceStart) + normalized * sourceLength - 0.5;
  }

  // D-244: el hueco que la nota deja al mover una frontera hacia dentro lee el
  // material de justo fuera de la nota (identidad desplazada), no el ataque o
  // la cola de la nota. Antes el mapa caia a identidad y repetia ese ataque.
  const int startDelta = destinationStart - sourceStart;
  const int endDelta = sourceEnd - destinationEnd; // > 0: fin movido antes
  if (startDelta > 0) {
    const int from = std::max(rangeStart, sourceStart);
    const int to = std::min(rangeEnd, destinationStart);
    for (int frame = from; frame < to; ++frame)
      sourceFrameMap[static_cast<size_t>(frame - rangeStart)] =
          static_cast<double>(std::max(0, frame - startDelta));
  }
  if (endDelta > 0) {
    const int from = std::max(rangeStart, destinationEnd);
    const int to = std::min(rangeEnd, sourceEnd);
    for (int frame = from; frame < to; ++frame)
      sourceFrameMap[static_cast<size_t>(frame - rangeStart)] =
          static_cast<double>(frame + endDelta);
  }
}

// The phase-vocoder counterpart of applyNoteTimingToMel(): the vocoder path
// retimes the mel it feeds the model, this path retimes where the analysis
// window reads from. Same spans, same order, so both engines place a
// retimed note identically.
void applyNoteTimingToSourceFrames(const Project &project, int rangeStart,
                                   int rangeEnd,
                                   std::vector<double> &sourceFrameMap) {
  for (const auto &note : project.getNotes()) {
    if (note.isRest() || !hasTimingEdit(note))
      continue;

    for (const auto &span : getPreservedTimingSpans(project, note))
      moveSourceFrameInterval(span, rangeStart, rangeEnd, sourceFrameMap);

    retimeSourceFrameInterval(note.getSrcStartFrame(), note.getSrcEndFrame(),
                              note.getStartFrame(), note.getEndFrame(),
                              rangeStart, rangeEnd, sourceFrameMap);
  }
}

float interpolateF0(const std::vector<float> &f0, double frame) {
  if (f0.empty())
    return 0.0f;

  frame = std::clamp(frame, 0.0, static_cast<double>(f0.size() - 1));
  const int left = static_cast<int>(std::floor(frame));
  const int right = std::min(left + 1, static_cast<int>(f0.size()) - 1);
  const float leftValue = f0[static_cast<size_t>(left)];
  const float rightValue = f0[static_cast<size_t>(right)];

  // Never interpolate across an unvoiced gap: averaging a real pitch with a
  // zero would halve it and swing the ratio wildly for one frame.
  if (leftValue <= 0.0f)
    return rightValue;
  if (rightValue <= 0.0f)
    return leftValue;

  const float amount = static_cast<float>(frame - left);
  return leftValue * (1.0f - amount) + rightValue * amount;
}

void applyPreservedTimingToF0(const Project &project, int rangeStart,
                              int rangeEnd,
                              std::vector<float> &adjustedF0Range) {
  const auto &audioData = project.getAudioData();
  const auto &sourceF0 =
      audioData.denseF0.empty() ? audioData.f0 : audioData.denseF0;
  if (sourceF0.empty() || adjustedF0Range.empty())
    return;

  for (const auto &note : project.getNotes()) {
    for (const auto &span : getPreservedTimingSpans(project, note)) {
      const int overlapStart = std::max(rangeStart, span.destinationStart);
      const int overlapEnd = std::min(rangeEnd, span.destinationEnd);
      for (int frame = overlapStart; frame < overlapEnd; ++frame) {
        const int sourceFrame =
            span.sourceStart + frame - span.destinationStart;
        if (sourceFrame >= 0 &&
            sourceFrame < static_cast<int>(sourceF0.size()))
          adjustedF0Range[static_cast<size_t>(frame - rangeStart)] =
              sourceF0[static_cast<size_t>(sourceFrame)];
      }
    }
  }
}

// D-239: the commit spans live in EngineBlocks so the renderer and the tests
// read the same rule: every engine commits its whole block. See
// engineBlocks::commitRangesForNotes.
std::vector<CommitFrameRange> commitRangesForDirtyNotes(
    const Project &project, const std::vector<engineBlocks::Block> &plan,
    bool hasDirtyNoteAnchors, int f0DirtyStart, int f0DirtyEnd,
    int renderStartFrame, int renderEndFrame) {
  const auto ranges = engineBlocks::commitRangesForNotes(
      project.getNotes(), plan, hasDirtyNoteAnchors, f0DirtyStart,
      f0DirtyEnd, renderStartFrame, renderEndFrame);
  std::vector<CommitFrameRange> out;
  out.reserve(ranges.size());
  for (const auto &range : ranges)
    out.push_back({range.startFrame, range.endFrame});
  return out;
}

int findBestSpliceCenter(const float *existing,
                         const std::vector<float> &rendered,
                         int nominalCenter, int searchRadius,
                         int analysisHalfSamples) {
  const int sampleCount = static_cast<int>(rendered.size());
  if (existing == nullptr || sampleCount <= 0)
    return std::clamp(nominalCenter, 0, std::max(0, sampleCount - 1));

  const int firstCenter =
      std::max({1, analysisHalfSamples, nominalCenter - searchRadius});
  const int lastCenter = std::min(
      sampleCount - analysisHalfSamples - 1, nominalCenter + searchRadius);
  if (firstCenter > lastCenter)
    return std::clamp(nominalCenter, 0, sampleCount - 1);

  double bestScore = std::numeric_limits<double>::infinity();
  int bestCenter = std::clamp(nominalCenter, firstCenter, lastCenter);
  const double distanceScale = 1.0 / std::max(1, searchRadius);

  for (int center = firstCenter; center <= lastCenter; ++center) {
    double squaredError = 0.0;
    double signalEnergy = 1.0e-12;
    for (int offset = -analysisHalfSamples;
         offset <= analysisHalfSamples; ++offset) {
      const int sample = center + offset;
      const double weight =
          1.0 - static_cast<double>(std::abs(offset)) /
                    static_cast<double>(analysisHalfSamples + 1);
      const double oldSample = existing[sample];
      const double newSample = rendered[static_cast<size_t>(sample)];
      const double difference = oldSample - newSample;
      squaredError += weight * difference * difference;
      signalEnergy +=
          weight * (oldSample * oldSample + newSample * newSample);
    }

    const double oldValue = existing[center];
    const double newValue = rendered[static_cast<size_t>(center)];
    const double valueDifference = oldValue - newValue;
    const double valueEnergy =
        oldValue * oldValue + newValue * newValue + signalEnergy * 1.0e-3;

    const double oldSlope = existing[center] - existing[center - 1];
    const double newSlope = rendered[static_cast<size_t>(center)] -
                            rendered[static_cast<size_t>(center - 1)];
    const double slopeDifference = oldSlope - newSlope;
    const double slopeEnergy =
        oldSlope * oldSlope + newSlope * newSlope + signalEnergy * 1.0e-4;

    // Waveform agreement dominates. Matching the exact value and first
    // derivative at the splice center further suppresses residual clicks.
    const double score =
        squaredError / signalEnergy +
        0.25 * valueDifference * valueDifference / valueEnergy +
        0.10 * slopeDifference * slopeDifference / slopeEnergy +
        1.0e-6 * std::abs(center - nominalCenter) * distanceScale;
    if (score < bestScore) {
      bestScore = score;
      bestCenter = center;
    }
  }

  return bestCenter;
}

// Commit fades use their entire overlap as the comparison window. Keep the
// nominal boundary unless the improvement is substantial; timing patches keep
// their existing search policy in findBestSpliceCenter().
int findBestCommitSpliceCenter(const float *existing,
                              const std::vector<float> &rendered,
                              int nominalCenter, int searchRadius,
                              int fadeHalf) {
  const int sampleCount = static_cast<int>(rendered.size());
  // A truncated nominal fade cannot be compared fairly with a full candidate.
  if (existing == nullptr || fadeHalf <= 0 || searchRadius <= 0 ||
      nominalCenter < fadeHalf || nominalCenter > sampleCount - fadeHalf)
    return nominalCenter;

  auto scoreAt = [&](int center) {
    double error = 0.0;
    double energy = 0.0;
    for (int offset = -fadeHalf; offset < fadeHalf; ++offset) {
      const double t = static_cast<double>(offset + fadeHalf) / (2 * fadeHalf);
      const double blend = t * t * (3.0 - 2.0 * t);
      // Emphasize where both signals contribute, for either fade direction.
      const double weight = 4.0 * blend * (1.0 - blend);
      const double oldValue = existing[center + offset];
      const double newValue = rendered[static_cast<size_t>(center + offset)];
      const double difference = oldValue - newValue;
      error += weight * difference * difference;
      energy += weight * (oldValue * oldValue + newValue * newValue);
    }
    // Stabilize near-silent windows instead of chasing tiny numerical changes.
    return error / (energy + 2 * fadeHalf * 1.0e-10);
  };

  const double nominalScore = scoreAt(nominalCenter);
  double bestScore = nominalScore;
  int bestCenter = nominalCenter;
  const int radius = std::min(searchRadius, fadeHalf);
  // Visit nearest candidates first so equal scores prefer less displacement.
  for (int distance = 1; distance <= radius; ++distance) {
    for (int direction : {-1, 1}) {
      const int center = nominalCenter + direction * distance;
      if (center < fadeHalf || center > sampleCount - fadeHalf)
        continue;
      const double score = scoreAt(center);
      if (score < bestScore) {
        bestScore = score;
        bestCenter = center;
      }
    }
  }
  // Require both a 10% relative and 0.01 absolute normalized improvement.
  return nominalScore - bestScore > std::max(0.01, nominalScore * 0.10)
             ? bestCenter
             : nominalCenter;
}

// ---------------------------------------------------------------------------
// 0.6.0: etapa comun de tiempo con Rubber Band R3.
//
// Las ediciones de tiempo (arrastrar fronteras, cuantizar, estirar) se
// resuelven una sola vez sobre la onda original: R3 estira el cuerpo de cada
// nota con duracion cambiada y el resto del mapa (identidad, huecos y margenes
// preservados) se copia tal cual. El resultado es una fuente ya alineada en
// coordenadas de destino; si no hay cambio de tono ni formante se entrega
// directamente, y si lo hay el motor elegido solo aplica tono/formante sobre
// esa fuente con un mapa de tiempo identidad. Asi Clasico, Pitchcore y Vocoder
// comparten el mismo tiempo y dejan de interpretarlo cada uno a su manera.
// ---------------------------------------------------------------------------
constexpr int kTimingContextFrames = 16;
constexpr int kTimingStretchContextSamples = 4096;

struct TimingStretchJob
{
    int srcStartFrame = 0;
    int srcEndFrame = 0;
    int dstStartFrame = 0;
    int dstEndFrame = 0;
};

struct TimingStagePlan
{
    int alignedStartFrame = 0;
    int alignedEndFrame = 0;
    int renderStartFrame = 0;
    int renderEndFrame = 0;
    int hopSize = HOP_SIZE;
    int sampleRate = 44100;
    int originalTotalSamples = 0;
    int sourceSliceStart = 0;
    std::vector<float> sourceSlice;
    std::vector<double> sourceFrameMap; // one entry per aligned frame
    std::vector<TimingStretchJob> jobs; // one per timing-edited note
    std::vector<std::pair<int, int>> affectedIntervals; // destination frames
    std::vector<float> denseF0;
    std::vector<std::uint8_t> voiced;
    std::vector<float> targetF0; // adjusted target over the render range
    bool requiresPitchEngine = false; // pitch/formant edit beyond timing
    bool needsDsp = false;
    bool needsVocoder = false;
    std::vector<std::vector<float>> baseMelRange;
};

struct AlignedTimingSource
{
    bool ok = false;
    bool cancelled = false;
    std::string error;
    std::vector<float> samples; // aligned range, hop samples per frame
    std::vector<float> f0;      // per aligned frame, original pitch there
    std::vector<std::uint8_t> voiced;
    bool pitchNeutral = false;
};

std::vector<std::pair<int, int>>
mergeTimingIntervals(std::vector<std::pair<int, int>> intervals)
{
    std::sort(intervals.begin(), intervals.end());
    std::vector<std::pair<int, int>> merged;
    for (const auto &interval : intervals)
    {
        if (interval.second <= interval.first)
            continue;
        if (merged.empty() || interval.first > merged.back().second)
            merged.push_back(interval);
        else
            merged.back().second = std::max(merged.back().second, interval.second);
    }
    return merged;
}

AlignedTimingSource
buildAlignedTimingSource(const TimingStagePlan &plan,
                         const std::atomic<bool> *cancelFlag)
{
    AlignedTimingSource result;
    const int hop = plan.hopSize;
    const int alignedFrames = plan.alignedEndFrame - plan.alignedStartFrame;
    if (alignedFrames <= 0 || hop <= 0)
    {
        result.error = "empty aligned timing range";
        return result;
    }

    const int alignedStartSample = plan.alignedStartFrame * hop;
    const int alignedSampleCount = alignedFrames * hop;
    result.samples.assign(static_cast<size_t>(alignedSampleCount), 0.0f);
    result.f0.assign(static_cast<size_t>(alignedFrames), 0.0f);
    result.voiced.assign(static_cast<size_t>(alignedFrames), 0);
    result.pitchNeutral = !plan.requiresPitchEngine;

    auto sliceSample = [&](int absoluteSample) -> float {
        const int index = absoluteSample - plan.sourceSliceStart;
        if (index < 0 || index >= static_cast<int>(plan.sourceSlice.size()))
            return 0.0f;
        return plan.sourceSlice[static_cast<size_t>(index)];
    };
    auto cancelled = [&]() {
        return cancelFlag != nullptr && cancelFlag->load();
    };

    // Base: identity outside timing edits, shifted copies in preserved region
    // margins and outside-note material in vacated holes. R3 overwrites note
    // bodies below, but keeping this map first means any frame not owned by a
    // stretched body still has defined audio.
    for (int localFrame = 0; localFrame < alignedFrames; ++localFrame)
    {
        if ((localFrame & 63) == 0 && cancelled())
        {
            result.cancelled = true;
            return result;
        }
        if (localFrame >= static_cast<int>(plan.sourceFrameMap.size()))
            continue;
        const double sourceFrame = plan.sourceFrameMap[static_cast<size_t>(localFrame)];
        if (!std::isfinite(sourceFrame))
            continue;

        result.f0[static_cast<size_t>(localFrame)] =
            interpolateF0(plan.denseF0, sourceFrame);
        const int voicedIndex = static_cast<int>(std::lround(sourceFrame));
        if (voicedIndex >= 0 &&
            voicedIndex < static_cast<int>(plan.voiced.size()) &&
            plan.voiced[static_cast<size_t>(voicedIndex)])
            result.voiced[static_cast<size_t>(localFrame)] = 1;

        const double sourceSample = sourceFrame * static_cast<double>(hop);
        const int base = static_cast<int>(std::floor(sourceSample));
        const double fraction = sourceSample - static_cast<double>(base);
        float *destination =
            result.samples.data() + static_cast<size_t>(localFrame * hop);
        if (std::abs(fraction) < 1.0e-7)
        {
            for (int s = 0; s < hop; ++s)
                destination[s] = sliceSample(base + s);
        }
        else
        {
            const float amount = static_cast<float>(fraction);
            for (int s = 0; s < hop; ++s)
            {
                const float a = sliceSample(base + s);
                const float b = sliceSample(base + s + 1);
                destination[s] = a + (b - a) * amount;
            }
        }
    }

    // Stretch each timing-edited note body with R3 (Finer), offline. R3 keeps
    // pitch at 1.0; any later pitch/formant work belongs to the selected engine.
    // Each result includes its stretched context, so consecutive stretched
    // notes can crossfade around a shared boundary instead of cutting hard.
    struct RenderedJob
    {
        TimingStretchJob job;
        RubberBandTimeStretch::ContextResult stretched;
        int fullStartSample = 0;
        int leftMargin = 0;
        int rightMargin = 0;
    };
    std::vector<RenderedJob> rendered;
    for (const auto &job : plan.jobs)
    {
        if (cancelled())
        {
            result.cancelled = true;
            return result;
        }
        const int srcStartSample = job.srcStartFrame * hop;
        const int srcEndSample = job.srcEndFrame * hop;
        const int dstStartSample = job.dstStartFrame * hop;
        const int dstEndSample = job.dstEndFrame * hop;
        if (srcEndSample <= srcStartSample || dstEndSample <= dstStartSample)
            continue;
        if (dstEndSample <= alignedStartSample ||
            dstStartSample >= alignedStartSample + alignedSampleCount)
            continue;

        auto stretched = RubberBandTimeStretch::stretchWithContextFull(
            plan.sourceSlice.data(), static_cast<int>(plan.sourceSlice.size()),
            plan.sourceSliceStart, srcStartSample, srcEndSample,
            dstEndSample - dstStartSample, kTimingStretchContextSamples,
            plan.sampleRate, cancelFlag);
        if (stretched.cancelled)
        {
            result.cancelled = true;
            return result;
        }
        if (!stretched.ok)
        {
            result.error = stretched.error.empty()
                               ? "Rubber Band R3 stretch failed"
                               : stretched.error;
            return result;
        }

        RenderedJob entry;
        entry.fullStartSample = dstStartSample - stretched.bodyOffset;
        entry.leftMargin = stretched.bodyOffset;
        entry.rightMargin = static_cast<int>(stretched.samples.size()) -
                            stretched.bodyOffset - stretched.bodyLength;
        entry.job = job;
        entry.stretched = std::move(stretched);
        rendered.push_back(std::move(entry));
    }

    if (cancelled())
    {
        result.cancelled = true;
        return result;
    }

    constexpr int kSeamCrossfadeHalfSamples = 256;
    struct Seam
    {
        int left = 0;
        int right = 0;
        int boundarySample = 0;
        int half = 0;
    };
    std::vector<Seam> seams;
    if (rendered.size() > 1)
    {
        std::vector<int> order(rendered.size());
        for (int i = 0; i < static_cast<int>(order.size()); ++i)
            order[static_cast<size_t>(i)] = i;
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            return rendered[static_cast<size_t>(a)].job.dstStartFrame <
                   rendered[static_cast<size_t>(b)].job.dstStartFrame;
        });
        for (size_t k = 1; k < order.size(); ++k)
        {
            const int leftIndex = order[k - 1];
            const int rightIndex = order[k];
            const auto &left = rendered[static_cast<size_t>(leftIndex)];
            const auto &right = rendered[static_cast<size_t>(rightIndex)];
            if (left.job.dstEndFrame != right.job.dstStartFrame)
                continue;
            const int leftBody = left.stretched.bodyLength;
            const int rightBody = right.stretched.bodyLength;
            const int half = std::min(
                {kSeamCrossfadeHalfSamples, leftBody / 2, rightBody / 2,
                 left.rightMargin, right.leftMargin});
            if (half <= 0)
                continue;
            seams.push_back({leftIndex, rightIndex,
                             left.job.dstEndFrame * hop, half});
        }
    }

    std::vector<int> leftSeamHalf(rendered.size(), 0);
    std::vector<int> leftSeamBoundary(rendered.size(), 0);
    std::vector<int> rightSeamHalf(rendered.size(), 0);
    std::vector<int> rightSeamBoundary(rendered.size(), 0);
    for (const auto &seam : seams)
    {
        rightSeamHalf[static_cast<size_t>(seam.left)] = seam.half;
        rightSeamBoundary[static_cast<size_t>(seam.left)] = seam.boundarySample;
        leftSeamHalf[static_cast<size_t>(seam.right)] = seam.half;
        leftSeamBoundary[static_cast<size_t>(seam.right)] = seam.boundarySample;
    }

    // Bordes exteriores de una nota (sin vecina en costura): cruce corto con
    // la base usando el contexto de R3. Evita el salto seco cuando el cuerpo
    // estirado/desplazado corta contra audio distinto o silencio.
    constexpr int kEdgeCrossfadeHalfSamples = 128;
    std::vector<int> leftEdgeHalf(rendered.size(), 0);
    std::vector<int> rightEdgeHalf(rendered.size(), 0);
    for (int i = 0; i < static_cast<int>(rendered.size()); ++i)
    {
        const auto &entry = rendered[static_cast<size_t>(i)];
        const int bodyLength = entry.stretched.bodyLength;
        if (bodyLength <= 0)
            continue;
        if (leftSeamHalf[static_cast<size_t>(i)] == 0)
            leftEdgeHalf[static_cast<size_t>(i)] = std::min(
                {kEdgeCrossfadeHalfSamples, bodyLength / 2, entry.leftMargin});
        if (rightSeamHalf[static_cast<size_t>(i)] == 0)
            rightEdgeHalf[static_cast<size_t>(i)] = std::min(
                {kEdgeCrossfadeHalfSamples, bodyLength / 2, entry.rightMargin});
    }

    auto smooth = [](float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    auto jobWeight = [&](int jobIndex, int absoluteSample) -> float {
        const auto &entry = rendered[static_cast<size_t>(jobIndex)];
        const int fullStart = entry.fullStartSample;
        const int fullEnd =
            fullStart + static_cast<int>(entry.stretched.samples.size());
        if (absoluteSample < fullStart || absoluteSample >= fullEnd)
            return 0.0f;
        const int bodyStart = entry.job.dstStartFrame * hop;
        const int bodyEnd = entry.job.dstEndFrame * hop;

        // Fuera del cuerpo manda la base (identidad, huecos, margenes
        // preservados): el contexto de R3 solo se usa dentro de la ventana de
        // cruce de una costura compartida, para no alterar audio ajeno.
        const int leftHalf = leftSeamHalf[static_cast<size_t>(jobIndex)];
        if (leftHalf > 0)
        {
            const int boundary =
                leftSeamBoundary[static_cast<size_t>(jobIndex)];
            if (absoluteSample >= boundary - leftHalf &&
                absoluteSample < boundary + leftHalf)
            {
                const float t =
                    (static_cast<float>(absoluteSample - (boundary - leftHalf)) +
                     0.5f) /
                    static_cast<float>(2 * leftHalf);
                return smooth(t);
            }
        }
        const int rightHalf = rightSeamHalf[static_cast<size_t>(jobIndex)];
        if (rightHalf > 0)
        {
            const int boundary =
                rightSeamBoundary[static_cast<size_t>(jobIndex)];
            if (absoluteSample >= boundary - rightHalf &&
                absoluteSample < boundary + rightHalf)
            {
                const float t =
                    (static_cast<float>(absoluteSample - (boundary - rightHalf)) +
                     0.5f) /
                    static_cast<float>(2 * rightHalf);
                return 1.0f - smooth(t);
            }
        }
        const int leftEdge = leftEdgeHalf[static_cast<size_t>(jobIndex)];
        if (leftEdge > 0)
        {
            if (absoluteSample >= bodyStart - leftEdge &&
                absoluteSample < bodyStart + leftEdge)
            {
                const float t =
                    (static_cast<float>(absoluteSample -
                                        (bodyStart - leftEdge)) +
                     0.5f) /
                    static_cast<float>(2 * leftEdge);
                return smooth(t);
            }
        }
        const int rightEdge = rightEdgeHalf[static_cast<size_t>(jobIndex)];
        if (rightEdge > 0)
        {
            if (absoluteSample >= bodyEnd - rightEdge &&
                absoluteSample < bodyEnd + rightEdge)
            {
                const float t =
                    (static_cast<float>(absoluteSample -
                                        (bodyEnd - rightEdge)) +
                     0.5f) /
                    static_cast<float>(2 * rightEdge);
                return 1.0f - smooth(t);
            }
        }
        return (absoluteSample >= bodyStart && absoluteSample < bodyEnd) ? 1.0f
                                                                        : 0.0f;
    };

    if (!rendered.empty())
    {
        std::vector<float> accumulated(static_cast<size_t>(alignedSampleCount),
                                       0.0f);
        std::vector<float> weightSum(static_cast<size_t>(alignedSampleCount),
                                     0.0f);
        const int alignedEndSample = alignedStartSample + alignedSampleCount;
        for (int jobIndex = 0; jobIndex < static_cast<int>(rendered.size());
             ++jobIndex)
        {
            if (cancelled())
            {
                result.cancelled = true;
                return result;
            }
            const auto &entry = rendered[static_cast<size_t>(jobIndex)];
            const int fullStart = entry.fullStartSample;
            const int fullEnd =
                fullStart + static_cast<int>(entry.stretched.samples.size());
            const int from = std::max(fullStart, alignedStartSample);
            const int to = std::min(fullEnd, alignedEndSample);
            for (int absoluteSample = from; absoluteSample < to;
                 ++absoluteSample)
            {
                const float weight = jobWeight(jobIndex, absoluteSample);
                if (weight <= 0.0f)
                    continue;
                const size_t local =
                    static_cast<size_t>(absoluteSample - alignedStartSample);
                accumulated[local] +=
                    entry.stretched.samples[static_cast<size_t>(
                        absoluteSample - fullStart)] *
                    weight;
                weightSum[local] += weight;
            }
        }
        for (int local = 0; local < alignedSampleCount; ++local)
        {
            const float sum = weightSum[static_cast<size_t>(local)];
            if (sum <= 0.0f)
                continue;
            const float base = result.samples[static_cast<size_t>(local)];
            const float stretched = accumulated[static_cast<size_t>(local)];
            if (sum >= 1.0f)
                result.samples[static_cast<size_t>(local)] = stretched / sum;
            else
                result.samples[static_cast<size_t>(local)] =
                    base * (1.0f - sum) + stretched;
        }
    }

    if (cancelled())
    {
        result.cancelled = true;
        return result;
    }

    // Pure timing: no note or global control asks for a pitch or formant
    // change, so the aligned source is the final audio. The engine would only
    // add a round trip (the target curve may differ slightly from the source
    // curve on note transitions even with no pitch edit).
    result.ok = true;
    return result;
}

DspSynthesisRequest makeTimingDspRequest(const TimingStagePlan &plan,
                                         const AlignedTimingSource &aligned,
                                         int startFrame, int endFrame)
{
    DspSynthesisRequest request;
    const int hop = plan.hopSize;
    const int alignedStartSample = plan.alignedStartFrame * hop;
    const int alignedSampleCount = static_cast<int>(aligned.samples.size());
    const int startSample = startFrame * hop;
    const int endSample = endFrame * hop;
    constexpr int kEngineContextSamples = 4096;
    const int sliceStart =
        std::max(alignedStartSample, std::max(0, startSample - kEngineContextSamples));
    const int sliceEnd = std::min(alignedStartSample + alignedSampleCount,
                                  endSample + kEngineContextSamples);
    if (sliceEnd <= sliceStart)
        return request;

    request.source.assign(
        aligned.samples.begin() + static_cast<std::ptrdiff_t>(sliceStart -
                                                              alignedStartSample),
        aligned.samples.begin() + static_cast<std::ptrdiff_t>(sliceEnd -
                                                              alignedStartSample));
    request.sourceStartSample = sliceStart;
    const int frames = endFrame - startFrame;
    request.sourceFrame.resize(static_cast<size_t>(frames));
    request.pitchRatio.assign(static_cast<size_t>(frames), 1.0f);
    for (int i = 0; i < frames; ++i)
    {
        const int globalFrame = startFrame + i;
        request.sourceFrame[static_cast<size_t>(i)] =
            static_cast<double>(globalFrame);
        const int local = globalFrame - plan.alignedStartFrame;
        const float target =
            i < static_cast<int>(plan.targetF0.size()) ? plan.targetF0[static_cast<size_t>(i)] : 0.0f;
        const float source =
            local >= 0 && local < static_cast<int>(aligned.f0.size())
                ? aligned.f0[static_cast<size_t>(local)]
                : 0.0f;
        if (target > 0.0f && source > 0.0f)
            request.pitchRatio[static_cast<size_t>(i)] = target / source;
    }

    const int absoluteFrameCount =
        std::max(plan.alignedEndFrame, endFrame);
    request.sourceF0.assign(static_cast<size_t>(absoluteFrameCount), 0.0f);
    request.sourceVoiced.assign(static_cast<size_t>(absoluteFrameCount), 0);
    for (int local = 0; local < static_cast<int>(aligned.f0.size()); ++local)
    {
        const int absolute = plan.alignedStartFrame + local;
        if (absolute < 0 || absolute >= absoluteFrameCount)
            continue;
        request.sourceF0[static_cast<size_t>(absolute)] =
            aligned.f0[static_cast<size_t>(local)];
        request.sourceVoiced[static_cast<size_t>(absolute)] =
            aligned.voiced[static_cast<size_t>(local)];
    }
    request.hopSize = hop;
    request.numOutputFrames = frames;
    request.sampleRate = plan.sampleRate;
    return request;
}

std::vector<std::vector<float>>
makeTimingMelRange(const TimingStagePlan &plan,
                   const AlignedTimingSource &aligned,
                   std::vector<std::vector<float>> melRange)
{
    if (melRange.empty() || aligned.samples.empty())
        return melRange;

    const int hop = plan.hopSize;
    MelSpectrogram melComputer(plan.sampleRate, N_FFT, hop, NUM_MELS, FMIN,
                               FMAX);
    const auto alignedMel = melComputer.compute(
        aligned.samples.data(), static_cast<int>(aligned.samples.size()), 1);
    for (const auto &interval : plan.affectedIntervals)
    {
        const int from = std::max(plan.renderStartFrame, interval.first);
        const int to = std::min(plan.renderEndFrame, interval.second);
        for (int globalFrame = from; globalFrame < to; ++globalFrame)
        {
            const int local = globalFrame - plan.alignedStartFrame;
            if (local < 0 || local >= static_cast<int>(alignedMel.size()))
                continue;
            const int target = globalFrame - plan.renderStartFrame;
            if (target >= 0 && target < static_cast<int>(melRange.size()))
                melRange[static_cast<size_t>(target)] =
                    alignedMel[static_cast<size_t>(local)];
        }
    }
    return melRange;
}

EditedClusterSelection
selectConnectedEditedNotes(const Project &project, bool hasDirtyNoteAnchors,
                           int f0DirtyStart, int f0DirtyEnd) {
  const auto &notes = project.getNotes();
  EditedClusterSelection selection;
  selection.members.assign(notes.size(), uint8_t{0});

  const bool hasF0DirtyRange = f0DirtyStart >= 0 && f0DirtyEnd >= 0;
  auto isF0Anchor = [&](const Note &note) {
    return !hasDirtyNoteAnchors && hasF0DirtyRange &&
           note.getStartFrame() < f0DirtyEnd &&
           note.getEndFrame() > f0DirtyStart;
  };
  auto isSeed = [&](const Note &note) {
    if (note.isRest())
      return false;
    if (isF0Anchor(note))
      return true;
    return note.isDirty() && (std::abs(project.getFormantShift()) > 0.001f ||
                              !note.isNeutralForOriginalWaveform());
  };
  auto isEditedClusterCandidate = [&](const Note &note) {
    if (note.isRest())
      return false;

    // A dirty neutral note is being reset. It must split the edited cluster
    // instead of pulling its neighbours into the new pass.
    if (std::abs(project.getFormantShift()) <= 0.001f &&
        note.isDirty() && note.isNeutralForOriginalWaveform() &&
        !isF0Anchor(note))
      return false;

    return std::abs(project.getFormantShift()) > 0.001f ||
           isF0Anchor(note) || note.hasRenderedEdit() ||
           !note.isNeutralForOriginalWaveform();
  };
  auto areAdjacent = [&](size_t leftIndex, size_t rightIndex) {
    const auto &left = notes[leftIndex];
    const auto &right = notes[rightIndex];
    return right.getStartFrame() - left.getEndFrame() <=
           kAdjacentFrameTolerance;
  };

  std::vector<size_t> sortedIndices;
  sortedIndices.reserve(notes.size());
  for (size_t i = 0; i < notes.size(); ++i)
    if (!notes[i].isRest())
      sortedIndices.push_back(i);
  std::sort(sortedIndices.begin(), sortedIndices.end(),
            [&](size_t a, size_t b) {
              return notes[a].getStartFrame() < notes[b].getStartFrame();
            });

  // Every dirty/F0-edited note seeds a component. Walk transitively through
  // adjacent edited notes so the vocoder receives one continuous phrase as
  // render context. A separate commit mask later limits waveform replacement
  // to the notes that were actually edited.
  for (size_t seedPosition = 0; seedPosition < sortedIndices.size();
       ++seedPosition) {
    const size_t seedIndex = sortedIndices[seedPosition];
    if (!isSeed(notes[seedIndex]))
      continue;

    selection.members[seedIndex] = 1;

    size_t leftPosition = seedPosition;
    while (leftPosition > 0) {
      const size_t candidateIndex = sortedIndices[leftPosition - 1];
      const size_t currentIndex = sortedIndices[leftPosition];
      if (!isEditedClusterCandidate(notes[candidateIndex]) ||
          !areAdjacent(candidateIndex, currentIndex))
        break;
      selection.members[candidateIndex] = 1;
      --leftPosition;
    }

    size_t rightPosition = seedPosition;
    while (rightPosition + 1 < sortedIndices.size()) {
      const size_t currentIndex = sortedIndices[rightPosition];
      const size_t candidateIndex = sortedIndices[rightPosition + 1];
      if (!isEditedClusterCandidate(notes[candidateIndex]) ||
          !areAdjacent(currentIndex, candidateIndex))
        break;
      selection.members[candidateIndex] = 1;
      ++rightPosition;
    }
  }

  for (size_t i = 0; i < notes.size(); ++i) {
    if (selection.members[i] == 0)
      continue;
    const auto &note = notes[i];
    if (selection.startFrame < 0 ||
        note.getStartFrame() < selection.startFrame)
      selection.startFrame = note.getStartFrame();
    if (selection.endFrame < 0 || note.getEndFrame() > selection.endFrame)
      selection.endFrame = note.getEndFrame();
  }

  return selection;
}
} // namespace

IncrementalSynthesizer::IncrementalSynthesizer() : blockCacheSession(std::make_shared<blockCache::BlockCacheSession>()) {}
IncrementalSynthesizer::~IncrementalSynthesizer() { cancel(); }

void IncrementalSynthesizer::cancel() {  if (cancelFlag)
    cancelFlag->store(true);
}

// ---------------------------------------------------------------------------
// computeSynthesisRange: find voiced segments overlapping dirty range,
// expand to include complete segments + padding.
// ---------------------------------------------------------------------------
std::pair<int, int>
IncrementalSynthesizer::computeSynthesisRange(int dirtyStart, int dirtyEnd) {
  if (!project)
    return {dirtyStart, dirtyEnd};

  auto &voicedMask = project->getAudioData().voicedMask;
  const int totalFrames = static_cast<int>(voicedMask.size());
  if (totalFrames == 0)
    return {dirtyStart, dirtyEnd};

  dirtyStart = std::max(0, dirtyStart);
  dirtyEnd = std::min(totalFrames, dirtyEnd);

  // Give the vocoder enough temporal context to stabilize local phase when
  // doing chunked re-synthesis.
  constexpr int kPadFrames = 24;
  // Bridge short UV gaps so adjacent notes around consonants are synthesized
  // together; this avoids junction phase resets between neighboring notes.
  constexpr int kGapBridgeFrames = 16;

  auto isVoiced = [&](int idx) -> bool {
    return idx >= 0 && idx < totalFrames && static_cast<bool>(voicedMask[idx]);
  };

  // Expand backward to include neighboring voiced segments across short gaps.
  int start = dirtyStart;
  int backGap = 0;
  while (start > 0) {
    if (isVoiced(start - 1)) {
      --start;
      backGap = 0;
      continue;
    }
    if (backGap < kGapBridgeFrames) {
      --start;
      ++backGap;
      continue;
    }
    break;
  }
  start = std::max(0, start - kPadFrames);

  // Expand forward to include neighboring voiced segments across short gaps.
  int end = dirtyEnd;
  int fwdGap = 0;
  while (end < totalFrames) {
    if (isVoiced(end)) {
      ++end;
      fwdGap = 0;
      continue;
    }
    if (fwdGap < kGapBridgeFrames) {
      ++end;
      ++fwdGap;
      continue;
    }
    break;
  }
  end = std::min(totalFrames, end + kPadFrames);

  return {start, end};
}

// ---------------------------------------------------------------------------
// generateBlendMask: per-sample blend factor from voicedMask.
// 1.0 = synthesized, 0.0 = original, smooth ramps at transitions.
// ---------------------------------------------------------------------------
std::vector<float>
IncrementalSynthesizer::generateBlendMask(int startFrame, int endFrame,
                                          int hopSize) {
  auto &voicedMask = project->getAudioData().voicedMask;
  const int totalFrames = static_cast<int>(voicedMask.size());
  const int numFrames = endFrame - startFrame;
  const int numSamples = numFrames * hopSize;

  // Step 1: stability-first frame mask.
  // Default to synthesized audio in the whole region to avoid internal
  // orig/synth combing artifacts at note junctions.
  std::vector<float> frameMask(numFrames, 1.0f);

  // Keep original audio only for long unvoiced runs (e.g. clear breaths/silence),
  // not for short UV gaps between notes.
  constexpr int kKeepOriginalUnvoicedFrames = 24;
  if (numFrames > 0 && totalFrames > 0) {
    int i = 0;
    while (i < numFrames) {
      const int gf = startFrame + i;
      const bool voiced =
          gf >= 0 && gf < totalFrames && static_cast<bool>(voicedMask[gf]);
      if (voiced) {
        ++i;
        continue;
      }

      const int runStart = i;
      while (i < numFrames) {
        const int g = startFrame + i;
        const bool v =
            g >= 0 && g < totalFrames && static_cast<bool>(voicedMask[g]);
        if (v)
          break;
        ++i;
      }
      const int runEnd = i;
      const int runLen = runEnd - runStart;
      if (runLen >= kKeepOriginalUnvoicedFrames) {
        for (int k = runStart; k < runEnd; ++k)
          frameMask[k] = 0.0f;
      }
    }
  }

  // Step 2: expand to per-sample (sample-and-hold)
  std::vector<float> mask(numSamples, 0.0f);
  for (int i = 0; i < numFrames; ++i) {
    int ss = i * hopSize;
    int se = std::min(ss + hopSize, numSamples);
    for (int s = ss; s < se; ++s)
      mask[s] = frameMask[i];
  }

  // Step 3: smooth transitions with linear ramp at frame boundaries
  constexpr int kMinRampSamples = 512;
  const int kRampSamples = std::max(kMinRampSamples, hopSize * 2);
  for (int i = 0; i < numFrames - 1; ++i) {
    if (frameMask[i] == frameMask[i + 1])
      continue;
    // Transition at frame boundary
    int center = (i + 1) * hopSize;
    int rampStart = std::max(0, center - kRampSamples / 2);
    int rampEnd = std::min(numSamples, center + kRampSamples / 2);
    float fromVal = frameMask[i];
    float toVal = frameMask[i + 1];
    for (int s = rampStart; s < rampEnd; ++s) {
      float t = static_cast<float>(s - rampStart) /
                static_cast<float>(rampEnd - rampStart);
      mask[s] = fromVal + (toVal - fromVal) * t;
    }
  }

  return mask;
}

// ---------------------------------------------------------------------------
// synthesizeRegion: Voiced-Only Blend approach.
// ---------------------------------------------------------------------------
std::vector<double>
IncrementalSynthesizer::buildSourceFrameMap(int startFrame, int endFrame) const {
  std::vector<double> sourceFrameMap;
  if (!project || endFrame <= startFrame)
    return sourceFrameMap;

  sourceFrameMap.resize(static_cast<size_t>(endFrame - startFrame));
  for (int frame = startFrame; frame < endFrame; ++frame)
    sourceFrameMap[static_cast<size_t>(frame - startFrame)] =
        static_cast<double>(frame);

  applyNoteTimingToSourceFrames(*project, startFrame, endFrame, sourceFrameMap);
  return sourceFrameMap;
}

std::vector<float> IncrementalSynthesizer::buildPitchRatioCurve(
    int startFrame, int endFrame, const std::vector<double> &sourceFrameMap,
    const std::vector<float> &targetF0) const {
  std::vector<float> ratio;
  if (!project || endFrame <= startFrame)
    return ratio;

  const auto &audioData = project->getAudioData();
  const auto &sourceF0 =
      audioData.denseF0.empty() ? audioData.f0 : audioData.denseF0;

  const int numFrames = endFrame - startFrame;
  ratio.assign(static_cast<size_t>(numFrames), 1.0f);
  if (sourceF0.empty())
    return ratio;

  for (int frame = 0; frame < numFrames; ++frame) {
    const size_t index = static_cast<size_t>(frame);
    if (index >= targetF0.size() || index >= sourceFrameMap.size())
      break;

    const float target = targetF0[index];
    const float source = interpolateF0(sourceF0, sourceFrameMap[index]);

    // An unvoiced frame has no meaningful pitch to move. Those frames come
    // from the original side of the blend anyway, so leaving the ratio at
    // unity keeps the transform out of their way.
    if (target > 0.0f && source > 0.0f)
      ratio[index] = target / source;
  }

  return ratio;
}

int IncrementalSynthesizer::getFallbackCommitCount() {
  return gFallbackCommits.load(std::memory_order_relaxed);
}

void IncrementalSynthesizer::resetFallbackCommitCount() {
  gFallbackCommits.store(0, std::memory_order_relaxed);
}

void IncrementalSynthesizer::synthesizeRegion(ProgressCallback onProgress,
                                              CompleteCallback onComplete) {
#if PITCHNET_LOGGING_ENABLED
  // Wall clock for the whole call, including inference. Only for diagnostics:
  // with logging off the LOG() arguments are not evaluated and this does not
  // exist in the release build.
  const double renderStartMs = juce::Time::getMillisecondCounterHiRes();
#endif

  // PSOLA transforms the original waveform, so it needs neither the model nor
  // a loaded one, and it does not want the mel.
  const bool usePsola = synthesisEngine == SynthesisEngineType::Psola;
  const bool usePitchcore = synthesisEngine == SynthesisEngineType::Pitchcore;
  // Los dos motores DSP transforman la onda original: no quieren modelo, ni
  // mel, ni vocoder cargado (D-089 paso 1).
  const bool useDsp = usePsola || usePitchcore;
  if (!project || (!useDsp && !vocoder)) {
    if (onComplete)
      onComplete(false);
    return;
  }

  auto &audioData = project->getAudioData();
  if (audioData.melSpectrogram.empty() || audioData.f0.empty()) {
    if (onComplete)
      onComplete(false);
    return;
  }

  if (!useDsp && vocoder) {
    // A device change may have been written into another controller's vocoder:
    // rebuild this session so the render uses the device that is selected.
    vocoder->applySharedDevicePreference();
  }

  // Whether the vocoder is loaded is checked once the per-block plan exists
  // (D-125): a project whose global engine is the vocoder may still render
  // only DSP blocks, and a global DSP install can still be asked for one
  // vocoder note. The plan decides, not the global setting.

  if (useDsp && audioData.originalWaveform.getNumSamples() == 0 &&
      audioData.waveform.getNumSamples() == 0) {
    if (onComplete)
      onComplete(false);
    return;
  }

  if (!hasPlanBlock && !hasRenderRangeOverride && !project->hasDirtyNotes() &&
      !project->hasF0DirtyRange()) {
    // D-285: sin trabajo no hay fallo; antes este no-op se contaba como render
    // fallido y cerraba la cadena con `false`.
    if (onComplete)
      onComplete(true);
    return;
  }

  // D-292: el bloque del plan es la verdad del pase. Manda sobre el rango
  // sucio del Project (que en el backend ya puede estar limpio para los otros
  // bloques de la cadena) y sobre el override obsoleto D-291.
  const bool usePlanBlock =
      hasPlanBlock && planBlock.endFrame > planBlock.startFrame;
  auto [dirtyStart, dirtyEnd] = project->getDirtyFrameRange();
  bool hasDirtyNoteAnchors = project->hasDirtyNotes();
  const auto [f0DirtyStart, f0DirtyEnd] = project->getF0DirtyRange();
  // D-251 (S4): identidad por edición. Solo se limpia lo que este pase
  // renderizó; una edición que llega mientras el render está en vuelo no está
  // en esta lista y conserva su dirty para el pase siguiente.
  std::vector<std::pair<int, std::uint64_t>> passDirtyNotes;
  const std::uint64_t passF0Revision = project->getF0DirtyRevision();
  if (usePlanBlock) {
    dirtyStart = planBlock.startFrame;
    dirtyEnd = planBlock.endFrame;
    hasDirtyNoteAnchors = !planBlock.notes.empty();
    for (const auto &ref : planBlock.notes)
      passDirtyNotes.emplace_back(ref.index, ref.dirtyRevision);
  } else {
    for (int index = 0; index < static_cast<int>(project->getNotes().size());
         ++index)
    {
      const auto &note = project->getNotes()[static_cast<size_t>(index)];
      if (note.isDirty())
        passDirtyNotes.emplace_back(index, note.getDirtyRevision());
    }
  }
  auto editedClusters = selectConnectedEditedNotes(
      *project, hasDirtyNoteAnchors, f0DirtyStart, f0DirtyEnd);
  // D-291: un override que ya no cubre ninguna nota sucia es basura de un gesto
  // anterior. Aplicarlo dejaba el commit vacio (o escribia fuera de lo
  // renderizado), el pase se contaba como fallo y el audio se quedaba viejo:
  // medido en vivo, phase=Dirty con retry_attempts=3 y cada Play reintentando.
  // Se descarta y el pase cubre lo que de verdad esta sucio. Con plan (D-292)
  // este camino ya no se usa en producción: es red.
  bool useOverride = !usePlanBlock && hasRenderRangeOverride;
  if (useOverride) {
    bool coversDirtyNote = false;
    for (const auto &note : project->getNotes()) {
      if ((note.isRest() && !note.isDeleted()) || !note.isDirty())
        continue;
      if (note.getEndFrame() > renderRangeOverrideStart &&
          note.getStartFrame() < renderRangeOverrideEnd) {
        coversDirtyNote = true;
        break;
      }
    }
    if (!coversDirtyNote) {
      ++gFallbackCommits; // cuenta overrides descartados (D-291)
      useOverride = false;
    }
  }
  if (useOverride) {
    // D-197: this pass covers one edited block. All notes stay dirty; the
    // override narrows which block this pass renders.
    dirtyStart = renderRangeOverrideStart;
    dirtyEnd = renderRangeOverrideEnd;
  } else if (!usePlanBlock) {
    if (editedClusters.startFrame >= 0)
      dirtyStart = std::min(dirtyStart, editedClusters.startFrame);
    if (editedClusters.endFrame >= 0)
      dirtyEnd = std::max(dirtyEnd, editedClusters.endFrame);
  }
  const int rawDirtyStart = dirtyStart;
  const int rawDirtyEnd = dirtyEnd;
  if (dirtyStart < 0 || dirtyEnd < 0) {
    // D-285: no hay rango dirty = no hay trabajo. No es un fallo de render.
    if (onComplete)
      onComplete(true);
    return;
  }

  // Compute synthesis range after expanding to complete connected edited-note
  // clusters, then add voiced-segment context and padding.
  auto [startFrame, endFrame] = computeSynthesisRange(dirtyStart, dirtyEnd);
  startFrame = std::max(0, startFrame);
  endFrame =
      std::min(static_cast<int>(audioData.melSpectrogram.size()), endFrame);

  if (startFrame >= endFrame) {
    if (onComplete)
      onComplete(false);
    return;
  }

  // D-289: en el recorrido D-197 la ventana de un pase es UN bloque, pero la
  // instantanea de limpieza se armaba con todas las notas sucias del proyecto.
  // Al cerrar el primer bloque se limpiaban tambien las de los bloques que ese
  // pase no habia renderizado, el recorrido veia "no queda trabajo" y terminaba:
  // el resto del proyecto se quedaba con el motor anterior para siempre
  // (medido en vivo: las 10 primeras notas con el motor nuevo y el resto con el
  // viejo; en el test, bloques 2 y 3 con 0,606 de diferencia). Un pase solo
  // limpia lo que su BLOQUE cubre: la ventana de render lleva padding mas alla
  // del bloque (contexto), asi que el filtro va sobre el rango del bloque, no
  // sobre la ventana.
  if (useOverride && !usePlanBlock) {
    const auto &allNotes = project->getNotes();
    passDirtyNotes.erase(
        std::remove_if(passDirtyNotes.begin(), passDirtyNotes.end(),
                       [&](const std::pair<int, std::uint64_t> &entry) {
                         if (entry.first < 0 ||
                             entry.first >= static_cast<int>(allNotes.size()))
                           return true;
                         const auto &note =
                             allNotes[static_cast<size_t>(entry.first)];
                         return note.getEndFrame() <= renderRangeOverrideStart ||
                                note.getStartFrame() >= renderRangeOverrideEnd;
                       }),
        passDirtyNotes.end());
  }

  // Generate blend mask before async call (voicedMask is stable here).
  // Both engines share the analysis frame grid; the phase vocoder just may
  // not have a model to ask for it.
  const int hopSize = (vocoder != nullptr && vocoder->isLoaded())
                          ? vocoder->getHopSize()
                          : HOP_SIZE;

  // Engine blocks (D-125 + D-129). Which engine renders each part of the
  // render range: contiguous notes with the same effective engine share a
  // block, and a note only starts a new block when the gap with the previous
  // one holds a usable silence (-55 dBFS / >= 20 ms, measured on the source).
  // Two notes with no silence between them keep one engine; that is the
  // product rule, not an optimisation.
  const auto &silenceSource = audioData.originalWaveform.getNumSamples() > 0
                                  ? audioData.originalWaveform
                                  : audioData.waveform;
  const auto enginePlan =
      engineBlocks::buildPlan(project->getNotes(), startFrame, endFrame,
                              synthesisEngine, silenceSource,
                              audioData.sampleRate, hopSize);

  // D-239: the output is committed by block, not by note. The block is the
  // smallest span the engine's phase depends on, and its edges are silences.
  // In the D-197 walk the pass's unit is the override, not the whole context:
  // committing a context block nobody edited would break D-125 b. D-292: with
  // a plan block, the selection is exactly that block (same rule, no cursor).
  const int selectionStart =
      (useOverride || usePlanBlock) ? rawDirtyStart : startFrame;
  const int selectionEnd =
      (useOverride || usePlanBlock) ? rawDirtyEnd : endFrame;
  auto commitFrameRanges = commitRangesForDirtyNotes(
      *project, enginePlan, hasDirtyNoteAnchors, f0DirtyStart, f0DirtyEnd,
      selectionStart, selectionEnd);
  if (commitFrameRanges.empty()) {
    // D-291: un pase con notas sucias no puede no tener nada que commitear. Con
    // un override de bloque obsoleto (rango de un gesto anterior que ya no
    // cubre ninguna nota sucia) el commit salia vacio, el pase se contaba como
    // fallo y el audio se quedaba viejo: 3 reintentos agotados y cada Play
    // reintentando (medido en vivo: phase=Dirty, retry_attempts=3,
    // published_revision por detras, dirty_notes=1). Antes de fallar se commitea
    // el tramo de cada nota sucia: el bloque decide el motor, la nota decide
    // donde se escribe.
    for (const auto &note : project->getNotes()) {
      if ((note.isRest() && !note.isDeleted()) || !note.isDirty())
        continue;
      if (note.getEndFrame() <= note.getStartFrame())
        continue;
      ++gFallbackCommits;
      const bool duplicate = std::any_of(
          commitFrameRanges.begin(), commitFrameRanges.end(),
          [&](const CommitFrameRange &range) {
            return range.start == note.getStartFrame() &&
                   range.end == note.getEndFrame();
          });
      if (!duplicate)
        commitFrameRanges.push_back(
            {note.getStartFrame(), note.getEndFrame()});
    }
  }
  if (commitFrameRanges.empty()) {
    if (onComplete)
      onComplete(false);
    return;
  }

  const bool needsVocoder =
      std::any_of(enginePlan.begin(), enginePlan.end(),
                  [](const engineBlocks::Block &block) {
                    return block.engine == SynthesisEngineType::Vocoder;
                  });
  const bool needsDsp = std::any_of(
      enginePlan.begin(), enginePlan.end(),
      [](const engineBlocks::Block &block) {
        return block.engine != SynthesisEngineType::Vocoder;
      });

  if (needsVocoder && (vocoder == nullptr || !vocoder->isLoaded())) {
    if (onComplete)
      onComplete(false);
    return;
  }
  if (needsDsp && audioData.originalWaveform.getNumSamples() == 0 &&
      audioData.waveform.getNumSamples() == 0) {
    if (onComplete)
      onComplete(false);
    return;
  }

  // D-509: identidad del vocoder para la cache; PSOLA/Pitchcore no la pagan.
  if (needsVocoder)
    blockCacheSession->beginPass(*vocoder);
  // Kept deliberately, not leftover debugging. Four lines and roughly 250
  // bytes per pass, against a log already dominated by model loading and
  // detection - cheap enough to leave on, and it turns "editing one note
  // rewrote the region" from a discussion into a question a user's debug log
  // answers directly. That is how the commit-range bug in 717ad6f was found.
  //
  // One line per synthesis pass. Two ranges matter and they are easy to
  // confuse: `commit` is what actually replaces waveform, `render` is only
  // the context handed to the engine. Since D-239 the commit is the engine
  // block (the whole voiced phrase), so it may legitimately be much wider than
  // the dirty note; that is the rule, not a leak. A commit narrower than the
  // block would splice inside a sounding run.
  {
    const double framesToSeconds =
        static_cast<double>(hopSize) /
        static_cast<double>(std::max(1, audioData.sampleRate));

    int dirtyNoteCount = 0;
    for (const auto &note : project->getNotes())
      if ((!note.isRest() || note.isDeleted()) && note.isDirty())
        ++dirtyNoteCount;

    juce::String commitText;
    int committedFrames = 0;
    for (const auto &range : commitFrameRanges) {
      commitText << "[" << range.start << "," << range.end << ") ";
      committedFrames += range.end - range.start;
    }
    if (commitText.isEmpty())
      commitText = "(none)";

    LOG(juce::String("synthesizeRegion: engine=") +
        synthesisEngineTypeToString(synthesisEngine) +
        "  noteAnchors=" + (hasDirtyNoteAnchors ? "yes" : "NO") +
        "  dirtyNotes=" + juce::String(dirtyNoteCount) +
        "  planBlock=" + (usePlanBlock ? "yes" : "no") +
        "  f0Dirty=[" + juce::String(f0DirtyStart) + "," +
        juce::String(f0DirtyEnd) + ")");
    LOG(juce::String("  dirty=[") + juce::String(rawDirtyStart) + "," +
        juce::String(rawDirtyEnd) + ")  cluster=[" +
        juce::String(editedClusters.startFrame) + "," +
        juce::String(editedClusters.endFrame) + ")  render=[" +
        juce::String(startFrame) + "," + juce::String(endFrame) + ") " +
        juce::String(static_cast<double>(endFrame - startFrame) *
                         framesToSeconds,
                     2) + "s");
    LOG(juce::String("  commit=") + commitText + " " +
        juce::String(static_cast<double>(committedFrames) * framesToSeconds,
                     2) + "s  (engine block, D-239)");
    if (enginePlan.size() > 1) {
      juce::String planText;
      for (const auto &block : enginePlan)
        planText << "[" << block.startFrame << "," << block.endFrame
                 << ")" << synthesisEngineTypeToString(block.engine) << " ";
      LOG(juce::String("  enginePlan=") +
          juce::String(static_cast<int>(enginePlan.size())) + " blocks: " +
          planText);
    }
#if PITCHNET_LOGGING_ENABLED
    // Wall clock of the whole render, including vocoder inference. The "s"
    // values above are AUDIO durations, not times.
    LOG(juce::String("  wall=") +
        juce::String(juce::Time::getMillisecondCounterHiRes() - renderStartMs,
                     1) +
        " ms");
#endif

#if PITCHNET_SYNTH_NOTE_DIAGNOSTICS
    // The inputs to the commit selection, per dirty note. Since D-239 the
    // commit unit is the block, so these notes only choose the block.
    const auto &allNotes = project->getNotes();
    for (size_t i = 0; i < allNotes.size(); ++i) {
      const auto &note = allNotes[i];
      if ((note.isRest() && !note.isDeleted()) || !note.isDirty())
        continue;
      LOG(juce::String("  dirtyNote[") + juce::String(static_cast<int>(i)) +
          "] cur=[" + juce::String(note.getStartFrame()) + "," +
          juce::String(note.getEndFrame()) + ")  src=[" +
          juce::String(note.getSrcStartFrame()) + "," +
          juce::String(note.getSrcEndFrame()) + ")  rendered=[" +
          juce::String(note.getRenderedStartFrame()) + "," +
          juce::String(note.getRenderedEndFrame()) + ")" +
          "  hasRenderedEdit=" + (note.hasRenderedEdit() ? "yes" : "no") +
          "  pendingTiming=" +
          (hasPendingTimingPositionChange(note) ? "YES" : "no") +
          "  neutral=" +
          (note.isNeutralForOriginalWaveform() ? "yes" : "no"));
    }
#endif
  }

  std::vector<float> blendMask = generateBlendMask(startFrame, endFrame, hopSize);

  // Timing edits cannot be mixed with pristine samples at their destination
  // positions: even an originally unvoiced/consonant frame has moved. Keep
  // the entire retimed note on the synthesized side of the blend.
  for (const auto &note : project->getNotes()) {
    if (note.isRest() || !hasTimingEdit(note))
      continue;
    int timingStart = std::min(note.getSrcStartFrame(), note.getStartFrame());
    int timingEnd = std::max(note.getSrcEndFrame(), note.getEndFrame());
    for (const auto &span : getPreservedTimingSpans(*project, note)) {
      timingStart = std::min(
          {timingStart, span.sourceStart, span.destinationStart});
      timingEnd =
          std::max({timingEnd, span.sourceEnd, span.destinationEnd});
    }
    const int first = std::max(startFrame, timingStart);
    const int last = std::min(endFrame, timingEnd);
    const int firstSample = (first - startFrame) * hopSize;
    const int lastSample = (last - startFrame) * hopSize;
    for (int sample = std::max(0, firstSample);
         sample < std::min(static_cast<int>(blendMask.size()), lastSample);
         ++sample)
      blendMask[static_cast<size_t>(sample)] = 1.0f;
  }

  // Early exit: if blend mask is all-zero, nothing to synthesize. D-299: una
  // lapida en el rango tiene que llegar al commit aunque su tramo sea sordo,
  // porque el silencio se aplica al final del pase.
  bool hasVoiced = std::any_of(blendMask.begin(), blendMask.end(),
                               [](float v) { return v > 0.0f; });
  bool hasDeletedInRange = false;
  for (const auto &note : project->getNotes()) {
    if (!note.isDeleted())
      continue;
    if (note.getEndFrame() > startFrame && note.getStartFrame() < endFrame) {
      hasDeletedInRange = true;
      break;
    }
  }
  if (!hasVoiced && !hasDeletedInRange) {
    project->clearDirtyForPass(passDirtyNotes, f0DirtyStart, f0DirtyEnd,
                               passF0Revision);
    if (onComplete)
      onComplete(true);
    return;
  }

  // Copy original waveform segment for blending
  const auto &origWaveform = audioData.originalWaveform.getNumSamples() > 0
                                 ? audioData.originalWaveform
                                 : audioData.waveform;
  int startSample = startFrame * hopSize;
  int numSynthSamples = (endFrame - startFrame) * hopSize;
  int totalOrigSamples = origWaveform.getNumSamples();

  std::vector<float> originalSegment(numSynthSamples, 0.0f);
  {
    const float *origPtr = origWaveform.getReadPointer(0);
    int copyLen = std::min(numSynthSamples,
                           std::max(0, totalOrigSamples - startSample));
    if (copyLen > 0 && startSample >= 0)
      std::copy(origPtr + startSample, origPtr + startSample + copyLen,
                originalSegment.begin());
  }

  // A render with several engine blocks (D-125) concatenates one render per
  // block. It starts from the original so a block that fails or comes back
  // short degrades to unedited audio instead of a hole, the same rule the
  // short-render guard below applies to a single engine.
  std::vector<float> multiBlockCombined;
  if (enginePlan.size() > 1)
    multiBlockCombined = originalSegment;

  // Preserve the audio attached outside a region's first/last pitched note as
  // immutable waveform patches. They are captured before the async render so
  // repeated edits and undo do not accumulate synthesis or splice artifacts.
  std::vector<AudioMovePatch> audioMovePatches;
  if (origWaveform.getNumChannels() > 0) {
    const float *origPtr = origWaveform.getReadPointer(0);
    std::vector<CommitFrameRange> clearFrameRanges;
    auto addClearFrameRange = [&](int start, int end) {
      start = std::clamp(start, 0, audioData.getNumFrames());
      end = std::clamp(end, start, audioData.getNumFrames());
      if (end > start)
        clearFrameRanges.push_back({start, end});
    };
    auto addClearPatch = [&](int startSample, int endSample,
                             bool releaseBefore, bool attackAfter) {
      startSample = std::clamp(startSample, 0, totalOrigSamples);
      endSample = std::clamp(endSample, startSample, totalOrigSamples);
      if (endSample <= startSample)
        return;

      AudioMovePatch patch;
      patch.clearStartSample = startSample;
      patch.clearEndSample = endSample;
      patch.releaseBeforeClear = releaseBefore;
      patch.attackAfterClear = attackAfter;
      audioMovePatches.push_back(std::move(patch));
    };

    for (const auto &note : project->getNotes()) {
      if (note.isRest())
        continue;

      const auto region = timingRegions::getSourceRegion(*project, note);

      // A region edge moving inward from its last rendered position vacates
      // that part of the composite. Compare against the rendered edge rather
      // than only the immutable source edge so extend-then-shorten sequences
      // clear the previous extension as well.
      //
      // The rendered bounds only describe the composite once the note has
      // actually been rendered (see hasPendingTimingPositionChange). Before
      // that they are a stale snapshot from note creation, and the note's
      // audio still sits at its source position. Trusting the snapshot made a
      // pitch-only edit on a region's first note clear the audio in front of
      // the region (e.g. a breath) whenever the snapshot lagged the note.
      const bool rendered = note.hasRenderedEdit();
      const int occupiedStart =
          rendered ? note.getRenderedStartFrame() : note.getSrcStartFrame();
      const int occupiedEnd =
          rendered ? note.getRenderedEndFrame() : note.getSrcEndFrame();
      if (note.isDirty() && timingRegions::isFirstNote(*project, note) &&
          note.getStartFrame() > occupiedStart) {
        const int renderedOffset = occupiedStart - note.getSrcStartFrame();
        const int destinationOffset =
            note.getStartFrame() - note.getSrcStartFrame();
        addClearFrameRange(region.start + renderedOffset,
                           region.start + destinationOffset);
      }
      if (note.isDirty() && timingRegions::isLastNote(*project, note) &&
          note.getEndFrame() < occupiedEnd) {
        const int destinationOffset =
            note.getEndFrame() - note.getSrcEndFrame();
        const int renderedOffset = occupiedEnd - note.getSrcEndFrame();
        addClearFrameRange(region.end + destinationOffset,
                           region.end + renderedOffset);
      }

      // Keep every currently vacated source interval clear. A later edit to an
      // adjacent region can otherwise blend immutable waveform samples back
      // into a gap created by an earlier timing edit.
      if (timingRegions::isFirstNote(*project, note) &&
          note.getStartFrame() > note.getSrcStartFrame()) {
        const int offset = note.getStartFrame() - note.getSrcStartFrame();
        addClearFrameRange(region.start, region.start + offset);
      }
      if (timingRegions::isLastNote(*project, note) &&
          note.getEndFrame() < note.getSrcEndFrame()) {
        const int offset = note.getEndFrame() - note.getSrcEndFrame();
        addClearFrameRange(region.end + offset, region.end);
      }

      if (!note.isDirty() || !hasTimingEdit(note))
        continue;

      for (const auto &span : getPreservedTimingSpans(*project, note)) {
        const int sourceStartSample = span.sourceStart * hopSize;
        const int sourceEndSample = span.sourceEnd * hopSize;
        const int destinationStartSample = span.destinationStart * hopSize;
        const int sampleCount = sourceEndSample - sourceStartSample;
        if (sampleCount <= 0 || sourceStartSample < 0 ||
            sourceEndSample > totalOrigSamples || destinationStartSample < 0 ||
            destinationStartSample + sampleCount > totalOrigSamples)
          continue;

        AudioMovePatch patch;
        patch.destinationStartSample = destinationStartSample;
        patch.samples.assign(origPtr + sourceStartSample,
                             origPtr + sourceEndSample);
        audioMovePatches.push_back(std::move(patch));
      }
    }

    // Merge overlapping clear requests, then remove any interval occupied by
    // the current region layout. This lets an adjacent region extend into a
    // previously vacated area while the remainder of the gap stays silent.
    std::sort(clearFrameRanges.begin(), clearFrameRanges.end(),
              [](const CommitFrameRange &a, const CommitFrameRange &b) {
                return a.start < b.start ||
                       (a.start == b.start && a.end < b.end);
              });
    std::vector<CommitFrameRange> mergedClearRanges;
    for (const auto &range : clearFrameRanges) {
      if (mergedClearRanges.empty() ||
          range.start > mergedClearRanges.back().end) {
        mergedClearRanges.push_back(range);
      } else {
        mergedClearRanges.back().end =
            std::max(mergedClearRanges.back().end, range.end);
      }
    }

    std::vector<CommitFrameRange> occupiedRegionRanges;
    for (int index = 0; index < timingRegions::regionCount(*project); ++index) {
      const auto region = timingRegions::regionAt(*project, index);
      const int currentStart =
          static_cast<int>(std::lround(timingRegions::visualStart(*project,
                                                                  region)));
      const int currentEnd =
          static_cast<int>(std::lround(timingRegions::visualEnd(*project,
                                                                region)));
      if (currentEnd > currentStart)
        occupiedRegionRanges.push_back({currentStart, currentEnd});
    }
    std::sort(occupiedRegionRanges.begin(), occupiedRegionRanges.end(),
              [](const CommitFrameRange &a, const CommitFrameRange &b) {
                return a.start < b.start;
              });

    std::vector<CommitFrameRange> unoccupiedClearRanges;
    for (const auto &clearRange : mergedClearRanges) {
      int cursor = clearRange.start;
      for (const auto &occupied : occupiedRegionRanges) {
        if (occupied.end <= cursor)
          continue;
        if (occupied.start >= clearRange.end)
          break;
        if (occupied.start > cursor)
          unoccupiedClearRanges.push_back(
              {cursor, std::min(occupied.start, clearRange.end)});
        cursor = std::max(cursor, occupied.end);
        if (cursor >= clearRange.end)
          break;
      }
      if (cursor < clearRange.end)
        unoccupiedClearRanges.push_back({cursor, clearRange.end});
    }

    // If a vacated interval lies between two current regions, clear the whole
    // current gap. The release and attack are then placed inside the adjacent
    // regions instead of leaving fade remnants in the gap itself.
    std::vector<CommitFrameRange> currentGapRanges;
    for (const auto &range : unoccupiedClearRanges) {
      CommitFrameRange gap = range;
      bool hasLeftRegion = false;
      bool hasRightRegion = false;
      for (const auto &occupied : occupiedRegionRanges) {
        if (occupied.end <= range.start) {
          gap.start = occupied.end;
          hasLeftRegion = true;
          continue;
        }
        if (occupied.start >= range.end) {
          gap.end = occupied.start;
          hasRightRegion = true;
          break;
        }
      }
      if (!hasLeftRegion)
        gap.start = range.start;
      if (!hasRightRegion)
        gap.end = range.end;
      if (gap.end > gap.start)
        currentGapRanges.push_back(gap);
    }
    std::sort(currentGapRanges.begin(), currentGapRanges.end(),
              [](const CommitFrameRange &a, const CommitFrameRange &b) {
                return a.start < b.start ||
                       (a.start == b.start && a.end < b.end);
              });
    std::vector<CommitFrameRange> mergedGapRanges;
    for (const auto &range : currentGapRanges) {
      if (mergedGapRanges.empty() || range.start > mergedGapRanges.back().end)
        mergedGapRanges.push_back(range);
      else
        mergedGapRanges.back().end =
            std::max(mergedGapRanges.back().end, range.end);
    }

    for (const auto &gap : mergedGapRanges) {
      const bool releaseBefore = std::any_of(
          occupiedRegionRanges.begin(), occupiedRegionRanges.end(),
          [&](const CommitFrameRange &occupied) {
            return occupied.end == gap.start;
          });
      const bool attackAfter = std::any_of(
          occupiedRegionRanges.begin(), occupiedRegionRanges.end(),
          [&](const CommitFrameRange &occupied) {
            return occupied.start == gap.end;
          });
      addClearPatch(gap.start * hopSize, gap.end * hopSize, releaseBefore,
                    attackAfter);
    }
  }

  std::vector<float> adjustedF0Range =
      project->getAdjustedF0ForRange(startFrame, endFrame);
  applyPreservedTimingToF0(*project, startFrame, endFrame, adjustedF0Range);

  if (adjustedF0Range.empty()) {
    if (onComplete)
      onComplete(false);
    return;
  }

  // Snapshot controls before dispatch: workers must not read live note edits.
  std::vector<float> formantShifts(endFrame - startFrame, project->getFormantShift());
  for (const auto& note : project->getNotes()) {
    if (note.isRest()) continue;
    for (int frame = std::max(startFrame, note.getStartFrame());
         frame < std::min(endFrame, note.getEndFrame()); ++frame)
      formantShifts[frame - startFrame] += note.getFormantShift();
  }
  const auto formantF0 = adjustedF0Range;
  const int formantSampleRate = audioData.sampleRate;
  const bool hasGlobalFormant = std::abs(project->getFormantShift()) > 0.001f;

  // 0.6.0: si el pase toca una nota con edicion de tiempo, la fuente alineada
  // se construye en segundo plano con Rubber Band R3. Los pasos clasicos de
  // mel/curvas de abajo se conservan intactos para los pases sin tiempo.
  bool hasTimingStage = false;
  TimingStagePlan timingPlan;
  {
    const auto &timingSourceBuffer =
        audioData.originalWaveform.getNumSamples() > 0
            ? audioData.originalWaveform
            : audioData.waveform;
    const int totalSourceSamples = timingSourceBuffer.getNumSamples();
    for (const auto &note : project->getNotes())
    {
      if (note.isRest() || !hasTimingEdit(note))
        continue;
      const int srcStart = note.getSrcStartFrame();
      const int srcEnd = note.getSrcEndFrame();
      const int dstStart = note.getStartFrame();
      const int dstEnd = note.getEndFrame();
      if (srcEnd > srcStart && dstEnd > dstStart)
        timingPlan.jobs.push_back({srcStart, srcEnd, dstStart, dstEnd});
      timingPlan.affectedIntervals.emplace_back(
          std::min(srcStart, dstStart), std::max(srcEnd, dstEnd));
      for (const auto &span : getPreservedTimingSpans(*project, note))
        timingPlan.affectedIntervals.emplace_back(
            std::min(span.sourceStart, span.destinationStart),
            std::max(span.sourceEnd, span.destinationEnd));
    }
  }
  if (!timingPlan.jobs.empty())
  {
    timingPlan.affectedIntervals =
        mergeTimingIntervals(std::move(timingPlan.affectedIntervals));
    for (const auto &interval : timingPlan.affectedIntervals)
    {
      if (interval.first < endFrame && interval.second > startFrame)
      {
        hasTimingStage = true;
        break;
      }
    }
  }

  if (hasTimingStage)
  {
    const auto &timingSourceBuffer =
        audioData.originalWaveform.getNumSamples() > 0
            ? audioData.originalWaveform
            : audioData.waveform;
    const int totalSourceSamples = timingSourceBuffer.getNumSamples();
    const int alignedStart =
        std::max(0, startFrame - kTimingContextFrames);
    const int alignedEnd = std::min(
        static_cast<int>(audioData.melSpectrogram.size()),
        std::min((totalSourceSamples + hopSize - 1) / hopSize,
                 endFrame + kTimingContextFrames));
    timingPlan.alignedStartFrame = alignedStart;
    timingPlan.alignedEndFrame = std::max(alignedStart, alignedEnd);
    timingPlan.renderStartFrame = startFrame;
    timingPlan.renderEndFrame = endFrame;
    timingPlan.hopSize = hopSize;
    timingPlan.sampleRate = audioData.sampleRate;
    timingPlan.originalTotalSamples = totalSourceSamples;
    timingPlan.sourceFrameMap =
        buildSourceFrameMap(alignedStart, timingPlan.alignedEndFrame);
    timingPlan.denseF0 = audioData.denseF0.empty() ? audioData.f0
                                                   : audioData.denseF0;
    timingPlan.voiced.resize(audioData.voicedMask.size());
    for (size_t i = 0; i < audioData.voicedMask.size(); ++i)
      timingPlan.voiced[i] = audioData.voicedMask[i] ? 1 : 0;
    timingPlan.targetF0 = adjustedF0Range;
    timingPlan.needsDsp = needsDsp;
    timingPlan.needsVocoder = needsVocoder;
    bool hasFormantEdit = hasGlobalFormant;
    for (float shift : formantShifts)
      if (std::abs(shift) > 0.0001f)
      {
        hasFormantEdit = true;
        break;
      }
    bool hasPitchEdit =
        std::abs(project->getGlobalPitchOffset()) > 0.0001f;
    for (const auto &note : project->getNotes())
    {
      if (note.isRest() || note.getEndFrame() <= startFrame ||
          note.getStartFrame() >= endFrame)
        continue;
      if (std::abs(note.getPitchOffset()) > 0.001f ||
          note.hasBakedDeltaPitch() || note.hasPencilFrames() ||
          std::abs(note.getRenderMidiNote() - note.getOriginalMidiNote()) >
              0.001f ||
          std::abs(note.getTilt()) > 0.001f ||
          std::abs(note.getTiltFineLeft()) > 0.001f ||
          std::abs(note.getTiltFineRight()) > 0.001f ||
          std::abs(note.getVibrato() - 1.0f) > 0.001f ||
          std::abs(note.getPitchDrift() - 1.0f) > 0.001f ||
          std::abs(note.getDeltaScale() - 1.0f) > 0.001f ||
          std::abs(note.getDeltaOffset()) > 0.001f ||
          note.getSmoothLeftFrames() > 0 || note.getSmoothRightFrames() > 0 ||
          note.getTransitionOutMs() > 0)
      {
        hasPitchEdit = true;
        break;
      }
    }
    timingPlan.requiresPitchEngine = hasFormantEdit || hasPitchEdit;
    if (needsVocoder)
      timingPlan.baseMelRange.assign(
          audioData.melSpectrogram.begin() + startFrame,
          audioData.melSpectrogram.begin() + endFrame);

    int minSample = std::numeric_limits<int>::max();
    int maxSample = std::numeric_limits<int>::min();
    auto includeSampleRange = [&](long long from, long long to) {
      from = std::clamp<long long>(from, 0, totalSourceSamples);
      to = std::clamp<long long>(to, 0, totalSourceSamples);
      if (to < from)
        return;
      minSample = std::min(minSample, static_cast<int>(from));
      maxSample = std::max(maxSample, static_cast<int>(to));
    };
    for (double sourceFrame : timingPlan.sourceFrameMap)
    {
      if (!std::isfinite(sourceFrame))
        continue;
      const long long sample = std::llround(sourceFrame * hopSize);
      includeSampleRange(sample - hopSize, sample + 2LL * hopSize + 2);
    }
    for (const auto &job : timingPlan.jobs)
      includeSampleRange(1LL * job.srcStartFrame * hopSize -
                             kTimingStretchContextSamples,
                         1LL * job.srcEndFrame * hopSize +
                             kTimingStretchContextSamples);
    if (totalSourceSamples > 0 && minSample < maxSample &&
        timingSourceBuffer.getNumChannels() > 0)
    {
      timingPlan.sourceSliceStart = minSample;
      const float *sourcePtr = timingSourceBuffer.getReadPointer(0);
      timingPlan.sourceSlice.assign(sourcePtr + minSample,
                                    sourcePtr + maxSample);
    }
    else
    {
      hasTimingStage = false;
    }
  }

  // Mel is the neural vocoder's input and is not cheap to copy, so a render
  // with no vocoder block skips building it entirely.
  std::vector<std::vector<float>> melRange;
  DspSynthesisRequest dspRequest;
  if (!hasTimingStage) {
  if (needsVocoder) {
    melRange.assign(audioData.melSpectrogram.begin() + startFrame,
                    audioData.melSpectrogram.begin() + endFrame);
    applyNoteTimingToMel(*project, startFrame, endFrame, melRange);

    if (melRange.empty()) {
      if (onComplete)
        onComplete(false);
      return;
    }
  }

  // PSOLA's two input curves: where each output frame reads from in the
  // original audio, and how far its pitch has to move once it gets there.
  // Built here on the message thread while the project is stable.
  if (needsDsp) {
    const auto sourceFrameMap = buildSourceFrameMap(startFrame, endFrame);
    auto pitchRatio =
        buildPitchRatioCurve(startFrame, endFrame, sourceFrameMap, adjustedF0Range);

    if (sourceFrameMap.empty() || pitchRatio.empty()) {
      if (onComplete)
        onComplete(false);
      return;
    }

    // Copy only the span the curves actually reach, plus a window of context
    // on each side, rather than the whole track on every keystroke.
    double minSourceFrame = sourceFrameMap.front();
    double maxSourceFrame = sourceFrameMap.front();
    for (double frame : sourceFrameMap) {
      minSourceFrame = std::min(minSourceFrame, frame);
      maxSourceFrame = std::max(maxSourceFrame, frame);
    }

    // Enough margin for the widest grain PSOLA can ask for at the lowest
    // pitch it will track, plus room for the mark search either side.
    const int context = 4096;
    const int totalSourceSamples = origWaveform.getNumSamples();
    const int sourceStart = std::clamp(
        static_cast<int>(std::floor(minSourceFrame)) * hopSize - context, 0,
        std::max(0, totalSourceSamples));
    const int sourceEnd = std::clamp(
        (static_cast<int>(std::ceil(maxSourceFrame)) + 1) * hopSize + context, 0,
        totalSourceSamples);

    if (sourceEnd <= sourceStart || origWaveform.getNumChannels() <= 0) {
      if (onComplete)
        onComplete(false);
      return;
    }

    const float *sourcePtr = origWaveform.getReadPointer(0);
    dspRequest.source.assign(sourcePtr + sourceStart, sourcePtr + sourceEnd);
    dspRequest.sourceStartSample = sourceStart;
    dspRequest.sourceFrame = sourceFrameMap;
    dspRequest.pitchRatio = std::move(pitchRatio);
    dspRequest.hopSize = hopSize;
    dspRequest.numOutputFrames = endFrame - startFrame;
    dspRequest.sampleRate = audioData.sampleRate;

    // PSOLA places one grain per pitch period, so it needs the original pitch
    // itself rather than only the ratio, and the voiced mask to know where a
    // period is meaningful at all. Absolute frame indexing, so a retimed note
    // reading outside the range still resolves.
    dspRequest.sourceF0 =
        audioData.denseF0.empty() ? audioData.f0 : audioData.denseF0;
    dspRequest.sourceVoiced.resize(audioData.voicedMask.size());
    for (size_t frame = 0; frame < audioData.voicedMask.size(); ++frame)
      dspRequest.sourceVoiced[frame] =
          audioData.voicedMask[frame] ? uint8_t{1} : uint8_t{0};
  }

#if PITCHNET_LOGGING_ENABLED
  if (needsDsp) {
    // I-9 (D-101): el objetivo que recibe el motor. Los cents de la nota y los
    // del ratio en su frame medio dicen donde se pierde el tono: si difieren,
    // el fallo esta en la curva objetivo, no en el motor.
    const auto &srcF0 =
        audioData.denseF0.empty() ? audioData.f0 : audioData.denseF0;
    float ratioMin = 1.0f, ratioMax = 1.0f;
    for (float r : dspRequest.pitchRatio) {
      ratioMin = std::min(ratioMin, r);
      ratioMax = std::max(ratioMax, r);
    }
    LOG(juce::String("dspRequest: engine=") +
        synthesisEngineTypeToString(synthesisEngine) + " frames=[" +
        juce::String(startFrame) + "," + juce::String(endFrame) + ") hop=" +
        juce::String(hopSize) + " sr=" + juce::String(audioData.sampleRate) +
        " src0=" + juce::String(dspRequest.sourceStartSample) + " src=" +
        juce::String(static_cast<int>(dspRequest.source.size())) + " ratio=[" +
        juce::String(ratioMin, 4) + "," + juce::String(ratioMax, 4) +
        "] globalOffset=" + juce::String(project->getGlobalPitchOffset(), 3));
    for (const auto &note : project->getNotes()) {
      if (note.getEndFrame() <= startFrame || note.getStartFrame() >= endFrame)
        continue;
      const int mid = std::clamp((note.getStartFrame() + note.getEndFrame()) / 2,
                                 startFrame, endFrame - 1);
      const int local = mid - note.getStartFrame();
      const auto &active = note.getActiveDeltaPitch();
      const float activeDelta =
          (local >= 0 && local < static_cast<int>(active.size()))
              ? active[static_cast<size_t>(local)]
              : 0.0f;
      const float adj =
          mid - startFrame < static_cast<int>(adjustedF0Range.size())
              ? adjustedF0Range[static_cast<size_t>(mid - startFrame)]
              : 0.0f;
      const float src = mid < static_cast<int>(srcF0.size())
                            ? srcF0[static_cast<size_t>(mid)]
                            : 0.0f;
      const float ratio =
          mid - startFrame < static_cast<int>(dspRequest.pitchRatio.size())
              ? dspRequest.pitchRatio[static_cast<size_t>(mid - startFrame)]
              : 1.0f;
      const float cents = ratio > 0.0f ? 1200.0f * std::log2(ratio) : 0.0f;
      LOG(juce::String("dspRequest: nota [") +
          juce::String(note.getStartFrame()) + "," +
          juce::String(note.getEndFrame()) + ") midi=" +
          juce::String(note.getMidiNote(), 3) + " lastNonMacro=" +
          juce::String(note.getLastNonMacroMidiNote(), 3) + " orig=" +
          juce::String(note.getOriginalMidiNote(), 3) + " offset=" +
          juce::String(note.getPitchOffset(), 3) + " activeDelta=" +
          juce::String(activeDelta, 4) + " | frame " + juce::String(mid) +
          ": adjF0=" + juce::String(adj, 2) + " srcF0=" +
          juce::String(src, 2) + " ratio=" + juce::String(ratio, 4) + " (" +
          juce::String(cents, 1) + " c)");
    }
  }
#endif
  } // !hasTimingStage: preparacion clasica (sin ediciones de tiempo)

  if (onProgress)
    onProgress(TR("progress.synthesizing"));

  // Cancel previous job
  if (cancelFlag)
    cancelFlag->store(true);
  cancelFlag = std::make_shared<std::atomic<bool>>(false);
  uint64_t currentJobId = ++jobId;
  isBusy = true;

  int capturedStartFrame = startFrame;
  int capturedEndFrame = endFrame;
  const size_t capturedNoteCount = project->getNotes().size();
  auto capturedCancelFlag = cancelFlag;
  auto capturedProject = project;


  // Everything past the render is engine-agnostic: both paths hand back the
  // same span of samples and share this callback verbatim. 0.6.0 lo guarda en
  // un shared_ptr porque el lanzamiento puede venir del hilo de R3 o del motor.
  auto onRendered = std::make_shared<std::function<void(std::vector<float>)>>(
      [this, capturedCancelFlag, capturedProject, capturedStartFrame,
       capturedEndFrame, hopSize, currentJobId, onComplete,
       formantShifts, formantF0, formantSampleRate, hasGlobalFormant,
       hasDirtyNoteAnchors, f0DirtyStart, f0DirtyEnd,
       capturedNoteCount, passDirtyNotes, passF0Revision,
       commitFrameRanges = std::move(commitFrameRanges),
       blendMask = std::move(blendMask),
       originalSegment = std::move(originalSegment),
       audioMovePatches = std::move(audioMovePatches)](
          std::vector<float> synthesizedAudio) {
        if (currentJobId != jobId.load())
          return;
        if (capturedCancelFlag->load()) {
          isBusy = false;
          if (onComplete)
            onComplete(false);
          return;
        }
        if (synthesizedAudio.empty()) {
          isBusy = false;
          if (onComplete)
            onComplete(false);
          return;
        }

        std::thread([this, capturedCancelFlag, capturedProject,
                     capturedStartFrame, capturedEndFrame, hopSize,
                     currentJobId, onComplete, hasDirtyNoteAnchors,
                     f0DirtyStart, f0DirtyEnd, capturedNoteCount,
                     passDirtyNotes, passF0Revision,
                     commitFrameRanges, blendMask, originalSegment,
                     audioMovePatches, formantShifts, formantF0, formantSampleRate, hasGlobalFormant,
                     synthesizedAudio = std::move(synthesizedAudio)]() mutable {
          if (currentJobId != jobId.load())
            return;
          if (capturedCancelFlag->load()) {
            isBusy = false;
            if (onComplete)
              juce::MessageManager::callAsync(
                  [onComplete]() { onComplete(false); });
            return;
          }

          auto &audioData = capturedProject->getAudioData();
          if (capturedProject->getNotes().size() != capturedNoteCount) {
            isBusy = false;
            if (onComplete)
              juce::MessageManager::callAsync(
                  [onComplete]() { onComplete(false); });
            return;
          }
          int totalSamples = audioData.waveform.getNumSamples();
          int startSample = capturedStartFrame * hopSize;
          int expectedSamples =
              (capturedEndFrame - capturedStartFrame) * hopSize;

          if (expectedSamples <= 0) {
            isBusy = false;
            if (onComplete)
              juce::MessageManager::callAsync(
                  [onComplete]() { onComplete(false); });
            return;
          }

          // Back a short render with the original, never with silence.
          //
          // A render that returns fewer samples than the frame count asks for
          // used to be zero-filled to length. Those samples land where the
          // blend mask reads 1.0 - fully synthesized - so the hole is
          // committed with no fade on either side and reads as a dropout.
          // Continuing with the original samples degrades to leaving that
          // stretch unedited, which is what the blend already does for every
          // unvoiced frame. The short fade keeps the handover from being a
          // step in its own right.
          //
          // Whether this ever fires is unknown, hence the log line: if the
          // model is truncating, that is worth finding out from a user's
          // debug log rather than by inference.
          {
            const size_t target = static_cast<size_t>(expectedSamples);
            const size_t rendered = std::min(synthesizedAudio.size(), target);
            if (rendered < target) {
              LOG("IncrementalSynthesizer: short render, " +
                  juce::String(static_cast<int>(rendered)) + " of " +
                  juce::String(expectedSamples) +
                  " samples; padding from original");
            }
            synthesizedAudio.resize(target, 0.0f);
            for (size_t i = rendered; i < target; ++i)
              synthesizedAudio[i] =
                  i < originalSegment.size() ? originalSegment[i] : 0.0f;

            const size_t fade = std::min<size_t>(128, rendered);
            if (rendered < target && fade > 0) {
              for (size_t i = rendered - fade; i < rendered; ++i) {
                if (i >= originalSegment.size())
                  break;
                const float t = static_cast<float>(i - (rendered - fade)) /
                                static_cast<float>(fade);
                synthesizedAudio[i] +=
                    t * (originalSegment[i] - synthesizedAudio[i]);
              }
            }
          }

          if (!formant::process(synthesizedAudio, formantShifts, formantF0,
                                hopSize, formantSampleRate, capturedCancelFlag.get())) {
            if (currentJobId == jobId.load()) {
              isBusy = false;
              if (onComplete)
                juce::MessageManager::callAsync([onComplete]() { onComplete(false); });
            }
            return;
          }

          int samplesToWrite =
              std::min(expectedSamples, totalSamples - startSample);
          if (samplesToWrite <= 0) {
            isBusy = false;
            if (onComplete)
              juce::MessageManager::callAsync(
                  [onComplete]() { onComplete(false); });
            return;
          }

          // Build blended target from model/original.
          std::vector<float> targetSegment(samplesToWrite, 0.0f);
          for (int i = 0; i < samplesToWrite; ++i) {
            const float b =
                (i < static_cast<int>(blendMask.size())) ? blendMask[i] : 0.0f;
            const float synth = synthesizedAudio[static_cast<size_t>(i)];
            const float orig = originalSegment[static_cast<size_t>(i)];
            targetSegment[static_cast<size_t>(i)] =
                b * synth + (1.0f - b) * orig;
          }

          // Use the same gain envelope as direct amplitude edits.
          // D-245: una nota silenciada usa el mismo camino con ganancia 0, asi
          // que el fade de NoteGainCurve evita el clic del corte.
          std::vector<NoteGainCurve::Region> gainRegions;
          for (const auto& note : capturedProject->getNotes())
            if (!note.isRest())
              gainRegions.push_back({note.getStartFrame() * hopSize,
                                     note.getEndFrame() * hopSize,
                                     note.isMuted() ? NoteGainCurve::kMuteDb
                                                    : note.getVolumeDb()});
          const auto sampleGain = NoteGainCurve::build(
              gainRegions, startSample, samplesToWrite,
              audioData.waveform.getNumSamples(), hopSize);

          // 0.3.12: per-note gain fades, multiplied after volume/mute so both
          // amplitude edits compose. Notes without fades keep gain 1.
          std::vector<NoteFadeEnvelope::Region> fadeRegions;
          for (const auto& note : capturedProject->getNotes())
            if (!note.isRest() &&
                (note.getFadeInFrames() > 0 || note.getFadeOutFrames() > 0))
              fadeRegions.push_back(
                  {note.getStartFrame() * hopSize,
                   note.getEndFrame() * hopSize, note.getFadeInFrames(),
                   note.getFadeOutFrames(), note.getFadeInCurve(),
                   note.getFadeOutCurve()});
          const auto fadeGain = NoteFadeEnvelope::build(
              fadeRegions, startSample, samplesToWrite,
              audioData.waveform.getNumSamples(), hopSize);

          for (int i = 0; i < samplesToWrite; ++i) {
            targetSegment[static_cast<size_t>(i)] *=
                sampleGain[static_cast<size_t>(i)];
            if (!fadeGain.empty())
              targetSegment[static_cast<size_t>(i)] *=
                  fadeGain[static_cast<size_t>(i)];
          }

          // A neutral dirty note is an explicit reset: its body must be the
          // pristine source, not a vocoder round-trip at neutral pitch.
          //
          // Consecutive neutral notes form one contiguous reset span. Fading
          // at every internal note boundary crossfaded the synthesized pass
          // against the original, and those two match in energy but not in
          // phase, so the blend cancels instead of smoothing - no fade length
          // avoids that. Inside a span there is nothing to smooth between,
          // since both sides are the same source audio, so the span is copied
          // wholesale. Only its outer edges, where it meets genuinely edited
          // audio, need a transition, and those are placed where the two
          // signals agree best rather than on the note boundary.
          constexpr int kResetFadeHalfSamples = 256;
          constexpr int kResetSpliceSearchRadiusSamples = 128;

          struct ResetSpan {
            int startSample;
            int endSample;
          };
          std::vector<ResetSpan> resetSpans;
          if (!hasGlobalFormant) {
            // Notes are not guaranteed to be in frame order, so collect and
            // sort before looking for contiguity.
            std::vector<std::pair<int, int>> neutralFrameRanges;
            // Tarea B (2026-11-22): la cola que sigue a una nota neutral
            // tambien es fuente. El detector suele terminar la nota antes de
            // que acabe el material (decaimiento) y esa cola se re-sintetizaba:
            // restablecer dejaba la cola distinta de la fuente (medido
            // 0,048508478 en REAPER; 0,272575378 en el fixture). El tramo
            // neutral se extiende hasta la siguiente nota (o el final del pase):
            // el guardia `editedAudioNear` sigue recortando contra notas
            // editadas.
            const auto &allNotes = capturedProject->getNotes();
            for (const auto &note : allNotes) {
              if (!capturedProject->shouldResetNeutralNoteToOriginal(note))
                continue;
              int neutralEnd = note.getEndFrame();
              int nextNoteStart = capturedStartFrame + samplesToWrite / hopSize;
              for (const auto &other : allNotes) {
                if (other.isRest() || &other == &note)
                  continue;
                if (other.getStartFrame() >= note.getEndFrame())
                  nextNoteStart = std::min(nextNoteStart,
                                            other.getStartFrame());
              }
              neutralEnd = std::max(neutralEnd, nextNoteStart);
              neutralFrameRanges.emplace_back(note.getStartFrame(), neutralEnd);
            }
            std::sort(neutralFrameRanges.begin(), neutralFrameRanges.end());

            int spanStartFrame = -1;
            int spanEndFrame = -1;
            auto flushSpan = [&]() {
              if (spanStartFrame < 0)
                return;
              const int first =
                  std::max(0, (spanStartFrame - capturedStartFrame) * hopSize);
              const int last =
                  std::min(samplesToWrite,
                           (spanEndFrame - capturedStartFrame) * hopSize);
              if (last > first)
                resetSpans.push_back({first, last});
              spanStartFrame = -1;
              spanEndFrame = -1;
            };
            for (const auto &range : neutralFrameRanges) {
              // Only exactly contiguous notes join a span. Any gap - a rest,
              // or an edited note between two neutral ones - ends it, so the
              // restore is never silently widened past what it covered before.
              if (spanStartFrame >= 0 && range.first == spanEndFrame) {
                spanEndFrame = std::max(spanEndFrame, range.second);
              } else {
                flushSpan();
                spanStartFrame = range.first;
                spanEndFrame = range.second;
              }
            }
            flushSpan();
          }

          auto resetSmoothstep = [](float t) {
            t = std::clamp(t, 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
          };

          for (size_t spanIndex = 0; spanIndex < resetSpans.size();
               ++spanIndex) {
            const auto &span = resetSpans[spanIndex];
            const int bodySamples = span.endSample - span.startSample;
            if (bodySamples <= 0)
              continue;

            const int fadeHalf =
                std::min(kResetFadeHalfSamples, std::max(1, bodySamples / 4));
            const int searchRadius =
                std::min(kResetSpliceSearchRadiusSamples,
                         std::max(0, bodySamples / 2 - fadeHalf));
            const bool fadeLeft = span.startSample > 0;
            const bool fadeRight = span.endSample < samplesToWrite;

            const int leftCenter =
                fadeLeft ? findBestCommitSpliceCenter(
                               originalSegment.data(), targetSegment,
                               span.startSample, searchRadius, fadeHalf)
                         : span.startSample;
            const int rightCenter =
                fadeRight ? findBestCommitSpliceCenter(
                                originalSegment.data(), targetSegment,
                                span.endSample, searchRadius, fadeHalf)
                          : span.endSample;

            // A fade needs room outside the span, so keep it from reaching
            // into a neighbouring span and blending the same samples twice.
            const int previousEnd =
                spanIndex > 0 ? resetSpans[spanIndex - 1].endSample : 0;
            const int nextStart = spanIndex + 1 < resetSpans.size()
                                      ? resetSpans[spanIndex + 1].startSample
                                      : samplesToWrite;
            const int firstSample = std::max(
                {0, previousEnd,
                 fadeLeft ? leftCenter - fadeHalf : span.startSample});
            const int lastSample = std::min(
                {samplesToWrite, nextStart,
                 fadeRight ? rightCenter + fadeHalf : span.endSample});

            for (int sample = firstSample; sample < lastSample; ++sample) {
              float leftBlend = 1.0f;
              if (fadeLeft && sample < leftCenter + fadeHalf)
                leftBlend = resetSmoothstep(
                    static_cast<float>(sample - (leftCenter - fadeHalf)) /
                    static_cast<float>(2 * fadeHalf));

              float rightBlend = 1.0f;
              if (fadeRight && sample >= rightCenter - fadeHalf)
                rightBlend = resetSmoothstep(
                    static_cast<float>((rightCenter + fadeHalf) - sample) /
                    static_cast<float>(2 * fadeHalf));

              const float blend = std::min(leftBlend, rightBlend);
              const auto index = static_cast<size_t>(sample);
              targetSegment[index] +=
                  blend * (originalSegment[index] - targetSegment[index]);
            }
          }

          // Commit only the block. The fade sits at the block edges, which are
          // silences (D-129) or the render padding. 384 samples half (≈8 ms at
          // 48 kHz) keeps the whole 16 ms fade inside the smallest silence the
          // block rule accepts (20 ms), so it never reaches sounding material.
          constexpr int kCommitFadeHalfSamples = 384;
          constexpr int kSpliceSearchRadiusSamples = 128;
          std::vector<float> commitMask(static_cast<size_t>(samplesToWrite),
                                        0.0f);
          const float *existingSamples =
              audioData.waveform.getReadPointer(0, startSample);
          auto smoothstep = [](float t) {
            t = std::clamp(t, 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
          };
          for (const auto &range : commitFrameRanges) {
            const int bodyStart =
                (range.start - capturedStartFrame) * hopSize;
            const int bodyEnd = (range.end - capturedStartFrame) * hopSize;
            const int bodySamples = bodyEnd - bodyStart;
            if (bodySamples <= 0)
              continue;

            // Quarter of the body rather than a half: the fade is centred on
            // a searched point, not on the boundary, so it needs room to be
            // displaced into without colliding with the fade at the far end.
            const int fadeHalf =
                std::min(kCommitFadeHalfSamples,
                         std::max(1, bodySamples / 4));
            const bool fadeLeft = range.start > 0;
            const bool fadeRight = range.end * hopSize < totalSamples;
            const int nonOverlappingSearchRadius =
                std::max(0, bodySamples / 2 - fadeHalf);
            const int searchRadius =
                std::min(kSpliceSearchRadiusSamples, nonOverlappingSearchRadius);
            const int leftCenter = fadeLeft
                                       ? findBestCommitSpliceCenter(
                                             existingSamples, targetSegment,
                                             bodyStart, searchRadius, fadeHalf)
                                       : bodyStart;
            const int rightCenter = fadeRight
                                        ? findBestCommitSpliceCenter(
                                              existingSamples, targetSegment,
                                              bodyEnd, searchRadius, fadeHalf)
                                        : bodyEnd;
            const int leftFadeStart = leftCenter - fadeHalf;
            const int leftFadeEnd = leftCenter + fadeHalf;
            const int rightFadeStart = rightCenter - fadeHalf;
            const int rightFadeEnd = rightCenter + fadeHalf;
            const int firstSample =
                std::max(0, fadeLeft ? leftFadeStart : bodyStart);
            const int lastSample = std::min(
                samplesToWrite, fadeRight ? rightFadeEnd : bodyEnd);

            for (int sample = firstSample; sample < lastSample; ++sample) {
              float leftBlend = 1.0f;
              if (fadeLeft && sample < leftFadeEnd)
                leftBlend = smoothstep(
                    static_cast<float>(sample - leftFadeStart) /
                    static_cast<float>(2 * fadeHalf));

              float rightBlend = 1.0f;
              if (fadeRight && sample >= rightFadeStart)
                rightBlend = smoothstep(
                    static_cast<float>(rightFadeEnd - sample) /
                    static_cast<float>(2 * fadeHalf));

              const float blend = std::min(leftBlend, rightBlend);
              auto &mask = commitMask[static_cast<size_t>(sample)];
              mask = std::max(mask, blend);
            }
          }

          for (int channel = 0; channel < audioData.waveform.getNumChannels();
               ++channel) {
            auto *destination =
                audioData.waveform.getWritePointer(channel, startSample);
            for (int sample = 0; sample < samplesToWrite; ++sample) {
              const float blend = commitMask[static_cast<size_t>(sample)];
              if (blend <= 0.0f)
                continue;
              const float current = destination[sample];
              const float rendered = targetSegment[static_cast<size_t>(sample)];
              destination[sample] = current + blend * (rendered - current);
            }
          }

          // Exact restore next to unedited audio.
          //
          // Reverting a note (undo or Restore) copies the original into its
          // body, but the splices above still crossfade each edge between the
          // original, this pass's render and whatever the composite already
          // held - which includes the reverted edit's own earlier crossfade.
          // So a revert never gave back the original around the edges, and
          // every edit/revert cycle left slightly different audio there (up to
          // -21 dBFS in an A/B of two identical edit/undo exports).
          //
          // Where no edited audio is nearby, the composite around the note
          // should simply be the original, so copy it sample for sample over
          // the note and past each such edge far enough to cover any earlier
          // splice. A straight copy, not a blend: blending with weight 1.0 is
          // not bit-exact in float. Edges next to edited audio keep their
          // crossfade; there the body is still copied up to where it starts.
          //
          // Timing patches protect only their own samples (including fades).
          // A global formant shift still means no note is neutral.
          {
            // Covers the widest splice any version has written past a note
            // edge: commit fade (512 before, 384 now) + 128 search, and the
            // reset fade 256 + 128 search.
            constexpr int kExactRestoreReachSamples = 2 * 512;
            static_assert(kExactRestoreReachSamples >=
                              kCommitFadeHalfSamples + kSpliceSearchRadiusSamples,
                          "exact restore must cover the commit splice");
            static_assert(kExactRestoreReachSamples >=
                              kResetFadeHalfSamples +
                                  kResetSpliceSearchRadiusSamples,
                          "exact restore must cover the reset splice");

            const auto &original = audioData.originalWaveform;
            const int originalSamples = original.getNumSamples();
            if (!hasGlobalFormant && !resetSpans.empty() && originalSamples > 0 &&
                original.getNumChannels() > 0) {
              std::vector<OriginalWaveformRestore::Range> timingProtectedRanges;
              for (const auto &patch : audioMovePatches) {
                // Timing clear fades extend 128 samples outside the gap.
                if (patch.clearStartSample >= 0 &&
                    patch.clearEndSample > patch.clearStartSample)
                  timingProtectedRanges.push_back({
                      patch.clearStartSample - kTimingClearFadeSamples,
                      patch.clearEndSample + kTimingClearFadeSamples});
                if (!patch.samples.empty())
                  timingProtectedRanges.push_back({
                      patch.destinationStartSample,
                      patch.destinationStartSample +
                          static_cast<int>(patch.samples.size())});
              }
              const auto &allNotes = capturedProject->getNotes();

              // True if audio of an edited note (current edit, or rendered
              // audio still in the composite) can reach [absStart, absEnd).
              // Notes being reverted in this pass are excluded: their
              // renderedEdit flag is only cleared after this block.
              auto editedAudioNear = [&](int absStart, int absEnd) {
                for (const auto &note : allNotes) {
                  if (note.isRest())
                    continue;
                  const bool neutral = note.isNeutralForOriginalWaveform();
                  if (note.isDirty() && neutral)
                    continue;
                  if (neutral && !note.hasRenderedEdit())
                    continue;
                  const int first = std::min(
                      {note.getStartFrame(), note.getSrcStartFrame(),
                       note.getRenderedStartFrame()});
                  const int last = std::max(
                      {note.getEndFrame(), note.getSrcEndFrame(),
                       note.getRenderedEndFrame()});
                  const int footprintStart =
                      first * hopSize - kExactRestoreReachSamples;
                  const int footprintEnd =
                      last * hopSize + kExactRestoreReachSamples;
                  if (footprintStart < absEnd && footprintEnd > absStart)
                    return true;
                }
                return false;
              };

              const int writeLimit =
                  std::min(samplesToWrite, originalSamples - startSample);
              for (const auto &span : resetSpans) {
                const int absStart = startSample + span.startSample;
                const int absEnd = startSample + span.endSample;
                const bool leftExact = !editedAudioNear(
                    absStart - kExactRestoreReachSamples, absStart);
                const bool rightExact = !editedAudioNear(
                    absEnd, absEnd + kExactRestoreReachSamples);

                const int copyStart = std::max(
                    0, leftExact ? span.startSample - kExactRestoreReachSamples
                                 : span.startSample + kExactRestoreReachSamples);
                const int copyEnd = std::min(
                    writeLimit, rightExact
                                    ? span.endSample + kExactRestoreReachSamples
                                    : span.endSample - kExactRestoreReachSamples);
                if (copyEnd <= copyStart)
                  continue;

                for (int channel = 0;
                     channel < audioData.waveform.getNumChannels(); ++channel) {
                  const int sourceChannel =
                      std::min(channel, original.getNumChannels() - 1);
                  OriginalWaveformRestore::copy(
                      audioData.waveform.getWritePointer(channel),
                      original.getReadPointer(sourceChannel),
                      startSample + copyStart, startSample + copyEnd,
                      timingProtectedRanges);
                }
              }
            }
          }

          // Apply fixed-length audio attached to timing-region boundaries.
          // These joins happen after the synthesized commit, so they need
          // their own smoothing instead of hard clear/copy operations.
          constexpr int kTimingPatchBoundaryMarginSamples = 512;
          constexpr int kTimingPatchFadeHalfSamples = 128;
          constexpr int kTimingPatchAnalysisHalfSamples = 128;

          // Vacated timing gaps are fully silent. Their click prevention is
          // applied as a release/attack inside the adjacent regions below.
          for (int channel = 0; channel < audioData.waveform.getNumChannels();
               ++channel) {
            auto *destination = audioData.waveform.getWritePointer(channel);
            for (const auto &patch : audioMovePatches) {
              if (patch.clearStartSample < 0 ||
                  patch.clearEndSample <= patch.clearStartSample)
                continue;

              const int clearStart =
                  std::clamp(patch.clearStartSample, 0, totalSamples);
              const int clearEnd =
                  std::clamp(patch.clearEndSample, clearStart, totalSamples);
              const int clearCount = clearEnd - clearStart;
              if (clearCount <= 0)
                continue;
              std::fill(destination + clearStart, destination + clearEnd,
                        0.0f);
            }
          }

          // Adaptively crossfade each moved patch at both ends. The shorter
          // fades stay inside the patch while the search remains bounded by
          // the same 512-sample timing margin.
          for (const auto &patch : audioMovePatches) {
            const int copyStart = std::clamp(
                patch.destinationStartSample, 0, totalSamples);
            const int sourceOffset = copyStart - patch.destinationStartSample;
            const int copyCount = std::min(
                static_cast<int>(patch.samples.size()) - sourceOffset,
                totalSamples - copyStart);
            if (copyCount <= 0)
              continue;

            std::vector<float> movedSamples(
                patch.samples.begin() + sourceOffset,
                patch.samples.begin() + sourceOffset + copyCount);
            const int fadeHalf =
                std::min(kTimingPatchFadeHalfSamples,
                         std::max(1, copyCount / 4));
            const int searchRadius = std::min(
                std::max(0, kTimingPatchBoundaryMarginSamples - 2 * fadeHalf),
                std::max(0, copyCount / 2 - 2 * fadeHalf));
            const int analysisHalf =
                std::min(kTimingPatchAnalysisHalfSamples, fadeHalf);
            const float *existing =
                audioData.waveform.getReadPointer(0, copyStart);
            const int leftCenter = findBestSpliceCenter(
                existing, movedSamples, fadeHalf, searchRadius, analysisHalf);
            const int rightCenter = findBestSpliceCenter(
                existing, movedSamples, copyCount - fadeHalf, searchRadius,
                analysisHalf);
            const int leftFadeStart = leftCenter - fadeHalf;
            const int leftFadeEnd = leftCenter + fadeHalf;
            const int rightFadeStart = rightCenter - fadeHalf;
            const int rightFadeEnd = rightCenter + fadeHalf;

            std::vector<float> patchMask(static_cast<size_t>(copyCount), 0.0f);
            for (int sample = std::max(0, leftFadeStart);
                 sample < std::min(copyCount, rightFadeEnd); ++sample) {
              float leftBlend = 1.0f;
              if (sample < leftFadeEnd)
                leftBlend = smoothstep(
                    static_cast<float>(sample - leftFadeStart) /
                    static_cast<float>(2 * fadeHalf));

              float rightBlend = 1.0f;
              if (sample >= rightFadeStart)
                rightBlend = smoothstep(
                    static_cast<float>(rightFadeEnd - sample) /
                    static_cast<float>(2 * fadeHalf));

              patchMask[static_cast<size_t>(sample)] =
                  std::min(leftBlend, rightBlend);
            }

            for (int channel = 0;
                 channel < audioData.waveform.getNumChannels(); ++channel) {
              auto *destination =
                  audioData.waveform.getWritePointer(channel, copyStart);
              for (int sample = 0; sample < copyCount; ++sample) {
                const float blend = patchMask[static_cast<size_t>(sample)];
                if (blend <= 0.0f)
                  continue;
                destination[sample] +=
                    blend * (movedSamples[static_cast<size_t>(sample)] -
                             destination[sample]);
              }
            }
          }

          // Shape audio on the occupied sides of each gap. Keeping these
          // envelopes outside the cleared samples guarantees that the gap
          // remains visually and audibly silent.
          for (int channel = 0; channel < audioData.waveform.getNumChannels();
               ++channel) {
            auto *destination = audioData.waveform.getWritePointer(channel);
            for (const auto &patch : audioMovePatches) {
              if (patch.clearStartSample < 0 ||
                  patch.clearEndSample <= patch.clearStartSample)
                continue;

              const int clearStart =
                  std::clamp(patch.clearStartSample, 0, totalSamples);
              const int clearEnd =
                  std::clamp(patch.clearEndSample, clearStart, totalSamples);
              if (patch.releaseBeforeClear && clearStart > 0) {
                const int fadeCount =
                    std::min(kTimingClearFadeSamples, clearStart);
                const int fadeStart = clearStart - fadeCount;
                const float denominator =
                    static_cast<float>(std::max(1, fadeCount - 1));
                for (int sample = 0; sample < fadeCount; ++sample) {
                  const float gain = smoothstep(
                      static_cast<float>(fadeCount - 1 - sample) /
                      denominator);
                  destination[fadeStart + sample] *= gain;
                }
              }
              if (patch.attackAfterClear && clearEnd < totalSamples) {
                const int fadeCount = std::min(kTimingClearFadeSamples,
                                               totalSamples - clearEnd);
                const float denominator =
                    static_cast<float>(std::max(1, fadeCount - 1));
                for (int sample = 0; sample < fadeCount; ++sample) {
                  const float gain = smoothstep(
                      static_cast<float>(sample) / denominator);
                  destination[clearEnd + sample] *= gain;
                }
              }
            }
          }

          // D-299: el silencio de una nota eliminada se aplica al final, cuando
          // ya no queda ningun camino (commit, reset neutral, exact restore,
          // parches de timing) que pueda escribir encima. D-302: se mide sobre
          // el waveform original en coordenadas de destino para decidir el
          // borde izquierdo por energia.
          const auto &silenceSource =
              audioData.originalWaveform.getNumSamples() > 0
                  ? audioData.originalWaveform
                  : audioData.waveform;
          silenceDeletedNoteSpans(audioData.waveform, silenceSource,
                                  *capturedProject, startSample, samplesToWrite,
                                  hopSize, audioData.sampleRate);
          // 0.3.0 V6: exact hole + 2 ms linear edge fades of a Separation with
          // space, after every other write path.
          applySeparationGapShaping(audioData.waveform, *capturedProject,
                                    startSample, samplesToWrite, hopSize,
                                    audioData.sampleRate);

          // Persist only semantic render state. Previously this loop stored a
          // copy of the rendered samples on every note; the composite waveform
          // is now authoritative, while this flag keeps adjacency selection and
          // project edit detection independent of audio caches.
          const bool hasF0DirtyRange = f0DirtyStart >= 0 && f0DirtyEnd >= 0;
          auto overlapsF0DirtyRange = [&](const Note &note) {
            return hasF0DirtyRange && note.getStartFrame() < f0DirtyEnd &&
                   note.getEndFrame() > f0DirtyStart;
          };
          auto isCommitAnchor = [&](const Note &note) {
            if (note.isRest())
              return false;
            if (note.isDirty())
              return true;

            // F0-range edits may not mark a specific note dirty. In that case,
            // notes overlapping the F0 dirty range are the edited anchors.
            return !hasDirtyNoteAnchors && overlapsF0DirtyRange(note);
          };

          auto &notes = capturedProject->getNotes();
          for (auto &note : notes) {
            if (note.isRest())
              continue;

            const int noteStart = note.getStartFrame();
            const int noteEnd = note.getEndFrame();
            const int overlapStart = std::max(capturedStartFrame, noteStart);
            const int overlapEnd = std::min(capturedEndFrame, noteEnd);
            if (overlapEnd <= overlapStart)
              continue;

            const bool isF0Anchor =
                !hasDirtyNoteAnchors && overlapsF0DirtyRange(note);
            if (!isCommitAnchor(note))
              continue;

            const bool isNeutralReset =
                !hasGlobalFormant && note.isDirty() && note.isNeutralForOriginalWaveform() &&
                !isF0Anchor;
            note.setRenderedEdit(!isNeutralReset);
            note.setSynthDirty(false);
          }

          isBusy = false;
          juce::MessageManager::callAsync(
              [capturedProject, onComplete, passDirtyNotes, f0DirtyStart,
               f0DirtyEnd, passF0Revision]() {
                capturedProject->clearDirtyForPass(
                    passDirtyNotes, f0DirtyStart, f0DirtyEnd, passF0Revision);
                if (onComplete) onComplete(true);
              });
        }).detach();
      });

  // 0.6.0: despacho comun. El unico cambio respecto de 0.5.20 es que el
  // callback onRendered vive en un shared_ptr y que este bloque es un lambda:
  // asi lo pueden invocar tanto el camino clasico como el hilo de R3.
  auto launchEngine =
      [this, onRendered, capturedCancelFlag, currentJobId, startFrame,
       endFrame, hopSize, enginePlan, adjustedF0Range,
       multiBlockCombined](DspSynthesisRequest dspRequest,
                           std::vector<std::vector<float>> melRange) mutable {
  // One block is the existing path, untouched: same engine, same request,
  // same callback. This is what keeps a project with one engine rendering bit
  // for bit what it rendered before the per-note field existed (D-125 b).
  if (enginePlan.size() <= 1) {
    const auto engine =
        enginePlan.empty() ? this->synthesisEngine : enginePlan.front().engine;
    if (engine == SynthesisEngineType::Pitchcore) {
      pitchcore.renderAsync(std::move(dspRequest),
                            [onRendered](std::vector<float> audio) {
                              (*onRendered)(std::move(audio));
                            },
                            capturedCancelFlag);
    } else if (engine == SynthesisEngineType::Psola) {
      psola.renderAsync(std::move(dspRequest),
                        [onRendered](std::vector<float> audio) {
                          (*onRendered)(std::move(audio));
                        },
                        capturedCancelFlag);
    } else {
      // D-509: cache por bloque tambien en la ruta de un solo bloque. Un hit
      // entrega el audio por el mismo callback, en el hilo del mensaje, y no
      // toca commit, dirty ni publicacion.
      const auto cacheKey = blockCacheSession->makeKey(
          blockCache::hashMel(melRange),
          blockCache::hashF0(adjustedF0Range));

      blockCache::Value cached;
      if (blockCacheSession->cache().get(cacheKey, cached)) {
        auto cachedAudio = cached.audio;
        juce::MessageManager::callAsync(
            [onRendered, cachedAudio]() mutable {
              (*onRendered)(blockCache::copyCachedAudio(cachedAudio));
            });
        return;
      }

      auto wrapped = [this, cacheKey, onRendered](
                         std::vector<float> audio) mutable {
        audio = blockCache::storeAudio(blockCacheSession->cache(), cacheKey,
                                       std::move(audio));
        (*onRendered)(std::move(audio));
      };
      renderChain::inferAsyncCounted(*vocoder, std::move(melRange),
                                     std::move(adjustedF0Range),
                                     std::move(wrapped), capturedCancelFlag);
    }
    return;
  }

  // Several blocks: each one renders only its own frames, in order. The
  // splice sits in the middle of the silence that allowed the change (D-129),
  // so no sounding material crosses it.
  auto chain = std::make_shared<renderChain::BlockRenderChain>();
  chain->psola = &psola;
  chain->pitchcore = &pitchcore;
  chain->vocoder = vocoder;
  chain->cancelFlag = capturedCancelFlag;
  chain->combined = std::move(multiBlockCombined);
  chain->finalize = [onRendered](std::vector<float> audio) {
    (*onRendered)(std::move(audio));
  };
  chain->isCancelled = [this, capturedCancelFlag, currentJobId]() {
    return currentJobId != jobId.load() || capturedCancelFlag->load();
  };
  chain->blocks.reserve(enginePlan.size());
  for (const auto &block : enginePlan) {
    renderChain::Block entry;
    entry.engine = block.engine;
    entry.sampleOffset = (block.startFrame - startFrame) * hopSize;
    entry.numSamples = block.getNumFrames() * hopSize;

    const int offset = block.startFrame - startFrame;
    const int frames = block.getNumFrames();
    if (block.engine == SynthesisEngineType::Vocoder) {
      entry.mel.assign(melRange.begin() + offset,
                       melRange.begin() + offset + frames);
      entry.f0.assign(adjustedF0Range.begin() + offset,
                      adjustedF0Range.begin() + offset + frames);

      // D-509: clave por bloque Vocoder de la cadena multi-bloque.
      entry.cache = &blockCacheSession->cache();
      entry.cacheable = true;
      entry.cacheKey = blockCacheSession->makeKey(
          blockCache::hashMel(entry.mel), blockCache::hashF0(entry.f0));
    } else {
      entry.request.sourceFrame.assign(
          dspRequest.sourceFrame.begin() + offset,
          dspRequest.sourceFrame.begin() + offset + frames);
      entry.request.pitchRatio.assign(
          dspRequest.pitchRatio.begin() + offset,
          dspRequest.pitchRatio.begin() + offset + frames);
      entry.request.numOutputFrames = frames;
      entry.request.sourceF0 = dspRequest.sourceF0;
      entry.request.sourceVoiced = dspRequest.sourceVoiced;
      entry.request.hopSize = dspRequest.hopSize;
      entry.request.sampleRate = dspRequest.sampleRate;

      // Narrow the source slice to what this block's curve reaches. The
      // positions in sourceFrame are absolute, so the slice only has to cover
      // them; that keeps one block from carrying the whole render's audio.
      constexpr int kBlockContextSamples = 4096;
      double minFrame = entry.request.sourceFrame.front();
      double maxFrame = entry.request.sourceFrame.front();
      for (double frame : entry.request.sourceFrame) {
        minFrame = std::min(minFrame, frame);
        maxFrame = std::max(maxFrame, frame);
      }
      const int baseStart = dspRequest.sourceStartSample;
      const int baseEnd =
          baseStart + static_cast<int>(dspRequest.source.size());
      int from = std::clamp(
          static_cast<int>(std::floor(minFrame)) * hopSize -
              kBlockContextSamples,
          baseStart, baseEnd);
      int to = std::clamp(
          (static_cast<int>(std::ceil(maxFrame)) + 1) * hopSize +
              kBlockContextSamples,
          baseStart, baseEnd);
      if (to <= from) {
        from = baseStart;
        to = baseEnd;
      }
      entry.request.source.assign(dspRequest.source.begin() + (from - baseStart),
                                  dspRequest.source.begin() + (to - baseStart));
      entry.request.sourceStartSample = from;
    }
    chain->blocks.push_back(std::move(entry));
  }
  chain->start();
  };

  // 0.6.0: camino con ediciones de tiempo. R3 corre en un hilo de trabajo;
  // al terminar entrega la fuente alineada directamente si el pase es solo de
  // tiempo, o se la pasa al motor elegido para que aplique tono/formante.
  if (hasTimingStage) {
    auto plan = std::make_shared<TimingStagePlan>(std::move(timingPlan));
    auto launch = std::make_shared<decltype(launchEngine)>(
        std::move(launchEngine));
    std::thread([this, plan, launch, onRendered, capturedCancelFlag,
                 currentJobId, startFrame, endFrame, hopSize]() mutable {
      if (currentJobId != jobId.load() || capturedCancelFlag->load())
        return;
      auto aligned =
          buildAlignedTimingSource(*plan, capturedCancelFlag.get());
      if (currentJobId != jobId.load())
        return;
      if (capturedCancelFlag->load() || aligned.cancelled || !aligned.ok)
      {
        if (!aligned.error.empty())
          LOG("timing stretch (R3): " + juce::String(aligned.error));
        (*onRendered)({});
        return;
      }
      if (aligned.pitchNeutral)
      {
        const int startSample =
            (startFrame - plan->alignedStartFrame) * hopSize;
        const int sampleCount = (endFrame - startFrame) * hopSize;
        if (startSample < 0)
        {
          (*onRendered)({});
          return;
        }
        // El rango de mel puede incluir una ultima trama sin muestras reales;
        // se rellena con cero y onRendered recorta a las muestras del waveform.
        std::vector<float> direct(static_cast<size_t>(sampleCount), 0.0f);
        const int available = std::clamp(
            static_cast<int>(aligned.samples.size()) - startSample, 0,
            sampleCount);
        if (available > 0)
          std::copy(aligned.samples.begin() + startSample,
                    aligned.samples.begin() + startSample + available,
                    direct.begin());
        (*onRendered)(std::move(direct));
        return;
      }

      DspSynthesisRequest request;
      std::vector<std::vector<float>> mel;
      if (plan->needsDsp)
        request = makeTimingDspRequest(*plan, aligned, startFrame, endFrame);
      if (plan->needsVocoder)
        mel = makeTimingMelRange(*plan, aligned, plan->baseMelRange);
      if (currentJobId != jobId.load() || capturedCancelFlag->load())
        return;
      (*launch)(std::move(request), std::move(mel));
    }).detach();
    return;
  }

  launchEngine(std::move(dspRequest), std::move(melRange));
}
