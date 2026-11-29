#include "DeletedNoteSilence.h"

#include "../../Models/EngineBlocks.h"
#include "../../Models/Project.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

namespace {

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

} // namespace

namespace deletedNoteSilence
{
void apply(juce::AudioBuffer<float> &waveform,
           const juce::AudioBuffer<float> &silenceSource,
           const Project &project, int startSample, int samplesToWrite,
           int hopSize, int sampleRate)
{
  silenceDeletedNoteSpans(waveform, silenceSource, project, startSample,
                          samplesToWrite, hopSize, sampleRate);
}
} // namespace deletedNoteSilence
