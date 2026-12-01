// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// C1: comparison of Cockos' VST3 parents with the actual ARA binding.
// Built as two test components: a plain VST3 sender and a VST3-ARA receiver.

#include <juce_audio_processors/juce_audio_processors.h>
#include <pluginterfaces/vst/ivsthostapplication.h>

#include <guiddef.h>
#include <process.h>
#include <cstdlib>
#include <fstream>
#include <sstream>

struct ReaProject;
struct MediaTrack;
struct MediaItem_Take;

namespace cockos
{
using namespace Steinberg;
#include "reaper_vst3_interfaces.h"
} // namespace cockos

namespace
{
#if JucePlugin_Enable_ARA
class ProbeDocument final : public juce::ARADocumentControllerSpecialisation
{
public:
    using ARADocumentControllerSpecialisation::ARADocumentControllerSpecialisation;

    std::string session = juce::Uuid().toString().toStdString();

private:
    bool doStoreObjectsToStream(juce::ARAOutputStream&,
                                const juce::ARAStoreObjectsFilter*) noexcept override
    {
        return true;
    }

    bool doRestoreObjectsFromStream(juce::ARAInputStream&,
                                    const juce::ARARestoreObjectsFilter*) noexcept override
    {
        session = juce::Uuid().toString().toStdString();
        return true;
    }
};
#endif

class Probe final : public juce::AudioProcessor,
                   #if JucePlugin_Enable_ARA
                    public juce::AudioProcessorARAExtension,
                   #endif
                    private juce::VST3ClientExtensions,
                    private juce::Timer
{
public:
    Probe() : AudioProcessor(BusesProperties()
                                  .withInput("Input", juce::AudioChannelSet::stereo(), true)
                                  .withOutput("Output", juce::AudioChannelSet::stereo(), true))
    {
        if (const auto* path = std::getenv("TUNEX_C1_PROBE_LOG"))
        {
            logPath = path;
            suppressSource = std::getenv("TUNEX_C1_FIXTURE_COPY") != nullptr;
            startTimerHz(5);
        }
    }

    ~Probe() override
    {
        stopTimer();
        write("destroy");
        if (host != nullptr)
            host->release();
    }

    const juce::String getName() const override { return JucePlugin_Name; }
    void prepareToPlay(double rate, int blockSize) override
    {
       #if JucePlugin_Enable_ARA
        prepareToPlayForARA(rate, blockSize, getTotalNumOutputChannels(), getProcessingPrecision());
       #else
        juce::ignoreUnused(rate, blockSize);
       #endif
    }
    void releaseResources() override
    {
       #if JucePlugin_Enable_ARA
        releaseResourcesForARA();
       #endif
    }
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    bool hasEditor() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}
   #if JucePlugin_Enable_ARA
    juce::AudioProcessorARAExtension* getARAClientExtensions() override { return this; }
   #endif
    juce::VST3ClientExtensions* getVST3ClientExtensions() override { return this; }

private:
    void setIHostApplication(Steinberg::FUnknown* context) override
    {
        void* application = nullptr;
        if (context != nullptr)
            context->queryInterface(INLINE_UID_OF(cockos::IReaperHostApplication), &application);
        if (host != nullptr)
            host->release();
        host = static_cast<cockos::IReaperHostApplication*>(application);
    }

    template <typename Function>
    Function api(const char* name) const
    {
        return reinterpret_cast<Function>(host->getReaperApi(name));
    }

    void timerCallback() override
    {
        if (host == nullptr)
        {
            write("no_cockos_host");
            return;
        }

        const auto enumerate = api<ReaProject* (*)(int, char*, int)>("EnumProjects");
        const auto validate = api<bool (*)(ReaProject*, void*, const char*)>("ValidatePtr2");
        const auto trackInfo = api<void* (*)(MediaTrack*, const char*, void*)>("GetSetMediaTrackInfo");
        const auto trackString = api<bool (*)(MediaTrack*, const char*, char*, bool)>("GetSetMediaTrackInfo_String");
        const auto takeInfo = api<void* (*)(MediaItem_Take*, const char*, void*)>("GetSetMediaItemTakeInfo");
        const auto extension = api<int (*)(ReaProject*, const char*, const char*, char*, int)>("GetProjExtState");
        const auto guid = api<const GUID* (*)(MediaTrack*)>("GetTrackGUID");
        const auto formatGuid = api<void (*)(const GUID*, char*)>("guidToString");
        const auto getVolatile = api<const char* (*)(const char*, const char*)>("GetExtState");
        const auto setVolatile = api<void (*)(const char*, const char*, const char*, bool)>("SetExtState");
        if (enumerate == nullptr || validate == nullptr || trackInfo == nullptr || trackString == nullptr ||
            takeInfo == nullptr || extension == nullptr || guid == nullptr || formatGuid == nullptr ||
            getVolatile == nullptr || setVolatile == nullptr)
        {
            write("missing_cockos_api");
            return;
        }

        auto* directTrack = static_cast<MediaTrack*>(host->getReaperParent(1));
        auto* take = static_cast<MediaItem_Take*>(host->getReaperParent(2));
        auto* project = static_cast<ReaProject*>(host->getReaperParent(3));
        bool openProject = false;
        for (int tab = 0; auto* candidate = enumerate(tab, nullptr, 0); ++tab)
            openProject |= candidate == project;
        auto* track = directTrack;
        if (openProject && take != nullptr && validate(project, take, "MediaItem_Take*"))
        {
            auto* takeTrack = static_cast<MediaTrack*>(takeInfo(take, "P_TRACK", nullptr));
            track = directTrack == nullptr || directTrack == takeTrack ? takeTrack : nullptr;
        }
        const bool validTrack = openProject && track != nullptr &&
                                validate(project, track, "MediaTrack*");
        const bool sameParent = validTrack && trackInfo(track, "P_PROJECT", nullptr) == project;

        char projectMarker[64] {};
        char trackGuid[64] {};
        if (openProject)
            extension(project, "TuneXC1Probe", "project", projectMarker, sizeof(projectMarker));
        if (sameParent)
        {
            if (const auto* value = guid(track))
                formatGuid(value, trackGuid);
        }

        std::ostringstream line;
        line << "context project=" << project << " active=" << enumerate(-1, nullptr, 0)
             << " track=" << track << " verified=" << sameParent
             << " marker=" << projectMarker << " guid=" << trackGuid
             << " direct=" << directTrack << " take=" << take;
       #if JucePlugin_Enable_ARA
        auto* document = getDocumentController();
        line << " role=" << (isPlaybackRenderer() ? "playback" : isEditorView() ? "editor" : "none")
             << " doc=" << document;
        if (auto* renderer = getPlaybackRenderer())
        {
            for (auto* region : renderer->getPlaybackRegions<juce::ARAPlaybackRegion>())
                if (const auto* sequence = region->getRegionSequence())
                    line << " sequence=" << sequence;
        }
       #else
        line << " role=none doc=none";
       #endif

        // Exercise the proposed process-local rendezvous with sentinel values.
        // The producer does not use the active tab or read the ARA object.
        constexpr auto routes = "TuneXC1ProbeRoutes";
        constexpr auto deliveries = "TuneXC1ProbeDeliveries";
        std::ostringstream projectKey;
        projectKey << project;
       #if JucePlugin_Enable_ARA
        if (openProject && document != nullptr && projectMarker[0] != '\0')
        {
            auto* model = ProbeDocument::getSpecialisedDocumentController<ProbeDocument>(document);
            setVolatile(routes, projectKey.str().c_str(), model->session.c_str(), false);
            const auto* observed = getVolatile(deliveries, model->session.c_str());
            line << " session=" << model->session << " received="
                 << (observed == nullptr || *observed == '\0' ? "none" : observed);
        }
       #else
        if (sameParent && !suppressSource)
        {
            char source[4096] {};
            if (trackString(track, "P_EXT:TuneXC1Source", source, false) && source[0] == '1')
            {
                const auto* route = getVolatile(routes, projectKey.str().c_str());
                if (route != nullptr && *route != '\0')
                {
                    const std::string session(route);
                    const auto payload = std::string(projectMarker) + ":" + trackGuid + ":" +
                                         instanceId.toString().toStdString();
                    setVolatile(deliveries, session.c_str(), payload.c_str(), false);
                    line << " delivered=" << session;
                }
            }
        }
       #endif
        write(line.str());
    }

    void write(const std::string& line)
    {
        if (logPath.empty() || line == lastLine)
            return;
        lastLine = line;
        std::ofstream log(logPath, std::ios::app);
        log << "pid=" << _getpid() << " instance=" << instanceId.toString().toStdString()
            << ' ' << line << '\n';
    }

    const juce::Uuid instanceId;
    cockos::IReaperHostApplication* host = nullptr;
    std::string logPath;
    std::string lastLine;
    bool suppressSource = false;
};
} // namespace

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new Probe;
}

#if JucePlugin_Enable_ARA
const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory()
{
    return juce::ARADocumentControllerSpecialisation::createARAFactory<ProbeDocument>();
}
#endif
