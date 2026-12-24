// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../JuceHeader.h"
#include "Components/StyledWidgets.h"
#include "TrackListPanel.h"
#include "MidiGuidePanel.h"
#include "HarmonyPanel.h"
#include "Workspace/PanelContent.h"
#include "../Utils/Core/Localization.h"
#include <functional>

/**
 * Unified Layers drawer (0.6.4): one rail access with three fixed boxes, in
 * this order: MIDI guides, voices (instances), harmony macros. Each box always
 * shows five rows; lists with more than five rows scroll inside their own box.
 * The colour switch and the common colour rule stay at the foot.
 */
class LayersPanel : public juce::Component,
                    public PanelContent,
                    private juce::Button::Listener
{
public:
    static constexpr int sectionHeaderHeight = 24;
    static constexpr int switchRowHeight = 34;
    static constexpr int switchWidth = 40;
    static constexpr int switchLabelX = 35;
    static constexpr int sectionGap = 8;
    static constexpr int captionGap = 4;

    LayersPanel();
    ~LayersPanel() override = default;

    void setSections(TrackListPanel* instancesSection);
    void setSections(TrackListPanel* instancesSection,
                     MidiGuidePanel* guidesSection,
                     HarmonyPanel* harmonySection);
    TrackListPanel* getInstances() const { return instances; }
    MidiGuidePanel* getGuides() const { return guides; }
    HarmonyPanel* getHarmony() const { return harmony; }

    void setUseDawTrackColour(bool use);
    bool getUseDawTrackColour() const { return useDawTrackColour; }
    void refreshTheme();

    int getPreferredHeight() const override;
    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseMove(const juce::MouseEvent& e) override;
    void mouseExit(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;

    /** Fired when the user flips the single colour switch. */
    std::function<void(bool)> onUseDawTrackColourChanged;
    juce::Button& getColourSwitch() { return useDawColourToggle; }

    // Geometry for tests: every section box, its caption and the switch.
    juce::Rectangle<int> getGuidesSectionBounds() const { return guidesBounds; }
    juce::Rectangle<int> getInstancesSectionBounds() const { return instancesBounds; }
    juce::Rectangle<int> getHarmonySectionBounds() const { return harmonyBounds; }
    juce::Rectangle<int> getSwitchRowBounds() const { return switchRow; }
    juce::Rectangle<int> getSwitchLabelBounds() const;

private:
    void buttonClicked(juce::Button* button) override;
    void refreshLocalisedText();

    TrackListPanel* instances = nullptr;
    MidiGuidePanel* guides = nullptr;
    HarmonyPanel* harmony = nullptr;
    bool useDawTrackColour = true;
    StyledToggleButton useDawColourToggle;
    juce::Rectangle<int> guidesCaption, instancesCaption, harmonyCaption;
    juce::Rectangle<int> guidesBounds, instancesBounds, harmonyBounds;
    juce::Rectangle<int> switchRow;

    LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LayersPanel)
};
