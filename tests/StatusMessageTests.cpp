// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// Regression: IMainView::setStatusMessage used to delegate to a no-op. The
// toolbar now shows the message in a visible, non-modal status label and hides
// it again when the message is cleared.

#include "../Source/UI/MainComponent.h"
#include "../Source/UI/ToolbarComponent.h"
#include "TestAssert.h"

#include <iostream>

struct MainComponentTestAccess
{
    MainComponent &mc;
    ToolbarComponent &toolbar() { return mc.toolbar; }
};

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;

    ToolbarComponent bar;
    bar.setSize(1100, 60);
    CHECK(!bar.isStatusMessageVisible());
    bar.setStatusMessage("Analizando audio");
    CHECK(bar.isStatusMessageVisible());
    CHECK(bar.getStatusMessage() == "Analizando audio");
    bar.setStatusMessage("");
    CHECK(!bar.isStatusMessageVisible());
    CHECK(bar.getStatusMessage().isEmpty());

    MainComponent mc(false);
    mc.setSize(1000, 600);
    MainComponentTestAccess access{mc};
    access.toolbar().setSize(1000, 60);
    mc.setStatusMessage("Grabando");
    CHECK(access.toolbar().isStatusMessageVisible());
    CHECK(access.toolbar().getStatusMessage() == "Grabando");
    mc.setStatusMessage({});
    CHECK(!access.toolbar().isStatusMessageVisible());

    // A progress phase cleared by hideAnalysisProgress must clear its status
    // text too; otherwise "Detectando notas..." stays visible forever.
    mc.setStatusMessage("Detectando notas...");
    mc.showAnalysisProgress(0.5);
    mc.hideAnalysisProgress();
    CHECK(!access.toolbar().isStatusMessageVisible());
    CHECK(access.toolbar().getStatusMessage().isEmpty());

    std::cout << "StatusMessageTests passed\n";
    return 0;
}
