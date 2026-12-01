// TuneX - Copyright (C) 2026 Keinoaza. AGPL-3.0.
#include "../PluginProcessor.h"
#include "../ARADocumentController.h"
#include "../../App/Interfaces/IMainView.h"

#if JUCE_WINDOWS && JucePlugin_Enable_ARA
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
}

void PitchNetDocumentController::refreshReaperGuidePresence(const PitchNetAudioProcessor& processor)
{
    const auto& host = processor.getReaperGuideHost();
    const auto owner = host.owner();
    juce::StringArray sources;
    if (owner.project != nullptr)
    {
        const auto route = reaperMidiGuide::routeKey(owner.project);
        if (route != reaperGuideRoute || reaperGuideNeedsNewSession)
        {
            retireReaperGuideRoute(processor);
            reaperGuideRoute = route;
            reaperGuideNeedsNewSession = false;
        }
        if (reaperGuideSession.isEmpty())
            reaperGuideSession = juce::Uuid().toString();
        if (host.read(route) != reaperGuideSession)
            host.write(route, reaperGuideSession);

        const auto now = juce::Time::getMillisecondCounter();
        host.write("alive/" + reaperGuideSession, juce::String(static_cast<juce::int64>(now)));
        for (const auto& guid : host.uniqueTrackGuids(owner.project))
        {
            auto label = reaperMidiGuide::readPresence(host, reaperGuideSession, guid, now);
            if (label.isNotEmpty())
                sources.add(std::move(label));
        }
    }
    else
        retireReaperGuideRoute(processor);
    if (midiGuideStore.setCompanionPresences(std::move(sources)))
        if (auto* view = getMainComponent())
            view->midiGuidesChanged();
}
#endif
