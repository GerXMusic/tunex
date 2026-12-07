// D-462 (0.4.15): la curva blanca es continua en todo tramo con voz y energia.
//
// Historia de dos intentos:
//   0.4.13  filtro de 75 c sobre `audioData.f0` (contorno compuesto y editado).
//           Con modulacion al 100 % el salto entre tramas pasaba de 120 c y la
//           linea se cortaba; al 28 % (34 c) volvia a unirse. El criterio
//           dependia de la edicion.
//   0.4.14  el mismo umbral sobre `cleanedF0` (detector crudo). El detector es
//           ruidoso y salta mas de 75 c entre tramas normales: la curva se
//           cortaba SIEMPRE, con y sin modulacion. Medido en el proyecto del
//           usuario.
//   0.4.15  fuera el filtro. El unico corte es no tener voz o energia.
//
// Criterio fijado con el usuario: con modulacion al 100 % o por debajo la curva
// tiene que ser continua; un tramo empinado es un tramo empinado, no un hueco.
// Los valores erroneos del detector ya los repara `removeOutliers` en el
// analisis (cleanedF0); esconderlos con un hueco cambia lo que se ve sin
// cambiar lo que suena.
#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRoll/PitchCurveRenderer.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr float kOldJumpThresholdSemitones = 0.75f;

// The 0.4.13/0.4.14 rule, kept here as the control: the same 0.75 st test the
// user saw cut the line.
bool oldRuleBreaks(float previousMidi, float currentMidi)
{
  return previousMidi > 0.0f &&
         std::abs(currentMidi - previousMidi) > kOldJumpThresholdSemitones;
}

std::string readFile(const std::string &path)
{
  std::ifstream file(path);
  std::ostringstream out;
  out << file.rdbuf();
  return out.str();
}

} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;

  // --- Control: la regla vieja cortaba segun la edicion ---------------------
  {
    const float full = 1.20f;   // 120 c entre dos tramas al 100 %
    const float closed = 0.34f; // 34 c al 28 %
    std::printf("control 0.4.13/0.4.14: salto 120 c -> %s | 34 c -> %s\n",
                oldRuleBreaks(60.0f, 60.0f + full) ? "CORTA" : "une",
                oldRuleBreaks(60.0f, 60.0f + closed) ? "CORTA" : "une");
    CHECK(oldRuleBreaks(60.0f, 60.0f + full));
    CHECK(!oldRuleBreaks(60.0f, 60.0f + closed));
    // A normal detector step (the user's 0.4.14 report) also cut.
    CHECK(oldRuleBreaks(60.0f, 61.10f));
  }

  // --- D-462: el unico corte es la voz o la energia -------------------------
  {
    // Voz y energia: se dibuja, con el salto que sea.
    CHECK(PitchCurveRenderer::isFrameVisible(true, true, 60.0f));
    CHECK(PitchCurveRenderer::isFrameVisible(true, true, 61.2f));
    // Sin voz (S, consonante, silencio) o sin energia: corta.
    CHECK(!PitchCurveRenderer::isFrameVisible(false, true, 60.0f));
    CHECK(!PitchCurveRenderer::isFrameVisible(true, false, 60.0f));
    CHECK(!PitchCurveRenderer::isFrameVisible(true, true, 0.0f));
    // D-463: el lapiz cubre el borde aunque el detector lo deje sin voz; sin
    // energia sigue cortando y sin cobertura no hay excepcion.
    CHECK(PitchCurveRenderer::isFrameVisible(false, true, 60.0f, true));
    CHECK(!PitchCurveRenderer::isFrameVisible(false, false, 60.0f, true));
    CHECK(!PitchCurveRenderer::isFrameVisible(false, true, 0.0f, true));
    // D-464: una consonante/sibilante no dibuja la base; la F0 termina.
    CHECK(!PitchCurveRenderer::isFrameVisible(true, true, 60.0f, false, true));
    CHECK(!PitchCurveRenderer::isFrameVisible(true, true, 60.0f, true, true));
    CHECK(PitchCurveRenderer::isFrameVisible(true, true, 60.0f, false, false));
    // D-465: en una nota con lapiz, una trama audible que el lapiz no cubrio
    // no muestra la base.
    CHECK(!PitchCurveRenderer::isFrameVisible(true, true, 60.0f, false, false,
                                              true));
    CHECK(PitchCurveRenderer::isFrameVisible(true, true, 60.0f, true, false,
                                             true));
    CHECK(!PitchCurveRenderer::isFrameVisible(true, true, 0.0f, true, false,
                                              true));
    // D-469 (parche 0.5.0): dibujar una parte de la nota no borra el resto. La
    // trama no cubierta que el lapiz PODRIA haber pintado (vocal real) sigue
    // mostrando su curva; la cola que muere o la consonante siguen ocultas.
    CHECK(PitchCurveRenderer::isFrameVisible(true, true, 60.0f, false, false,
                                             true, true));
    CHECK(!PitchCurveRenderer::isFrameVisible(true, true, 64.7f, false, false,
                                              true, false));
    CHECK(!PitchCurveRenderer::isFrameVisible(true, true, 60.0f, false, true,
                                              true, true));
    CHECK(!PitchCurveRenderer::isFrameVisible(true, false, 60.0f, false, false,
                                              true, true));
  }

  // --- El renderizador no decide cortes por altura --------------------------
  {
    const std::string curveSource =
        readFile(std::string(PITCHNET_SOURCE_DIR) +
                 "/UI/PianoRoll/PitchCurveRenderer.cpp");
    CHECK(!curveSource.empty());
    CHECK(curveSource.find("shouldBreakForJump") == std::string::npos);
    CHECK(curveSource.find("shouldBreakForSourceJump") == std::string::npos);
    CHECK(curveSource.find("detectorMidiAt") == std::string::npos);
    // The only break left inside a note is the visibility gate. D-463 adds the
    // explicit pencil coverage; D-464 adds the consonant/sibilant gate; D-469
    // keeps the unpainted vowel of a partially drawn note. The gate is still
    // the only one.
    CHECK(curveSource.find("isFrameVisible(voicedFrame") != std::string::npos);
    CHECK(curveSource.find("noisyFrame") != std::string::npos);
    CHECK(curveSource.find("pencilEdited") != std::string::npos);
    CHECK(curveSource.find("pencilBaseCoverable") != std::string::npos);
    CHECK(curveSource.find("PencilCoverage::frameCoverable") != std::string::npos);

    const std::string curveHeader =
        readFile(std::string(PITCHNET_SOURCE_DIR) +
                 "/UI/PianoRoll/PitchCurveRenderer.h");
    CHECK(!curveHeader.empty());
    CHECK(curveHeader.find("shouldBreakForJump") == std::string::npos);
    // The note-to-note continuity rule (D-304) is untouched.
    CHECK(curveHeader.find("shouldBreakPolyline") != std::string::npos);
  }

  std::printf("PitchCurveContinuityTests: en verde\n");
  return 0;
}
