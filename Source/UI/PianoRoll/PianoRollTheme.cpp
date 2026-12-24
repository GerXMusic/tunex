// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// 0.6.5 (D-531): palette changes invalidate every cached bitmap of the canvas.

#include "../PianoRollComponent.h"
#include "../../Utils/UI/Theme.h"

void PianoRollComponent::refreshTheme()
{
  inactiveLayer = {};
  pinnedLayer = {};
  inactiveLayerKey = {};
  pinnedLayerKey = {};
  invalidateBasePitchCache();
  invalidateWaveformCache();
  styleCanvasScrollBar(horizontalScrollBar);
  styleCanvasScrollBar(verticalScrollBar);
  repaint();
}
