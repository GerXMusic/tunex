// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

// 0.5.9 (D-500): fila Idioma de Configuracion > General, en su propio TU.

#include "SettingsComponent.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/UI/Theme.h"

void SettingsComponent::setupLanguageRow()
{
  languageLabel.setText(TR("settings.language"), juce::dontSendNotification);
  languageLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
  languageLabel.setFont(AppFont::getFont(15.0f));
  languageLabel.setJustificationType(juce::Justification::centredLeft);
  addAndMakeVisible(languageLabel);
  rebuildLanguageCombo();
  languageComboBox.addListener(this);
  languageComboBox.applyStyle();
  addAndMakeVisible(languageComboBox);
}

void SettingsComponent::refreshLanguageRow()
{
  languageLabel.setText(TR("settings.language"), juce::dontSendNotification);
  rebuildLanguageCombo();
}

void SettingsComponent::handleLanguageComboChanged()
{
  const int id = languageComboBox.getSelectedId();
  juce::String code = "auto";
  if (id > 1)
  {
    const auto &languages = Localization::getInstance().getAvailableLanguages();
    const size_t index = static_cast<size_t>(id - 2);
    if (index < languages.size())
      code = languages[index].code;
  }
  applyLanguageSelection(code);
}

void SettingsComponent::rebuildLanguageCombo()
{
  const auto persisted = Localization::getInstance().getPersistedLanguageCode();
  selectedLanguageCode = persisted;
  languageComboBox.clear(juce::dontSendNotification);
  languageComboBox.addItem(TR("lang.system_default"), 1);
  int selectedId = persisted == "auto" || persisted.isEmpty() ? 1 : 0;
  const auto &languages = Localization::getInstance().getAvailableLanguages();
  for (int i = 0; i < static_cast<int>(languages.size()); ++i)
  {
    languageComboBox.addItem(languages[static_cast<size_t>(i)].nativeName,
                             2 + i);
    if (languages[static_cast<size_t>(i)].code == persisted)
      selectedId = 2 + i;
  }
  if (selectedId <= 0)
    selectedId = 1;
  languageComboBox.setSelectedId(selectedId, juce::dontSendNotification);
}

void SettingsComponent::applyLanguageSelection(const juce::String &languageCode)
{
  if (languageCode == selectedLanguageCode)
    return;

  selectedLanguageCode = languageCode;
  if (languageCode == "auto")
    Localization::detectSystemLanguage();
  else
    Localization::getInstance().setLanguage(languageCode);

  if (settingsManager != nullptr)
  {
    settingsManager->setLanguage(
        Localization::getInstance().getPersistedLanguageCode());
    settingsManager->saveConfig();
  }
  refreshLocalisedText();
  if (onSettingsChanged)
    onSettingsChanged();
}
