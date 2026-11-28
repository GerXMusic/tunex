// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"

class MainComponent;

// Composición visual de la ventana del editor: fondo, la línea del viewport y
// el reparto barra superior / espacio de trabajo, más el chrome que refleja el
// proyecto (escala, tempo, grid, motor y bypass). Movido de MainComponent.cpp
// sin cambiar el orden de pintado ni de layout; los componentes siguen en
// MainComponent.
class MainLayout
{
public:
  explicit MainLayout(MainComponent &owner) : owner(owner) {}

  void paint(juce::Graphics &g);
  void paintOverChildren(juce::Graphics &g);
  void resized();
  void refreshEditorChrome();

private:
  MainComponent &owner;

  JUCE_DECLARE_NON_COPYABLE(MainLayout)
};
