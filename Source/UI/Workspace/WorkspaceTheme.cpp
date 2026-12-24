// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// 0.6.5 (D-531): theme refresh for the editor workspace chrome.

#include "WorkspaceComponent.h"
#include "../../Utils/UI/Theme.h"
#include "../PianoRollWorkspaceView.h"

void WorkspaceComponent::refreshTheme()
{
    sideRail.refreshTheme();
    if (mainContent != nullptr)
        if (auto *view = dynamic_cast<PianoRollWorkspaceView *>(mainContent))
            view->refreshTheme();
    repaint();
}
