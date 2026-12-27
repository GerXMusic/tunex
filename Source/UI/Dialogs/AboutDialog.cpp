// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// The "About" window (third-party notices), extracted from MainComponent.cpp
// without changing its text or behaviour.

#include "AboutDialog.h"

#include "../Components/AppFont.h"
#include "../Components/DarkLookAndFeel.h"
#include "BinaryData.h"
#include "../../Utils/Core/Localization.h"
#include "../../Utils/UI/Theme.h"

namespace
{
constexpr float aboutNoticesFontSize = 12.0f;

void styleUpdateButton(juce::TextButton &button)
{
  button.setLookAndFeel(&DarkLookAndFeel::getInstance());
  button.setColour(juce::TextButton::buttonColourId, APP_COLOR_BUTTON);
  button.setColour(juce::TextButton::buttonOnColourId, APP_COLOR_BUTTON_ACTIVE);
  button.setColour(juce::TextButton::textColourOffId, APP_COLOR_TEXT_PRIMARY);
  button.setColour(juce::TextButton::textColourOnId, APP_COLOR_TEXT_PRIMARY);
  button.setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

void styleUpdateLogScrollBars(juce::Component &component)
{
  if (auto *scrollBar = dynamic_cast<juce::ScrollBar *>(&component))
  {
    scrollBar->setLookAndFeel(&DarkLookAndFeel::getInstance());
    scrollBar->setColour(juce::ScrollBar::backgroundColourId,
                         APP_COLOR_SCROLLBAR_TRACK);
    scrollBar->setColour(juce::ScrollBar::trackColourId,
                         APP_COLOR_SCROLLBAR_TRACK);
    scrollBar->setColour(juce::ScrollBar::thumbColourId,
                         APP_COLOR_SCROLLBAR_THUMB);
  }

  for (int i = 0; i < component.getNumChildComponents(); ++i)
    if (auto *child = component.getChildComponent(i))
      styleUpdateLogScrollBars(*child);
}

class AboutContent : public juce::Component
{
public:
  AboutContent()
      : closeButton(TR("dialog.close"))
  {
    noticesEditor.setMultiLine(true);
    noticesEditor.setReadOnly(true);
    noticesEditor.setScrollbarsShown(true);
    noticesEditor.setScrollBarThickness(8);
    noticesEditor.setCaretVisible(false);
    noticesEditor.setPopupMenuEnabled(false);
    noticesEditor.setText(
        juce::String::fromUTF8(BinaryData::THIRD_PARTY_NOTICES_txt,
                               BinaryData::THIRD_PARTY_NOTICES_txtSize),
        juce::dontSendNotification);
    noticesEditor.applyFontToAllText(AppFont::getFont(aboutNoticesFontSize));
    noticesEditor.setColour(juce::TextEditor::backgroundColourId,
                            APP_COLOR_SURFACE);
    noticesEditor.setColour(juce::TextEditor::textColourId,
                            APP_COLOR_TEXT_PRIMARY);
    noticesEditor.setColour(juce::TextEditor::outlineColourId,
                            juce::Colours::transparentBlack);
    noticesEditor.setColour(juce::TextEditor::focusedOutlineColourId,
                            juce::Colours::transparentBlack);
    noticesEditor.setColour(juce::TextEditor::shadowColourId,
                            juce::Colours::transparentBlack);
    noticesEditor.setColour(juce::ScrollBar::backgroundColourId,
                            APP_COLOR_SCROLLBAR_TRACK);
    noticesEditor.setColour(juce::ScrollBar::trackColourId,
                            APP_COLOR_SCROLLBAR_TRACK);
    noticesEditor.setColour(juce::ScrollBar::thumbColourId,
                            APP_COLOR_SCROLLBAR_THUMB);
    noticesEditor.setLookAndFeel(&DarkLookAndFeel::getInstance());
    styleUpdateLogScrollBars(noticesEditor);
    addAndMakeVisible(noticesEditor);

    styleUpdateButton(closeButton);
    addAndMakeVisible(closeButton);

    setSize(550, 386);
  }

  ~AboutContent() override
  {
    noticesEditor.setLookAndFeel(nullptr);
    closeButton.setLookAndFeel(nullptr);
  }

  void resized() override
  {
    auto bounds = getLocalBounds().reduced(24, 20);
    noticesEditor.setBounds(bounds.removeFromTop(311));
    styleUpdateLogScrollBars(noticesEditor);

    auto buttonRow = getLocalBounds().removeFromBottom(46);
    const int buttonW = 150;
    const int buttonH = 26;
    closeButton.setBounds((getWidth() - buttonW) / 2, buttonRow.getY() + 5,
                          buttonW, buttonH);
  }

  void paint(juce::Graphics &g) override
  {
    auto bounds = getLocalBounds().toFloat();
    g.setColour(APP_COLOR_SURFACE_RAISED);
    g.fillRoundedRectangle(bounds, 7.0f);
    g.setColour(APP_COLOR_BORDER);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 7.0f, 1.0f);
  }

  std::function<void()> onClose;
  juce::TextButton closeButton;

private:
  juce::TextEditor noticesEditor;
};

class AboutDialog : public juce::DialogWindow
{
public:
  explicit AboutDialog(juce::Component *parent)
      : juce::DialogWindow("", APP_COLOR_SURFACE, true)
  {
    setOpaque(false);
    setUsingNativeTitleBar(false);
    setTitleBarHeight(0);
    setResizable(false, false);
    setTitleBarButtonsRequired(0, false);

    auto *content = new AboutContent();
    content->onClose = [this] { closeButtonPressed(); };
    content->closeButton.onClick = content->onClose;

    setContentOwned(content, true);
    setSize(550, 386);

    if (parent != nullptr)
      centreAroundComponent(parent, getWidth(), getHeight());
    else
      centreWithSize(getWidth(), getHeight());
  }

  void closeButtonPressed() override
  {
    exitModalState(0);
  }

  void paint(juce::Graphics &g) override
  {
    juce::ignoreUnused(g);
  }
};
} // namespace

void showAboutDialog(juce::Component *parent)
{
  auto *dialog = new AboutDialog(parent);
  dialog->setVisible(true);
  dialog->toFront(true);
  dialog->enterModalState(true, nullptr, true);
}
