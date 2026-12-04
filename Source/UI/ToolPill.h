#pragma once

#include "../JuceHeader.h"
#include "GuiTypes.h"
#include "MelodyneIcons.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/UI/Theme.h"
#include <functional>
#include <vector>

/**
 * The Melodyne tool pill.
 *
 * Shown on a right click over the canvas. Move while holding to hover a tool,
 * release to make it active; the three dots open the canvas menu. It is also
 * reachable from the top bar (same tools), so the editor does not depend on
 * the gesture.
 *
 * 0.3.2 (V2): it draws the same six groups as the top bar. The group icon
 * shows the active sub-tool of that group; hovering a group drops a vertical
 * column with the OTHER tools of the group (the one on the icon is not
 * repeated), exactly like the top bar and Melodyne.
 */
class ToolPill : public juce::Component
{
public:
    ToolPill();
    ~ToolPill() override = default;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseMove(const juce::MouseEvent& e) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseExit(const juce::MouseEvent& e) override;

    void setCurrentTool(EditorTool tool);
    EditorTool getCurrentTool() const { return currentTool; }
    void setEditorMode(EditorUiMode mode);
    void refreshLocalisedText();

    void showAt(juce::Point<int> screenPoint, juce::Rectangle<int> hostBounds);
    void hidePill();
    bool isOpen() const { return open; }
    // Right-button hold-drag: the canvas owns the mouse during the gesture,
    // so it forwards the pointer here instead of relying on pill hit events.
    void updateHoverFromScreen(juce::Point<int> screenPoint);
    void releaseAtScreen(juce::Point<int> screenPoint);

    std::function<void(EditorTool)> onToolSelected;
    std::function<void()> onMenuRequested;
    std::function<void()> onClosed;

    // Test hooks: geometry, hover and real clicks without a live canvas.
    bool hoverSlotForTest(int visibleIndex);
    bool hoverSubmenuForTest(int index);
    bool clickSlotForTest(int visibleIndex);
    bool clickSubmenuForTest(int index);
    int getSubmenuCount() const { return static_cast<int>(submenuEntries.size()); }
    EditorTool getSubmenuToolAt(int index) const;
    EditorTool getDisplayedToolAt(int visibleIndex) const;
    int getOpenSubmenuSlot() const { return openSubmenuSlot; }
    juce::Rectangle<int> getSubmenuBoundsForTest() const
    {
        return submenuColumnBounds();
    }
    juce::Rectangle<int> getSlotBoundsForTest(int visibleIndex) const
    {
        return slotBounds(visibleIndex);
    }

private:
    struct Slot
    {
        EditorTool tool;
        bool advancedOnly = false;
    };

    enum class TargetKind
    {
        None,
        Row,
        Submenu,
        Menu
    };
    struct Target
    {
        TargetKind kind = TargetKind::None;
        int index = -1;
    };

    int slotAt(juce::Point<int> p) const;
    Target targetAt(juce::Point<int> p) const;
    void setHoverAt(juce::Point<int> p);
    int visibleSlotCount() const;
    int visibleIndexForGroup(int groupIndex) const;
    int groupIndexForVisibleSlot(int visibleIndex) const;
    juce::Rectangle<int> slotBounds(int index) const;
    juce::Rectangle<int> submenuSlotBounds(int index) const;
    juce::Rectangle<int> submenuColumnBounds() const;
    juce::Rectangle<int> menuBoxBounds() const;
    EditorTool displayedToolForSlot(int visibleIndex) const;
    void openSubmenuForSlot(int visibleIndex);
    void closeSubmenu();
    bool activate(Target target);

    static juce::MouseEvent makeEvent(const juce::Component& c,
                                      juce::Point<float> at);

    static constexpr int slotSize = 40;
    static constexpr int menuSlotWidth = 34;
    static constexpr int padX = 8;
    static constexpr int padY = 7;

    std::vector<Slot> slots;
    EditorTool currentTool = EditorTool::Main;
    EditorUiMode editorMode = EditorUiMode::Basic;
    int hovered = -1;
    int hoveredSubmenu = -1;
    Target pressed;
    bool open = false;
    juce::String hoverLabel;

    int openSubmenuSlot = -1;
    std::vector<EditorTool> submenuEntries;

    LocalisationWatcher languageWatcher{[this] {
        refreshLocalisedText();
        repaint();
    }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ToolPill)
};
