// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#include "SpyLog.h"

#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace
{
using namespace Steinberg;
using namespace Steinberg::Vst;

constexpr TUID pluginId = INLINE_UID(0x0AA7C1F5, 0x7B254953, 0x97C41E35, 0x83D911A1);
constexpr auto pluginName = "TuneX Spy";
constexpr auto vendor = "Keinoaza";

bool sameId(const char* a, const char* b)
{
    return std::memcmp(a, b, sizeof(TUID)) == 0;
}

bool isMidiInput(MediaType type, BusDirection direction, int32 index)
{
    return type == kEvent && direction == kInput && index == 0;
}

spy::Mode processMode(int32 mode)
{
    switch (mode)
    {
        case kRealtime: return spy::Mode::realtime;
        case kPrefetch: return spy::Mode::prefetch;
        case kOffline: return spy::Mode::offline;
        default: return spy::Mode::unknown;
    }
}

spy::Transport transportState(const ProcessContext* context)
{
    if (!context)
        return spy::Transport::unknown;
    if (context->state & ProcessContext::kRecording)
        return spy::Transport::recording;
    if (context->state & ProcessContext::kPlaying)
        return spy::Transport::playing;
    return spy::Transport::stopped;
}

bool isPlaying(spy::Transport transport)
{
    return transport == spy::Transport::playing || transport == spy::Transport::recording;
}

void includePosition(double position, double& first, double& last)
{
    if (!std::isfinite(position))
        return;
    first = std::isfinite(first) ? std::min(first, position) : position;
    last = std::isfinite(last) ? std::max(last, position) : position;
}

class Spy final : public IComponent, public IAudioProcessor, public IProcessContextRequirements,
                  public IEditController
{
public:
    tresult PLUGIN_API queryInterface(const TUID id, void** object) override
    {
        if (!object)
            return kInvalidArgument;
        *object = nullptr;
        if (sameId(id, INLINE_UID_OF(IComponent)) || sameId(id, INLINE_UID_OF(IPluginBase))
            || sameId(id, INLINE_UID_OF(FUnknown)))
            *object = static_cast<IComponent*>(this);
        else if (sameId(id, INLINE_UID_OF(IAudioProcessor)))
            *object = static_cast<IAudioProcessor*>(this);
        else if (sameId(id, INLINE_UID_OF(IProcessContextRequirements)))
            *object = static_cast<IProcessContextRequirements*>(this);
        else if (sameId(id, INLINE_UID_OF(IEditController)))
            *object = static_cast<IEditController*>(this);
        else
            return kNoInterface;
        addRef();
        return kResultOk;
    }

    uint32 PLUGIN_API addRef() override { return ++references; }
    uint32 PLUGIN_API release() override
    {
        const auto remaining = --references;
        if (remaining == 0)
            delete this;
        return remaining;
    }

    tresult PLUGIN_API initialize(FUnknown*) override
    {
        try
        {
            log.start();
            return kResultOk;
        }
        catch (...)
        {
            return kInternalError;
        }
    }

    tresult PLUGIN_API terminate() override { log.close(); return kResultOk; }
    tresult PLUGIN_API getControllerClassId(TUID) override { return kResultFalse; }
    tresult PLUGIN_API setIoMode(IoMode) override { return kResultOk; }
    tresult PLUGIN_API setActive(TBool) override { return kResultOk; }
    tresult PLUGIN_API setState(IBStream*) override { return kResultOk; }
    tresult PLUGIN_API getState(IBStream*) override { return kResultOk; }

    int32 PLUGIN_API getBusCount(MediaType type, BusDirection direction) override
    {
        return isMidiInput(type, direction, 0) ? 1 : 0;
    }

    tresult PLUGIN_API getBusInfo(MediaType type, BusDirection direction, int32 index,
                                  BusInfo& info) override
    {
        if (!isMidiInput(type, direction, index))
            return kInvalidArgument;
        info = {};
        info.mediaType = type;
        info.direction = direction;
        info.channelCount = 16;
        const TChar inputName[] = { 'M', 'I', 'D', 'I', ' ', 'I', 'n', '\0' };
        std::copy(std::begin(inputName), std::end(inputName), info.name);
        info.busType = kMain;
        info.flags = BusInfo::kDefaultActive;
        return kResultOk;
    }

    tresult PLUGIN_API activateBus(MediaType type, BusDirection direction, int32 index,
                                 TBool) override
    {
        return isMidiInput(type, direction, index) ? kResultOk : kInvalidArgument;
    }

    tresult PLUGIN_API getRoutingInfo(RoutingInfo&, RoutingInfo&) override { return kNotImplemented; }
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement*, int32 inputs,
                                         SpeakerArrangement*, int32 outputs) override
    {
        return inputs == 0 && outputs == 0 ? kResultOk : kResultFalse;
    }

    tresult PLUGIN_API getBusArrangement(BusDirection, int32, SpeakerArrangement&) override
    {
        return kInvalidArgument;
    }

    tresult PLUGIN_API canProcessSampleSize(int32 size) override
    {
        return size == kSample32 || size == kSample64 ? kResultOk : kResultFalse;
    }

    uint32 PLUGIN_API getLatencySamples() override { return 0; }
    uint32 PLUGIN_API getTailSamples() override { return kNoTail; }
    tresult PLUGIN_API setupProcessing(ProcessSetup& setup) override
    {
        sampleRate = setup.sampleRate;
        configuredMode = processMode(setup.processMode);
        return kResultOk;
    }

    tresult PLUGIN_API setProcessing(TBool active) override
    {
        spy::Block block;
        block.sequence = sequence;
        block.marker = active ? spy::Marker::processingStart : spy::Marker::processingStop;
        if (active)
        {
            firstBlock = true;
            mode = configuredMode;
            transport = spy::Transport::unknown;
        }
        block.mode = mode;
        block.transport = transport;
        log.push(block);
        return kResultOk;
    }

    uint32 PLUGIN_API getProcessContextRequirements() override
    {
        return kNeedProjectTimeMusic | kNeedTempo | kNeedTransportState;
    }

    tresult PLUGIN_API process(ProcessData& data) override
    {
        spy::Block block;
        block.sequence = ++sequence;
        block.mode = processMode(data.processMode);
        block.transport = transportState(data.processContext);
        if (isPlaying(block.transport) && !isPlaying(transport))
            block.marker = spy::Marker::play;
        else if (block.transport == spy::Transport::stopped && isPlaying(transport))
            block.marker = spy::Marker::stop;
        else if (firstBlock)
            block.marker = spy::Marker::firstBlock;
        else if (block.transport != transport || block.mode != mode)
            block.marker = spy::Marker::change;

        firstBlock = false;
        transport = block.transport;
        mode = block.mode;

        if (const auto* context = data.processContext)
        {
            if (context->state & ProcessContext::kProjectTimeMusicValid)
                block.blockPpq = context->projectTimeMusic;
            if (context->state & ProcessContext::kTempoValid)
                block.tempo = context->tempo;
        }

        if (auto* events = data.inputEvents)
        {
            const auto count = events->getEventCount();
            for (int32 i = 0; i < count; ++i)
            {
                Event event{};
                if (events->getEvent(i, event) != kResultOk)
                    continue;
                ++block.events;
                block.noteOn += event.type == Event::kNoteOnEvent;
                block.noteOff += event.type == Event::kNoteOffEvent;
                block.live += (event.flags & Event::kIsLive) != 0;
                includePosition(event.ppqPosition, block.firstPpq, block.lastPpq);
                if (sampleRate > 0.0 && block.tempo > 0.0)
                {
                    const auto ppq = block.blockPpq + event.sampleOffset * block.tempo / (60.0 * sampleRate);
                    includePosition(ppq, block.firstOffsetPpq, block.lastOffsetPpq);
                }
            }
        }
        if (block.events != 0 || block.marker != spy::Marker::none)
            log.push(block);
        return kResultOk;
    }

    tresult PLUGIN_API setComponentState(IBStream*) override { return kResultOk; }
    int32 PLUGIN_API getParameterCount() override { return 0; }
    tresult PLUGIN_API getParameterInfo(int32, ParameterInfo&) override { return kInvalidArgument; }
    tresult PLUGIN_API getParamStringByValue(ParamID, ParamValue, String128) override { return kInvalidArgument; }
    tresult PLUGIN_API getParamValueByString(ParamID, TChar*, ParamValue&) override { return kInvalidArgument; }
    ParamValue PLUGIN_API normalizedParamToPlain(ParamID, ParamValue value) override { return value; }
    ParamValue PLUGIN_API plainParamToNormalized(ParamID, ParamValue value) override { return value; }
    ParamValue PLUGIN_API getParamNormalized(ParamID) override { return 0.0; }
    tresult PLUGIN_API setParamNormalized(ParamID, ParamValue) override { return kInvalidArgument; }
    tresult PLUGIN_API setComponentHandler(IComponentHandler*) override { return kResultOk; }
    IPlugView* PLUGIN_API createView(FIDString) override { return nullptr; }

private:
    std::atomic<uint32> references{1};
    spy::Log log;
    double sampleRate = 0.0;
    std::uint64_t sequence = 0;
    spy::Mode configuredMode = spy::Mode::unknown;
    spy::Mode mode = spy::Mode::unknown;
    spy::Transport transport = spy::Transport::unknown;
    bool firstBlock = true;
};

class Factory final : public IPluginFactory2
{
public:
    tresult PLUGIN_API queryInterface(const TUID id, void** object) override
    {
        if (!object)
            return kInvalidArgument;
        *object = nullptr;
        if (!sameId(id, INLINE_UID_OF(IPluginFactory2))
            && !sameId(id, INLINE_UID_OF(IPluginFactory))
            && !sameId(id, INLINE_UID_OF(FUnknown)))
            return kNoInterface;
        *object = static_cast<IPluginFactory2*>(this);
        return kResultOk;
    }

    // La factoría es estática y vive mientras esté cargado el módulo.
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    int32 PLUGIN_API countClasses() override { return 1; }

    tresult PLUGIN_API getFactoryInfo(PFactoryInfo* info) override
    {
        if (!info)
            return kInvalidArgument;
        *info = { vendor, "", "", PFactoryInfo::kNoFlags };
        return kResultOk;
    }

    tresult PLUGIN_API getClassInfo(int32 index, PClassInfo* info) override
    {
        if (index != 0 || !info)
            return kInvalidArgument;
        *info = { pluginId, PClassInfo::kManyInstances, kVstAudioEffectClass, pluginName };
        return kResultOk;
    }

    tresult PLUGIN_API getClassInfo2(int32 index, PClassInfo2* info) override
    {
        if (index != 0 || !info)
            return kInvalidArgument;
        *info = { pluginId, PClassInfo::kManyInstances, kVstAudioEffectClass, pluginName, 0,
                  PlugType::kFxTools, vendor, "0.1.0", kVstVersionString };
        return kResultOk;
    }

    tresult PLUGIN_API createInstance(FIDString id, FIDString interfaceId, void** object) override
    {
        if (!object)
            return kInvalidArgument;
        *object = nullptr;
        if (!sameId(id, pluginId))
            return kNoInterface;
        auto* spy = new (std::nothrow) Spy;
        if (!spy)
            return kOutOfMemory;
        const auto result = spy->queryInterface(interfaceId, object);
        spy->release();
        return result;
    }
};
}

extern "C" __declspec(dllexport) bool InitDll() { return true; }
extern "C" __declspec(dllexport) bool ExitDll() { return true; }

extern "C" __declspec(dllexport) Steinberg::IPluginFactory* PLUGIN_API GetPluginFactory()
{
    static Factory factory;
    return &factory;
}
