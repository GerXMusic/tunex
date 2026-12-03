// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../JuceHeader.h"
#include "Components/StyledWidgets.h"
#include "TrackListPanel.h"
#include "Workspace/PanelContent.h"
#include "../Utils/Core/Localization.h"
#include <functional>

/**
 * The layers drawer (V6/D-407; guides moved out in 0.3.0/V1).
 *
 * The rail gives this drawer the same frame it already draws (title and close
 * button, no second header): the instances section and, at the foot, the
 * single "Use DAW Track Color" switch.
 *
 * 0.3.0 (V1): the MIDI-guides block no longer lives here. It moved, whole,
 * above the interval controls of the Harmony drawer (HarmonyPanel). What
 * stays here is the lateral access the user asked for: instances, their eyes,
 * the real waveform per layer, the list scroll and the colour switch that also
 * governs the guide rows.
 *
 * A row is the shared LayerRowList row - swatch + track name + eye - so a row
 * cannot drift between the two sections. Selection selects the track to edit.
 *
 * Colour has one owner: this switch. On, a row shows its track's DAW colour
 * (the guide row uses the track it will tune); off, the instances keep the
 * neutral the canvas uses for pinned notes and the guides keep their stable
 * order palette of D-401 §5. The switch state is persisted by SettingsManager
 * through onUseDawTrackColourChanged.
 */
class LayersPanel : public juce::Component,
                    public PanelContent,
                    private juce::Button::Listener
{
public:
    static constexpr int sectionHeaderHeight = 18; // one capitalised caption
    static constexpr int switchRowHeight = 34;     // fits a two-line label
    static constexpr int switchWidth = 40;         // the toggle's switch area
    static constexpr int switchLabelX = 35;        // label start, from the edge

    LayersPanel();
    ~LayersPanel() override = default;

    /** The section is owned by MainComponent (the controllers talk to it) and
     *  only laid out here. */
    void setSections(TrackListPanel* instancesSection);
    TrackListPanel* getInstances() const { return instances; }

    void setUseDawTrackColour(bool use);
    bool getUseDawTrackColour() const { return useDawTrackColour; }

    int getPreferredHeight() const override;
    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseMove(const juce::MouseEvent& e) override;
    void mouseExit(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;

    /** Fired when the user flips the single colour switch. */
    std::function<void(bool)> onUseDawTrackColourChanged;

    /** The single colour switch: the same control the user clicks. */
    juce::Button& getColourSwitch() { return useDawColourToggle; }

    // Geometry for the tests: the section, the caption and the switch.
    juce::Rectangle<int> getInstancesSectionBounds() const { return instancesBounds; }
    juce::Rectangle<int> getSwitchRowBounds() const { return switchRow; }
    juce::Rectangle<int> getSwitchLabelBounds() const;

private:
    void buttonClicked(juce::Button* button) override;
    void refreshLocalisedText();

    TrackListPanel* instances = nullptr;
    bool useDawTrackColour = true;
    StyledToggleButton useDawColourToggle;
    juce::Rectangle<int> instancesCaption;
    juce::Rectangle<int> instancesBounds;
    juce::Rectangle<int> switchRow;

    LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LayersPanel)
};
