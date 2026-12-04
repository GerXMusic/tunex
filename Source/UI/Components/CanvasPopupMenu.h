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
        // The tool block is compact and centered; keep a margin even when the
        // action list is narrow (no-note card), so it never looks full-width.
        menuWidth = juce::jmax(toolRowWidth() + 2 * toolPadX + 32, widest);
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
        // Top: options card.
        pitchPopupMenu::getLookAndFeel().drawPopupMenuBackground(
            g, getWidth(), menuPanelHeight());

        // Bottom: compact tool block around the six icons, like the top bar.
        // It is NOT as wide as the action card; the column hangs from it.
        const int blockWidth = toolRowWidth() + 2 * toolPadX;
        const int blockX = (getWidth() - blockWidth) / 2;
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
            g.setColour(juce::Colour(0xFF15181Cu));
            g.fillRoundedRectangle(column, 9.0f);
            g.setColour(APP_COLOR_BORDER_SUBTLE);
            g.drawRoundedRectangle(column.reduced(0.5f), 9.0f, 1.0f);
        }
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

        // Groups on top; the open group's entries hang as a vertical column
        // under its icon (Melodyne), inside the same card.
        const int blockWidth = toolRowWidth() + 2 * toolPadX;
        const int blockX = (width - blockWidth) / 2;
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
        const EditorTool active =
            state.activeTool >= 0 ? static_cast<EditorTool>(state.activeTool)
                                  : EditorTool::Main;
        const bool activeIsHere = toolGroupIndexOf(active) == groupIndex;
        std::vector<EditorTool> entries;
        entries.reserve(static_cast<size_t>(group.submenuCount));
        for (int i = 0; i < group.submenuCount; ++i)
        {
            const auto entry = group.submenu[static_cast<size_t>(i)];
            // The tool already on the group icon is not repeated in the row.
            if (activeIsHere && entry == active)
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

    State state;
    int menuWidth = 0;
    int openFlyoutGroup = -1;
    std::shared_ptr<int> choice;
    toolIconStrip::Strip toolGroupStrip;
    toolIconStrip::Strip toolVariantStrip;
    std::array<std::unique_ptr<ActionButton>, 10> menuButtons;
};
}
