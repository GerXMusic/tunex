// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// MIDI guides, extracted from MainComponent.cpp without changing the store,
// the apply scope, the hashes or any JSON key.

#include "MidiGuideController.h"

#include "../MainComponent.h"
#include "../MidiGuideReveal.h"
#include "../../Models/HostTempoMap.h"
#include "../../Models/MidiGuideImporter.h"
#include "../../Models/GuideApplicationPlan.h"
#include "../../Models/MidiGuideRegionScope.h"
#include "../../Utils/Core/Constants.h"
#include "../../Utils/Core/Localization.h"
#include "../../Domain/NotePitch.h"
#include "../../Domain/PitchCurveProcessor.h"
#include "../../Utils/Core/PlatformPaths.h"
#include <set>

// The tempo map the guide math must use: the host's when ARA published a real
// one, otherwise the constant fallback the editor already shows.
const HostTempoMap &activeTempoMapForGuide(
    const std::shared_ptr<const HostTempoMap> &hostTempoMap,
    const HostTempoMap &fallback)
{
  return (hostTempoMap != nullptr && hostTempoMap->isValid()) ? *hostTempoMap
                                                              : fallback;
}

void MidiGuideController::importMidiGuideFromFile()
{
  if (owner.midiGuideFileChooser == nullptr)
    owner.midiGuideFileChooser = std::make_unique<juce::FileChooser>(
        TR("midi.import"), juce::File(), "*.mid;*.midi");

  owner.midiGuideFileChooser->launchAsync(
      juce::FileBrowserComponent::openMode |
          juce::FileBrowserComponent::canSelectFiles,
      [&owner = owner](const juce::FileChooser &chooser)
      {
        const auto file = chooser.getResult();
        if (!file.existsAsFile())
          return;

        const auto imported =
            MidiGuideImporter::importMidiFile(file);
        if (!imported.ok)
        {
          owner.midiGuidePanel.setStatusText(imported.error);
          return;
        }

        // 0.6.4: a multi-track MIDI file imports ONE GUIDE PER TRACK with
        // notes. Each id is stable (file hash + track index), so re-importing
        // replaces the guides instead of piling up copies.
        const auto &sources = imported.sources.empty()
                                  ? std::vector<GuideSource>{imported.source}
                                  : imported.sources;
        int selected = owner.selectedMidiGuide;
        int importedCount = 0;
        int noteCount = 0;
        std::set<juce::String> newIds;
        std::set<juce::String> legacyIds;
        for (const auto &source : sources)
        {
          const juce::String newId(source.id);
          newIds.insert(newId);
          // 0.6.5: if 0.6.4 had imported this same file as one aggregated
          // guide (file:<hash> or file:<hash>#track:N without channel), remove
          // that stale row when the new per-track/channel guides arrive.
          const int channelPos = newId.indexOf("#channel:");
          if (channelPos > 0)
          {
            legacyIds.insert(newId.substring(0, channelPos));
          }
          else
          {
            const int trackPos = newId.indexOf("#track:");
            if (trackPos > 0)
              legacyIds.insert(newId.substring(0, trackPos));
          }

          const auto index = owner.midiGuideStore->upsert(source, "file");
          if (index >= 0)
          {
            if (importedCount == 0)
              selected = index;
            ++importedCount;
            noteCount += static_cast<int>(source.notes.size());
          }
        }
        if (!legacyIds.empty())
        {
          if (const auto snapshot = owner.midiGuideStore->publish())
            for (int i = snapshot->guideCount() - 1; i >= 0; --i)
            {
              const auto id = juce::String(snapshot->guides[static_cast<size_t>(i)].id);
              if (legacyIds.count(id) > 0 && newIds.count(id) == 0 &&
                  snapshot->guides[static_cast<size_t>(i)].host)
                owner.midiGuideStore->removeAt(i);
            }
        }
        if (!sources.empty())
          if (const auto snapshot = owner.midiGuideStore->publish())
          {
            const int first =
                snapshot->indexOf(sources.front().id);
            if (first >= 0)
              selected = first;
          }
        owner.selectedMidiGuide = selected;
        owner.writeMidiGuideCompatCache();

        juce::String status;
        status << noteCount << " notes";
        if (importedCount > 1)
          status << " - " << importedCount << " guides";
        if (imported.droppedNotes > 0)
          status << " (" << imported.droppedNotes << " dropped)";
        owner.midiGuidePanel.setStatusText(status);

        owner.refreshMidiGuideUi();
      });
}

void MidiGuideController::removeSelectedMidiGuide()
{
  if (!owner.midiGuideStore->removeAt(owner.selectedMidiGuide))
    return;

  owner.selectedMidiGuide = owner.midiGuideStore->empty()
                          ? -1
                          : juce::jmin(owner.selectedMidiGuide,
                                       owner.midiGuideStore->size() - 1);
  owner.writeMidiGuideCompatCache();
  owner.midiGuidePanel.setStatusText({});
  owner.refreshMidiGuideUi();
}

void MidiGuideController::setMidiGuideSelected(int index)
{
  if (index == owner.selectedMidiGuide)
    return;
  owner.selectedMidiGuide = index;
  owner.refreshMidiGuideUi();
}

void MidiGuideController::setMidiGuideGhostsVisible(bool visible)
{
  if (owner.showMidiGuideGhosts == visible)
    return;
  owner.showMidiGuideGhosts = visible;
  owner.refreshMidiGuideUi();
}

void MidiGuideController::setMidiGuideVisible(int index, bool visible)
{
  // The panel flips its own row first so the eye answers at once; the store is
  // the truth and the refresh below puts the panel back in sync.
  const auto &snapshot = owner.midiGuideStore->publish();
  if (snapshot == nullptr || index < 0 || index >= snapshot->guideCount())
    return;
  const auto id = snapshot->guides[static_cast<size_t>(index)].id;
  if (owner.midiGuideStore->setGuideVisible(id.toStdString(), visible))
    owner.refreshMidiGuideUi();
}

void MidiGuideController::revealMidiGuideInView()
{
  if (auto *project = owner.getProject())
    revealMidiGuideInView(*project);
}

void MidiGuideController::revealMidiGuideInView(Project &project)
{
  // V4c-b: la guia sale de su modelo (span guardado en owner.refreshMidiGuideUi), no
  // de la capa de fantasmas: con el tick apagado esa capa esta vacia por
  // diseno y el boton tiene que funcionar igual. La capa queda solo de respaldo.
  double guideHostStart = 0.0;
  double guideHostEnd = 0.0;
  float guidePitchMin = 0.0f;
  float guidePitchMax = 0.0f;
  if (owner.hasMidiGuideSpan)
  {
    guideHostStart = owner.midiGuideHostStart;
    guideHostEnd = owner.midiGuideHostEnd;
    guidePitchMin = owner.midiGuidePitchMin;
    guidePitchMax = owner.midiGuidePitchMax;
  }
  else
  {
    const auto &layer = owner.pianoRoll.getMidiGuideGhosts();
    if (layer.empty())
      return;
    guideHostStart = layer.firstHostSeconds();
    guideHostEnd = layer.lastHostSeconds();
    const auto layerPitch = owner.pianoRoll.getMidiGuideGhostPitchRange();
    if (layerPitch.first > layerPitch.second)
      return;
    guidePitchMin = layerPitch.first;
    guidePitchMax = layerPitch.second;
  }

  const auto visible = owner.pianoRoll.getVisibleProjectRange();

  float activeMin = std::numeric_limits<float>::max();
  float activeMax = std::numeric_limits<float>::lowest();
  for (const auto &note : project.getNotes())
  {
    if (note.isRest())
      continue;
    const float midi = note.getAdjustedMidiNote();
    if (!std::isfinite(midi))
      continue;
    activeMin = std::min(activeMin, midi);
    activeMax = std::max(activeMax, midi);
  }

  MidiGuideRevealInput input;
  input.hasGuide = true;
  input.guideStartSeconds = owner.pianoRoll.timelineToProject(guideHostStart);
  input.guideEndSeconds = owner.pianoRoll.timelineToProject(guideHostEnd);
  input.guidePitchMin = guidePitchMin;
  input.guidePitchMax = guidePitchMax;
  input.hasActiveNotes = activeMin <= activeMax;
  input.activePitchMin = activeMin;
  input.activePitchMax = activeMax;
  input.visibleStartSeconds = visible.first;
  input.visibleEndSeconds = visible.second;
  input.pixelsPerSecond = static_cast<double>(owner.pianoRoll.getPixelsPerSecond());
  input.timelineStartSeconds = owner.pianoRoll.getTimelineStart();
  input.timelineEndSeconds = owner.pianoRoll.getTimelineDuration();

  const auto plan = computeMidiGuideRevealPlan(input);
  if (!plan.hasGuide)
    return;

  // V4c-c: leave the last plan visible to guide_debug before applying it.
  ++owner.midiGuideRevealCount;
  owner.midiGuideRevealFromModel = owner.hasMidiGuideSpan;
  owner.midiGuideRevealScrollRequested = plan.scrollRequested;
  owner.midiGuideRevealScrollX = plan.scrollX;
  owner.midiGuideRevealPitchMin = plan.pitchMin;
  owner.midiGuideRevealPitchMax = plan.pitchMax;

  // "Ver guia" implica verla: si los fantasmas estan ocultos, se muestran. Es
  // un efecto de ida (no un toggle) y es estado de la vista, no del proyecto.
  // Se hace despues de calcular el plan, con el span ya leido del modelo.
  if (!owner.showMidiGuideGhosts)
    setMidiGuideGhostsVisible(true);

  // Solo la vista: zoom horizontal intacto (solo se mueve scrollX), vertical
  // ajustado con el setter publico. Nada del proyecto cambia. El semitono de
  // arriba es el mismo margen que usa fitAnalyzedPitchRangeToView y evita que
  // el borde redondeado deje fuera los fantasmas del pitch maximo.
  if (plan.scrollRequested)
  {
    owner.pianoRoll.setScrollX(plan.scrollX);
    if (owner.pianoRoll.onScrollChanged)
      owner.pianoRoll.onScrollChanged(owner.pianoRoll.getScrollX());
  }
  owner.pianoRoll.fitPitchRangeToView(plan.pitchMin, plan.pitchMax + 1.0f);
  owner.pianoRoll.repaint();
}

void MidiGuideController::syncLiveMidiGuides()
{
  if (owner.midiGuideStore->usesVerifiedGuideDelivery())
    return;

  const auto liveDirectory = PlatformPaths::getConfigDirectory()
                                 .getChildFile("guides")
                                 .getChildFile("live");
  // V5/D-405 §4: removing a live guide takes its JSON out of this folder, so
  // the store needs the very directory the scan read.
  owner.midiGuideStore->setLiveDirectory(liveDirectory);
  // R10/D-363: one scan with an mtime+size cache; the store replaces by content
  // hash and, when the folder exists (the scan is authoritative), drops the
  // live guides whose file disappeared.
  auto scan = owner.liveGuideScanner.scan(liveDirectory);
  // V8/D-409: the project the folder belongs to. The .lua writes it beside the
  // guides; while it is known, a guide of another project is not published
  // (old guides are of no use, author's rule 2026-11-29) and an empty identity
  // filters nothing.
  owner.midiGuideStore->setLiveProject(scan.project.found ? scan.project.id
                                                          : juce::String(),
                                       scan.project.modifiedTimeMs);

  // R5b/D-356: the live files feed the DOCUMENT store. Before this, the sync
  // wrote into the active item's Project, so with item 2 selected it produced
  // guides=0 until the item that held them was active again (measured in R5).
  if (owner.midiGuideStore->syncLive(scan.guides, scan.directoryExists))
  {
    if (owner.selectedMidiGuide < 0 && !owner.midiGuideStore->empty())
      owner.selectedMidiGuide = 0;
    // Materialized on purpose: the render never reads the live file (D-311).
    // The per-modification copy is only the compatibility cache now.
    owner.writeMidiGuideCompatCache();
    owner.refreshMidiGuideUi();
  }

  if (scan.rejected > 0)
    owner.midiGuidePanel.setStatusText(juce::String(scan.rejected) +
                                 " guide(s) rejected");
}

void MidiGuideController::importLegacyMidiGuides()
{
  // One-time migration of the old per-Project "midiGuides" (D-311 keeps being
  // written as a compatibility cache). Every Project of the document is asked,
  // not just the active one: the guide may live in the archive of an item that
  // is not selected. The store ignores a Project it already imported, so a
  // removed guide never comes back from a stale cache.
  bool adopted = false;
  if (owner.documentNoteIndex != nullptr)
  {
    for (const auto &region : owner.documentNoteIndex->regions)
      if (region.project != nullptr)
        adopted = owner.midiGuideStore->importFromProject(*region.project) || adopted;
  }
  if (auto *project = owner.getProject())
    adopted = owner.midiGuideStore->importFromProject(*project) || adopted;

  if (adopted && owner.selectedMidiGuide < 0)
    owner.selectedMidiGuide = 0;
}

void MidiGuideController::writeMidiGuideCompatCache()
{
  // The document's guides are the truth; the Project copies keep the old JSON
  // readable (R7 owns real persistence). Every live Project of the document is
  // written, so whichever item is archived on save carries them.
  std::vector<Project *> projects;
  if (owner.documentNoteIndex != nullptr)
    for (const auto &region : owner.documentNoteIndex->regions)
      if (region.project != nullptr)
        projects.push_back(region.project);
  if (auto *project = owner.getProject())
    projects.push_back(project);
  owner.midiGuideStore->writeCompatCache(projects);
}

void MidiGuideController::setMidiGuideStore(DocumentMidiGuideStore *store)
{
  // R5d (D-358): the document owns the guides. Attaching its store shows what
  // it already holds (the 111 ghosts survive an editor close/reopen in the same
  // process) without asking for a new sync; detaching falls back to the local
  // store so no view keeps reading a store whose document is gone.
  DocumentMidiGuideStore *next = store != nullptr ? store : &owner.localMidiGuideStore;
  if (next != owner.midiGuideStore)
    owner.selectedMidiGuide = -1; // the list is the document's, not the old view's
  owner.midiGuideStore = next;
  owner.refreshMidiGuideUi();
}

void MidiGuideController::midiGuidesChanged()
{
  // V3/D-374: the store is the truth and the view only reads it. Refreshing on
  // demand separates "not in view" (time/height) from "not loaded": opening the
  // panel no longer owns the only refresh, and a late setDocumentKey reaches
  // the canvas without a new live sync.
  owner.refreshMidiGuideUi();
}

void MidiGuideController::refreshMidiGuideUi()
{
  // R5b/D-356: everything here comes from the document store, so neither the
  // list nor the ghosts disappear when the active item changes.
  owner.documentMidiGuides = owner.midiGuideStore->publish();

  // V3/D-403: the view colour is the published fallback unless the ORIGIN track
  // is one the ARA document sees with a host colour (D-401 §5).
  const auto colourOf = [this](const DocumentMidiGuideRef &ref)
  { return owner.midiGuideSourceColour(ref.trackName, ref.colour); };

  std::vector<MidiGuidePanel::Row> rows;
  if (owner.documentMidiGuides != nullptr)
  {
    rows.reserve(owner.documentMidiGuides->guides.size());
    const auto linkName = [](const juce::String &name)
    { return name.trim().toLowerCase(); };
    for (const auto &ref : owner.documentMidiGuides->guides)
    {
      MidiGuidePanel::Row row;
      // 0.6.4: effective guide name = inline alias, else the source track
      // name (companion keeps its label), else MIDI. The alias is additive in
      // the guide and never changes the stored source identity.
      const auto trackName = ref.trackName.trim();
      const auto alias = juce::String(ref.guide->displayAlias).trim();
      juce::String label;
      if (alias.isNotEmpty())
        label = alias;
      else
        label = ref.sourceOrigin == "companion" ? ref.label : trackName;
      if (label.isEmpty())
        label = ref.label.isNotEmpty() ? juce::String(ref.label)
                                       : juce::String("MIDI");
      row.label = label;
      row.id = ref.id;
      row.role = ref.role;
      row.colour = midiGuideColour(colourOf(ref));
      row.visible = ref.visible;
      row.host = ref.host;

      // Name link with the voice rows in Layers (case-insensitive, trimmed).
      int matches = 0;
      juce::String matchedKey, matchedName;
      const auto wanted = linkName(label);
      for (const auto &track : owner.viewTracks)
      {
        const auto effective = owner.effectiveTrackName(track);
        if (linkName(effective) == wanted && wanted.isNotEmpty())
        {
          ++matches;
          matchedKey = track.key;
          matchedName = effective;
        }
      }
      row.linked = !row.host && matches == 1;
      row.ambiguousLink = !row.host && matches > 1;
      if (matches == 1)
      {
        row.linkedVoiceName = matchedName;
        row.linkedTrackKey = matchedKey;
      }
      rows.push_back(std::move(row));
    }
    if (!owner.documentMidiGuides->empty() && owner.selectedMidiGuide < 0)
      owner.selectedMidiGuide = 0;
    if (owner.selectedMidiGuide >= owner.documentMidiGuides->guideCount())
      owner.selectedMidiGuide = owner.documentMidiGuides->empty()
                              ? -1
                              : owner.documentMidiGuides->guideCount() - 1;
  }
  else
  {
    owner.selectedMidiGuide = -1;
  }

  owner.midiGuidePanel.setRows(rows, owner.selectedMidiGuide);
  owner.midiGuidePanel.setCompanionPresences(owner.midiGuideStore->getCompanionPresences());
  owner.midiGuidePanel.setGhostsVisible(owner.showMidiGuideGhosts);

  // The canvas gets one layer per source, in publication order. The ACTIVE one
  // is the selected row; the eye is effective = master && per-source (D-401 §6).
  owner.hasMidiGuideSpan = false;
  const HostTempoMap fallback = HostTempoMap::constant(
      owner.cachedHostTempoBpm, owner.cachedHostBeatNumerator,
      owner.cachedHostBeatDenominator);
  const auto &tempo = activeTempoMapForGuide(owner.hostTempoMap, fallback);

  std::vector<MidiGuideLayer> layers;
  if (owner.documentMidiGuides != nullptr)
    layers = buildMidiGuideLayers(*owner.documentMidiGuides,
                                  owner.selectedMidiGuide,
                                  owner.showMidiGuideGhosts, tempo, colourOf);
  // Published by guide_debug: the generation the canvas was last built from, so
  // "not drawn yet" can be told from "not loaded" (D-374).
  owner.midiGuideLayersGeneration = owner.midiGuideStore->generation();
  owner.pianoRoll.setMidiGuideLayers(std::move(layers));

  const auto *guide = owner.documentMidiGuides != nullptr
                          ? owner.documentMidiGuides->guideAt(owner.selectedMidiGuide)
                          : nullptr;
  if (guide != nullptr)
  {
    // V8/D-410 §C.3: the details line (notes, last update, "changed since you
    // applied it", the draw cap) is gone: the author asked for no information
    // under the rows. What is left is the transient status message, which only
    // reports failures (a rejected file, a read-only row).

    // V4c-b: the span comes from the guide model, not from the ghost layer,
    // so the "Show guide" button works with the ghosts tick on or off.
    const auto guideGhosts = midiGuideGhostsFor(*guide, tempo);
    if (!guideGhosts.empty())
    {
      owner.hasMidiGuideSpan = true;
      owner.midiGuideHostStart = guideGhosts.front().startHostSeconds;
      owner.midiGuideHostEnd = guideGhosts.front().endHostSeconds;
      owner.midiGuidePitchMin = guideGhosts.front().pitch;
      owner.midiGuidePitchMax = guideGhosts.front().pitch;
      for (const auto &ghost : guideGhosts)
      {
        owner.midiGuideHostStart = std::min(owner.midiGuideHostStart, ghost.startHostSeconds);
        owner.midiGuideHostEnd = std::max(owner.midiGuideHostEnd, ghost.endHostSeconds);
        owner.midiGuidePitchMin = std::min(owner.midiGuidePitchMin, ghost.pitch);
        owner.midiGuidePitchMax = std::max(owner.midiGuidePitchMax, ghost.pitch);
      }
    }
  }

  // R7 (D-360): a sidecar that was rejected (corrupt, or another project's)
  // falls back to the Project copy; the rejection is shown once, here, where
  // the list is drawn, and the load itself keeps going.
  const auto warning = owner.midiGuideStore->takePersistenceWarning();
  if (warning.isNotEmpty())
    owner.midiGuidePanel.setStatusText(warning);
}

void MidiGuideController::applyMidiGuide()
{
  // R9 (D-362): Apply is SCOPE=A by default: the guide belongs to the track, so
  // the button applies to every item of the track. R1's active-item behaviour is
  // still reachable through the local channel with scope="active".
  owner.applyMidiGuideWithScope("track");
}

juce::var
MidiGuideController::applyMidiGuideWithScope(const juce::String &requestedScope)
{
  const juce::String scope = requestedScope == "active" ? "active" : "track";

  // Published by the local channel: what was applied, what was skipped and by
  // which reason, the undo step's name and the items that were touched.
  auto *reportObject = new juce::DynamicObject();
  reportObject->setProperty("scope", scope);
  reportObject->setProperty("matched", 0);
  reportObject->setProperty("changed", 0);
  auto *skipped = new juce::DynamicObject();
  skipped->setProperty("no_item", 0);
  skipped->setProperty("not_analyzed", 0);
  skipped->setProperty("different_source", 0);
  skipped->setProperty("no_match", 0);
  reportObject->setProperty("skipped", juce::var(skipped));
  reportObject->setProperty("undo_name", juce::String());
  reportObject->setProperty("items", juce::var(juce::Array<juce::var>()));
  reportObject->setProperty("render_path_missing", false);
  juce::var report(reportObject);

  auto *project = owner.getProject();
  if (project == nullptr)
    return report;

  // R5b/D-356: the guide is the document's; the store is the only read path.
  const auto *guide = owner.midiGuideStore->at(owner.selectedMidiGuide);
  if (guide == nullptr)
  {
    owner.midiGuidePanel.setStatusText(TR("midi.empty"));
    return report;
  }
  if (guide->notes.empty())
    return report;
  // V2/D-401 §7: only the guide of the HOST track may be applied. Another
  // track's guide is a read-only ghost... unless its effective name links it to
  // a voice track (0.6.4). The link activates that voice first and retries once
  // the host has published it; ambiguous names stay read-only.
  const auto panelRows = owner.midiGuidePanel.getRows();
  const bool hasRow = owner.selectedMidiGuide >= 0 &&
                      owner.selectedMidiGuide < static_cast<int>(panelRows.size());
  if (!owner.midiGuideStore->canApplyAt(owner.selectedMidiGuide))
  {
    if (!hasRow)
    {
      reportObject->setProperty("read_only", true);
      owner.midiGuidePanel.setStatusText("guide of another track (read-only)");
      return report;
    }
    const auto &row = panelRows[static_cast<size_t>(owner.selectedMidiGuide)];
    if (!row.linked || row.linkedTrackKey.isEmpty())
    {
      reportObject->setProperty("read_only", true);
      owner.midiGuidePanel.setStatusText(
          row.ambiguousLink ? "nombre compartido por varias voces"
                            : "guide of another track (read-only)");
      return report;
    }
    if (owner.activeTrackKey != row.linkedTrackKey)
    {
      if (owner.linkedMidiApplyPending)
        return report;
      owner.linkedMidiApplyPending = true;
      const auto targetKey = row.linkedTrackKey;
      if (owner.trackListPanel.onTrackSelected)
        owner.trackListPanel.onTrackSelected(targetKey);
      juce::Component::SafePointer<MainComponent> safe(&owner);
      auto attempts = std::make_shared<int>(0);
      juce::Timer::callAfterDelay(
          180,
          [safe, targetKey, attempts]()
          {
            if (safe == nullptr)
              return;
            if (safe->activeTrackKey == targetKey ||
                (safe->selectedMidiGuide >= 0 &&
                 safe->midiGuideStore->canApplyAt(safe->selectedMidiGuide)))
            {
              safe->linkedMidiApplyPending = false;
              MidiGuideController(*safe).applyMidiGuideWithScope("track");
              return;
            }
            if (++(*attempts) < 20)
            {
              juce::Component::SafePointer<MainComponent> again = safe;
              juce::Timer::callAfterDelay(
                  150,
                  [again, targetKey, attempts]()
                  {
                    if (again == nullptr)
                      return;
                    if (again->activeTrackKey == targetKey ||
                        (again->selectedMidiGuide >= 0 &&
                         again->midiGuideStore->canApplyAt(again->selectedMidiGuide)))
                    {
                      again->linkedMidiApplyPending = false;
                      MidiGuideController(*again).applyMidiGuideWithScope("track");
                    }
                    else if (++(*attempts) >= 20)
                      again->linkedMidiApplyPending = false;
                    else
                    {
                      juce::Component::SafePointer<MainComponent> retry = again;
                      juce::Timer::callAfterDelay(
                          150,
                          [retry, targetKey, attempts]()
                          {
                            if (retry == nullptr)
                              return;
                            if (retry->activeTrackKey == targetKey ||
                                (retry->selectedMidiGuide >= 0 &&
                                 retry->midiGuideStore->canApplyAt(retry->selectedMidiGuide)))
                            {
                              retry->linkedMidiApplyPending = false;
                              MidiGuideController(*retry).applyMidiGuideWithScope("track");
                            }
                            else
                              retry->linkedMidiApplyPending = false;
                          });
                    }
                  });
            }
            else
              safe->linkedMidiApplyPending = false;
          });
      owner.midiGuidePanel.setStatusText("Activando la voz vinculada...");
      return report;
    }
    // Active track is already the linked voice but the store has not rebound
    // yet: refuse this pass; the host publish will make it the host guide.
    reportObject->setProperty("read_only", true);
    return report;
  }

  const HostTempoMap fallback = HostTempoMap::constant(
      owner.cachedHostTempoBpm, owner.cachedHostBeatNumerator, owner.cachedHostBeatDenominator);
  const auto &tempo = activeTempoMapForGuide(owner.hostTempoMap, fallback);

  if (scope == "active")
  {
    // R1/D-313: unchanged. The source window is the ARA playback region this
    // project holds; the host window is that interval on the timeline, where
    // the guide slots live.
    const auto windows =
        midiGuideScopeWindowsFor(*project, owner.pianoRoll.projectToTimeline(0.0));
    auto plan = planMidiGuideScope(*project, *guide, tempo, windows, SAMPLE_RATE,
                                   HOP_SIZE);

    const int skippedOutside =
        !windows.valid ? 0
                       : static_cast<int>(plan.report.guideNotes) -
                             static_cast<int>(plan.slots.size());
    skipped->setProperty("no_item", skippedOutside);

    if (windows.valid && plan.slots.empty())
    {
      // Nothing to match inside the active item: say so and touch nothing, so
      // the audio is not marked dirty for a no-op. R5b/D-356: the two windows
      // are named, not crossed: %1-%2 are the GUIDE's host span, %3-%4 the
      // active item's host span (its source window is the same interval minus
      // the offset, so it is not repeated here).
      juce::String outside = TR("midi.outside_item");
      outside = outside.replace(
          "%1", juce::String(plan.report.guideHostStartSeconds, 3));
      outside = outside.replace(
          "%2", juce::String(plan.report.guideHostEndSeconds, 3));
      outside = outside.replace(
          "%3", juce::String(windows.hostStartSeconds(), 3));
      outside = outside.replace("%4",
                                juce::String(windows.hostEndSeconds(), 3));
      owner.midiGuidePanel.setStatusText(outside);
      return report;
    }

    auto &notes = project->getNotes();
    const auto &changes = plan.changes;

    int matched = 0;
    int changed = 0;
    if (!changes.empty())
    {
      std::vector<Note *> targetNotes;
      std::vector<float> oldMidis, newMidis, oldSources, newSources;
      targetNotes.reserve(changes.size());

      for (const auto &change : changes)
      {
        auto &note = notes[static_cast<size_t>(change.noteIndex)];

        const float oldMidi = note.getMidiNote();
        const float oldSource = note.getLastNonMacroMidiNote();
        const float target = static_cast<float>(change.targetPitch);
        // D-312: only the centre moves. sourceAfterEdit keeps the Correct Pitch
        // reference consistent, exactly like a drag; deltaPitch and pitchOffset
        // are never touched here.
        const float newSource = NotePitch::sourceAfterEdit(
            *project, note, oldSource, oldMidi, target);

        targetNotes.push_back(&note);
        oldMidis.push_back(oldMidi);
        newMidis.push_back(target);
        oldSources.push_back(oldSource);
        newSources.push_back(newSource);
        if (std::abs(target - oldMidi) > 1.0e-4f)
          ++changed;
      }

      matched = static_cast<int>(targetNotes.size());
      const juce::String undoName = juce::String(TR("midi.apply")) + " MIDI";
      auto action = std::make_unique<MidiGuideApplyAction>(
          std::move(targetNotes), std::move(oldMidis), std::move(newMidis),
          std::move(oldSources), std::move(newSources),
          [&owner = owner](const std::vector<Note *> &)
          {
            // D-285: moving the centres without rebuilding the base leaves the
            // white curve at the old pitch (measured: 4,4 st of disagreement
            // after one apply). undoing a guide has to rebuild it too, so it
            // lives in the action's callback, not in the commit path.
            if (auto *changedProject = owner.getProject())
              PitchCurveProcessor::rebuildBaseFromNotes(*changedProject);
            owner.pianoRoll.repaint();
            owner.pianoRollView.repaint();
          },
          undoName);
      action->redo();
      if (owner.undoManager)
        owner.undoManager->addAction(std::move(action));

      owner.markRenderDirty();
      owner.notifyProjectDataChanged();
      // D-247: every path that marks the audio dirty must ask for the render.
      if (owner.isPluginMode() && owner.onPitchEditFinished)
        owner.onPitchEditFinished();

      reportObject->setProperty("undo_name", undoName);
    }

    reportObject->setProperty("matched", matched);
    reportObject->setProperty("changed", changed);
    // The edit layer of the active item, if the document index knows it.
    juce::Array<juce::var> items;
    if (owner.documentNoteIndex != nullptr)
      for (const auto &region : owner.documentNoteIndex->regions)
        if (region.project == project)
        {
          items.add(region.modificationKey);
          break;
        }
    reportObject->setProperty("items", juce::var(items));

    juce::String status;
    status << matched << "/" << static_cast<int>(plan.audio.size()) << " "
           << (matched == 1 ? "note" : "notes");
    owner.midiGuidePanel.setStatusText(status);
    // R10/D-363: the guide is now the one that was applied; the panel's
    // "changed since applied" warning clears until the live file changes.
    owner.lastAppliedMidiGuideHash = midiGuideLive::contentHash(*guide);
    owner.refreshMidiGuideUi();
    return report;
  }

  // SCOPE=A (D-361/D-362): every item of the track, whatever source it shows.
  // The index is the document's own enumeration; in clip mode (no index) the
  // one project this instance holds is the whole track.
  std::vector<GuideApplicationRegion> regions;
  if (owner.documentNoteIndex != nullptr)
  {
    regions.reserve(owner.documentNoteIndex->regions.size());
    for (const auto &region : owner.documentNoteIndex->regions)
    {
      GuideApplicationRegion entry;
      entry.modificationKey = region.modificationKey;
      entry.sourceKey = region.sourceKey;
      entry.hostStartSeconds = region.hostStartSeconds;
      entry.hostEndSeconds = region.hostEndSeconds;
      entry.sourceStartSeconds = region.sourceStartSeconds;
      entry.sourceEndSeconds = region.sourceEndSeconds;
      entry.offsetSeconds = region.offsetSeconds;
      entry.project = region.project;
      regions.push_back(entry);
    }
  }
  if (regions.empty())
  {
    GuideApplicationRegion entry;
    entry.modificationKey = "active";
    const auto windows =
        midiGuideScopeWindowsFor(*project, owner.pianoRoll.projectToTimeline(0.0));
    if (windows.valid)
    {
      entry.hostStartSeconds = windows.hostStartSeconds();
      entry.hostEndSeconds = windows.hostEndSeconds();
      entry.sourceStartSeconds = windows.sourceStartSeconds;
      entry.sourceEndSeconds = windows.sourceEndSeconds;
      entry.offsetSeconds = windows.offsetSeconds;
    }
    else
    {
      // No ARA window: the guide resolves against the whole project, which is
      // what R1 does when its windows are invalid.
      entry.hostStartSeconds = -1.0e9;
      entry.hostEndSeconds = 1.0e9;
      entry.offsetSeconds = 0.0;
    }
    entry.project = project;
    regions.push_back(entry);
  }

  MidiGuideSampling sampling;
  sampling.sampleRate = SAMPLE_RATE;
  sampling.hopSize = HOP_SIZE;
  const auto plan = planGuideApplication(*guide, tempo, regions, sampling);

  const juce::String undoName = TR("midi.undo_track");
  auto result = owner.pianoRoll.applyMidiGuidePlanToTrack(plan, undoName);

  reportObject->setProperty("matched", result.matchedNotes);
  reportObject->setProperty("changed", result.changedNotes);
  skipped->setProperty("no_item", result.skippedNoItem);
  skipped->setProperty("not_analyzed", result.skippedNotAnalyzed);
  skipped->setProperty("different_source", result.skippedDifferentSource);
  skipped->setProperty("no_match", result.skippedNoMatch);
  reportObject->setProperty("undo_name", result.undoName);
  reportObject->setProperty("render_path_missing", result.renderPathMissing);
  juce::Array<juce::var> touched;
  for (const auto &key : result.modificationKeys)
    touched.add(key);
  reportObject->setProperty("items", juce::var(touched));

  juce::String status;
  if (result.renderPathMissing)
  {
    status = TR("midi.track_render_missing");
  }
  else if (result.changedNotes == 0)
  {
    status = TR("midi.track_nothing");
    status = status.replace("%1", juce::String(result.skippedNoItem));
    status = status.replace("%2", juce::String(result.skippedNotAnalyzed));
    status = status.replace("%3", juce::String(result.skippedDifferentSource));
    status = status.replace("%4", juce::String(result.skippedNoMatch));
  }
  else
  {
    status = TR("midi.track_applied");
    status = status.replace("%1", juce::String(result.matchedNotes));
    status = status.replace("%2", juce::String(result.changedNotes));
    status = status.replace(
        "%3", juce::String(static_cast<int>(result.modificationKeys.size())));
    status = status.replace("%4", juce::String(result.skippedNoItem));
    status = status.replace("%5", juce::String(result.skippedNotAnalyzed));
    status = status.replace("%6", juce::String(result.skippedDifferentSource));
    status = status.replace("%7", juce::String(result.skippedNoMatch));
  }
  owner.midiGuidePanel.setStatusText(status);
  // R10/D-363: apply marks this guide as the applied one; changing the live
  // file afterwards is what raises the warning, not the apply itself.
  owner.lastAppliedMidiGuideHash = midiGuideLive::contentHash(*guide);
  owner.refreshMidiGuideUi();
  return report;
}

