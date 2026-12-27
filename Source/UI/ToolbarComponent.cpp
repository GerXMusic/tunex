#include "ToolbarComponent.h"
#include "PianoRollComponent.h" // For EditMode enum
#include "EngineColours.h"
#include "StyledComponents.h"
#include "Components/AppFont.h"
#include "MelodyneIcons.h"
#include "../Utils/Core/Localization.h"
#include "BinaryData.h"

namespace
{
void styleFlatTextButton(juce::TextButton& button)
{
    button.setColour(juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
    button.setColour(juce::TextButton::buttonOnColourId, juce::Colours::transparentBlack);
    button.setColour(juce::TextButton::textColourOffId, APP_COLOR_TEXT_PRIMARY);
    button.setColour(juce::TextButton::textColourOnId, APP_COLOR_TEXT_PRIMARY);
}

void styleFlatTextButton(juce::Button& button)
{
    button.setColour(juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
    button.setColour(juce::TextButton::buttonOnColourId, juce::Colours::transparentBlack);
    if (auto* asText = dynamic_cast<juce::TextButton*>(&button))
    {
        asText->setColour(juce::TextButton::textColourOffId,
                          APP_COLOR_TEXT_PRIMARY);
        asText->setColour(juce::TextButton::textColourOnId,
                          APP_COLOR_TEXT_PRIMARY);
    }
}

class ModeButtonLook final : public juce::LookAndFeel_V4
{
public:
    juce::Font getTextButtonFont(juce::TextButton&, int) override
    {
        return AppFont::getFont(15.5f);
    }
};

ModeButtonLook& modeButtonLook()
{
    static ModeButtonLook look;
    return look;
}
} // namespace

ToolbarComponent::SubmenuOverlay::SubmenuOverlay()
{
    // Melodyne's submenu is a column, not a second row: it hangs from the
    // hovered group icon and shares the tool block's graphite background.
    strip.setVertical(true);
    strip.setSlotSize(30, 2);
    strip.setAlignment(juce::Justification::centred);
    addAndMakeVisible(strip);
}

void ToolbarComponent::SubmenuOverlay::paint(juce::Graphics &g)
{
    const auto panel = getLocalBounds().toFloat().reduced(1.0f);
    g.setColour(juce::Colours::black.withAlpha(0.35f));
    g.fillRoundedRectangle(panel.translated(0.0f, 2.0f), 9.0f);
    g.setColour(APP_COLOR_SURFACE_RAISED);
    g.fillRoundedRectangle(panel, 9.0f);
    g.setColour(APP_COLOR_BORDER);
    g.drawRoundedRectangle(panel.reduced(0.5f), 9.0f, 1.0f);
}

void ToolbarComponent::SubmenuOverlay::resized()
{
    strip.setBounds(getLocalBounds().reduced(4));
}

ToolbarComponent::ToolbarComponent()
{
    auto loadImage = [](const void* data, int size)
    { return juce::ImageFileFormat::loadFrom(data, static_cast<size_t>(size)); };

    undoButton.setImage(loadImage(BinaryData::undo_png, BinaryData::undo_pngSize));
    redoButton.setImage(loadImage(BinaryData::redo_png, BinaryData::redo_pngSize));
    logoImage = loadImage(BinaryData::logo_png, BinaryData::logo_pngSize);

    addAndMakeVisible(undoButton);
    addAndMakeVisible(redoButton);
    undoButton.addListener(this);
    redoButton.addListener(this);

    // Melodyne tool strip. 0.3.2 (V2): one shared icon row. Hovering a group
    // with variants drops a vertical column attached under that icon, inside
    // the same tool block (no text popup). The column lists the group's own
    // tool first, then its variants; click selects the exact tool.
    const auto& groups = editorToolGroups();
    std::vector<EditorTool> groupTools;
    groupTools.reserve(groups.size());
    for (const auto& group : groups)
        groupTools.push_back(group.tool);
    toolGroupStrip.setTools(groupTools);
    toolGroupStrip.onToolSelected = [this](EditorTool tool) { activateTool(tool); };
    toolGroupStrip.onToolHovered = [this](EditorTool tool)
    { hoverGroupAt(toolGroupIndexOf(tool)); };
    addAndMakeVisible(toolGroupStrip);

    submenuOverlay = std::make_unique<SubmenuOverlay>();
    submenuOverlay->strip.onToolSelected = [this](EditorTool tool)
    {
        // The selection rebuilds the column (the chosen tool moves to the
        // group icon), which would destroy the button whose onClick is still
        // on the stack. Defer one message turn.
        juce::Component::SafePointer<ToolbarComponent> safeThis(this);
        juce::MessageManager::callAsync([safeThis, tool]
        {
            if (safeThis != nullptr)
                safeThis->activateTool(tool);
        });
    };
    submenuOverlay->setVisible(false);
    openSubmenuGroup = toolGroupIndexOf(activeTool);

    styleFlatTextButton(basicModeButton);
    styleFlatTextButton(advancedModeButton);
    basicModeButton.setLookAndFeel(&modeButtonLook());
    advancedModeButton.setLookAndFeel(&modeButtonLook());
    styleFlatTextButton(scaleButton);
    styleFlatTextButton(gridButton);
    bypassButton.setTooltip(TR("engine.bypass_hint"));
    bypassButton.onClick = [this]
    {
        if (onBypassClicked)
            onBypassClicked();
    };

    basicModeButton.onClick = [this] { setUiMode(EditorUiMode::Basic);
                                       if (onUiModeChanged) onUiModeChanged(EditorUiMode::Basic); };
    advancedModeButton.onClick = [this] { setUiMode(EditorUiMode::Advanced);
                                          if (onUiModeChanged) onUiModeChanged(EditorUiMode::Advanced); };
    scaleButton.onClick = [this] { showScaleMenu(); };
    gridButton.onClick = [this] { showGridMenu(); };

    addAndMakeVisible(basicModeButton);
    addAndMakeVisible(advancedModeButton);
    addAndMakeVisible(scaleButton);
    addAndMakeVisible(gridButton);
    // 0.3.0 (V1): Bypass restaurado en la barra, a la derecha de Rejilla (D-270).
    addAndMakeVisible(bypassButton);

    statusLabel.setFont(AppFont::getFont(12.0f));
    statusLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
    statusLabel.setJustificationType(juce::Justification::centredLeft);
    statusLabel.setInterceptsMouseClicks(false, false);
    statusLabel.setVisible(false);
    addChildComponent(statusLabel);

    // Tooltips and captions come from the string table.
    refreshLocalisedText();

    undoButton.setEnabled(false);
    redoButton.setEnabled(false);

    addChildComponent(progressBar);
    progressBar.setColour(juce::ProgressBar::foregroundColourId,
                          engineColours::defaultProgress());
    progressBar.setColour(juce::ProgressBar::backgroundColourId,
                          juce::Colours::transparentBlack);
    progressBar.setLookAndFeel(&DarkLookAndFeel::getInstance());

    updateModeButtonStates();
    updateToolButtonStates();
    refreshTheme();
}

void ToolbarComponent::refreshTheme()
{
    for (auto* button : {&basicModeButton, &advancedModeButton, &scaleButton,
                         &gridButton})
        styleFlatTextButton(*button);
    styleFlatTextButton(bypassButton);
    undoButton.setColour(Button::buttonColourId, juce::Colours::transparentBlack);
    undoButton.setColour(Button::buttonOnColourId, juce::Colours::transparentBlack);
    redoButton.setColour(Button::buttonColourId, juce::Colours::transparentBlack);
    redoButton.setColour(Button::buttonOnColourId, juce::Colours::transparentBlack);
    statusLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
    progressBar.setColour(juce::ProgressBar::backgroundColourId,
                          juce::Colours::transparentBlack);
    themedLogoMode = -1;
    themedLogoHue = -1;
    updateThemedLogo();
    if (submenuOverlay != nullptr)
        submenuOverlay->repaint();
    repaint();
}

void ToolbarComponent::updateThemedLogo()
{
    if (!logoImage.isValid())
        return;
    const int mode = currentThemeMode();
    const int hue = currentAccentHue();
    if (themedLogo.isValid() && themedLogoMode == mode && themedLogoHue == hue)
        return;
    themedLogoMode = mode;
    themedLogoHue = hue;
    themedLogo = juce::Image(juce::Image::ARGB, logoImage.getWidth(),
                             logoImage.getHeight(), true);
    juce::Image::BitmapData src(logoImage, juce::Image::BitmapData::readOnly);
    juce::Image::BitmapData dst(themedLogo, juce::Image::BitmapData::writeOnly);
    for (int y = 0; y < logoImage.getHeight(); ++y)
    {
        for (int x = 0; x < logoImage.getWidth(); ++x)
        {
            const auto p = src.getPixelColour(x, y);
            if (p.getAlpha() == 0)
                continue;
            // The source logo has white "Tune" letters and an accent-blue X.
            const bool isAccentX =
                p.getBlue() > p.getRed() + 0.12f &&
                p.getBlue() > p.getGreen() + 0.06f;
            const auto ink = isAccentX ? APP_COLOR_PRIMARY
                                       : APP_COLOR_TEXT_PRIMARY;
            dst.setPixelColour(x, y, ink.withAlpha(p.getAlpha()));
        }
    }
}

ToolbarComponent::~ToolbarComponent()
{
    if (submenuOverlay != nullptr)
        if (auto *parent = submenuOverlay->getParentComponent())
            parent->removeChildComponent(submenuOverlay.get());
    basicModeButton.setLookAndFeel(nullptr);
    advancedModeButton.setLookAndFeel(nullptr);
    progressBar.setLookAndFeel(nullptr);
}

void ToolbarComponent::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();

    // Flat neutral top bar with a single hairline under it.
    g.setColour(APP_COLOR_TOOLBAR);
    g.fillRect(bounds);
    g.setColour(APP_COLOR_BORDER_SUBTLE);
    g.fillRect(0.0f, bounds.getBottom() - 1.0f, bounds.getWidth(), 1.0f);

    updateThemedLogo();
    if (themedLogo.isValid())
    {
        const int logoW = (logoImage.getWidth() + 1) / 2;
        const int logoH = (logoImage.getHeight() + 1) / 2;
        g.drawImage(themedLogo, 15, (getHeight() - logoH) / 2, logoW, logoH,
                    0, 0, themedLogo.getWidth(), themedLogo.getHeight());
    }

    // Basic / Advanced: the same rectangular rounded button used everywhere.
    auto drawModeButton = [&](juce::Rectangle<int> bounds, bool active)
    {
        const auto area = bounds.toFloat();
        g.setColour(active ? APP_COLOR_BUTTON_ACTIVE : APP_COLOR_BUTTON);
        g.fillRoundedRectangle(area, APP_BUTTON_CORNER_RADIUS);
        g.setColour(active ? APP_COLOR_PRIMARY.withAlpha(0.80f)
                           : APP_COLOR_BORDER);
        g.drawRoundedRectangle(area.reduced(0.5f), APP_BUTTON_CORNER_RADIUS,
                               active ? 1.5f : 1.0f);
    };
    drawModeButton(basicModeBounds, uiMode == EditorUiMode::Basic);
    drawModeButton(advancedModeBounds, uiMode == EditorUiMode::Advanced);

    // Tool strip background.
    if (!toolContainerBounds.isEmpty())
    {
        g.setColour(APP_COLOR_TOOLBAR_INSET);
        g.fillRoundedRectangle(toolContainerBounds.toFloat(), 9.0f);
        g.setColour(APP_COLOR_BORDER_SUBTLE);
        g.drawRoundedRectangle(toolContainerBounds.toFloat().reduced(0.5f), 9.0f, 1.0f);
    }

    // 2026-11-28: el grupo derecho (escala/tiempo/rejilla/undo/redo) ya no
    // lleva recuadro de fondo; el resto de la barra tampoco lo tiene.

    // Engine chip: removed from the bar. The engine in use is shown in the
    // Motor drawer; the top bar keeps only the scale, tempo and grid.
}

void ToolbarComponent::resized()
{
    auto bounds = getLocalBounds().reduced(10, 0);
    const int centreY = bounds.getCentreY();
    const int contentH = 34;

    // Logo occupies the same spot as before.
    const int logoRight = 15 + (logoImage.isValid() ? (logoImage.getWidth() + 1) / 2 : 0);
    auto left = bounds.withTrimmedLeft(logoRight + 10);

    // Basic / Advanced: two separate buttons with a visible gap, top-left as
    // decided in gui-decision.md.
    const int modeButtonWidth = (getWidth() < 1100) ? 76 : 82;
    constexpr int modeGap = 8;
    basicModeBounds = {left.getX(), centreY - 13, modeButtonWidth, 26};
    advancedModeBounds = {basicModeBounds.getRight() + modeGap, centreY - 13,
                          modeButtonWidth, 26};
    basicModeButton.setBounds(basicModeBounds);
    advancedModeButton.setBounds(advancedModeBounds);
    left.removeFromLeft(advancedModeBounds.getRight() - left.getX() + 12);

    left.removeFromLeft(10);

    // Tools sit in the remaining centre as ONE row of group icons; the
    // submenu grows downward from the hovered icon (see positionSubmenu()).
    const bool compact = getWidth() < 1000;
    const int rightW = getWidth() < 900 ? 250 : (compact ? 300 : 380);

    constexpr int kStripSlot = 30;
    constexpr int kStripGap = 2;
    toolGroupStrip.setSlotSize(kStripSlot, kStripGap);
    toolGroupStrip.setAdvancedVisible(uiMode == EditorUiMode::Advanced);

    const int groupWidth = toolGroupStrip.getPreferredWidth();
    const int toolGroupWidth = groupWidth + 16;
    const int rightLimit = bounds.getRight() - rightW - 8;
    const int maxX = juce::jmax(left.getX(), rightLimit - toolGroupWidth);
    int toolX = juce::jlimit(left.getX(), maxX,
                             bounds.getCentreX() - toolGroupWidth / 2);
    toolContainerBounds = {toolX, centreY - 19, toolGroupWidth, 38};
    toolGroupStrip.setBounds(toolContainerBounds.reduced(8, 2));
    if (submenuOverlay != nullptr)
        submenuOverlay->strip.setAdvancedVisible(uiMode == EditorUiMode::Advanced);
    if (isSubmenuVisible())
        refreshSubmenu();

    // Right group: scale, tempo, grid, undo/redo.
    auto right = bounds.removeFromRight(rightW);
    rightGroupBounds = right;
    const int utilityH = 26;

    int rx = right.getRight() - 8;
    auto placeRight = [&](juce::Component& c, int width) {
        rx -= width;
        c.setBounds(rx, centreY - utilityH / 2, width, utilityH);
        rx -= 6;
    };

    placeRight(redoButton, 26);
    placeRight(undoButton, 26);
    // 2026-11-28: se retiro el boton de vista Clip/Track de la barra; el
    // cambio de vista queda en los comandos/menus del editor.
    // 0.3.0 (V1): Bypass a la derecha de Rejilla, icono cuadrado estilo
    // Melodyne (D-270).
    placeRight(bypassButton, 36);
    placeRight(gridButton, 48);

    placeRight(scaleButton, compact ? 100 : 124);

    // Status message sits in the gap between the mode buttons and the tools.
    const int statusX = advancedModeBounds.getRight() + 12;
    const int statusRight = toolContainerBounds.getX() - 12;
    const int statusWidth = juce::jmax(0, statusRight - statusX);
    statusLabel.setBounds(statusWidth > 24
                              ? juce::Rectangle<int>(statusX, centreY + 11,
                                                     statusWidth, 16)
                              : juce::Rectangle<int>());

    if (showingProgress)
        progressBar.setBounds(toolContainerBounds.getX(),
                              toolContainerBounds.getBottom() - 2,
                              toolContainerBounds.getWidth(), 2);
}

void ToolbarComponent::refreshLocalisedText()
{
#ifdef JUCE_MAC
    undoButton.setTooltip(TR("command.undo") + " (\u2318Z)");
    redoButton.setTooltip(TR("command.redo") + " (\u21e7\u2318Z)");
#else
    undoButton.setTooltip(TR("command.undo") + " (Ctrl+Z)");
    redoButton.setTooltip(TR("command.redo") + " (Ctrl+Y)");
#endif
    toolGroupStrip.refreshTooltips();
    if (submenuOverlay != nullptr)
        submenuOverlay->strip.refreshTooltips();

    basicModeButton.setButtonText(TR("mode.basic"));
    advancedModeButton.setButtonText(TR("mode.advanced"));
    scaleButton.setButtonText(scaleRootLabel + "  " + scaleModeLabel);
    gridButton.setButtonText(gridLabelText);
    scaleButton.setTooltip(TR("editor.scale"));
    gridButton.setTooltip(TR("editor.grid"));
    resized();
}

void ToolbarComponent::updateModeButtonStates()
{
    basicModeButton.setToggleState(uiMode == EditorUiMode::Basic,
                                   juce::dontSendNotification);
    advancedModeButton.setToggleState(uiMode == EditorUiMode::Advanced,
                                      juce::dontSendNotification);
    repaint();
}

void ToolbarComponent::updateToolButtonStates()
{
    // Melodyne replaces the group icon with the active sub-tool, so the bar
    // always shows which gesture is armed. Groups without an active sub-tool
    // keep their default icon.
    const auto& groups = editorToolGroups();
    const int activeGroup = toolGroupIndexOf(activeTool);
    for (int i = 0; i < static_cast<int>(groups.size()); ++i)
    {
        const EditorTool displayed =
            i == activeGroup ? activeTool : groups[static_cast<size_t>(i)].tool;
        toolGroupStrip.setToolAt(i, displayed);
    }
    toolGroupStrip.setActiveTool(activeTool);
    if (submenuOverlay != nullptr)
        submenuOverlay->strip.setActiveTool(activeTool);
}

EditorTool ToolbarComponent::getDisplayedToolForGroup(int groupIndex) const
{
    return toolGroupStrip.getToolAt(groupIndex);
}

juce::Rectangle<int> ToolbarComponent::getToolButtonBounds(int groupIndex) const
{
    // The strip's buttons live in the strip's coordinate space; the submenu
    // anchor and the tests both work in toolbar coordinates.
    return getLocalArea(&toolGroupStrip,
                        toolGroupStrip.getButtonBounds(groupIndex));
}

bool ToolbarComponent::toolGroupHasSubmenu(int groupIndex) const
{
    const auto& groups = editorToolGroups();
    return groupIndex >= 0 && groupIndex < static_cast<int>(groups.size()) &&
           groups[static_cast<size_t>(groupIndex)].submenuCount > 0;
}

juce::StringArray ToolbarComponent::getToolGroupSubmenuLabels(int groupIndex) const
{
    juce::StringArray labels;
    const auto& groups = editorToolGroups();
    if (!toolGroupHasSubmenu(groupIndex))
        return labels;
    const auto& group = groups[static_cast<size_t>(groupIndex)];
    for (int i = 0; i < group.submenuCount; ++i)
        labels.add(TR(toolLabelKey(group.submenu[static_cast<size_t>(i)])));
    return labels;
}

bool ToolbarComponent::isToolButtonEnabled(int groupIndex) const
{
    return toolGroupStrip.isButtonEnabledAt(groupIndex);
}

bool ToolbarComponent::isToolGroupVisible(int groupIndex) const
{
    return toolGroupStrip.isButtonVisibleAt(groupIndex);
}

bool ToolbarComponent::isToolGroupActive(int groupIndex) const
{
    return toolGroupIndexOf(activeTool) == groupIndex;
}

void ToolbarComponent::activateTool(EditorTool tool)
{
    if (!isToolAvailable(tool))
        return;
    setActiveTool(tool);
    if (onToolSelected)
        onToolSelected(tool);
}

bool ToolbarComponent::isSubmenuVisible() const
{
    return submenuOverlay != nullptr && submenuOverlay->isVisible() &&
           submenuOverlay->getParentComponent() != nullptr;
}

void ToolbarComponent::attachSubmenu()
{
    if (submenuOverlay == nullptr)
        return;
    auto *top = getTopLevelComponent();
    if (top == nullptr)
        top = this;
    if (submenuOverlay->getParentComponent() != top)
    {
        if (auto *old = submenuOverlay->getParentComponent())
            old->removeChildComponent(submenuOverlay.get());
        top->addAndMakeVisible(*submenuOverlay);
    }
    submenuOverlay->toFront(false);
}

void ToolbarComponent::positionSubmenu()
{
    if (!isSubmenuVisible() || openSubmenuGroup < 0)
        return;
    const auto icon = getToolButtonBounds(openSubmenuGroup);
    if (icon.isEmpty())
    {
        hideSubmenu();
        return;
    }

    const auto *parent = submenuOverlay->getParentComponent();
    auto *host = parent == this ? static_cast<juce::Component *>(this)
                                : getTopLevelComponent();
    if (host == nullptr)
        return;

    constexpr int kSlot = 30;
    const int count = submenuOverlay->strip.getVisibleCount();
    const int width = kSlot + 8;
    const int height = count * kSlot + juce::jmax(0, count - 1) * 2 + 8;
    int x = icon.getCentreX() - width / 2;
    int y = toolContainerBounds.getBottom() + 1;
    juce::Point<int> point =
        parent == this ? juce::Point<int>(x, y)
                       : host->getLocalPoint(this, juce::Point<int>(x, y));
    point.x = juce::jlimit(0, juce::jmax(0, host->getWidth() - width), point.x);
    // With no top-level (unit tests) the bar is the host and the column is
    // allowed to extend below it, which is where the real overlay lives.
    if (parent != this)
        point.y = juce::jlimit(0, juce::jmax(0, host->getHeight() - height),
                               point.y);
    submenuOverlay->setBounds(point.x, point.y, width, height);
}

void ToolbarComponent::refreshSubmenu()
{
    const auto& groups = editorToolGroups();
    if (submenuOverlay == nullptr)
        return;
    if (openSubmenuGroup < 0 ||
        openSubmenuGroup >= static_cast<int>(groups.size()) ||
        groups[static_cast<size_t>(openSubmenuGroup)].submenuCount <= 0 ||
        !toolGroupStrip.isButtonVisibleAt(openSubmenuGroup))
    {
        hideSubmenu();
        return;
    }

    const auto& group = groups[static_cast<size_t>(openSubmenuGroup)];
    // The icon always shows one tool of this group: the group's active
    // sub-tool when it owns the global tool, otherwise its default. Melodyne
    // never repeats that one in the column, even for groups that are not the
    // active one.
    const EditorTool displayed = toolGroupStrip.getToolAt(openSubmenuGroup);
    std::vector<EditorTool> entries;
    entries.reserve(static_cast<size_t>(group.submenuCount));
    for (int i = 0; i < group.submenuCount; ++i)
    {
        const auto entry = group.submenu[static_cast<size_t>(i)];
        if (entry == displayed)
            continue;
        entries.push_back(entry);
    }
    submenuOverlay->strip.setTools(entries);
    submenuOverlay->strip.setAdvancedVisible(uiMode == EditorUiMode::Advanced);
    submenuOverlay->strip.setActiveTool(activeTool);
    attachSubmenu();
    submenuOverlay->setVisible(true);
    positionSubmenu();
    startTimer(160);
}

void ToolbarComponent::hideSubmenu()
{
    if (submenuOverlay != nullptr)
        submenuOverlay->setVisible(false);
    openSubmenuGroup = -1;
    stopTimer();
}

void ToolbarComponent::timerCallback()
{
    // Melodyne keeps the column while the pointer is on the block or on the
    // column itself; once it leaves both, the column goes away.
    const auto pointer = juce::Desktop::getInstance()
                             .getMainMouseSource()
                             .getScreenPosition()
                             .roundToInt();
    if (getScreenBounds().contains(pointer))
        return;
    if (submenuOverlay != nullptr && submenuOverlay->isVisible() &&
        submenuOverlay->getScreenBounds().contains(pointer))
        return;
    hideSubmenu();
}

void ToolbarComponent::hoverGroupAt(int groupIndex)
{
    const auto& groups = editorToolGroups();
    if (groupIndex < 0 || groupIndex >= static_cast<int>(groups.size()))
        return;
    openSubmenuGroup = groupIndex;
    refreshSubmenu();
}

void ToolbarComponent::showToolGroupSubmenu(int groupIndex)
{
    hoverGroupAt(groupIndex);
}

int ToolbarComponent::getSubmenuToolCount() const
{
    return submenuOverlay != nullptr ? submenuOverlay->strip.getToolCount() : 0;
}

EditorTool ToolbarComponent::getSubmenuToolAt(int index) const
{
    return submenuOverlay != nullptr ? submenuOverlay->strip.getToolAt(index)
                                     : EditorTool::Main;
}

juce::Rectangle<int> ToolbarComponent::getSubmenuButtonBounds(int index) const
{
    if (submenuOverlay == nullptr)
        return {};
    return getLocalArea(&submenuOverlay->strip,
                        submenuOverlay->strip.getButtonBounds(index));
}

juce::Rectangle<int> ToolbarComponent::getSubmenuBounds() const
{
    if (submenuOverlay == nullptr || submenuOverlay->getParentComponent() == nullptr)
        return {};
    return getLocalArea(submenuOverlay.get(),
                        submenuOverlay->getLocalBounds());
}

juce::String ToolbarComponent::getSubmenuTooltipAt(int index) const
{
    return submenuOverlay != nullptr ? submenuOverlay->strip.getTooltipAt(index)
                                     : juce::String();
}

bool ToolbarComponent::hoverToolGroup(int groupIndex)
{
    hoverGroupAt(groupIndex);
    return openSubmenuGroup == groupIndex;
}

bool ToolbarComponent::clickToolGroup(int groupIndex)
{
    return toolGroupStrip.simulateClickAt(groupIndex);
}

bool ToolbarComponent::clickSubmenu(int index)
{
    if (submenuOverlay == nullptr ||
        !submenuOverlay->strip.simulateClickAt(index))
        return false;
    // The real selection is deferred one message turn (see the constructor).
    juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
    return true;
}

void ToolbarComponent::setBypassState(bool active)
{
    bypassActive = active;
    bypassButton.setToggleState(active, juce::dontSendNotification);
    bypassButton.repaint();
}

// Icono de bypass: el glifo de la referencia (barra gruesa, tallo superior,
// desvio por la derecha y flecha abajo). Sin fondo cuando esta apagado; azul
// de la casa cuando esta activo.
void ToolbarComponent::BypassIconButton::paintButton(juce::Graphics& g, bool over,
                                                     bool down)
{
    auto bounds = getLocalBounds().toFloat().reduced(1.0f);
    const bool active = getToggleState();
    if (active)
    {
        g.setColour(APP_COLOR_PRIMARY);
        g.fillRoundedRectangle(bounds, APP_BUTTON_CORNER_RADIUS);
    }
    else if (over || down)
    {
        g.setColour(APP_COLOR_BUTTON_ACTIVE.withAlpha(down ? 0.95f : 0.65f));
        g.fillRoundedRectangle(bounds, APP_BUTTON_CORNER_RADIUS);
    }

    // Glifo centrado: el eje vertical del tallo, la barra y la flecha es el
    // mismo (x = 0.5) y los tres tramos del corchete (arriba, derecha, abajo)
    // llevan el mismo grosor. El conjunto queda centrado en el boton.
    const auto inner = bounds.reduced(bounds.getWidth() * 0.05f,
                                       bounds.getHeight() * 0.05f);
    const float x = inner.getX();
    const float y = inner.getY();
    const float w = inner.getWidth();
    const float h = inner.getHeight();
    const auto at = [&](float u, float v) {
        return juce::Point<float>(x + u * w, y + v * h);
    };

    g.setColour(APP_COLOR_TEXT_PRIMARY);
    const float stroke = std::max(1.4f, w * 0.08f);

    // Barra (algo mas gruesa que las lineas), centrada con el resto.
    const auto bar = juce::Rectangle<float>(at(0.24f, 0.40f), at(0.62f, 0.58f));
    g.fillRect(bar);

    // Corchete: tallo superior, tramo de arriba, vertical derecha y tramo de
    // abajo, los tres con el mismo grosor.
    juce::Path bracket;
    bracket.startNewSubPath(at(0.50f, 0.08f));
    bracket.lineTo(at(0.50f, 0.30f));
    bracket.lineTo(at(0.74f, 0.30f));
    bracket.lineTo(at(0.74f, 0.70f));
    bracket.lineTo(at(0.50f, 0.70f));
    g.strokePath(bracket, juce::PathStrokeType(stroke,
                                               juce::PathStrokeType::curved,
                                               juce::PathStrokeType::butt));

    // Flecha en el mismo eje, separada de la barra.
    const auto arrowStem = juce::Line<float>(at(0.50f, 0.70f), at(0.50f, 0.78f));
    g.drawLine(arrowStem, stroke);
    juce::Path arrow;
    arrow.startNewSubPath(at(0.37f, 0.78f));
    arrow.lineTo(at(0.63f, 0.78f));
    arrow.lineTo(at(0.50f, 0.95f));
    arrow.closeSubPath();
    g.fillPath(arrow);
}

void ToolbarComponent::setUiMode(EditorUiMode mode){
    uiMode = mode;
    updateModeButtonStates();
    resized();
    repaint();
}

void ToolbarComponent::setActiveTool(EditorTool tool)
{
    activeTool = tool;
    const int groupIndex = toolGroupIndexOf(tool);
    if (groupIndex >= 0)
        openSubmenuGroup = groupIndex;
    updateToolButtonStates();
    if (isSubmenuVisible())
        refreshSubmenu();
}

void ToolbarComponent::setScaleSummary(const juce::String& root,
                                       const juce::String& mode)
{
    scaleRootLabel = root;
    scaleModeLabel = mode;
    scaleButton.setButtonText(scaleRootLabel + "  " + scaleModeLabel);
    resized();
}

void ToolbarComponent::setGridSummary(const juce::String& text)
{
    gridLabelText = text;
    gridButton.setButtonText(gridLabelText);
}

void ToolbarComponent::showScaleMenu()
{
    juce::PopupMenu menu;
    juce::PopupMenu roots;
    for (int i = 0; i < 12; ++i)
        roots.addItem(100 + i, NoteNaming::pitchClassName(i), true,
                      scaleRootLabel == NoteNaming::pitchClassName(i));
    menu.addSubMenu(TR("scale.root"), roots);

    juce::PopupMenu modes;
    struct ModeEntry { const char* key; int value; };
    static const ModeEntry modeEntries[] = {
        {"scale.major", 0}, {"scale.minor", 1}, {"scale.blues", 2},
        {"scale.dorian", 3}, {"scale.harmonic_minor", 4},
        {"scale.locrian", 5}, {"scale.lydian", 6},
        {"scale.major_pentatonic", 7}, {"scale.melodic_minor", 8},
        {"scale.minor_pentatonic", 9}, {"scale.mixolydian", 10},
        {"scale.phrygian", 11}, {"scale.phrygian_dominant", 12},
        {"scale.whole_tone", 13}};
    for (const auto& entry : modeEntries)
    {
        const auto label = TR(entry.key);
        modes.addItem(200 + entry.value, label, true, label == scaleModeLabel);
    }
    menu.addSubMenu(TR("scale.mode"), modes);

    // The two switches that used to live in the inspector's Editor Scale card
    // now sit here, with the root and the mode, so the top dropdown is the
    // single place for the editor scale.
    menu.addSeparator();
    menu.addItem(300, TR("inspector.use_project_key"), true,
                 isProjectKeyUsed && isProjectKeyUsed());
    menu.addItem(301, TR("inspector.snap_scale"), true,
                 isSnapToScale && isSnapToScale());

    menu.setLookAndFeel(&DarkLookAndFeel::getInstance());
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&scaleButton),
                       [this](int result) {
                           if (result >= 100 && result < 112)
                           {
                               if (onScaleRootSelected)
                                   onScaleRootSelected(result - 100);
                           }
                           else if (result >= 200 && result < 214)
                           {
                               if (onScaleModeSelected)
                                   onScaleModeSelected(result - 200);
                           }
                           else if (result == 300 && onProjectKeyUsedChanged &&
                                    isProjectKeyUsed)
                               onProjectKeyUsedChanged(!isProjectKeyUsed());
                           else if (result == 301 && onSnapToScaleChanged &&
                                    isSnapToScale)
                               onSnapToScaleChanged(!isSnapToScale());
                       });
}

void ToolbarComponent::showGridMenu()
{
    juce::PopupMenu menu;
    static const TimelineGridDivision divisions[] = {
        TimelineGridDivision::Whole, TimelineGridDivision::Half,
        TimelineGridDivision::HalfTriplet, TimelineGridDivision::Quarter,
        TimelineGridDivision::QuarterTriplet, TimelineGridDivision::Eighth,
        TimelineGridDivision::EighthTriplet, TimelineGridDivision::Sixteenth,
        TimelineGridDivision::SixteenthTriplet,
        TimelineGridDivision::ThirtySecond,
        TimelineGridDivision::ThirtySecondTriplet};
    for (const auto division : divisions)
        menu.addItem(static_cast<int>(division),
                     timelineGridDivisionLabel(division));
    menu.setLookAndFeel(&DarkLookAndFeel::getInstance());
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&gridButton),
                       [this](int result) {
                           if (result > 0 && onGridDivisionSelected)
                               onGridDivisionSelected(result);
                       });
}

void ToolbarComponent::buttonClicked(juce::Button* button)
{
    if (button == &undoButton && onUndo)
        onUndo();
    else if (button == &redoButton && onRedo)
        onRedo();
}

void ToolbarComponent::setToolGroupEnabled(bool enabled)
{
    toolGroupStrip.setToolsEnabled(enabled);
    if (submenuOverlay != nullptr)
        submenuOverlay->strip.setToolsEnabled(enabled);
    scaleButton.setEnabled(enabled);
    gridButton.setEnabled(enabled);
}

void ToolbarComponent::setEditMode(EditMode mode)
{
    // Keep the visible Melodyne row in step with shortcut / menu changes.
    // 0.3.0 (V2): the node curve is its own group; Pitch moves the body and
    // stays in Select.
    const EditorTool mapped = mode == EditMode::Split          ? EditorTool::Separation
                              : mode == EditMode::PitchDrawing ? EditorTool::CurveNodes
                              : mode == EditMode::Timing       ? EditorTool::Timing
                                                               : EditorTool::Main;
    if (!isAdvancedOnlyTool(activeTool) || uiMode != EditorUiMode::Advanced)
        activeTool = mapped;
    updateToolButtonStates();
}

void ToolbarComponent::setUndoRedoEnabled(bool undoEnabled, bool redoEnabled)
{
    undoButton.setEnabled(undoEnabled);
    redoButton.setEnabled(redoEnabled);
}

void ToolbarComponent::showProgress(const juce::String& message)
{
    juce::ignoreUnused(message);
    showingProgress = true;
    // A1 (D-410): a step message of a render must not repaint the bar in the
    // default colour; only a non-render job (load/save/export) does that.
    if (!renderColourActive)
        progressBar.setColour(juce::ProgressBar::foregroundColourId,
                              engineColours::defaultProgress());
    progressBar.setVisible(true);
    progressValue = -1.0;
    resized();
    repaint();
}

void ToolbarComponent::setProgress(float progress)
{
    progressValue = progress < 0 ? -1.0
                                 : static_cast<double>(juce::jlimit(0.0f, 1.0f, progress));
}

void ToolbarComponent::setStatusMessage(const juce::String& message)
{
    statusLabel.setText(message, juce::dontSendNotification);
    statusLabel.setTooltip(message);
    statusLabel.setVisible(message.isNotEmpty());
    resized();
    repaint();
}

void ToolbarComponent::mouseDown(const juce::MouseEvent& e)
{
#if JUCE_MAC
    if (!pluginMode)
        if (auto* window = getTopLevelComponent())
            dragger.startDraggingComponent(window, e.getEventRelativeTo(window));
#else
    juce::ignoreUnused(e);
#endif
}

void ToolbarComponent::mouseDrag(const juce::MouseEvent& e)
{
#if JUCE_MAC
    if (!pluginMode)
        if (auto* window = getTopLevelComponent())
            dragger.dragComponent(window, e.getEventRelativeTo(window), nullptr);
#else
    juce::ignoreUnused(e);
#endif
}

void ToolbarComponent::mouseDoubleClick(const juce::MouseEvent& e)
{
    juce::ignoreUnused(e);
}

void ToolbarComponent::setPluginMode(bool isPlugin)
{
    pluginMode = isPlugin;
}

