// D-461 (0.4.14): la continuidad de la curva blanca no depende de la edicion.
//
// Criterio escrito ANTES de medir, con el caso del usuario:
//
//   Con una nota cuya voz esta analizada y sin huecos, mover «Modulacion de
//   afinacion» tiene que mover la curva en VERTICAL y no abrir ni cerrar
//   huecos: al 100 % y al 28 % la linea se ve igual de continua.
//
//   El corte por salto existe para un valor erroneo del DETECTOR (un vertice
//   que dibujaria un trazo vertical). Solo puede decidirse con el contorno de
//   analisis (cleanedF0/rawF0) entre tramas de origen CONSECUTIVAS.
//
// 0.4.13 leia `audioData.f0`, que se recompone al mover la modulacion (base +
// delta): el «detector» era la curva editada. Con un salto de modulacion de
// 120 c al 100 % se cortaba; al 28 % (34 c) volvia a unirse. Medido aqui con la
// regla vieja y la nueva.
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

std::string readFile(const std::string &path)
{
  std::ifstream file(path);
  std::ostringstream out;
  out << file.rdbuf();
  return out.str();
}

// The 0.4.13 rule, reproduced to show what the user heard: same 0.75 st test,
// but applied to the EDITED contour (what audioData.f0 contained).
bool oldBreakForEditedStep(float deltaStepSemitones)
{
  return PitchCurveRenderer::shouldBreakForJump(60.0f,
                                                60.0f + deltaStepSemitones,
                                                false, false);
}

} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;

  // --- Modulacion al 100 % y al 28 %: la linea no se corta ------------------
  {
    const float full = 1.20f;  // 120 c entre dos tramas al 100 %
    const float closed = 0.34f; // 34 c al 28 %
    std::printf("modulacion 100%%: salto editado %.0f c -> regla 0.4.13 %s\n",
                full * 100.0f, oldBreakForEditedStep(full) ? "CORTA" : "une");
    std::printf("modulacion  28%%: salto editado %.0f c -> regla 0.4.13 %s\n",
                closed * 100.0f,
                oldBreakForEditedStep(closed) ? "CORTA" : "une");
    // The defect: the same gesture changed the drawing.
    CHECK(oldBreakForEditedStep(full));
    CHECK(!oldBreakForEditedStep(closed));

    // D-461: with the detector smooth and the source frames consecutive, the
    // edited step does not matter.
    const int frame = 120;
    CHECK(!PitchCurveRenderer::shouldBreakForSourceJump(60.00f, frame - 1,
                                                        60.05f, frame, false,
                                                        false));
  }

  // --- Un valor erroneo del detector si corta -------------------------------
  {
    CHECK(PitchCurveRenderer::shouldBreakForSourceJump(60.0f, 199, 62.0f, 200,
                                                       false, false));
    // ...salvo dentro de un trazo de lapiz, que manda sobre el dibujo.
    CHECK(!PitchCurveRenderer::shouldBreakForSourceJump(60.0f, 199, 62.0f, 200,
                                                        true, false));
    CHECK(!PitchCurveRenderer::shouldBreakForSourceJump(60.0f, 199, 62.0f, 200,
                                                        false, true));
  }

  // --- Una nota estirada que salta tramas de origen no se puede juzgar ------
  {
    CHECK(!PitchCurveRenderer::shouldBreakForSourceJump(60.0f, 199, 62.0f, 203,
                                                        false, false));
  }

  // --- Sin observacion no hay corte ----------------------------------------
  {
    CHECK(!PitchCurveRenderer::shouldBreakForSourceJump(60.0f, 199, 0.0f, 200,
                                                        false, false));
    CHECK(!PitchCurveRenderer::shouldBreakForSourceJump(0.0f, 199, 60.0f, 200,
                                                        false, false));
    // La misma trama de origen repetida por una nota estirada.
    CHECK(!PitchCurveRenderer::shouldBreakForSourceJump(60.0f, 200, 60.0f, 200,
                                                        false, false));
  }

  // --- El renderizador lee el DETECTOR, no la curva compuesta ---------------
  {
    const std::string curveSource =
        readFile(std::string(PITCHNET_SOURCE_DIR) +
                 "/UI/PianoRoll/PitchCurveRenderer.cpp");
    CHECK(!curveSource.empty());
    CHECK(curveSource.find("detectorMidiAt(audioData, sourceFrame)") !=
          std::string::npos);
    // The jump must never be decided with the composed F0 again.
    CHECK(curveSource.find("audioData.f0[static_cast<size_t>(sourceFrame)]") ==
          std::string::npos);
    CHECK(curveSource.find("shouldBreakForSourceJump") != std::string::npos);
  }

  std::printf("PitchCurveContinuityTests: en verde\n");
  return 0;
}
