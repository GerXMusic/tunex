// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "LayerRowList.h"
#include "Components/AppFont.h"

LayerRowList::LayerRowList()
{
    setInterceptsMouseClicks(true, true);
    verticalScrollBar.setAutoHide(false);
    verticalScrollBar.setSingleStepSize(rowHeight);
    styleCanvasScrollBar(verticalScrollBar);
    verticalScrollBar.addListener(this);
    addChildComponent(verticalScrollBar);

    renameEditor.setVisible(false);
    renameEditor.setMultiLine(false);
    renameEditor.setReturnKeyStartsNewLine(false);
    renameEditor.setSelectAllWhenFocused(true);
    renameEditor.setFont(AppFont::getFont(13.0f));
    renameEditor.addListener(this);
    addChildComponent(renameEditor);
    applyThemeColours();
}

void LayerRowList::applyThemeColours()
{
    renameEditor.setColour(juce::TextEditor::backgroundColourId,
                           APP_COLOR_SURFACE_RAISED);
    renameEditor.setColour(juce::TextEditor::textColourId,
                           APP_COLOR_TEXT_PRIMARY);
    renameEditor.setColour(juce::TextEditor::outlineColourId,
                           APP_COLOR_PRIMARY);
    renameEditor.setColour(juce::TextEditor::focusedOutlineColourId,
                           APP_COLOR_PRIMARY);
    refreshCanvasScrollBar(verticalScrollBar);
}

void LayerRowList::refreshTheme()
{
    applyThemeColours();
    repaint();
}

LayerRowList::~LayerRowList()
{
    verticalScrollBar.removeListener(this);
    renameEditor.removeListener(this);
}

void LayerRowList::setRows(std::vector<LayerRow> newRows)
{
    if (renameEditor.isVisible())
        cancelRename();
    rows = std::move(newRows);
    selected = juce::jlimit(-1, juce::jmax(-1, getRowCount() - 1), selected);
    clampScroll();
    updateScrollBar();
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
    const int reserved = verticalScrollBar.isVisible() ? scrollBarWidth : 0;
    return juce::Rectangle<int>(listInset,
                                listInset + index * rowHeight - scrollOffset,
                                juce::jmax(0, getWidth() - 2 * listInset - reserved),
                                rowHeight - 2);
}

juce::Rectangle<int> LayerRowList::getEyeBounds(int index) const
{
    auto row = getRowBounds(index);
    return row.removeFromRight(eyeAreaWidth).reduced(2, 4);
}

juce::Rectangle<int> LayerRowList::getPinBounds(int index) const
{
    auto row = getRowBounds(index);
    row.removeFromRight(eyeAreaWidth);
    return row.removeFromRight(pinAreaWidth).reduced(2, 4);
}

int LayerRowList::rowIndexAt(juce::Point<int> position) const
{
    if (!getLocalBounds().contains(position) || rows.empty())
        return -1;
    const int contentY = position.y - listInset + scrollOffset;
    if (contentY < 0)
        return -1;
    const int index = contentY / rowHeight;
    if (index < 0 || index >= getRowCount())
        return -1;
    if (position.y > getRowBounds(index).getBottom())
        return -1;
    if (position.x >= getRowBounds(index).getRight() + 1 &&
        verticalScrollBar.isVisible())
        return -1;
    return index;
}

bool LayerRowList::handleClickAt(juce::Point<int> position)
{
    const int index = rowIndexAt(position);
    if (index < 0)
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

    if (getPinBounds(index).contains(position))
    {
        auto& row = rows[static_cast<size_t>(index)];
        if (!row.pinEnabled)
            return true;
        row.pinned = !row.pinned;
        repaint();
        if (onPinToggled)
            onPinToggled(index, row.pinned);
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

bool LayerRowList::handleDoubleClickAt(juce::Point<int> position)
{
    const int index = rowIndexAt(position);
    if (index < 0)
        return false;
    if (getEyeBounds(index).contains(position) ||
        getPinBounds(index).contains(position))
        return false;
    beginRename(index);
    return true;
}

void LayerRowList::beginRename(int index)
{
    if (index < 0 || index >= getRowCount())
        return;
    renamingRow = index;
    auto row = getRowBounds(index);
    auto textArea = row.withTrimmedLeft(swatchAreaWidth + 2)
                        .withTrimmedRight(eyeAreaWidth + pinAreaWidth + 2);
    renameEditor.setBounds(textArea.reduced(0, 1));
    renameEditor.setText(rows[static_cast<size_t>(index)].label, false);
    renameEditor.setVisible(true);
    renameEditor.toFront(false);
    renameEditor.grabKeyboardFocus();
    renameEditor.selectAll();
}

void LayerRowList::commitRename()
{
    if (renamingRow < 0 || finishingRename)
        return;
    finishingRename = true;
    const int index = renamingRow;
    const juce::String text = renameEditor.getText().trim();
    renamingRow = -1;
    renameEditor.setVisible(false);
    if (index >= 0 && index < getRowCount() && text.isNotEmpty() &&
        text != rows[static_cast<size_t>(index)].label && onRenameCommitted)
        onRenameCommitted(index, text);
    finishingRename = false;
}

void LayerRowList::cancelRename()
{
    if (renamingRow < 0)
        return;
    finishingRename = true;
    renamingRow = -1;
    renameEditor.setVisible(false);
    finishingRename = false;
}

void LayerRowList::textEditorReturnKeyPressed(juce::TextEditor&)
{
    commitRename();
}

void LayerRowList::textEditorEscapeKeyPressed(juce::TextEditor&)
{
    cancelRename();
}

void LayerRowList::textEditorFocusLost(juce::TextEditor&)
{
    commitRename();
}

void LayerRowList::mouseDown(const juce::MouseEvent& e)
{
    handleClickAt(e.getPosition());
}

void LayerRowList::mouseDoubleClick(const juce::MouseEvent& e)
{
    handleDoubleClickAt(e.getPosition());
}

int LayerRowList::getContentHeight() const
{
    if (rows.empty())
        return 0;
    return 2 * listInset + getRowCount() * rowHeight;
}

void LayerRowList::clampScroll()
{
    const int maximum = juce::jmax(0, getContentHeight() - getHeight());
    scrollOffset = juce::jlimit(0, maximum, scrollOffset);
}

void LayerRowList::updateScrollBar()
{
    const bool needed = getRowCount() > maxVisibleRows;
    verticalScrollBar.setVisible(needed);
    if (!needed)
    {
        scrollOffset = 0;
        return;
    }
    verticalScrollBar.setBounds(
        juce::jmax(0, getWidth() - scrollBarWidth - 1), listInset,
        scrollBarWidth, juce::jmax(1, getHeight() - 2 * listInset));
    verticalScrollBar.setRangeLimits(0.0, static_cast<double>(getContentHeight()),
                                     juce::dontSendNotification);
    verticalScrollBar.setCurrentRange(
        static_cast<double>(scrollOffset), static_cast<double>(getHeight()),
        juce::dontSendNotification);
}

void LayerRowList::scrollBarMoved(juce::ScrollBar*, double newRangeStart)
{
    const int next = static_cast<int>(std::round(newRangeStart));
    if (next == scrollOffset)
        return;
    scrollOffset = next;
    clampScroll();
    updateScrollBar();
    repaint();
}

void LayerRowList::scrollBy(int pixels)
{
    if (pixels == 0)
        return;
    const int before = scrollOffset;
    scrollOffset += pixels;
    clampScroll();
    if (scrollOffset != before)
    {
        updateScrollBar();
        repaint();
    }
}

void LayerRowList::mouseWheelMove(const juce::MouseEvent&,
                                  const juce::MouseWheelDetails& wheel)
{
    const int step = static_cast<int>(rowHeight * 3.0f * wheel.deltaY);
    scrollBy(-(step != 0 ? step : (wheel.deltaY > 0 ? rowHeight : -rowHeight)));
}

void LayerRowList::resized()
{
    clampScroll();
    updateScrollBar();
}

void LayerRowList::paintRow(juce::Graphics& g, int index, juce::Rectangle<int> row)
{
    const auto& entry = rows[static_cast<size_t>(index)];

    if (index == selected)
    {
        g.setColour(APP_COLOR_BUTTON_ACTIVE.withAlpha(0.72f));
        g.fillRoundedRectangle(row.toFloat(), 5.0f);
    }
    else if (entry.pinned)
    {
        g.setColour(APP_COLOR_PRIMARY.withAlpha(0.12f));
        g.fillRoundedRectangle(row.toFloat(), 5.0f);
    }

    auto eyeArea = row.removeFromRight(eyeAreaWidth);
    auto pinArea = row.removeFromRight(pinAreaWidth);
    auto swatchArea = row.removeFromLeft(swatchAreaWidth);
    const bool greyTheme = currentThemeMode() == 2;
    const auto rowBackground =
        index == selected ? APP_COLOR_BUTTON_ACTIVE : APP_COLOR_DRAWER;
    const auto guideInk =
        greyTheme ? ensureReadableColour(entry.colour, rowBackground, 3.0f, true)
                  : entry.colour;
    const auto swatch = juce::Rectangle<int>(
        swatchArea.getX() + 4, row.getY() + 8, 4, row.getHeight() - 16);
    g.setColour(guideInk.withAlpha(entry.visible ? 0.95f : 0.30f));
    g.fillRoundedRectangle(swatch.toFloat(), 2.0f);

    // Selected rows keep the crisp primary text colour in both themes; the
    // old glow colour was nearly invisible on the light surface.
    g.setColour(APP_COLOR_TEXT_PRIMARY);
    g.setFont(index == selected ? AppFont::getBoldFont(13.0f)
                                : AppFont::getFont(13.0f));
    g.drawText(entry.label, row.withTrimmedLeft(6).withTrimmedRight(4),
               juce::Justification::centredLeft, true);

    // Pin: a small pushpin at the left of the eye. Pinned is filled and lit.
    {
        const auto area = pinArea.reduced(4, 6).toFloat();
        const auto centreX = area.getCentreX();
        const float top = area.getY();
        const float bottom = area.getBottom();
        const auto eyeInk = entry.colour.getPerceivedBrightness() > 0.58f
                                ? entry.colour.darker(0.25f)
                                : entry.colour;
        g.setColour(entry.pinEnabled
                        ? (entry.pinned ? APP_COLOR_PRIMARY
                                        : APP_COLOR_TEXT_MUTED.withAlpha(0.70f))
                        : APP_COLOR_TEXT_MUTED.withAlpha(0.25f));
        if (entry.pinned)
        {
            g.fillEllipse(centreX - 3.2f, top, 6.4f, 4.6f);
            g.fillRect(centreX - 0.8f, top + 3.8f, 1.6f, bottom - top - 3.8f);
        }
        else
        {
            g.drawEllipse(centreX - 3.0f, top + 0.6f, 6.0f, 4.4f, 1.2f);
            g.drawLine(centreX, top + 4.8f, centreX, bottom - 0.6f, 1.2f);
        }
        juce::ignoreUnused(eyeInk);
    }

    // 0.6.5 (D-531): restore the horizontal oval of 0.6.3. 0.6.4 reduced the
    // area to a near-circle. Visible = filled pupil; hidden = struck through.
    // Eye: in light mode the palette colours sit on a pale selected row, so
    // darken the ink enough to keep the icon visible (0.6.6).
    {
        const auto eye = eyeArea.reduced(2, 3).toFloat();
        const auto eyeShape = eye.reduced(2.0f, 5.0f);
        const bool light = currentThemeMode() == 1;
        // 0.6.12: the grey theme lifts palette pastels to readable ink too,
        // matching the MIDI ghost colours on the canvas.
        const auto ink = light
                             ? entry.colour.darker(0.52f)
                             : (greyTheme ? ensureReadableColour(
                                                entry.colour, rowBackground,
                                                3.0f, true)
                                          : (entry.colour
                                                         .getPerceivedBrightness() >
                                                     0.58f
                                                 ? entry.colour.darker(0.25f)
                                                 : entry.colour));
        const float alpha =
            entry.eyeEnabled ? (entry.visible ? 0.95f : 0.55f) : 0.38f;
        g.setColour(ink.withAlpha(alpha));
        g.drawEllipse(eyeShape, 1.5f);
        if (entry.visible)
        {
            juce::Rectangle<float> pupil(4.2f, 4.2f);
            pupil.setCentre(eyeShape.getCentre());
            g.fillEllipse(pupil);
        }
        else
        {
            g.drawLine(eyeShape.getX(), eyeShape.getBottom(),
                       eyeShape.getRight(), eyeShape.getY(), 1.5f);
        }
    }
}

void LayerRowList::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds();

    if (drawFrame)
    {
        g.setColour(APP_COLOR_SURFACE);
        g.fillRoundedRectangle(bounds.toFloat(), 8.0f);
        g.setColour(APP_COLOR_BORDER_SUBTLE);
        g.drawRoundedRectangle(bounds.toFloat().reduced(0.5f), 8.0f, 1.0f);
    }

    if (rows.empty())
    {
        g.setColour(APP_COLOR_TEXT_MUTED);
        g.setFont(AppFont::getFont(13.0f));
        g.drawFittedText(emptyText, bounds.reduced(14),
                         juce::Justification::centred, 2);
        return;
    }

    const int clipRight = verticalScrollBar.isVisible()
                              ? verticalScrollBar.getX() - 1
                              : getWidth() - listInset;
    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(listInset, listInset,
                       juce::jmax(0, clipRight - listInset),
                       juce::jmax(0, getHeight() - 2 * listInset));
    for (int i = 0; i < getRowCount(); ++i)
    {
        const auto row = getRowBounds(i);
        if (row.getBottom() <= listInset)
            continue;
        if (row.getY() >= getHeight() - listInset)
            break;
        paintRow(g, i, row);
    }
}
