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

    details.setFont(AppFont::getFont(12.0f));
    details.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
    details.setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(details);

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
    rows = newRows;
    selected = juce::jlimit(-1, juce::jmax(-1, getRowCount() - 1), selectedIndex);
    revealButton.setEnabled(selected >= 0);
    publishRowsToTheList();
    updateApplyState();
    repaint();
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

void MidiGuidePanel::setGuideDetails(const juce::String& text)
{
    details.setText(text, juce::dontSendNotification);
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

void MidiGuidePanel::resized()
{
    auto area = getLocalBounds().reduced(12, 10);
    auto buttons = area.removeFromTop(30);
    importButton.setBounds(buttons.removeFromLeft(buttons.getWidth() / 2 - 3));
    buttons.removeFromLeft(6);
    removeButton.setBounds(buttons.removeFromLeft(buttons.getWidth()));

    area.removeFromTop(6);
    auto secondRow = area.removeFromTop(30);
    applyButton.setBounds(secondRow.removeFromLeft(secondRow.getWidth() / 2 - 3));
    secondRow.removeFromLeft(6);
    revealButton.setBounds(secondRow);

    area.removeFromTop(10);
    status.setBounds(area.removeFromBottom(44));
    details.setBounds(area.removeFromBottom(42));
    area.removeFromBottom(4);
    listBounds = area;
    rowList.setBounds(listBounds);
}
