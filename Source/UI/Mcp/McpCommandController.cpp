// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// The local MCP channel: the poll tick, its instance heartbeat, the
// request/response files and the command handlers that read or animate the
// editor. Moved out of MainComponent.cpp without changing command names,
// JSON shape, error texts, ids or undo semantics. The state and debug
// handlers live in McpStateHandlers.cpp; MainComponent keeps the state.

#include "McpCommandController.h"
#include "McpControlFile.h"

#include "../Main/MidiGuideController.h"
#include "../../Models/MidiGuideLayers.h"
#include "../../Models/MidiGuideRegionScope.h"
#include "../../Utils/Core/AppLogger.h"

void McpCommandController::poll()
{
  jassert(juce::MessageManager::getInstance()->isThisTheMessageThread());
  const auto now = juce::Time::getMillisecondCounter();
  if (now - owner.mcpLastPollMs < 100)
    return;
  const auto dir = getMcpControlDirectory();
  if (!dir.isDirectory())
    return;
  owner.mcpLastPollMs = now;

  auto *project = owner.getProject();
  if ((owner.renderState.mcpRenderPending && now - owner.mcpLastHeartbeatMs >= 100) ||
      now - owner.mcpLastHeartbeatMs >= 1000)
  {
    owner.mcpLastHeartbeatMs = now;
    auto instance = new juce::DynamicObject();
    instance->setProperty("instance_id", owner.mcpInstanceId);
#ifdef TUNEX_VERSION_STRING
    instance->setProperty("plugin_version", TUNEX_VERSION_STRING);
#endif
    instance->setProperty("plugin_editor_open", true);
    instance->setProperty("project_loaded", project != nullptr);
    instance->setProperty("project_notes", project
        ? static_cast<int>(project->getNotes().size()) : 0);
    instance->setProperty("render_pending", owner.renderState.mcpRenderPending);
    instance->setProperty("render_generation", static_cast<int>(owner.renderState.generation));
    // D-266 (T6): estado unico derivado y datos del pase en vuelo.
    instance->setProperty("render_phase",
                          RenderState::phaseName(owner.renderState.phase()));
    instance->setProperty("pass_revision",
                          static_cast<juce::int64>(owner.renderState.passRevision));
    instance->setProperty("pass_start_frame", owner.renderState.passStartFrame);
    instance->setProperty("pass_end_frame", owner.renderState.passEndFrame);
    instance->setProperty("edit_scheduled", owner.renderState.editRenderScheduled);
    instance->setProperty("edit_in_flight", owner.renderState.editRenderInFlight);
    instance->setProperty("flush_chain_active", owner.renderState.flushChainActive);
    instance->setProperty("deferred_pending", owner.renderState.deferredRenderPending);
    // D-285/2: por que sigue sucio. Sin esto, un estado `Dirty` sin nada en
    // vuelo obliga a adivinar cual de las dos marcas queda puesta.
    instance->setProperty("dirty_notes", project ? project->hasDirtyNotes() : false);
    instance->setProperty("f0_dirty", project ? project->hasF0DirtyRange() : false);
    instance->setProperty("deferred_blocks", owner.deferredRenders.dirtyBlockCount());
    instance->setProperty("dirty_revision",
                          static_cast<juce::int64>(owner.dirtyRevision));
    // D-287: revision que representa el audio publicado. Si es menor que
    // `dirty_revision`, el audio va por detras del modelo; el catch-up lo
    // vuelve a pedir y este par lo deja medido en vez de oido.
    instance->setProperty("published_revision",
                          static_cast<juce::int64>(owner.publishedRevision));
    instance->setProperty("audio_stale", owner.publishedRevision < owner.dirtyRevision);
    // D-290: pases de la cadena para esta revision. Si llega al tope, el editor
    // suelta la cadena en vez de re-lanzarse sin fin.
    instance->setProperty("chain_passes",
                          owner.chainPassesRevision == owner.dirtyRevision
                              ? owner.chainPassesForRevision
                              : 0);
    // D-291: pases que tuvieron que escribirse por nota porque el commit por
    // bloque salia vacio (override obsoleto). Si sube, el recorrido D-197 pide
    // un rango que ya no cubre ninguna nota sucia.
    instance->setProperty("fallback_commits",
                          IncrementalSynthesizer::getFallbackCommitCount());
    // D-509: estado de la cache de bloques del vocoder (solo lectura). Permite
    // medir hits/misses reales sin instrumentar el motor.
    if (owner.editorController != nullptr)
    {
      if (auto *synth = owner.editorController->getIncrementalSynth())
      {
        const auto cache = synth->getBlockCacheStats();
        instance->setProperty("block_cache_hits",
                              static_cast<juce::int64>(cache.hits));
        instance->setProperty("block_cache_misses",
                              static_cast<juce::int64>(cache.misses));
        instance->setProperty("block_cache_stores",
                              static_cast<juce::int64>(cache.stores));
        instance->setProperty("block_cache_bytes",
                              static_cast<juce::int64>(cache.bytes));
        instance->setProperty("block_cache_last_miss_mel",
                              static_cast<juce::int64>(cache.lastMissMelHash));
        instance->setProperty("block_cache_last_miss_f0",
                              static_cast<juce::int64>(cache.lastMissF0Hash));
      }
    }
    instance->setProperty("last_retry_revision",
                          static_cast<juce::int64>(owner.lastRetryRevision));
    instance->setProperty("retry_attempts", owner.retryAttemptsForRevision);
    // D-285/2 y D-286: cuanto se desvia la BASE del centro de cada nota
    // (semitonos). Si no es ~0, la base quedo desfasada y se ve la curva en
    // otro sitio que las notas. La vibracion del delta no cuenta.
    instance->setProperty("curve_vs_notes_st",
                          project ? project->maxCurveNotesDisagreement() : 0.0f);
    instance->setProperty("curve_repair_attempts", owner.curveRepairAttempts);
    // D-285/3: ultimo gesto del historial. Si la curva se desfasa, esto dice
    // cual fue el gesto que lo hizo sin tener que adivinarlo.
    instance->setProperty("undo_name",
                          owner.undoManager ? owner.undoManager->getUndoName() : juce::String());
    instance->setProperty("redo_name",
                          owner.undoManager ? owner.undoManager->getRedoName() : juce::String());
    // D-266: invariante de reposo del lado de la UI. `backendFlushActive`
    // vive en el procesador (PluginProcessor) y no es visible desde aqui: se
    // verifica por la traza de D-264, no por este canal. Se publica aparte
    // `flush_chain_active`, que es el flush de la UI.
    instance->setProperty("quiescent",
                          owner.renderState.isQuiescent(project ? project->hasDirtyNotes() : false,
                                                  project ? project->hasF0DirtyRange() : false,
                                                  false));
    // D-174: read the engine this instance will render with. The document
    // value is what survives save/reopen; "none" means it follows the shared
    // preference (legacy document).
    instance->setProperty(
        "synthesis_engine",
        synthesisEngineTypeToString(owner.editorController
                                        ? owner.editorController->getSynthesisEngineType()
                                        : defaultSynthesisEngineType()));
    const auto documentEngine =
        project != nullptr ? project->getSynthesisEngine() : std::nullopt;
    instance->setProperty(
        "document_synthesis_engine",
        documentEngine ? synthesisEngineTypeToString(*documentEngine)
                       : juce::String("none"));
    writeMcpJsonAtomically(
        dir.getChildFile("instance_" + owner.mcpInstanceId + ".json"),
        juce::var(instance));
  }

  const auto requests = dir.findChildFiles(juce::File::findFiles, false,
                                            "request_*.json");
  for (const auto &requestFile : requests)
  {
    const auto request = juce::JSON::parse(requestFile.loadFileAsString());
    if (!request.isObject() || request.getProperty("target_instance", "").toString() != owner.mcpInstanceId)
      continue;

    const auto requestId = request.getProperty("request_id", "").toString();
    if (requestId.isEmpty() || requestId.containsAnyOf("/\\:*?\"<>|"))
      continue;
    auto response = new juce::DynamicObject();
    response->setProperty("request_id", requestId);
    response->setProperty("instance_id", owner.mcpInstanceId);
    response->setProperty("ok", false);

    const auto command = request.getProperty("command", "").toString();
    // T1: despacho por tabla. Nombres, JSON, errores y undo no cambian.
    struct McpCommandEntry
    {
      const char *name;
      void (MainComponent::*handler)(MainComponent::McpCommandContext &);
      bool requiresProject;
    };
    static const McpCommandEntry kMcpCommands[] = {
      {"list_notes", &MainComponent::handleMcpListNotes, true},
      {"tempo_map", &MainComponent::handleMcpTempoMap, true},
      {"midi_guides", &MainComponent::handleMcpMidiGuides, true},
      {"guide_debug", &MainComponent::handleMcpGuideDebug, true},
      {"view_set", &MainComponent::handleMcpViewSet, false},
      {"notes_debug", &MainComponent::handleMcpNotesDebug, false},
      {"grid_debug", &MainComponent::handleMcpGridDebug, true},
      {"sync_midi_guides", &MainComponent::handleMcpSyncMidiGuides, true},
      {"apply_midi_guide", &MainComponent::handleMcpApplyMidiGuide, true},
      {"undo", &MainComponent::handleMcpUndoRedo, true},
      {"redo", &MainComponent::handleMcpUndoRedo, true},
      {"show_rail_panel", &MainComponent::handleMcpShowRailPanel, true},
      {"list_note_modulators", &MainComponent::handleMcpListNoteModulators, true},
      {"dump_curve", &MainComponent::handleMcpDumpCurve, true},
      {"set_note_midi", &MainComponent::handleMcpSetNoteMidi, true},
      {"set_note_engine", &MainComponent::handleMcpSetNoteEngine, true},
      {"set_bypass", &MainComponent::handleMcpSetBypass, true},
      {"click_bypass", &MainComponent::handleMcpClickBypass, true},
{"audition_note", &MainComponent::handleMcpAuditionNote, false},
      {"reset_notes", &MainComponent::handleMcpResetNotes, true},
      {"probe_audio", &MainComponent::handleMcpProbeAudio, true},
      {"dump_audio", &MainComponent::handleMcpDumpAudio, true},
      {"set_synthesis_engine", &MainComponent::handleMcpSetSynthesisEngine, true},
      {"reset_ui_trace", &MainComponent::handleMcpResetUiTrace, false},
      {"paint_history", &MainComponent::handleMcpPaintHistory, false},
      {"ui_state", &MainComponent::handleMcpUiState, false},
    };
    const McpCommandEntry *entry = nullptr;
    for (const auto &candidate : kMcpCommands)
      if (command == candidate.name)
      {
        entry = &candidate;
        break;
      }

    // Mismo orden que antes: sin proyecto, el error de proyecto manda; con
    // proyecto, una orden desconocida devuelve el error de comando desconocido.
    const bool allowedWithoutProject =
        entry != nullptr && !entry->requiresProject;
    if (project == nullptr && !allowedWithoutProject)
      response->setProperty("error",
                            "El editor no tiene un proyecto analizado.");
    else if (entry == nullptr)
      response->setProperty("error", "Comando MCP desconocido.");
    else
    {
      MainComponent::McpCommandContext ctx{request, *response, project};
      (owner.*(entry->handler))(ctx);
    }

    const auto responseFile = dir.getChildFile("response_" + requestId + ".json");
    writeMcpJsonAtomically(responseFile, juce::var(response));
    requestFile.deleteFile();
  }
}

void McpCommandController::writeViewReport(juce::DynamicObject &out)
{
  const auto range = owner.pianoRoll.getVisibleProjectRange();
  const auto &ghosts = owner.pianoRoll.getMidiGuideGhosts();
  const double offset = owner.pianoRoll.projectToTimeline(0.0);
  const double pitchPps =
      std::max(1.0, static_cast<double>(owner.pianoRoll.getPixelsPerSemitone()));
  const double pitchTop =
      static_cast<double>(MAX_MIDI_NOTE) -
      owner.pianoRoll.getScrollY() / pitchPps;
  const double pitchBottom =
      static_cast<double>(MAX_MIDI_NOTE) -
      (owner.pianoRoll.getScrollY() +
       static_cast<double>(owner.pianoRoll.getVisibleContentHeight())) /
          pitchPps;
  double ghostPitchMin = 0.0;
  double ghostPitchMax = 0.0;
  if (!ghosts.empty())
  {
    ghostPitchMin = ghosts.all().front().pitch;
    ghostPitchMax = ghosts.all().front().pitch;
    for (const auto &ghost : ghosts.all())
    {
      ghostPitchMin = std::min(ghostPitchMin,
                               static_cast<double>(ghost.pitch));
      ghostPitchMax = std::max(ghostPitchMax,
                               static_cast<double>(ghost.pitch));
    }
  }

  out.setProperty("view_pps",
                  static_cast<double>(owner.pianoRoll.getPixelsPerSecond()));
  out.setProperty("view_scroll_x", owner.pianoRoll.getScrollX());
  out.setProperty("view_visible_width",
                  owner.pianoRoll.getVisibleContentWidth());
  out.setProperty("view_project_start", range.first);
  out.setProperty("view_project_end", range.second);
  out.setProperty("view_host_start",
                  owner.pianoRoll.projectToTimeline(range.first));
  out.setProperty("view_host_end",
                  owner.pianoRoll.projectToTimeline(range.second));
  out.setProperty("view_pitch_top", pitchTop);
  out.setProperty("view_pitch_bottom", pitchBottom);
  out.setProperty(
      "ghost_in_view",
      static_cast<int>(owner.pianoRoll.getMidiGuideGhostsInViewCount()));
  out.setProperty(
      "ghost_visible",
      static_cast<int>(owner.pianoRoll.getMidiGuideGhostsVisibleCount()));
  out.setProperty("ghost_painted_last",
                  owner.pianoRoll.getMidiGuideGhostsPaintedLast());
  out.setProperty("ghost_project_first",
                  ghosts.empty() ? 0.0
                                 : ghosts.firstHostSeconds() - offset);
  out.setProperty("ghost_project_last",
                  ghosts.empty() ? 0.0
                                 : ghosts.lastHostSeconds() - offset);
  out.setProperty("ghost_pitch_min", ghostPitchMin);
  out.setProperty("ghost_pitch_max", ghostPitchMax);
  out.setProperty("active_offset", offset);
  out.setProperty("track_view", owner.pianoRoll.isTrackViewMode());
}

void McpCommandController::handleGuideDebug(MainComponent::McpCommandContext &ctx)
{
  auto *response = &ctx.response;
  response->setProperty("companion_presence_text", owner.midiGuidePanel.getCompanionPresenceText());

  // R1: the same windowing Apply uses, published read-only so the region
  // scope can be checked from outside (no keyboard/mouse scripting, D-126).
  auto *responseProject = owner.getProject();
  if (responseProject == nullptr)
  {
    response->setProperty("ok", false);
  }
  else
  {
    // R5b/D-356: the guide comes from the document store, not from the
    // active Project's cache, so this report is the same on every item.
    const auto &snapshot = owner.midiGuideStore->publish();
    const auto *guide = snapshot != nullptr
                            ? snapshot->guideAt(owner.selectedMidiGuide)
                            : nullptr;
    const bool hasGuide = guide != nullptr && !guide->notes.empty();
    const double offset = owner.pianoRoll.projectToTimeline(0.0);
    const auto windows = midiGuideScopeWindowsFor(*responseProject, offset);

    response->setProperty("region_valid", windows.valid);
    response->setProperty("active_offset", offset);
    response->setProperty("active_region_source_start",
                          windows.sourceStartSeconds);
    response->setProperty("active_region_source_end",
                          windows.sourceEndSeconds);
    response->setProperty("active_region_host_start",
                          windows.hostStartSeconds());
    response->setProperty("active_region_host_end",
                          windows.hostEndSeconds());
    response->setProperty("guide_index", owner.selectedMidiGuide);
    response->setProperty("guide_count",
                          snapshot != nullptr ? snapshot->guideCount() : 0);
    response->setProperty("guide_id",
                          snapshot != nullptr && hasGuide
                              ? snapshot->guides[static_cast<size_t>(
                                    owner.selectedMidiGuide)].id
                              : juce::String());
    response->setProperty("has_guide", hasGuide);
    // Stable shape: the probe can read these even with no guide selected.
    response->setProperty("guide_notes", 0);
    response->setProperty("guide_host_start", 0.0);
    response->setProperty("guide_host_end", 0.0);
    response->setProperty("guide_notes_in_region", 0);
    response->setProperty("matched_in_region", 0);
    response->setProperty("matched_outside_region", 0);
    response->setProperty("changes_in_region", 0);
    response->setProperty("audio_notes_in_region", 0);
    // R2: the ghost list as the canvas holds it (host seconds), so the
    // item-change check can read it without the UI (D-126).
    const auto &ghosts = owner.pianoRoll.getMidiGuideGhosts();
    response->setProperty("ghost_count",
                          static_cast<int>(ghosts.size()));
    response->setProperty("ghost_host_first", ghosts.firstHostSeconds());
    response->setProperty("ghost_host_last", ghosts.lastHostSeconds());
    // V1: the visible window and what was really painted (see
    // PianoRollComponent::getVisibleProjectRange).
    writeViewReport(*response);

    // V3/D-403: one entry per source in publication order. Identity comes from
    // the store; in_view/painted from the canvas layers, so a canvas that has
    // not refreshed yet reports 0/0 instead of guessing. `visible` is the
    // EFFECTIVE value (master && per-source), D-401 §6.
    const auto sourceReports = owner.pianoRoll.getMidiGuideSourceReports();
    juce::Array<juce::var> sourcesArray;
    int drawnVisible = 0;
    if (snapshot != nullptr)
    {
      for (const auto &ref : snapshot->guides)
      {
        const MidiGuideSourceReport *report = nullptr;
        for (const auto &candidate : sourceReports)
          if (candidate.sourceId == ref.id)
          {
            report = &candidate;
            break;
          }

        auto *sourceObject = new juce::DynamicObject();
        sourceObject->setProperty("source_id", ref.id);
        sourceObject->setProperty("track_key", ref.trackKey);
        sourceObject->setProperty("source_origin", ref.sourceOrigin);
        sourceObject->setProperty("track_name", ref.trackName);
        sourceObject->setProperty("role", ref.role);
        sourceObject->setProperty(
            "colour", report != nullptr ? report->colour : ref.colour);
        const bool visible =
            report != nullptr
                ? report->visible
                : (owner.showMidiGuideGhosts && ref.visible);
        sourceObject->setProperty("visible", visible);
        sourceObject->setProperty("notes", ref.notes);
        sourceObject->setProperty(
            "in_view",
            report != nullptr ? static_cast<int>(report->inView) : 0);
        sourceObject->setProperty(
            "painted", report != nullptr ? report->painted : 0);
        sourceObject->setProperty(
            "active", report != nullptr ? report->active : false);
        sourceObject->setProperty("host", ref.host);
        sourceObject->setProperty(
            "drawn", report != nullptr ? report->drawn : false);
        sourcesArray.add(juce::var(sourceObject));
        if (report != nullptr && report->visible && report->drawn)
          ++drawnVisible;
      }
    }
    response->setProperty("sources", juce::var(sourcesArray));
    response->setProperty("sources_drawn", drawnVisible);
    response->setProperty("sources_cap", kMaxDrawnMidiGuideSources);
    // The store generation the canvas layers were built from (D-374).
    response->setProperty(
        "layers_generation",
        static_cast<juce::int64>(owner.midiGuideLayersGeneration));

    // V4c-c: the last "Show guide" plan. reveal_count only moves on a real
    // press, so "pressed but nothing moved" and "not pressed" differ.
    response->setProperty("reveal_count", owner.midiGuideRevealCount);
    response->setProperty("reveal_from_model", owner.midiGuideRevealFromModel);
    response->setProperty("reveal_scroll_requested",
                          owner.midiGuideRevealScrollRequested);
    response->setProperty("reveal_scroll_x", owner.midiGuideRevealScrollX);
    response->setProperty("reveal_pitch_min", owner.midiGuideRevealPitchMin);
    response->setProperty("reveal_pitch_max", owner.midiGuideRevealPitchMax);

    // V3/D-374: "not in view" versus "not loaded". store_generation and
    // loaded_from_disk describe the document's store even when the canvas
    // has not refreshed yet; guide_origin says where the selected guide
    // came from (document sidecar / live scan / file import / legacy).
    response->setProperty(
        "store_generation",
        static_cast<juce::int64>(owner.midiGuideStore->generation()));
    response->setProperty("document_key", owner.midiGuideStore->getDocumentKey());
    response->setProperty("track_key", owner.midiGuideStore->getTrackKey());
    response->setProperty("loaded_from_disk", owner.midiGuideStore->isFromDisk());
    response->setProperty("disk_authoritative",
                          owner.midiGuideStore->isDiskAuthoritative());
    response->setProperty(
        "guide_origin",
        snapshot != nullptr && hasGuide
            ? snapshot->guides[static_cast<size_t>(owner.selectedMidiGuide)].origin
            : juce::String());
    // Read-only: the UI consumes the warning once; a probe must not eat it.
    response->setProperty("sidecar_warning",
                          owner.midiGuideStore->peekPersistenceWarning());
    // V5/D-405 §7: live guides the last scan moved out of a bucket that did not
    // own them (the pre-V5 mis-routing measured in the real project). Its own
    // field, so an empty list is "nothing to migrate" and not "no scan yet".
    {
      const auto &pruned = owner.midiGuideStore->getLastPrunedLiveIds();
      juce::Array<juce::var> prunedArray;
      for (const auto &id : pruned)
        prunedArray.add(juce::String(id));
      response->setProperty("pruned_live_guides",
                            static_cast<int>(pruned.size()));
      response->setProperty("pruned_live_ids", juce::var(prunedArray));
    }

    if (hasGuide)
    {
      const HostTempoMap fallback = HostTempoMap::constant(
          owner.cachedHostTempoBpm, owner.cachedHostBeatNumerator,
          owner.cachedHostBeatDenominator);
      const auto &tempo = activeTempoMapForGuide(owner.hostTempoMap, fallback);
      const auto plan = planMidiGuideScope(
          *responseProject, *guide, tempo, windows, SAMPLE_RATE, HOP_SIZE);

      response->setProperty("guide_notes", plan.report.guideNotes);
      response->setProperty("guide_host_start",
                            plan.report.guideHostStartSeconds);
      response->setProperty("guide_host_end",
                            plan.report.guideHostEndSeconds);
      response->setProperty("guide_notes_in_region",
                            plan.report.guideNotesInRegion);
      response->setProperty("matched_in_region",
                            plan.report.matchedInRegion);
      response->setProperty("matched_outside_region",
                            plan.report.matchedOutsideRegion);
      response->setProperty("changes_in_region",
                            plan.report.changesInRegion);
      response->setProperty(
          "audio_notes_in_region",
          static_cast<int>(plan.audio.size()));
    }
    response->setProperty("ok", true);
  }
}

void McpCommandController::handleNotesDebug(MainComponent::McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto *response = &ctx.response;

  // N1 (D-340): the document index track mode is drawn from, published
  // read-only and from the same enumeration: regions -> real notes ->
  // source. Counts are per region window, deduplicated per track, and the
  // notes of a project no window shows are listed apart instead of being
  // dropped.
  const auto &index = owner.documentNoteIndex;
  // N2: the published selection is the document truth; adopting the live
  // flags first keeps the report honest even if a click moved them after
  // the last index publication.
  if (owner.documentNoteSelection != nullptr && index != nullptr)
    owner.documentNoteSelection->refresh(index.get());
  auto *selection = owner.documentNoteSelection.get();
  juce::Array<juce::var> regionsArray;
  juce::Array<juce::var> sourcesArray;
  juce::Array<juce::var> notesArray;
  juce::Array<juce::var> outsideArray;
  juce::Array<juce::var> selectionRegionsArray;
  juce::Array<juce::var> selectionSourcesArray;
  juce::Array<juce::var> selectionNotesArray;

  if (index != nullptr)
  {
    for (const auto &region : index->regions)
    {
      auto object = new juce::DynamicObject();
      object->setProperty("key", region.key);
      object->setProperty("name", region.name);
      object->setProperty("modification", region.modificationKey);
      object->setProperty("source", region.sourceKey);
      object->setProperty("host_start", region.hostStartSeconds);
      object->setProperty("host_end", region.hostEndSeconds);
      object->setProperty("source_start", region.sourceStartSeconds);
      object->setProperty("source_end", region.sourceEndSeconds);
      object->setProperty("offset", region.offsetSeconds);
      object->setProperty("analyzed", region.analyzed);
      object->setProperty("project_notes", region.projectNotes);
      object->setProperty("saved_notes", region.savedNotes);
      object->setProperty("notes_in_window", region.notesInWindow);
      regionsArray.add(juce::var(object));

      if (selection != nullptr) {
        auto selectedRegion = new juce::DynamicObject();
        selectedRegion->setProperty("key", region.key);
        selectedRegion->setProperty("count",
                                    selection->countForRegion(region.key));
        selectionRegionsArray.add(juce::var(selectedRegion));
      }
    }
    for (const auto &source : index->sources)
    {
      auto object = new juce::DynamicObject();
      object->setProperty("source", source.sourceKey);
      object->setProperty("regions", source.regions);
      object->setProperty("project_notes", source.projectNotes);
      object->setProperty("visible_notes", source.visibleNotes);
      object->setProperty("outside_notes", source.outsideNotes);
      object->setProperty("analyzed", source.analyzed);
      sourcesArray.add(juce::var(object));

      if (selection != nullptr) {
        auto selectedSource = new juce::DynamicObject();
        selectedSource->setProperty("source", source.sourceKey);
        selectedSource->setProperty("count",
                                    selection->countForSource(source.sourceKey));
        selectionSourcesArray.add(juce::var(selectedSource));
      }
    }
    for (const auto &ref : index->notes)
    {
      auto object = new juce::DynamicObject();
      object->setProperty("region_index", ref.regionIndex);
      if (ref.regionIndex >= 0 &&
          ref.regionIndex < index->regionCount())
      {
        const auto &region =
            index->regions[static_cast<size_t>(ref.regionIndex)];
        object->setProperty("region", region.key);
        object->setProperty("modification", region.modificationKey);
        object->setProperty("source", region.sourceKey);
      }
      object->setProperty("start_frame", ref.firstFrame);
      object->setProperty("end_frame", ref.lastFrame);
      if (ref.note != nullptr)
      {
        object->setProperty("midi", ref.note->getMidiNote());
        object->setProperty("adjusted_midi",
                            ref.note->getAdjustedMidiNote());
        object->setProperty("selected",
                            selection != nullptr
                                ? selection->contains(ref.project, ref.note)
                                : ref.note->isSelected());
      }
      notesArray.add(juce::var(object));

      if (selection != nullptr &&
          selection->contains(ref.project, ref.note)) {
        auto selectedNote = new juce::DynamicObject();
        selectedNote->setProperty("region_index", ref.regionIndex);
        selectedNote->setProperty("start_frame", ref.firstFrame);
        selectedNote->setProperty("end_frame", ref.lastFrame);
        if (ref.note != nullptr)
          selectedNote->setProperty("midi", ref.note->getMidiNote());
        selectionNotesArray.add(juce::var(selectedNote));
      }
    }
    for (const auto &ref : index->outsideNotes)
    {
      auto object = new juce::DynamicObject();
      object->setProperty("start_frame", ref.firstFrame);
      object->setProperty("end_frame", ref.lastFrame);
      if (ref.note != nullptr)
        object->setProperty("midi", ref.note->getMidiNote());
      outsideArray.add(juce::var(object));
    }
  }

  response->setProperty("track_view", owner.isTrackViewMode());
  response->setProperty("has_index", index != nullptr);
  response->setProperty("track_key",
                        index != nullptr ? index->trackKey : juce::String());
  response->setProperty("region_count",
                        index != nullptr ? index->regionCount() : 0);
  response->setProperty("total_notes",
                        index != nullptr ? index->totalNotes : 0);
  response->setProperty("project_notes",
                        index != nullptr ? index->projectNotes : 0);
  response->setProperty(
      "outside_notes",
      index != nullptr
          ? static_cast<int>(index->outsideNotes.size())
          : 0);
  response->setProperty("regions", juce::var(regionsArray));
  response->setProperty("sources", juce::var(sourcesArray));
  response->setProperty("notes", juce::var(notesArray));
  response->setProperty("outside", juce::var(outsideArray));
  // N2: the document selection — total and the same total split the two
  // ways the index publishes it (per window and per source).
  auto selectionObject = new juce::DynamicObject();
  selectionObject->setProperty("has_index", index != nullptr);
  selectionObject->setProperty("total",
                               selection != nullptr ? selection->size() : 0);
  selectionObject->setProperty(
      "revision",
      selection != nullptr
          ? static_cast<juce::int64>(selection->getRevision())
          : 0);
  selectionObject->setProperty("regions", juce::var(selectionRegionsArray));
  selectionObject->setProperty("sources", juce::var(selectionSourcesArray));
  selectionObject->setProperty("notes", juce::var(selectionNotesArray));
  response->setProperty("selection", juce::var(selectionObject));
  response->setProperty("selected_notes",
                        selection != nullptr ? selection->size() : 0);
  response->setProperty("ok", true);
}

void McpCommandController::handleDumpCurve(MainComponent::McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto &request = ctx.request;
  auto *response = &ctx.response;

  // D-182 measurement only: the exact target curve the renderer will use,
  // plus the source curve and the per-frame ratio. No audio change.
  const int totalFrames =
      static_cast<int>(project->getAudioData().melSpectrogram.size());
  int startFrame = static_cast<int>(request.getProperty(
      "start_frame", 0));
  int endFrame = static_cast<int>(request.getProperty(
      "end_frame", totalFrames));
  startFrame = juce::jlimit(0, totalFrames, startFrame);
  endFrame = juce::jlimit(startFrame, totalFrames, endFrame);

  const auto target = project->getAdjustedF0ForRange(startFrame, endFrame);
  const auto &audioData = project->getAudioData();
  const auto &sourceF0 =
      audioData.denseF0.empty() ? audioData.f0 : audioData.denseF0;
  const auto currentEngine =
      owner.editorController ? owner.editorController->getSynthesisEngineType()
                       : defaultSynthesisEngineType();

  juce::Array<juce::var> targetArray;
  juce::Array<juce::var> sourceArray;
  juce::Array<juce::var> ratioArray;
  juce::Array<juce::var> baseArray;
  juce::Array<juce::var> deltaArray;
  for (int frame = startFrame; frame < endFrame; ++frame)
  {
    const int local = frame - startFrame;
    const float targetHz =
        local < static_cast<int>(target.size())
            ? target[static_cast<size_t>(local)]
            : 0.0f;
    const float sourceHz =
        frame < static_cast<int>(sourceF0.size())
            ? sourceF0[static_cast<size_t>(frame)]
            : 0.0f;
    targetArray.add(targetHz);
    sourceArray.add(sourceHz);
    ratioArray.add(targetHz > 0.0f && sourceHz > 0.0f
                       ? targetHz / sourceHz
                       : 1.0f);
    baseArray.add(frame < static_cast<int>(audioData.basePitch.size())
                      ? audioData.basePitch[static_cast<size_t>(frame)]
                      : 0.0f);
    deltaArray.add(frame < static_cast<int>(audioData.deltaPitch.size())
                       ? audioData.deltaPitch[static_cast<size_t>(frame)]
                       : 0.0f);
  }

  // Note frontiers exactly as BasePitchCurve places them: midpoint
  // between the end of one note and the start of the next.
  juce::Array<juce::var> boundaryArray;
  std::vector<const Note *> ordered;
  for (const auto &note : project->getNotes())
    if (!note.isRest() && note.getEndFrame() > startFrame &&
        note.getStartFrame() < endFrame)
      ordered.push_back(&note);
  std::sort(ordered.begin(), ordered.end(),
            [](const Note *a, const Note *b) {
              return a->getStartFrame() < b->getStartFrame();
            });
  for (size_t i = 1; i < ordered.size(); ++i)
  {
    const auto *left = ordered[i - 1];
    const auto *right = ordered[i];
    auto boundary = new juce::DynamicObject();
    boundary->setProperty("left_index",
                          static_cast<int>(left - project->getNotes().data()));
    boundary->setProperty("right_index",
                          static_cast<int>(right - project->getNotes().data()));
    boundary->setProperty("left_end_frame", left->getEndFrame());
    boundary->setProperty("right_start_frame", right->getStartFrame());
    boundary->setProperty(
        "boundary_frame",
        (left->getEndFrame() + right->getStartFrame()) / 2);
    boundary->setProperty("left_midi", left->getMidiNote());
    boundary->setProperty("right_midi", right->getMidiNote());
    boundary->setProperty(
        "left_shift_cents",
        (left->getAdjustedMidiNote() - left->getOriginalMidiNote()) *
            100.0f);
    boundary->setProperty(
        "right_shift_cents",
        (right->getAdjustedMidiNote() - right->getOriginalMidiNote()) *
            100.0f);
    boundary->setProperty(
        "left_engine",
        synthesisEngineTypeToString(
            engineBlocks::effectiveEngine(*left, currentEngine)));
    boundary->setProperty(
        "right_engine",
        synthesisEngineTypeToString(
            engineBlocks::effectiveEngine(*right, currentEngine)));
    boundaryArray.add(juce::var(boundary));
  }

  response->setProperty("start_frame", startFrame);
  response->setProperty("end_frame", endFrame);
  response->setProperty("sample_rate", audioData.sampleRate);
  response->setProperty("hop_size", HOP_SIZE);
  response->setProperty("target_hz", juce::var(targetArray));
  response->setProperty("source_hz", juce::var(sourceArray));
  response->setProperty("pitch_ratio", juce::var(ratioArray));
  response->setProperty("base_pitch", juce::var(baseArray));
  response->setProperty("delta_pitch", juce::var(deltaArray));
  response->setProperty("boundaries", juce::var(boundaryArray));
  response->setProperty("ok", true);
}
