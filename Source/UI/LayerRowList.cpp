// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "LayerRowList.h"
#include "Components/AppFont.h"

LayerRowList::LayerRowList()
{
    setInterceptsMouseClicks(true, false);
}

void LayerRowList::setRows(std::vector<LayerRow> newRows)
{
    rows = std::move(newRows);
    selected = juce::jlimit(-1, juce::jmax(-1, getRowCount() - 1), selected);
    repaint();
}

void LayerRowList::setSelectedIndex(int index)
{
    const int next = juce::jlimit(-1, juce::jmax(-1, getRowCount() - 1), index);
    if (next == selected)
        return;
    selected = next;
    repaint();
}

bool LayerRowList::isRowVisible(int index) const
{
    return index >= 0 && index < getRowCount() &&
           rows[static_cast<size_t>(index)].visible;
}

juce::String LayerRowList::getRowLabel(int index) const
{
    if (index < 0 || index >= getRowCount())
        return {};
    return rows[static_cast<size_t>(index)].label;
}

juce::Colour LayerRowList::getRowColour(int index) const
{
    if (index < 0 || index >= getRowCount())
        return {};
    return rows[static_cast<size_t>(index)].colour;
}

juce::Rectangle<int> LayerRowList::getRowBounds(int index) const
{
    return juce::Rectangle<int>(listInset, listInset + index * rowHeight,
                                juce::jmax(0, getWidth() - 2 * listInset),
                                rowHeight - 2);
}

juce::Rectangle<int> LayerRowList::getEyeBounds(int index) const
{
    auto row = getRowBounds(index);
    return row.removeFromRight(eyeAreaWidth).reduced(2, 4);
}

bool LayerRowList::handleClickAt(juce::Point<int> position)
{
    if (!getLocalBounds().contains(position))
        return false;
    if (position.y < listInset)
        return false;
    if (rows.empty())
        return false;

    const int index = (position.y - listInset) / rowHeight;
    if (index < 0 || index >= getRowCount())
        return false;
    if (position.y > getRowBounds(index).getBottom())
        return false;

    if (getEyeBounds(index).contains(position))
    {
        // The eye is view state: it never moves the selection (D-401 §6).
        auto& row = rows[static_cast<size_t>(index)];
        if (!row.eyeEnabled)
            return true;
        row.visible = !row.visible;
        repaint();
        if (onEyeToggled)
            onEyeToggled(index, row.visible);
        return true;
    }

    if (index == selected)
        return true;

    selected = index;
    repaint();
    if (onRowSelected)
        onRowSelected(selected);
    return true;
}

void LayerRowList::mouseDown(const juce::MouseEvent& e)
{
    handleClickAt(e.getPosition());
}

void LayerRowList::paintRow(juce::Graphics& g, int index, juce::Rectangle<int> row)
{
    const auto& entry = rows[static_cast<size_t>(index)];

    if (index == selected)
    {
        g.setColour(APP_COLOR_RAIL_ACTIVE);
        g.fillRoundedRectangle(row.toFloat(), 5.0f);
    }

    auto eyeArea = row.removeFromRight(eyeAreaWidth);
    auto swatchArea = row.removeFromLeft(swatchAreaWidth);
    const auto swatch = juce::Rectangle<int>(
        swatchArea.getX() + 4, row.getY() + 8, 4, row.getHeight() - 16);
    g.setColour(entry.colour.withAlpha(entry.visible ? 0.95f : 0.30f));
    g.fillRoundedRectangle(swatch.toFloat(), 2.0f);

    g.setColour(index == selected ? APP_COLOR_PRIMARY_GLOW
                                  : APP_COLOR_TEXT_PRIMARY);
    g.setFont(AppFont::getFont(13.0f));
    g.drawText(entry.label, row.withTrimmedLeft(6).withTrimmedRight(4),
               juce::Justification::centredLeft, true);

    // Eye: filled while the row is visible, struck through while hidden.
    const auto eye = eyeArea.reduced(2, 4).toFloat();
    const auto eyeShape = eye.reduced(2.0f, 5.0f);
    const float alpha = entry.eyeEnabled ? (entry.visible ? 0.95f : 0.40f) : 0.35f;
    g.setColour(entry.colour.withAlpha(alpha));
    g.drawEllipse(eyeShape, 1.2f);
    if (entry.visible)
    {
        juce::Rectangle<float> pupil(4.0f, 4.0f);
        pupil.setCentre(eyeShape.getCentre());
        g.fillEllipse(pupil);
    }
    else
    {
        g.drawLine(eyeShape.getX(), eyeShape.getBottom(), eyeShape.getRight(),
                   eyeShape.getY(), 1.2f);
    }
}

void LayerRowList::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds();

    g.setColour(APP_COLOR_SURFACE);
    g.fillRoundedRectangle(bounds.toFloat(), 7.0f);
    g.setColour(APP_COLOR_BORDER_SUBTLE);
    g.drawRoundedRectangle(bounds.toFloat().reduced(0.5f), 7.0f, 1.0f);

    if (rows.empty())
    {
        g.setColour(APP_COLOR_TEXT_MUTED);
        g.setFont(AppFont::getFont(13.0f));
        g.drawFittedText(emptyText, bounds.reduced(14),
                         juce::Justification::centred, 2);
        return;
    }

    for (int i = 0; i < getRowCount(); ++i)
    {
        const auto row = getRowBounds(i);
        if (row.getBottom() > bounds.getBottom())
            break;
        paintRow(g, i, row);
    }
}
