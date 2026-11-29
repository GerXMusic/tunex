// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V5 (D-405): la sonda. Se compila con fast-math (CMake) y solo puede hablar
// con el validador por su interfaz: si alguien mueve `std::isfinite` a una
// cabecera inline, esta TU lo compilaria con fast-math y el rechazo se perderia.
#include "V5FastMathProbe.h"

#include "../Source/Audio/Render/RenderSafety.h"
#include "../Source/Utils/Core/Constants.h"

#include <limits>

namespace v5probe
{
namespace
{

int errorFor(float value)
{
    juce::AudioBuffer<float> buffer(1, 1000);
    for (int i = 0; i < 1000; ++i)
        buffer.setSample(0, i, 0.1f);
    buffer.setSample(0, 700, value);
    const auto check =
        renderSafety::checkCommittedAudio(buffer, 0, 1000, HOP_SIZE, 0, 1);
    return static_cast<int>(check.error);
}

} // namespace

ProbeResult rejectsNonFinite()
{
    ProbeResult result;
#if defined(__FAST_MATH__) || defined(_M_FP_FAST)
    result.fastMath = true;
#endif

    // Control de la TU: si el compilador pliega la comparacion, vale 0.
    volatile float zero = 0.0f;
    volatile float nan = zero / zero;
    result.nanNotSelf = (nan != nan) ? 1 : 0;

    result.nanError = errorFor(std::numeric_limits<float>::quiet_NaN());
    result.infError = errorFor(std::numeric_limits<float>::infinity());
    return result;
}

} // namespace v5probe
