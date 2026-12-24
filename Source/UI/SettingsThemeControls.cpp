#include "SettingsComponent.h"
#include "Components/AppFont.h"
#include "Components/DarkLookAndFeel.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/UI/Theme.h"
#include <cmath>

namespace
{
// 0.6.8: the grading faders are bipolar around zero. Paint the neutral track
// across the full range and only fill from the centre (0) to the thumb; at 0
// there is no coloured bar implying a -100% start.
class ThemeFaderLookAndFeel final : public DarkLookAndFeel
{
public:
  static ThemeFaderLookAndFeel &getInstance()
  {
    static ThemeFaderLookAndFeel instance;
    return instance;
  }

  void drawLinearSlider(juce::Graphics &g, int x, int y, int width, int height,
                        float sliderPos, float minSliderPos, float maxSliderPos,
                        const juce::Slider::SliderStyle style,
                        juce::Slider &slider) override
  {
    juce::ignoreUnused(minSliderPos, maxSliderPos, style);
    const auto area = juce::Rectangle<float>(
        static_cast<float>(x), static_cast<float>(y),
        static_cast<float>(width), static_cast<float>(height));
    constexpr float trackHeight = 3.0f;
    constexpr float thumbRadius = 6.0f;
    const auto track = juce::Rectangle<float>(
        area.getX(), area.getCentreY() - trackHeight * 0.5f, area.getWidth(),
        trackHeight);

    g.setColour(slider.findColour(juce::Slider::backgroundColourId));
    g.fillRoundedRectangle(track, trackHeight * 0.5f);

    const float centreX = track.getCentreX();
    const float clampedPos =
        juce::jlimit(track.getX() + thumbRadius,
                     track.getRight() - thumbRadius, sliderPos);

    // Small centre tick marks where zero begins.
    g.setColour(APP_COLOR_BORDER_HIGHLIGHT.withAlpha(0.75f));
    g.fillRect(centreX - 0.5f, area.getCentreY() - 5.0f, 1.0f, 10.0f);

    if (std::abs(clampedPos - centreX) > 0.5f)
    {
      const float fillLeft = juce::jmin(centreX, clampedPos);
      const float fillRight = juce::jmax(centreX, clampedPos);
      g.setColour(slider.findColour(juce::Slider::trackColourId));
      g.fillRoundedRectangle(
          juce::Rectangle<float>(fillLeft, track.getY(),
                                 fillRight - fillLeft, track.getHeight()),
          trackHeight * 0.5f);
    }

    g.setColour(slider.findColour(juce::Slider::thumbColourId));
    g.fillEllipse(clampedPos - thumbRadius,
                  area.getCentreY() - thumbRadius, thumbRadius * 2.0f,
                  thumbRadius * 2.0f);
  }
};

juce::String localisedOr(const char *key, const char *fallback)
{
  const auto text = TR(key);
  return text.isEmpty() || text == key ? juce::String::fromUTF8(fallback)
                                       : text;
}

juce::String deviceInfoTextFor(const juce::String &device)
{
  // 0.6.9: CPU and GPU providers both show their explanatory card.
  if (device == "CPU")
    return TR("settings.cpu_desc");
  if (device == "CUDA")
    return TR("settings.cuda_desc");
  if (device == "DirectML")
    return TR("settings.directml_desc");
  if (device == "CoreML")
    return TR("settings.coreml_desc");
  return {};
}
} // namespace

void SettingsComponent::setupThemeAdjustmentControls()
{
  const auto setup = [this](juce::Label &label, juce::Slider &slider,
                            const char *key, const char *fallback)
  {
    label.setText(localisedOr(key, fallback), juce::dontSendNotification);
    configureRowLabel(label);
    label.setMouseCursor(juce::MouseCursor::NormalCursor);
    addAndMakeVisible(label);

    slider.setSliderStyle(juce::Slider::LinearHorizontal);
    slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 66, 22);
    slider.setRange(-100.0, 100.0, 1.0);
    slider.setDoubleClickReturnValue(true, 0.0);
    slider.setValue(0.0, juce::dontSendNotification);
    slider.setLookAndFeel(&ThemeFaderLookAndFeel::getInstance());
    slider.textFromValueFunction = [](double value)
    {
      const int amount = juce::roundToInt(value);
      return (amount > 0 ? juce::String("+") : juce::String()) +
             juce::String(amount) + " %";
    };
    slider.valueFromTextFunction = [](const juce::String &text)
    {
      const int amount = text.retainCharacters("-0123456789").getIntValue();
      return static_cast<double>(juce::jlimit(-100, 100, amount));
    };
    slider.setTooltip(label.getText());
    slider.onValueChange = [this] { applyThemeAdjustmentSliders(); };
    slider.updateText();
    addAndMakeVisible(slider);
  };

  setup(saturationLabel, saturationSlider, "settings.saturation",
        "Saturación");
  setup(contrastLabel, contrastSlider, "settings.contrast", "Contraste");
  setup(brightnessLabel, brightnessSlider, "settings.brightness", "Brillo");
  refreshThemeSliderColours();
}

void SettingsComponent::refreshThemeSliderColours()
{
  const auto styleLabel = [](juce::Label &label)
  { label.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY); };
  for (auto *label : {&saturationLabel, &contrastLabel, &brightnessLabel})
    styleLabel(*label);

  for (auto *slider :
       {&saturationSlider, &contrastSlider, &brightnessSlider})
  {
    slider->setColour(juce::Slider::backgroundColourId,
                      APP_COLOR_SURFACE_ALT);
    slider->setColour(juce::Slider::trackColourId,
                      APP_COLOR_PRIMARY.withAlpha(0.72f));
    slider->setColour(juce::Slider::thumbColourId, APP_COLOR_ACCENT_INK);
    slider->setColour(juce::Slider::textBoxTextColourId,
                      APP_COLOR_TEXT_PRIMARY);
    slider->setColour(juce::Slider::textBoxBackgroundColourId,
                      APP_COLOR_SURFACE_ALT);
    slider->setColour(juce::Slider::textBoxOutlineColourId,
                      APP_COLOR_BORDER);
    slider->setColour(juce::Slider::textBoxHighlightColourId,
                      APP_COLOR_PRIMARY.withAlpha(0.35f));
    slider->repaint();
  }
}

void SettingsComponent::applyThemeAdjustmentSliders()
{
  const int saturation = juce::roundToInt(saturationSlider.getValue());
  const int contrast = juce::roundToInt(contrastSlider.getValue());
  const int brightness = juce::roundToInt(brightnessSlider.getValue());
  if (saturation == themeSaturation && contrast == themeContrast &&
      brightness == themeBrightness)
    return;

  themeSaturation = juce::jlimit(-100, 100, saturation);
  themeContrast = juce::jlimit(-100, 100, contrast);
  themeBrightness = juce::jlimit(-100, 100, brightness);
  if (settingsManager)
  {
    settingsManager->setThemeSaturation(themeSaturation);
    settingsManager->setThemeContrast(themeContrast);
    settingsManager->setThemeBrightness(themeBrightness);
    settingsManager->saveConfig();
  }
  applyUiTheme(themeMode, accentHue, themeSaturation, themeContrast,
               themeBrightness);
  updateThemeButtonStyles();
  applyTheme();
  if (onThemeChanged)
    onThemeChanged(themeMode, accentHue);
}

void SettingsComponent::layoutThemeFader(juce::Label &label,
                                         juce::Slider &slider,
                                         juce::Rectangle<int> &content)
{
  auto row = content.removeFromTop(30);
  label.setBounds(row.removeFromLeft(170));
  slider.setBounds(row.reduced(0, 2));
  content.removeFromTop(8);
}

void SettingsComponent::updateDeviceInfoText()
{
  infoLabel.setText(deviceInfoTextFor(currentDevice),
                    juce::dontSendNotification);
  updateInfoTextLayout();
}
