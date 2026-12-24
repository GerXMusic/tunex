// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

// Texto envuelto y geometria de la tarjeta de ayuda. Separado de
// SettingsComponent.cpp para mantener el archivo bajo el ratchet (0.5.9).

#include "SettingsComponent.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/UI/Theme.h"

int SettingsComponent::measureWrappedTextHeight(const juce::String &text,
                                                const juce::Font &font,
                                                int width)
{
  if (text.isEmpty())
    return 0;

  const int usableWidth = juce::jmax(1, width);
  const auto lines = juce::StringArray::fromLines(text);
  int wrappedLines = 0;
  for (const auto &line : lines)
  {
    float lineWidth = 0.0f;
    if (line.isNotEmpty())
    {
      juce::GlyphArrangement arrangement;
      arrangement.addLineOfText(font, line, 0.0f, 0.0f);
      lineWidth = arrangement
                      .getBoundingBox(0, arrangement.getNumGlyphs(), true)
                      .getWidth();
    }
    const int roundedWidth =
        juce::jmax(1, static_cast<int>(std::ceil(lineWidth)));
    wrappedLines += juce::jmax(
        1, static_cast<int>(std::ceil(static_cast<double>(roundedWidth) / usableWidth)));
  }

  const int lineHeight =
      juce::jmax(1, static_cast<int>(std::ceil(font.getHeight())));
  return wrappedLines * lineHeight + 4;
}

int SettingsComponent::getInfoTextRequiredHeight() const
{
  // 0.6.8: CPU has no help card; do not reserve a blank GPU-like gap or the
  // bottom help area for it.
  if (infoLabel.getText().isEmpty())
    return 0;

  // Use the widest of every device description the dialog can show: the layout
  // must fit whichever one is selected, today and after a language change.
  const int labelWidth =
      juce::jmax(1, cardBounds.getWidth() - 32);
  const auto font = AppFont::getFont(15.0f);
  const juce::StringArray candidates{
      TR("settings.directml_desc"), TR("settings.cuda_desc"),
      TR("settings.coreml_desc"), TR("settings.device_locked"),
      infoLabel.getText()};
  int best = 0;
  for (const auto &candidate : candidates)
    best = juce::jmax(best, measureWrappedTextHeight(candidate, font, labelWidth));
  return best;
}

void SettingsComponent::updateInfoTextLayout()
{
  // 0.6.8: switching device to CPU hides the GPU row and changes the help text,
  // so always run the layout (the old height-only check kept the empty GPU
  // slot when the info height happened to stay the same).
  if (getWidth() > 0 && getHeight() > 0)
    resized();
  repaint();
}
