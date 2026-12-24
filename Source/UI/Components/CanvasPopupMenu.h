#pragma once

#include "PitchPopupMenu.h"
#include "ToolIconStrip.h"
#include "../GuiTypes.h"
#include "../MelodyneIcons.h"
#include "../../Utils/Core/Localization.h"
#include "BinaryData.h"
#include <array>
#include <vector>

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

    void mouseEnter(const juce::MouseEvent& e) override
    {
        juce::Button::mouseEnter(e);
        if (onHover)
            onHover();
    }

    void mouseExit(const juce::MouseEvent& e) override
    {
        juce::Button::mouseExit(e);
        if (onHoverExit)
            onHoverExit();
    }

    std::function<void()> onHover;
    std::function<void()> onHoverExit;

    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        if (isEnabled() && (over || down || hasKeyboardFocus(false)))
        {
            g.setColour(APP_COLOR_MENU_HIGHLIGHT);
            g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(2, 1),
                                   APP_BUTTON_CORNER_RADIUS);
        }
        g.setColour(APP_COLOR_TEXT_PRIMARY.withMultipliedAlpha(isEnabled() ? 1.0f : 0.35f));
        g.setFont(AppFont::getFont(14));
        g.drawText(getButtonText(), getLocalBounds().withTrimmedLeft(12),
                   juce::Justification::centredLeft, true);
    }
};

class Content final : public juce::PopupMenu::CustomComponent
{
public:
    struct State
    {
        bool hasNote = false;
        bool noteMuted = false;
        bool canRestore = false;
        bool canRestorePitch = false;
        bool canRestoreFormant = false;
        bool canRestoreAmplitude = false;
        bool canRestoreTiming = false;
        bool canUndo = false;
        bool canRedo = false;
        bool showAdvancedTools = true;
        int activeTool = -1; // EditorTool value, -1 = no tool highlighted
    };

    static constexpr int kMainActionCount = 7;
    static constexpr int kResetActionBase = 100;
    static constexpr int kResetActionCount = 5;
    static constexpr int resetCardWidth = 190;

    Content(std::shared_ptr<int> result, State newState)
        : juce::PopupMenu::CustomComponent(false), choice(std::move(result)),
          state(newState)
    {
        // 0.3.2 (V2): the same six groups the top bar draws, using the shared
        // icon strip. The hovered group's entries (primary tool first, then
        // its variants) occupy the second row of this same card, so the
        // pointer can move down into them without the card closing.
        const auto& groups = editorToolGroups();
        const int activeGroup = toolGroupIndexOf(
            state.activeTool >= 0 ? static_cast<EditorTool>(state.activeTool)
                                  : EditorTool::Main);
        const EditorTool activeTool =
            state.activeTool >= 0 ? static_cast<EditorTool>(state.activeTool)
                                  : EditorTool::Main;

        std::vector<EditorTool> groupTools;
        groupTools.reserve(groups.size());
        for (int i = 0; i < static_cast<int>(groups.size()); ++i)
        {
            // Melodyne: the group icon shows the active sub-tool of that group.
            const auto& group = groups[static_cast<size_t>(i)];
            groupTools.push_back(toolGroupIndexOf(activeTool) == i
                                     ? activeTool
                                     : group.tool);
        }
        toolGroupStrip.setSlotSize(toolButtonSize, toolGap);
        toolGroupStrip.setTools(groupTools);
        toolGroupStrip.setAdvancedVisible(state.showAdvancedTools);
        toolGroupStrip.setActiveTool(activeTool);
        toolGroupStrip.onToolSelected = [this](EditorTool tool)
        {
            *choice = kEditorToolChoiceBase + static_cast<int>(tool);
            triggerMenuItem();
        };
        toolGroupStrip.onToolHovered = [this](EditorTool tool)
        { setOpenFlyout(toolGroupIndexOf(tool)); };
        addAndMakeVisible(toolGroupStrip);

        toolVariantStrip.setVertical(true);
        toolVariantStrip.setSlotSize(variantButtonSize, variantButtonGap);
        toolVariantStrip.setActiveTool(activeTool);
        toolVariantStrip.onToolSelected = [this](EditorTool tool)
        {
            *choice = kEditorToolChoiceBase + static_cast<int>(tool);
            triggerMenuItem();
        };
        addAndMakeVisible(toolVariantStrip);

        // 0.6.4: the three macros (correct pitch, quantize time, leveling) are
        // gone from the context menu. The remaining actions keep their order;
        // Restablecer is hover-only and opens the second card to the right.
        static const char* keys[kMainActionCount] = {
            "menu.mute_note", "menu.unmute_note", "menu.delete_note",
            "canvas.select_all", "command.undo", "command.redo", "menu.restore"};
        for (int i = 0; i < kMainActionCount; ++i)
        {
            juce::String label = TR(keys[i]);
            if (i == 6)
                label += "   >";
            menuButtons[static_cast<size_t>(i)] =
                std::make_unique<ActionButton>(label);
            menuButtons[static_cast<size_t>(i)]->onClick = [this, i]
            {
                if (i == 6)
                {
                    openReset();
                    return;
                }
                *choice = i + 1;
                triggerMenuItem();
            };
            // Without a note the menu keeps only select-all/undo/redo.
            menuButtons[static_cast<size_t>(i)]->setVisible(
                state.hasNote || (i >= 3 && i <= 5));
            addAndMakeVisible(*menuButtons[static_cast<size_t>(i)]);
        }

        menuButtons[0]->setEnabled(state.hasNote && state.noteMuted);
        menuButtons[1]->setEnabled(state.hasNote && !state.noteMuted);
        menuButtons[2]->setEnabled(state.hasNote);
        menuButtons[3]->setEnabled(true);
        menuButtons[4]->setEnabled(state.canUndo);
        menuButtons[5]->setEnabled(state.canRedo);
        menuButtons[6]->setEnabled(state.hasNote && state.canRestore);
        menuButtons[6]->onHover = [this] { openReset(); };
        menuButtons[6]->onHoverExit = [this] { scheduleResetClose(); };

        static const char* resetKeys[kResetActionCount] = {
            "restore.pitch", "restore.formant", "restore.amplitude",
            "restore.timing", "restore.all"};
        for (int i = 0; i < kResetActionCount; ++i)
        {
            resetButtons[static_cast<size_t>(i)] =
                std::make_unique<ActionButton>(TR(resetKeys[i]));
            resetButtons[static_cast<size_t>(i)]->onClick = [this, i]
            {
                *choice = kResetActionBase + i;
                triggerMenuItem();
            };
            resetButtons[static_cast<size_t>(i)]->onHover = [this] { openReset(); };
            resetButtons[static_cast<size_t>(i)]->onHoverExit = [this]
            { scheduleResetClose(); };
            addChildComponent(*resetButtons[static_cast<size_t>(i)]);
        }
        resetButtons[0]->setEnabled(state.canRestorePitch);
        resetButtons[1]->setEnabled(state.canRestoreFormant);
        resetButtons[2]->setEnabled(state.canRestoreAmplitude);
        resetButtons[3]->setEnabled(state.canRestoreTiming);
        resetButtons[4]->setEnabled(state.canRestore);

        int widest = 0;
        for (int i = 0; i < kMainActionCount; ++i)
        {
            if (!menuButtons[static_cast<size_t>(i)]->isVisible())
                continue;
            widest = juce::jmax(
                widest,
                juce::GlyphArrangement::getStringWidthInt(
                    AppFont::getFont(14), menuButtons[static_cast<size_t>(i)]->getButtonText()) +
                    2 * menuPadX);
        }
        // The tool block is compact and centered; keep a margin even when the
        // action list is narrow (no-note card), so it never looks full-width.
        mainCardWidth =
            juce::jmax(toolRowWidth() + 2 * toolPadX + 32, widest);
        // The reset card has a reserved transparent slot to the right; the
        // popup window never changes size when the hover menu opens.
        menuWidth = mainCardWidth + panelGap + resetCardWidth;
        // 0.3.2 (V2): the variants row must fit inside the same card too.
        int widestVariantRow = 0;
        for (const auto& group : editorToolGroups())
        {
            const int count = group.submenuCount;
            if (count <= 0)
                continue;
            widestVariantRow = juce::jmax(
                widestVariantRow,
                count * variantButtonSize +
                    juce::jmax(0, count - 1) * variantButtonGap);
        }
        menuWidth = juce::jmax(menuWidth, widestVariantRow + 2 * toolPadX);
        resetTop = menuPadY + 6 * rowHeight;

        // Now that the action rows exist, open the active group's entry row.
        setOpenFlyout(activeGroup);
    }

    void getIdealSize(int& width, int& height) override
    {
        width = menuWidth;
        height = menuPanelHeight() + panelGap + toolPanelHeight;
    }

    void paint(juce::Graphics& g) override
    {
        // Top: options card is only as wide as the main action list.
        pitchPopupMenu::getLookAndFeel().drawPopupMenuBackground(
            g, mainCardWidth, menuPanelHeight());

        // Bottom: compact tool block around the six icons, like the top bar.
        // It is NOT as wide as the action card; the column hangs from it.
        const int blockWidth = toolRowWidth() + 2 * toolPadX;
        const int blockX = (mainCardWidth - blockWidth) / 2;
        const auto toolBlock = juce::Rectangle<float>(
            static_cast<float>(blockX),
            static_cast<float>(menuPanelHeight() + panelGap),
            static_cast<float>(blockWidth),
            static_cast<float>(toolButtonSize + 2 * panelPadY));
        g.setColour(juce::Colours::black.withAlpha(0.38f));
        g.fillRoundedRectangle(toolBlock.translated(0.0f, 3.0f).reduced(1.0f), 14.0f);
        g.setColour(APP_COLOR_TOOL_PILL);
        g.fillRoundedRectangle(toolBlock.reduced(1.0f), 13.0f);
        g.setColour(APP_COLOR_BORDER_HIGHLIGHT.withAlpha(0.9f));
        g.drawRoundedRectangle(toolBlock.reduced(1.0f), 13.0f, 1.0f);

        // Melodyne-style column: a second block hanging under the hovered
        // group icon, inside the same tool card.
        if (openFlyoutGroup >= 0 && toolVariantStrip.getToolCount() > 0)
        {
            const auto column =
                toolVariantStrip.getBounds().toFloat().expanded(4.0f, 3.0f);
            g.setColour(APP_COLOR_SURFACE_RAISED);
            g.fillRoundedRectangle(column, 9.0f);
            g.setColour(APP_COLOR_BORDER);
            g.drawRoundedRectangle(column.reduced(0.5f), 9.0f, 1.0f);
        }

        // Restablecer hover card: to the RIGHT of the main card, never replacing
        // it. The reserved slot is transparent until the pointer enters the row.
        if (resetOpen)
        {
            const auto card = getResetCardBounds().toFloat();
            g.setColour(APP_COLOR_SURFACE_RAISED);
            g.fillRoundedRectangle(card, 8.0f);
            g.setColour(APP_COLOR_BORDER);
            g.drawRoundedRectangle(card.reduced(0.5f), 8.0f, 1.0f);
            // Separator before "Todas las ediciones".
            const float sepY = static_cast<float>(resetSeparatorY);
            g.setColour(APP_COLOR_BORDER_SUBTLE);
            g.drawHorizontalLine(static_cast<int>(sepY), card.getX() + 8.0f,
                                 card.getRight() - 8.0f);
        }
    }

    void resized() override
    {
        int y = menuPadY;
        const auto place = [this, &y](int index)
        {
            menuButtons[static_cast<size_t>(index)]->setBounds(
                menuPadX, y, mainCardWidth - 2 * menuPadX, rowHeight);
            y += rowHeight;
        };
        if (state.hasNote)
        {
            for (int i = 0; i < kMainActionCount; ++i)
                place(i);
        }
        else
        {
            place(3);
            place(4);
            place(5);
        }

        // Groups on top; the open group's entries hang as a vertical column
        // under its icon (Melodyne), inside the same card.
        const int blockWidth = toolRowWidth() + 2 * toolPadX;
        const int blockX = (mainCardWidth - blockWidth) / 2;
        const int groupTop = menuPanelHeight() + panelGap + panelPadY;
        toolGroupStrip.setBounds(blockX, groupTop, blockWidth, toolButtonSize);

        int columnX = 0;
        if (openFlyoutGroup >= 0)
        {
            const auto icon =
                toolGroupStrip.getButtonBounds(openFlyoutGroup);
            columnX = toolGroupStrip.getX() + icon.getX() +
                      (toolButtonSize - variantButtonSize) / 2;
        }
        const int columnY = groupTop + toolButtonSize + 2;
        const int columnH = toolVariantStrip.getPreferredHeight();
        toolVariantStrip.setBounds(columnX, columnY, variantButtonSize,
                                   columnH);

        // Reset card children stay laid out in their hidden slot.
        int ry = resetTop + menuPadY;
        for (int i = 0; i < kResetActionCount; ++i)
        {
            if (i == 4)
                ry += 7; // separator gap
            resetButtons[static_cast<size_t>(i)]->setBounds(
                mainCardWidth + panelGap + menuPadX, ry,
                resetCardWidth - 2 * menuPadX, rowHeight);
            ry += rowHeight;
        }
        resetSeparatorY = resetTop + menuPadY + 4 * rowHeight + 3;
    }

private:
    static constexpr int toolButtonSize = 36, toolGap = 2, toolPadX = 8;
    static constexpr int variantButtonSize = 30, variantButtonGap = 2;
    static constexpr int maxVariantEntries = 3;
    static constexpr int toolPanelHeight =
        6 + toolButtonSize + 2 +
        maxVariantEntries * variantButtonSize +
        (maxVariantEntries - 1) * variantButtonGap + 6;
    static constexpr int panelGap = 4;
    static constexpr int panelPadY = 6;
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
    int menuRowCount() const { return state.hasNote ? kMainActionCount : 3; }
    int menuPanelHeight() const
    {
        return menuPadY * 2 + menuRowCount() * rowHeight;
    }

    juce::Rectangle<int> getResetCardBounds() const
    {
        if (!state.hasNote)
            return {};
        return juce::Rectangle<int>(mainCardWidth + panelGap, resetTop,
                                    resetCardWidth,
                                    menuPadY * 2 + 5 * rowHeight + 7);
    }

    void openReset()
    {
        if (!state.hasNote || !state.canRestore)
            return;
        ++resetGeneration;
        if (resetOpen)
            return;
        resetOpen = true;
        for (auto& button : resetButtons)
            if (button != nullptr)
                button->setVisible(true);
        repaint();
    }

    void scheduleResetClose()
    {
        if (!resetOpen)
            return;
        const int token = ++resetGeneration;
        juce::Component::SafePointer<Content> safe(this);
        juce::Timer::callAfterDelay(
            180,
            [safe, token]()
            {
                if (safe == nullptr || !safe->resetOpen ||
                    token != safe->resetGeneration)
                    return;
                bool over = safe->menuButtons[6] != nullptr &&
                            safe->menuButtons[6]->isMouseOver(true);
                for (auto& button : safe->resetButtons)
                    over = over || (button != nullptr && button->isMouseOver(true));
                if (!over)
                {
                    safe->resetOpen = false;
                    for (auto& button : safe->resetButtons)
                        if (button != nullptr)
                            button->setVisible(false);
                    safe->repaint();
                }
            });
    }

    void setOpenFlyout(int groupIndex)
    {
        const auto& groups = editorToolGroups();
        if (groupIndex < 0 || groupIndex >= static_cast<int>(groups.size()))
            return;
        openFlyoutGroup = groupIndex;
        const auto& group = groups[static_cast<size_t>(groupIndex)];
        // The icon shows the active sub-tool of this group, or its default.
        // That one is never repeated in the column, active group or not.
        const EditorTool displayed = toolGroupStrip.getToolAt(groupIndex);
        std::vector<EditorTool> entries;
        entries.reserve(static_cast<size_t>(group.submenuCount));
        for (int i = 0; i < group.submenuCount; ++i)
        {
            const auto entry = group.submenu[static_cast<size_t>(i)];
            if (entry == displayed)
                continue;
            entries.push_back(entry);
        }
        toolVariantStrip.setTools(entries);
        toolVariantStrip.setAdvancedVisible(state.showAdvancedTools);
        toolVariantStrip.setActiveTool(state.activeTool >= 0
                                           ? static_cast<EditorTool>(state.activeTool)
                                           : EditorTool::Main);
        resized();
    }

    // Test hooks: geometry, hover and a real click are exercised without a
    // window.
public:
    int getOpenFlyoutGroup() const { return openFlyoutGroup; }
    int getVisibleGroupCountForTest() const { return visibleGroupCount(); }
    int getFlyoutCountForTest() const { return toolVariantStrip.getToolCount(); }
    juce::String getFlyoutLabel(int index) const
    {
        if (index < 0 || index >= toolVariantStrip.getToolCount())
            return {};
        return TR(toolLabelKey(toolVariantStrip.getToolAt(index)));
    }
    bool isFlyoutLabelEnabled(int index) const
    {
        return toolVariantStrip.isButtonEnabledAt(index);
    }
    EditorTool getFlyoutToolAt(int index) const
    {
        return toolVariantStrip.getToolAt(index);
    }
    void hoverGroupForTest(int groupIndex) { setOpenFlyout(groupIndex); }
    juce::Rectangle<int> getFlyoutButtonBounds(int index) const
    {
        return getLocalArea(&toolVariantStrip,
                            toolVariantStrip.getButtonBounds(index));
    }
    juce::Rectangle<int> getGroupButtonBounds(int index) const
    {
        return getLocalArea(&toolGroupStrip,
                            toolGroupStrip.getButtonBounds(index));
    }
    EditorTool getGroupToolAt(int index) const
    {
        return toolGroupStrip.getToolAt(index);
    }
    bool clickGroupAt(int index) { return toolGroupStrip.simulateClickAt(index); }
    bool clickFlyoutAt(int index)
    {
        return toolVariantStrip.simulateClickAt(index);
    }
    bool hoverGroupIconAt(int index)
    {
        return toolGroupStrip.simulateHoverAt(index);
    }

    // Reset hover card test hooks (0.6.4): no mouse/window needed to verify
    // the second card beside the main one and that it opens on hover.
    void openResetForTest() { openReset(); }
    bool isResetOpen() const { return resetOpen; }
    int getMainActionCount() const { return kMainActionCount; }
    juce::String getMainActionLabel(int index) const
    {
        return index >= 0 && index < kMainActionCount &&
                       menuButtons[static_cast<size_t>(index)] != nullptr
                   ? menuButtons[static_cast<size_t>(index)]->getButtonText()
                   : juce::String();
    }
    juce::String getResetLabel(int index) const
    {
        return index >= 0 && index < kResetActionCount &&
                       resetButtons[static_cast<size_t>(index)] != nullptr
                   ? resetButtons[static_cast<size_t>(index)]->getButtonText()
                   : juce::String();
    }
    bool isResetLabelEnabled(int index) const
    {
        return index >= 0 && index < kResetActionCount &&
               resetButtons[static_cast<size_t>(index)] != nullptr &&
               resetButtons[static_cast<size_t>(index)]->isEnabled();
    }
    bool isResetButtonVisibleForTest(int index) const
    {
        return index >= 0 && index < kResetActionCount &&
               resetButtons[static_cast<size_t>(index)] != nullptr &&
               resetButtons[static_cast<size_t>(index)]->isVisible();
    }
    juce::Rectangle<int> getResetButtonBoundsForTest(int index) const
    {
        return index >= 0 && index < kResetActionCount &&
                       resetButtons[static_cast<size_t>(index)] != nullptr
                   ? resetButtons[static_cast<size_t>(index)]->getBounds()
                   : juce::Rectangle<int>();
    }
    juce::Rectangle<int> getMainCardBoundsForTest() const
    {
        return juce::Rectangle<int>(0, 0, mainCardWidth, menuPanelHeight());
    }
    juce::Rectangle<int> getResetCardBoundsForTest() const
    {
        return resetOpen ? getResetCardBounds() : juce::Rectangle<int>();
    }
    void hoverRestoreForTest()
    {
        if (menuButtons[6] != nullptr && menuButtons[6]->onHover)
            menuButtons[6]->onHover();
    }

    State state;
    int menuWidth = 0;
    int mainCardWidth = 0;
    int resetTop = 0;
    int resetSeparatorY = 0;
    bool resetOpen = false;
    int resetGeneration = 0;
    int openFlyoutGroup = -1;
    std::shared_ptr<int> choice;
    toolIconStrip::Strip toolGroupStrip;
    toolIconStrip::Strip toolVariantStrip;
    std::array<std::unique_ptr<ActionButton>, kMainActionCount> menuButtons;
    std::array<std::unique_ptr<ActionButton>, kResetActionCount> resetButtons;
};
}
