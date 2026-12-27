#include "WorkspaceComponent.h"

WorkspaceComponent::WorkspaceComponent()
{
    setOpaque(true);

    mainCard.setPadding(0);
    mainCard.setCornerRadius(0.0f);
    mainCard.setBorderColour(APP_COLOR_BORDER_SUBTLE.withAlpha(0.35f));
    addAndMakeVisible(sideRail);
    addAndMakeVisible(mainCard);

    sideRail.onWidthChanged = [this] { resized(); };
    sideRail.onPanelVisibilityChanged = [this](const juce::String& id, bool visible)
    {
        if (onRailPanelVisibilityChanged)
            onRailPanelVisibilityChanged(id, visible);
        resized();
    };
}

void WorkspaceComponent::paint(juce::Graphics& g)
{
    // Clean flat background
    g.fillAll(APP_COLOR_BACKGROUND);
}

void WorkspaceComponent::resized()
{
    auto bounds = getLocalBounds();

    // Melodyne/SynthV rail on the far left. Its width grows while a drawer
    // is open, pushing the canvas toward the centre.
    sideRail.setBounds(bounds.removeFromLeft(sideRail.getPreferredWidth()));

    // Main content card
    mainCard.setBounds(bounds);
}

void WorkspaceComponent::setMainContent(juce::Component* content)
{
    mainContent = content;
    mainCard.setContentComponent(content);
}

void WorkspaceComponent::addRailPanel(const juce::String& id,
                                      const juce::String& title, GuiIcon icon,
                                      juce::Component* content, int width)
{
    sideRail.addPanel(id, title, icon, content, width);
    resized();
}

void WorkspaceComponent::showRailPanel(const juce::String& id, bool show)
{
    sideRail.showPanel(id, show);
    resized();
}

void WorkspaceComponent::setEditorMode(EditorUiMode mode)
{
    sideRail.setEditorMode(mode);
    resized();
}
