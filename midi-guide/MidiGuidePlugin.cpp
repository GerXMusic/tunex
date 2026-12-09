// TuneX MIDI Guide - Copyright (C) 2026 Germán Aguirre (GerX). AGPL-3.0.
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
        importRequested = new juce::AudioParameterBool(
            {"import", 1}, "Importar", false,
            juce::AudioParameterBoolAttributes().withAutomatable(false));
        addParameter(importRequested);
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
    bool canImport() const { return linked && pass == Pass::idle; }
    bool isArmed() const { return captureRequested->get(); }
    void toggleArm() { captureRequested->setValueNotifyingHost(linked && !isArmed() ? 1.0f : 0.0f); }
    void requestImport()
    {
        if (linked && pass == Pass::idle)
            importRequested->setValueNotifyingHost(1.0f);
    }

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
            if (importRequested->get())
                importRequested->setValueNotifyingHost(0.0f);
            lastImportRequest = false;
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
        updateImport(owner, label);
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

    enum class Transport { stopped, playing, paused, recording, unknown };

    static Transport classify(int state)
    {
        if (state < 0)
            return Transport::unknown;
        if ((state & 4) != 0)
            return Transport::recording;
        if ((state & 2) != 0)
            return Transport::paused;
        if ((state & 1) != 0)
            return Transport::playing;
        return Transport::stopped;
    }

    static juce::String seconds(double value)
    {
        return juce::String(value, 3) + " s";
    }

    void updateCapture(const reaperMidiGuide::Client::Owner& owner, const juce::String& label)
    {
        const auto transport = classify(host.playState(owner.project));
        const auto currentRevision = host.projectRevision(owner.project);
        if (pass == Pass::idle && isArmed())
        {
            if (transport == Transport::stopped && currentRevision >= 0)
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
                    outcome = "Desarma la pista y desconecta sus entradas MIDI; no se envio ninguna guia";
                    captureRequested->setValueNotifyingHost(0.0f);
                }
            }
            else
            {
                outcome = transport == Transport::paused
                    ? "Pausa no arma: deten el transporte; no se envio ninguna guia"
                    : "Deten la reproduccion antes de capturar; no se envio ninguna guia";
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
                endPass(false, "Captura cancelada; no se envio ninguna guia");
            else if (inputChanged || playback.failed())
                endPass(false, "Captura descartada: cambio o salto durante la pasada; no se envio ninguna guia");
            else if (transport == Transport::recording || transport == Transport::unknown)
                endPass(false, "Captura descartada: grabacion o estado no valido; no se envio ninguna guia");
            else if (transport == Transport::playing)
                pass = Pass::playing;
            else if (transport == Transport::paused)
            {
                if (pass == Pass::playing || playback.started())
                    endPass(true, {}); // Pausa cierra la pasada; complete() decide.
                else
                    endPass(false, "Captura cancelada: pausa antes de la reproduccion; no se envio ninguna guia");
            }
            else if (transport == Transport::stopped &&
                     (pass == Pass::playing || playback.started()))
                endPass(true, {});
        }

        if (pass == Pass::draining && playback.collect())
        {
            if (acceptOnDrain)
            {
                const auto input = host.captureRange(owner);
                if (!input.valid || input.signature != captureSignature)
                    outcome = "Cambio el rango MIDI; se conserva la guia anterior. No se envio ninguna guia";
                else if (!playback.complete())
                    outcome = incomplete(input) + " No se envio ninguna guia";
                else
                    publishCapture(owner, label);
            }
            else if (outcome.isEmpty())
                outcome = "No se envio ninguna guia";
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

    juce::String incomplete(const reaperMidiGuide::Client::CaptureRange& input) const
    {
        const double expectBegin = input.noteBounded ? input.noteBegin : input.begin;
        const double expectEnd = input.noteBounded ? input.noteEnd : input.end;
        constexpr double tolerance = 0.001;
        if (playback.firstTime() > expectBegin + tolerance)
            return "La reproduccion empezo en " + seconds(playback.firstTime()) +
                   ", despues de " + seconds(expectBegin) + ".";
        if (playback.endTime() < expectEnd - tolerance)
            return "La reproduccion termino en " + seconds(playback.endTime()) +
                   ", antes de " + seconds(expectEnd) + ".";
        return "Pasada incompleta; se conserva la guia anterior.";
    }

    void updateImport(const reaperMidiGuide::Client::Owner& owner, const juce::String& label)
    {
        if (!importRequested->get())
        {
            lastImportRequest = false;
            return;
        }
        if (lastImportRequest)
            return;
        lastImportRequest = true;
        performImport(owner, label);
        importRequested->setValueNotifyingHost(0.0f);
        if (diagnostic)
            host.write("import-test/" + linkedSession + "/" + owner.trackGuid, outcome);
    }

    void performImport(const reaperMidiGuide::Client::Owner& owner, const juce::String& label)
    {
        if (pass != Pass::idle)
        {
            outcome = "Espera a que termine la captura; no se importo ninguna guia";
            return;
        }
        const auto read = host.readTrackNotes(owner);
        if (!read.valid)
        {
            outcome = read.error + "; no se importo ninguna guia";
            return;
        }
        if (read.notes.empty())
        {
            outcome = "La pista no tiene notas MIDI sin silenciar; no se importo ninguna guia";
            return;
        }
        // Revalidar dueño y sesión después de la lectura completa.
        const auto again = host.owner();
        const auto now = juce::Time::getMillisecondCounter();
        const auto route = reaperMidiGuide::activeSession(host, again.project, now);
        if (again.project != owner.project || again.trackGuid != owner.trackGuid ||
            route != linkedSession ||
            !host.uniqueTrackGuids(again.project).contains(again.trackGuid))
        {
            outcome = "Cambio el proyecto o la pista; no se importo ninguna guia";
            return;
        }
        std::vector<GuideNote> notes;
        notes.reserve(read.notes.size());
        for (const auto& note : read.notes)
            notes.push_back({note.startQuarter, note.endQuarter,
                             static_cast<float>(note.pitch),
                             static_cast<float>(note.velocity)});
        publishNotes(again, label, std::move(notes));
        outcome = "Guia importada: " + juce::String(read.notes.size()) + " notas";
    }

    void publishNotes(const reaperMidiGuide::Client::Owner& owner, const juce::String& label,
                      std::vector<GuideNote> notes)
    {
        GuideSource guide;
        guide.id = ("companion:" + owner.trackGuid).toStdString();
        guide.label = label.toStdString();
        guide.kind = "companion";
        guide.importedAt = juce::Time::getCurrentTime().toISO8601(true).toStdString();
        guide.trackName = host.trackName(owner).toStdString();
        guide.trackOrdinal = host.trackOrdinal(owner);
        guide.notes = std::move(notes);

        using midiGuideJson::quoted;
        const auto message = "{\"format\":1,\"operation\":\"commit\",\"session\":" + quoted(linkedSession) +
            ",\"trackGuid\":" + quoted(owner.trackGuid) + ",\"instance\":" + quoted(instance) +
            ",\"revision\":" + juce::String(++revision) +
            ",\"guide\":" + midiGuideJson::guideEntry(guide) + "}";
        host.write(reaperMidiGuide::commitKey(linkedSession, owner.trackGuid, "companion"), message);
        if (diagnostic)
        {
            host.write("publish-test/" + linkedSession + "/" + owner.trackGuid + "/commit", message);
            host.write("import-test/" + linkedSession + "/" + owner.trackGuid + "/commit", message);
        }
    }

    void publishCapture(const reaperMidiGuide::Client::Owner& owner, const juce::String& label)
    {
        GuideSource captured;
        if (!playback.makeNotes(host, owner.project, captured))
        {
            outcome = "No se pudo validar el mapa de tempo; no se envio ninguna guia";
            return;
        }
        const auto count = captured.notes.size();
        publishNotes(owner, label, std::move(captured.notes));
        outcome = "Guia capturada: " + juce::String(count) + " notas";
    }

    reaperMidiGuide::Client host;
    midiGuideCapture::PlaybackCapture playback;
    juce::AudioParameterBool* captureRequested = nullptr;
    juce::AudioParameterBool* importRequested = nullptr;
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
    bool lastImportRequest = false;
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
        importButton.onClick = [this] { processor.requestImport(); };
        for (auto* element : std::initializer_list<juce::Component*>{
                 &title, &name, &status, &importButton, &capture})
            addAndMakeVisible(*element);
        setSize(360, 200);
        startTimerHz(5);
    }

    ~Editor() override { stopTimer(); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(12);
        title.setBounds(area.removeFromTop(22));
        name.setBounds(area.removeFromTop(30));
        status.setBounds(area.removeFromTop(56));
        auto buttons = area.removeFromTop(34);
        importButton.setBounds(buttons.removeFromLeft(180));
        buttons.removeFromLeft(8);
        capture.setBounds(buttons.removeFromLeft(140));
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
        importButton.setEnabled(processor.canImport());
        importButton.setButtonText("Importar del proyecto");
    }

    Processor& processor;
    juce::Label title, status;
    juce::TextEditor name;
    juce::TextButton importButton{"Importar del proyecto"};
    juce::TextButton capture{"Capturar"};
};

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor(*this); }
} // namespace

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor; }
