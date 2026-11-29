// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V3/D-403: the N-source guide layer of the piano roll. Split out of
// PianoRollComponent.cpp so the guide view stays one responsibility; the
// painter is in PianoRollNotesPaint.cpp and the pure order/cap rules in
// Models/MidiGuideLayers.{h,cpp}.

#include "../../PianoRollComponent.h"

#include <utility>

void PianoRollComponent::setMidiGuideGhosts(std::vector<MidiGuideGhost> ghosts)
{
  // V3/D-403: one guide, expressed as one layer. Kept so the V1/V2 callers and
  // tests keep their exact contract (single visible active layer).
  std::vector<MidiGuideLayer> layers;
  if (!ghosts.empty())
  {
    MidiGuideLayer layer;
    layer.colour = "#35C4CF";
    layer.visible = true;
    layer.active = true;
    layer.host = true;
    layer.drawn = true;
    layer.notes = static_cast<int>(ghosts.size());
    layer.ghosts = std::move(ghosts);
    layers.push_back(std::move(layer));
  }
  setMidiGuideLayers(std::move(layers));
}

void PianoRollComponent::setMidiGuideLayers(
    std::vector<MidiGuideLayer> layers)
{
  if (midiGuideLayersEqual(layers, midiGuideLayers))
    return;

  midiGuideLayers = std::move(layers);

  // Compatibility mirror: the ACTIVE layer while it is effectively visible.
  // With the master tick off (or the active source hidden) it stays empty, as
  // in V2, so the legacy counts do not start reporting hidden guides.
  std::vector<MidiGuideGhost> activeGhosts;
  for (const auto &layer : midiGuideLayers)
    if (layer.active && layer.visible)
    {
      activeGhosts = layer.ghosts;
      break;
    }
  midiGuideGhosts.set(std::move(activeGhosts));
  repaint();
}

std::vector<MidiGuideSourceReport>
PianoRollComponent::getMidiGuideSourceReports() const
{
  const auto range = getVisibleProjectRange();
  const double offset =
      coordMapper != nullptr ? coordMapper->getTimelineDisplayOffset() : 0.0;
  return midiGuideSourceReports(midiGuideLayers, range.first, range.second,
                                offset);
}
