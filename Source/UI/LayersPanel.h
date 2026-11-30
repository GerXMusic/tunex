// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../JuceHeader.h"
#include "Components/StyledWidgets.h"
#include "MidiGuidePanel.h"
#include "TrackListPanel.h"
#include "Workspace/PanelContent.h"
#include "../Utils/Core/Localization.h"
#include <functional>

/**
 * The one layers panel (V6/D-407).
 *
 * Until V6 the rail had two drawers - "Tracks" with the instances and "MIDI
 * Guides" with the guides - and only the first one carried the colour switch.
 * This panel joins them into ONE drawer with the same frame the rail already
 * draws (title and close button, no second header): the instances section, the
 * guides section and, at the foot, the single "Use DAW Track Color" switch.
 *
 * A row is the shared LayerRowList row - swatch + track name + eye - in both
 * sections, so a row cannot drift between them. Selection is per section and
 * independent: an instance row selects the track to edit, a guide row selects
 * the guide to apply/reveal. The guide's read-only state (another track's
 * guide) keeps its reason, which MidiGuidePanel owns.
 *
 * LAYOUT (V8/D-410). The GUIDES section sits on TOP and the instances under it,
 * and each section is as tall as its rows (plus its own insets), with a scroll
 * when the drawer cannot show them all. Before V8 the instances got a third of
 * the drawer and the guides took "the rest", so the guide block was fixed at
 * 260 px whether there was one guide or six.
 *
 * Colour has one owner: this switch. On, a row shows its track's DAW colour
 * (the guide row uses the track it will tune); off, each section keeps its
 * established local colour (instances: the neutral the canvas uses for pinned
 * notes; guides: the stable order palette of D-401 §5). The switch state is
 * persisted by SettingsManager through onUseDawTrackColourChanged.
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

    /** The two sections are owned by MainComponent (the controllers talk to
     *  them) and only laid out here. */
    void setSections(TrackListPanel* instancesSection,
                     MidiGuidePanel* guidesSection);
    TrackListPanel* getInstances() const { return instances; }
    MidiGuidePanel* getGuides() const { return guides; }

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

    // Geometry for the tests: the two sections, the captions and the switch.
    juce::Rectangle<int> getInstancesSectionBounds() const { return instancesBounds; }
    juce::Rectangle<int> getGuidesSectionBounds() const { return guidesBounds; }
    juce::Rectangle<int> getSwitchRowBounds() const { return switchRow; }
    juce::Rectangle<int> getSwitchLabelBounds() const;

private:
    void buttonClicked(juce::Button* button) override;
    void refreshLocalisedText();

    TrackListPanel* instances = nullptr;
    MidiGuidePanel* guides = nullptr;
    bool useDawTrackColour = true;
    StyledToggleButton useDawColourToggle;
    juce::Rectangle<int> instancesCaption;
    juce::Rectangle<int> guidesCaption;
    juce::Rectangle<int> instancesBounds;
    juce::Rectangle<int> guidesBounds;
    juce::Rectangle<int> switchRow;

    LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LayersPanel)
};
