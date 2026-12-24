#pragma once

#include "../Audio/PitchDetectorType.h"
#include "../JuceHeader.h"
#include "../Utils/Core/Constants.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/Settings/SettingsManager.h"
#include "StyledComponents.h"
#include <array>
#include <functional>

enum class Language; // Forward declaration
class SettingsShortcuts;

/**
 * Settings dialog for application configuration (0.6.4).
 *
 * Six tabs across the top: General, Motor, Temas, Atajos, Depuracion and
 * Acerca de. Debug toggles live only in Debug; device and detection controls
 * live only in Motor; the shortcuts list owns its own scroll viewport.
 */
class SettingsComponent : public juce::Component,
                          public juce::ComboBox::Listener,
                          public juce::ChangeListener,
                          public juce::Timer
{
public:
  SettingsComponent(SettingsManager *settingsManager,
                    juce::AudioDeviceManager *audioDeviceManager = nullptr);
  ~SettingsComponent() override;

  void paint(juce::Graphics &g) override;
  void resized() override;
  void mouseDown(const juce::MouseEvent &e) override;
  void mouseMove(const juce::MouseEvent &e) override;
  bool keyPressed(const juce::KeyPress &key) override;
  /** Re-reads the theme palette on all open settings controls. */
  void applyTheme();

  void comboBoxChanged(juce::ComboBox *comboBox) override;
  void changeListenerCallback(juce::ChangeBroadcaster *source) override;
  void timerCallback() override;

  juce::String getSelectedDevice() const { return currentDevice; }
  int getGPUDeviceId() const { return gpuDeviceId; }
  PitchDetectorType getPitchDetectorType() const { return pitchDetectorType; }
  juce::ComboBox &getLanguageComboBox() { return languageComboBox; }
  bool hasLanguageControl() const { return languageComboBox.isVisible(); }
  juce::String getSelectedLanguageCode() const { return selectedLanguageCode; }
  void applyLanguageSelection(const juce::String &languageCode);
  juce::Rectangle<int> getThemeSwatchBounds(int index) const
  {
    return index >= 0 && index < 8 ? themeSwatchBounds[static_cast<size_t>(index)]
                                   : juce::Rectangle<int>{};
  }

  // 0.6.4 values.
  bool getNotationSolfege() const { return notationSolfege; }
  bool getPianoKeyAuditionEnabled() const { return pianoKeyAuditionEnabled; }
  int getReferencePitchHz() const { return referencePitchHz; }
  int getDefaultGridDivision() const { return defaultGridDivision; }
  int getThemeMode() const { return themeMode; }
  int getAccentHue() const { return accentHue; }
  int getThemeSaturation() const { return themeSaturation; }
  int getThemeContrast() const { return themeContrast; }
  int getThemeBrightness() const { return themeBrightness; }
  juce::Slider &getSaturationSlider() { return saturationSlider; }
  juce::Slider &getContrastSlider() { return contrastSlider; }
  juce::Slider &getBrightnessSlider() { return brightnessSlider; }
  juce::Rectangle<int> getLastTabBounds() const
  {
    return tabButtons[static_cast<size_t>(kTabCount - 1)].getBounds();
  }

  // Shortcut editing: the command manager is attached by the editor overlay.
  void setCommandManager(juce::ApplicationCommandManager *manager);
  bool isCapturingShortcut() const;
  SettingsShortcuts *getShortcutsComponent() const
  {
    return shortcutsComponent.get();
  }

  // Tab access for tests and MCP: 0 General, 1 Motor, 2 Temas, 3 Atajos,
  // 4 Depuracion, 5 Acerca de.
  void selectTab(int index);
  int getActiveTabIndex() const { return static_cast<int>(activeTab); }

  // Control accessors for tests and automation.
  juce::ComboBox &getNotationComboBox() { return notationComboBox; }
  juce::ToggleButton &getPianoKeyAuditionToggle() { return pianoKeyAuditionToggle; }
  juce::TextEditor &getReferencePitchEditor() { return referencePitchEditor; }
  juce::Rectangle<int> getReferencePitchUnitBounds() const
  {
    return referencePitchUnit.getBounds();
  }
  bool commitReferencePitch();
  juce::ComboBox &getDefaultGridComboBox() { return defaultGridComboBox; }
  juce::ComboBox &getThemeModeComboBox() { return themeModeComboBox; }
  juce::ComboBox &getAccentHueComboBox() { return accentHueComboBox; }
  bool hasTabs() const { return tabButtons[0].isVisible(); }
  bool isGpuDeviceControlVisible() const
  {
    return gpuDeviceLabel.isVisible() || gpuDeviceComboBox.isVisible();
  }

  bool isPluginMode() const { return pluginMode; }

  // Callbacks
  std::function<void()> onSettingsChanged;
  std::function<void(PitchDetectorType)> onPitchDetectorChanged;
  std::function<void(bool)> onSelectionAuditionChanged;
  std::function<void(bool)> onNotationChanged;
  std::function<void(bool)> onPianoKeyAuditionChanged;
  std::function<void(int)> onReferencePitchChanged;
  std::function<void(int)> onDefaultGridChanged;
  std::function<void(int, int)> onThemeChanged;
  std::function<void()> onPreferredSizeChanged;
  std::function<void(bool)> onShowSegmentsDebugChanged;
  std::function<void(bool)> onShowGameValuesDebugChanged;
  std::function<void(bool)> onShowNoteFramesDebugChanged;
  std::function<void(bool)> onShowUvInterpolationDebugChanged;
  std::function<void(bool)> onShowActualF0DebugChanged;
  std::function<void(bool)> onShowCleanedF0DebugChanged;
  std::function<void(bool)> onShowVocoderF0DebugChanged;
  std::function<bool()> canChangeDevice;

  void loadSettings();
  void saveSettings();
  void refreshLocalisedText();

  static juce::StringArray getAvailableDevices();

  // 0.6.8: narrower settings card (600 px in the plug-in, 660 standalone).
  static constexpr int kGeneralMinimumWidth = 580;
  static constexpr int kGeneralMinimumHeight = 480;
  static constexpr int kAudioMinimumWidth = 640;
  static constexpr int kAudioMinimumHeight = 560;

  struct ContentSize
  {
    int width = 0;
    int height = 0;
  };

  ContentSize getMinimumContentSize() const;
  ContentSize getPreferredContentSize() const;

  int getInfoTextRequiredHeight() const;
  static int measureWrappedTextHeight(const juce::String &text,
                                      const juce::Font &font, int width);

  juce::String getInfoText() const { return infoLabel.getText(); }
  juce::Rectangle<int> getInfoLabelBounds() const { return infoLabel.getBounds(); }
  juce::Rectangle<int> getAboutTextBounds() const { return aboutTextLabel.getBounds(); }
  juce::String getAboutText() const { return aboutTextLabel.getText(); }
  juce::Font getAboutTextFont() const { return aboutTextLabel.getFont(); }

private:
  class SettingsLookAndFeel : public DarkLookAndFeel
  {
  public:
    juce::Font getTextButtonFont(juce::TextButton &, int) override
    {
      return AppFont::getFont(14.0f);
    }
    juce::Font getLabelFont(juce::Label &) override
    {
      return AppFont::getFont(15.0f);
    }
    juce::Font getComboBoxFont(juce::ComboBox &) override
    {
      return AppFont::getFont(15.0f);
    }
    juce::Font getPopupMenuFont() override { return AppFont::getFont(15.0f); }

    void drawButtonBackground(juce::Graphics &g, juce::Button &button,
                              const juce::Colour &backgroundColour,
                              bool shouldDrawButtonAsHighlighted,
                              bool shouldDrawButtonAsDown) override
    {
      if (static_cast<bool>(
              button.getProperties().getWithDefault("isColourSwatch", false)))
      {
        // Theme and accent choices: textless colour rectangles with a 5:3
        // ratio in both themes; the ring alone marks the selection.
        const auto cell = button.getLocalBounds().toFloat();
        const auto swatch = cell.reduced(4.0f);
        g.setColour(backgroundColour);
        g.fillRoundedRectangle(swatch, APP_BUTTON_CORNER_RADIUS);
        g.setColour(APP_COLOR_BORDER);
        g.drawRoundedRectangle(swatch.reduced(0.5f), APP_BUTTON_CORNER_RADIUS,
                               1.0f);
        if (static_cast<bool>(button.getProperties().getWithDefault(
                "isSwatchActive", false)))
        {
          g.setColour(APP_COLOR_TEXT_PRIMARY);
          g.drawRoundedRectangle(swatch.expanded(2.0f),
                                 APP_BUTTON_CORNER_RADIUS + 2.0f, 2.2f);
        }
        return;
      }
      auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
      auto fill = backgroundColour;
      if (fill.getAlpha() > 0.0f &&
          (shouldDrawButtonAsDown || shouldDrawButtonAsHighlighted))
        fill = fill.interpolatedWith(APP_COLOR_BUTTON_ACTIVE,
                                     shouldDrawButtonAsDown ? 0.55f : 0.22f);
      g.setColour(fill);
      g.fillRoundedRectangle(bounds, APP_BUTTON_CORNER_RADIUS);
      const bool isActiveTab = static_cast<bool>(
          button.getProperties().getWithDefault("isActiveTab", false));
      g.setColour((isActiveTab ? APP_COLOR_ACCENT_INK : APP_COLOR_BORDER)
                      .withAlpha(isActiveTab ? 0.95f : 0.75f));
      g.drawRoundedRectangle(bounds, APP_BUTTON_CORNER_RADIUS,
                             isActiveTab ? 1.6f : 1.0f);
    }
  };

  enum class SettingsTab
  {
    General = 0,
    Engine = 1,
    Themes = 2,
    Shortcuts = 3,
    Debug = 4,
    About = 5
  };
  static constexpr int kTabCount = 6;

  void updateDeviceList();
  void updateGPUDeviceList(const juce::String &deviceType);
  void updateAudioDeviceTypes();
  void updateAudioOutputDevices(bool force = false);
  void updateSampleRates();
  void updateBufferSizes();
  void applyAudioSettings();
  void persistAudioDeviceSettings();
  void syncToSystemOutputIfNeeded();
  void setActiveTab(SettingsTab tab);
  void updateTabButtonStyles();
  void updateTabVisibility();
  void updateThemeButtonStyles();
  void setupThemeAdjustmentControls();
  void refreshThemeSliderColours();
  void applyThemeAdjustmentSliders();
  void layoutThemeTab(juce::Rectangle<int> content);
  void layoutThemeFader(juce::Label &label, juce::Slider &slider,
                        juce::Rectangle<int> &content);
  void updateDeviceInfoText();
  void layoutReferencePitchRow(juce::Rectangle<int> &content);
  void styleReferencePitchEditor();
  void setThemeSelection(int mode, int hue);
  bool shouldShowGpuDeviceList() const;
  void rebuildLanguageCombo();
  void setupLanguageRow();
  void refreshLanguageRow();
  void handleLanguageComboChanged();
  void configureRowLabel(juce::Label &label);
  void layoutRow(juce::Label &label, juce::Component &control,
                 juce::Rectangle<int> &area);
  void layoutRowsForActiveTab(juce::Rectangle<int> content);
  void updateAboutText();
  void updateAboutTextFont();
  void updateInfoTextLayout();

  bool pluginMode = false;
  juce::AudioDeviceManager *deviceManager = nullptr;
  SettingsManager *settingsManager = nullptr;
  SettingsLookAndFeel settingsLookAndFeel;

  juce::Label titleLabel;
  juce::Label versionLabel;
  std::array<juce::TextButton, kTabCount> tabButtons;

  // General
  juce::Label languageLabel;
  StyledComboBox languageComboBox;
  juce::String selectedLanguageCode;
  juce::Label notationLabel;
  StyledComboBox notationComboBox;
  juce::Label pianoKeyAuditionLabel;
  juce::ToggleButton pianoKeyAuditionToggle;
  juce::Label selectionAuditionLabel;
  juce::ToggleButton selectionAuditionToggle;

  // Engine / Motor
  juce::Label deviceLabel;
  StyledComboBox deviceComboBox;
  juce::Label gpuDeviceLabel;
  StyledComboBox gpuDeviceComboBox;
  juce::Label pitchDetectorLabel;
  StyledComboBox pitchDetectorComboBox;
  juce::Label referencePitchLabel;
  juce::TextEditor referencePitchEditor;
  juce::Label referencePitchUnit;
  juce::Label defaultGridLabel;
  StyledComboBox defaultGridComboBox;
  juce::Label infoLabel;

  // Themes: two mode buttons and eight clickable swatches. The combo boxes
  // stay as hidden model controls for the existing automation/test API.
  juce::Label themeModeLabel;
  juce::TextButton themeDarkButton{"Oscuro"};
  juce::TextButton themeLightButton{"Claro"};
  juce::TextButton themeGreyButton{"Gris"};
  StyledComboBox themeModeComboBox;
  juce::Label accentHueLabel;
  StyledComboBox accentHueComboBox;
  std::array<juce::Rectangle<int>, 8> themeSwatchBounds{};
  // 0.6.8: horizontal theme grading faders, centred at zero.
  juce::Label saturationLabel;
  juce::Label contrastLabel;
  juce::Label brightnessLabel;
  juce::Slider saturationSlider;
  juce::Slider contrastSlider;
  juce::Slider brightnessSlider;

  // Shortcuts
  std::unique_ptr<SettingsShortcuts> shortcutsComponent;

  // Debug
  juce::Label gameChunksDebugLabel;
  juce::ToggleButton segmentsDebugToggle;
  juce::Label gameValuesDebugLabel;
  juce::ToggleButton gameValuesDebugToggle;
  juce::Label noteFramesDebugLabel;
  juce::ToggleButton noteFramesDebugToggle;
  juce::Label uvInterpolationDebugLabel;
  juce::ToggleButton uvInterpolationDebugToggle;
  juce::Label actualF0DebugLabel;
  juce::ToggleButton actualF0DebugToggle;
  juce::Label cleanedF0DebugLabel;
  juce::ToggleButton cleanedF0DebugToggle;
  juce::Label vocoderF0DebugLabel;
  juce::ToggleButton vocoderF0DebugToggle;

  // About
  juce::Label aboutTitleLabel;
  juce::Label aboutTextLabel;

  // Standalone audio hardware (shown inside Motor).
  juce::Label audioDeviceTypeLabel;
  StyledComboBox audioDeviceTypeComboBox;
  juce::Array<juce::AudioIODeviceType *> audioDeviceTypeOrder;
  juce::Label audioOutputLabel;
  StyledComboBox audioOutputComboBox;
  juce::Label sampleRateLabel;
  StyledComboBox sampleRateComboBox;
  juce::Label bufferSizeLabel;
  StyledComboBox bufferSizeComboBox;
  juce::Label outputChannelsLabel;
  StyledComboBox outputChannelsComboBox;
  juce::String preferredAudioOutputDevice;

  juce::String currentDevice = "CPU";
  bool followSystemAudioOutput = true;
  bool isRefreshingAudioControls = false;
  bool hasLoadedSettings = false;
  int gpuDeviceId = 0;
  juce::String lastConfirmedDevice = "CPU";
  int lastConfirmedGpuDeviceId = 0;
  PitchDetectorType pitchDetectorType = PitchDetectorType::FCPE;
  bool selectionAuditionEnabled = false;
  bool notationSolfege = false;
  bool pianoKeyAuditionEnabled = true;
  int referencePitchHz = 440;
  int defaultGridDivision = 4;
  int themeMode = 0;
  int accentHue = 0;
  int themeSaturation = 0;
  int themeContrast = 0;
  int themeBrightness = 0;
  bool showSegmentsDebug = false;
  bool showGameValuesDebug = false;
  bool showNoteFramesDebug = false;
  bool showUvInterpolationDebug = false;
  bool showActualF0Debug = false;
  bool showCleanedF0Debug = false;
  bool showVocoderF0Debug = false;
  SettingsTab activeTab = SettingsTab::General;

  juce::Rectangle<int> cardBounds;
  juce::Rectangle<int> tabListBounds;
  float cornerRadius = 10.0f;

  LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SettingsComponent)
};
