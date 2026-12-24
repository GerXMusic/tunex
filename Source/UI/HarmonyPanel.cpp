// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#include "HarmonyPanel.h"
#include "MidiGuidePanel.h"
#include "LayerRowList.h"
#include "../Utils/UI/Theme.h"
#include "Components/AppFont.h"
#include "Workspace/DraggablePanel.h"

namespace
{
constexpr int kCardPadX = 5;
constexpr int kCardPadY = 6;
constexpr int kInnerPadX = 10;
constexpr int kInnerPadY = 8;
constexpr int kRowGap = 5;
constexpr int kSectionLabelHeight = 22;
constexpr int kButtonRowHeight = 28;
constexpr int kHintRowHeight = 20;
constexpr int kStatusRowHeight = 20;
constexpr int kLabelColumnWidth = 80;
constexpr int kNumRows = 5;
// 0.3.0 (V1): the guides block sits above the interval card. One caption line
// and the gap that separates it from both the drawer top and the card.
constexpr int kGuidesCaptionHeight = 18;
constexpr int kGuidesGap = 6;

constexpr int kPreferredHeight =
    kCardPadY * 2 + kInnerPadY * 2 + kSectionLabelHeight + kRowGap +
    kNumRows * kButtonRowHeight +
    (kNumRows - 1) * kRowGap + kRowGap + kHintRowHeight + kStatusRowHeight;

struct RowSpec
{
    HarmonyUtils::Interval interval;
    const char* labelKey;
};

constexpr std::array<RowSpec, kNumRows> kRowSpecs{{
    {HarmonyUtils::Interval::Third, "harmony.third"},
    {HarmonyUtils::Interval::Fourth, "harmony.fourth"},
    {HarmonyUtils::Interval::Fifth, "harmony.fifth"},
    {HarmonyUtils::Interval::Sixth, "harmony.sixth"},
    {HarmonyUtils::Interval::Octave, "harmony.octave"},
}};

void styleButton(juce::TextButton& button)
{
    button.setColour(juce::TextButton::buttonColourId, APP_COLOR_BUTTON);
    button.setColour(juce::TextButton::buttonOnColourId,
                     APP_COLOR_BUTTON_ACTIVE);
    button.setColour(juce::TextButton::textColourOffId,
                     APP_COLOR_TEXT_PRIMARY);
    button.setColour(juce::TextButton::textColourOnId,
                     APP_COLOR_TEXT_PRIMARY);
}
} // namespace

HarmonyPanel::HarmonyPanel()
{
    sectionLabel.setFont(AppFont::getBoldFont(14.0f));
    sectionLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
    addAndMakeVisible(sectionLabel);

    hintLabel.setFont(AppFont::getFont(13.5f));
    hintLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
    addAndMakeVisible(hintLabel);

    statusLabel.setFont(AppFont::getFont(13.5f));
    statusLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
    addAndMakeVisible(statusLabel);

    for (size_t i = 0; i < rows.size(); ++i)
    {
        auto& row = rows[i];
        row.interval = kRowSpecs[i].interval;
        row.labelKey = kRowSpecs[i].labelKey;

    row.label.setFont(AppFont::getFont(15.0f));
        row.label.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
        addAndMakeVisible(row.label);

        styleButton(row.upButton);
        styleButton(row.downButton);
        const auto interval = row.interval;
        row.upButton.onClick = [this, interval] { handlePress(interval, true); };
        row.downButton.onClick = [this, interval] { handlePress(interval, false); };
        addAndMakeVisible(row.upButton);
        addAndMakeVisible(row.downButton);
    }

    refreshLocalisedText();
    // The key can change from the inspector, the parameter panel or the host;
    // polling keeps this card in sync without wiring every source.
    startTimerHz(4);
}

HarmonyPanel::~HarmonyPanel()
{
    stopTimer();
}

void HarmonyPanel::refreshTheme()
{
    sectionLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
    hintLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
    statusLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
    for (auto& row : rows)
    {
        row.label.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
        styleButton(row.upButton);
        styleButton(row.downButton);
    }
    repaint();
}

void HarmonyPanel::setEmbedded(bool value)
{
    if (embedded == value)
        return;
    embedded = value;
    sectionLabel.setVisible(!embedded);
    if (auto* drawer = findParentComponentOfClass<DraggablePanel>())
        drawer->refreshContentPreferredHeight();
    resized();
    repaint();
}

void HarmonyPanel::refreshProject()
{
    shownRoot = -2;
    refreshKeyState();
}

void HarmonyPanel::refreshLocalisedText()
{
    sectionLabel.setText(TR("harmony.title"), juce::dontSendNotification);
    hintLabel.setText(TR("harmony.hint"), juce::dontSendNotification);
    for (auto& row : rows)
    {
        row.label.setText(TR(row.labelKey), juce::dontSendNotification);
        row.upButton.setButtonText(TR("harmony.up"));
        row.downButton.setButtonText(TR("harmony.down"));
    }
    statusLabel.setText({}, juce::dontSendNotification);
    shownRoot = -2;
    refreshKeyState();
}

void HarmonyPanel::timerCallback()
{
    refreshKeyState();
}

void HarmonyPanel::refreshKeyState()
{
    auto* project = currentProject();
    const int root = project != nullptr ? project->getScaleRootNote() : -1;
    const ScaleMode mode =
        project != nullptr ? project->getPreferredScaleMode() : ScaleMode::None;
    const bool hasProject = project != nullptr;
    if (root == shownRoot && mode == shownMode && hasProject == hadProject)
        return;

    shownRoot = root;
    shownMode = mode;
    hadProject = hasProject;

    const bool degreesAvailable =
        HarmonyUtils::supportsDiatonicIntervals(mode, root);
    for (auto& row : rows)
    {
        const bool enabled = project != nullptr &&
                             (degreesAvailable ||
                              row.interval == HarmonyUtils::Interval::Octave);
        row.upButton.setEnabled(enabled);
        row.downButton.setEnabled(enabled);
    }

    if (project != nullptr && !degreesAvailable)
        showStatus(TR("harmony.scale_unsupported"), true);
    else
        showStatus({}, false);
}

void HarmonyPanel::handlePress(HarmonyUtils::Interval interval, bool up)
{
    if (!onHarmonyRequested)
        return;

    switch (onHarmonyRequested(interval, up))
    {
    case HarmonyUtils::Result::Applied:
        showStatus({}, false);
        break;
    case HarmonyUtils::Result::NoNotes:
        showStatus(TR("harmony.no_notes"), true);
        break;
    case HarmonyUtils::Result::ScaleUnsupported:
        showStatus(TR("harmony.scale_unsupported"), true);
        break;
    case HarmonyUtils::Result::PartlyOutOfRange:
        showStatus(TR("harmony.partly_out_of_range"), true);
        break;
    case HarmonyUtils::Result::OutOfRange:
        showStatus(TR("harmony.out_of_range"), true);
        break;
    }
}

void HarmonyPanel::showStatus(const juce::String& text, bool isWarning)
{
    statusLabel.setColour(juce::Label::textColourId,
                          isWarning ? APP_COLOR_ALERT_WARNING : APP_COLOR_TEXT_MUTED);
    statusLabel.setText(text, juce::dontSendNotification);
}

void HarmonyPanel::setGuidesSection(MidiGuidePanel* section)
{
    if (guides == section)
        return;
    if (guides != nullptr)
    {
        guides->onRowCountChanged = nullptr;
        removeChildComponent(guides);
    }
    guides = section;
    if (guides != nullptr)
    {
        addAndMakeVisible(*guides);
        // The block measures itself from its rows (one at least); the drawer
        // re-lays it out when the count changes.
        guides->onRowCountChanged = [this]
        {
            // The drawer caches the natural height at attach time; without
            // this the guides would keep the height they had when empty (0).
            if (auto* drawer = findParentComponentOfClass<DraggablePanel>())
                drawer->refreshContentPreferredHeight();
            resized();
            repaint();
        };
    }
    if (auto* drawer = findParentComponentOfClass<DraggablePanel>())
        drawer->refreshContentPreferredHeight();
    resized();
    repaint();
}

void HarmonyPanel::paint(juce::Graphics& g)
{
    constexpr float radius = 8.0f;
    if (embedded)
    {
        // 0.6.5 (D-531): the harmony macros are the third card of Layers; its
        // frame is identical to the guides and voices cards and follows theme.
        cardBounds = getLocalBounds();
        const auto rect = cardBounds.toFloat();
        g.setColour(APP_COLOR_SURFACE);
        g.fillRoundedRectangle(rect, radius);
        g.setColour(APP_COLOR_BORDER_SUBTLE);
        g.drawRoundedRectangle(rect.reduced(0.5f), radius, 1.0f);
        return;
    }

    // 0.3.0 (V1): the guides caption, above their block. The card below keeps
    // its own frame so the two blocks read as separate sections.
    if (guides != nullptr)
    {
        g.setFont(AppFont::getBoldFont(11.0f));
        g.setColour(APP_COLOR_TEXT_MUTED);
        g.drawText(TR("layers.guides"), guidesCaptionBounds.withTrimmedLeft(2),
                   juce::Justification::centredLeft, true);
    }

    if (cardBounds.isEmpty())
        return;

    auto rect = cardBounds.toFloat();
    g.setColour(APP_COLOR_SURFACE);
    g.fillRoundedRectangle(rect, radius);
    g.setColour(APP_COLOR_BORDER_SUBTLE);
    g.drawRoundedRectangle(rect.reduced(0.5f), radius, 0.75f);
}

void HarmonyPanel::resized()
{
    auto area = getLocalBounds();

    if (embedded)
    {
        guidesCaptionBounds = {};
        guidesBounds = {};
        cardBounds = getLocalBounds();
        auto bounds = cardBounds.reduced(10, 10);
        constexpr int rowHeight = 29;
        constexpr int rowGap = 5;
        const int rowsHeight = kNumRows * rowHeight + (kNumRows - 1) * rowGap;
        const int hintHeight = 18;
        const int statusHeight = 18;
        const int extra = juce::jmax(0, bounds.getHeight() - rowsHeight -
                                            hintHeight - statusHeight);
        bounds.removeFromTop(juce::jmin(10, extra / 3));
        for (size_t i = 0; i < rows.size(); ++i)
        {
            if (i > 0)
                bounds.removeFromTop(rowGap);
            auto rowArea = bounds.removeFromTop(rowHeight);
            auto& row = rows[i];
            row.label.setBounds(rowArea.removeFromLeft(kLabelColumnWidth));
            const int buttonWidth = (rowArea.getWidth() - rowGap) / 2;
            row.upButton.setBounds(rowArea.removeFromLeft(buttonWidth));
            rowArea.removeFromLeft(rowGap);
            row.downButton.setBounds(rowArea);
        }
        bounds.removeFromTop(juce::jmin(8, juce::jmax(0, bounds.getHeight() -
                                                          hintHeight -
                                                          statusHeight)));
        hintLabel.setBounds(bounds.removeFromTop(hintHeight));
        statusLabel.setBounds(bounds.removeFromTop(statusHeight));
        return;
    }

    // 0.3.0 (V1): the whole guides block goes on top. It asks for the height
    // of its rows; when the drawer is shorter, the block keeps whatever the
    // interval card leaves and its row list scrolls (LayerRowList).
    guidesCaptionBounds = {};
    guidesBounds = {};
    if (guides != nullptr)
    {
        const int wanted = guides->getPreferredHeight();
        const int available =
            area.getHeight() - kPreferredHeight - kGuidesCaptionHeight -
            kGuidesGap * 2;
        const int guidesHeight = juce::jlimit(0, wanted, juce::jmax(0, available));

        area.removeFromTop(kGuidesGap);
        guidesCaptionBounds = area.removeFromTop(kGuidesCaptionHeight);
        guidesBounds = area.removeFromTop(guidesHeight);
        guides->setBounds(guidesBounds);
        area.removeFromTop(kGuidesGap);
    }

    auto card = area.reduced(kCardPadX, kCardPadY);
    card.setHeight(juce::jmin(card.getHeight(),
                              kPreferredHeight - kCardPadY * 2));
    cardBounds = card;

    auto bounds = card.reduced(kInnerPadX, kInnerPadY);
    if (!embedded)
    {
        auto sectionRow = bounds.removeFromTop(kSectionLabelHeight);
        sectionLabel.setBounds(sectionRow);
        bounds.removeFromTop(kRowGap);
    }
    else
    {
        sectionLabel.setBounds({});
    }

    for (size_t i = 0; i < rows.size(); ++i)
    {
        if (i > 0)
            bounds.removeFromTop(kRowGap);
        auto rowArea = bounds.removeFromTop(kButtonRowHeight);
        auto& row = rows[i];
        row.label.setBounds(rowArea.removeFromLeft(kLabelColumnWidth));
        const int buttonWidth = (rowArea.getWidth() - kRowGap) / 2;
        row.upButton.setBounds(rowArea.removeFromLeft(buttonWidth));
        rowArea.removeFromLeft(kRowGap);
        row.downButton.setBounds(rowArea);
    }

    bounds.removeFromTop(kRowGap);
    hintLabel.setBounds(bounds.removeFromTop(kHintRowHeight));
    statusLabel.setBounds(bounds.removeFromTop(kStatusRowHeight));
}

int HarmonyPanel::getPreferredHeight() const
{
    if (embedded)
        return LayerRowList::sectionHeight;

    // Standalone compatibility: guides block plus the interval card below it.
    const int guidesHeight =
        guides != nullptr ? guides->getPreferredHeight() : 0;
    return kPreferredHeight +
           (guides != nullptr ? kGuidesGap + kGuidesCaptionHeight +
                                    kGuidesGap + guidesHeight
                              : 0);
}
