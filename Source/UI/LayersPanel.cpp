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
// One row of a section: the list's own row plus its 4 px frame. Neither section
// may be squeezed below this when the drawer is short (V8/D-410).
constexpr int kMinSectionHeight = LayerRowList::rowHeight + 2 * LayerRowList::listInset;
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
    {
        instances->onRowCountChanged = nullptr;
        removeChildComponent(instances);
    }
    if (guides != nullptr)
    {
        guides->onRowCountChanged = nullptr;
        removeChildComponent(guides);
    }

    instances = instancesSection;
    guides = guidesSection;
    if (instances != nullptr)
    {
        addAndMakeVisible(*instances);
        instances->onRowCountChanged = [this] { resized(); };
    }
    if (guides != nullptr)
    {
        addAndMakeVisible(*guides);
        // V8/D-410: the guides section measures itself too, so both sections
        // follow their rows instead of one eating the rest.
        guides->onRowCountChanged = [this] { resized(); };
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

    // V8/D-410: GUIDES on top, instances below, each as tall as its rows (plus
    // its own insets). Neither section takes "the rest": with four guides and
    // one track the panel used to spend everything on the guides and hide the
    // instance. When the two do not fit, each keeps one row and the surplus is
    // shared by the capped one; the lists scroll (LayerRowList).
    const int guidesWanted =
        guides != nullptr ? guides->getPreferredHeight() : kMinSectionHeight;
    const int instancesWanted = instances != nullptr
                                    ? instances->getPreferredHeight()
                                    : kMinSectionHeight;
    const int available = area.getHeight() - 2 * sectionHeaderHeight -
                          kSectionGap - 2 * kCaptionToContentGap;
    const int total = guidesWanted + instancesWanted;
    int guidesHeight = guidesWanted;
    int instancesHeight = instancesWanted;
    if (total > available)
    {
        // Give each what it asked for while leaving the other one row; the
        // first section to be reached keeps the priority (guides, top-down).
        const int forGuides = juce::jmax(kMinSectionHeight, available - instancesWanted);
        guidesHeight = juce::jmin(guidesWanted, forGuides);
        instancesHeight =
            juce::jmax(kMinSectionHeight, available - guidesHeight);
        if (instancesHeight > instancesWanted)
            instancesHeight = instancesWanted;
        guidesHeight = juce::jmax(kMinSectionHeight, available - instancesHeight);
    }

    guidesCaption = area.removeFromTop(sectionHeaderHeight);
    area.removeFromTop(kCaptionToContentGap);
    guidesBounds = area.removeFromTop(guidesHeight).reduced(kListInsetX, 0);

    area.removeFromTop(kSectionGap);
    instancesCaption = area.removeFromTop(sectionHeaderHeight);
    area.removeFromTop(kCaptionToContentGap);
    instancesBounds = area.removeFromTop(instancesHeight).reduced(kListInsetX, 0);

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
    // V8/D-410: guides first (top), instances under them.
    g.drawText(TR("layers.guides"), guidesCaption.withTrimmedLeft(2),
               juce::Justification::centredLeft, true);
    g.drawText(TR("layers.instances"), instancesCaption.withTrimmedLeft(2),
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
    // The drawer asks for the height that shows every row of both sections
    // (V8/D-410: each section is as tall as its rows, no fixed block for the
    // guides any more).
    const int guidesHeight =
        guides != nullptr ? guides->getPreferredHeight() : kMinSectionHeight;
    const int instancesHeight = instances != nullptr
                                    ? instances->getPreferredHeight()
                                    : kMinSectionHeight;
    return kOuterMarginY * 2 + sectionHeaderHeight + kCaptionToContentGap +
           guidesHeight + kSectionGap + sectionHeaderHeight +
           kCaptionToContentGap + instancesHeight + 6 + switchRowHeight;
}
