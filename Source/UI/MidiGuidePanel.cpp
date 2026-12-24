#include "MidiGuidePanel.h"
#include "Components/AppFont.h"

MidiGuidePanel::MidiGuidePanel()
{
    importButton.setButtonText(TR("midi.import"));
    importButton.onClick = [this]
    {
        if (onImportRequested)
            onImportRequested();
    };
    addAndMakeVisible(importButton);

    applyButton.setButtonText(TR("midi.apply"));
    applyButton.onClick = [this]
    {
        if (onApplyRequested)
            onApplyRequested();
    };
    addAndMakeVisible(applyButton);

    removeButton.setButtonText(TR("midi.remove"));
    removeButton.onClick = [this]
    {
        if (onRemoveRequested)
            onRemoveRequested();
    };
    addAndMakeVisible(removeButton);

    revealButton.setButtonText(TR("midi.reveal"));
    revealButton.onClick = [this]
    {
        const bool next = !guidesVisible;
        setGhostsVisible(next);
        if (onGhostsToggled)
            onGhostsToggled(next);
    };
    revealButton.setEnabled(false);
    addAndMakeVisible(revealButton);

    rowList.setEmptyText(TR("midi.empty"));
    rowList.setDrawFrame(false);
    rowList.onRowSelected = [this](int displayIndex)
    {
        if (displayIndex < 0 || displayIndex >= static_cast<int>(displayOrder.size()))
            return;
        selected = displayOrder[static_cast<size_t>(displayIndex)];
        updateApplyState();
        repaint();
        if (onSelectionChanged)
            onSelectionChanged(selected);
    };
    rowList.onEyeToggled = [this](int displayIndex, bool visible)
    {
        if (displayIndex < 0 || displayIndex >= static_cast<int>(displayOrder.size()))
            return;
        const int canonical = displayOrder[static_cast<size_t>(displayIndex)];
        if (canonical < 0 || canonical >= getRowCount())
            return;
        rows[static_cast<size_t>(canonical)].visible = visible;
        if (onGuideVisibilityToggled)
            onGuideVisibilityToggled(canonical, visible);
    };
    rowList.onPinToggled = [this](int displayIndex, bool pinned)
    {
        if (displayIndex < 0 || displayIndex >= static_cast<int>(displayOrder.size()))
            return;
        const auto id = rows[static_cast<size_t>(displayOrder[static_cast<size_t>(displayIndex)])].id;
        if (pinned)
            orderPinnedIds.insert(id);
        else
            orderPinnedIds.erase(id);
        publishRowsToTheList();
        rowList.setSelectedIndex(displayIndexForCanonical(selected));
    };
    rowList.onRenameCommitted = [this](int displayIndex, const juce::String& text)
    {
        if (displayIndex < 0 || displayIndex >= static_cast<int>(displayOrder.size()))
            return;
        const int canonical = displayOrder[static_cast<size_t>(displayIndex)];
        if (canonical >= 0 && canonical < getRowCount() && onGuideRenamed)
            onGuideRenamed(canonical, text);
    };
    addAndMakeVisible(rowList);

    status.setFont(AppFont::getFont(12.5f));
    status.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
    status.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(status);
    companionStatus.setFont(AppFont::getFont(12.5f));
    companionStatus.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
    addChildComponent(companionStatus);

    refreshLocalisedText();
    refreshTheme();
}

void MidiGuidePanel::refreshTheme()
{
    for (auto* button : {&importButton, &applyButton, &removeButton, &revealButton})
    {
        button->setColour(juce::TextButton::buttonColourId, APP_COLOR_BUTTON);
        button->setColour(juce::TextButton::buttonOnColourId,
                          APP_COLOR_BUTTON_ACTIVE);
        button->setColour(juce::TextButton::textColourOffId,
                          APP_COLOR_TEXT_PRIMARY);
        button->setColour(juce::TextButton::textColourOnId,
                          APP_COLOR_TEXT_PRIMARY);
    }
    status.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
    companionStatus.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
    rowList.refreshTheme();
    repaint();
}

void MidiGuidePanel::refreshLocalisedText()
{
    importButton.setButtonText(TR("midi.import"));
    removeButton.setButtonText(TR("midi.remove"));
    revealButton.setButtonText(guidesVisible ? TR("midi.hide") : TR("midi.reveal"));
    rowList.setEmptyText(TR("midi.empty"));
    updateApplyState();
}

void MidiGuidePanel::setGuides(const juce::StringArray& labels,
                               const juce::StringArray& ids, int selectedIndex)
{
    std::vector<Row> next;
    const int count = juce::jmax(labels.size(), ids.size());
    next.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i)
    {
        Row row;
        row.label = labels[i];
        row.id = ids[i];
        next.push_back(std::move(row));
    }
    setRows(next, selectedIndex);
}

void MidiGuidePanel::setRows(const std::vector<Row>& newRows, int selectedIndex)
{
    const bool countChanged = newRows.size() != rows.size();
    rows = newRows;
    selected = juce::jlimit(-1, juce::jmax(-1, getRowCount() - 1), selectedIndex);

    // Drop pin state of rows that no longer exist.
    for (auto it = orderPinnedIds.begin(); it != orderPinnedIds.end();)
    {
        const bool exists = std::any_of(
            rows.begin(), rows.end(),
            [&it](const Row& row) { return row.id == *it; });
        it = exists ? std::next(it) : orderPinnedIds.erase(it);
    }

    revealButton.setEnabled(selected >= 0);
    publishRowsToTheList();
    updateApplyState();
    repaint();
    if (countChanged && onRowCountChanged)
        onRowCountChanged();
}

int MidiGuidePanel::displayIndexForCanonical(int canonical) const
{
    for (int i = 0; i < static_cast<int>(displayOrder.size()); ++i)
        if (displayOrder[static_cast<size_t>(i)] == canonical)
            return i;
    return -1;
}

void MidiGuidePanel::publishRowsToTheList()
{
    displayOrder.clear();
    displayOrder.reserve(rows.size());
    for (int i = 0; i < static_cast<int>(rows.size()); ++i)
        if (orderPinnedIds.count(rows[static_cast<size_t>(i)].id) > 0)
            displayOrder.push_back(i);
    for (int i = 0; i < static_cast<int>(rows.size()); ++i)
        if (orderPinnedIds.count(rows[static_cast<size_t>(i)].id) == 0)
            displayOrder.push_back(i);

    std::vector<LayerRow> items;
    items.reserve(rows.size());
    for (int canonical : displayOrder)
    {
        const auto& row = rows[static_cast<size_t>(canonical)];
        LayerRow item;
        item.id = row.id;
        item.label = row.label;
        item.colour = row.colour;
        item.visible = row.visible;
        item.pinned = orderPinnedIds.count(row.id) > 0;
        items.push_back(std::move(item));
    }
    rowList.setRows(std::move(items));
    rowList.setSelectedIndex(displayIndexForCanonical(selected));
}

bool MidiGuidePanel::isRowVisible(int index) const
{
    return index >= 0 && index < getRowCount() &&
           rows[static_cast<size_t>(index)].visible;
}

void MidiGuidePanel::setStatusText(const juce::String& text)
{
    status.setText(text, juce::dontSendNotification);
}

void MidiGuidePanel::setCompanionPresences(const juce::StringArray& names)
{
    const bool present = !names.isEmpty();
    const auto text = present ? "TuneX MIDI Guide: " + names.joinIntoString(", ") : juce::String();
    if (companionStatus.getText() == text)
        return;
    const bool heightChanged = present != companionStatus.isVisible();
    companionStatus.setText(text, juce::dontSendNotification);
    companionStatus.setVisible(present);
    if (heightChanged && onRowCountChanged)
        onRowCountChanged();
    resized();
}

void MidiGuidePanel::setGhostsVisible(bool visible)
{
    guidesVisible = visible;
    revealButton.setButtonText(guidesVisible ? TR("midi.hide") : TR("midi.reveal"));
}

void MidiGuidePanel::setApplyEnabled(bool enabled)
{
    applyAllowed = enabled;
    updateApplyState();
}

void MidiGuidePanel::updateApplyState()
{
    const bool valid = selected >= 0 && selected < getRowCount();
    const bool isHost = valid && rows[static_cast<size_t>(selected)].host;
    const bool isLinked = valid && rows[static_cast<size_t>(selected)].linked;
    const bool isAmbiguous = valid && rows[static_cast<size_t>(selected)].ambiguousLink;
    applyButton.setEnabled(applyAllowed && (isHost || isLinked));
    removeButton.setEnabled(isHost);
    applyDisabledReason =
        valid && isAmbiguous
            ? juce::String::fromUTF8("Nombre compartido por varias voces")
        : valid && !isHost && !isLinked ? TR("midi.read_only")
                                        : juce::String();
    applyButton.setTooltip(applyDisabledReason);
    removeButton.setTooltip(
        valid && !isHost ? TR("midi.read_only") : juce::String());

    juce::String applyText = TR("midi.apply");
    if (isLinked)
        applyText += juce::String::fromUTF8(" \xE2\x86\x92 ") + rows[static_cast<size_t>(selected)].label;
    applyButton.setButtonText(applyText);
}

juce::Rectangle<int> MidiGuidePanel::getRowBounds(int index) const
{
    const int display = displayIndexForCanonical(index);
    if (display < 0)
        return {};
    return rowList.getRowBounds(display).translated(rowList.getX(),
                                                    rowList.getY());
}

juce::Rectangle<int> MidiGuidePanel::getEyeBounds(int index) const
{
    const int display = displayIndexForCanonical(index);
    if (display < 0)
        return {};
    return rowList.getEyeBounds(display).translated(rowList.getX(),
                                                   rowList.getY());
}

juce::Rectangle<int> MidiGuidePanel::getPinBounds(int index) const
{
    const int display = displayIndexForCanonical(index);
    if (display < 0)
        return {};
    return rowList.getPinBounds(display).translated(rowList.getX(),
                                                   rowList.getY());
}

bool MidiGuidePanel::handleRowClickAt(juce::Point<int> position)
{
    return rowList.handleClickAt(position - rowList.getPosition());
}

bool MidiGuidePanel::handleRowDoubleClickAt(juce::Point<int> position)
{
    return rowList.handleDoubleClickAt(position - rowList.getPosition());
}

void MidiGuidePanel::paint(juce::Graphics& g)
{
    // 0.6.5 (D-531): each of the three Layers sections draws the SAME card
    // geometry (width and height) so the drawer reads as one aligned column.
    const auto bounds = getLocalBounds().toFloat();
    g.setColour(APP_COLOR_SURFACE);
    g.fillRoundedRectangle(bounds, 8.0f);
    g.setColour(APP_COLOR_BORDER_SUBTLE);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 8.0f, 1.0f);
}

int MidiGuidePanel::getPreferredHeight() const
{
    return LayerRowList::sectionHeight;
}

void MidiGuidePanel::resized()
{
    auto area = getLocalBounds().reduced(kMarginX, kMarginY);
    auto buttons = area.removeFromTop(kButtonRow);
    importButton.setBounds(buttons.removeFromLeft(buttons.getWidth() / 2 - 2));
    buttons.removeFromLeft(4);
    removeButton.setBounds(buttons);

    area.removeFromTop(kRowGap);
    auto secondRow = area.removeFromTop(kButtonRow);
    applyButton.setBounds(secondRow.removeFromLeft(secondRow.getWidth() / 2 - 2));
    secondRow.removeFromLeft(4);
    revealButton.setBounds(secondRow);

    area.removeFromTop(kSectionGap);
    // Fixed five-row field, same width as the voices and harmony cards.
    listBounds = area.removeFromTop(LayerRowList::getFixedHeight());
    rowList.setBounds(listBounds);
    area.removeFromTop(kListGap);
    status.setBounds(area.removeFromTop(kStatusHeight));
    if (companionStatus.isVisible())
        companionStatus.setBounds(area.removeFromTop(kStatusHeight));
}
