#include "SettingsOverlay.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/UI/Theme.h"

//==============================================================================
// SettingsOverlay
//==============================================================================

SettingsOverlay::SettingsOverlay(SettingsManager *settingsManager,
                                 juce::AudioDeviceManager *audioDeviceManager) {
  setOpaque(false);
  setInterceptsMouseClicks(true, true);
  setWantsKeyboardFocus(true);

  settingsComponent =
      std::make_unique<SettingsComponent>(settingsManager, audioDeviceManager);
  viewport.setScrollBarsShown(true, false);
  viewport.setScrollBarThickness(APP_SCROLLBAR_THICKNESS);
  viewport.setViewedComponent(settingsComponent.get(), false);
  addAndMakeVisible(viewport);

  closeButton.setLookAndFeel(&DarkLookAndFeel::getInstance());
  closeButton.setMouseCursor(juce::MouseCursor::PointingHandCursor);
  closeButton.onClick = [this]() { closeIfPossible(); };
  addAndMakeVisible(closeButton);
  refreshTheme();
}

void SettingsOverlay::refreshTheme()
{
  closeButton.setColour(juce::TextButton::buttonColourId, APP_COLOR_BUTTON);
  closeButton.setColour(juce::TextButton::buttonOnColourId,
                        APP_COLOR_BUTTON_ACTIVE);
  closeButton.setColour(juce::TextButton::textColourOffId,
                        APP_COLOR_TEXT_PRIMARY);
  closeButton.setColour(juce::TextButton::textColourOnId,
                        APP_COLOR_TEXT_PRIMARY);
  refreshCanvasScrollBar(viewport.getVerticalScrollBar());
  refreshCanvasScrollBar(viewport.getHorizontalScrollBar());
  if (settingsComponent != nullptr)
    settingsComponent->applyTheme();
  repaint();
}

SettingsOverlay::~SettingsOverlay() {
  viewport.setViewedComponent(nullptr, false);
  closeButton.setLookAndFeel(nullptr);
}

void SettingsOverlay::paint(juce::Graphics &g) {
  g.fillAll(APP_COLOR_OVERLAY_DIM);

  if (!contentBounds.isEmpty()) {
    juce::DropShadow shadow(APP_COLOR_OVERLAY_SHADOW, 24, {0, 8});
    shadow.drawForRectangle(g, contentBounds);
  }
  // Soft card outline so the settings dialog reads on both themes.
  if (!contentBounds.isEmpty()) {
    g.setColour(APP_COLOR_BORDER);
    g.drawRoundedRectangle(contentBounds.toFloat().reduced(0.5f), 10.0f, 1.0f);
  }
}

void SettingsOverlay::resized() {
  if (settingsComponent == nullptr)
    return;

  auto bounds = getLocalBounds();
  const int margin = juce::jmax(8, juce::jmin(40, bounds.getWidth() / 40));
  auto area = bounds.reduced(margin);

  // V2 (D-420): the size comes from the component's own minimum/preferred
  // sizes, never from its previous bounds (the old code read getWidth() after
  // resizing it, so the dialog could only shrink). Below the minimum the
  // viewport keeps the content at its legible size and scrolls.
  const auto minimum = settingsComponent->getMinimumContentSize();
  const auto preferred = settingsComponent->getPreferredContentSize();
  const int contentWidth =
      juce::jlimit(minimum.width, preferred.width, juce::jmax(1, area.getWidth()));
  const int contentHeight =
      juce::jlimit(minimum.height, preferred.height, juce::jmax(1, area.getHeight()));

  const int viewportWidth = juce::jmin(contentWidth, area.getWidth());
  const int viewportHeight = juce::jmin(contentHeight, area.getHeight());
  const auto viewportBounds =
      juce::Rectangle<int>(0, 0, viewportWidth, viewportHeight)
          .withCentre(area.getCentre());

  if (viewport.getBounds() != viewportBounds)
    viewport.setBounds(viewportBounds);
  if (settingsComponent->getWidth() != contentWidth ||
      settingsComponent->getHeight() != contentHeight)
    settingsComponent->setSize(contentWidth, contentHeight);

  contentBounds = viewportBounds;

  // 0.6.8: close X sits in the title row, aligned to the right edge above
  // the last tab (Acerca de) instead of beside the tabs.
  // 0.6.12: match that right edge exactly so the X and the last tab line up;
  // in a host too small for the card keep the old viewport-relative margin.
  const int buttonSize = 22;
  int closeRight = contentBounds.getRight() - 12;
  if (settingsComponent->getWidth() <= viewportWidth)
    closeRight = contentBounds.getX() +
                 settingsComponent->getLastTabBounds().getRight();
  const auto buttonBounds = juce::Rectangle<int>(
      closeRight - buttonSize,
      contentBounds.getY() + 16 + (30 - buttonSize) / 2,
      buttonSize, buttonSize);
  if (closeButton.getBounds() != buttonBounds)
    closeButton.setBounds(buttonBounds);
}

void SettingsOverlay::mouseDown(const juce::MouseEvent &e) {
  if (!contentBounds.contains(e.getPosition()))
    closeIfPossible();
}

bool SettingsOverlay::keyPressed(const juce::KeyPress &key) {
  // While capturing a shortcut, the settings component owns the key (Escape
  // cancels capture instead of closing the overlay).
  if (settingsComponent != nullptr && settingsComponent->keyPressed(key))
    return true;
  if (key == juce::KeyPress::escapeKey) {
    closeIfPossible();
    return true;
  }
  return false;
}

void SettingsOverlay::closeIfPossible() {
  if (onClose)
    onClose();
}

//==============================================================================
// SettingsDialog
//==============================================================================

SettingsDialog::SettingsDialog(SettingsManager *settingsManager,
                               juce::AudioDeviceManager *audioDeviceManager)
    : DialogWindow(TR("settings.title"), APP_COLOR_BACKGROUND, true) {
  // Set opaque before any other operations - this must be done first
  setOpaque(true);

  // Create and configure content component
  settingsComponent =
      std::make_unique<SettingsComponent>(settingsManager, audioDeviceManager);

  // Ensure content component is also opaque before setting it
  if (settingsComponent)
    settingsComponent->setOpaque(true);

  // Set content before native title bar
  setContentOwned(settingsComponent.get(), false);

  // Now set native title bar after content is set and opaque
  setUsingNativeTitleBar(true);

  // Set window properties
  setResizable(false, false);

  int dialogWidth = 460;
  int dialogHeight = audioDeviceManager != nullptr ? 740 : 560;
  if (settingsComponent != nullptr) {
    dialogWidth = settingsComponent->getPreferredContentSize().width;
    dialogHeight = settingsComponent->getPreferredContentSize().height;
  }
  centreWithSize(dialogWidth, dialogHeight);
}

void SettingsDialog::closeButtonPressed() { setVisible(false); }

void SettingsDialog::paint(juce::Graphics &g) {
  g.fillAll(APP_COLOR_BACKGROUND);
}


