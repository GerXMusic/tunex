// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "LayersPanel.h"
#include "Components/AppFont.h"

namespace
{
constexpr int kCaptionToContentGap = 4;
constexpr int kOuterMarginX = 12;
constexpr int kOuterMarginY = 10;
constexpr int kListInsetX = 0;
} // namespace

LayersPanel::LayersPanel()
{
    setOpaque(false);

    useDawColourToggle.setClickingTogglesState(true);
    useDawColourToggle.setToggleState(useDawTrackColour, juce::dontSendNotification);
    useDawColourToggle.addListener(this);
    addAndMakeVisible(useDawColourToggle);
    refreshLocalisedText();
}

void LayersPanel::refreshLocalisedText()
{
    useDawColourToggle.setTitle(TR("panel.use_daw_track_color"));
    repaint();
}

void LayersPanel::setSections(TrackListPanel* instancesSection)
{
    setSections(instancesSection, guides, harmony);
}

void LayersPanel::setSections(TrackListPanel* instancesSection,
                              MidiGuidePanel* guidesSection,
                              HarmonyPanel* harmonySection)
{
    const auto detach = [this](juce::Component* component)
    {
        if (component != nullptr && component->getParentComponent() == this)
            removeChildComponent(component);
    };
    detach(instances);
    detach(guides);
    detach(harmony);

    instances = instancesSection;
    guides = guidesSection;
    harmony = harmonySection;

    if (instances != nullptr)
    {
        addAndMakeVisible(*instances);
        instances->onRowCountChanged = [this] { resized(); };
    }
    if (guides != nullptr)
    {
        addAndMakeVisible(*guides);
        guides->onRowCountChanged = [this] { resized(); };
    }
    if (harmony != nullptr)
    {
        harmony->setEmbedded(true);
        addAndMakeVisible(*harmony);
    }

    resized();
    repaint();
}

void LayersPanel::setUseDawTrackColour(bool use)
{
    useDawTrackColour = use;
    useDawColourToggle.setToggleState(use, juce::dontSendNotification);
    if (instances != nullptr)
        instances->setUseDawTrackColour(use);
    repaint();
}

void LayersPanel::refreshTheme()
{
    useDawColourToggle.applyStyle();
    if (instances != nullptr)
        instances->refreshTheme();
    if (guides != nullptr)
        guides->refreshTheme();
    if (harmony != nullptr)
        harmony->refreshTheme();
    repaint();
}

void LayersPanel::buttonClicked(juce::Button* button)
{
    if (button != &useDawColourToggle)
        return;

    useDawTrackColour = useDawColourToggle.getToggleState();
    if (instances != nullptr)
        instances->setUseDawTrackColour(useDawTrackColour);
    repaint();
    if (onUseDawTrackColourChanged)
        onUseDawTrackColourChanged(useDawTrackColour);
}

juce::Rectangle<int> LayersPanel::getSwitchLabelBounds() const
{
    return switchRow.withTrimmedLeft(switchLabelX);
}

void LayersPanel::resized()
{
    auto area = getLocalBounds().reduced(kOuterMarginX, kOuterMarginY);
    switchRow = area.removeFromBottom(switchRowHeight);
    area.removeFromBottom(6);
    useDawColourToggle.setBounds(switchRow.withWidth(switchWidth)
                                     .withSizeKeepingCentre(switchWidth, 24)
                                     .translated(-3, 0));

    const int guidesHeight = guides != nullptr ? guides->getPreferredHeight() : 0;
    const int voicesHeight = LayerRowList::sectionHeight;
    const int harmonyHeight = harmony != nullptr ? harmony->getPreferredHeight() : 0;

    const auto place = [&](juce::Component* component, const char* captionKey,
                           int contentHeight, juce::Rectangle<int>& caption,
                           juce::Rectangle<int>& content)
    {
        if (component == nullptr)
        {
            caption = {};
            content = {};
            return;
        }
        caption = area.removeFromTop(sectionHeaderHeight);
        area.removeFromTop(kCaptionToContentGap);
        content = area.removeFromTop(contentHeight).reduced(kListInsetX, 0);
        component->setBounds(content);
        area.removeFromTop(sectionGap);
        juce::ignoreUnused(captionKey);
    };

    place(guides, "layers.guides", guidesHeight, guidesCaption, guidesBounds);
    place(instances, "layers.instances", voicesHeight, instancesCaption,
          instancesBounds);
    place(harmony, "layers.harmony_macros", harmonyHeight, harmonyCaption,
          harmonyBounds);
}

void LayersPanel::paint(juce::Graphics& g)
{
    g.fillAll(APP_COLOR_DRAWER);

    g.setFont(AppFont::getBoldFont(14.5f));
    g.setColour(APP_COLOR_TEXT_PRIMARY);
    g.drawText(TR("layers.guides"), guidesCaption.withTrimmedLeft(2),
               juce::Justification::centredLeft, true);
    g.drawText(TR("layers.voices"), instancesCaption.withTrimmedLeft(2),
               juce::Justification::centredLeft, true);
    g.drawText(TR("layers.harmony_macros"), harmonyCaption.withTrimmedLeft(2),
               juce::Justification::centredLeft, true);

    g.setColour(APP_COLOR_BORDER_SUBTLE);
    g.drawHorizontalLine(switchRow.getY() - 3,
                         static_cast<float>(switchRow.getX()),
                         static_cast<float>(switchRow.getRight()));

    g.setFont(AppFont::getFont(15.0f));
    g.setColour(APP_COLOR_TEXT_PRIMARY);
    g.drawFittedText(TR("panel.use_daw_track_color"), getSwitchLabelBounds(),
                     juce::Justification::centredLeft, 2, 1.0f);
}

void LayersPanel::mouseMove(const juce::MouseEvent& e)
{
    setMouseCursor(getSwitchLabelBounds().contains(e.getPosition())
                       ? juce::MouseCursor::PointingHandCursor
                       : juce::MouseCursor::NormalCursor);
}

void LayersPanel::mouseExit(const juce::MouseEvent&)
{
    setMouseCursor(juce::MouseCursor::NormalCursor);
}

void LayersPanel::mouseUp(const juce::MouseEvent& e)
{
    if (e.mouseWasDraggedSinceMouseDown() || e.mods.isPopupMenu())
        return;
    if (getSwitchLabelBounds().contains(e.getPosition()))
        useDawColourToggle.triggerClick();
}

int LayersPanel::getPreferredHeight() const
{
    const int guidesHeight = guides != nullptr ? guides->getPreferredHeight() : 0;
    const int voicesHeight = LayerRowList::sectionHeight;
    const int harmonyHeight = harmony != nullptr ? harmony->getPreferredHeight() : 0;
    const int captions = 3 * (sectionHeaderHeight + kCaptionToContentGap);
    const int gaps = 3 * sectionGap;
    return kOuterMarginY * 2 + captions + gaps + guidesHeight + voicesHeight +
           harmonyHeight + 6 + switchRowHeight;
}
