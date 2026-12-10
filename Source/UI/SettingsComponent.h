#pragma once

#include "../Audio/PitchDetectorType.h"
#include "../JuceHeader.h"
#include "../Utils/Core/Constants.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/Settings/SettingsManager.h"
#include "StyledComponents.h"
#include <functional>

enum class Language; // Forward declaration

/**
 * Settings dialog for application configuration.
 * Includes device selection for ONNX inference.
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

  // ComboBox::Listener
  void comboBoxChanged(juce::ComboBox *comboBox) override;

  // ChangeListener
  void changeListenerCallback(juce::ChangeBroadcaster *source) override;

  // Timer
  void timerCallback() override;

  // Get current settings
  juce::String getSelectedDevice() const { return currentDevice; }
  int getGPUDeviceId() const { return gpuDeviceId; }
  PitchDetectorType getPitchDetectorType() const { return pitchDetectorType; }
  // 0.5.9 (D-500): la fila Idioma vive en General; estas pastillas permiten
  // comprobar el control sin ratón.
  juce::ComboBox &getLanguageComboBox() { return languageComboBox; }
  bool hasLanguageControl() const { return languageComboBox.isVisible(); }
  juce::String getSelectedLanguageCode() const { return selectedLanguageCode; }
  void applyLanguageSelection(const juce::String &languageCode);

  // Plugin mode (disables audio device settings)
  bool isPluginMode() const { return pluginMode; }

  // Callbacks
  std::function<void()> onSettingsChanged;
  std::function<void(PitchDetectorType)> onPitchDetectorChanged;
  // 0.4.0 (V2): selection preview switch, applied live by the editor.
  std::function<void(bool)> onSelectionAuditionChanged;
  std::function<void(bool)> onShowSegmentsDebugChanged;
  std::function<void(bool)> onShowGameValuesDebugChanged;
  std::function<void(bool)> onShowNoteFramesDebugChanged;
  std::function<void(bool)> onShowUvInterpolationDebugChanged;
  std::function<void(bool)> onShowActualF0DebugChanged;
  std::function<void(bool)> onShowCleanedF0DebugChanged;
  std::function<void(bool)> onShowVocoderF0DebugChanged;
  std::function<bool()> canChangeDevice;

  // Load/save settings
  void loadSettings();
  void saveSettings();

  // Re-applies every string this dialog owns after a language change.
  void refreshLocalisedText();

  // Get available execution providers
  static juce::StringArray getAvailableDevices();

  // V2 0.2.x (D-420): the dialog never lays out below these sizes; the overlay
  // scrolls instead of shrinking the content past them.
  static constexpr int kGeneralMinimumWidth = 600;
  static constexpr int kGeneralMinimumHeight = 540;
  static constexpr int kAudioMinimumWidth = 780;
  static constexpr int kAudioMinimumHeight = 720;

  struct ContentSize {
    int width = 0;
    int height = 0;
  };

  ContentSize getMinimumContentSize() const;
  ContentSize getPreferredContentSize() const;

  /// Height the current info text needs at the label's real width.
  int getInfoTextRequiredHeight() const;
  /// Wrapped height of any text at the given width, used by the layout and the
  /// layout test (the DirectML help must fit whole, not just the current one).
  static int measureWrappedTextHeight(const juce::String &text,
                                      const juce::Font &font, int width);

  juce::String getInfoText() const { return infoLabel.getText(); }
  juce::Rectangle<int> getInfoLabelBounds() const { return infoLabel.getBounds(); }

private:
  class SettingsLookAndFeel : public DarkLookAndFeel
  {
  public:
    juce::Font getTextButtonFont(juce::TextButton &, int) override
    {
      return AppFont::getFont(15.0f);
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
      auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
      auto fill = backgroundColour;

      if (shouldDrawButtonAsDown)
        fill = fill.brighter(0.08f);
      else if (shouldDrawButtonAsHighlighted)
        fill = fill.brighter(0.04f);

      g.setColour(fill);
      g.fillRoundedRectangle(bounds, 8.0f);

      const bool isActiveTab =
          static_cast<bool>(button.getProperties().getWithDefault("isActiveTab",
                                                                  false));
      g.setColour((isActiveTab ? APP_COLOR_PRIMARY : APP_COLOR_BORDER)
                      .withAlpha(isActiveTab ? 0.62f : 0.75f));
      g.drawRoundedRectangle(bounds, 8.0f, 1.0f);
    }
  };

  enum class SettingsTab
  {
    General,
    Audio
  };

  void updateDeviceList();
  void updateGPUDeviceList(const juce::String &deviceType);
  void updateAudioDeviceTypes();
  void updateAudioOutputDevices(bool force = false);
  void updateSampleRates();
  void updateBufferSizes();
  void applyAudioSettings();
  /// Writes the live device selection (including the serialised device-manager
  /// state) to config.json so it can be restored on the next launch.
  void persistAudioDeviceSettings();
  void syncToSystemOutputIfNeeded();
  void setActiveTab(SettingsTab tab);
  void updateTabButtonStyles();
  void updateTabVisibility();
  bool shouldShowGpuDeviceList() const;
  void rebuildLanguageCombo();
  void setupLanguageRow();
  void refreshLanguageRow();
  void handleLanguageComboChanged();

  bool pluginMode = false;
  juce::AudioDeviceManager *deviceManager = nullptr;
  SettingsManager *settingsManager = nullptr;
  SettingsLookAndFeel settingsLookAndFeel;

  juce::Label titleLabel;
  // 0.5.13 (D-504): version visible para saber que build esta cargado.
  juce::Label versionLabel;

  juce::Label deviceLabel;
  StyledComboBox deviceComboBox;
  juce::Label gpuDeviceLabel;
  StyledComboBox gpuDeviceComboBox;

  juce::Label pitchDetectorLabel;
  StyledComboBox pitchDetectorComboBox;
  juce::Label languageLabel;
  StyledComboBox languageComboBox;
  juce::String selectedLanguageCode;
  juce::Label selectionAuditionLabel;
  juce::ToggleButton selectionAuditionToggle;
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

  juce::Label infoLabel;

  // Audio device settings (standalone mode only)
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
  bool showSegmentsDebug = false;
  bool showGameValuesDebug = false;
  bool showNoteFramesDebug = false;
  bool showUvInterpolationDebug = false;
  bool showActualF0Debug = false;
  bool showCleanedF0Debug = false;
  bool showVocoderF0Debug = false;
  SettingsTab activeTab = SettingsTab::General;
  juce::TextButton generalTabButton;
  juce::TextButton audioTabButton;

  /// Recomputes the info label height from its text at the current width.
  /// Only calls resized() when the required height actually changes.
  void updateInfoTextLayout();

  juce::Rectangle<int> cardBounds;
  juce::Rectangle<int> sidebarBounds;
  juce::Rectangle<int> tabListBounds;
  float cornerRadius = 10.0f;

  // Declared last so it is torn down before the components it refreshes.
  LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SettingsComponent)
};
