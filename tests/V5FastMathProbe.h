// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V5 (D-405): sonda de compilacion con fast-math.
//
// Esta TU se compila CON fast-math a proposito (ver tests/CMakeLists.txt) y
// llama al validador del borde, que vive en una TU SIN fast-math. La prueba
// mide dos cosas:
//   - que el rechazo de NaN/Inf sigue llegando desde un llamador compilado con
//     fast-math (la decision no se compila en el llamador);
//   - que en ESTA TU, si fast-math esta activo, se ve en `nan != nan`: es el
//     control que dice si la sonda significa algo en esta plataforma.
#pragma once

namespace v5probe
{

struct ProbeResult
{
    // La TU de la sonda se compilo con fast-math.
    bool fastMath = false;
    // Control: `nan != nan` dentro de esta TU (0 si el compilador lo pliega).
    int nanNotSelf = 0;
    // Resultado del validador (TU sin fast-math) para un NaN y un Inf.
    int nanError = 0;
    int infError = 0;
};

ProbeResult rejectsNonFinite();

} // namespace v5probe
