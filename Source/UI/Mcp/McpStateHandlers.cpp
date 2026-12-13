// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// MCP state and debug handlers (audio probe, audio dump, UI trace and UI
// state). Same class as McpCommandController.cpp, split by responsibility;
// moved out of MainComponent.cpp without changing the JSON they publish.

#include "McpCommandController.h"

#include "../../Utils/Core/AppLogger.h"

void McpCommandController::handleProbeAudio(MainComponent::McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto &request = ctx.request;
  auto *response = &ctx.response;

  // D-267 (T2/T3/T7): huella del audio autoritativo. `buildPublishAudio`
  // es exactamente lo que el ARA publica (PluginProcessor.cpp, D-239), asi
  // que comparar hashes mide lo que el host recibe sin captura en tiempo
  // real ni bounce. hash de FNV-1a sobre los bits float del canal 0.
  const auto &audio = project->getAudioData();
  const int totalSamples = audio.waveform.getNumSamples();
  int first = static_cast<int>(request.getProperty("start_sample", 0));
  int last = static_cast<int>(request.getProperty("end_sample", totalSamples));
  first = juce::jlimit(0, totalSamples, first);
  last = juce::jlimit(first, totalSamples, last);
  auto hashRange = [first, last](const juce::AudioBuffer<float> &buffer) {
    juce::uint64 hash = 1469598103934665603ull;
    if (buffer.getNumChannels() <= 0)
      return juce::String("none");
    const auto *data = buffer.getReadPointer(0);
    const int end = std::min(last, buffer.getNumSamples());
    for (int i = first; i < end; ++i)
    {
      juce::uint32 bits = 0;
      std::memcpy(&bits, data + i, sizeof(bits));
      for (int byte = 0; byte < 4; ++byte)
      {
        hash ^= (bits >> (8 * byte)) & 0xFFu;
        hash *= 1099511628211ull;
      }
    }
    return juce::String::toHexString(static_cast<juce::int64>(hash));
  };
  double energy = 0.0;
  float peak = 0.0f;
  double originalEnergy = 0.0;
  float originalPeak = 0.0f;
  float stepWave = 0.0f;
  float stepOriginal = 0.0f;
  double diffWaveOriginal = 0.0;
  int diffCount = 0;
  int firstDiff = -1;
  int lastDiff = -1;
  auto published = project->buildPublishAudio();
  double diffPublishWave = 0.0;
  double diffPublishOriginal = 0.0;
  if (audio.waveform.getNumChannels() > 0)
  {
    const auto *data = audio.waveform.getReadPointer(0);
    const auto *original = audio.originalWaveform.getNumChannels() > 0
                               ? audio.originalWaveform.getReadPointer(0)
                               : nullptr;
    const auto *publishedData =
        published.getNumChannels() > 0 ? published.getReadPointer(0) : nullptr;
    const int end = std::min(last, audio.waveform.getNumSamples());
    for (int i = first; i < end; ++i)
    {
      energy += static_cast<double>(data[i]) * data[i];
      peak = std::max(peak, std::abs(data[i]));
      if (i > first)
        stepWave = std::max(stepWave, std::abs(data[i] - data[i - 1]));
      if (original != nullptr)
      {
        originalEnergy += static_cast<double>(original[i]) * original[i];
        originalPeak = std::max(originalPeak, std::abs(original[i]));
        if (i > first)
          stepOriginal = std::max(
              stepOriginal, std::abs(original[i] - original[i - 1]));
        const double diff = std::abs(static_cast<double>(data[i]) - original[i]);
        diffWaveOriginal = std::max(diffWaveOriginal, diff);
        if (diff > 1.0e-7)
        {
          ++diffCount;
          if (firstDiff < 0)
            firstDiff = i;
          lastDiff = i;
        }
      }
      if (publishedData != nullptr)
      {
        diffPublishWave = std::max(
            diffPublishWave,
            std::abs(static_cast<double>(publishedData[i]) - data[i]));
        if (original != nullptr)
          diffPublishOriginal = std::max(
              diffPublishOriginal,
              std::abs(static_cast<double>(publishedData[i]) - original[i]));
      }
    }
  }
  const int count = std::max(0, std::min(last, totalSamples) - first);
  response->setProperty("first_sample", first);
  response->setProperty("last_sample", last);
  response->setProperty("sample_rate", audio.sampleRate);
  response->setProperty("waveform_hash", hashRange(audio.waveform));
  response->setProperty("original_hash", hashRange(audio.originalWaveform));
  response->setProperty("publish_hash",
                        hashRange(project->buildPublishAudio()));
  response->setProperty("peak", static_cast<double>(peak));
  response->setProperty("rms",
                        count > 0 ? std::sqrt(energy / count) : 0.0);
  response->setProperty("original_peak", static_cast<double>(originalPeak));
  response->setProperty("original_rms",
                        count > 0 ? std::sqrt(originalEnergy / count) : 0.0);
  response->setProperty("step_waveform", static_cast<double>(stepWave));
  response->setProperty("step_original", static_cast<double>(stepOriginal));
  // D-267 (T2): diff contra la medida anterior (mismo tramo). Separa "el
  // audio no cambio" de "otro pase del mismo estado" y de "audio viejo".
  double diffPrevious = 0.0;
  int previousDiffs = 0;
  bool comparable = static_cast<int>(owner.lastProbeSamples.size()) == count &&
                    owner.lastProbeFirstSample == first;
  if (comparable && audio.waveform.getNumChannels() > 0)
  {
    const auto *data = audio.waveform.getReadPointer(0);
    for (int i = 0; i < count; ++i)
    {
      const double diff =
          std::abs(static_cast<double>(data[first + i]) -
                   owner.lastProbeSamples[static_cast<size_t>(i)]);
      diffPrevious = std::max(diffPrevious, diff);
      if (diff > 1.0e-7)
        ++previousDiffs;
    }
  }
  response->setProperty("comparable_with_previous", comparable);
  response->setProperty("max_diff_previous", diffPrevious);
  response->setProperty("diff_samples_previous", previousDiffs);
  owner.lastProbeSamples.assign(count, 0.0f);
  if (count > 0 && audio.waveform.getNumChannels() > 0)
  {
    const auto *data = audio.waveform.getReadPointer(0);
    for (int i = 0; i < count; ++i)
      owner.lastProbeSamples[static_cast<size_t>(i)] = data[first + i];
  }
  owner.lastProbeFirstSample = first;
  response->setProperty("max_diff_wave_original", diffWaveOriginal);
  response->setProperty("diff_samples", diffCount);
  response->setProperty("first_diff_sample", firstDiff);
  response->setProperty("last_diff_sample", lastDiff);
  response->setProperty("max_diff_publish_waveform", diffPublishWave);
  response->setProperty("max_diff_publish_original", diffPublishOriginal);
  response->setProperty("dirty_notes", project->hasDirtyNotes());
  response->setProperty("f0_dirty", project->hasF0DirtyRange());
  response->setProperty("render_generation",
                        static_cast<int>(owner.renderState.generation));
  response->setProperty("ok", true);
}

void McpCommandController::handleDumpAudio(MainComponent::McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto &request = ctx.request;
  auto *response = &ctx.response;

  // D-267 (T8): escribe el audio publicado (buildPublishAudio) a un WAV,
  // para que la escucha del usuario tenga el archivo exacto que el host
  // recibe, sin depender del bounce offline ni de la captura en vivo.
  const auto path = request.getProperty("path", "").toString();
  const auto &audio = project->getAudioData();
  const int totalSamples = audio.waveform.getNumSamples();
  int first = static_cast<int>(request.getProperty("start_sample", 0));
  int last = static_cast<int>(request.getProperty("end_sample", totalSamples));
  first = juce::jlimit(0, totalSamples, first);
  last = juce::jlimit(first, totalSamples, last);
  auto published = project->buildPublishAudio();
  if (path.isEmpty() || last <= first || published.getNumSamples() <= 0)
    response->setProperty("error", "dump_audio necesita path y un tramo con audio.");
  else
  {
    juce::File file(path);
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    auto stream = std::unique_ptr<juce::FileOutputStream>(file.createOutputStream());
    if (stream == nullptr)
      response->setProperty("error", "dump_audio: no se pudo abrir " + path);
    else
    {
      const int channels = std::max(1, published.getNumChannels());
      const int lastSample =
          std::min(last, published.getNumSamples());
      std::unique_ptr<juce::AudioFormatWriter> writer(
          juce::WavAudioFormat().createWriterFor(
              stream.get(), static_cast<double>(audio.sampleRate),
              static_cast<unsigned int>(channels), 24, {}, 0));
      if (writer == nullptr)
        response->setProperty("error", "dump_audio: formato no soportado.");
      else
      {
        stream.release();
        writer->writeFromAudioSampleBuffer(published, first,
                                           lastSample - first);
        writer.reset();
        response->setProperty("path", path);
        response->setProperty("first_sample", first);
        response->setProperty("last_sample", lastSample);
        response->setProperty("sample_rate", audio.sampleRate);
        response->setProperty("ok", true);
      }
    }
  }
}

void McpCommandController::handleResetUiTrace(MainComponent::McpCommandContext &ctx)
{
  auto *response = &ctx.response;

  owner.latencyTrace.resizeCount = 0;
  owner.latencyTrace.firstResizeScrollBefore = 0.0;
  owner.latencyTrace.firstResizeScrollAfter = 0.0;
  owner.latencyTrace.firstResizeCursorVisibleBefore = false;
  owner.latencyTrace.firstResizeCursorVisibleAfter = false;
  owner.latencyTrace.firstResizeWidth = 0;
  owner.latencyTrace.firstResizePps = 0.0;
  owner.latencyTrace.firstResizeDuration = 0.0;
  owner.latencyTrace.firstResizeVisibleWidth = 0;
  owner.latencyTrace.layoutCount = 0;
  owner.latencyTrace.lastLayoutScrollBefore = 0.0;
  owner.latencyTrace.lastLayoutScrollAfter = 0.0;
  owner.latencyTrace.scrollResetCount = 0;
  owner.latencyTrace.scrollResetFrom = 0.0;
  owner.latencyTrace.scrollResetTo = 0.0;
  owner.latencyTrace.scrollResetAtMs = 0.0;
  owner.latencyTrace.lastObservedScrollX = owner.pianoRoll.getScrollX();
  owner.latencyTrace.callbackResetCount = 0;
  owner.latencyTrace.callbackResetFrom = 0.0;
  owner.latencyTrace.callbackResetTo = 0.0;
  owner.latencyTrace.callbackResetAtMs = 0.0;
  owner.latencyTrace.lastCallbackScrollX = owner.pianoRoll.getScrollX();
  owner.latencyTrace.layoutScrollGuardActive = false;
  owner.latencyTrace.layoutScrollGuardScroll = 0.0;
  owner.latencyTrace.layoutScrollGuardUntilMs = 0.0;
  owner.latencyTrace.layoutScrollGuardCursorVisible = false;
  owner.latencyTrace.layoutScrollGuardRestoreCount = 0;
  owner.latencyTrace.focusRestoreCount = 0;
  owner.latencyTrace.paintHistoryCount = 0;
  owner.latencyTrace.paintHistoryNext = 0;
  owner.latencyTrace.lastSampledPaintCount = owner.pianoRoll.getPaintCount();
  response->setProperty("ok", true);
}

void McpCommandController::handlePaintHistory(MainComponent::McpCommandContext &ctx)
{
  auto *response = &ctx.response;

  juce::Array<juce::var> samples;
  const int count = owner.latencyTrace.paintHistoryCount;
  const int start = count < MainComponent::UiLatencyTrace::kPaintHistorySize
                        ? 0
                        : owner.latencyTrace.paintHistoryNext;
  for (int i = 0; i < count; ++i)
  {
    const int index = (start + i) % MainComponent::UiLatencyTrace::kPaintHistorySize;
    const auto &sample =
        owner.latencyTrace.paintHistory[static_cast<size_t>(index)];
    auto object = new juce::DynamicObject();
    object->setProperty("at_ms", sample.atMs);
    object->setProperty("scroll_x", sample.scrollX);
    object->setProperty("cursor_time", sample.cursorTime);
    object->setProperty("visible_width", sample.visibleWidth);
    object->setProperty("pixels_per_second", sample.pixelsPerSecond);
    object->setProperty("cursor_visible", sample.cursorVisible);
    object->setProperty("playback_active", sample.playbackActive);
    object->setProperty("paint_count",
                        static_cast<juce::int64>(sample.paintCount));
    object->setProperty("project_notes", sample.projectNotes);
    samples.add(juce::var(object));
  }
  response->setProperty("paint_count",
                        static_cast<juce::int64>(owner.pianoRoll.getPaintCount()));
  response->setProperty("samples", juce::var(samples));
  response->setProperty("ok", true);
}

void McpCommandController::handleUiState(MainComponent::McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto *response = &ctx.response;

  // D-180: measurement only. Internal timestamps let the probe compute the
  // latency without trusting the file-poll interval.
  auto span = [](double fromMs, double toMs) {
    return (fromMs > 0.0 && toMs >= fromMs) ? toMs - fromMs : -1.0;
  };
  response->setProperty("now_ms", owner.nowMs());
  response->setProperty("wall_ms",
                        static_cast<double>(juce::Time::currentTimeMillis()));
  response->setProperty("playback_active", owner.isPlaying);
  response->setProperty("paint_count",
                        static_cast<juce::int64>(owner.pianoRoll.getPaintCount()));
  response->setProperty("paint_last_ms", owner.pianoRoll.getLastPaintDurationMs());
  response->setProperty("paint_max_ms", owner.pianoRoll.getMaxPaintDurationMs());
  response->setProperty("timer_gap_max_ms", owner.latencyTrace.maxTimerGapMs);
  response->setProperty("exchange_last_ms", owner.latencyTrace.lastExchangeMs);
  response->setProperty("exchange_max_ms", owner.latencyTrace.maxExchangeMs);
  response->setProperty("region_refresh_last_ms",
                        owner.latencyTrace.lastRegionRefreshMs);
  response->setProperty("region_refresh_max_ms",
                        owner.latencyTrace.maxRegionRefreshMs);
  response->setProperty("archive_restore_last_ms",
                        owner.latencyTrace.lastArchiveRestoreMs);
  response->setProperty("archive_restore_max_ms",
                        owner.latencyTrace.maxArchiveRestoreMs);
  response->setProperty("activation_last_ms",
                        owner.latencyTrace.lastActivationMs);
  response->setProperty("activation_max_ms",
                        owner.latencyTrace.maxActivationMs);
  response->setProperty("activation_cancel_ms",
                        owner.latencyTrace.lastActivationCancelMs);
  response->setProperty("activation_copy_ms",
                        owner.latencyTrace.lastActivationCopyMs);
  response->setProperty("activation_parse_ms",
                        owner.latencyTrace.lastActivationParseMs);
  response->setProperty("activation_install_ms",
                        owner.latencyTrace.lastActivationInstallMs);
  response->setProperty("activation_focus_ms",
                        owner.latencyTrace.lastActivationFocusMs);
  response->setProperty("activation_bind_ms",
                        owner.latencyTrace.lastActivationBindMs);
  response->setProperty("activation_total_ms",
                        owner.latencyTrace.lastActivationTotalMs);

  response->setProperty("selection_start_ms",
                        owner.latencyTrace.selectionStartedMs);
  response->setProperty("selection_bound_ms",
                        owner.latencyTrace.selectionBoundMs);
  response->setProperty("selection_first_paint_ms",
                        owner.latencyTrace.selectionFirstPaintMs);
  response->setProperty("selection_bind_ms",
                        span(owner.latencyTrace.selectionStartedMs,
                             owner.latencyTrace.selectionBoundMs));
  response->setProperty("selection_paint_ms",
                        span(owner.latencyTrace.selectionBoundMs,
                             owner.latencyTrace.selectionFirstPaintMs));
  response->setProperty("selection_total_ms",
                        span(owner.latencyTrace.selectionStartedMs,
                             owner.latencyTrace.selectionFirstPaintMs));

  response->setProperty("play_state_ms", owner.latencyTrace.playStateMs);
  response->setProperty("play_first_paint_ms",
                        owner.latencyTrace.playFirstPaintMs);
  response->setProperty("play_state_to_paint_ms",
                        span(owner.latencyTrace.playStateMs,
                             owner.latencyTrace.playFirstPaintMs));
  response->setProperty("play_cursor_ms", owner.latencyTrace.playCursorMs);
  response->setProperty("play_cursor_first_paint_ms",
                        owner.latencyTrace.playCursorFirstPaintMs);
  response->setProperty("play_cursor_to_paint_ms",
                        span(owner.latencyTrace.playCursorMs,
                             owner.latencyTrace.playCursorFirstPaintMs));
  response->setProperty("play_cursor_visible",
                        owner.latencyTrace.playCursorVisible);

  response->setProperty("stopped_seek_ms", owner.latencyTrace.stoppedSeekMs);
  response->setProperty("stopped_seek_applied_ms",
                        owner.latencyTrace.stoppedSeekAppliedMs);
  response->setProperty("stopped_seek_first_paint_ms",
                        owner.latencyTrace.stoppedSeekFirstPaintMs);
  response->setProperty("stopped_seek_apply_ms",
                        span(owner.latencyTrace.stoppedSeekMs,
                             owner.latencyTrace.stoppedSeekAppliedMs));
  response->setProperty("stopped_seek_paint_ms",
                        span(owner.latencyTrace.stoppedSeekAppliedMs,
                             owner.latencyTrace.stoppedSeekFirstPaintMs));
  response->setProperty("stopped_seek_total_ms",
                        span(owner.latencyTrace.stoppedSeekMs,
                             owner.latencyTrace.stoppedSeekFirstPaintMs));
  response->setProperty("stopped_seek_cursor_visible",
                        owner.latencyTrace.stoppedSeekCursorVisible);

  response->setProperty("scroll_x", owner.pianoRoll.getScrollX());
  response->setProperty("cursor_time", owner.pianoRoll.getCursorTime());
  response->setProperty("pixels_per_second",
                        static_cast<double>(owner.pianoRoll.getPixelsPerSecond()));
  response->setProperty("visible_width",
                        owner.pianoRoll.getVisibleContentWidth());
  response->setProperty("cursor_visible",
                        owner.cursorIsVisible(owner.pianoRoll.getCursorTime()));
  response->setProperty("window_width", owner.getWidth());
  response->setProperty("window_height", owner.getHeight());
  response->setProperty("piano_roll_width", owner.pianoRoll.getWidth());
  response->setProperty("piano_roll_height", owner.pianoRoll.getHeight());
  response->setProperty("resize_count", owner.latencyTrace.resizeCount);
  response->setProperty("resize_at_ms", owner.latencyTrace.lastResizeAtMs);
  response->setProperty("resize_scroll_before",
                        owner.latencyTrace.lastResizeScrollBefore);
  response->setProperty("resize_scroll_after",
                        owner.latencyTrace.lastResizeScrollAfter);
  response->setProperty("resize_cursor", owner.latencyTrace.lastResizeCursor);
  response->setProperty("resize_cursor_visible_before",
                        owner.latencyTrace.lastResizeCursorVisibleBefore);
  response->setProperty("resize_cursor_visible_after",
                        owner.latencyTrace.lastResizeCursorVisibleAfter);
  response->setProperty("resize_width", owner.latencyTrace.lastResizeWidth);
  response->setProperty("resize_height", owner.latencyTrace.lastResizeHeight);
  response->setProperty("first_resize_scroll_before",
                        owner.latencyTrace.firstResizeScrollBefore);
  response->setProperty("first_resize_scroll_after",
                        owner.latencyTrace.firstResizeScrollAfter);
  response->setProperty("first_resize_cursor_visible_before",
                        owner.latencyTrace.firstResizeCursorVisibleBefore);
  response->setProperty("first_resize_cursor_visible_after",
                        owner.latencyTrace.firstResizeCursorVisibleAfter);
  response->setProperty("first_resize_width",
                        owner.latencyTrace.firstResizeWidth);
  response->setProperty("first_resize_pps",
                        owner.latencyTrace.firstResizePps);
  response->setProperty("first_resize_duration",
                        owner.latencyTrace.firstResizeDuration);
  response->setProperty("first_resize_visible_width",
                        owner.latencyTrace.firstResizeVisibleWidth);
  response->setProperty("layout_count", owner.latencyTrace.layoutCount);
  response->setProperty("layout_scroll_before",
                        owner.latencyTrace.lastLayoutScrollBefore);
  response->setProperty("layout_scroll_after",
                        owner.latencyTrace.lastLayoutScrollAfter);
  response->setProperty("layout_pps_before",
                        owner.latencyTrace.lastLayoutPpsBefore);
  response->setProperty("layout_duration_before",
                        owner.latencyTrace.lastLayoutDurationBefore);
  response->setProperty("layout_visible_width_before",
                        owner.latencyTrace.lastLayoutVisibleWidthBefore);
  response->setProperty("scroll_reset_count",
                        owner.latencyTrace.scrollResetCount);
  response->setProperty("scroll_reset_from",
                        owner.latencyTrace.scrollResetFrom);
  response->setProperty("scroll_reset_to",
                        owner.latencyTrace.scrollResetTo);
  response->setProperty("scroll_reset_at_ms",
                        owner.latencyTrace.scrollResetAtMs);
  response->setProperty("callback_reset_count",
                        owner.latencyTrace.callbackResetCount);
  response->setProperty("callback_reset_from",
                        owner.latencyTrace.callbackResetFrom);
  response->setProperty("callback_reset_to",
                        owner.latencyTrace.callbackResetTo);
  response->setProperty("callback_reset_at_ms",
                        owner.latencyTrace.callbackResetAtMs);
  response->setProperty("focus_at_ms", owner.latencyTrace.lastFocusAtMs);
  response->setProperty("focus_span_start",
                        owner.latencyTrace.lastFocusSpanStart);
  response->setProperty("focus_scroll_x", owner.latencyTrace.lastFocusScrollX);
  response->setProperty("focus_cursor_time",
                        owner.latencyTrace.lastFocusCursorTime);
  response->setProperty("focus_cursor_was_visible",
                        owner.latencyTrace.lastFocusCursorWasVisible);
  response->setProperty("focus_cursor_visible_after",
                        owner.latencyTrace.lastFocusCursorVisibleAfter);
  response->setProperty("focus_cursor_restored",
                        owner.latencyTrace.lastFocusCursorRestored);
  response->setProperty("focus_restore_count",
                        owner.latencyTrace.focusRestoreCount);
  response->setProperty("layout_guard_active",
                        owner.latencyTrace.layoutScrollGuardActive);
  response->setProperty("layout_guard_scroll",
                        owner.latencyTrace.layoutScrollGuardScroll);
  response->setProperty("layout_guard_restore_count",
                        owner.latencyTrace.layoutScrollGuardRestoreCount);
  response->setProperty("selection_scroll_at_bound",
                        owner.latencyTrace.selectionScrollAtBound);
  response->setProperty("selection_scroll_at_paint",
                        owner.latencyTrace.selectionScrollAtPaint);
  response->setProperty("selection_cursor_visible_at_paint",
                        owner.latencyTrace.selectionCursorVisibleAtPaint);
  response->setProperty("timeline_start", owner.pianoRoll.getTimelineStart());
  response->setProperty("timeline_duration",
                        owner.pianoRoll.getTimelineDuration());
  response->setProperty("project_notes",
                        project != nullptr
                            ? static_cast<int>(project->getNotes().size())
                            : 0);
  // D-267: verificacion de UI sin raton (bypass y aviso de motor).
  response->setProperty("bypass",
                        project != nullptr && project->isBypassProcessing());
  response->setProperty("bypass_button_visible",
                        owner.toolbar.isBypassButtonVisible());
  response->setProperty("bypass_button_zone", "top_bar");
  response->setProperty("bypass_button_active", owner.toolbar.isBypassActive());
  response->setProperty("bypass_view",
                        owner.pianoRoll.isBypassView() ? "original_curve_gray"
                                                 : "edited");
  response->setProperty("block_notice_visible",
                        owner.enginePanel.isBlockNoticeVisible());
  response->setProperty("block_notice_text",
                        owner.enginePanel.getBlockNoticeText());
  // D-489/D-529: estado del selector y autoridad del host, para medir el
  // desbloqueo sin raton (misma regla que la UI). `host_transport_fresh` y
  // `host_transport_age_ms` distinguen un "playing" vivo de uno latcheado por
  // una pausa que no mando bloque final.
  const HostTransportSnapshot hostTransport =
      owner.onQueryHostPlaying ? owner.onQueryHostPlaying()
                               : HostTransportSnapshot{};
  response->setProperty("engine_editing_enabled",
                        owner.enginePanel.isEngineEditingEnabled());
  response->setProperty("host_playing", hostTransport.playing);
  response->setProperty("host_transport_fresh", hostTransport.fresh);
  response->setProperty("host_transport_age_ms", hostTransport.ageMs);
  // 0.5.9 (D-501): puertas de la audición por clic de nota.
  response->setProperty(
      "audition_requests",
      static_cast<int>(owner.auditionRequests.load(std::memory_order_relaxed)));
  response->setProperty(
      "audition_played",
      static_cast<int>(owner.auditionPlayed.load(std::memory_order_relaxed)));
  response->setProperty("audition_gate", owner.lastAuditionGate);
  // 0.5.9 (D-499): zoom vertical, escrituras medidas y slider.
  response->setProperty("pps_writes", owner.pianoRoll.getPpsWriteCount());
  response->setProperty("pps_origin", owner.pianoRoll.getLastPpsOrigin());
  response->setProperty("pps_y", owner.pianoRoll.getPixelsPerSemitone());
  response->setProperty("zoom_y_slider",
                        owner.pianoRollView.getZoomYSliderValue());
#ifdef TUNEX_VERSION_STRING
  response->setProperty("plugin_version", TUNEX_VERSION_STRING);
#endif
  // 0.5.13 (D-504): altura de onda (slider flotante vs gain real).
  response->setProperty("waveform_gain", owner.pianoRoll.getWaveformVisualGain());
  response->setProperty("waveform_height_slider",
                        owner.pianoRollView.getWaveformHeightSliderValue());
  response->setProperty("render_phase",
                        RenderState::phaseName(owner.renderState.phase()));
  response->setProperty("ok", true);
}

void MainComponent::handleMcpAuditionNote(McpCommandContext &ctx)
{
  auto *project = ctx.project;
  auto &request = ctx.request;
  auto *response = &ctx.response;
  const auto indicesVar = request.getProperty("indices", juce::var());
  std::vector<int> indices;
  if (indicesVar.isArray())
    for (const auto &value : *indicesVar.getArray())
      indices.push_back(static_cast<int>(value));
  if (indices.empty())
  {
    response->setProperty("error", "audition_note necesita indices.");
    return;
  }

  auto &notes = project->getNotes();
  const int playedBefore = auditionPlayed.load(std::memory_order_relaxed);
  for (int index : indices)
  {
    if (index < 0 || index >= static_cast<int>(notes.size()))
      continue;
    auditionSelectedNote(notes[static_cast<size_t>(index)]);
  }
  response->setProperty("requests",
                        auditionRequests.load(std::memory_order_relaxed));
  response->setProperty("played", auditionPlayed.load(std::memory_order_relaxed));
  response->setProperty("played_delta",
                        auditionPlayed.load(std::memory_order_relaxed) - playedBefore);
  response->setProperty("gate", lastAuditionGate);
  response->setProperty("ok", true);
}

