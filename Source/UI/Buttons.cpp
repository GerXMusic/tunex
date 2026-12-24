/*
  ==============================================================================

    Buttons.cpp
    Created: 23 Jun 2025 10:21:52am
    Author:  200gaga

  ==============================================================================
*/

#include "Buttons.h"
#include "Components/AppFont.h"
#include "../Utils/UI/Theme.h"

namespace
{
juce::Image tintedForTheme(const juce::Image &source)
{
    if (currentThemeMode() != 1 || !source.isValid())
        return source;
    juce::Image out(juce::Image::ARGB, source.getWidth(), source.getHeight(), true);
    juce::Image::BitmapData src(source, juce::Image::BitmapData::readOnly);
    juce::Image::BitmapData dst(out, juce::Image::BitmapData::writeOnly);
    for (int y = 0; y < source.getHeight(); ++y)
        for (int x = 0; x < source.getWidth(); ++x)
        {
            const auto p = src.getPixelColour(x, y);
            if (p.getAlpha() == 0)
                continue;
            const int maxC = juce::jmax(p.getRed(), juce::jmax(p.getGreen(), p.getBlue()));
            const int minC = juce::jmin(p.getRed(), juce::jmin(p.getGreen(), p.getBlue()));
            if (maxC - minC <= 12)
            {
                const float brightness = static_cast<float>(maxC) / 255.0f;
                dst.setPixelColour(x, y, APP_COLOR_TEXT_PRIMARY.withAlpha(
                    p.getAlpha() * juce::jlimit(0.22f, 1.0f, brightness)));
            }
            else
            {
                dst.setPixelColour(x, y, p);
            }
        }
    return out;
}
} // namespace

Button::Button(juce::Image img)
:image(img), textX(0), textY(0)
{
    if (img.isValid())
        setSize((img.getWidth() + 1) / 2, (img.getHeight() + 1) / 3 / 2);
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

void Button::paintButton (juce::Graphics &g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    if (image.isValid())
    {
        const auto themed = tintedForTheme(image);
        g.drawImage(themed, (getWidth() - themed.getWidth() / 2) / 2, (getHeight() - themed.getHeight() / 3 / 2) / 2, themed.getWidth() / 2, themed.getHeight() / 3 / 2, 0, themed.getHeight() * (shouldDrawButtonAsDown || !isEnabled() ? 2 : (shouldDrawButtonAsHighlighted ? 1 : 0)) / 3, themed.getWidth(), themed.getHeight() / 3);
    }
    else
    {
        auto baseColour = findColour(juce::TextButton::buttonColourId).withMultipliedSaturation (hasKeyboardFocus (true) ? 1.3f : 0.9f).withMultipliedAlpha (isEnabled() ? 1.0f : 0.5f);
        if ((shouldDrawButtonAsDown || shouldDrawButtonAsHighlighted))
            baseColour = baseColour.contrasting (shouldDrawButtonAsDown ? 0.2f : 0.05f);
        g.setColour(shouldDrawButtonAsDown ? findColour(juce::TextButton::buttonOnColourId) : baseColour);
        g.fillRoundedRectangle(0, 0, getWidth(), getHeight(), getWidth() > 40 ? 13.f : 3.5f);
    }
    g.setFont(getLookAndFeel().getTextButtonFont(*this, getHeight()));
    g.setColour(isEnabled() ? findColour(shouldDrawButtonAsHighlighted ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId) : APP_COLOR_TEXT_MUTED.withAlpha(0.6f));
    g.drawText(getButtonText(), getLocalBounds().withX(textX).withY(textY), juce::Justification::centred);
}

void Button::setEnabled (bool shouldBeEnabled)
{
    juce::TextButton::setEnabled(shouldBeEnabled);
    setMouseCursor(shouldBeEnabled ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void Button::setImage(juce::Image img)
{
    image = img;
    setSize((img.getWidth() + 1) / 2, (img.getHeight() + 1) / 3 / 2);
    repaint();
}

void Button::setTextPosition(int x, int y)
{
    textX = x;
    textY = y;
}

ToggleButton::ToggleButton()
{
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

ToggleButton::~ToggleButton()
{
    
}

void ToggleButton::setEnabled (bool shouldBeEnabled)
{
    juce::ToggleButton::setEnabled(shouldBeEnabled);
    setMouseCursor(shouldBeEnabled ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void ToggleButton::setImage(juce::Image img)
{
    image = img;
    setSize((img.getWidth() + 1) / 2, (img.getHeight() + 1) / 4 / 2);
    repaint();
}

void ToggleButton::paintButton (juce::Graphics &g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    setAlpha(isEnabled() ? 1.f : 0.3f);
    if (image.isValid())
    {
        g.drawImage(image, (getWidth() - (image.getWidth() + 1) / 2) / 2, (getHeight() - (image.getHeight() / 4 + 1) / 2) / 2, (image.getWidth() + 1) / 2, (image.getHeight() / 4  + 1) / 2, 0, ((shouldDrawButtonAsHighlighted ? 1 : 0) + (getToggleState() ? 2 : 0)) * image.getHeight() / 4 , image.getWidth(), image.getHeight() / 4);
    }
    else
    {
        const auto base = APP_COLOR_BUTTON.interpolatedWith(
            APP_COLOR_BUTTON_ACTIVE, shouldDrawButtonAsHighlighted ? 0.45f : 0.0f);
        g.setColour(base);
        g.fillRoundedRectangle(0, 0, getWidth(), getHeight(), getWidth() > 40 ? 13.f : 3.5f);
        g.setColour(APP_COLOR_BORDER);
        g.drawRoundedRectangle(0.5f, 0.5f, getWidth() - 1.0f, getHeight() - 1.0f, getWidth() > 40 ? 13.f : 3.5f, 1.0f);
    }
    g.setFont(AppFont::getFont(14.f));
    g.setColour(APP_COLOR_TEXT_PRIMARY.withMultipliedAlpha(isEnabled() ? 1.0f : 0.55f));
    g.drawText(getButtonText(), getLocalBounds(), juce::Justification::centred);
}