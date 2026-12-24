// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// 0.6.5 (D-531): one palette change updates already-open controls, cached
// bitmaps, the logo, scrollbars and the settings dialog together.

#include "MainComponent.h"
#include "../Utils/UI/Theme.h"
#include "Components/DarkLookAndFeel.h"

void MainComponent::refreshEditorTheme()
{
  menuBarLookAndFeel.refreshThemeColors();
  refreshEditorChrome();
  toolbar.refreshTheme();
  pianoRoll.refreshTheme();
  pianoRollView.refreshTheme();
  workspace.refreshTheme();
  layersPanel.refreshTheme();
  parameterPanel.refreshTheme();
  variAudioInspector.refreshTheme();
  enginePanel.refreshTheme();
  analysisBackdrop.repaint();
  analysisProgressPopup.repaint();
  refreshCanvasScrollBars(*this);
  if (settingsOverlay)
    settingsOverlay->refreshTheme();
  repaint();
}
