// TuneX MIDI Guide - Copyright (C) 2026 Keinoaza. AGPL-3.0.
#include "../Source/Plugin/ReaperMidiGuideLink.h"

namespace
{
class Processor final : public juce::AudioProcessor, private juce::Timer
{
public:
    Processor() : AudioProcessor(BusesProperties{}) { startTimerHz(4); }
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
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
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
    bool isArmed() const { return armed; }
    void toggleArm() { armed = linked && !armed; }

private:
    void timerCallback() override
    {
        const auto owner = host.owner();
        const auto now = juce::Time::getMillisecondCounter();
        const auto route = reaperMidiGuide::activeSession(host, owner.project, now);
        const bool validTrack = route.isNotEmpty() && host.uniqueTrackGuids(owner.project).contains(owner.trackGuid);
        const auto session = validTrack ? route : juce::String();
        if (session != linkedSession || owner.trackGuid != linkedTrack)
        {
            linkedSession = session;
            linkedTrack = owner.trackGuid;
            provisional.clear();
            armed = false;
        }
        linked = session.isNotEmpty();
        if (!linked)
        {
            statusText = owner.project == nullptr ? "Pista sin enlace REAPER nativo"
                                                 : "Esperando el TuneX de este proyecto";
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
        host.write(reaperMidiGuide::presenceKey(session, owner.trackGuid),
                   reaperMidiGuide::formatPresence(session, owner.trackGuid, instance, label, now));
        statusText = armed ? "Armada para capturar" : "Enlazada - guia vacia";
    }

    reaperMidiGuide::Client host;
    const juce::String instance = juce::Uuid().toString();
    mutable juce::SpinLock nameLock;
    juce::String userName, provisional, statusText;
    juce::String linkedSession, linkedTrack;
    juce::String lastName;
    bool havePublishedName = false;
    bool linked = false;
    bool armed = false;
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
