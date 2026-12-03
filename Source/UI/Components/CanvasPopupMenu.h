#pragma once

#include "PitchPopupMenu.h"
#include "../GuiTypes.h"
#include "../MelodyneIcons.h"
#include "../../Utils/Core/Localization.h"
#include "BinaryData.h"
#include <array>

namespace canvasPopupMenu
{
class LookAndFeel final : public juce::LookAndFeel_V4
{
public:
    LookAndFeel()
    {
        setColour(juce::PopupMenu::backgroundColourId, juce::Colours::transparentBlack);
    }

    void drawPopupMenuBackground(juce::Graphics&, int, int) override {}
    void drawResizableFrame(juce::Graphics&, int, int,
                            const juce::BorderSize<int>&) override {}
    int getPopupMenuBorderSize() override { return 0; }
    // The custom item paints both cards; the menu window itself stays unframed.
    int getMenuWindowFlags() override { return 0; }
};

inline LookAndFeel& getLookAndFeel()
{
    static LookAndFeel instance;
    return instance;
}

class ActionButton final : public juce::Button
{
public:
    explicit ActionButton(const juce::String& label) : juce::Button(label) {}

    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        if (isEnabled() && (over || down || hasKeyboardFocus(false)))
        {
            g.setColour(juce::Colour(0xFF171717u));
            g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(2, 1), 5);
        }
        g.setColour(APP_COLOR_TEXT_PRIMARY.withMultipliedAlpha(isEnabled() ? 1.0f : 0.35f));
        g.setFont(AppFont::getFont(14));
        g.drawText(getButtonText(), getLocalBounds().withTrimmedLeft(12),
                   juce::Justification::centredLeft, true);
    }
};

class ToolButton final : public juce::Button
{
public:
    explicit ToolButton(GuiIcon iconToUse) : juce::Button({}), icon(iconToUse) {}

    void setActive(bool shouldBeActive)
    {
        if (active == shouldBeActive)
            return;
        active = shouldBeActive;
        repaint();
    }

    void mouseEnter(const juce::MouseEvent&) override
    {
        if (onHover)
            onHover();
    }

    std::function<void()> onHover;

    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        g.setOpacity(isEnabled() ? 1.0f : 0.35f);
        const auto slot = getLocalBounds().toFloat().reduced(2.0f);
        if (active)
        {
            g.setColour(APP_COLOR_PRIMARY.withAlpha(0.20f));
            g.fillEllipse(slot);
            g.setColour(APP_COLOR_PRIMARY);
            g.drawEllipse(slot, 1.2f);
        }
        else if (over || down)
        {
            g.setColour(APP_COLOR_RAIL_ACTIVE);
            g.fillEllipse(slot);
        }

        drawGuiIcon(g, icon, getLocalBounds().toFloat().reduced(9.0f),
                    active ? APP_COLOR_PRIMARY_GLOW
                           : (over || down ? APP_COLOR_TEXT_PRIMARY
                                           : APP_COLOR_RAIL_ICON),
                    1.7f);
    }

private:
    GuiIcon icon;
    bool active = false;
};

class Content final : public juce::PopupMenu::CustomComponent
{
public:
    struct State
    {
        bool hasNote = false;
        bool noteMuted = false;
        bool canRestore = false;
        bool canUndo = false;
        bool canRedo = false;
        bool showAdvancedTools = true;
        int activeTool = -1; // EditorTool value, -1 = no tool highlighted
    };

    Content(std::shared_ptr<int> result, State newState)
        : juce::PopupMenu::CustomComponent(false), choice(std::move(result)),
          state(newState)
    {
        // 0.3.0 (V2): the same six groups the top bar draws. A group with
        // variants shows them in the second row of this same card, so the
        // pointer can move down into them without the card closing.
        const auto& groups = editorToolGroups();
        const int activeGroup = toolGroupIndexOf(
            state.activeTool >= 0 ? static_cast<EditorTool>(state.activeTool)
                                  : EditorTool::Main);
        for (int i = 0; i < 6; ++i)
        {
            const auto& group = groups[static_cast<size_t>(i)];
            toolButtons[static_cast<size_t>(i)] =
                std::make_unique<ToolButton>(iconForTool(group.tool));
            toolButtons[static_cast<size_t>(i)]->onClick = [this, i]
            {
                const auto& entry = editorToolGroups()[static_cast<size_t>(i)];
                *choice = 20 + static_cast<int>(entry.tool);
                triggerMenuItem();
            };
            toolButtons[static_cast<size_t>(i)]->onHover = [this, i]
            { setOpenFlyout(i); };
            toolButtons[static_cast<size_t>(i)]->setActive(i == activeGroup);
            // The gesture has to exist before the entry looks usable.
            toolButtons[static_cast<size_t>(i)]->setEnabled(
                isToolAvailable(group.tool));
            toolButtons[static_cast<size_t>(i)]->setVisible(
                !isAdvancedOnlyTool(group.tool) || state.showAdvancedTools);
            addAndMakeVisible(*toolButtons[static_cast<size_t>(i)]);
        }

        for (int i = 0; i < 3; ++i)
        {
            auto button = std::make_unique<juce::TextButton>();
            button->setColour(juce::TextButton::buttonColourId,
                              APP_COLOR_SURFACE_RAISED);
            button->setColour(juce::TextButton::textColourOffId,
                              APP_COLOR_TEXT_PRIMARY);
            button->onClick = [this, i] { chooseFlyout(i); };
            button->setVisible(false);
            addChildComponent(*button);
            flyoutButtons[static_cast<size_t>(i)] = std::move(button);
        }

        // Top card, Melodyne's order: the three macros first, then the note
        // commands and the history. Leveling stays visible but inactive
        // because its engine is not implemented yet.
        static const char* keys[] = {
            "macro.correct_pitch", "macro.quantize_time", "macro.leveling",
            "menu.mute_note", "menu.unmute_note", "menu.delete_note",
            "canvas.select_all", "command.undo", "command.redo", "menu.restore"};
        for (int i = 0; i < 10; ++i)
        {
            juce::String label = TR(keys[i]);
            if (i == 9)
                label += "   >";
            menuButtons[static_cast<size_t>(i)] =
                std::make_unique<ActionButton>(label);
            menuButtons[static_cast<size_t>(i)]->onClick = [this, i]
            {
                *choice = i + 1;
                triggerMenuItem();
            };
            // Without a note the menu keeps only select-all/undo/redo; the
            // macros and the note commands need something to act on.
            menuButtons[static_cast<size_t>(i)]->setVisible(
                state.hasNote || (i >= 6 && i <= 8));
            addAndMakeVisible(*menuButtons[static_cast<size_t>(i)]);
        }

        menuButtons[0]->setEnabled(state.hasNote && !state.noteMuted);
        menuButtons[1]->setEnabled(state.hasNote && !state.noteMuted);
        menuButtons[2]->setEnabled(false);
        menuButtons[3]->setEnabled(state.hasNote && !state.noteMuted);
        menuButtons[4]->setEnabled(state.hasNote && state.noteMuted);
        menuButtons[5]->setEnabled(state.hasNote);
        menuButtons[6]->setEnabled(true);
        menuButtons[7]->setEnabled(state.canUndo);
        menuButtons[8]->setEnabled(state.canRedo);
        menuButtons[9]->setEnabled(state.hasNote && state.canRestore);

        int widest = 0;
        for (int i = 0; i < 10; ++i)
        {
            if (!menuButtons[static_cast<size_t>(i)]->isVisible())
                continue;
            widest = juce::jmax(
                widest,
                juce::GlyphArrangement::getStringWidthInt(
                    AppFont::getFont(14), menuButtons[static_cast<size_t>(i)]->getButtonText()) +
                    2 * menuPadX);
        }
        menuWidth = juce::jmax(toolRowWidth() + 2 * toolPadX, widest);
        // 0.3.0 (V2): the variants row must fit inside the same card too.
        for (const auto& group : editorToolGroups())
        {
            const int count = group.submenuCount;
            if (count <= 0)
                continue;
            const int flyoutWidth = count * flyoutButtonWidth +
                                    (count - 1) * flyoutButtonGap;
            menuWidth = juce::jmax(menuWidth, flyoutWidth + 2 * toolPadX);
        }
    }

    void getIdealSize(int& width, int& height) override
    {
        width = menuWidth;
        height = menuPanelHeight() + panelGap + toolPanelHeight;
    }

    void paint(juce::Graphics& g) override
    {
        // Top: options card.
        pitchPopupMenu::getLookAndFeel().drawPopupMenuBackground(
            g, getWidth(), menuPanelHeight());

        // Bottom: tool card, same width, with the variants row at its foot.
        const auto toolPanel = juce::Rectangle<float>(
            0.0f, static_cast<float>(menuPanelHeight() + panelGap),
            static_cast<float>(getWidth()), static_cast<float>(toolPanelHeight));
        g.setColour(juce::Colours::black.withAlpha(0.38f));
        g.fillRoundedRectangle(toolPanel.translated(0.0f, 3.0f).reduced(1.0f), 16.0f);
        g.setColour(APP_COLOR_TOOL_PILL);
        g.fillRoundedRectangle(toolPanel.reduced(1.0f), 15.0f);
        g.setColour(APP_COLOR_BORDER_HIGHLIGHT.withAlpha(0.9f));
        g.drawRoundedRectangle(toolPanel.reduced(1.0f), 15.0f, 1.0f);
    }

    void resized() override
    {
        const int width = getWidth();
        int y = menuPadY;
        const auto place = [this, width, &y](int index)
        {
            menuButtons[static_cast<size_t>(index)]->setBounds(
                menuPadX, y, width - 2 * menuPadX, rowHeight);
            y += rowHeight;
        };
        if (state.hasNote)
        {
            for (int i = 0; i < 10; ++i)
                place(i);
        }
        else
        {
            place(6);
            place(7);
            place(8);
        }

        const int toolX = juce::jmax(0, (width - toolRowWidth()) / 2);
        const int toolY = menuPanelHeight() + panelGap +
                          (toolPanelHeight - flyoutHeight - toolButtonSize) / 2;
        int visible = 0;
        for (int i = 0; i < 6; ++i)
        {
            if (!toolButtons[static_cast<size_t>(i)]->isVisible())
                continue;
            toolButtons[static_cast<size_t>(i)]->setBounds(
                toolX + visible * (toolButtonSize + toolGap),
                toolY, toolButtonSize, toolButtonSize);
            ++visible;
        }

        // Variants row: only the open group's buttons, centred.
        const auto& groups = editorToolGroups();
        const int flyoutTop = menuPanelHeight() + panelGap +
                              toolPanelHeight - flyoutHeight;
        int flyoutCount = 0;
        if (openFlyoutGroup >= 0 &&
            openFlyoutGroup < static_cast<int>(groups.size()))
            flyoutCount = groups[static_cast<size_t>(openFlyoutGroup)].submenuCount;
        const int flyoutWidth =
            flyoutCount * flyoutButtonWidth +
            juce::jmax(0, flyoutCount - 1) * flyoutButtonGap;
        int fx = juce::jmax(0, (width - flyoutWidth) / 2);
        for (int i = 0; i < static_cast<int>(flyoutButtons.size()); ++i)
        {
            auto& button = flyoutButtons[static_cast<size_t>(i)];
            const bool shown = i < flyoutCount;
            button->setVisible(shown);
            if (!shown)
                continue;
            button->setBounds(fx, flyoutTop + 3, flyoutButtonWidth,
                              flyoutButtonHeight);
            fx += flyoutButtonWidth + flyoutButtonGap;
        }
    }

private:
    static constexpr int toolButtonSize = 36, toolGap = 2, toolPadX = 8;    static constexpr int flyoutHeight = 30, flyoutButtonHeight = 24;
    static constexpr int flyoutButtonWidth = 128, flyoutButtonGap = 4;
    static constexpr int toolPanelHeight = 46 + flyoutHeight, panelGap = 4;
    static constexpr int rowHeight = 26, menuPadX = 6, menuPadY = 4;

    int visibleGroupCount() const
    {
        int count = 0;
        for (const auto& group : editorToolGroups())
            if (!isAdvancedOnlyTool(group.tool) || state.showAdvancedTools)
                ++count;
        return count;
    }
    int toolRowWidth() const
    {
        const int count = visibleGroupCount();
        return count * toolButtonSize + juce::jmax(0, count - 1) * toolGap;
    }
    int menuRowCount() const { return state.hasNote ? 10 : 3; }
    int menuPanelHeight() const
    {
        return menuPadY * 2 + menuRowCount() * rowHeight;
    }

    void setOpenFlyout(int groupIndex)
    {
        const auto& groups = editorToolGroups();
        if (groupIndex < 0 || groupIndex >= static_cast<int>(groups.size()))
            return;
        openFlyoutGroup = groupIndex;
        const auto& group = groups[static_cast<size_t>(groupIndex)];
        for (int i = 0; i < static_cast<int>(flyoutButtons.size()); ++i)
        {
            const bool shown = i < group.submenuCount;
            flyoutButtons[static_cast<size_t>(i)]->setVisible(shown);
            if (!shown)
                continue;
            const auto subTool = group.submenu[static_cast<size_t>(i)];
            flyoutButtons[static_cast<size_t>(i)]->setButtonText(
                TR(toolLabelKey(subTool)));
            flyoutButtons[static_cast<size_t>(i)]->setEnabled(
                isToolAvailable(subTool));
        }
        resized();
    }

    void chooseFlyout(int index)
    {
        const auto& groups = editorToolGroups();
        if (openFlyoutGroup < 0 ||
            openFlyoutGroup >= static_cast<int>(groups.size()))
            return;
        const auto& group = groups[static_cast<size_t>(openFlyoutGroup)];
        if (index < 0 || index >= group.submenuCount)
            return;
        *choice = 20 + static_cast<int>(group.submenu[static_cast<size_t>(index)]);
        triggerMenuItem();
    }

    // Test hooks: geometry and flyout are exercised without a window.
public:
    int getOpenFlyoutGroup() const { return openFlyoutGroup; }
    int getVisibleGroupCountForTest() const { return visibleGroupCount(); }
    juce::String getFlyoutLabel(int index) const
    {
        if (index < 0 || index >= static_cast<int>(flyoutButtons.size()))
            return {};
        return flyoutButtons[static_cast<size_t>(index)]->isVisible()
                   ? flyoutButtons[static_cast<size_t>(index)]->getButtonText()
                   : juce::String();
    }
    bool isFlyoutLabelEnabled(int index) const
    {
        if (index < 0 || index >= static_cast<int>(flyoutButtons.size()))
            return false;
        return flyoutButtons[static_cast<size_t>(index)]->isEnabled();
    }
    void hoverGroupForTest(int groupIndex) { setOpenFlyout(groupIndex); }
    juce::Rectangle<int> getFlyoutButtonBounds(int index) const
    {
        if (index < 0 || index >= static_cast<int>(flyoutButtons.size()))
            return {};
        return flyoutButtons[static_cast<size_t>(index)]->getBounds();
    }

    State state;
    int menuWidth = 0;
    int openFlyoutGroup = -1;
    std::shared_ptr<int> choice;
    std::array<std::unique_ptr<ToolButton>, 6> toolButtons;
    std::array<std::unique_ptr<juce::TextButton>, 3> flyoutButtons;
    std::array<std::unique_ptr<ActionButton>, 10> menuButtons;
};
}
