// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// C1: comparison of Cockos' VST3 parents with the actual ARA binding.
// The same test component is inserted both as plain VST3 and as VST3-ARA.

#include <juce_audio_processors/juce_audio_processors.h>
#include <pluginterfaces/vst/ivsthostapplication.h>

#include <guiddef.h>
#include <process.h>
#include <cstdlib>
#include <fstream>
#include <sstream>

struct ReaProject;
struct MediaTrack;

namespace cockos
{
using namespace Steinberg;
#include "reaper_vst3_interfaces.h"
} // namespace cockos

namespace
{
class ProbeDocument final : public juce::ARADocumentControllerSpecialisation
{
public:
    using ARADocumentControllerSpecialisation::ARADocumentControllerSpecialisation;

private:
    bool doStoreObjectsToStream(juce::ARAOutputStream&,
                                const juce::ARAStoreObjectsFilter*) noexcept override
    {
        return true;
    }

    bool doRestoreObjectsFromStream(juce::ARAInputStream&,
                                    const juce::ARARestoreObjectsFilter*) noexcept override
    {
        return true;
    }
};

class Probe final : public juce::AudioProcessor,
                    public juce::AudioProcessorARAExtension,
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

    const juce::String getName() const override { return "TuneX Identity Probe"; }
    void prepareToPlay(double rate, int blockSize) override
    {
        prepareToPlayForARA(rate, blockSize, getTotalNumOutputChannels(), getProcessingPrecision());
    }
    void releaseResources() override { releaseResourcesForARA(); }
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
    juce::AudioProcessorARAExtension* getARAClientExtensions() override { return this; }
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
        const auto extension = api<int (*)(ReaProject*, const char*, const char*, char*, int)>("GetProjExtState");
        const auto guid = api<const GUID* (*)(MediaTrack*)>("GetTrackGUID");
        const auto formatGuid = api<void (*)(const GUID*, char*)>("guidToString");
        if (enumerate == nullptr || validate == nullptr || trackInfo == nullptr ||
            extension == nullptr || guid == nullptr || formatGuid == nullptr)
        {
            write("missing_cockos_api");
            return;
        }

        auto* track = static_cast<MediaTrack*>(host->getReaperParent(1));
        auto* project = static_cast<ReaProject*>(host->getReaperParent(3));
        bool openProject = false;
        for (int tab = 0; auto* candidate = enumerate(tab, nullptr, 0); ++tab)
            openProject |= candidate == project;
        const bool validTrack = openProject && track != nullptr &&
                                validate(project, track, "MediaTrack*");
        const bool sameParent = validTrack && trackInfo(track, "P_PROJECT", nullptr) == project;

        char projectMarker[64] {};
        char trackGuid[64] {};
        if (sameParent)
        {
            extension(project, "TuneXC1Probe", "project", projectMarker, sizeof(projectMarker));
            if (const auto* value = guid(track))
                formatGuid(value, trackGuid);
        }

        std::ostringstream line;
        line << "context project=" << project << " active=" << enumerate(-1, nullptr, 0)
             << " track=" << track << " verified=" << sameParent
             << " marker=" << projectMarker << " guid=" << trackGuid;
        if (auto* renderer = getPlaybackRenderer())
        {
            line << " doc=" << renderer->getDocumentController();
            for (auto* region : renderer->getPlaybackRegions<juce::ARAPlaybackRegion>())
                if (const auto* sequence = region->getRegionSequence())
                    line << " sequence=" << sequence;
        }
        else
        {
            line << " doc=none";
        }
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
};
} // namespace

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new Probe;
}

const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory()
{
    return juce::ARADocumentControllerSpecialisation::createARAFactory<ProbeDocument>();
}
