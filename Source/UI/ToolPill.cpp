#include "ToolPill.h"
#include "Components/AppFont.h"

namespace
{
constexpr int kSlot = 40;
constexpr int kMenuSlot = 34;
constexpr int kPadX = 8;
constexpr int kPadY = 7;
constexpr int kBaseHeight = kSlot + 2 * kPadY;
} // namespace

ToolPill::ToolPill()
{
    // 0.3.2 (V2): same six groups as the top bar, in the same order.
    const auto& groups = editorToolGroups();
    for (const auto& group : groups)
        slots.push_back({group.tool, isAdvancedOnlyTool(group.tool)});
    setVisible(false);
    setInterceptsMouseClicks(true, false);
}

int ToolPill::visibleSlotCount() const
{
    int count = 0;
    for (const auto& slot : slots)
    {
        if (slot.advancedOnly && editorMode != EditorUiMode::Advanced)
            continue;
        ++count;
    }
    return count;
}

int ToolPill::visibleIndexForGroup(int groupIndex) const
{
    int visibleIndex = 0;
    for (int i = 0; i < static_cast<int>(slots.size()); ++i)
    {
        const auto& slot = slots[static_cast<size_t>(i)];
        if (slot.advancedOnly && editorMode != EditorUiMode::Advanced)
            continue;
        if (i == groupIndex)
            return visibleIndex;
        ++visibleIndex;
    }
    return -1;
}

int ToolPill::groupIndexForVisibleSlot(int visibleIndex) const
{
    int index = 0;
    for (int i = 0; i < static_cast<int>(slots.size()); ++i)
    {
        const auto& slot = slots[static_cast<size_t>(i)];
        if (slot.advancedOnly && editorMode != EditorUiMode::Advanced)
            continue;
        if (index == visibleIndex)
            return i;
        ++index;
    }
    return -1;
}

EditorTool ToolPill::displayedToolForSlot(int visibleIndex) const
{
    const int groupIndex = groupIndexForVisibleSlot(visibleIndex);
    if (groupIndex < 0)
        return EditorTool::Main;
    if (toolGroupIndexOf(currentTool) == groupIndex)
        return currentTool;
    return slots[static_cast<size_t>(groupIndex)].tool;
}

juce::Rectangle<int> ToolPill::slotBounds(int index) const
{
    if (index < 0 || index >= visibleSlotCount())
        return {};
    return {kPadX + index * kSlot, kPadY, kSlot, kSlot};
}

juce::Rectangle<int> ToolPill::menuBoxBounds() const
{
    const int count = visibleSlotCount();
    return {kPadX + count * kSlot + 8, kPadY, kMenuSlot, kSlot};
}

juce::Rectangle<int> ToolPill::submenuColumnBounds() const
{
    if (openSubmenuSlot < 0 || submenuEntries.empty())
        return {};
    const auto row = slotBounds(openSubmenuSlot);
    const int height = 4 + static_cast<int>(submenuEntries.size()) * kSlot + kPadY;
    return {row.getX(), kPadY + kSlot - 4, kSlot, height};
}

juce::Rectangle<int> ToolPill::submenuSlotBounds(int index) const
{
    if (openSubmenuSlot < 0 || index < 0 ||
        index >= static_cast<int>(submenuEntries.size()))
        return {};
    return {slotBounds(openSubmenuSlot).getX(), kPadY + kSlot + index * kSlot,
            kSlot, kSlot};
}

int ToolPill::slotAt(juce::Point<int> p) const
{
    const int count = visibleSlotCount();
    for (int i = 0; i < count; ++i)
        if (slotBounds(i).contains(p))
            return i;
    return -1;
}

ToolPill::Target ToolPill::targetAt(juce::Point<int> p) const
{
    if (openSubmenuSlot >= 0)
    {
        for (int i = 0; i < static_cast<int>(submenuEntries.size()); ++i)
            if (submenuSlotBounds(i).contains(p))
                return {TargetKind::Submenu, i};
    }
    const int row = slotAt(p);
    if (row >= 0)
        return {TargetKind::Row, row};
    if (menuBoxBounds().contains(p))
        return {TargetKind::Menu, 0};
    return {};
}

void ToolPill::openSubmenuForSlot(int visibleIndex)
{
    const int groupIndex = groupIndexForVisibleSlot(visibleIndex);
    if (groupIndex < 0)
    {
        closeSubmenu();
        return;
    }
    const auto& groups = editorToolGroups();
    const auto& group = groups[static_cast<size_t>(groupIndex)];
    if (group.submenuCount <= 0)
    {
        closeSubmenu();
        return;
    }

    std::vector<EditorTool> entries;
    // The icon shows one tool of this group (active sub-tool or default); it
    // is never repeated in the column.
    const EditorTool displayed = displayedToolForSlot(visibleIndex);
    for (int i = 0; i < group.submenuCount; ++i)
    {
        const auto entry = group.submenu[static_cast<size_t>(i)];
        if (entry == displayed)
            continue;
        entries.push_back(entry);
    }
    if (entries.empty())
    {
        closeSubmenu();
        return;
    }

    openSubmenuSlot = visibleIndex;
    submenuEntries = std::move(entries);
    const int width = getWidth() > 0
                          ? getWidth()
                          : kPadX * 2 + visibleSlotCount() * kSlot + 8 + kMenuSlot;
    const int height = kPadY + kSlot +
                       static_cast<int>(submenuEntries.size()) * kSlot + kPadY;
    setBounds(getX(), getY(), width, height);
    repaint();
}

void ToolPill::closeSubmenu()
{
    if (openSubmenuSlot < 0)
        return;
    openSubmenuSlot = -1;
    hoveredSubmenu = -1;
    submenuEntries.clear();
    setBounds(getX(), getY(), getWidth(), kBaseHeight);
    repaint();
}

bool ToolPill::activate(Target target)
{
    switch (target.kind)
    {
    case TargetKind::Row:
    {
        const auto tool = displayedToolForSlot(target.index);
        if (!isToolAvailable(tool))
            return false;
        currentTool = tool;
        if (onToolSelected)
            onToolSelected(tool);
        return true;
    }
    case TargetKind::Submenu:
        if (target.index < 0 ||
            target.index >= static_cast<int>(submenuEntries.size()))
            return false;
        {
            const auto tool = submenuEntries[static_cast<size_t>(target.index)];
            if (!isToolAvailable(tool))
                return false;
            currentTool = tool;
            if (onToolSelected)
                onToolSelected(tool);
            return true;
        }
    case TargetKind::Menu:
        if (onMenuRequested)
            onMenuRequested();
        return true;
    case TargetKind::None:
        break;
    }
    return false;
}

void ToolPill::setCurrentTool(EditorTool tool)
{
    currentTool = tool;
    if (openSubmenuSlot >= 0)
    {
        const int groupIndex = groupIndexForVisibleSlot(openSubmenuSlot);
        if (groupIndex >= 0 && toolGroupIndexOf(tool) == groupIndex)
            openSubmenuForSlot(openSubmenuSlot);
    }
    repaint();
}

void ToolPill::setEditorMode(EditorUiMode mode)
{
    if (editorMode == mode)
        return;
    editorMode = mode;
    if (isAdvancedOnlyTool(currentTool) && mode != EditorUiMode::Advanced)
        currentTool = EditorTool::Main;
    if (openSubmenuSlot >= 0)
    {
        const int groupIndex = groupIndexForVisibleSlot(openSubmenuSlot);
        if (groupIndex < 0 ||
            (isAdvancedOnlyTool(slots[static_cast<size_t>(groupIndex)].tool) &&
             mode != EditorUiMode::Advanced))
            closeSubmenu();
    }
    resized();
    repaint();
}

void ToolPill::refreshLocalisedText()
{
    repaint();
}

void ToolPill::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    const auto row = bounds.withHeight(static_cast<float>(kBaseHeight));

    // Shadow and row body.
    g.setColour(juce::Colours::black.withAlpha(0.38f));
    g.fillRoundedRectangle(row.translated(0.0f, 3.0f).reduced(1.0f), 16.0f);
    g.setColour(APP_COLOR_TOOL_PILL);
    g.fillRoundedRectangle(row.reduced(1.0f), 15.0f);
    g.setColour(APP_COLOR_BORDER_HIGHLIGHT.withAlpha(0.9f));
    g.drawRoundedRectangle(row.reduced(1.0f), 15.0f, 1.0f);

    // Column attached under the hovered group icon.
    if (openSubmenuSlot >= 0 && !submenuEntries.empty())
    {
        const auto column = submenuColumnBounds().toFloat();
        g.setColour(juce::Colours::black.withAlpha(0.38f));
        g.fillRoundedRectangle(column.translated(0.0f, 3.0f).reduced(1.0f), 12.0f);
        g.setColour(APP_COLOR_TOOL_PILL);
        g.fillRoundedRectangle(column.reduced(1.0f), 12.0f);
        g.setColour(APP_COLOR_BORDER_HIGHLIGHT.withAlpha(0.9f));
        g.drawRoundedRectangle(column.reduced(1.0f), 12.0f, 1.0f);
        // Hide the seam with the row.
        g.setColour(APP_COLOR_TOOL_PILL);
        g.fillRect(column.getX() + 2.0f, column.getY(),
                   column.getWidth() - 4.0f, 5.0f);
    }

    const int count = visibleSlotCount();
    for (int i = 0; i < count; ++i)
    {
        const int groupIndex = groupIndexForVisibleSlot(i);
        if (groupIndex < 0)
            continue;
        const auto tool = displayedToolForSlot(i);
        const auto slot = slotBounds(i).toFloat().reduced(5.0f);
        const bool active = toolGroupIndexOf(currentTool) == groupIndex;
        const bool hover = i == hovered;

        if (active)
        {
            const bool light = currentThemeMode() == 1;
            g.setColour(APP_COLOR_PRIMARY.withAlpha(light ? 0.30f : 0.20f));
            g.fillEllipse(slot.expanded(1.5f));
            g.setColour(APP_COLOR_PRIMARY.withAlpha(light ? 0.95f : 0.85f));
            g.drawEllipse(slot.expanded(1.5f), light ? 1.5f : 1.2f);
        }
        else if (hover)
        {
            g.setColour(APP_COLOR_RAIL_ACTIVE);
            g.fillEllipse(slot.expanded(1.5f));
        }

        const auto activeInk = currentThemeMode() == 1
                                   ? APP_COLOR_PRIMARY.darker(0.20f)
                                   : APP_COLOR_PRIMARY_GLOW;
        drawGuiIcon(g, iconForTool(tool), slot.reduced(7.0f),
                    active ? activeInk
                           : (hover ? APP_COLOR_TEXT_PRIMARY
                                    : APP_COLOR_RAIL_ICON),
                    1.7f);
    }

    for (int i = 0; i < static_cast<int>(submenuEntries.size()); ++i)
    {
        const auto slot = submenuSlotBounds(i).toFloat().reduced(5.0f);
        const bool hover = i == hoveredSubmenu;
        if (hover)
        {
            g.setColour(APP_COLOR_RAIL_ACTIVE);
            g.fillEllipse(slot.expanded(1.5f));
        }
        drawGuiIcon(g, iconForTool(submenuEntries[static_cast<size_t>(i)]),
                    slot.reduced(7.0f),
                    hover ? APP_COLOR_TEXT_PRIMARY : APP_COLOR_RAIL_ICON,
                    1.7f);
    }

    // Separator and the "more" slot that opens the canvas menu.
    const float sepX = static_cast<float>(kPadX + count * kSlot + 2);
    g.setColour(APP_COLOR_BORDER);
    g.drawVerticalLine(static_cast<int>(sepX), 12.0f, row.getHeight() - 12.0f);
    const auto menuBox = menuBoxBounds().toFloat().reduced(4.0f);
    drawGuiIcon(g, GuiIcon::Menu, menuBox.reduced(5.0f),
                hovered == count ? APP_COLOR_TEXT_PRIMARY : APP_COLOR_RAIL_ICON,
                1.6f);

    if (hoverLabel.isNotEmpty() &&
        ((hovered >= 0 && hovered < count) || hoveredSubmenu >= 0))
    {
        const auto labelFont = AppFont::getFont(12.5f);
        const float width =
            static_cast<float>(juce::GlyphArrangement::getStringWidthInt(
                labelFont, hoverLabel)) + 14.0f;
        const auto tag = juce::Rectangle<float>(
            row.getCentreX() - width * 0.5f, -25.0f, width, 21.0f);
        g.setColour(juce::Colour(0xF0202429u));
        g.fillRoundedRectangle(tag, 5.0f);
        g.setColour(APP_COLOR_TEXT_PRIMARY);
        g.setFont(labelFont);
        g.drawText(hoverLabel, tag, juce::Justification::centred);
    }
}

void ToolPill::resized()
{
    const int width = kPadX * 2 + visibleSlotCount() * kSlot + 8 + kMenuSlot;
    const int height =
        openSubmenuSlot >= 0 && !submenuEntries.empty()
            ? kPadY + kSlot + static_cast<int>(submenuEntries.size()) * kSlot + kPadY
            : kBaseHeight;
    if (getWidth() != width || getHeight() != height)
        setSize(width, height);
}

void ToolPill::mouseMove(const juce::MouseEvent& e)
{
    setHoverAt(e.getPosition());
}

void ToolPill::setHoverAt(juce::Point<int> position)
{
    const int previousHovered = hovered;
    const int previousSubmenu = hoveredSubmenu;
    const int previousOpen = openSubmenuSlot;
    const Target target = targetAt(position);

    switch (target.kind)
    {
    case TargetKind::Row:
        hovered = target.index;
        hoveredSubmenu = -1;
        hoverLabel = TR(toolLabelKey(displayedToolForSlot(target.index)));
        openSubmenuForSlot(target.index);
        break;
    case TargetKind::Submenu:
        hovered = -1;
        hoveredSubmenu = target.index;
        if (target.index >= 0 &&
            target.index < static_cast<int>(submenuEntries.size()))
            hoverLabel =
                TR(toolLabelKey(submenuEntries[static_cast<size_t>(target.index)]));
        break;
    case TargetKind::Menu:
        hovered = visibleSlotCount();
        hoveredSubmenu = -1;
        hoverLabel.clear();
        closeSubmenu();
        break;
    case TargetKind::None:
        hovered = -1;
        hoveredSubmenu = -1;
        hoverLabel.clear();
        if (!getLocalBounds().contains(position))
            closeSubmenu();
        break;
    }

    if (previousHovered != hovered || previousSubmenu != hoveredSubmenu ||
        previousOpen != openSubmenuSlot)
        repaint();
}

void ToolPill::mouseExit(const juce::MouseEvent&)
{
    if (hovered != -1 || hoveredSubmenu != -1 || openSubmenuSlot >= 0)
    {
        hovered = -1;
        hoveredSubmenu = -1;
        hoverLabel.clear();
        closeSubmenu();
        repaint();
    }
}

void ToolPill::mouseDown(const juce::MouseEvent& e)
{
    pressed = targetAt(e.getPosition());
    setHoverAt(e.getPosition());
}

void ToolPill::mouseUp(const juce::MouseEvent& e)
{
    const Target target = targetAt(e.getPosition());
    if (target.kind != TargetKind::None && target.kind == pressed.kind &&
        target.index == pressed.index)
    {
        if (activate(target))
            hidePill();
        return;
    }

    if (!getLocalBounds().contains(e.getPosition()) &&
        (hovered >= 0 || openSubmenuSlot >= 0))
        hidePill();
}

void ToolPill::updateHoverFromScreen(juce::Point<int> screenPoint)
{
    if (getParentComponent() == nullptr)
        return;
    setHoverAt(getParentComponent()->getLocalPoint(nullptr, screenPoint));
}

void ToolPill::releaseAtScreen(juce::Point<int> screenPoint)
{
    if (!open || getParentComponent() == nullptr)
        return;
    const auto local = getParentComponent()->getLocalPoint(nullptr, screenPoint);
    const Target target = targetAt(local);
    if (target.kind != TargetKind::None)
    {
        if (activate(target))
            hidePill();
        return;
    }
    // Released outside: a plain right click (no drag) keeps the pill open so
    // it can be clicked normally; a drag off the pill cancels it.
    if (!getLocalBounds().contains(local) &&
        (hovered >= 0 || openSubmenuSlot >= 0))
        hidePill();
}

void ToolPill::showAt(juce::Point<int> screenPoint, juce::Rectangle<int> hostBounds)
{
    // hostBounds is in the parent's coordinates; screenPoint is on screen.
    const auto local = getParentComponent() != nullptr
                           ? getParentComponent()->getLocalPoint(nullptr, screenPoint)
                           : screenPoint;
    openSubmenuSlot = -1;
    hovered = -1;
    hoveredSubmenu = -1;
    submenuEntries.clear();
    resized();
    int x = local.x - getWidth() / 2;
    int y = local.y - getHeight() - 10;
    x = juce::jlimit(hostBounds.getX() + 6, hostBounds.getRight() - getWidth() - 6, x);
    y = juce::jlimit(hostBounds.getY() + 6, hostBounds.getBottom() - getHeight() - 6, y);
    setBounds(x, y, getWidth(), getHeight());
    open = true;
    setVisible(true);
    toFront(false);
    repaint();
}

void ToolPill::hidePill()
{
    if (!open)
        return;
    open = false;
    pressed = {};
    hovered = -1;
    hoveredSubmenu = -1;
    hoverLabel.clear();
    openSubmenuSlot = -1;
    submenuEntries.clear();
    setVisible(false);
    if (onClosed)
        onClosed();
}

juce::MouseEvent ToolPill::makeEvent(const juce::Component& c,
                                     juce::Point<float> at)
{
    static auto source = juce::Desktop::getInstance().getMainMouseSource();
    return juce::MouseEvent(
        source, at, juce::ModifierKeys::leftButtonModifier, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, const_cast<juce::Component*>(&c),
        const_cast<juce::Component*>(&c), juce::Time::getCurrentTime(), at,
        juce::Time::getCurrentTime(), 1, false);
}

bool ToolPill::hoverSlotForTest(int visibleIndex)
{
    if (visibleIndex < 0 || visibleIndex >= visibleSlotCount())
        return false;
    setHoverAt(slotBounds(visibleIndex).getCentre());
    return hovered == visibleIndex;
}

bool ToolPill::hoverSubmenuForTest(int index)
{
    if (index < 0 || index >= static_cast<int>(submenuEntries.size()))
        return false;
    setHoverAt(submenuSlotBounds(index).getCentre());
    return hoveredSubmenu == index;
}

bool ToolPill::clickSlotForTest(int visibleIndex)
{
    if (visibleIndex < 0 || visibleIndex >= visibleSlotCount())
        return false;
    const auto at = slotBounds(visibleIndex).getCentre().toFloat();
    mouseDown(makeEvent(*this, at));
    mouseUp(makeEvent(*this, at));
    return true;
}

bool ToolPill::clickSubmenuForTest(int index)
{
    if (index < 0 || index >= static_cast<int>(submenuEntries.size()))
        return false;
    const auto at = submenuSlotBounds(index).getCentre().toFloat();
    mouseDown(makeEvent(*this, at));
    mouseUp(makeEvent(*this, at));
    return true;
}

EditorTool ToolPill::getSubmenuToolAt(int index) const
{
    if (index < 0 || index >= static_cast<int>(submenuEntries.size()))
        return EditorTool::Main;
    return submenuEntries[static_cast<size_t>(index)];
}

EditorTool ToolPill::getDisplayedToolAt(int visibleIndex) const
{
    return displayedToolForSlot(visibleIndex);
}

