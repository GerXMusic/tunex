#include "MidiGuidePanel.h"
#include "Components/AppFont.h"

MidiGuidePanel::MidiGuidePanel()
{
    importButton.setButtonText(TR("midi.import"));
    importButton.setColour(juce::TextButton::buttonColourId,
                           APP_COLOR_SURFACE_RAISED);
    importButton.onClick = [this]
    {
        if (onImportRequested)
            onImportRequested();
    };
    addAndMakeVisible(importButton);

    applyButton.setButtonText(TR("midi.apply"));
    applyButton.setColour(juce::TextButton::buttonColourId,
                          APP_COLOR_SURFACE_RAISED);
    applyButton.onClick = [this]
    {
        if (onApplyRequested)
            onApplyRequested();
    };
    addAndMakeVisible(applyButton);

    removeButton.setButtonText(TR("midi.remove"));
    removeButton.setColour(juce::TextButton::buttonColourId,
                           APP_COLOR_SURFACE_RAISED);
    removeButton.onClick = [this]
    {
        if (onRemoveRequested)
            onRemoveRequested();
    };
    addAndMakeVisible(removeButton);

    revealButton.setButtonText(TR("midi.reveal"));
    revealButton.setColour(juce::TextButton::buttonColourId,
                           APP_COLOR_SURFACE_RAISED);
    revealButton.onClick = [this]
    {
        const bool next = !guidesVisible;
        setGhostsVisible(next);
        if (onGhostsToggled)
            onGhostsToggled(next);
        // 2026-11-28: mostrar/ocultar la guia no mueve la vista; el scroll
        // solo ocurre si el usuario lo pide explicitamente.
    };
    revealButton.setEnabled(false);
    addAndMakeVisible(revealButton);

    // V6/D-407: the rows are the shared list; this panel only feeds it.
    rowList.setEmptyText(TR("midi.empty"));
    rowList.onRowSelected = [this](int index)
    {
        selected = index;
        updateApplyState();
        repaint();
        if (onSelectionChanged)
            onSelectionChanged(selected);
    };
    rowList.onEyeToggled = [this](int index, bool visible)
    {
        if (index < 0 || index >= getRowCount())
            return;
        rows[static_cast<size_t>(index)].visible = visible;
        if (onGuideVisibilityToggled)
            onGuideVisibilityToggled(index, visible);
    };
    addAndMakeVisible(rowList);

    status.setFont(AppFont::getFont(12.5f));
    status.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
    status.setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(status);
    companionStatus.setFont(AppFont::getFont(12.5f));
    companionStatus.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
    addChildComponent(companionStatus);

    refreshLocalisedText();
}

void MidiGuidePanel::refreshLocalisedText()
{
    importButton.setButtonText(TR("midi.import"));
    applyButton.setButtonText(TR("midi.apply"));
    removeButton.setButtonText(TR("midi.remove"));
    revealButton.setButtonText(guidesVisible ? TR("midi.hide") : TR("midi.reveal"));
    rowList.setEmptyText(TR("midi.empty"));
    // The read-only reason is user-visible text too; rebuild it in the new
    // language and re-apply it to the buttons.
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
    revealButton.setEnabled(selected >= 0);
    publishRowsToTheList();
    updateApplyState();
    repaint();
    // V8/D-410: the section's height follows the row count; the layers panel
    // re-measures both sections (same contract as TrackListPanel).
    if (countChanged && onRowCountChanged)
        onRowCountChanged();
}

void MidiGuidePanel::publishRowsToTheList()
{
    std::vector<LayerRow> items;
    items.reserve(rows.size());
    for (const auto& row : rows)
    {
        LayerRow item;
        item.id = row.id;
        item.label = row.label;
        item.colour = row.colour;
        item.visible = row.visible;
        items.push_back(std::move(item));
    }
    rowList.setRows(std::move(items));
    rowList.setSelectedIndex(selected);
}

bool MidiGuidePanel::isRowVisible(int index) const
{
    return index >= 0 && index < getRowCount() && rows[static_cast<size_t>(index)].visible;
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
    // D-401 §7: only the owner's row may be applied or removed. The reason is
    // kept here (and as the button tooltip) instead of a silent disabled state.
    const bool isHost =
        selected >= 0 && selected < getRowCount() &&
        rows[static_cast<size_t>(selected)].host;
    applyButton.setEnabled(applyAllowed && isHost);
    removeButton.setEnabled(isHost);
    applyDisabledReason =
        selected >= 0 && !isHost ? TR("midi.read_only") : juce::String();
    applyButton.setTooltip(applyDisabledReason);
    removeButton.setTooltip(applyDisabledReason);
}

juce::Rectangle<int> MidiGuidePanel::getRowBounds(int index) const
{
    return rowList.getRowBounds(index).translated(rowList.getX(),
                                                  rowList.getY());
}

juce::Rectangle<int> MidiGuidePanel::getEyeBounds(int index) const
{
    return rowList.getEyeBounds(index).translated(rowList.getX(),
                                                  rowList.getY());
}

bool MidiGuidePanel::handleRowClickAt(juce::Point<int> position)
{
    return rowList.handleClickAt(position - rowList.getPosition());
}

void MidiGuidePanel::paint(juce::Graphics& g)
{
    g.fillAll(APP_COLOR_DRAWER);
}

int MidiGuidePanel::getPreferredHeight() const
{
    // Buttons, gap, buttons, gap, the row list (one row at least, like the
    // instances section) and the transient status line. No details line: V8
    // removed it ("nada de información").
    const int rows = juce::jmax(1, getRowCount());
    const int listHeight = rows * LayerRowList::rowHeight +
                           2 * LayerRowList::listInset;
    return kMarginY * 2 + kButtonRow * 2 + kRowGap + kSectionGap +
           listHeight + kListGap + kStatusHeight +
           (companionStatus.isVisible() ? kButtonRow : 0);
}

void MidiGuidePanel::resized()
{
    auto area = getLocalBounds().reduced(kMarginX, kMarginY);
    auto buttons = area.removeFromTop(kButtonRow);
    importButton.setBounds(buttons.removeFromLeft(buttons.getWidth() / 2 - 3));
    buttons.removeFromLeft(6);
    removeButton.setBounds(buttons.removeFromLeft(buttons.getWidth()));

    area.removeFromTop(kRowGap);
    auto secondRow = area.removeFromTop(kButtonRow);
    applyButton.setBounds(secondRow.removeFromLeft(secondRow.getWidth() / 2 - 3));
    secondRow.removeFromLeft(6);
    revealButton.setBounds(secondRow);

    area.removeFromTop(kSectionGap);
    status.setBounds(area.removeFromBottom(kStatusHeight));
    area.removeFromBottom(kListGap);
    if (companionStatus.isVisible())
        companionStatus.setBounds(area.removeFromBottom(kButtonRow));
    listBounds = area;
    rowList.setBounds(listBounds);
}
