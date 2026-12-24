#pragma once

// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.3.2 (V2) - one icon row shared by the top bar and the floating card.
//
// The row draws exactly the tools it is given, in order, with a tooltip per
// icon. Both bars build their rows from editorToolGroups(), so the primary
// tool of a group always comes first and the variants after it. No text popup
// is involved: hover and click are resolved on the icons themselves, which is
// what lets the pointer travel from the group row to the variant row.

#include "../GuiTypes.h"
#include "../MelodyneIcons.h"
#include "../../Utils/Core/Localization.h"
#include "../../Utils/UI/Theme.h"

#include <vector>

namespace toolIconStrip
{
inline juce::MouseEvent makeMouseEvent(const juce::Component &component,
                                       juce::Point<float> at, bool dragged)
{
    static auto source = juce::Desktop::getInstance().getMainMouseSource();
    return juce::MouseEvent(
        source, at, juce::ModifierKeys::leftButtonModifier, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, const_cast<juce::Component *>(&component),
        const_cast<juce::Component *>(&component), juce::Time::getCurrentTime(),
        at, juce::Time::getCurrentTime(), 1, dragged);
}

class IconButton final : public juce::Button
{
public:
    explicit IconButton(EditorTool toolToUse)
        : juce::Button({}), tool(toolToUse), icon(iconForTool(toolToUse))
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        refreshTooltip();
    }

    void setActiveState(bool shouldBeActive)
    {
        if (active == shouldBeActive)
            return;
        active = shouldBeActive;
        repaint();
    }

    bool isActive() const { return active; }

    void refreshTooltip()
    {
        if (!isEnabled())
            setTooltip(TR(toolLabelKey(tool)) + " - " +
                       TR("macro.not_implemented"));
        else
            setTooltip(TR(toolLabelKey(tool)));
    }

    void mouseEnter(const juce::MouseEvent &) override
    {
        if (onHover)
            onHover();
    }

    std::function<void()> onHover;

    void paintButton(juce::Graphics &g, bool over, bool down) override
    {
        g.setOpacity(isEnabled() ? 1.0f : 0.35f);
        const auto bounds = getLocalBounds().toFloat().reduced(1.0f);
        if (active)
        {
            g.setColour(APP_COLOR_PRIMARY.withAlpha(0.20f));
            g.fillRoundedRectangle(bounds, APP_BUTTON_CORNER_RADIUS);
            g.setColour(APP_COLOR_PRIMARY.withAlpha(0.85f));
            g.drawRoundedRectangle(bounds.reduced(0.5f),
                                   APP_BUTTON_CORNER_RADIUS, 1.0f);
        }
        else if (over || down)
        {
            g.setColour(APP_COLOR_RAIL_ACTIVE.withAlpha(down ? 0.95f : 0.7f));
            g.fillRoundedRectangle(bounds, APP_BUTTON_CORNER_RADIUS);
        }

        const auto iconBox = bounds.withSizeKeepingCentre(
            bounds.getHeight() * 0.58f, bounds.getHeight() * 0.58f);
        const auto activeInk = currentThemeMode() == 1
                                   ? APP_COLOR_PRIMARY.darker(0.20f)
                                   : APP_COLOR_PRIMARY_GLOW;
        drawGuiIcon(g, icon, iconBox,
                    active ? activeInk
                           : (over ? APP_COLOR_TEXT_PRIMARY
                                   : APP_COLOR_RAIL_ICON),
                    1.75f);
    }

    EditorTool getTool() const { return tool; }

    /** Melodyne replaces the group icon with the active sub-tool. */
    void setDisplayedTool(EditorTool newTool)
    {
        if (tool == newTool)
            return;
        tool = newTool;
        icon = iconForTool(newTool);
        refreshTooltip();
        repaint();
    }

    /** Real JUCE click path: mouse down and up inside the icon. */
    void simulateClick()
    {
        const auto centre = getLocalBounds().toFloat().getCentre();
        mouseDown(makeMouseEvent(*this, centre, false));
        mouseUp(makeMouseEvent(*this, centre, false));
    }

private:
    EditorTool tool;
    GuiIcon icon;
    bool active = false;
};

class Strip final : public juce::Component
{
public:
    Strip()
    {
        setInterceptsMouseClicks(true, true);
    }

    void setTools(const std::vector<EditorTool> &newTools)
    {
        // Clicking a variant re-activates its own group; rebuilding the same
        // row would destroy the button whose onClick is still on the stack.
        if (tools == newTools)
        {
            setActiveTool(activeTool);
            return;
        }
        tools = newTools;
        buttons.clear();
        for (auto tool : tools)
        {
            auto button = std::make_unique<IconButton>(tool);
            const int index = static_cast<int>(buttons.size());
            button->onClick = [this, index]
            {
                if (index >= 0 && index < static_cast<int>(tools.size()))
                {
                    if (onToolSelected)
                        onToolSelected(tools[static_cast<size_t>(index)]);
                }
            };
            button->onHover = [this, index]
            {
                if (index >= 0 && index < static_cast<int>(tools.size()))
                {
                    if (onToolHovered)
                        onToolHovered(tools[static_cast<size_t>(index)]);
                }
            };
            button->setEnabled(interactive && isToolAvailable(tool));
            button->setActiveState(tool == activeTool);
            addAndMakeVisible(*button);
            buttons.push_back(std::move(button));
        }
        resized();
    }

    void setActiveTool(EditorTool tool)
    {
        activeTool = tool;
        for (auto &button : buttons)
            if (button != nullptr)
                button->setActiveState(button->getTool() == tool);
        repaint();
    }

    /** Basic hides Formant/Amplitude; Advanced shows the whole catalog. */
    void setAdvancedVisible(bool advanced)
    {
        advancedVisible = advanced;
        for (auto &button : buttons)
            if (button != nullptr)
                button->setVisible(advanced || !isAdvancedOnlyTool(button->getTool()));
        resized();
    }

    void refreshTooltips()
    {
        for (auto &button : buttons)
            if (button != nullptr)
                button->refreshTooltip();
    }

    /** False disables every icon (the toolbar's document-level gate). */
    void setToolsEnabled(bool enabled)
    {
        interactive = enabled;
        for (auto &button : buttons)
            if (button != nullptr)
                button->setEnabled(interactive &&
                                   isToolAvailable(button->getTool()));
    }

    void setSlotSize(int newSlot, int newGap)
    {
        slotSize = juce::jmax(12, newSlot);
        gap = juce::jmax(0, newGap);
        resized();
    }

    void setAlignment(juce::Justification newAlignment)
    {
        alignment = newAlignment;
        resized();
    }

    /** Melodyne's submenu is a column under the icon, not a second row. */
    void setVertical(bool shouldBeVertical)
    {
        vertical = shouldBeVertical;
        resized();
    }

    int getVisibleCount() const
    {
        int visible = 0;
        for (const auto &button : buttons)
            if (button != nullptr && button->isVisible())
                ++visible;
        return visible;
    }

    int getPreferredWidth() const
    {
        const int visible = getVisibleCount();
        if (visible == 0)
            return 0;
        return vertical ? slotSize
                        : visible * slotSize + (visible - 1) * gap;
    }

    int getPreferredHeight() const
    {
        const int visible = getVisibleCount();
        if (visible == 0)
            return 0;
        return vertical ? visible * slotSize + (visible - 1) * gap
                        : slotSize;
    }

    int getToolCount() const { return static_cast<int>(tools.size()); }

    EditorTool getToolAt(int index) const
    {
        if (index < 0 || index >= static_cast<int>(tools.size()))
            return EditorTool::Main;
        return tools[static_cast<size_t>(index)];
    }

    /** Replaces one slot in place (no rebuild, safe from its own onClick). */
    void setToolAt(int index, EditorTool tool)
    {
        if (index < 0 || index >= static_cast<int>(tools.size()) ||
            buttons[static_cast<size_t>(index)] == nullptr)
            return;
        tools[static_cast<size_t>(index)] = tool;
        buttons[static_cast<size_t>(index)]->setDisplayedTool(tool);
    }

    juce::Rectangle<int> getButtonBounds(int index) const
    {
        if (index < 0 || index >= static_cast<int>(buttons.size()) ||
            buttons[static_cast<size_t>(index)] == nullptr)
            return {};
        return buttons[static_cast<size_t>(index)]->getBounds();
    }

    bool isButtonVisibleAt(int index) const
    {
        if (index < 0 || index >= static_cast<int>(buttons.size()) ||
            buttons[static_cast<size_t>(index)] == nullptr)
            return false;
        return buttons[static_cast<size_t>(index)]->isVisible();
    }

    bool isButtonEnabledAt(int index) const
    {
        if (index < 0 || index >= static_cast<int>(buttons.size()) ||
            buttons[static_cast<size_t>(index)] == nullptr)
            return false;
        return buttons[static_cast<size_t>(index)]->isEnabled();
    }

    juce::String getTooltipAt(int index) const
    {
        if (index < 0 || index >= static_cast<int>(buttons.size()) ||
            buttons[static_cast<size_t>(index)] == nullptr)
            return {};
        return buttons[static_cast<size_t>(index)]->getTooltip();
    }

    /** Test hook: a real mouse click on the icon (down + up in its centre). */
    bool simulateClickAt(int index)
    {
        if (index < 0 || index >= static_cast<int>(buttons.size()) ||
            buttons[static_cast<size_t>(index)] == nullptr)
            return false;
        auto *button = buttons[static_cast<size_t>(index)].get();
        if (!button->isVisible() || !button->isEnabled())
            return false;
        button->simulateClick();
        return true;
    }

    /** Test hook: hover an icon, as the pointer entering it would. */
    bool simulateHoverAt(int index)
    {
        if (index < 0 || index >= static_cast<int>(buttons.size()) ||
            buttons[static_cast<size_t>(index)] == nullptr)
            return false;
        auto *button = buttons[static_cast<size_t>(index)].get();
        if (!button->isVisible())
            return false;
        button->mouseEnter(makeMouseEvent(*button,
                                         button->getLocalBounds().toFloat().getCentre(),
                                         false));
        return true;
    }

    void resized() override
    {
        const int visible = getVisibleCount();
        if (visible == 0)
            return;

        if (vertical)
        {
            const int columnHeight = visible * slotSize + (visible - 1) * gap;
            const int x = (getWidth() - slotSize) / 2;
            int y = alignment.testFlags(juce::Justification::verticallyCentred)
                        ? (getHeight() - columnHeight) / 2
                        : 0;
            y = juce::jmax(0, y);
            for (auto &button : buttons)
            {
                if (button == nullptr || !button->isVisible())
                    continue;
                button->setBounds(x, y, slotSize, slotSize);
                y += slotSize + gap;
            }
            return;
        }

        const int rowWidth = visible * slotSize + (visible - 1) * gap;
        int x = alignment.testFlags(juce::Justification::horizontallyCentred)
                    ? (getWidth() - rowWidth) / 2
                    : 0;
        x = juce::jmax(0, x);
        const int y = (getHeight() - slotSize) / 2;
        for (auto &button : buttons)
        {
            if (button == nullptr || !button->isVisible())
                continue;
            button->setBounds(x, y, slotSize, slotSize);
            x += slotSize + gap;
        }
    }

    std::function<void(EditorTool)> onToolSelected;
    std::function<void(EditorTool)> onToolHovered;

private:
    std::vector<EditorTool> tools;
    std::vector<std::unique_ptr<IconButton>> buttons;
    EditorTool activeTool = EditorTool::Main;
    int slotSize = 26;
    int gap = 2;
    bool vertical = false;
    bool advancedVisible = true;
    bool interactive = true;
    juce::Justification alignment = juce::Justification::centred;
};
} // namespace toolIconStrip
