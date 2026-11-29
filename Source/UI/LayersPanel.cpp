// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "LayersPanel.h"
#include "Components/AppFont.h"

namespace
{
constexpr int kSectionGap = 8;
constexpr int kCaptionToContentGap = 4;
constexpr int kOuterMarginX = 12;
constexpr int kOuterMarginY = 10;
// Both lists use the guide panel's own horizontal inset, so the two sections
// line up instead of looking like two different drawers (V6/D-407).
constexpr int kListInsetX = 12;
} // namespace

LayersPanel::LayersPanel()
{
    setOpaque(false);

    // The label is painted by the panel so it can wrap in the narrow drawer;
    // the toggle only draws the switch.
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

void LayersPanel::setSections(TrackListPanel* instancesSection,
                              MidiGuidePanel* guidesSection)
{
    if (instances != nullptr)
        removeChildComponent(instances);
    if (guides != nullptr)
        removeChildComponent(guides);

    instances = instancesSection;
    guides = guidesSection;
    if (instances != nullptr)
    {
        addAndMakeVisible(*instances);
        instances->onRowCountChanged = [this] { resized(); };
    }
    if (guides != nullptr)
        addAndMakeVisible(*guides);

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

void LayersPanel::buttonClicked(juce::Button* button)
{
    if (button != &useDawColourToggle)
        return;

    useDawTrackColour = useDawColourToggle.getToggleState();
    // The instances section recolours inside; the guides are republished by
    // the controller (same rule, same switch), which is what the callback is
    // for.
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

    instancesCaption = area.removeFromTop(sectionHeaderHeight);
    const int wanted = instances != nullptr
                           ? instances->getPreferredHeight()
                           : LayerRowList::rowHeight + 2 * LayerRowList::listInset;
    // Never let the instance list eat the guides: a third of the drawer at
    // most, one row at least.
    const int maxInstances =
        juce::jmax(LayerRowList::rowHeight, area.getHeight() / 3);
    const int instancesHeight =
        juce::jlimit(LayerRowList::rowHeight, maxInstances, wanted);
    instancesBounds = area.removeFromTop(instancesHeight)
                          .reduced(kListInsetX, 0);

    area.removeFromTop(kSectionGap);
    guidesCaption = area.removeFromTop(sectionHeaderHeight);
    area.removeFromTop(kCaptionToContentGap);
    guidesBounds = area;

    if (instances != nullptr)
        instances->setBounds(instancesBounds);
    if (guides != nullptr)
        guides->setBounds(guidesBounds);
}

void LayersPanel::paint(juce::Graphics& g)
{
    g.fillAll(APP_COLOR_DRAWER);

    g.setFont(AppFont::getBoldFont(11.0f));
    g.setColour(APP_COLOR_TEXT_MUTED);
    g.drawText(TR("layers.instances"), instancesCaption.withTrimmedLeft(2),
               juce::Justification::centredLeft, true);
    g.drawText(TR("layers.guides"), guidesCaption.withTrimmedLeft(2),
               juce::Justification::centredLeft, true);

    // Hairline between the sections' stack and the single switch at the foot.
    g.setColour(APP_COLOR_BORDER_SUBTLE);
    g.drawHorizontalLine(switchRow.getY() - 3,
                         static_cast<float>(switchRow.getX()),
                         static_cast<float>(switchRow.getRight()));

    // Same 15 px face the drawer switch used before V6.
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
    // The label toggles the switch too.
    if (getSwitchLabelBounds().contains(e.getPosition()))
        useDawColourToggle.triggerClick();
}

int LayersPanel::getPreferredHeight() const
{
    const int rows = instances != nullptr ? instances->getPreferredHeight()
                                          : LayerRowList::rowHeight;
    return kOuterMarginY * 2 + sectionHeaderHeight + rows + kSectionGap +
           sectionHeaderHeight + kCaptionToContentGap + 260 + 6 +
           switchRowHeight;
}
