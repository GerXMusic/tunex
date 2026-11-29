#include "MidiGuidePanel.h"
#include "Components/AppFont.h"

namespace
{
constexpr int kRowHeight = 30;
} // namespace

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
    updateApplyState();
    repaint();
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

juce::String MidiGuidePanel::roleLabel(const juce::String& role)
{
    if (role == "lead")
        return TR("midi.role.lead");
    if (role == "harmony")
        return TR("midi.role.harmony");
    if (role == "double")
        return TR("midi.role.double");
    if (role == "adlib")
        return TR("midi.role.adlib");
    if (role == "otra")
        return TR("midi.role.other");
    return role;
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
    return juce::Rectangle<int>(
        listBounds.getX() + 4, listBounds.getY() + 4 + index * kRowHeight,
        listBounds.getWidth() - 8, kRowHeight - 2);
}

juce::Rectangle<int> MidiGuidePanel::getEyeBounds(int index) const
{
    auto row = getRowBounds(index);
    return row.removeFromRight(26).reduced(2, 4);
}

bool MidiGuidePanel::handleRowClickAt(juce::Point<int> position)
{
    if (!listBounds.contains(position))
        return false;
    if (position.y < listBounds.getY() + 4)
        return false;

    const int index =
        (position.y - listBounds.getY() - 4) / kRowHeight;
    if (index < 0 || index >= getRowCount())
        return false;
    if (position.y > getRowBounds(index).getBottom())
        return false;

    if (getEyeBounds(index).contains(position))
    {
        // Per-source eye (D-401 §6): view state, no selection move.
        rows[static_cast<size_t>(index)].visible =
            !rows[static_cast<size_t>(index)].visible;
        repaint();
        if (onGuideVisibilityToggled)
            onGuideVisibilityToggled(index,
                                     rows[static_cast<size_t>(index)].visible);
        return true;
    }

    if (index == selected)
        return true;

    selected = index;
    updateApplyState();
    repaint();
    if (onSelectionChanged)
        onSelectionChanged(selected);
    return true;
}

void MidiGuidePanel::paint(juce::Graphics& g)
{
    g.fillAll(APP_COLOR_DRAWER);

    g.setColour(APP_COLOR_SURFACE);
    g.fillRoundedRectangle(listBounds.toFloat(), 7.0f);
    g.setColour(APP_COLOR_BORDER_SUBTLE);
    g.drawRoundedRectangle(listBounds.toFloat().reduced(0.5f), 7.0f, 1.0f);

    if (rows.empty())
    {
        g.setColour(APP_COLOR_TEXT_MUTED);
        g.setFont(AppFont::getFont(13.0f));
        g.drawFittedText(TR("midi.empty"), listBounds.reduced(14),
                         juce::Justification::centred, 2);
        return;
    }

    for (int i = 0; i < getRowCount(); ++i)
    {
        auto row = getRowBounds(i);
        if (row.getBottom() > listBounds.getBottom())
            break;
        const auto& entry = rows[static_cast<size_t>(i)];
        if (i == selected)
        {
            g.setColour(APP_COLOR_RAIL_ACTIVE);
            g.fillRoundedRectangle(row.toFloat(), 5.0f);
        }

        // Colour swatch: the same colour the canvas paints this source with.
        auto eyeArea = row.removeFromRight(26);
        auto roleArea = row.removeFromRight(74);
        auto swatchArea = row.removeFromLeft(14);
        const auto swatch = juce::Rectangle<int>(
            swatchArea.getX() + 4, row.getY() + 8, 4, row.getHeight() - 16);
        g.setColour(entry.colour.withAlpha(entry.visible ? 0.95f : 0.30f));
        g.fillRoundedRectangle(swatch.toFloat(), 2.0f);

        g.setColour(i == selected ? APP_COLOR_PRIMARY_GLOW
                                  : APP_COLOR_TEXT_PRIMARY);
        g.setFont(AppFont::getFont(13.0f));
        g.drawText(entry.label, row.withTrimmedLeft(6).withTrimmedRight(4),
                   juce::Justification::centredLeft, true);

        if (entry.role.isNotEmpty() && !roleArea.isEmpty())
        {
            g.setColour(entry.visible ? APP_COLOR_TEXT_MUTED
                                      : APP_COLOR_TEXT_MUTED.withAlpha(0.45f));
            g.setFont(AppFont::getFont(11.0f));
            g.drawText(roleLabel(entry.role),
                       roleArea.withTrimmedRight(6),
                       juce::Justification::centredRight, false);
        }

        // Eye: filled while the source is visible, struck through while hidden.
        const auto eye = eyeArea.reduced(2, 4).toFloat();
        const auto eyeShape = eye.reduced(2.0f, 5.0f);
        const auto eyeColour =
            entry.colour.withAlpha(entry.visible ? 0.95f : 0.40f);
        g.setColour(eyeColour);
        g.drawEllipse(eyeShape, 1.2f);
        if (entry.visible)
        {
            juce::Rectangle<float> pupil(4.0f, 4.0f);
            pupil.setCentre(eyeShape.getCentre());
            g.fillEllipse(pupil);
        }
        else
        {
            g.drawLine(eyeShape.getX(), eyeShape.getBottom(),
                       eyeShape.getRight(), eyeShape.getY(), 1.2f);
        }
    }
}

void MidiGuidePanel::mouseDown(const juce::MouseEvent& e)
{
    handleRowClickAt(e.getPosition());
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
}
