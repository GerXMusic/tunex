// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// Render progress presentation (A1/D-410): the top bar's colour follows the
// engine of the pass and is restored when the pass closes. Split from
// ToolbarComponent.cpp, which is at the size ratchet.

#include "ToolbarComponent.h"
#include "EngineColours.h"

void ToolbarComponent::showRenderProgress(const juce::String& message,
                                          SynthesisEngineType engine)
{
    juce::ignoreUnused(message);
    renderColourActive = true;
    progressBar.setColour(juce::ProgressBar::foregroundColourId,
                          engineColours::forRenderIndicator(engine));
    showProgress(message);
}

void ToolbarComponent::hideProgress()
{
    showingProgress = false;
    renderColourActive = false;
    // La barra vuelve al color por defecto: el siguiente trabajo que no sea un
    // render (carga, guardado, exportacion) la encuentra como siempre.
    progressBar.setColour(juce::ProgressBar::foregroundColourId,
                          engineColours::defaultProgress());
    progressLabel.setVisible(false);
    progressBar.setVisible(false);
    resized();
    repaint();
}

juce::Colour ToolbarComponent::getProgressBarColour() const
{
    return progressBar.findColour(juce::ProgressBar::foregroundColourId);
}
