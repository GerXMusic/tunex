// TuneX MIDI Guide - Copyright (C) 2026 Keinoaza. AGPL-3.0.
#include "../Source/Plugin/ReaperMidiGuideLink.h"
#include "../Source/Models/MidiGuideJson.h"
#include "PlaybackCapture.h"
#include <cstdlib>

namespace
{
class Processor final : public juce::AudioProcessor, private juce::Timer
{
public:
    Processor() : AudioProcessor(BusesProperties{})
    {
        captureRequested = new juce::AudioParameterBool(
            {"capture", 1}, "Capturar", false,
            juce::AudioParameterBoolAttributes().withAutomatable(false));
        addParameter(captureRequested);
        diagnostic = std::getenv("TUNEX_C3_FIXTURE_DIR") != nullptr;
        startTimerHz(20);
    }
    ~Processor() override { stopTimer(); }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return true; }
    bool isBusesLayoutSupported(const BusesLayout& layout) const override
    {
        return layout.inputBuses.isEmpty() && layout.outputBuses.isEmpty();
    }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        playback.process(getPlayHead(), buffer.getNumSamples(), getSampleRate(),
                         isNonRealtime(), midi);
    }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    juce::VST3ClientExtensions* getVST3ClientExtensions() override { return &host; }

    juce::String name() const
    {
        const juce::SpinLock::ScopedLockType guard(nameLock);
        return userName;
    }

    void setName(const juce::String& value)
    {
        const juce::SpinLock::ScopedLockType guard(nameLock);
        userName = value.trim().substring(0, 80);
    }

    void getStateInformation(juce::MemoryBlock& destination) override
    {
        juce::XmlElement xml("TuneXMidiGuide");
        xml.setAttribute("name", name());
        copyXmlToBinary(xml, destination);
    }

    void setStateInformation(const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary(data, size))
            if (xml->hasTagName("TuneXMidiGuide"))
                setName(xml->getStringAttribute("name"));
    }

    const juce::String& status() const { return statusText; }
    const juce::String& provisionalName() const { return provisional; }
    bool canArm() const { return linked; }
    bool isArmed() const { return captureRequested->get(); }
    void toggleArm() { captureRequested->setValueNotifyingHost(linked && !isArmed() ? 1.0f : 0.0f); }

private:
    void timerCallback() override
    {
        const auto owner = host.owner();
        const auto now = juce::Time::getMillisecondCounter();
        const auto route = reaperMidiGuide::activeSession(host, owner.project, now);
        const bool identityChanged = route != linkedSession || owner.trackGuid != linkedTrack;
        const bool inspectTrack = identityChanged || now - lastHeartbeat >= 250U;
        const bool validTrack = route.isNotEmpty() &&
            (!inspectTrack || host.uniqueTrackGuids(owner.project).contains(owner.trackGuid));
        const auto session = validTrack ? route : juce::String();
        if (session != linkedSession || owner.trackGuid != linkedTrack)
        {
            linkedSession = session;
            linkedTrack = owner.trackGuid;
            provisional.clear();
            if (pass != Pass::idle)
                endPass(false, "Cancela: cambio el proyecto o la pista");
        }
        linked = session.isNotEmpty();
        if (!linked)
        {
            statusText = owner.project == nullptr ? "Pista sin enlace REAPER nativo"
                                                 : "Esperando el TuneX de este proyecto";
            if (isArmed())
                captureRequested->setValueNotifyingHost(0.0f);
            if (pass == Pass::draining && playback.collect())
                pass = Pass::idle;
            return;
        }

        auto label = name();
        if (label != lastName)
        {
            if (havePublishedName)
                host.markProjectDirty(owner.project);
            lastName = label;
            havePublishedName = true;
        }
        if (label.isEmpty())
        {
            if (provisional.isEmpty())
            {
                const auto key = "next-label/" + session;
                const auto next = host.read(key).getLargeIntValue() + 1;
                provisional = "Coros " + juce::String(next);
                host.write(key, juce::String(next));
            }
            label = provisional;
        }
        if (now - lastHeartbeat >= 250U || label != lastPresenceLabel)
        {
            lastHeartbeat = now;
            lastPresenceLabel = label;
            host.write(reaperMidiGuide::presenceKey(session, owner.trackGuid),
                       reaperMidiGuide::formatPresence(session, owner.trackGuid, instance, label, now));
        }
        updateCapture(owner, label);
    }

    enum class Pass { idle, waiting, playing, draining };

    void endPass(bool accept, const juce::String& status)
    {
        playback.stop();
        pass = Pass::draining;
        acceptOnDrain = accept;
        outcome = status;
        captureRequested->setValueNotifyingHost(0.0f);
    }

    void updateCapture(const reaperMidiGuide::Client::Owner& owner, const juce::String& label)
    {
        const auto transport = host.playState(owner.project);
        const auto currentRevision = host.projectRevision(owner.project);
        if (pass == Pass::idle && isArmed())
        {
            if (transport == 0 && currentRevision >= 0)
            {
                const auto range = host.captureRange(owner);
                if (range.valid && std::isfinite(host.quarterAt(owner.project, 0.0)))
                {
                    playback.arm(range);
                    captureSignature = range.signature;
                    projectRevision = currentRevision;
                    pass = Pass::waiting;
                    outcome.clear();
                }
                else
                {
                    outcome = "Desarma la pista y desconecta sus entradas MIDI";
                    captureRequested->setValueNotifyingHost(0.0f);
                }
            }
            else
            {
                outcome = "Deten la reproduccion antes de capturar";
                captureRequested->setValueNotifyingHost(0.0f);
            }
        }

        if (pass == Pass::waiting || pass == Pass::playing)
        {
            playback.collect();
            bool inputChanged = currentRevision < 0;
            if (!inputChanged && currentRevision != projectRevision)
            {
                const auto input = host.captureRange(owner);
                inputChanged = !input.valid || input.signature != captureSignature;
                projectRevision = currentRevision;
            }
            if (!isArmed())
                endPass(false, "Captura cancelada");
            else if (inputChanged || playback.failed() ||
                     (transport != 0 && transport != 1))
                endPass(false, "Captura descartada: cambio o salto durante la pasada");
            else if (transport == 1)
                pass = Pass::playing;
            else if (pass == Pass::playing || playback.started())
                endPass(true, {});
        }

        if (pass == Pass::draining && playback.collect())
        {
            if (acceptOnDrain)
            {
                const auto input = host.captureRange(owner);
                if (!input.valid || input.signature != captureSignature || !playback.complete())
                    outcome = "Pasada incompleta; se conserva la guia anterior";
                else
                    publishCapture(owner, label);
            }
            if (diagnostic)
                host.write("capture-test/" + linkedSession + "/" + owner.trackGuid,
                           outcome + playback.diagnostic() + " project_rev=" +
                           juce::String(projectRevision) + "/" + juce::String(currentRevision));
            pass = Pass::idle;
        }
        statusText = pass == Pass::waiting ? "Armada: inicia la reproduccion" :
                     pass == Pass::playing ? "Capturando" :
                     outcome.isNotEmpty() ? outcome : juce::String("Enlazada - guia vacia");
    }

    void publishCapture(const reaperMidiGuide::Client::Owner& owner, const juce::String& label)
    {
        GuideSource guide;
        guide.id = ("companion:" + owner.trackGuid).toStdString();
        guide.label = label.toStdString();
        guide.kind = "companion";
        guide.importedAt = juce::Time::getCurrentTime().toISO8601(true).toStdString();
        guide.trackName = host.trackName(owner).toStdString();
        guide.trackOrdinal = host.trackOrdinal(owner);
        if (!playback.makeNotes(host, owner.project, guide))
        {
            outcome = "No se pudo validar el mapa de tempo";
            return;
        }

        using midiGuideJson::quoted;
        const auto message = "{\"format\":1,\"operation\":\"commit\",\"session\":" + quoted(linkedSession) +
            ",\"trackGuid\":" + quoted(owner.trackGuid) + ",\"instance\":" + quoted(instance) +
            ",\"revision\":" + juce::String(++revision) +
            ",\"guide\":" + midiGuideJson::guideEntry(guide) + "}";
        host.write(reaperMidiGuide::commitKey(linkedSession, owner.trackGuid, "companion"), message);
        outcome = "Guia capturada: " + juce::String(guide.notes.size()) + " notas";
    }

    reaperMidiGuide::Client host;
    midiGuideCapture::PlaybackCapture playback;
    juce::AudioParameterBool* captureRequested = nullptr;
    const juce::String instance = juce::Uuid().toString();
    mutable juce::SpinLock nameLock;
    juce::String userName, provisional, statusText, outcome;
    juce::String linkedSession, linkedTrack;
    juce::String captureSignature;
    juce::String lastName, lastPresenceLabel;
    juce::uint32 lastHeartbeat = 0;
    juce::int64 revision = 0;
    int projectRevision = -1;
    Pass pass = Pass::idle;
    bool acceptOnDrain = false;
    bool diagnostic = false;
    bool havePublishedName = false;
    bool linked = false;
};

class Editor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit Editor(Processor& owner) : AudioProcessorEditor(owner), processor(owner)
    {
        title.setText("TuneX MIDI Guide", juce::dontSendNotification);
        name.setText(owner.name(), false);
        name.setInputRestrictions(80);
        name.onTextChange = [this] { processor.setName(name.getText()); };
        capture.onClick = [this] { processor.toggleArm(); };
        for (auto* element : std::initializer_list<juce::Component*>{&title, &name, &status, &capture})
            addAndMakeVisible(*element);
        setSize(320, 152);
        startTimerHz(5);
    }

    ~Editor() override { stopTimer(); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(12);
        title.setBounds(area.removeFromTop(22));
        name.setBounds(area.removeFromTop(30));
        status.setBounds(area.removeFromTop(36));
        capture.setBounds(area.removeFromTop(32).removeFromRight(120));
    }

private:
    void timerCallback() override
    {
        status.setText(processor.status(), juce::dontSendNotification);
        const auto provisional = processor.provisionalName();
        name.setTextToShowWhenEmpty(provisional.isEmpty() ? "Nombre de la guia" : provisional,
                                    juce::Colours::grey);
        capture.setEnabled(processor.canArm());
        capture.setButtonText(processor.isArmed() ? "Cancelar" : "Capturar");
    }

    Processor& processor;
    juce::Label title, status;
    juce::TextEditor name;
    juce::TextButton capture{"Capturar"};
};

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor(*this); }
} // namespace

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor; }
