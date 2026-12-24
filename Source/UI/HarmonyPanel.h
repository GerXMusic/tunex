// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "../JuceHeader.h"
#include "../Models/Project.h"
#include "../Domain/HarmonyUtils.h"
#include "../Utils/Core/Localization.h"
#include "Workspace/PanelContent.h"
#include <array>
#include <functional>

class MidiGuidePanel;

// Inspector card with one-click harmony buttons. Each button moves the
// selected notes (or every note when nothing is selected) by a scale-degree
// interval in the editor scale, which is chosen in the card above it. The
// work itself happens in PianoRollComponent::applyHarmonyInterval via
// onHarmonyRequested.
//
// 0.3.0 (V1): the whole MIDI-guides block lives ABOVE the interval controls,
// inside this drawer. The panel owns no guide state: MainComponent feeds
// MidiGuidePanel, exactly as it did when the block lived in Layers.
class HarmonyPanel : public juce::Component,
                     public PanelContent,
                     private juce::Timer
{
public:
    HarmonyPanel();
    ~HarmonyPanel() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    int getPreferredHeight() const override;
    void refreshTheme();

    /** The guides section is owned by MainComponent and only laid out here. */
    void setGuidesSection(MidiGuidePanel* section);
    MidiGuidePanel* getGuidesSection() const { return guides; }
    juce::Rectangle<int> getGuidesBounds() const { return guidesBounds; }
    juce::Rectangle<int> getIntervalsCardBounds() const { return cardBounds; }

    /** True when hosted inside the unified Layers drawer: no own title and no
        nested guides block; the five interval rows keep their fixed height. */
    void setEmbedded(bool embedded);
    bool isEmbedded() const { return embedded; }

    /** Re-reads the key after the host or a file load rebinds the project. */
    void refreshProject();

    // Returns the project currently on screen. Asked on every refresh rather
    // than cached, so a replaced project is never read through a stale pointer.
    std::function<Project*()> getCurrentProject;

    /** Re-applies every caption after a language change. */
    void refreshLocalisedText();

    std::function<HarmonyUtils::Result(HarmonyUtils::Interval, bool)>
        onHarmonyRequested;

private:
    struct IntervalRow
    {
        HarmonyUtils::Interval interval;
        const char* labelKey;
        juce::Label label;
        juce::TextButton upButton;
        juce::TextButton downButton;
    };

    void timerCallback() override;
    void refreshKeyState();
    void handlePress(HarmonyUtils::Interval interval, bool up);
    void showStatus(const juce::String& text, bool isWarning);

    Project* currentProject() const
    {
        return getCurrentProject ? getCurrentProject() : nullptr;
    }

    bool embedded = false;
    bool hadProject = false;
    int shownRoot = -2;
    ScaleMode shownMode = ScaleMode::None;

    juce::Label sectionLabel;
    juce::Label hintLabel;
    juce::Label statusLabel;
    std::array<IntervalRow, 5> rows;
    juce::Rectangle<int> cardBounds;
    MidiGuidePanel* guides = nullptr;
    juce::Rectangle<int> guidesCaptionBounds;
    juce::Rectangle<int> guidesBounds;

    LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HarmonyPanel)
};
