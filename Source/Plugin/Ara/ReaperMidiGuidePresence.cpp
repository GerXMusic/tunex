// TuneX - Copyright (C) 2026 Keinoaza. AGPL-3.0.
#include "../PluginProcessor.h"
#include "../ARADocumentController.h"
#include "../../App/Interfaces/IMainView.h"
#include "../../Models/MidiGuideSourceRules.h"

#if (JUCE_WINDOWS || JUCE_MAC) && JucePlugin_Enable_ARA
namespace
{
PitchNetDocumentController* controllerOf(const PitchNetAudioProcessor& processor)
{
    if (auto* controller = processor.getDocumentController())
        return juce::ARADocumentControllerSpecialisation::
            getSpecialisedDocumentController<PitchNetDocumentController>(controller);
    return nullptr;
}
}

void PitchNetAudioProcessor::refreshReaperGuideLink()
{
    if (auto* controller = controllerOf(*this); controller != nullptr && controller->getDocument() != nullptr)
        controller->refreshReaperGuidePresence(*this);
}

void PitchNetAudioProcessor::detachReaperGuideLink()
{
    if (auto* controller = controllerOf(*this))
        controller->forgetReaperGuideBinding(*this);
}

void PitchNetDocumentController::forgetReaperGuideBinding(const PitchNetAudioProcessor& processor)
{
    const auto removed = reaperGuideBindings.erase(&processor);
    if (removed != 0 && reaperGuideBindings.empty())
        retireReaperGuideRoute(processor);
}

juce::String PitchNetDocumentController::reaperGuideKeyForSequence(
    const juce::ARARegionSequence* sequence) const
{
    juce::String key;
    for (const auto& item : reaperGuideBindings)
    {
        if (item.second.sequence != sequence)
            continue;
        if (key.isNotEmpty() && key != item.second.key)
            return {};
        key = item.second.key;
    }
    if (key.isNotEmpty())
        for (const auto& item : reaperGuideBindings)
            if (item.second.sequence != nullptr && item.second.sequence != sequence && item.second.key == key)
                return {};
    return key;
}

void PitchNetDocumentController::retireReaperGuideRoute(const PitchNetAudioProcessor& processor)
{
    if (reaperGuideSession.isEmpty())
        return;
    const auto& host = processor.getReaperGuideHost();
    if (host.read(reaperGuideRoute) == reaperGuideSession)
        host.erase(reaperGuideRoute);
    host.erase("alive/" + reaperGuideSession);
    reaperGuideRoute.clear();
    reaperGuideSession.clear();
    midiGuideStore.setVerifiedGuideSession({});
}

void PitchNetDocumentController::refreshReaperGuidePresence(const PitchNetAudioProcessor& processor)
{
    const auto& host = processor.getReaperGuideHost();
    const auto owner = host.owner();
    if (owner.project == nullptr)
    {
        forgetReaperGuideBinding(processor);
        return;
    }
    if (hostEditing)
        return;

    const auto tracks = host.uniqueTrackGuids(owner.project);
    if (!tracks.contains(owner.trackGuid))
    {
        forgetReaperGuideBinding(processor);
        return;
    }

    const auto route = reaperMidiGuide::routeKey(owner.project);
    const auto now = juce::Time::getMillisecondCounter();
    const auto currentSession = reaperMidiGuide::activeSession(host, owner.project, now);
    if (currentSession.isNotEmpty() && currentSession != reaperGuideSession)
        return;
    if (route != reaperGuideRoute || reaperGuideNeedsNewSession)
    {
        retireReaperGuideRoute(processor);
        reaperGuideBindings.clear();
        reaperGuideRoute = route;
        reaperGuideNeedsNewSession = false;
        reaperGuideSession = juce::Uuid().toString();
    }

    const juce::ARARegionSequence* sequence = nullptr;
    if (auto* renderer = processor.getPlaybackRenderer())
    {
        for (auto* region : renderer->getPlaybackRegions<juce::ARAPlaybackRegion>())
        {
            auto* next = region->getRegionSequence();
            if (sequence != nullptr && sequence != next)
            {
                sequence = nullptr;
                break;
            }
            sequence = next;
        }
    }
    reaperGuideBindings[&processor] = {
        sequence, midiGuideRules::verifiedReaperTrackKey(owner.trackGuid)};

    // Only one validated processor services each document per tick. Each
    // playback renderer can still update its track binding independently.
    if (reaperGuideBindings.begin()->first != &processor)
        return;

    midiGuideStore.setVerifiedGuideSession(reaperGuideSession);
    if (host.read(route) != reaperGuideSession)
        host.write(route, reaperGuideSession);
    host.write("alive/" + reaperGuideSession, juce::String(static_cast<juce::int64>(now)));
    juce::StringArray sources;
    bool captured = false;
    for (const auto& guid : tracks)
    {
        for (const auto* origin : {"reaper", "companion"})
        {
            const auto key = reaperMidiGuide::commitKey(reaperGuideSession, guid, origin);
            const auto message = host.read(key);
            if (message.isNotEmpty())
            {
                captured |= midiGuideStore.acceptVerifiedGuideCommit(message, guid);
                host.erase(key);
            }
        }
        auto label = reaperMidiGuide::readPresence(host, reaperGuideSession, guid, now);
        if (label.isNotEmpty())
            sources.add(std::move(label));
    }
    const bool presenceChanged = midiGuideStore.setCompanionPresences(std::move(sources));
    if (const auto changes = midiGuideStore.getVerifiedGuideChanges(); changes != lastMarkedReaperGuideChange)
    {
        host.markProjectDirty(owner.project);
        lastMarkedReaperGuideChange = changes;
    }
    if (presenceChanged || captured)
        if (auto* view = getMainComponent())
            view->midiGuidesChanged();
}
#endif
