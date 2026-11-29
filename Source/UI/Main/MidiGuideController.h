// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"

class MainComponent;
class HostTempoMap;
class DocumentMidiGuideStore;
class Project;

// The tempo map the guide math must use: the host's when ARA published a real
// one, otherwise the constant fallback the editor already shows. Defined in
// MidiGuideController.cpp; the local channel also reads it.
const HostTempoMap &activeTempoMapForGuide(
    const std::shared_ptr<const HostTempoMap> &hostTempoMap,
    const HostTempoMap &fallback);

// MIDI guides: import, selection, the live folder sync, the drawer refresh and
// the apply (track/active). Moved out of MainComponent.cpp; the store is still
// the document's and no guide, hash or JSON key changed.
class MidiGuideController
{
public:
  explicit MidiGuideController(MainComponent &owner) : owner(owner) {}

  void importMidiGuideFromFile();
  void removeSelectedMidiGuide();
  void setMidiGuideSelected(int index);
  void setMidiGuideGhostsVisible(bool visible);
  // V3/D-403: per-source eye. View state, written to every bucket that carries
  // the guide (D-401 §6); it never moves the selection or touches the audio.
  void setMidiGuideVisible(int index, bool visible);
  void revealMidiGuideInView();
  void revealMidiGuideInView(Project &project);
  void syncLiveMidiGuides();
  void importLegacyMidiGuides();
  void writeMidiGuideCompatCache();
  void setMidiGuideStore(DocumentMidiGuideStore *store);
  void midiGuidesChanged();
  void refreshMidiGuideUi();
  void applyMidiGuide();
  juce::var applyMidiGuideWithScope(const juce::String &requestedScope);

private:
  MainComponent &owner;

  JUCE_DECLARE_NON_COPYABLE(MidiGuideController)
};
