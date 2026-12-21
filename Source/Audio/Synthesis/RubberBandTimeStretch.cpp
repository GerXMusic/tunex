// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.6.0: puente entre las ediciones de tiempo de TuneX y Rubber Band R3.
// La libreria vendorizada (tercer_party/rubberband, GPLv2+) se compila en modo
// offline con OptionEngineFiner; aqui no se toca el tono (pitch ratio 1.0).

#include "RubberBandTimeStretch.h"

#include "rubberband/RubberBandStretcher.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
bool isCancelled(const std::atomic<bool> *flag)
{
    return flag != nullptr && flag->load();
}

RubberBandTimeStretch::Result fail(const std::string &message,
                                   int engineVersion = 0)
{
    RubberBandTimeStretch::Result result;
    result.error = message;
    result.engineVersion = engineVersion;
    return result;
}
} // namespace

RubberBandTimeStretch::Result RubberBandTimeStretch::stretch(
    const float *input, int inputSamples, int targetOutputSamples,
    int sampleRate, const std::atomic<bool> *cancelFlag)
{
    if (input == nullptr || inputSamples <= 0 || targetOutputSamples <= 0)
        return fail("invalid stretch span");
    if (sampleRate < 8000 || sampleRate > 192000)
        return fail("unsupported sample rate");

    const double ratio = static_cast<double>(targetOutputSamples) /
                         static_cast<double>(inputSamples);

    const int options = RubberBand::RubberBandStretcher::OptionProcessOffline |
                        RubberBand::RubberBandStretcher::OptionEngineFiner |
                        RubberBand::RubberBandStretcher::OptionChannelsTogether |
                        RubberBand::RubberBandStretcher::OptionThreadingNever;

    std::unique_ptr<RubberBand::RubberBandStretcher> stretcher;
    try
    {
        stretcher = std::make_unique<RubberBand::RubberBandStretcher>(
            static_cast<size_t>(sampleRate), 1, options, ratio, 1.0);
    }
    catch (const std::exception &e)
    {
        return fail(std::string("Rubber Band init failed: ") + e.what());
    }
    catch (...)
    {
        return fail("Rubber Band init failed");
    }

    const int engineVersion = stretcher->getEngineVersion();
    if (engineVersion != 3)
        return fail("Rubber Band R3 engine was not activated", engineVersion);

    constexpr size_t kProcessBlock = 8192;
    stretcher->setDebugLevel(0);
    stretcher->setMaxProcessSize(kProcessBlock);
    stretcher->setExpectedInputDuration(static_cast<size_t>(inputSamples));
    stretcher->setTimeRatio(ratio);

    const float *studyInput[1] = {input};
    stretcher->study(studyInput, static_cast<size_t>(inputSamples), true);

    Result result;
    result.engineVersion = engineVersion;
    result.samples.reserve(static_cast<size_t>(targetOutputSamples));
    std::vector<float> blockBuffer(kProcessBlock);

    int position = 0;
    bool finished = false;
    while (position < inputSamples && !finished)
    {
        if (isCancelled(cancelFlag))
        {
            result.cancelled = true;
            return result;
        }
        const int block = std::min(static_cast<int>(kProcessBlock),
                                   inputSamples - position);
        const bool finalBlock = position + block >= inputSamples;
        const float *processInput[1] = {input + position};
        stretcher->process(processInput, static_cast<size_t>(block), finalBlock);
        position += block;

        for (;;)
        {
            if (isCancelled(cancelFlag))
            {
                result.cancelled = true;
                return result;
            }
            const int available = stretcher->available();
            if (available == 0 && !finalBlock)
                break;
            if (available <= 0)
            {
                finished = true;
                break;
            }
            const size_t want = std::min(static_cast<size_t>(available),
                                         blockBuffer.size());
            float *out[1] = {blockBuffer.data()};
            const size_t got = stretcher->retrieve(out, want);
            if (got == 0)
                break;
            const size_t room =
                result.samples.size() < static_cast<size_t>(targetOutputSamples)
                    ? static_cast<size_t>(targetOutputSamples) -
                          result.samples.size()
                    : 0;
            const size_t keep = std::min(got, room);
            result.samples.insert(result.samples.end(), blockBuffer.begin(),
                                  blockBuffer.begin() +
                                      static_cast<std::ptrdiff_t>(keep));
        }
    }

    // A final call with no remaining input makes offline mode drain any
    // buffered tail. It is harmless when the last real block was already final.
    if (!finished && !isCancelled(cancelFlag))
    {
        stretcher->process(nullptr, 0, true);
        for (;;)
        {
            const int available = stretcher->available();
            if (available <= 0)
                break;
            const size_t want = std::min(static_cast<size_t>(available),
                                         blockBuffer.size());
            float *out[1] = {blockBuffer.data()};
            const size_t got = stretcher->retrieve(out, want);
            if (got == 0)
                break;
            const size_t room =
                result.samples.size() < static_cast<size_t>(targetOutputSamples)
                    ? static_cast<size_t>(targetOutputSamples) -
                          result.samples.size()
                    : 0;
            const size_t keep = std::min(got, room);
            result.samples.insert(result.samples.end(), blockBuffer.begin(),
                                  blockBuffer.begin() +
                                      static_cast<std::ptrdiff_t>(keep));
        }
    }

    if (isCancelled(cancelFlag))
    {
        result.cancelled = true;
        return result;
    }
    if (result.samples.size() != static_cast<size_t>(targetOutputSamples))
    {
        result.error =
            "Rubber Band R3 returned " + std::to_string(result.samples.size()) +
            " samples, expected " + std::to_string(targetOutputSamples);
        result.samples.clear();
        return result;
    }
    result.ok = true;
    return result;
}

RubberBandTimeStretch::ContextResult RubberBandTimeStretch::stretchWithContextFull(
    const float *source, int sourceSamples, int sourceStartSample, int bodyStart,
    int bodyEnd, int targetOutputSamples, int contextSamples, int sampleRate,
    const std::atomic<bool> *cancelFlag)
{
    ContextResult out;
    auto failOut = [&out](const std::string &message, int version = 0) {
        out.ok = false;
        out.error = message;
        out.engineVersion = version;
        return out;
    };
    if (source == nullptr || sourceSamples <= 0 || bodyEnd <= bodyStart ||
        targetOutputSamples <= 0)
        return failOut("invalid stretch body");

    const int sliceEnd = sourceStartSample + sourceSamples;
    const int clampedBodyStart = std::max(bodyStart, sourceStartSample);
    const int clampedBodyEnd = std::min(bodyEnd, sliceEnd);
    if (clampedBodyEnd <= clampedBodyStart)
        return failOut("stretch body outside source slice");

    const int bodyStartSample = clampedBodyStart - sourceStartSample;
    const int bodyLength = clampedBodyEnd - clampedBodyStart;
    const int leftContextSample = std::max(
        0, bodyStartSample - std::max(0, contextSamples));
    const int rightContextSample = std::min(
        sourceSamples,
        clampedBodyEnd - sourceStartSample + std::max(0, contextSamples));

    const int leftContext = bodyStartSample - leftContextSample;
    const int rightContext = rightContextSample - (clampedBodyEnd - sourceStartSample);
    const int totalInput = rightContextSample - leftContextSample;
    if (totalInput <= 0)
        return failOut("empty contextual stretch span");

    const double bodyRatio = static_cast<double>(targetOutputSamples) /
                             static_cast<double>(bodyLength);
    const int leftOut =
        static_cast<int>(std::lround(static_cast<double>(leftContext) * bodyRatio));
    const int rightOut =
        static_cast<int>(std::lround(static_cast<double>(rightContext) * bodyRatio));
    const int totalOutput = leftOut + targetOutputSamples + rightOut;
    if (totalOutput <= targetOutputSamples || totalOutput <= 0)
        return failOut("invalid contextual output length");

    Result full = stretch(source + leftContextSample, totalInput, totalOutput,
                          sampleRate, cancelFlag);
    if (!full.ok || full.cancelled)
    {
        out.ok = full.ok;
        out.cancelled = full.cancelled;
        out.engineVersion = full.engineVersion;
        out.error = std::move(full.error);
        return out;
    }
    if (leftOut + targetOutputSamples > static_cast<int>(full.samples.size()))
        return failOut("context crop outside stretched output",
                       full.engineVersion);

    out.ok = true;
    out.engineVersion = full.engineVersion;
    out.samples = std::move(full.samples);
    out.bodyOffset = leftOut;
    out.bodyLength = targetOutputSamples;
    return out;
}

RubberBandTimeStretch::Result RubberBandTimeStretch::stretchWithContext(
    const float *source, int sourceSamples, int sourceStartSample, int bodyStart,
    int bodyEnd, int targetOutputSamples, int contextSamples, int sampleRate,
    const std::atomic<bool> *cancelFlag)
{
    const ContextResult full = stretchWithContextFull(
        source, sourceSamples, sourceStartSample, bodyStart, bodyEnd,
        targetOutputSamples, contextSamples, sampleRate, cancelFlag);
    Result body;
    body.ok = full.ok;
    body.cancelled = full.cancelled;
    body.engineVersion = full.engineVersion;
    body.error = full.error;
    if (!full.ok || full.cancelled)
        return body;
    if (full.bodyOffset < 0 || full.bodyOffset + full.bodyLength >
                                   static_cast<int>(full.samples.size()))
    {
        body.ok = false;
        body.error = "context crop outside stretched output";
        return body;
    }
    body.samples.assign(
        full.samples.begin() + static_cast<std::ptrdiff_t>(full.bodyOffset),
        full.samples.begin() + static_cast<std::ptrdiff_t>(full.bodyOffset +
                                                           full.bodyLength));
    return body;
}
