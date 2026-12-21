// 0.6.0: comprobacion directa del motor Rubber Band R3 (Finer) en offline.
// Mide longitud exacta, energia y frecuencia fundamental de un tono sintetico
// al estirar y comprimir; no depende de modelos ONNX ni de JUCE.

#include "../Source/Audio/Synthesis/RubberBandTimeStretch.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {
constexpr int kRate = 48000;
constexpr int kFrames = 24000; // 0.5 s
constexpr double kFrequency = 220.0;

std::vector<float> makeTone(int frames, double frequency = kFrequency)
{
    std::vector<float> out(static_cast<size_t>(frames));
    for (int i = 0; i < frames; ++i)
        out[static_cast<size_t>(i)] = static_cast<float>(
            0.35 * std::sin(2.0 * 3.14159265358979323846 * frequency *
                            static_cast<double>(i) / static_cast<double>(kRate)));
    return out;
}

double rms(const std::vector<float> &x, int from, int to)
{
    double sum = 0.0;
    int count = 0;
    for (int i = std::max(0, from); i < std::min(static_cast<int>(x.size()), to); ++i)
    {
        sum += static_cast<double>(x[static_cast<size_t>(i)]) *
               static_cast<double>(x[static_cast<size_t>(i)]);
        ++count;
    }
    return count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
}

// Frecuencia por cruces ascendentes por cero en el interior estable.
double zeroCrossingFrequency(const std::vector<float> &x, int from, int to)
{
    int crossings = 0;
    int firstCross = -1;
    int lastCross = -1;
    for (int i = std::max(1, from); i < std::min(static_cast<int>(x.size()), to); ++i)
    {
        if (x[static_cast<size_t>(i - 1)] <= 0.0f && x[static_cast<size_t>(i)] > 0.0f)
        {
            if (firstCross < 0)
                firstCross = i;
            lastCross = i;
            ++crossings;
        }
    }
    if (firstCross < 0 || crossings < 2 || lastCross <= firstCross)
        return 0.0;
    return static_cast<double>(crossings - 1) * static_cast<double>(kRate) /
           static_cast<double>(lastCross - firstCross);
}
} // namespace

int main()
{
    const std::vector<float> input = makeTone(kFrames);
    const double inputRms = rms(input, 2000, kFrames - 2000);

    for (double ratio : {1.5, 0.75, 2.0, 0.5})
    {
        const int target = static_cast<int>(std::lround(kFrames * ratio));
        const auto result = RubberBandTimeStretch::stretch(
            input.data(), static_cast<int>(input.size()), target, kRate);
        CHECK(result.ok);
        CHECK(result.engineVersion == 3);
        CHECK(static_cast<int>(result.samples.size()) == target);

        const int margin = kRate / 10;
        const double frequency =
            zeroCrossingFrequency(result.samples, margin, target - margin);
        const double outputRms = rms(result.samples, margin, target - margin);
        const double cents = 1200.0 * std::log2(frequency / kFrequency);
        std::printf("R3 ratio %.2f: %d -> %d muestras, rms %.3f -> %.3f, "
                    "frecuencia %.2f Hz (%+.2f cents)\n",
                    ratio, kFrames, target, inputRms, outputRms, frequency, cents);
        CHECK(outputRms > 0.05);
        CHECK(std::abs(cents) < 8.0);
    }

    // Cancelacion: no debe devolver audio como si hubiera terminado.
    std::atomic<bool> cancel{true};
    const auto cancelled = RubberBandTimeStretch::stretch(
        input.data(), static_cast<int>(input.size()), kFrames * 2, kRate, &cancel);
    CHECK(!cancelled.ok);
    CHECK(cancelled.cancelled);

    // Recorte con contexto: el cuerpo conserva longitud y el contexto no se cuela.
    const int bodyStart = 5000;
    const int bodyEnd = 15000;
    const int bodyOut = 15000;
    const auto body = RubberBandTimeStretch::stretchWithContext(
        input.data(), static_cast<int>(input.size()), 0, bodyStart, bodyEnd,
        bodyOut, 1024, kRate);
    CHECK(body.ok);
    CHECK(static_cast<int>(body.samples.size()) == bodyOut);
    const double bodyFreq = zeroCrossingFrequency(body.samples, 2000, bodyOut - 2000);
    CHECK(std::abs(1200.0 * std::log2(bodyFreq / kFrequency)) < 8.0);

    // Arranque con contexto: una nota que empieza en la muestra 20000 debe
    // empezar en el cuerpo estirado en la muestra 0, sin retardo de R3.
    {
        std::vector<float> framed(static_cast<size_t>(kRate * 2), 0.0f);
        const int onset = 20000;
        const std::vector<float> note = makeTone(20000);
        std::copy(note.begin(), note.end(), framed.begin() + onset);
        for (double ratio : {1.0, 0.8, 1.25})
        {
            const int tryTarget = static_cast<int>(std::lround(20000 * ratio));
        const auto clipped = RubberBandTimeStretch::stretchWithContext(
            framed.data(), static_cast<int>(framed.size()), 0, onset, onset + 20000,
            tryTarget, 4096, kRate);
        CHECK(clipped.ok);
        int firstLoud = -1, firstAny = -1, peakAt = -1;
        float peak = 0.0f;
        for (int i = 0; i < static_cast<int>(clipped.samples.size()); ++i)
        {
            const float a = std::abs(clipped.samples[static_cast<size_t>(i)]);
            if (a > 1e-5f && firstAny < 0)
                firstAny = i;
            if (a > 0.03f && firstLoud < 0)
                firstLoud = i;
            if (a > peak)
            {
                peak = a;
                peakAt = i;
            }
        }
        std::printf("R3 con contexto (ratio %.2f): primer any %d, primer audible %d, pico %d (%.3f) (esperado ~0)\n",
                    ratio, firstAny, firstLoud, peakAt, peak);
        CHECK(firstLoud >= 0 && firstLoud < 512);
        }
    }

    std::printf("RubberBandR3Tests OK\n");
    return 0;
}
