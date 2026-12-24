// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#include "../../PianoRollComponent.h"
#include <algorithm>
#include <map>
#include "../../../Domain/PitchMacroScope.h"
#include "../../../Utils/Core/AppLogger.h"
#include "../../../Undo/AmplitudeAction.h"
#include "../../../Undo/InspectorEditAction.h"
#include "../../../Utils/Core/BasePitchCurve.h"
#include "../../../Utils/Core/CurveResampler.h"
#include "../../../Utils/Core/Constants.h"
#include "../../../Utils/Core/Localization.h"
#include "../../../Utils/UI/TimecodeFont.h"
#include "../../../Utils/UI/Theme.h"
#include "../../../Domain/PitchCurveProcessor.h"
#include "../../../Domain/ScaleUtils.h"
#include "../../../Domain/NotePitch.h"
#include "../../../Domain/HarmonyUtils.h"
#include "../../../Domain/TimingRegionUtils.h"
#include "../../../Utils/Core/TimingQuantize.h"
#include "../../../Undo/TimingAction.h"
#include "../../../Undo/ResetNoteEditsAction.h"
#include "../../../Undo/TrackDragAction.h"
#include "../../../Undo/NoteMuteAction.h"
#include "../../../Undo/NoteDeleteAction.h"
#include "../PianoRollViewHelpers.h"
#include "../TimelineGridSnap.h"
#include "../../Components/AppFont.h"
#include "../VisualWaveformEnvelope.h"
#include "../RegionNoteStyle.h"
#include "../States/LoopDragHandler.h"
#include "../States/SelectHandler.h"
#include "../States/SplitHandler.h"
#include "../States/PitchDrawingHandler.h"
#include "../States/TimingHandler.h"
#include "../States/NoteEditState.h"
#include "../PitchDrawingConfirmationPanel.h"
#include "../../Components/PitchPopupMenu.h"
#include "../../Components/CanvasPopupMenu.h"
#include "../../EngineColours.h"
#include "BinaryData.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace
{
  using pianoRollView::getScaleAccentColour;
  using pianoRollView::isBlackKey;
  using pianoRollView::ScaleToneState;
  using pianoRollView::getScaleToneState;
  using pianoRollView::isMultipleOf;
  using pianoRollEditState::NoteEditState;
  using pianoRollEditState::hasPitchEdits;
  using pianoRollEditState::hasFormantEdits;
  using pianoRollEditState::hasAmplitudeEdits;
  using pianoRollEditState::hasTimingEdits;
}


void PianoRollComponent::drawInactiveRegionEdits(
    juce::Graphics &g, const juce::Rectangle<int> &mainArea)
{
  if (!regionPreviews || regionPreviews->empty() ||
      mainArea.isEmpty() || pixelsPerSecond <= 0.0f)
    return;

  // N12 (D-354): every item of this track is painted with the ONE track style.
  // The active item uses the same struct on its own path, so a move of the
  // selection cannot change colours, gradient, opacity or outlines.
  const RegionNoteStyle style =
      trackRegionNoteStyle(showDeltaPitch, showBasePitch);

  // Preserve the active region's waveform geometry with the same note styling,
  // then keep the layer cached. Playhead and hover repaints only blit it.
  InactiveLayerKey key;
  key.scrollX = scrollX;
  key.scrollY = scrollY;
  key.pixelsPerSecond = pixelsPerSecond;
  key.pixelsPerSemitone = pixelsPerSemitone;
  key.width = mainArea.getWidth();
  key.height = mainArea.getHeight();
  key.previews = regionPreviews.get();
  key.displayOffset = projectToTimeline(0.0);
  key.showDeltaPitch = showDeltaPitch;
  key.showBasePitch = showBasePitch;
  key.bypassView = bypassView;
  key.waveformVisualGain = waveformVisualGain;
  key.engineView = engineViewActive;
  key.globalEngine = static_cast<int>(globalSynthesisEngine);
  // N10 (D-350): the notes are live, so the cached layer must follow an edit
  // made in another item (a track-wide gesture, an undo, another editor) even
  // when no republication happened. The fingerprint reads the live Notes.
  key.notesFingerprint = previewNotesFingerprint(regionPreviews);

  const double now = juce::Time::getMillisecondCounterHiRes();
  const bool updateMacro = inactiveTrackPreview &&
                          now - lastInactiveMacroUpdate >= 33.0;
  if (updateMacro) lastInactiveMacroUpdate = now;
  if (!inactiveLayer.isValid() || !(key == inactiveLayerKey) || updateMacro)
  {
    inactiveLayerKey = key;
    inactiveLayer = juce::Image(juce::Image::ARGB, key.width, key.height, true);
    juce::Graphics lg(inactiveLayer);

    const double visibleHostStart =
        projectToTimeline(scrollX / pixelsPerSecond);
    const double visibleHostEnd = projectToTimeline(
        (scrollX + key.width) / pixelsPerSecond);
    const float height =
        (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
    const double savedScrollX = coordMapper->getScrollX();

    for (const auto &region : *regionPreviews)
    {
      if (!isNeighbourItem(region) ||
          region.endSeconds <= visibleHostStart ||
          region.startSeconds >= visibleHostEnd)
        continue;

      // N10 (D-350): one reframing rule for the active region and the
      // inactive ones, by offset onto the live Project; no window copy.
      const auto frame = frameForRegion(region);
      coordMapper->setScrollX(frame.scrollX);

      juce::Graphics::ScopedSaveState state(lg);
      // N12 (D-354): the same integer phase the canvas path uses. The paint
      // origin is set with (int)scrollX/(int)scrollY, so the layer must shift
      // by the same integers; a fractional scrollY off a double used to place
      // neighbour notes half a pixel off their own item's notes.
      lg.addTransform(juce::AffineTransform::translation(
          -static_cast<float>(static_cast<int>(frame.scrollX)),
          -static_cast<float>(static_cast<int>(scrollY))));
      lg.reduceClipRegion(
          juce::Rectangle<float>(
              static_cast<float>(frame.windowStartSeconds * pixelsPerSecond), 0.0f,
              static_cast<float>((frame.windowEndSeconds - frame.windowStartSeconds) *
                                 pixelsPerSecond),
              height)
              .getSmallestIntegerContainer());

      previewCurveRenderer->setProject(region.project);
      previewNoteRenderer->setProject(region.project);
      applyRegionNoteStyle(*previewNoteRenderer, style);
      // 0.5.11 (D-502): el bypass es una vista del editor; las notas de los
      // items vecinos se pintan igual (grises, en su posición de fuente).
      previewNoteRenderer->setGreyscale(bypassView);
      previewNoteRenderer->setOriginalPitchView(bypassView);
      previewNoteRenderer->setWaveformVisualGain(waveformVisualGain);
      engineBlocks::VisualBlockMap regionEngineMap;
      if (engineViewActive)
      {
        const auto &regionAudio = region.project->getAudioData();
        const auto &regionSource =
            regionAudio.originalWaveform.getNumSamples() > 0
                ? regionAudio.originalWaveform
                : regionAudio.waveform;
        regionEngineMap = engineBlocks::buildVisualBlocks(
            region.project->getNotes(), globalSynthesisEngine, regionSource,
            static_cast<int>(regionAudio.sampleRate + 0.5), HOP_SIZE);
      }
      previewNoteRenderer->setEngineBlockView(
          engineViewActive, engineViewActive ? &regionEngineMap : nullptr, {});
      previewNoteRenderer->draw(lg, NoteRenderer::Pass::Body, false, getWidth());

      PitchCurveRenderer::Params params;
      params.showDeltaPitch = style.showDeltaPitch;
      params.showBasePitch = style.showBasePitch;
      params.showUvInterpolationDebug = false;
      params.showActualF0Debug = false;
      params.showCleanedF0Debug = false;
      params.showVocoderF0Debug = false;
      params.componentWidth = getWidth();
      // 0.5.15 (D-506): con bypass la vista muestra la F0 de fuente. La capa
      // de vecinos pintaba su curva editada blanca por encima; se omite.
      if (!bypassView)
        previewCurveRenderer->draw(lg, params);
      else
        // 0.5.16 (D-507): y en su lugar se dibuja la F0 de fuente del item,
        // en las mismas coordenadas world que sus notas.
        drawSourceCurveForProject(lg, *region.project);
    }

    coordMapper->setScrollX(savedScrollX);
    previewNoteRenderer->setEngineBlockView(false, nullptr, {});
    previewNoteRenderer->setProject(nullptr);
    previewCurveRenderer->setProject(nullptr);

  }

  // World coordinates: the graphics origin is already scrolled. JUCE draws
  // images with the current colour's opacity, and the region outlines just
  // set a faint one - so set it explicitly, from the style. The track style is
  // 1.0 for every item, the active one included (N12/D-354).
  juce::Graphics::ScopedSaveState opaque(g);
  g.setOpacity(style.layerOpacity);
  g.drawImageAt(inactiveLayer, static_cast<int>(scrollX),
                static_cast<int>(scrollY));
}

void PianoRollComponent::drawPinnedTrackNotes(
    juce::Graphics &g, const juce::Rectangle<int> &mainArea)
{
  if (!regionPreviews || regionPreviews->empty() ||
      mainArea.isEmpty() || pixelsPerSecond <= 0.0f)
    return;

  bool anyPinned = false;
  for (const auto &region : *regionPreviews)
    anyPinned = anyPinned || region.pinned;
  if (!anyPinned)
    return;

  // V3 0.2.x (D-421): no background waveform for a pinned layer. The other
  // track's audio is already drawn inside its note bodies (the normal note
  // waveform); a full-canvas band is the old KinuTune backdrop and was both a
  // ghost the user rejected and a per-paint strip rebuild on scroll/zoom.

  InactiveLayerKey key;
  key.scrollX = scrollX;
  key.scrollY = scrollY;
  key.pixelsPerSecond = pixelsPerSecond;
  key.pixelsPerSemitone = pixelsPerSemitone;
  key.width = mainArea.getWidth();
  key.height = mainArea.getHeight();
  key.previews = regionPreviews.get();
  key.displayOffset = projectToTimeline(0.0);
  key.notesFingerprint = previewNotesFingerprint(regionPreviews);
  key.bypassView = bypassView;
  key.waveformVisualGain = waveformVisualGain;

  if (!pinnedLayer.isValid() || !(key == pinnedLayerKey))
  {
    pinnedLayerKey = key;
    // Bodies first, into their own image, so they can be dimmed exactly like
    // the style says; the outlines then go on top at full strength.
    juce::Image bodies(juce::Image::ARGB, key.width, key.height, true);
    pinnedLayer = juce::Image(juce::Image::ARGB, key.width, key.height, true);

    // The documented exception of N12 (D-354): a clip of ANOTHER track is a
    // dimmed reference, so it asks for its own style. The values live in
    // RegionNoteStyle, not here.
    const RegionNoteStyle pinnedStyle =
        pinnedRegionNoteStyle(juce::Colours::white);

    const double visibleHostStart =
        projectToTimeline(scrollX / pixelsPerSecond);
    const double visibleHostEnd = projectToTimeline(
        (scrollX + key.width) / pixelsPerSecond);
    const float height =
        (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
    const double savedScrollX = coordMapper->getScrollX();

    const auto drawPass = [&](juce::Image &target, bool outlines)
    {
      juce::Graphics lg(target);
      for (const auto &region : *regionPreviews)
      {
        if (!region.pinned || region.project == nullptr ||
            region.endSeconds <= visibleHostStart ||
            region.startSeconds >= visibleHostEnd)
          continue;

        // V3 0.2.x (D-421): an unanalysed track is announced as pending; the
        // publisher republishes when its analysis lands, so the same row turns
        // into notes and waveform without reopening anything.
        if (pinnedLayerContent(region) == PinnedLayerContent::Pending)
        {
          if (outlines)
          {
            const double startProject =
                coordMapper->timelineToProject(region.startSeconds);
            const float x = static_cast<float>(startProject * pixelsPerSecond) -
                            static_cast<float>(static_cast<int>(scrollX));
            const juce::Rectangle<int> chip(static_cast<int>(x) + 4, 6, 82, 18);
            juce::Graphics::ScopedSaveState state(lg);
            lg.setColour(APP_COLOR_SURFACE_RAISED.withAlpha(0.85f));
            lg.fillRoundedRectangle(chip.toFloat(), 4.0f);
            lg.setColour(APP_COLOR_TEXT_MUTED);
            lg.setFont(AppFont::getFont(12.0f));
            lg.drawText(TR("layers.pending"), chip,
                        juce::Justification::centred, false);
          }
          continue;
        }

        // N10 (D-350): the same reframing rule as the inactive items, on the
        // borrowed live Project of the pinned track.
        const auto frame = frameForRegion(region);
        coordMapper->setScrollX(frame.scrollX);

        juce::Graphics::ScopedSaveState state(lg);
        lg.addTransform(juce::AffineTransform::translation(
            -static_cast<float>(static_cast<int>(frame.scrollX)),
            -static_cast<float>(static_cast<int>(scrollY))));
        lg.reduceClipRegion(
            juce::Rectangle<float>(
                static_cast<float>(frame.windowStartSeconds * pixelsPerSecond) - 2.0f,
                0.0f,
                static_cast<float>((frame.windowEndSeconds - frame.windowStartSeconds) *
                                   pixelsPerSecond) + 4.0f,
                height)
                .getSmallestIntegerContainer());

        previewNoteRenderer->setProject(region.project);
        RegionNoteStyle regionStyle = pinnedRegionNoteStyle(region.outlineColour);
        regionStyle.fillBodies = !outlines;
        applyRegionNoteStyle(*previewNoteRenderer, regionStyle);
        previewNoteRenderer->setGreyscale(bypassView);
        previewNoteRenderer->setOriginalPitchView(bypassView);
        previewNoteRenderer->setWaveformVisualGain(waveformVisualGain);
        previewNoteRenderer->draw(lg, NoteRenderer::Pass::Body, false,
                                  getWidth());
      }
    };

    drawPass(bodies, false);
    if (pinnedStyle.desaturateBodies)
      bodies.desaturate();
    {
      // Darker than an item of this track, so pinned notes read as background
      // reference; the outline stays at full strength.
      juce::Graphics lg(pinnedLayer);
      lg.setOpacity(pinnedStyle.bodyOpacity);
      lg.drawImageAt(bodies, 0, 0);
    }
    drawPass(pinnedLayer, true);

    coordMapper->setScrollX(savedScrollX);
    previewNoteRenderer->setProject(nullptr);
  }

  juce::Graphics::ScopedSaveState opaque(g);
  g.setOpacity(1.0f);
  g.drawImageAt(pinnedLayer, static_cast<int>(scrollX),
                static_cast<int>(scrollY));
}

void PianoRollComponent::drawRegionPreviews(juce::Graphics &g)
{
  if (!regionPreviews || regionPreviews->empty())
    return;

  const float height =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  // Previews carry host-timeline seconds; compare in host time and place
  // them on the canvas through the active modification's display offset.
  const double visibleStart =
      projectToTimeline(xToTime(static_cast<float>(scrollX)));
  const double visibleEnd = projectToTimeline(
      xToTime(static_cast<float>(scrollX + getVisibleContentWidth())));
  const auto hx = [this](double hostSeconds) {
    return timeToX(timelineToProject(hostSeconds));
  };

  // N12 (D-354): the cut between items is ONE line. The faint wash inactive
  // items used to get is gone (it was the "the zone darkens" the user saw),
  // the alpha no longer depends on which item is active, and two contiguous
  // items share their line instead of drawing two.
  std::vector<float> edges;
  for (const auto &region : *regionPreviews)
  {
    // Pinned tracks draw notes only; their region edges would clutter this
    // track's own boundaries.
    if (region.pinned)
      continue;
    if (region.endSeconds <= visibleStart || region.startSeconds >= visibleEnd ||
        region.endSeconds <= region.startSeconds)
      continue;
    edges.push_back(hx(region.startSeconds));
    edges.push_back(hx(region.endSeconds));
  }

  constexpr float boundaryAlpha = 0.20f;
  g.setColour(juce::Colours::white.withAlpha(boundaryAlpha));
  for (const float x : dedupeRegionEdges(std::move(edges)))
    g.fillRect(x - 0.5f, 0.0f, 1.0f, height);
}

void PianoRollComponent::drawGameChunksDebugOverlay(juce::Graphics &g)
{
  if (!showSegmentsDebug || !project)
    return;

  const auto &audioData = project->getAudioData();
  if (audioData.segmentChunkRanges.empty())
    return;

  const float height =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;

  g.setColour(juce::Colours::orange.withAlpha(0.10f));
  for (const auto &range : audioData.segmentChunkRanges)
  {
    int startFrame = std::max(0, range.first);
    int endFrame = std::max(startFrame, range.second);
    if (endFrame <= startFrame)
      continue;

    const float x1 = framesToSeconds(startFrame) * pixelsPerSecond;
    const float x2 = framesToSeconds(endFrame) * pixelsPerSecond;
    g.fillRect(x1, 0.0f, std::max(1.0f, x2 - x1), height);
  }

  g.setColour(juce::Colours::orange.withAlpha(0.75f));
  for (const auto &range : audioData.segmentChunkRanges)
  {
    int startFrame = std::max(0, range.first);
    int endFrame = std::max(startFrame, range.second);
    if (endFrame <= startFrame)
      continue;

    const float x = framesToSeconds(startFrame) * pixelsPerSecond;
    g.drawVerticalLine(static_cast<int>(x), 0.0f, height);
  }
}

void PianoRollComponent::drawGameValuesDebugOverlay(juce::Graphics &g)
{
  if (!showGameValuesDebug || !project)
    return;

  const auto &audioData = project->getAudioData();
  if (audioData.segmentDebugChunks.empty())
    return;

  const int totalFrames = static_cast<int>(audioData.f0.size());
  if (totalFrames <= 0)
    return;

  const int visibleStartFrame = std::max(
      0, static_cast<int>(scrollX / pixelsPerSecond * audioData.sampleRate /
                          HOP_SIZE));
  const int visibleEndFrame = std::min(
      totalFrames, static_cast<int>((scrollX + getVisibleContentWidth()) /
                                    pixelsPerSecond * audioData.sampleRate /
                                    HOP_SIZE) +
                       1);
  if (visibleEndFrame <= visibleStartFrame)
    return;

  const float contentHeight =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  g.setFont(juce::FontOptions(10.5f));
  const int maxChunks = 60;
  int chunksDrawn = 0;

  for (const auto &chunk : audioData.segmentDebugChunks)
  {
    const int startFrame = std::max(0, chunk.startFrame);
    const int endFrame = std::max(startFrame, chunk.endFrame);
    if (endFrame <= startFrame)
      continue;
    if (endFrame <= visibleStartFrame || startFrame >= visibleEndFrame)
      continue;

    int noteCount = 0;
    int restCount = 0;
    int eventLabelsInChunk = 0;

    const float x1 = framesToSeconds(startFrame) * pixelsPerSecond;
    const float x2 = framesToSeconds(endFrame) * pixelsPerSecond;
    const float width = x2 - x1;
    if (width < 8.0f)
      continue;

    const float chunkSeconds =
        static_cast<float>(endFrame - startFrame) * HOP_SIZE /
        static_cast<float>(audioData.sampleRate);

    // Chunk boundary and chunk-level debug label.
    g.setColour(juce::Colours::orange.withAlpha(0.78f));
    g.drawVerticalLine(static_cast<int>(x1), 0.0f, contentHeight);

    // Raw GAME event markers/labels inside this chunk.
    for (size_t i = 0; i < chunk.events.size(); ++i)
    {
      const auto &ev = chunk.events[i];
      if (ev.endFrame <= startFrame || ev.startFrame >= endFrame)
        continue;

      const int overlapStart = std::max(startFrame, ev.startFrame);
      const int overlapEnd = std::min(endFrame, ev.endFrame);
      if (overlapEnd <= overlapStart)
        continue;

      const float ex1 = framesToSeconds(overlapStart) * pixelsPerSecond;
      const float ex2 = framesToSeconds(overlapEnd) * pixelsPerSecond;
      const float ew = std::max(1.0f, ex2 - ex1);

      if (ev.isRest)
      {
        ++restCount;
        // Red: rest segments placed on nearby note lane (not at top).
        float anchorMidi = 60.0f;
        bool foundAnchor = false;
        for (int k = static_cast<int>(i) - 1; k >= 0; --k)
        {
          if (!chunk.events[static_cast<size_t>(k)].isRest)
          {
            anchorMidi = chunk.events[static_cast<size_t>(k)].midiNote;
            foundAnchor = true;
            break;
          }
        }
        if (!foundAnchor)
        {
          for (size_t k = i + 1; k < chunk.events.size(); ++k)
          {
            if (!chunk.events[k].isRest)
            {
              anchorMidi = chunk.events[k].midiNote;
              foundAnchor = true;
              break;
            }
          }
        }
        anchorMidi = juce::jlimit(static_cast<float>(MIN_MIDI_NOTE),
                                  static_cast<float>(MAX_MIDI_NOTE),
                                  anchorMidi);
        const float yCenter =
            midiToY(anchorMidi) + pixelsPerSemitone * 0.5f;
        const float restBandHeight = std::max(6.0f, pixelsPerSemitone * 0.62f);
        const float restBandTop = yCenter - restBandHeight * 0.5f;
        g.setColour(juce::Colours::red.withAlpha(0.55f));
        g.fillRect(ex1, restBandTop, ew, restBandHeight);
        g.setColour(juce::Colours::red.withAlpha(0.95f));
        g.drawVerticalLine(static_cast<int>(ex1), restBandTop,
                           restBandTop + restBandHeight);

        if (ew > 40.0f)
        {
          juce::String restTag = "rest";
          if (i == 0)
            restTag = "pre-rest";
          else if (i + 1 == chunk.events.size())
            restTag = "post-rest";
          g.setColour(juce::Colours::white.withAlpha(0.95f));
          g.drawFittedText(restTag + " d:" + juce::String(overlapEnd - overlapStart),
                           static_cast<int>(ex1) + 2,
                           static_cast<int>(restBandTop),
                           static_cast<int>(ew) - 3,
                           static_cast<int>(restBandHeight),
                           juce::Justification::centredLeft, 1, 0.85f);
        }
        else if (ew > 12.0f)
        {
          g.setColour(juce::Colours::white.withAlpha(0.95f));
          g.drawFittedText("R", static_cast<int>(ex1) + 1,
                           static_cast<int>(restBandTop),
                           static_cast<int>(ew) - 1,
                           static_cast<int>(restBandHeight),
                           juce::Justification::centredLeft, 1, 1.0f);
        }
        continue;
      }

      ++noteCount;

      // Black: midi segments (placed on their pitch row).
      const float noteMidi = juce::jlimit(static_cast<float>(MIN_MIDI_NOTE),
                                          static_cast<float>(MAX_MIDI_NOTE),
                                          ev.midiNote);
      const float yCenter = midiToY(noteMidi) + pixelsPerSemitone * 0.5f;
      const float h = std::max(6.0f, pixelsPerSemitone * 0.72f);
      const float ny = yCenter - h * 0.5f;
      g.setColour(juce::Colours::black.withAlpha(0.84f));
      g.fillRoundedRectangle(ex1, ny, ew, h, 2.0f);

      if (ew > 60.0f && eventLabelsInChunk < 80)
      {
        const juce::String noteLabel =
            "ev#" + juce::String(static_cast<int>(i)) + " m:" +
            juce::String(ev.midiNote, 2) + " f:" + juce::String(overlapStart) +
            "-" + juce::String(overlapEnd) + " d:" +
            juce::String(overlapEnd - overlapStart) + " att:" +
            juce::String(ev.attachedStartFrame) + " durS:" +
            juce::String(ev.durationSeconds, 3);
        g.setColour(juce::Colours::white.withAlpha(0.95f));
        g.drawFittedText(noteLabel, static_cast<int>(ex1) + 3,
                         static_cast<int>(ny) - 15,
                         static_cast<int>(std::min(320.0f, ew)), 13,
                         juce::Justification::centredLeft, 1, 0.70f);
        ++eventLabelsInChunk;
      }
      else if (ew > 22.0f)
      {
        g.setColour(juce::Colours::white.withAlpha(0.95f));
        g.drawFittedText("m:" + juce::String(ev.midiNote, 1),
                         static_cast<int>(ex1) + 2, static_cast<int>(ny),
                         static_cast<int>(ew) - 3, static_cast<int>(h),
                         juce::Justification::centredLeft, 1, 0.9f);
      }
      else if (ew > 8.0f)
      {
        g.setColour(juce::Colours::white.withAlpha(0.95f));
        g.drawVerticalLine(static_cast<int>(ex1 + 0.5f), ny, ny + h);
      }
    }

    const juce::String label =
        "S" + juce::String(chunk.chunkIndex) + " f:" +
        juce::String(startFrame) + "-" + juce::String(endFrame) + " len:" +
        juce::String(endFrame - startFrame) + "f/" +
        juce::String(chunkSeconds, 2) + "s n:" + juce::String(noteCount) +
        " r:" + juce::String(restCount) + " ev:" +
        juce::String(static_cast<int>(chunk.events.size())) + " rstTh:" +
        juce::String(chunk.shortRestThreshold);

    const int textX = static_cast<int>(x1 + 3.0f);
    const int textY = 16;
    const int textWidth = std::max(40, static_cast<int>(width - 6.0f));
    const int textHeight = 14;

    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.fillRect(static_cast<float>(textX), static_cast<float>(textY),
               static_cast<float>(textWidth), static_cast<float>(textHeight));
    g.setColour(juce::Colours::white.withAlpha(0.96f));
    g.drawFittedText(label, textX + 2, textY, textWidth - 4, textHeight,
                     juce::Justification::centredLeft, 1, 0.8f);

    ++chunksDrawn;
    if (chunksDrawn >= maxChunks)
      break;
  }
}
