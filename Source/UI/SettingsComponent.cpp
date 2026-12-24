#include "SettingsComponent.h"
#include "GpuDeviceList.h"
#include "SettingsShortcuts.h"
#include "../Domain/NoteNaming.h"
#include "../Models/Project.h"
#include "../Utils/Core/OnnxRuntime.h"
#include "../Utils/Core/Constants.h"
#include "../Utils/UI/Theme.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/Core/PlatformPaths.h"
#include "Components/AppFont.h"

#include <cmath>

#ifdef HAVE_ONNXRUNTIME
#include <onnxruntime_cxx_api.h>
#endif

namespace
{
constexpr int kFollowSystemOutputId = 1;

juce::String resolveDefaultOutputDeviceName(juce::AudioDeviceManager *deviceManager)
{
  if (deviceManager == nullptr)
    return {};
  auto *currentType = deviceManager->getCurrentDeviceTypeObject();
  if (currentType == nullptr)
    return {};
  auto devices = currentType->getDeviceNames(false);
  const int defaultIndex = currentType->getDefaultDeviceIndex(false);
  if (juce::isPositiveAndBelow(defaultIndex, devices.size()))
    return devices[defaultIndex];
  return devices.size() > 0 ? devices[0] : juce::String();
}

juce::String localisedOr(const char *key, const char *fallback)
{
  const auto text = TR(key);
  return text.isEmpty() || text == key ? juce::String::fromUTF8(fallback) : text;
}
} // namespace

SettingsComponent::SettingsComponent(
    SettingsManager *settingsMgr, juce::AudioDeviceManager *audioDeviceManager)
    : deviceManager(audioDeviceManager),
      pluginMode(audioDeviceManager == nullptr), settingsManager(settingsMgr)
{
  setOpaque(false);
  setBufferedToImage(true);
  setWantsKeyboardFocus(true);

  {
#ifdef TUNEX_VERSION_STRING
    const juce::String versionText = juce::String("TuneX v") + TUNEX_VERSION_STRING;
#else
    const juce::String versionText = "TuneX";
#endif
    versionLabel.setText(versionText, juce::dontSendNotification);
    versionLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
    versionLabel.setFont(AppFont::getFont(12.0f));
    versionLabel.setJustificationType(juce::Justification::centredRight);
    // 0.6.6: the version belongs to Acerca de only, never to every header.
    versionLabel.setVisible(false);
  }

  titleLabel.setFont(AppFont::getBoldFont(20.0f));
  titleLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
  addAndMakeVisible(titleLabel);

  for (int i = 0; i < kTabCount; ++i)
  {
    auto &button = tabButtons[static_cast<size_t>(i)];
    button.setClickingTogglesState(false);
    button.setWantsKeyboardFocus(false);
    button.setMouseCursor(juce::MouseCursor::PointingHandCursor);
    button.setLookAndFeel(&settingsLookAndFeel);
    button.onClick = [this, i]
    { setActiveTab(static_cast<SettingsTab>(i)); };
    addAndMakeVisible(button);
  }

  // General: language, note spelling, piano keys and selection audition.
  setupLanguageRow();
  notationLabel.setText(localisedOr("settings.notation", "Cifrado"), juce::dontSendNotification);
  configureRowLabel(notationLabel);
  addAndMakeVisible(notationLabel);
  notationComboBox.addItem(localisedOr("settings.notation_anglo", "Cifrado Americano"), 1);
  notationComboBox.addItem(localisedOr("settings.notation_solfege", "Cifrado latino"), 2);
  notationComboBox.addListener(this);
  notationComboBox.applyStyle();
  addAndMakeVisible(notationComboBox);

  pianoKeyAuditionLabel.setText(localisedOr("settings.piano_key_audition", "Escuchar notas del piano"),
                                juce::dontSendNotification);
  configureRowLabel(pianoKeyAuditionLabel);
  addAndMakeVisible(pianoKeyAuditionLabel);
  pianoKeyAuditionToggle.setButtonText("");
  pianoKeyAuditionToggle.setClickingTogglesState(true);
  pianoKeyAuditionToggle.onClick = [this]
  {
    pianoKeyAuditionEnabled = pianoKeyAuditionToggle.getToggleState();
    if (settingsManager)
    {
      settingsManager->setPianoKeyAuditionEnabled(pianoKeyAuditionEnabled);
      settingsManager->saveConfig();
    }
    if (onPianoKeyAuditionChanged)
      onPianoKeyAuditionChanged(pianoKeyAuditionEnabled);
  };
  addAndMakeVisible(pianoKeyAuditionToggle);

  selectionAuditionLabel.setText(TR("settings.selection_audition"), juce::dontSendNotification);
  configureRowLabel(selectionAuditionLabel);
  addAndMakeVisible(selectionAuditionLabel);
  selectionAuditionToggle.setButtonText("");
  selectionAuditionToggle.setClickingTogglesState(true);
  selectionAuditionToggle.onClick = [this]
  {
    selectionAuditionEnabled = selectionAuditionToggle.getToggleState();
    if (settingsManager)
    {
      settingsManager->setSelectionAuditionEnabled(selectionAuditionEnabled);
      settingsManager->saveConfig();
    }
    if (onSelectionAuditionChanged)
      onSelectionAuditionChanged(selectionAuditionEnabled);
  };
  addAndMakeVisible(selectionAuditionToggle);

  // Engine / Motor.
  deviceLabel.setText(TR("settings.device"), juce::dontSendNotification);
  configureRowLabel(deviceLabel);
  addAndMakeVisible(deviceLabel);
  deviceComboBox.addListener(this);
  deviceComboBox.applyStyle();
  addAndMakeVisible(deviceComboBox);

  gpuDeviceLabel.setText(TR("settings.gpu_device"), juce::dontSendNotification);
  configureRowLabel(gpuDeviceLabel);
  addAndMakeVisible(gpuDeviceLabel);
  gpuDeviceComboBox.addListener(this);
  gpuDeviceComboBox.applyStyle();
  addAndMakeVisible(gpuDeviceComboBox);

  pitchDetectorLabel.setText(TR("settings.pitch_detector"), juce::dontSendNotification);
  configureRowLabel(pitchDetectorLabel);
  addAndMakeVisible(pitchDetectorLabel);
  pitchDetectorComboBox.addItem("RMVPE", 1);
  pitchDetectorComboBox.addItem("FCPE", 2);
  pitchDetectorComboBox.setSelectedId(2, juce::dontSendNotification);
  pitchDetectorComboBox.addListener(this);
  pitchDetectorComboBox.applyStyle();
  addAndMakeVisible(pitchDetectorComboBox);

  referencePitchLabel.setText(localisedOr("settings.reference_pitch", "Afinacion de referencia (La4)"),
                              juce::dontSendNotification);
  configureRowLabel(referencePitchLabel);
  addAndMakeVisible(referencePitchLabel);
  referencePitchEditor.setMultiLine(false);
  referencePitchEditor.setReturnKeyStartsNewLine(false);
  referencePitchEditor.setSelectAllWhenFocused(true);
  referencePitchEditor.setInputRestrictions(4, "0123456789");
  referencePitchEditor.setFont(AppFont::getFont(15.0f));
  referencePitchEditor.setJustification(juce::Justification::centredLeft);
  referencePitchEditor.setIndents(8, 0);
  referencePitchEditor.onReturnKey = [this] { commitReferencePitch(); };
  referencePitchEditor.onFocusLost = [this] { commitReferencePitch(); };
  styleReferencePitchEditor();
  addAndMakeVisible(referencePitchEditor);
  referencePitchUnit.setText("Hz", juce::dontSendNotification);
  referencePitchUnit.setFont(AppFont::getFont(13.0f));
  referencePitchUnit.setJustificationType(juce::Justification::centredRight);
  referencePitchUnit.setInterceptsMouseClicks(false, false);
  referencePitchUnit.setColour(juce::Label::backgroundColourId,
                               juce::Colours::transparentBlack);
  addAndMakeVisible(referencePitchUnit);

  defaultGridLabel.setText(localisedOr("settings.default_grid", "Grilla por defecto"),
                           juce::dontSendNotification);
  configureRowLabel(defaultGridLabel);
  addAndMakeVisible(defaultGridLabel);
  static const TimelineGridDivision defaultGrids[] = {
      TimelineGridDivision::Whole,
      TimelineGridDivision::Half,
      TimelineGridDivision::HalfTriplet,
      TimelineGridDivision::Quarter,
      TimelineGridDivision::QuarterTriplet,
      TimelineGridDivision::Eighth,
      TimelineGridDivision::EighthTriplet,
      TimelineGridDivision::Sixteenth,
      TimelineGridDivision::SixteenthTriplet,
      TimelineGridDivision::ThirtySecond,
      TimelineGridDivision::ThirtySecondTriplet};
  for (const auto division : defaultGrids)
    defaultGridComboBox.addItem(timelineGridDivisionLabel(division),
                                static_cast<int>(division));
  defaultGridComboBox.setSelectedId(static_cast<int>(TimelineGridDivision::Quarter),
                                    juce::dontSendNotification);
  defaultGridComboBox.addListener(this);
  defaultGridComboBox.applyStyle();
  addAndMakeVisible(defaultGridComboBox);

  infoLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
  infoLabel.setFont(AppFont::getFont(14.0f));
  infoLabel.setJustificationType(juce::Justification::topLeft);
  addAndMakeVisible(infoLabel);
  infoLabel.setVisible(false);

  // Themes (0.6.5 / D-531): two clear mode buttons and eight swatches that
  // select the accent directly. No drop-down is shown for the accent; the
  // hidden combo boxes keep the existing model/automation API.
  themeModeLabel.setText(localisedOr("settings.theme_mode", "Tema"), juce::dontSendNotification);
  configureRowLabel(themeModeLabel);
  addAndMakeVisible(themeModeLabel);
  for (auto *button : {&themeDarkButton, &themeLightButton, &themeGreyButton})
  {
    button->setClickingTogglesState(false);
    button->setWantsKeyboardFocus(false);
    button->setMouseCursor(juce::MouseCursor::PointingHandCursor);
    button->setLookAndFeel(&settingsLookAndFeel);
    button->getProperties().set("isColourSwatch", true);
    addAndMakeVisible(*button);
  }
  themeDarkButton.onClick = [this] { setThemeSelection(0, accentHue); };
  themeLightButton.onClick = [this] { setThemeSelection(1, accentHue); };
  themeGreyButton.onClick = [this] { setThemeSelection(2, accentHue); };

  themeModeComboBox.addItem(localisedOr("settings.theme_dark", "Oscuro"), 1);
  themeModeComboBox.addItem(localisedOr("settings.theme_light", "Claro"), 2);
  themeModeComboBox.addItem(localisedOr("settings.theme_gray", "Gris"), 3);
  themeModeComboBox.addListener(this);
  themeModeComboBox.applyStyle();
  addChildComponent(themeModeComboBox);

  accentHueLabel.setText(localisedOr("settings.accent_hue", "Color de acento"), juce::dontSendNotification);
  configureRowLabel(accentHueLabel);
  addAndMakeVisible(accentHueLabel);
  for (int slot = 0; slot < APP_ACCENT_COUNT; ++slot)
  {
    const int hue = accentHueForDisplaySlot(slot);
    static const char *hueKeys[] = {
        "hue.azul", "hue.naranja", "hue.violeta", "hue.rosa",
        "hue.verde", "hue.rojo", "hue.gris", "hue.amarillo"};
    static const char *hueFallbacks[] = {
        "Azul", "Naranja", "Violeta", "Rosa", "Verde", "Rojo", "Gris", "Dorado"};
    accentHueComboBox.addItem(localisedOr(hueKeys[hue], hueFallbacks[hue]),
                              hue + 1);
  }
  accentHueComboBox.addListener(this);
  accentHueComboBox.applyStyle();
  addChildComponent(accentHueComboBox);
  accentHueComboBox.setVisible(false);
  themeModeComboBox.setVisible(false);
  setupThemeAdjustmentControls();

  // Shortcuts.
  shortcutsComponent = std::make_unique<SettingsShortcuts>(settingsManager);
  addChildComponent(*shortcutsComponent);

  // Debug.
  configureRowLabel(gameChunksDebugLabel);
  addAndMakeVisible(gameChunksDebugLabel);
  segmentsDebugToggle.setButtonText("");
  segmentsDebugToggle.setClickingTogglesState(true);
  segmentsDebugToggle.onClick = [this]
  {
    showSegmentsDebug = segmentsDebugToggle.getToggleState();
    if (settingsManager)
    {
      settingsManager->setShowSegmentsDebug(showSegmentsDebug);
      settingsManager->saveConfig();
    }
    if (onShowSegmentsDebugChanged)
      onShowSegmentsDebugChanged(showSegmentsDebug);
  };
  addAndMakeVisible(segmentsDebugToggle);

  configureRowLabel(gameValuesDebugLabel);
  addAndMakeVisible(gameValuesDebugLabel);
  gameValuesDebugToggle.setButtonText("");
  gameValuesDebugToggle.setClickingTogglesState(true);
  gameValuesDebugToggle.onClick = [this]
  {
    showGameValuesDebug = gameValuesDebugToggle.getToggleState();
    if (settingsManager)
    {
      settingsManager->setShowGameValuesDebug(showGameValuesDebug);
      settingsManager->saveConfig();
    }
    if (onShowGameValuesDebugChanged)
      onShowGameValuesDebugChanged(showGameValuesDebug);
  };
  addAndMakeVisible(gameValuesDebugToggle);

  configureRowLabel(noteFramesDebugLabel);
  addAndMakeVisible(noteFramesDebugLabel);
  noteFramesDebugToggle.setButtonText("");
  noteFramesDebugToggle.setClickingTogglesState(true);
  noteFramesDebugToggle.onClick = [this]
  {
    showNoteFramesDebug = noteFramesDebugToggle.getToggleState();
    if (settingsManager)
    {
      settingsManager->setShowNoteFramesDebug(showNoteFramesDebug);
      settingsManager->saveConfig();
    }
    if (onShowNoteFramesDebugChanged)
      onShowNoteFramesDebugChanged(showNoteFramesDebug);
  };
  addAndMakeVisible(noteFramesDebugToggle);

  configureRowLabel(uvInterpolationDebugLabel);
  addAndMakeVisible(uvInterpolationDebugLabel);
  uvInterpolationDebugToggle.setButtonText("");
  uvInterpolationDebugToggle.setClickingTogglesState(true);
  uvInterpolationDebugToggle.onClick = [this]
  {
    showUvInterpolationDebug = uvInterpolationDebugToggle.getToggleState();
    if (settingsManager)
    {
      settingsManager->setShowUvInterpolationDebug(showUvInterpolationDebug);
      settingsManager->saveConfig();
    }
    if (onShowUvInterpolationDebugChanged)
      onShowUvInterpolationDebugChanged(showUvInterpolationDebug);
  };
  addAndMakeVisible(uvInterpolationDebugToggle);

  configureRowLabel(actualF0DebugLabel);
  addAndMakeVisible(actualF0DebugLabel);
  actualF0DebugToggle.setButtonText("");
  actualF0DebugToggle.setClickingTogglesState(true);
  actualF0DebugToggle.onClick = [this]
  {
    showActualF0Debug = actualF0DebugToggle.getToggleState();
    if (settingsManager)
    {
      settingsManager->setShowActualF0Debug(showActualF0Debug);
      settingsManager->saveConfig();
    }
    if (onShowActualF0DebugChanged)
      onShowActualF0DebugChanged(showActualF0Debug);
  };
  addAndMakeVisible(actualF0DebugToggle);

  configureRowLabel(cleanedF0DebugLabel);
  addAndMakeVisible(cleanedF0DebugLabel);
  cleanedF0DebugToggle.setButtonText("");
  cleanedF0DebugToggle.setClickingTogglesState(true);
  cleanedF0DebugToggle.onClick = [this]
  {
    showCleanedF0Debug = cleanedF0DebugToggle.getToggleState();
    if (settingsManager)
    {
      settingsManager->setShowCleanedF0Debug(showCleanedF0Debug);
      settingsManager->saveConfig();
    }
    if (onShowCleanedF0DebugChanged)
      onShowCleanedF0DebugChanged(showCleanedF0Debug);
  };
  addAndMakeVisible(cleanedF0DebugToggle);

  configureRowLabel(vocoderF0DebugLabel);
  addAndMakeVisible(vocoderF0DebugLabel);
  vocoderF0DebugToggle.setButtonText("");
  vocoderF0DebugToggle.setClickingTogglesState(true);
  vocoderF0DebugToggle.onClick = [this]
  {
    showVocoderF0Debug = vocoderF0DebugToggle.getToggleState();
    if (settingsManager)
    {
      settingsManager->setShowVocoderF0Debug(showVocoderF0Debug);
      settingsManager->saveConfig();
    }
    if (onShowVocoderF0DebugChanged)
      onShowVocoderF0DebugChanged(showVocoderF0Debug);
  };
  addAndMakeVisible(vocoderF0DebugToggle);

  // About.
  aboutTitleLabel.setFont(AppFont::getBoldFont(18.0f));
  aboutTitleLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
  addChildComponent(aboutTitleLabel);
  aboutTextLabel.setFont(AppFont::getFont(14.5f));
  aboutTextLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
  aboutTextLabel.setJustificationType(juce::Justification::topLeft);
  addChildComponent(aboutTextLabel);

  // Standalone audio hardware, shown inside Motor.
  if (!pluginMode && deviceManager != nullptr)
  {
    deviceManager->addChangeListener(this);
    startTimerHz(1);

    configureRowLabel(audioDeviceTypeLabel);
    addAndMakeVisible(audioDeviceTypeLabel);
    audioDeviceTypeComboBox.addListener(this);
    audioDeviceTypeComboBox.applyStyle();
    addAndMakeVisible(audioDeviceTypeComboBox);

    configureRowLabel(audioOutputLabel);
    addAndMakeVisible(audioOutputLabel);
    audioOutputComboBox.addListener(this);
    audioOutputComboBox.applyStyle();
    addAndMakeVisible(audioOutputComboBox);

    configureRowLabel(sampleRateLabel);
    addAndMakeVisible(sampleRateLabel);
    sampleRateComboBox.addListener(this);
    sampleRateComboBox.applyStyle();
    addAndMakeVisible(sampleRateComboBox);

    configureRowLabel(bufferSizeLabel);
    addAndMakeVisible(bufferSizeLabel);
    bufferSizeComboBox.addListener(this);
    bufferSizeComboBox.applyStyle();
    addAndMakeVisible(bufferSizeComboBox);

    configureRowLabel(outputChannelsLabel);
    addAndMakeVisible(outputChannelsLabel);
    outputChannelsComboBox.addItem(TR("settings.mono"), 1);
    outputChannelsComboBox.addItem(TR("settings.stereo"), 2);
    outputChannelsComboBox.setSelectedId(2, juce::dontSendNotification);
    outputChannelsComboBox.addListener(this);
    outputChannelsComboBox.applyStyle();
    addAndMakeVisible(outputChannelsComboBox);
    updateAudioDeviceTypes();
  }

  activeTab = SettingsTab::General;
  settingsLookAndFeel.refreshThemeColors();
  loadSettings();
  updateDeviceList();
  updateTabButtonStyles();
  updateTabVisibility();
  refreshLocalisedText();
  setSize(getPreferredContentSize().width, getPreferredContentSize().height);
}

SettingsComponent::~SettingsComponent()
{
  stopTimer();
  if (!pluginMode && deviceManager != nullptr)
    deviceManager->removeChangeListener(this);
  for (auto &button : tabButtons)
    button.setLookAndFeel(nullptr);
  for (auto *button : {&themeDarkButton, &themeLightButton, &themeGreyButton})
    button->setLookAndFeel(nullptr);
  for (auto *slider : {&saturationSlider, &contrastSlider, &brightnessSlider})
    slider->setLookAndFeel(nullptr);
  for (auto *combo : {&deviceComboBox, &gpuDeviceComboBox, &pitchDetectorComboBox,
                      &defaultGridComboBox,
                      &themeModeComboBox, &accentHueComboBox,
                      &languageComboBox, &notationComboBox,
                      &audioDeviceTypeComboBox, &audioOutputComboBox,
                      &sampleRateComboBox, &bufferSizeComboBox,
                      &outputChannelsComboBox})
    combo->setLookAndFeel(nullptr);
}

void SettingsComponent::configureRowLabel(juce::Label &label)
{
  label.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
  label.setFont(AppFont::getFont(15.0f));
  label.setJustificationType(juce::Justification::centredLeft);
}

void SettingsComponent::applyTheme()
{
  // 0.6.5 (D-531): refresh every explicit colour, not just the global paint
  // palette; otherwise labels/combos keep the previous theme's white/black.
  settingsLookAndFeel.refreshThemeColors();
  titleLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
  for (auto *label : {&languageLabel, &notationLabel, &pianoKeyAuditionLabel,
                      &selectionAuditionLabel, &deviceLabel, &gpuDeviceLabel,
                      &pitchDetectorLabel, &referencePitchLabel,
                      &defaultGridLabel, &themeModeLabel, &accentHueLabel,
                      &saturationLabel, &contrastLabel, &brightnessLabel,
                      &gameChunksDebugLabel, &gameValuesDebugLabel,
                      &noteFramesDebugLabel, &uvInterpolationDebugLabel,
                      &actualF0DebugLabel, &cleanedF0DebugLabel,
                      &vocoderF0DebugLabel, &audioDeviceTypeLabel,
                      &audioOutputLabel, &sampleRateLabel, &bufferSizeLabel,
                      &outputChannelsLabel})
    if (label != nullptr)
      label->setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
  infoLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
  aboutTitleLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
  aboutTextLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
  for (auto *combo : {&deviceComboBox, &gpuDeviceComboBox, &pitchDetectorComboBox,
                      &defaultGridComboBox,
                      &themeModeComboBox, &accentHueComboBox,
                      &languageComboBox, &notationComboBox,
                      &audioDeviceTypeComboBox, &audioOutputComboBox,
                      &sampleRateComboBox, &bufferSizeComboBox,
                      &outputChannelsComboBox})
    combo->applyStyle();
  styleReferencePitchEditor();
  referencePitchUnit.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
  refreshThemeSliderColours();
  updateTabButtonStyles();
  updateThemeButtonStyles();
  if (shortcutsComponent != nullptr)
    shortcutsComponent->refreshTheme();
  repaint();
}

void SettingsComponent::styleReferencePitchEditor()
{
  referencePitchEditor.setColour(juce::TextEditor::backgroundColourId,
                                 APP_COLOR_SURFACE_RAISED);
  referencePitchEditor.setColour(juce::TextEditor::textColourId,
                                 APP_COLOR_TEXT_PRIMARY);
  referencePitchEditor.setColour(juce::TextEditor::outlineColourId,
                                 APP_COLOR_BORDER);
  referencePitchEditor.setColour(juce::TextEditor::focusedOutlineColourId,
                                 APP_COLOR_PRIMARY);
  referencePitchEditor.setColour(juce::CaretComponent::caretColourId,
                                 APP_COLOR_PRIMARY);
  referencePitchEditor.setColour(juce::TextEditor::highlightColourId,
                                 APP_COLOR_PRIMARY.withAlpha(0.28f));
  referencePitchEditor.setColour(juce::TextEditor::highlightedTextColourId,
                                 APP_COLOR_TEXT_PRIMARY);
  // TextEditor stores a colour per glyph; refresh it so a theme change (or a
  // setText before the theme was known) never leaves invisible old ink.
  referencePitchEditor.applyColourToAllText(APP_COLOR_TEXT_PRIMARY, true);
}

bool SettingsComponent::commitReferencePitch()
{
  const auto raw = referencePitchEditor.getText().trim();
  bool digitsOnly = raw.isNotEmpty();
  for (int i = 0; i < raw.length(); ++i)
    if (raw[i] < '0' || raw[i] > '9')
      digitsOnly = false;
  const int value = digitsOnly ? raw.getIntValue() : -1;
  if (!digitsOnly || value < 420 || value > 450)
  {
    referencePitchEditor.setText(juce::String(referencePitchHz),
                                 juce::dontSendNotification);
    return false;
  }
  const bool changed = value != referencePitchHz;
  referencePitchHz = value;
  referencePitchEditor.setText(juce::String(referencePitchHz),
                               juce::dontSendNotification);
  if (settingsManager)
  {
    settingsManager->setPitchReferenceHz(value);
    settingsManager->saveConfig();
  }
  if (changed && onReferencePitchChanged)
    onReferencePitchChanged(value);
  return true;
}

void SettingsComponent::updateThemeButtonStyles()
{
  // 0.6.6: the two mode choices are solid rounded rectangles with the colour
  // they represent, not grey buttons with a tint. The text contrast follows
  // the swatch so both modes stay legible in either active theme.
  const auto style = [](juce::TextButton &button, bool active,
                        juce::Colour fill)
  {
    button.setColour(juce::TextButton::buttonColourId, fill);
    button.setColour(juce::TextButton::buttonOnColourId, fill);
    button.setColour(juce::TextButton::textColourOffId,
                     juce::Colours::transparentBlack);
    button.setColour(juce::TextButton::textColourOnId,
                     juce::Colours::transparentBlack);
    button.setButtonText({});
    button.getProperties().set("isColourSwatch", true);
    button.getProperties().set("isSwatchActive", active);
    button.repaint();
  };
  style(themeDarkButton, themeMode == 0,
        adjustThemeColour(juce::Colour(0xFF1B1B1Bu), themeSaturation,
                          themeContrast, themeBrightness));
  style(themeLightButton, themeMode == 1,
        adjustThemeColour(juce::Colour(0xFFECECECu), themeSaturation,
                          themeContrast, themeBrightness));
  style(themeGreyButton, themeMode == 2,
        adjustThemeColour(juce::Colour(0xFF777777u), themeSaturation,
                          themeContrast, themeBrightness));
}

void SettingsComponent::setThemeSelection(int mode, int hue)
{
  themeMode = juce::jlimit(0, 2, mode);
  accentHue = juce::jlimit(0, 7, hue);
  themeModeComboBox.setSelectedId(themeMode + 1, juce::dontSendNotification);
  accentHueComboBox.setSelectedId(accentHue + 1, juce::dontSendNotification);
  if (settingsManager)
  {
    settingsManager->setThemeMode(themeMode);
    settingsManager->setAccentHue(accentHue);
    settingsManager->saveConfig();
  }
  applyUiTheme(themeMode, accentHue, themeSaturation, themeContrast,
               themeBrightness);
  applyTheme();
  if (onThemeChanged)
    onThemeChanged(themeMode, accentHue);
}

void SettingsComponent::mouseDown(const juce::MouseEvent &e)
{
  if (activeTab != SettingsTab::Themes)
    return;
  for (int slot = 0; slot < APP_ACCENT_COUNT; ++slot)
    if (themeSwatchBounds[static_cast<size_t>(slot)]
            .expanded(4, 4)
            .contains(e.getPosition()))
    {
      setThemeSelection(themeMode, accentHueForDisplaySlot(slot));
      return;
    }
}

void SettingsComponent::mouseMove(const juce::MouseEvent &e)
{
  bool overSwatch = false;
  if (activeTab == SettingsTab::Themes)
    for (const auto &bounds : themeSwatchBounds)
      if (bounds.expanded(4, 4).contains(e.getPosition()))
        overSwatch = true;
  setMouseCursor(overSwatch ? juce::MouseCursor::PointingHandCursor
                            : juce::MouseCursor::NormalCursor);
}

void SettingsComponent::changeListenerCallback(juce::ChangeBroadcaster *source)
{
  if (source == deviceManager)
  {
    syncToSystemOutputIfNeeded();
    updateAudioOutputDevices(true);
    persistAudioDeviceSettings();
  }
}

void SettingsComponent::timerCallback()
{
  if (!followSystemAudioOutput || pluginMode || deviceManager == nullptr)
    return;
  syncToSystemOutputIfNeeded();
}

void SettingsComponent::paint(juce::Graphics &g)
{
  juce::Path rounded;
  rounded.addRoundedRectangle(getLocalBounds().toFloat(), cornerRadius);
  g.reduceClipRegion(rounded);

  g.setColour(APP_COLOR_BACKGROUND);
  g.fillRoundedRectangle(getLocalBounds().toFloat(), cornerRadius);

  if (!tabListBounds.isEmpty())
  {
    auto tabCard = tabListBounds.toFloat();
    g.setColour(APP_COLOR_SURFACE_ALT);
    g.fillRoundedRectangle(tabCard, 10.0f);
    g.setColour(APP_COLOR_BORDER.withAlpha(0.55f));
    g.drawRoundedRectangle(tabCard.reduced(0.5f), 10.0f, 0.75f);
  }

  if (!cardBounds.isEmpty())
  {
    auto card = cardBounds.toFloat();
    g.setColour(APP_COLOR_SURFACE);
    g.fillRoundedRectangle(card, 8.0f);
    g.setColour(APP_COLOR_BORDER.withAlpha(0.65f));
    g.drawRoundedRectangle(card.reduced(0.5f), 8.0f, 0.75f);
  }

  // Theme tab: eight accent samples in chromatic display order, textless
  // rectangles with their real colour; the ring marks the persisted hue.
  if (activeTab == SettingsTab::Themes)
  {
    for (int slot = 0; slot < APP_ACCENT_COUNT; ++slot)
    {
      const auto cell = themeSwatchBounds[static_cast<size_t>(slot)];
      if (cell.isEmpty())
        continue;
      const int hue = accentHueForDisplaySlot(slot);
      // 0.6.8: samples are 5:3 landscape rectangles (50x30 px), not near-squares.
      const auto swatch = cell.toFloat();
      g.setColour(accentSwatchColour(hue));
      g.fillRoundedRectangle(swatch, APP_BUTTON_CORNER_RADIUS);
      g.setColour(APP_COLOR_BORDER);
      g.drawRoundedRectangle(swatch.reduced(0.5f), APP_BUTTON_CORNER_RADIUS,
                             1.0f);
      if (hue == accentHue)
      {
        g.setColour(APP_COLOR_TEXT_PRIMARY);
        g.drawRoundedRectangle(swatch.expanded(2.0f),
                               APP_BUTTON_CORNER_RADIUS + 2.0f, 2.2f);
      }
    }
  }
}

void SettingsComponent::resized()
{
  auto bounds = getLocalBounds().reduced(16);

  // 0.6.8: title row first (close X centered above Acerca de), then six tabs.
  auto titleArea = bounds.removeFromTop(30);
  versionLabel.setBounds({});
  titleLabel.setBounds(titleArea.withTrimmedRight(34));
  bounds.removeFromTop(6);

  // Six tabs use the full card width now that the close X sits above the last
  // tab (Acerca de) instead of in a reserved side slot.
  tabListBounds = bounds.removeFromTop(36);
  auto tabArea = tabListBounds.reduced(4, 3);
  const int tabGap = 5;
  const int tabWidth = (tabArea.getWidth() - tabGap * (kTabCount - 1)) / kTabCount;
  for (int i = 0; i < kTabCount; ++i)
  {
    auto area = tabArea.removeFromLeft(i == kTabCount - 1 ? tabArea.getWidth()
                                                         : tabWidth);
    tabButtons[static_cast<size_t>(i)].setBounds(area);
    if (i < kTabCount - 1)
      tabArea.removeFromLeft(tabGap);
  }
  bounds.removeFromTop(8);

  cardBounds = bounds;
  auto content = cardBounds.reduced(16, 12);
  infoLabel.setBounds({});
  shortcutsComponent->setBounds({});
  aboutTitleLabel.setBounds({});
  aboutTextLabel.setBounds({});

  if (activeTab == SettingsTab::Shortcuts)
  {
    shortcutsComponent->setBounds(cardBounds.reduced(8));
    return;
  }
  if (activeTab == SettingsTab::About)
  {
    aboutTitleLabel.setBounds(content.removeFromTop(28));
    content.removeFromTop(8);
    aboutTextLabel.setBounds(content);
    updateAboutTextFont();
    return;
  }
  if (activeTab == SettingsTab::Themes)
  {
    layoutThemeTab(content);
    return;
  }

  layoutRowsForActiveTab(content);
}

void SettingsComponent::layoutThemeTab(juce::Rectangle<int> content)
{
  themeSwatchBounds.fill({});
  // 0.6.8: the two mode samples use the same 50x30 horizontal rectangles as
  // the eight accent samples. Buttons are 58x38 cells with a 4 px pad so the
  // active ring remains inside the clickable area.
  constexpr int swatchWidth = 50;
  constexpr int swatchHeight = 30;
  constexpr int pad = 4;
  constexpr int cellWidth = swatchWidth + pad * 2;
  constexpr int cellHeight = swatchHeight + pad * 2;
  // 0.6.8 revision: mode samples sit below the "Tema" caption, not beside it.
  themeModeLabel.setBounds(content.removeFromTop(26));
  auto modeRow = content.removeFromTop(cellHeight);
  // 0.6.11: the value box (80 px) balances the label column (80 px), so the
  // fader track is centred in the card instead of shifted to the right.
  themeDarkButton.setBounds(modeRow.getX(), modeRow.getY(), cellWidth,
                            cellHeight);
  themeGreyButton.setBounds(modeRow.getX() + cellWidth + 8, modeRow.getY(),
                            cellWidth, cellHeight);
  themeLightButton.setBounds(modeRow.getX() + (cellWidth + 8) * 2,
                             modeRow.getY(), cellWidth, cellHeight);
  content.removeFromTop(12);
  accentHueLabel.setBounds(content.removeFromTop(28));
  content.removeFromTop(4);

  constexpr int gap = 16;
  const int total =
      APP_ACCENT_COUNT * swatchWidth + (APP_ACCENT_COUNT - 1) * gap;
  auto swatchRow = content.removeFromTop(swatchHeight + pad * 2);
  int x = swatchRow.getCentreX() - total / 2;
  for (int slot = 0; slot < APP_ACCENT_COUNT; ++slot)
  {
    themeSwatchBounds[static_cast<size_t>(slot)] =
        juce::Rectangle<int>(x, swatchRow.getY() + pad, swatchWidth,
                             swatchHeight);
    x += swatchWidth + gap;
  }
  content.removeFromTop(16);

  layoutThemeFader(saturationLabel, saturationSlider, content);
  layoutThemeFader(contrastLabel, contrastSlider, content);
  layoutThemeFader(brightnessLabel, brightnessSlider, content);
}

void SettingsComponent::layoutReferencePitchRow(juce::Rectangle<int> &content)
{
  const int rowHeight = 28;
  const int rowGap = 5;
  // 0.6.12: the reference-pitch field has the same width and edges as the
  // combo boxes; the Hz suffix is painted inside the field on its right side.
  const int fieldWidth =
      juce::jlimit(150, 300, juce::jmax(220, content.getWidth() / 3));
  const int labelWidth = juce::jmax(0, content.getWidth() - fieldWidth - 24);
  auto row = content.removeFromTop(rowHeight);
  referencePitchLabel.setBounds(row.removeFromLeft(labelWidth));
  auto field = row.removeFromRight(fieldWidth).reduced(0, 2);
  referencePitchEditor.setBounds(field);
  referencePitchUnit.setBounds(field.withTrimmedRight(8).removeFromRight(22));
  content.removeFromTop(rowGap);
}

void SettingsComponent::layoutRow(juce::Label &label, juce::Component &control,
                                  juce::Rectangle<int> &area)
{
  const int rowHeight = 28;
  const int rowGap = 5;
  // 0.6.8: keep long GPU names readable in the narrower 600 px card.
  const int controlWidth =
      juce::jlimit(150, 300, juce::jmax(220, area.getWidth() / 3));
  const int labelWidth = juce::jmax(0, area.getWidth() - controlWidth - 24);
  auto row = area.removeFromTop(rowHeight);
  label.setBounds(row.removeFromLeft(labelWidth));
  auto controlArea = row.removeFromRight(controlWidth).reduced(0, 2);
  if (dynamic_cast<juce::ToggleButton *>(&control) != nullptr)
  {
    // 0.6.6: switches align to the far right edge, like a settings list,
    // instead of floating at the left edge of a wide control column.
    constexpr int toggleWidth = 44;
    controlArea = controlArea.removeFromRight(toggleWidth);
  }
  control.setBounds(controlArea);
  area.removeFromTop(rowGap);
}

void SettingsComponent::layoutRowsForActiveTab(juce::Rectangle<int> content)
{
  switch (activeTab)
  {
  case SettingsTab::General:
    layoutRow(languageLabel, languageComboBox, content);
    layoutRow(notationLabel, notationComboBox, content);
    layoutRow(pianoKeyAuditionLabel, pianoKeyAuditionToggle, content);
    layoutRow(selectionAuditionLabel, selectionAuditionToggle, content);
    break;
  case SettingsTab::Engine:
    layoutRow(deviceLabel, deviceComboBox, content);
    if (gpuDeviceLabel.isVisible() && gpuDeviceComboBox.isVisible())
      layoutRow(gpuDeviceLabel, gpuDeviceComboBox, content);
    layoutRow(pitchDetectorLabel, pitchDetectorComboBox, content);
    layoutReferencePitchRow(content);
    layoutRow(defaultGridLabel, defaultGridComboBox, content);
    if (!pluginMode && deviceManager != nullptr)
    {
      layoutRow(audioDeviceTypeLabel, audioDeviceTypeComboBox, content);
      layoutRow(audioOutputLabel, audioOutputComboBox, content);
      layoutRow(sampleRateLabel, sampleRateComboBox, content);
      layoutRow(bufferSizeLabel, bufferSizeComboBox, content);
      layoutRow(outputChannelsLabel, outputChannelsComboBox, content);
    }
    content.removeFromTop(4);
    infoLabel.setBounds(content.removeFromTop(
        juce::jmin(content.getHeight(), getInfoTextRequiredHeight())));
    infoLabel.setVisible(!infoLabel.getText().isEmpty());
    break;
  case SettingsTab::Themes:
    layoutRow(themeModeLabel, themeModeComboBox, content);
    layoutRow(accentHueLabel, accentHueComboBox, content);
    break;
  case SettingsTab::Debug:
    layoutRow(gameChunksDebugLabel, segmentsDebugToggle, content);
    layoutRow(gameValuesDebugLabel, gameValuesDebugToggle, content);
    layoutRow(noteFramesDebugLabel, noteFramesDebugToggle, content);
    layoutRow(uvInterpolationDebugLabel, uvInterpolationDebugToggle, content);
    layoutRow(actualF0DebugLabel, actualF0DebugToggle, content);
    layoutRow(cleanedF0DebugLabel, cleanedF0DebugToggle, content);
    layoutRow(vocoderF0DebugLabel, vocoderF0DebugToggle, content);
    break;
  default:
    break;
  }
}

SettingsComponent::ContentSize SettingsComponent::getMinimumContentSize() const
{
  const bool standalone = !pluginMode && deviceManager != nullptr;
  return standalone ? ContentSize{kAudioMinimumWidth, kAudioMinimumHeight}
                    : ContentSize{kGeneralMinimumWidth, kGeneralMinimumHeight};
}

SettingsComponent::ContentSize SettingsComponent::getPreferredContentSize() const
{
  // 0.6.8: a little narrower than 0.6.7 (640->600 plug-in, 700->660 standalone).
  if (!pluginMode && deviceManager != nullptr)
    return {660, 580};
  return {600, 500};
}

void SettingsComponent::comboBoxChanged(juce::ComboBox *comboBox)
{
  if (isRefreshingAudioControls &&
      (comboBox == &audioDeviceTypeComboBox || comboBox == &audioOutputComboBox ||
       comboBox == &sampleRateComboBox || comboBox == &bufferSizeComboBox ||
       comboBox == &outputChannelsComboBox))
    return;

  if (comboBox == &deviceComboBox)
  {
    if (canChangeDevice && !canChangeDevice())
    {
      for (int i = 0; i < deviceComboBox.getNumItems(); ++i)
        if (deviceComboBox.getItemText(i) == lastConfirmedDevice)
        {
          deviceComboBox.setSelectedItemIndex(i, juce::dontSendNotification);
          break;
        }
      currentDevice = lastConfirmedDevice;
      updateGPUDeviceList(currentDevice);
      gpuDeviceComboBox.setSelectedId(lastConfirmedGpuDeviceId + 1,
                                      juce::dontSendNotification);
      infoLabel.setText(TR("settings.device_locked"), juce::dontSendNotification);
      updateTabVisibility();
      updateInfoTextLayout();
      return;
    }
    currentDevice = deviceComboBox.getText();
    if (shouldShowGpuDeviceList())
      updateGPUDeviceList(currentDevice);
    updateTabVisibility();
    saveSettings();
    updateDeviceInfoText();
    if (onSettingsChanged)
      onSettingsChanged();
    lastConfirmedDevice = currentDevice;
    lastConfirmedGpuDeviceId = gpuDeviceId;
  }
  else if (comboBox == &gpuDeviceComboBox)
  {
    if (canChangeDevice && !canChangeDevice())
    {
      gpuDeviceComboBox.setSelectedId(lastConfirmedGpuDeviceId + 1,
                                      juce::dontSendNotification);
      infoLabel.setText(TR("settings.device_locked"), juce::dontSendNotification);
      return;
    }
    gpuDeviceId = gpuDeviceComboBox.getSelectedId() - 1;
    saveSettings();
    if (onSettingsChanged)
      onSettingsChanged();
    lastConfirmedGpuDeviceId = gpuDeviceId;
  }
  else if (comboBox == &languageComboBox)
    handleLanguageComboChanged();
  else if (comboBox == &pitchDetectorComboBox)
  {
    pitchDetectorType = pitchDetectorComboBox.getSelectedId() == 1
                            ? PitchDetectorType::RMVPE
                            : PitchDetectorType::FCPE;
    saveSettings();
    if (onPitchDetectorChanged)
      onPitchDetectorChanged(pitchDetectorType);
  }
  else if (comboBox == &notationComboBox)
  {
    notationSolfege = notationComboBox.getSelectedId() == 2;
    NoteNaming::setSolfege(notationSolfege);
    if (settingsManager)
    {
      settingsManager->setSolfegeNaming(notationSolfege);
      settingsManager->saveConfig();
    }
    if (onNotationChanged)
      onNotationChanged(notationSolfege);
  }
  else if (comboBox == &defaultGridComboBox)
  {
    defaultGridDivision = defaultGridComboBox.getSelectedId();
    if (settingsManager)
    {
      settingsManager->setDefaultGridDivision(defaultGridDivision);
      settingsManager->saveConfig();
    }
    if (onDefaultGridChanged)
      onDefaultGridChanged(defaultGridDivision);
  }
  else if (comboBox == &themeModeComboBox || comboBox == &accentHueComboBox)
  {
    const int requestedMode = comboBox == &themeModeComboBox
                                  ? juce::jlimit(0, 2, themeModeComboBox.getSelectedId() - 1)
                                  : themeMode;
    const int requestedHue =
        juce::jlimit(0, 7, accentHueComboBox.getSelectedId() - 1);
    setThemeSelection(requestedMode, requestedHue);
  }
  else if (comboBox == &audioDeviceTypeComboBox)
  {
    int idx = audioDeviceTypeComboBox.getSelectedId() - 1;
    if (idx >= 0 && idx < audioDeviceTypeOrder.size())
    {
      const auto targetType = audioDeviceTypeOrder.getReference(idx)->getTypeName();
      const auto *currentType = deviceManager->getCurrentDeviceTypeObject();
      if (currentType == nullptr || currentType->getTypeName() != targetType)
        deviceManager->setCurrentAudioDeviceType(targetType, true);
      updateAudioOutputDevices(true);
      persistAudioDeviceSettings();
    }
  }
  else if (comboBox == &audioOutputComboBox)
  {
    followSystemAudioOutput =
        (audioOutputComboBox.getSelectedId() == kFollowSystemOutputId);
    if (!followSystemAudioOutput &&
        audioOutputComboBox.getSelectedId() > kFollowSystemOutputId)
      preferredAudioOutputDevice = audioOutputComboBox.getText();
    applyAudioSettings();
  }
  else if (comboBox == &sampleRateComboBox ||
           comboBox == &bufferSizeComboBox ||
           comboBox == &outputChannelsComboBox)
    applyAudioSettings();
}

bool SettingsComponent::shouldShowGpuDeviceList() const
{
  return currentDevice == "CUDA" || currentDevice == "DirectML";
}

void SettingsComponent::setActiveTab(SettingsTab tab)
{
  if (activeTab == tab)
    return;
  activeTab = tab;
  updateTabButtonStyles();
  updateTabVisibility();
  resized();
  repaint();
  if (onPreferredSizeChanged)
    onPreferredSizeChanged();
}

void SettingsComponent::selectTab(int index)
{
  setActiveTab(static_cast<SettingsTab>(juce::jlimit(0, kTabCount - 1, index)));
}

void SettingsComponent::updateTabButtonStyles()
{
  auto applyStyle = [&](juce::TextButton &button, bool isActive)
  {
    const auto activeBg = APP_COLOR_PRIMARY.withAlpha(0.22f);
    const auto inactiveBg = APP_COLOR_SURFACE_ALT.withAlpha(0.65f);
    const auto activeText = APP_COLOR_TEXT_PRIMARY;
    const auto inactiveText = APP_COLOR_TEXT_MUTED;
    button.setColour(juce::TextButton::buttonColourId, isActive ? activeBg : inactiveBg);
    button.setColour(juce::TextButton::buttonOnColourId, isActive ? activeBg : inactiveBg);
    button.setColour(juce::TextButton::textColourOffId, isActive ? activeText : inactiveText);
    button.setColour(juce::TextButton::textColourOnId, isActive ? activeText : inactiveText);
    button.getProperties().set("isActiveTab", isActive);
  };
  for (int i = 0; i < kTabCount; ++i)
    applyStyle(tabButtons[static_cast<size_t>(i)],
               static_cast<int>(activeTab) == i);
}

void SettingsComponent::updateTabVisibility()
{
  const bool general = activeTab == SettingsTab::General;
  const bool engine = activeTab == SettingsTab::Engine;
  const bool themes = activeTab == SettingsTab::Themes;
  const bool debug = activeTab == SettingsTab::Debug;
  const bool shortcuts = activeTab == SettingsTab::Shortcuts;
  const bool about = activeTab == SettingsTab::About;
  const bool showGpu = engine && shouldShowGpuDeviceList();
  const bool standalone = !pluginMode && deviceManager != nullptr;

  const auto setVisible = [](std::initializer_list<juce::Component *> items,
                             bool visible)
  {
    for (auto *component : items)
      component->setVisible(visible);
  };
  setVisible({&languageLabel, &languageComboBox, &notationLabel,
              &notationComboBox, &pianoKeyAuditionLabel,
              &pianoKeyAuditionToggle, &selectionAuditionLabel,
              &selectionAuditionToggle}, general);
  setVisible({&deviceLabel, &deviceComboBox, &pitchDetectorLabel,
              &pitchDetectorComboBox, &referencePitchLabel,
              &referencePitchEditor, &referencePitchUnit,
              &defaultGridLabel, &defaultGridComboBox, &infoLabel}, engine);
  gpuDeviceLabel.setVisible(showGpu);
  gpuDeviceComboBox.setVisible(showGpu);
  setVisible({&themeModeLabel, &themeDarkButton, &themeLightButton,
              &themeGreyButton, &accentHueLabel, &saturationLabel,
              &saturationSlider, &contrastLabel, &contrastSlider,
              &brightnessLabel, &brightnessSlider}, themes);
  themeModeComboBox.setVisible(false);
  accentHueComboBox.setVisible(false);
  shortcutsComponent->setVisible(shortcuts);
  setVisible({&gameChunksDebugLabel, &segmentsDebugToggle,
              &gameValuesDebugLabel, &gameValuesDebugToggle,
              &noteFramesDebugLabel, &noteFramesDebugToggle,
              &uvInterpolationDebugLabel, &uvInterpolationDebugToggle,
              &actualF0DebugLabel, &actualF0DebugToggle,
              &cleanedF0DebugLabel, &cleanedF0DebugToggle,
              &vocoderF0DebugLabel, &vocoderF0DebugToggle}, debug);
  aboutTitleLabel.setVisible(about);
  aboutTextLabel.setVisible(about);
  setVisible({&audioDeviceTypeLabel, &audioDeviceTypeComboBox,
              &audioOutputLabel, &audioOutputComboBox, &sampleRateLabel,
              &sampleRateComboBox, &bufferSizeLabel, &bufferSizeComboBox,
              &outputChannelsLabel, &outputChannelsComboBox},
             engine && standalone);
}

void SettingsComponent::updateDeviceList()
{
  deviceComboBox.clear(juce::dontSendNotification);
  const auto devices = getAvailableDevices();
  int selectedId = 0;
  for (int i = 0; i < devices.size(); ++i)
  {
    deviceComboBox.addItem(devices[i], i + 1);
    if (devices[i] == currentDevice)
      selectedId = i + 1;
  }
  if (selectedId == 0 && devices.size() > 0)
  {
    selectedId = 1;
    currentDevice = devices[0];
  }
  deviceComboBox.setSelectedId(selectedId, juce::dontSendNotification);
  if (shouldShowGpuDeviceList())
    updateGPUDeviceList(currentDevice);
  updateTabVisibility();
  resized();
}

void SettingsComponent::updateGPUDeviceList(const juce::String &deviceType)
{
  gpuDeviceComboBox.clear(juce::dontSendNotification);
  const auto names = GpuDeviceList::getDeviceNames(deviceType);
  for (int i = 0; i < names.size(); ++i)
    gpuDeviceComboBox.addItem(names[i], i + 1);
  if (gpuDeviceComboBox.getNumItems() > 0)
  {
    const int wanted = juce::jlimit(0, gpuDeviceComboBox.getNumItems() - 1, gpuDeviceId);
    gpuDeviceComboBox.setSelectedId(wanted + 1, juce::dontSendNotification);
  }
  gpuDeviceLabel.setVisible(activeTab == SettingsTab::Engine &&
                            shouldShowGpuDeviceList());
  gpuDeviceComboBox.setVisible(activeTab == SettingsTab::Engine &&
                               shouldShowGpuDeviceList());
}

void SettingsComponent::setCommandManager(juce::ApplicationCommandManager *manager)
{
  if (shortcutsComponent != nullptr)
    shortcutsComponent->setCommandManager(manager);
}

bool SettingsComponent::isCapturingShortcut() const
{
  return shortcutsComponent != nullptr && shortcutsComponent->isCapturing();
}

bool SettingsComponent::keyPressed(const juce::KeyPress &key)
{
  if (shortcutsComponent != nullptr && shortcutsComponent->keyPressed(key))
    return true;
  return false;
}

void SettingsComponent::updateAboutText()
{
#ifdef TUNEX_VERSION_STRING
  const juce::String version = TUNEX_VERSION_STRING;
#else
  const juce::String version = "0.6.12";
#endif
  aboutTitleLabel.setText("TuneX v" + version, juce::dontSendNotification);
  aboutTextLabel.setText(
      localisedOr("settings.about_lineage",
                  "TuneX es un editor gratuito y de código abierto para afinar y "
                  "ajustar el tiempo de grabaciones monofónicas, como una voz o un "
                  "instrumento que toca una nota a la vez. Permite corregir la "
                  "afinación de cada nota, mover y cambiar su duración y dibujar a "
                  "mano la curva de afinación. Las guías MIDI sirven como referencia "
                  "durante la edición. En aplicaciones de audio compatibles con ARA2, "
                  "estos ajustes se aplican directamente en el proyecto.\n\n"
                  "Historia y créditos: TuneX continúa el trabajo iniciado con "
                  "HachiTune (KCKT0112 y colaboradores) y desarrollado después en "
                  "PitchNet 0.7.2 (Session Loops) y Kinu Tune (Keinoaza). El "
                  "desarrollo actual está a cargo de Germán Aguirre (GerX).\n\n"
                  "Tecnología y licencias: se distribuye bajo la licencia AGPL-3.0. "
                  "El motor pitchcore ofrece procesamiento clásico (PSOLA), espectral "
                  "y neuronal. TuneX utiliza el detector FCPE (MIT), ARA2 "
                  "(Apache-2.0) y JUCE (AGPL). Los pesos del vocoder PC-NSF-HiFiGAN "
                  "se distribuyen por separado bajo la licencia CC BY-NC-SA 4.0.\n\n"
                  "© 2026 Keinoaza, Germán Aguirre (GerX), Session Loops y "
                  "colaboradores de HachiTune. TuneX no está afiliado a Session "
                  "Loops, HachiTune, OpenVPI, Steinberg, Celemony ni Apple. Se "
                  "distribuye sin garantía."),
      juce::dontSendNotification);
  updateAboutTextFont();
}

void SettingsComponent::updateAboutTextFont()
{
  const auto area = aboutTextLabel.getBounds();
  if (area.getWidth() <= 0 || area.getHeight() <= 0)
    return;
  const auto &text = aboutTextLabel.getText();
  // 0.6.12: the longer About copy lives at the fixed card size; pick the
  // largest legible size that still fits whole in every language and size.
  for (float size = 14.5f; size >= 11.5f; size -= 0.5f)
  {
    const auto font = AppFont::getFont(size);
    if (measureWrappedTextHeight(text, font, area.getWidth()) <=
        area.getHeight())
    {
      aboutTextLabel.setFont(font);
      return;
    }
  }
  aboutTextLabel.setFont(AppFont::getFont(11.5f));
}

void SettingsComponent::refreshLocalisedText()
{
  titleLabel.setText(TR("settings.title"), juce::dontSendNotification);
  const std::array<const char *, kTabCount> tabKeys = {
      "settings.general", "settings.engine", "settings.themes",
      "settings.shortcuts", "settings.debug", "settings.about"};
  const std::array<const char *, kTabCount> tabFallbacks = {
      "General", "Motor", "Temas", "Atajos", "Depuracion", "Acerca de"};
  for (int i = 0; i < kTabCount; ++i)
    tabButtons[static_cast<size_t>(i)].setButtonText(
        localisedOr(tabKeys[static_cast<size_t>(i)],
                    tabFallbacks[static_cast<size_t>(i)]));

  refreshLanguageRow();
  notationLabel.setText(localisedOr("settings.notation", "Cifrado"), juce::dontSendNotification);
  notationComboBox.clear(juce::dontSendNotification);
  notationComboBox.addItem(localisedOr("settings.notation_anglo", "Cifrado Americano"), 1);
  notationComboBox.addItem(localisedOr("settings.notation_solfege", "Cifrado latino"), 2);
  notationComboBox.setSelectedId(notationSolfege ? 2 : 1, juce::dontSendNotification);
  pianoKeyAuditionLabel.setText(
      localisedOr("settings.piano_key_audition", "Escuchar notas del piano"),
      juce::dontSendNotification);
  selectionAuditionLabel.setText(TR("settings.selection_audition"),
                                 juce::dontSendNotification);

  deviceLabel.setText(TR("settings.device"), juce::dontSendNotification);
  gpuDeviceLabel.setText(TR("settings.gpu_device"), juce::dontSendNotification);
  pitchDetectorLabel.setText(TR("settings.pitch_detector"), juce::dontSendNotification);
  referencePitchLabel.setText(
      localisedOr("settings.reference_pitch", "Afinacion de referencia (La4)"),
      juce::dontSendNotification);
  referencePitchEditor.setText(juce::String(referencePitchHz),
                               juce::dontSendNotification);
  referencePitchEditor.applyColourToAllText(APP_COLOR_TEXT_PRIMARY, true);
  defaultGridLabel.setText(localisedOr("settings.default_grid", "Grilla por defecto"),
                           juce::dontSendNotification);
  infoLabel.setText(infoLabel.getText(), juce::dontSendNotification);

  themeModeLabel.setText(localisedOr("settings.theme_mode", "Tema"), juce::dontSendNotification);
  themeDarkButton.setButtonText({});
  themeLightButton.setButtonText({});
  themeGreyButton.setButtonText({});
  themeDarkButton.setTooltip(localisedOr("settings.theme_dark", "Oscuro"));
  themeLightButton.setTooltip(localisedOr("settings.theme_light", "Claro"));
  themeGreyButton.setTooltip(localisedOr("settings.theme_gray", "Gris"));
  themeModeComboBox.clear(juce::dontSendNotification);
  themeModeComboBox.addItem(localisedOr("settings.theme_dark", "Oscuro"), 1);
  themeModeComboBox.addItem(localisedOr("settings.theme_light", "Claro"), 2);
  themeModeComboBox.addItem(localisedOr("settings.theme_gray", "Gris"), 3);
  themeModeComboBox.setSelectedId(themeMode + 1, juce::dontSendNotification);
  accentHueLabel.setText(localisedOr("settings.accent_hue", "Color de acento"),
                         juce::dontSendNotification);
  accentHueComboBox.clear(juce::dontSendNotification);
  static const char *hueKeys[] = {
      "hue.azul", "hue.naranja", "hue.violeta", "hue.rosa",
      "hue.verde", "hue.rojo", "hue.gris", "hue.amarillo"};
  static const char *hueFallbacks[] = {
      "Azul", "Naranja", "Violeta", "Rosa", "Verde", "Rojo", "Gris", "Dorado"};
  for (int slot = 0; slot < APP_ACCENT_COUNT; ++slot)
  {
    const int hue = accentHueForDisplaySlot(slot);
    accentHueComboBox.addItem(localisedOr(hueKeys[hue], hueFallbacks[hue]),
                              hue + 1);
  }
  accentHueComboBox.setSelectedId(accentHue + 1, juce::dontSendNotification);
  saturationLabel.setText(localisedOr("settings.saturation", "Saturación"),
                          juce::dontSendNotification);
  contrastLabel.setText(localisedOr("settings.contrast", "Contraste"),
                        juce::dontSendNotification);
  brightnessLabel.setText(localisedOr("settings.brightness", "Brillo"),
                          juce::dontSendNotification);
  saturationSlider.setTooltip(saturationLabel.getText());
  contrastSlider.setTooltip(contrastLabel.getText());
  brightnessSlider.setTooltip(brightnessLabel.getText());

  segmentsDebugToggle.setButtonText("");
  gameChunksDebugLabel.setText(TR("settings.debug_game_chunks"),
                               juce::dontSendNotification);
  gameValuesDebugToggle.setButtonText("");
  gameValuesDebugLabel.setText(TR("settings.debug_game_values"),
                               juce::dontSendNotification);
  noteFramesDebugToggle.setButtonText("");
  noteFramesDebugLabel.setText(TR("settings.debug_note_frames"),
                               juce::dontSendNotification);
  uvInterpolationDebugToggle.setButtonText("");
  uvInterpolationDebugLabel.setText(TR("settings.debug_uv_f0"),
                                    juce::dontSendNotification);
  actualF0DebugToggle.setButtonText("");
  actualF0DebugLabel.setText(TR("settings.debug_raw_f0"),
                             juce::dontSendNotification);
  cleanedF0DebugToggle.setButtonText("");
  cleanedF0DebugLabel.setText(TR("settings.debug_cleaned_f0"),
                              juce::dontSendNotification);
  vocoderF0DebugToggle.setButtonText("");
  vocoderF0DebugLabel.setText(TR("settings.debug_vocoder_f0"),
                              juce::dontSendNotification);

  if (!pluginMode && deviceManager != nullptr)
  {
    audioDeviceTypeLabel.setText(TR("settings.audio_driver"),
                                 juce::dontSendNotification);
    audioOutputLabel.setText(TR("settings.audio_output"),
                             juce::dontSendNotification);
    sampleRateLabel.setText(TR("settings.sample_rate"),
                            juce::dontSendNotification);
    bufferSizeLabel.setText(TR("settings.buffer_size"),
                            juce::dontSendNotification);
    outputChannelsLabel.setText(TR("settings.output_channels"),
                                juce::dontSendNotification);
  }

  updateAboutText();
  if (shortcutsComponent)
    shortcutsComponent->refreshTheme();
  updateTabButtonStyles();
  updateThemeButtonStyles();
  updateTabVisibility();
  resized();
  repaint();
}

juce::StringArray SettingsComponent::getAvailableDevices()
{
  juce::StringArray devices;
  devices.add("CPU");
#ifdef HAVE_ONNXRUNTIME
  if (OnnxRuntime::isAvailable())
    try
    {
      auto availableProviders = Ort::GetAvailableProviders();
      bool hasCuda = false, hasDml = false, hasCoreML = false,
           hasTensorRT = false;
      for (const auto &provider : availableProviders)
      {
        const juce::String providerStr(provider);
        if (providerStr == "CUDAExecutionProvider")
          hasCuda = true;
        else if (providerStr == "DmlExecutionProvider")
          hasDml = true;
        else if (providerStr == "CoreMLExecutionProvider")
          hasCoreML = true;
        else if (providerStr == "TensorrtExecutionProvider")
          hasTensorRT = true;
      }
#ifdef USE_DIRECTML
      if (hasDml
#ifdef _WIN32
          && !GpuDeviceList::getDisplayAdapterNames().isEmpty()
#endif
      )
        devices.add("DirectML");
#elif defined(USE_CUDA)
      if (hasCuda)
        devices.add("CUDA");
#else
      if (hasCuda)
        devices.add("CUDA");
      if (hasDml)
        devices.add("DirectML");
#endif
      if (hasCoreML)
        devices.add("CoreML");
      if (hasTensorRT)
        devices.add("TensorRT");
      juce::ignoreUnused(hasCuda, hasDml, hasCoreML, hasTensorRT);
    }
    catch (const std::exception &)
    {
    }
#endif
  return devices;
}

void SettingsComponent::loadSettings()
{
  if (settingsManager)
    settingsManager->loadConfig();

  if (settingsManager)
  {
    currentDevice = settingsManager->getDevice();
    gpuDeviceId = settingsManager->getGPUDeviceId();
    pitchDetectorType = settingsManager->getPitchDetectorType();
    selectionAuditionEnabled = settingsManager->getSelectionAuditionEnabled();
    notationSolfege = settingsManager->getSolfegeNaming();
    pianoKeyAuditionEnabled = settingsManager->getPianoKeyAuditionEnabled();
    referencePitchHz = settingsManager->getPitchReferenceHz();
    defaultGridDivision = settingsManager->getDefaultGridDivision();
    themeMode = settingsManager->getThemeMode();
    accentHue = settingsManager->getAccentHue();
    themeSaturation = settingsManager->getThemeSaturation();
    themeContrast = settingsManager->getThemeContrast();
    themeBrightness = settingsManager->getThemeBrightness();
    followSystemAudioOutput = settingsManager->getFollowSystemAudioOutput();
    preferredAudioOutputDevice = settingsManager->getPreferredAudioOutputDevice();
    showSegmentsDebug = settingsManager->getShowSegmentsDebug();
    showGameValuesDebug = settingsManager->getShowGameValuesDebug();
    showNoteFramesDebug = settingsManager->getShowNoteFramesDebug();
    showUvInterpolationDebug = settingsManager->getShowUvInterpolationDebug();
    showActualF0Debug = settingsManager->getShowActualF0Debug();
    showCleanedF0Debug = settingsManager->getShowCleanedF0Debug();
    showVocoderF0Debug = settingsManager->getShowVocoderF0Debug();
  }

  for (int i = 0; i < deviceComboBox.getNumItems(); ++i)
    if (deviceComboBox.getItemText(i) == currentDevice)
    {
      deviceComboBox.setSelectedItemIndex(i, juce::dontSendNotification);
      break;
    }

  const bool showGpu = shouldShowGpuDeviceList();
  if (showGpu)
    updateGPUDeviceList(currentDevice);
  gpuDeviceComboBox.setSelectedId(gpuDeviceId + 1, juce::dontSendNotification);
  // 0.6.7: reopening Ajustes reloads preferences while keeping the active tab;
  // the GPU row belongs only to Motor, never to Temas/General/etc.
  const bool showGpuOnActiveTab = showGpu && activeTab == SettingsTab::Engine;
  gpuDeviceLabel.setVisible(showGpuOnActiveTab);
  gpuDeviceComboBox.setVisible(showGpuOnActiveTab);

  pitchDetectorComboBox.setSelectedId(
      pitchDetectorType == PitchDetectorType::RMVPE ? 1 : 2,
      juce::dontSendNotification);
  selectionAuditionToggle.setToggleState(selectionAuditionEnabled,
                                         juce::dontSendNotification);
  pianoKeyAuditionToggle.setToggleState(pianoKeyAuditionEnabled,
                                        juce::dontSendNotification);
  notationComboBox.setSelectedId(notationSolfege ? 2 : 1,
                                 juce::dontSendNotification);
  referencePitchHz = juce::jlimit(420, 450, referencePitchHz);
  referencePitchEditor.setText(juce::String(referencePitchHz),
                               juce::dontSendNotification);
  defaultGridComboBox.setSelectedId(defaultGridDivision, juce::dontSendNotification);
  themeModeComboBox.setSelectedId(themeMode + 1, juce::dontSendNotification);
  accentHueComboBox.setSelectedId(accentHue + 1, juce::dontSendNotification);
  saturationSlider.setValue(themeSaturation, juce::dontSendNotification);
  contrastSlider.setValue(themeContrast, juce::dontSendNotification);
  brightnessSlider.setValue(themeBrightness, juce::dontSendNotification);

  segmentsDebugToggle.setToggleState(showSegmentsDebug, juce::dontSendNotification);
  gameValuesDebugToggle.setToggleState(showGameValuesDebug, juce::dontSendNotification);
  noteFramesDebugToggle.setToggleState(showNoteFramesDebug, juce::dontSendNotification);
  uvInterpolationDebugToggle.setToggleState(showUvInterpolationDebug, juce::dontSendNotification);
  actualF0DebugToggle.setToggleState(showActualF0Debug, juce::dontSendNotification);
  cleanedF0DebugToggle.setToggleState(showCleanedF0Debug, juce::dontSendNotification);
  vocoderF0DebugToggle.setToggleState(showVocoderF0Debug, juce::dontSendNotification);

  NoteNaming::setSolfege(notationSolfege);
  applyUiTheme(themeMode, accentHue, themeSaturation, themeContrast,
               themeBrightness);
  applyTheme();

  hasLoadedSettings = true;
  lastConfirmedDevice = currentDevice;
  lastConfirmedGpuDeviceId = gpuDeviceId;

  if (!pluginMode && deviceManager != nullptr)
    updateAudioOutputDevices(true);
  updateTabVisibility();
  updateDeviceInfoText();
  if (getWidth() > 0 && getHeight() > 0)
    resized();
}

void SettingsComponent::saveSettings()
{
  if (!hasLoadedSettings)
    return;

  const juce::String langCode =
      Localization::getInstance().getPersistedLanguageCode();
  if (settingsManager)
  {
    settingsManager->setDevice(currentDevice);
    settingsManager->setGPUDeviceId(gpuDeviceId);
    settingsManager->setPitchDetectorType(pitchDetectorType);
    settingsManager->setSelectionAuditionEnabled(selectionAuditionEnabled);
    settingsManager->setSolfegeNaming(notationSolfege);
    settingsManager->setPianoKeyAuditionEnabled(pianoKeyAuditionEnabled);
    settingsManager->setPitchReferenceHz(referencePitchHz);
    settingsManager->setDefaultGridDivision(defaultGridDivision);
    settingsManager->setThemeMode(themeMode);
    settingsManager->setAccentHue(accentHue);
    settingsManager->setThemeSaturation(themeSaturation);
    settingsManager->setThemeContrast(themeContrast);
    settingsManager->setThemeBrightness(themeBrightness);
    settingsManager->setLanguage(langCode);
    settingsManager->setShowSegmentsDebug(showSegmentsDebug);
    settingsManager->setShowGameValuesDebug(showGameValuesDebug);
    settingsManager->setShowNoteFramesDebug(showNoteFramesDebug);
    settingsManager->setShowUvInterpolationDebug(showUvInterpolationDebug);
    settingsManager->setShowActualF0Debug(showActualF0Debug);
    settingsManager->setShowCleanedF0Debug(showCleanedF0Debug);
    settingsManager->setShowVocoderF0Debug(showVocoderF0Debug);
    settingsManager->setFollowSystemAudioOutput(followSystemAudioOutput);
    settingsManager->setPreferredAudioOutputDevice(preferredAudioOutputDevice);
    settingsManager->saveConfig();
  }
}

void SettingsComponent::updateAudioDeviceTypes()
{
  if (deviceManager == nullptr)
    return;

  const juce::ScopedValueSetter<bool> refreshingAudioUi(
      isRefreshingAudioControls, true);

  audioDeviceTypeComboBox.clear(juce::dontSendNotification);
  audioDeviceTypeOrder.clear();

  auto &types = deviceManager->getAvailableDeviceTypes();
  juce::AudioIODeviceType *asioType = nullptr;
  for (int i = 0; i < types.size(); ++i)
  {
    if (types[i]->getTypeName() == "ASIO")
    {
      asioType = types[i];
    }
    else
    {
      audioDeviceTypeOrder.add(types[i]);
    }
  }

  if (asioType != nullptr)
    audioDeviceTypeOrder.insert(0, asioType);

  for (int i = 0; i < audioDeviceTypeOrder.size(); ++i)
    audioDeviceTypeComboBox.addItem(
        audioDeviceTypeOrder[i]->getTypeName(), i + 1);

  if (auto *currentType = deviceManager->getCurrentDeviceTypeObject())
  {
    for (int i = 0; i < audioDeviceTypeOrder.size(); ++i)
    {
      if (audioDeviceTypeOrder[i] == currentType)
      {
        audioDeviceTypeComboBox.setSelectedId(i + 1,
                                              juce::dontSendNotification);
        break;
      }
    }
  }
  updateAudioOutputDevices(true);
}

void SettingsComponent::updateAudioOutputDevices(bool force)
{
  juce::ignoreUnused(force);
  if (deviceManager == nullptr)
    return;

  const juce::ScopedValueSetter<bool> refreshingAudioUi(
      isRefreshingAudioControls, true);

  auto *currentType = deviceManager->getCurrentDeviceTypeObject();
  if (currentType != nullptr)
  {
    auto devices = currentType->getDeviceNames(false); // false = output devices

    juce::String currentName;
    if (auto *audioDevice = deviceManager->getCurrentAudioDevice())
      currentName = audioDevice->getName();

    audioOutputComboBox.clear(juce::dontSendNotification);
    audioOutputComboBox.addItem(TR("settings.system_default"),
                                kFollowSystemOutputId);
    for (int i = 0; i < devices.size(); ++i)
      audioOutputComboBox.addItem(devices[i], i + 2);

    int targetId = kFollowSystemOutputId;
    if (!followSystemAudioOutput)
    {
      int preferredIdx = devices.indexOf(preferredAudioOutputDevice);
      if (preferredIdx >= 0)
      {
        targetId = preferredIdx + 2;
      }
      else
      {
        int currentIdx = devices.indexOf(currentName);
        if (currentIdx >= 0)
        {
          targetId = currentIdx + 2;
          preferredAudioOutputDevice = currentName;
        }
        else if (devices.size() > 0)
        {
          targetId = 2;
          preferredAudioOutputDevice = devices[0];
        }
        else
        {
          followSystemAudioOutput = true;
          targetId = kFollowSystemOutputId;
        }
      }
    }

    audioOutputComboBox.setSelectedId(targetId, juce::dontSendNotification);
    sampleRateComboBox.setEnabled(!followSystemAudioOutput);
    bufferSizeComboBox.setEnabled(!followSystemAudioOutput);
    outputChannelsComboBox.setEnabled(!followSystemAudioOutput);

    auto setup = deviceManager->getAudioDeviceSetup();
    int currentOutputChannels = 2;
    if (setup.useDefaultOutputChannels)
    {
      if (auto *audioDevice = deviceManager->getCurrentAudioDevice())
        currentOutputChannels =
            juce::jlimit(1, 2,
                         audioDevice->getActiveOutputChannels().countNumberOfSetBits());
    }
    else
    {
      currentOutputChannels =
          juce::jlimit(1, 2, setup.outputChannels.countNumberOfSetBits());
    }
    outputChannelsComboBox.setSelectedId(currentOutputChannels,
                                         juce::dontSendNotification);
  }

  updateSampleRates();
  updateBufferSizes();
}

void SettingsComponent::updateSampleRates()
{
  if (deviceManager == nullptr)
    return;

  const juce::ScopedValueSetter<bool> refreshingAudioUi(
      isRefreshingAudioControls, true);

  sampleRateComboBox.clear(juce::dontSendNotification);
  if (auto *device = deviceManager->getCurrentAudioDevice())
  {
    auto rates = device->getAvailableSampleRates();
    double currentRate = device->getCurrentSampleRate();
    for (int i = 0; i < rates.size(); ++i)
    {
      sampleRateComboBox.addItem(
          juce::String(static_cast<int>(rates[i])) + " Hz", i + 1);
      if (std::abs(rates[i] - currentRate) < 1.0)
        sampleRateComboBox.setSelectedId(i + 1, juce::dontSendNotification);
    }
  }
  else
  {
    auto setup = deviceManager->getAudioDeviceSetup();
    if (setup.sampleRate > 0.0)
    {
      sampleRateComboBox.addItem(
          juce::String(static_cast<int>(setup.sampleRate)) + " Hz", 1);
      sampleRateComboBox.setSelectedId(1, juce::dontSendNotification);
    }
  }
}

void SettingsComponent::updateBufferSizes()
{
  if (deviceManager == nullptr)
    return;

  const juce::ScopedValueSetter<bool> refreshingAudioUi(
      isRefreshingAudioControls, true);

  bufferSizeComboBox.clear(juce::dontSendNotification);
  if (auto *device = deviceManager->getCurrentAudioDevice())
  {
    auto sizes = device->getAvailableBufferSizes();
    int currentSize = device->getCurrentBufferSizeSamples();
    for (int i = 0; i < sizes.size(); ++i)
    {
      bufferSizeComboBox.addItem(juce::String(sizes[i]) + " samples", i + 1);
      if (sizes[i] == currentSize)
        bufferSizeComboBox.setSelectedId(i + 1, juce::dontSendNotification);
    }
  }
  else
  {
    auto setup = deviceManager->getAudioDeviceSetup();
    if (setup.bufferSize > 0)
    {
      bufferSizeComboBox.addItem(juce::String(setup.bufferSize) + " samples", 1);
      bufferSizeComboBox.setSelectedId(1, juce::dontSendNotification);
    }
  }
}

void SettingsComponent::applyAudioSettings()
{
  if (deviceManager == nullptr)
    return;

  auto setup = deviceManager->getAudioDeviceSetup();
  const auto originalSetup = setup;
  followSystemAudioOutput =
      (audioOutputComboBox.getSelectedId() == kFollowSystemOutputId);

  juce::String targetOutputName;
  if (followSystemAudioOutput)
  {
    targetOutputName = resolveDefaultOutputDeviceName(deviceManager);

    if (targetOutputName.isEmpty())
    {
      if (auto *audioDevice = deviceManager->getCurrentAudioDevice())
        targetOutputName = audioDevice->getName();
    }
  }
  else
  {
    if (audioOutputComboBox.getSelectedId() > kFollowSystemOutputId)
      targetOutputName = audioOutputComboBox.getText();
    else
      targetOutputName = preferredAudioOutputDevice;

    if (targetOutputName.isNotEmpty())
      preferredAudioOutputDevice = targetOutputName;
  }

  if (targetOutputName.isEmpty())
  {
    auto initError = deviceManager->initialiseWithDefaultDevices(0, 2);
    if (initError.isNotEmpty())
    {
      return;
    }

    followSystemAudioOutput = true;
    updateAudioOutputDevices(true);
    return;
  }

  const bool outputDeviceChanged = (setup.outputDeviceName != targetOutputName);
  setup.outputDeviceName = targetOutputName;
  const bool useDefaultOutputChannels = followSystemAudioOutput || outputDeviceChanged;

  // When following system default or switching output device, let JUCE pick a
  // valid sample-rate/buffer pair for the destination device.
  if (followSystemAudioOutput || outputDeviceChanged)
  {
    setup.sampleRate = 0.0;
    setup.bufferSize = 0;
  }
  else if (auto *device = deviceManager->getCurrentAudioDevice())
  {
    auto rates = device->getAvailableSampleRates();
    int rateIdx = sampleRateComboBox.getSelectedId() - 1;
    if (rateIdx >= 0 && rateIdx < rates.size())
      setup.sampleRate = rates[rateIdx];

    auto sizes = device->getAvailableBufferSizes();
    int sizeIdx = bufferSizeComboBox.getSelectedId() - 1;
    if (sizeIdx >= 0 && sizeIdx < sizes.size())
      setup.bufferSize = sizes[sizeIdx];
  }

  if (useDefaultOutputChannels)
  {
    setup.useDefaultOutputChannels = true;
    setup.outputChannels.clear();
  }
  else
  {
    setup.useDefaultOutputChannels = false;
    const int channels = juce::jlimit(1, 2, outputChannelsComboBox.getSelectedId());
    setup.outputChannels.setRange(0, channels, true);
  }

  if (setup == originalSetup)
  {
    // The device itself is unchanged, but "System Default" vs. a pinned device
    // may have flipped, so the selection still needs storing.
    persistAudioDeviceSettings();
    return;
  }

  auto error = deviceManager->setAudioDeviceSetup(setup, true);
  if (error.isNotEmpty() && (setup.sampleRate != 0.0 || setup.bufferSize != 0))
  {
    auto fallback = setup;
    fallback.sampleRate = 0.0;
    fallback.bufferSize = 0;
    fallback.useDefaultOutputChannels = true;
    fallback.outputChannels.clear();
    error = deviceManager->setAudioDeviceSetup(fallback, true);
  }

  if (error.isNotEmpty())
  {
    updateAudioOutputDevices(true);
    return;
  }

  persistAudioDeviceSettings();

  updateAudioOutputDevices(true);
}

void SettingsComponent::persistAudioDeviceSettings()
{
  // Before loadSettings() the members still hold defaults, which would clobber
  // the stored selection.
  if (settingsManager == nullptr || pluginMode || deviceManager == nullptr ||
      !hasLoadedSettings)
    return;

  settingsManager->setFollowSystemAudioOutput(followSystemAudioOutput);
  settingsManager->setPreferredAudioOutputDevice(preferredAudioOutputDevice);

  // Store the selection even when the device failed to open: picking JACK
  // with no server running is still a deliberate choice, and it should be
  // honoured on the next launch (when a server may well be up). Recovering
  // from a driver that cannot open is initializeAudio()'s job, and it leaves
  // the stored preference alone.
  if (auto state = deviceManager->createStateXml())
    settingsManager->setAudioDeviceState(state->toString());

  settingsManager->saveConfig();
}

void SettingsComponent::syncToSystemOutputIfNeeded()
{
  if (!followSystemAudioOutput || deviceManager == nullptr)
    return;

  const auto targetOutputName = resolveDefaultOutputDeviceName(deviceManager);
  if (targetOutputName.isEmpty())
    return;

  juce::String currentName;
  if (auto *audioDevice = deviceManager->getCurrentAudioDevice())
    currentName = audioDevice->getName();
  if (currentName == targetOutputName)
    return;

  auto setup = deviceManager->getAudioDeviceSetup();
  setup.outputDeviceName = targetOutputName;
  setup.sampleRate = 0.0;
  setup.bufferSize = 0;
  setup.useDefaultOutputChannels = true;
  setup.outputChannels.clear();

  auto error = deviceManager->setAudioDeviceSetup(setup, true);
  if (error.isNotEmpty())
  {
    auto initError = deviceManager->initialiseWithDefaultDevices(0, 2);
    juce::ignoreUnused(initError);
  }
}




