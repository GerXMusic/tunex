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


void PianoRollComponent::drawNotes(juce::Graphics &g, NoteRenderPass pass)
{
  auto rendererPass = NoteRenderer::Pass::Overlay;
  if (pass == NoteRenderPass::Body)
    rendererPass = NoteRenderer::Pass::Body;
  else if (pass == NoteRenderPass::HoverShadow)
    rendererPass = NoteRenderer::Pass::HoverShadow;
  else if (pass == NoteRenderPass::HoveredBody)
    rendererPass = NoteRenderer::Pass::HoveredBody;

  const bool splitModeActive = editMode == EditMode::Split;
  noteRenderer->setHoveredNote(hoveredNote);
  noteRenderer->setShowNoteFramesDebug(showNoteFramesDebug);
  // N12 (D-354): the active item is painted with the same style as every other
  // item of the track. No branch on "active" here: only the selection, which
  // lives on the note (D-349), can make a note look different.
  const RegionNoteStyle style =
      trackRegionNoteStyle(showDeltaPitch, showBasePitch);
  applyRegionNoteStyle(*noteRenderer, style);
  noteRenderer->setWaveformVisualGain(waveformVisualGain);
  if (previewNoteRenderer)
    previewNoteRenderer->setWaveformVisualGain(waveformVisualGain);
  // Tarea 3: con el bypass, las notas se ven en gris y en su posicion y altura
  // de fuente (la melodia original, sin las modificaciones).
  noteRenderer->setGreyscale(bypassView);
  noteRenderer->setOriginalPitchView(bypassView);
  noteRenderer->setPreviewPlaybackState(previewPlaybackActive,
                                        previewPlaybackStartFrame,
                                        previewPlaybackEndFrame,
                                        previewPlaybackCurrentTime);
  // D-309: the engine drawer pushes the visual block map and the blocks of the
  // explicit selection; the renderer only looks them up per note.
  if (engineViewActive)
  {
    const auto &map = ensureEngineBlockMap();
    noteRenderer->setEngineBlockView(true, &map,
                                     getActiveEngineBlockIndices());
  }
  else
  {
    noteRenderer->setEngineBlockView(false, nullptr, {});
  }
  // D-309: inactive regions never paint engine borders. A1 (D-410): the white
  // sweep line no longer exists in any view; the preview renderer only needs
  // to know whether the engine borders are on.
  if (previewNoteRenderer)
    previewNoteRenderer->setEngineBlockView(engineViewActive, nullptr, {});
  // The layer alpha is part of the style (1.0 for every item of the track).
  // Wrapping the body pass consumes it on this path too, so the two paths
  // cannot disagree about it.
  std::optional<juce::Graphics::ScopedSaveState> itemLayer;
  if (pass == NoteRenderPass::Body)
  {
    itemLayer.emplace(g);
    g.setOpacity(style.layerOpacity);
  }
  noteRenderer->draw(g, rendererPass, splitModeActive, getWidth());
}

void PianoRollComponent::drawBypassSourceCurve(juce::Graphics &g)
{
  if (project == nullptr)
    return;
  drawSourceCurveForProject(g, *project);
}

void PianoRollComponent::drawSourceCurveForProject(juce::Graphics &g,
                                                   const Project &sourceProject) const
{
  const auto &audio = sourceProject.getAudioData();
  const auto &f0 = audio.denseF0.empty() ? audio.f0 : audio.denseF0;
  if (f0.empty() || audio.sampleRate <= 0.0)
    return;
  const auto &voiced = audio.voicedMask;
  const double frameSeconds =
      static_cast<double>(HOP_SIZE) / audio.sampleRate;
  juce::Path path;
  bool started = false;
  for (int frame = 0; frame < static_cast<int>(f0.size()); ++frame)
  {
    const bool isVoiced = voiced.empty() ||
                          (frame < static_cast<int>(voiced.size()) &&
                           static_cast<bool>(voiced[static_cast<size_t>(frame)]));
    const float hz = f0[static_cast<size_t>(frame)];
    if (!isVoiced || hz <= 0.0f)
    {
      started = false;
      continue;
    }
    const float midi = 69.0f + 12.0f * std::log2(hz / 440.0f);
    const float x = timeToX(frame * frameSeconds);
    // midiToY() devuelve el borde superior de la fila; el centro esta medio
    // semitono mas abajo (mismo criterio que NoteRenderer). Sin esto la curva
    // de la fuente se dibujaba medio semitono por encima de las notas.
    const float y = midiToY(midi) + pixelsPerSemitone * 0.5f;
    if (!started)
    {
      path.startNewSubPath(x, y);
      started = true;
    }
    else
    {
      path.lineTo(x, y);
    }
  }
  g.setColour(APP_COLOR_TEXT_MUTED);
  g.strokePath(path, juce::PathStrokeType(1.5f));
}

void PianoRollComponent::drawPitchCurves(juce::Graphics &g)
{
  PitchCurveRenderer::Params params;
  // N12 (D-354): the curve of an item is part of the same style, so the active
  // item and the neighbours share these two switches.
  const RegionNoteStyle style =
      trackRegionNoteStyle(showDeltaPitch, showBasePitch);
  params.showDeltaPitch = style.showDeltaPitch;
  params.showBasePitch = style.showBasePitch;
  params.showUvInterpolationDebug = showUvInterpolationDebug;
  params.showActualF0Debug = showActualF0Debug;
  params.showCleanedF0Debug = showCleanedF0Debug;
  params.showVocoderF0Debug = showVocoderF0Debug;
  params.hidePitchCurves = false;
  params.componentWidth = getWidth();

  if (editMode == EditMode::PitchDrawing && pitchDrawingHandler_ &&
      pitchDrawingHandler_->hasAnchors())
  {
    auto oldParams = params;
    oldParams.showDeltaPitch = true;
    oldParams.showBasePitch = false;
    oldParams.showUvInterpolationDebug = false;
    oldParams.showActualF0Debug = false;
    oldParams.showCleanedF0Debug = false;
    oldParams.showVocoderF0Debug = false;
    oldParams.pitchCurveAlpha = 0.24f;
    oldParams.midiCurveOverride = &pitchDrawingHandler_->getOriginalMidiCurve();
    pitchCurveRenderer->draw(g, oldParams);

    params.showDeltaPitch = true;
    params.pitchCurveAlpha = 1.0f;
    params.midiCurveOverride = &pitchDrawingHandler_->getPreviewMidiCurve();
  }
  pitchCurveRenderer->draw(g, params);
}

void PianoRollComponent::drawMidiGuideGhosts(juce::Graphics &g)
{
  midiGuideGhostsPaintedLast = 0;
  if (midiGuideLayers.empty() || coordMapper == nullptr)
    return;
  if (!(pixelsPerSecond > 0.0f))
    return;

  // V2/D-373: the window really on screen, the same rule drawRegionPreviews and
  // the note layer use. V1 measured the old clip [0, getWidth()/pps]: with the
  // view scrolled past it the ghosts were dropped (painted 0 with 51 in view).
  const auto window = getVisibleProjectRange();
  if (!(window.second > window.first))
    return;
  const double edgeMargin = 1.0 / static_cast<double>(pixelsPerSecond);

  // Read-only layers: dashed blocks, one colour per SOURCE (D-401 §5). The
  // ACTIVE source is drawn last and slightly stronger; nothing here paints over
  // the active notes (that is drawMidiGuideGhostOutlines, contour only).
  const float dashLengths[] = {4.0f, 3.0f};
  juce::PathStrokeType stroke(1.2f);

  const auto drawLayer = [&](MidiGuideLayer &layer) {
    layer.paintedLast = 0;
    if (!layer.visible || !layer.drawn || layer.ghosts.empty())
      return;

    const juce::Colour colour = midiGuideColour(layer.colour);
    // 0.6.7: in light mode the pastel source colours sat too close to the pale
    // canvas. Darken them and strengthen the dashed contour/label, keeping
    // each source's own hue. Dark mode keeps its original readability.
    const bool lightTheme = currentThemeMode() == 1;
    const bool greyTheme = currentThemeMode() == 2;
    // 0.6.12: on the mid-grey canvas neither the pastel nor its darkened
    // version had enough contrast. Lift the outline/label colour to a
    // readable pastel and keep a darker tinted fill so each source stays
    // distinguishable at a glance.
    const juce::Colour ink =
        lightTheme ? colour.darker(0.42f)
                   : (greyTheme ? ensureReadableColour(colour,
                                                       APP_COLOR_CANVAS_ROW_WHITE,
                                                       4.5f, true)
                                : colour);
    const juce::Colour fillInk = greyTheme ? colour.darker(0.45f) : ink;
    const float fillAlpha = layer.active ? (lightTheme ? 0.20f : (greyTheme ? 0.34f : 0.10f))
                                         : (lightTheme ? 0.12f : (greyTheme ? 0.20f : 0.06f));
    const float outlineAlpha = layer.active ? (lightTheme ? 1.0f : (greyTheme ? 1.0f : 0.85f))
                                            : (lightTheme ? 0.82f : (greyTheme ? 0.78f : 0.55f));

    for (const auto &ghost : layer.ghosts)
    {
      // R2/D-313: host -> project here, with the offset the mapper publishes
      // now. The ghost keeps its host instant whatever item is active, so
      // selecting another item cannot leave the layer where the old one put it.
      // R5b/D-356: this is the same mapping frameForRegion applies to the notes
      // (project = host - projectHostOffsetSeconds), and it does not ask which
      // item the ghost belongs to: a guide covers the whole track (SCOPE=A).
      const double startProject =
          coordMapper->timelineToProject(ghost.startHostSeconds);
      const double endProject =
          coordMapper->timelineToProject(ghost.endHostSeconds);

      // One pixel of slack so a note that crosses the border is still painted;
      // the main-area clip trims it. The count below keeps the exact window, so
      // painted_last == in_view is reproducible (the sliver is not counted).
      if (endProject < window.first - edgeMargin ||
          startProject > window.second + edgeMargin)
        continue;
      if (endProject >= window.first && startProject <= window.second)
        ++layer.paintedLast;

      const float x = timeToX(startProject);
      const float right = timeToX(endProject);
      const float width = juce::jmax(2.0f, right - x);
      auto rect = juce::Rectangle<float>(x, midiToY(ghost.pitch), width,
                                         juce::jmax(6.0f, pixelsPerSemitone));
      rect = rect.reduced(0.0f, 1.0f);

      g.setColour(fillInk.withAlpha(fillAlpha));
      g.fillRoundedRectangle(rect, 3.0f);

      juce::Path outline;
      outline.addRoundedRectangle(rect, 3.0f);
      juce::Path dashed;
      juce::PathStrokeType guideStroke((lightTheme || greyTheme) ? 1.5f : 1.2f);
      guideStroke.createDashedStroke(dashed, outline, dashLengths, 2);
      g.setColour(ink.withAlpha(outlineAlpha));
      g.fillPath(dashed);

      if (width > 26.0f)
      {
        g.setColour(ink.withAlpha((lightTheme || greyTheme)
                                      ? 1.0f
                                      : (layer.active ? 0.9f : 0.7f)));
        g.setFont((lightTheme || greyTheme)
                      ? AppFont::getBoldFont(
                            juce::jmin(11.0f, pixelsPerSemitone * 0.9f))
                      : AppFont::getFont(
                            juce::jmin(11.0f, pixelsPerSemitone * 0.9f)));
        g.drawText(juce::String(ghost.label),
                   rect.withTrimmedLeft(3.0f).toNearestInt(),
                   juce::Justification::centredLeft, false);
      }
    }
  };

  // D-401 §6 order among the guides: the non-active ones first, the selected
  // one on top of them and still below the active notes.
  for (auto &layer : midiGuideLayers)
    if (!layer.active)
      drawLayer(layer);
  for (auto &layer : midiGuideLayers)
    if (layer.active)
      drawLayer(layer);

  for (const auto &layer : midiGuideLayers)
    if (layer.active)
      midiGuideGhostsPaintedLast = layer.paintedLast;
}

void PianoRollComponent::drawMidiGuideGhostOutlines(juce::Graphics &g)
{
  if (midiGuideLayers.empty() || coordMapper == nullptr || project == nullptr)
    return;
  if (!(pixelsPerSecond > 0.0f) || !(pixelsPerSemitone > 0.0f))
    return;

  const auto window = getVisibleProjectRange();
  if (!(window.second > window.first))
    return;

  // V2/D-373: the guides sit below the active notes on purpose (the body of an
  // edit stays readable). V3/D-403 keeps that and redraws ONLY the active
  // source's contour - no fill, no label - when an active note covers it. The
  // other sources are read-only references and stay under the notes.
  const MidiGuideLayer *active = nullptr;
  for (const auto &layer : midiGuideLayers)
    if (layer.active)
    {
      active = &layer;
      break;
    }
  if (active == nullptr || !active->visible || !active->drawn)
    return;

  const bool lightTheme = currentThemeMode() == 1;
  const bool greyTheme = currentThemeMode() == 2;
  const auto activeBase = midiGuideColour(active->colour);
  const juce::Colour ghostColour =
      lightTheme ? activeBase.darker(0.42f)
                 : (greyTheme ? ensureReadableColour(
                                    activeBase, APP_COLOR_CANVAS_ROW_WHITE,
                                    4.5f, true)
                              : activeBase);
  const float dashLengths[] = {4.0f, 3.0f};
  juce::PathStrokeType stroke((lightTheme || greyTheme) ? 1.5f : 1.2f);
  const double sampleRate =
      SAMPLE_RATE > 0 ? static_cast<double>(SAMPLE_RATE) : 44100.0;
  const double hopSize = static_cast<double>(HOP_SIZE);

  const auto noteCovers = [this, sampleRate, hopSize](double startProject,
                                                      double endProject,
                                                      float pitch) {
    for (const auto &note : project->getNotes())
    {
      if (note.isRest())
        continue;
      const double noteStart =
          static_cast<double>(note.getStartFrame()) * hopSize / sampleRate;
      const double noteEnd =
          static_cast<double>(note.getEndFrame()) * hopSize / sampleRate;
      if (endProject < noteStart || startProject > noteEnd)
        continue;
      if (std::abs(note.getAdjustedMidiNote() - pitch) <= 0.5f)
        return true;
    }
    return false;
  };

  for (const auto &ghost : active->ghosts)
  {
    const double startProject =
        coordMapper->timelineToProject(ghost.startHostSeconds);
    const double endProject =
        coordMapper->timelineToProject(ghost.endHostSeconds);
    if (endProject < window.first || startProject > window.second)
      continue;
    if (!noteCovers(startProject, endProject, ghost.pitch))
      continue;

    const float x = timeToX(startProject);
    const float right = timeToX(endProject);
    const float width = juce::jmax(2.0f, right - x);
    auto rect = juce::Rectangle<float>(x, midiToY(ghost.pitch), width,
                                       juce::jmax(6.0f, pixelsPerSemitone));
    rect = rect.reduced(0.0f, 1.0f);

    juce::Path outline;
    outline.addRoundedRectangle(rect, 3.0f);
    juce::Path dashed;
    stroke.createDashedStroke(dashed, outline, dashLengths, 2);
    g.setColour(ghostColour.withAlpha((lightTheme || greyTheme) ? 1.0f : 0.85f));
    g.fillPath(dashed);
  }
}
