#pragma once

#include "../../JuceHeader.h"
#include "RoundedCard.h"
#include "../SideRail.h"

/**
 * Main workspace component that manages the layout of:
 * - Piano roll (main content area with rounded card)
 * - SideRail drawers on the far left (inspector, engine, layers)
 */
class WorkspaceComponent : public juce::Component
{
public:
    WorkspaceComponent();
    ~WorkspaceComponent() override = default;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void refreshTheme();

    void setMainContent(juce::Component* content);
    // Melodyne/SynthV rail: plugins and drawers on the far left.
    void addRailPanel(const juce::String& id, const juce::String& title,
                      GuiIcon icon, juce::Component* content,
                      int width = SideRail::defaultDrawerWidth);
    void showRailPanel(const juce::String& id, bool show);
    void setEditorMode(EditorUiMode mode);
    SideRail& getSideRail() { return sideRail; }

    RoundedCard& getMainCard() { return mainCard; }
    int getMainViewRight() const { return mainCard.getRight(); }
    int getMainViewX() const { return mainCard.getX(); }

    std::function<void(const juce::String&, bool)> onRailPanelVisibilityChanged;

private:
    RoundedCard mainCard;
    SideRail sideRail;

    juce::Component* mainContent = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WorkspaceComponent)
};
