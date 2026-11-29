// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V1 (baseline): que significan assert() y las comprobaciones de NaN/Inf en la
// configuracion Release con la que corren los tests.
//
// Hechos medidos (no supuestos):
//   - Con NDEBUG definido (Release), `assert(false)` NO aborta: los tests que
//     usan `assert()` pasan sin comprobar nada. Inventario de V1: 82 asserts en
//     5 ficheros (AraRegionSlice 33, AraRegionMerge 22, PitchDrift 10,
//     NoteGainCurve 10, VisualWaveformEnvelope 7). V5 (D-405) los migro todos a
//     CHECK y TestGuard_no-bare-assert impide que vuelvan; el `assert(false)` de
//     abajo se conserva como prueba de la vacuidad del baseline.
//   - `std::isfinite` detecta NaN e Inf en esta TU.
//   - El idioma `x != x` para detectar NaN NO es fiable con fast-math: en una
//     compilacion /fp:fast del mismo codigo se observo 0 (comparacion plegada)
//     en el cuerpo principal y 1 en una funcion separada. Por eso la prueba lo
//     imprime y no lo exige. En esta TU (sin fast-math) se mide el valor real.
//
// Esta TU NO se compila con fast-math a proposito: asi el resultado es estable
// en Windows y macOS. Que el validador del borde (RenderSafety.cpp) y su
// llamador tampoco puedan compilarse con fast-math lo fijan CMake y
// V5RenderEdgeTests (D-405).
#include "TestAssert.h"

#include <cassert>
#include <cmath>
#include <cstdio>

namespace {

#if defined(_MSC_VER)
#define V1_NOINLINE __declspec(noinline)
#else
#define V1_NOINLINE __attribute__((noinline))
#endif

V1_NOINLINE int nanNotSelfInHelper(float value) {
  volatile float v = value;
  return (v != v) ? 1 : 0;
}

} // namespace

int main() {
#ifdef NDEBUG
  std::printf("NDEBUG: definido -> assert() compila a nada en este build\n");
#else
  std::printf("NDEBUG: NO definido -> assert() activo\n");
#endif

#if defined(__FAST_MATH__)
  std::printf("flags de esta TU: -ffast-math ACTIVO\n");
#elif defined(_M_FP_FAST)
  std::printf("flags de esta TU: /fp:fast ACTIVO\n");
#else
  std::printf("flags de esta TU: sin fast-math\n");
#endif

  volatile float zero = 0.0f;
  volatile float one = 1.0f;
  volatile float nan = zero / zero;
  volatile float inf = one / zero;
  volatile float nanPropagated = nan * 2.0f;
  volatile float overflow = 3.0e38f * 10.0f;

  const int nanNotSelf = (nan != nan) ? 1 : 0;
  const int nanNotSelfHelper = nanNotSelfInHelper(nan);
  const int nanPropagatedNotSelf = (nanPropagated != nanPropagated) ? 1 : 0;
  const int finiteNan = std::isfinite(nan) ? 1 : 0;
  const int finiteInf = std::isfinite(inf) ? 1 : 0;
  const int finiteOverflow = std::isfinite(overflow) ? 1 : 0;

  std::printf("NaN/Inf: nan!=nan=%d helper=%d propagado!=si=%d\n", nanNotSelf,
              nanNotSelfHelper, nanPropagatedNotSelf);
  std::printf("         isfinite(nan)=%d isfinite(inf)=%d "
              "isfinite(desborde)=%d\n",
              finiteNan, finiteInf, finiteOverflow);

  // La deteccion de no finito por std::isfinite SI tiene que funcionar en la
  // configuracion de los tests: es la que usa checkCommittedAudio().
  CHECK(finiteNan == 0);
  CHECK(finiteInf == 0);
  CHECK(finiteOverflow == 0);

#ifdef NDEBUG
  // Prueba de vacuidad: en Release el assert no ejecuta nada.
  bool reachedAfterAssert = false;
  assert(false);
  reachedAfterAssert = true;
  CHECK(reachedAfterAssert);
  std::printf("assert(false) en Release: el control continua (vacuidad "
              "confirmada)\n");
#endif

  std::printf("V1 release flags characterization passed\n");
  return 0;
}
