#include "PianoRollComponent.h"
#include <algorithm>
#include <cmath>
#include <map>
#include "../Domain/PitchMacroScope.h"
#include "../Utils/Core/AppLogger.h"
#include "../Undo/AmplitudeAction.h"
#include "../Undo/InspectorEditAction.h"
#include "../Utils/Core/BasePitchCurve.h"
#include "../Utils/Core/CurveResampler.h"
#include "../Utils/Core/Constants.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/UI/TimecodeFont.h"
#include "../Utils/UI/Theme.h"
#include "../Domain/PitchCurveProcessor.h"
#include "../Domain/ScaleUtils.h"
#include "../Domain/NotePitch.h"
#include "../Domain/HarmonyUtils.h"
#include "../Domain/TimingRegionUtils.h"
#include "../Utils/Core/TimingQuantize.h"
#include "../Undo/TimingAction.h"
#include "../Undo/ResetNoteEditsAction.h"
#include "../Undo/TrackDragAction.h"
#include "../Undo/NoteMuteAction.h"
#include "../Undo/NoteDeleteAction.h"
#include "PianoRoll/PianoRollViewHelpers.h"
#include "PianoRoll/TimelineGridSnap.h"
#include "Components/AppFont.h"
#include "PianoRoll/VisualWaveformEnvelope.h"
#include "PianoRoll/RegionNoteStyle.h"
#include "PianoRoll/States/LoopDragHandler.h"
#include "PianoRoll/States/SelectHandler.h"
#include "PianoRoll/States/SplitHandler.h"
#include "PianoRoll/States/PitchDrawingHandler.h"
#include "PianoRoll/States/TimingHandler.h"
#include "PianoRoll/States/NoteEditState.h"
#include "PianoRoll/PitchDrawingConfirmationPanel.h"
#include "Components/PitchPopupMenu.h"
#include "Components/CanvasPopupMenu.h"
#include "EngineColours.h"
#include "BinaryData.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace
{
  // 0.3.10: the split cursor ships black. The user asked for the contextual
  // cut cursor to be white; keep its alpha (antialiasing) and replace the RGB.
  juce::Image recolourOpaqueWhite(juce::Image image)
  {
    for (int y = 0; y < image.getHeight(); ++y)
      for (int x = 0; x < image.getWidth(); ++x)
      {
        const auto pixel = image.getPixelAt(x, y);
        image.setPixelAt(
            x, y, juce::Colours::white.withAlpha(pixel.getAlpha()));
      }
    return image;
  }

  juce::Image createSplitCursorImage()
  {
    auto image = juce::ImageFileFormat::loadFrom(
        BinaryData::splitcursor_png,
        static_cast<size_t>(BinaryData::splitcursor_pngSize));
    image = image.rescaled(image.getWidth() / 2, image.getHeight() / 2,
                           juce::Graphics::highResamplingQuality);
    return recolourOpaqueWhite(image);
  }

  juce::Image createMergeCursorImage()
  {
    auto image = juce::ImageFileFormat::loadFrom(
        BinaryData::mergecursor_png,
        static_cast<size_t>(BinaryData::mergecursor_pngSize));
    return image.rescaled(image.getWidth() / 2, (image.getHeight() + 1) / 2,
                          juce::Graphics::highResamplingQuality);
  }

  juce::Image createZoomCursorImage()
  {
    auto image = juce::ImageFileFormat::loadFrom(
        BinaryData::zoom_png,
        static_cast<size_t>(BinaryData::zoom_pngSize));
    image = image.rescaled(image.getWidth() / 2, (image.getHeight() + 1) / 2,
                           juce::Graphics::highResamplingQuality);
    // 0.3.11: the Ctrl lupa ships black; the user asked for it white.
    return recolourOpaqueWhite(image);
  }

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

  int normalizeTimelineBeatDenominator(int denominator)
  {
    denominator = juce::jlimit(1, 32, denominator);
    int normalized = 1;
    while (normalized < denominator)
      normalized <<= 1;
    const int lower = normalized >> 1;
    if (lower >= 1 && (denominator - lower) < (normalized - denominator))
      normalized = lower;
    return juce::jlimit(1, 32, normalized);
  }

  double gridDivisionToQuarterNotes(TimelineGridDivision division)
  {
    switch (division)
    {
    case TimelineGridDivision::Whole:
      return 4.0;
    case TimelineGridDivision::Half:
      return 2.0;
    case TimelineGridDivision::Quarter:
      return 1.0;
    case TimelineGridDivision::Eighth:
      return 0.5;
    case TimelineGridDivision::Sixteenth:
      return 0.25;
    case TimelineGridDivision::ThirtySecond:
      return 0.125;
    }
    return 1.0;
  }

}

PianoRollComponent::PianoRollComponent()
    : splitMouseCursor(createSplitCursorImage(), 10, 8),
      mergeMouseCursor(createMergeCursorImage(), 10, 8),
      zoomMouseCursor(createZoomCursorImage(), 6, 6)
{
  // 0.3.9: every catalog tool gets its own piano-roll cursor, drawn from the
  // same vector icon as the toolbar. The two contextual gestures (stretch and
  // transition) have their own figures.
  for (int i = 0; i < kEditorToolCount; ++i)
  {
    const auto tool = static_cast<EditorTool>(i);
    const auto icon = iconForTool(tool);
    // 0.3.11: the Formant cursor is the only inverted badge (white with black
    // and wider bars).
    toolMouseCursors[static_cast<size_t>(i)] =
        juce::MouseCursor(makeToolCursorImage(
                              icon, 32, tool == EditorTool::Formant),
                          1, 1);
    outlinedMouseCursors[static_cast<size_t>(i)] = juce::MouseCursor(
        makeOutlinedToolCursorImage(icon), 16, 16);
  }
  stretchMouseCursor = juce::MouseCursor(makeStretchCursorImage(), 16, 16);
  transitionMouseCursor =
      juce::MouseCursor(makeTransitionCursorImage(), 16, 16);
  // 0.3.12: the Fade tool keeps both ramps for the pointer while the catalog
  // lists a single entry.
  fadeInMouseCursor =
      juce::MouseCursor(makeOutlinedToolCursorImage(GuiIcon::FadeInTool), 16, 16);
  fadeOutMouseCursor =
      juce::MouseCursor(makeOutlinedToolCursorImage(GuiIcon::FadeOutTool), 16, 16);
  eraserMouseCursor =
      juce::MouseCursor(makeOutlinedToolCursorImage(GuiIcon::EraserTool), 16, 16);

  // Initialize modular components
  coordMapper = std::make_unique<CoordinateMapper>();
  pianoKeysRenderer = std::make_unique<PianoKeysRenderer>();
  gridRenderer = std::make_unique<GridRenderer>();
  timelineRenderer = std::make_unique<TimelineRenderer>();
  waveformBackgroundRenderer = std::make_unique<WaveformBackgroundRenderer>();
  noteRenderer = std::make_unique<NoteRenderer>();
  pitchCurveRenderer = std::make_unique<PitchCurveRenderer>();
  // Track mode draws inactive regions with their own renderer instances. They
  // get no interaction handlers, so drags, hovers and selections on the
  // active region can never show up in them.
  previewNoteRenderer = std::make_unique<NoteRenderer>();
  previewCurveRenderer = std::make_unique<PitchCurveRenderer>();
  previewNoteRenderer->setGreyscale(false);
  scrollZoomController = std::make_unique<ScrollZoomController>();
  pitchEditor = std::make_unique<PitchEditor>();
  boxSelector = std::make_unique<BoxSelector>();
  noteSplitter = std::make_unique<NoteSplitter>();
  pitchToolHandles = std::make_unique<PitchToolHandles>();
  pitchToolController = std::make_unique<PitchToolController>();
  interactionContext = std::make_unique<PianoRollInteractionContext>(*this);

  // Initialize interaction handlers
  loopDragHandler_ = std::make_unique<LoopDragHandler>(*this);
  selectHandler_ = std::make_unique<SelectHandler>(*this);
  splitHandler_ = std::make_unique<SplitHandler>(*this);
  pitchDrawingHandler_ = std::make_unique<PitchDrawingHandler>(*this);
  timingHandler_ = std::make_unique<TimingHandler>(*this);
  currentHandler_ = selectHandler_.get();

  // Wire up components
  pianoKeysRenderer->setCoordinateMapper(coordMapper.get());
  gridRenderer->setCoordinateMapper(coordMapper.get());
  timelineRenderer->setCoordinateMapper(coordMapper.get());
  waveformBackgroundRenderer->setCoordinateMapper(coordMapper.get());
  waveformBackgroundRenderer->setPitchToolController(pitchToolController.get());
  // Lets the waveform renderer request a full-quality rebuild once a zoom settles.
  waveformBackgroundRenderer->onRepaintRequested = [this] { repaint(); };
  noteRenderer->setCoordinateMapper(coordMapper.get());
  noteRenderer->setSelectHandler(selectHandler_.get());
  noteRenderer->setSplitHandler(splitHandler_.get());
  noteRenderer->setPitchEditor(pitchEditor.get());
  noteRenderer->setPitchToolController(pitchToolController.get());
  noteRenderer->setBoxSelector(boxSelector.get());
  pitchCurveRenderer->setCoordinateMapper(coordMapper.get());
  previewNoteRenderer->setCoordinateMapper(coordMapper.get());
  previewCurveRenderer->setCoordinateMapper(coordMapper.get());
  pitchCurveRenderer->setSelectHandler(selectHandler_.get());
  pitchCurveRenderer->setPitchEditor(pitchEditor.get());
  scrollZoomController->setCoordinateMapper(coordMapper.get());
  pitchEditor->setCoordinateMapper(coordMapper.get());
  noteSplitter->setCoordinateMapper(coordMapper.get());

  // Setup scrollZoomController callbacks
  scrollZoomController->onRepaintNeeded = [this]()
  { repaint(); };
  scrollZoomController->onZoomChanged = [this](float pps)
  {
    if (onZoomChanged)
      onZoomChanged(pps);
  };
  scrollZoomController->onScrollChanged = [this](double x)
  {
    if (onScrollChanged)
      onScrollChanged(x);
  };

  // Setup pitchEditor callbacks
  pitchEditor->onNoteSelected = [this](Note *note)
  {
    if (onNoteSelected)
      onNoteSelected(note);
  };
  pitchEditor->onPitchEdited = [this]()
  {
    repaint();
    if (onPitchEdited)
      onPitchEdited();
  };
  pitchEditor->onPitchEditFinished = [this]()
  {
    if (onPitchEditFinished)
      onPitchEditFinished();
  };
  pitchEditor->onBasePitchCacheInvalidated = [this]()
  {
    invalidateBasePitchCache();
  };

  // Setup pitchToolController callbacks
  pitchToolController->onPitchEdited = [this]()
  {
    invalidateWaveformCache();
    updatePitchToolHandlesFromSelection();
    updatePreviewButtonBounds();
    repaint();
    if (onPitchEdited)
      onPitchEdited();
  };

  pitchToolController->onAmplitudeEdited = [this]()
  {
    invalidateWaveformCache();
    updatePitchToolHandlesFromSelection();
    updatePreviewButtonBounds();
    repaint();
    if (onAmplitudeEdited) onAmplitudeEdited();
  };

  // Setup noteSplitter callbacks
  noteSplitter->onNoteSplit = [this]()
  {
    invalidateBasePitchCache();
    repaint();
  };

  addAndMakeVisible(horizontalScrollBar);
  addAndMakeVisible(verticalScrollBar);

  // Use scrollZoomController's scrollbars
  addAndMakeVisible(scrollZoomController->getHorizontalScrollBar());
  addAndMakeVisible(scrollZoomController->getVerticalScrollBar());

  horizontalScrollBar.addListener(this);
  verticalScrollBar.addListener(this);

  // Style scrollbars to match theme
  styleCanvasScrollBar(horizontalScrollBar);
  styleCanvasScrollBar(verticalScrollBar);

  // Set initial scroll range
  verticalScrollBar.setRangeLimits(0, (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) *
                                          pixelsPerSemitone);
  verticalScrollBar.setCurrentRange(0, 500);

  // Default view centered on C3-C4 (MIDI 48-60)
  centerOnPitchRange(48.0f, 60.0f);

  // Enable keyboard focus for shortcuts
  setWantsKeyboardFocus(true);
  setMouseClickGrabsKeyboardFocus(true);

  // No extra controls here; overview lives outside the piano roll.
  int previewImageSize = 0;
  if (const auto *previewImageData =
          BinaryData::getNamedResource("preview_png", previewImageSize))
  {
    previewButton.setImage(
        juce::ImageFileFormat::loadFrom(previewImageData, previewImageSize));
    previewButtonWidth = std::max(1, previewButton.getWidth());
    previewButtonHeight = std::max(1, previewButton.getHeight());
  }
  previewButton.setTooltip(TR("tooltip.context_audition"));
  previewButton.setVisible(false);
  previewButton.onClick = [this]()
  {
    if (hoveredNote)
      triggerPreviewForNote(*hoveredNote);
  };
  addAndMakeVisible(previewButton);

  int resetImageSize = 0;
  if (const auto *resetImageData =
          BinaryData::getNamedResource("reset_png", resetImageSize))
  {
    resetButton.setImage(
        juce::ImageFileFormat::loadFrom(resetImageData, resetImageSize));
    resetButtonWidth = std::max(1, resetButton.getWidth());
    resetButtonHeight = std::max(1, resetButton.getHeight());
  }
  resetButton.setTooltip(TR("tooltip.restore_original"));
  resetButton.setVisible(false);
  resetButton.onClick = [this]()
  {
    if (hoveredNote)
      showResetMenu(*hoveredNote);
  };
  addAndMakeVisible(resetButton);

  pitchDrawingConfirmationPanel = std::make_unique<PitchDrawingConfirmationPanel>();
  pitchDrawingConfirmationPanel->onApply = [this]
  {
    if (!pitchDrawingHandler_ || !pitchDrawingHandler_->apply())
      return;

    // The preview has already been rendered. Confirmation only promotes the
    // current transient state into undo history and persistent project state.
    invalidateBasePitchCache();
    if (onPitchEdited)
      onPitchEdited();
    if (onPitchEditCommitted)
      onPitchEditCommitted();
  };
  pitchDrawingConfirmationPanel->onCancel = [this]
  {
    if (pitchDrawingHandler_)
      pitchDrawingHandler_->cancel();
  };
  addAndMakeVisible(*pitchDrawingConfirmationPanel);
  pitchDrawingConfirmationPanel->setVisible(false);
}

PianoRollComponent::~PianoRollComponent()
{
  horizontalScrollBar.removeListener(this);
  verticalScrollBar.removeListener(this);
}

int PianoRollComponent::getVisibleContentWidth() const
{
  constexpr int verticalScrollBarSize = APP_SCROLLBAR_THICKNESS;
  return std::max(0, getWidth() - pianoKeysWidth - verticalScrollBarSize);
}

int PianoRollComponent::getVisibleContentHeight() const
{
  constexpr int horizontalScrollBarSize = APP_SCROLLBAR_THICKNESS;
  return std::max(0, getHeight() - headerHeight -
                         (showHorizontalScrollBar ? horizontalScrollBarSize : 0));
}

void PianoRollComponent::setHorizontalScrollBarVisible(bool shouldShow)
{
  if (showHorizontalScrollBar == shouldShow)
    return;

  showHorizontalScrollBar = shouldShow;
  horizontalScrollBar.setVisible(showHorizontalScrollBar);
  resized();
  repaint();
}

void PianoRollComponent::invalidateWaveformCache()
{
  waveformBackgroundRenderer->invalidateCache();
}

void PianoRollComponent::beginMacroCurvePreview(const std::vector<Note*>& notes)
{
  pitchCurveRenderer->beginMacroPreview(notes);
}

void PianoRollComponent::beginInactiveMacroPreview(
    const std::vector<TrackPitchMacroTarget>& targets)
{
  // N10 (D-350): the other items are drawn from their live Projects, so a
  // track-wide preview needs no bindings. The gesture that is asking for it
  // already changed those projects' notes; the only thing left is to keep the
  // inactive layer refreshing while it runs, warning for at most one frame.
  if (inactiveTrackPreview || targets.empty()) return;
  inactiveTrackPreview = true;
  lastInactiveMacroUpdate = 0.0;
}

void PianoRollComponent::endMacroCurvePreview()
{
  pitchCurveRenderer->endMacroPreview();
  // The notes were mutated and restored by whoever ran the preview; nothing is
  // mirrored back here any more, only the layer that drew them is dropped.
  if (inactiveTrackPreview)
  {
    inactiveTrackPreview = false;
    inactiveLayer = {};
  }
}

void PianoRollComponent::invalidateBasePitchCache()
{
  pitchCurveRenderer->invalidateBasePitchCache();
}

void PianoRollComponent::setRegionPreviews(MainViewRegionPreviewList previews)
{
  regionPreviews = std::move(previews);
  waveformBackgroundRenderer->setRegionPreviews(
      withoutPinnedRegions(regionPreviews));
  regionPreviewsEndSeconds = 0.0;
  if (regionPreviews)
    for (const auto &region : *regionPreviews)
      regionPreviewsEndSeconds =
          std::max(regionPreviewsEndSeconds, region.endSeconds);
  // The active region's window comes from the same list now, so the take's
  // background span follows a republication instead of only a mode change.
  waveformBackgroundRenderer->setProjectDrawRange(getTrackModeActiveSpan());
  invalidateWaveformCache();
  inactiveLayer = {};
  pinnedLayer = {};

  // The pointer may now sit over a region that changed state.
  if (swallowGestureUntilMouseUp && !isMouseButtonDown())
    swallowGestureUntilMouseUp = false;

  updateScrollBars();
  repaint();
}

PianoRollComponent::RegionFrame
PianoRollComponent::frameForRegion(const MainViewRegionPreview &region) const
{
  // N10 (D-350): the one rule that maps a preview's Project onto this canvas.
  // The active region, every inactive one and the pinned ones place their
  // notes through it; nothing else decides where an item's notes go.
  RegionFrame frame;
  frame.zeroProjectSeconds = timelineToProject(region.projectHostOffsetSeconds);
  frame.scrollX = scrollX - frame.zeroProjectSeconds * pixelsPerSecond;
  frame.windowStartSeconds = region.sourceStartSeconds;
  frame.windowEndSeconds =
      std::max(region.sourceStartSeconds, region.sourceEndSeconds);
  return frame;
}

const MainViewRegionPreview *PianoRollComponent::findActiveRegionPreview() const
{
  if (!regionPreviews)
    return nullptr;
  for (const auto &region : *regionPreviews)
    if (region.active)
      return &region;
  return nullptr;
}

const MainViewRegionPreview *PianoRollComponent::findPreviewForKey(
    const juce::String &key) const
{
  if (!regionPreviews)
    return nullptr;
  for (const auto &region : *regionPreviews)
    if (region.key == key)
      return &region;
  return nullptr;
}

bool PianoRollComponent::previewContains(const MainViewRegionPreview &region,
                                         double projectSeconds) const
{
  // Previews are placed in host-timeline seconds; the canvas is in the active
  // modification's time.
  return region.contains(projectToTimeline(projectSeconds));
}

const MainViewRegionPreview* PianoRollComponent::findTrackRegionAtPointer(
    juce::Point<float> point, bool notesOnly) const
{
  if (!regionPreviews) return nullptr;
  const double hostTime = projectToTimeline(xToTime(point.x - pianoKeysWidth + scrollX));
  const float worldY = point.y - headerHeight + scrollY;
  const MainViewRegionPreview* background = nullptr;

  // The note hit-test walks the document index - the same enumeration the
  // drawing and notes_debug read - so it sees the live Note objects and never
  // a copy. Regions are visited in reverse drawing order so the topmost one
  // wins, as before.
  if (documentNoteIndex != nullptr) {
    for (auto regionIt = documentNoteIndex->regions.rbegin();
         regionIt != documentNoteIndex->regions.rend(); ++regionIt) {
      const auto& region = *regionIt;
      const auto* preview = findPreviewForKey(region.key);
      if (preview == nullptr || preview->pinned || !preview->contains(hostTime))
        continue;
      if (!background) background = preview;
      for (auto noteIt = region.notes.rbegin(); noteIt != region.notes.rend(); ++noteIt) {
        const auto* note = noteIt->note;
        if (note == nullptr || note->isRest()) continue;
        // The note's own frames, placed with the same offset the drawing uses
        // (frameForRegion): one rule for where an item's notes are.
        const double start =
            framesToSeconds(note->getVisualStartFrame()) + preview->projectHostOffsetSeconds;
        const double end =
            framesToSeconds(note->getVisualEndFrame()) + preview->projectHostOffsetSeconds;
        const float top = coordMapper->midiToY(note->getAdjustedMidiNote());
        if (hostTime >= start && hostTime < end && worldY >= top && worldY < top + pixelsPerSemitone)
          return preview;
      }
    }
  }

  // Empty space of an item still routes to it, analysed or not: only its
  // range is needed for that. Pinned clips are never clickable.
  if (background == nullptr && !notesOnly) {
    for (auto it = regionPreviews->rbegin(); it != regionPreviews->rend(); ++it) {
      const auto& region = *it;
      if (region.pinned || !region.contains(hostTime)) continue;
      background = &region;
      break;
    }
  }
  return notesOnly ? nullptr : background;
}

bool PianoRollComponent::prepareTrackPointer(juce::Point<float> point, bool notesOnly)
{
  if (!onInactiveRegionClicked || trackGestureActive || isMouseButtonDown()) return false;
  const float worldX = point.x - pianoKeysWidth + scrollX;
  const float worldY = point.y - headerHeight + scrollY;
  if (hoveredNote && pitchToolHandles && pitchToolHandles->containsLayoutPoint(worldX, worldY))
    return false;
  if (pitchDrawingHandler_ && pitchDrawingHandler_->hasAnchors()) return false;
  const auto* region = findTrackRegionAtPointer(point, notesOnly);
  if (!region) return false;
  const double offset = region->projectHostOffsetSeconds;
  const auto* boundWindow = findActiveRegionPreview();
  if (region->project == project && juce::approximatelyEqual(offset, projectToTimeline(0.0)) &&
      boundWindow && boundWindow->key == region->key)
    return false;
  const auto key = region->key;
  const auto* before = project;
  onInactiveRegionClicked(key);
  return before != project || !juce::approximatelyEqual(offset, projectToTimeline(0.0));
}

std::size_t PianoRollComponent::previewNotesFingerprint(
    const MainViewRegionPreviewList &previews)
{
  if (!previews)
    return 0;
  std::size_t hash = 1469598103934665603ull;
  const auto mix = [&hash](std::uint32_t value) {
    hash ^= value;
    hash *= 1099511628211ull;
  };
  const auto mixFloat = [&mix](float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    mix(bits);
  };
  for (const auto &region : *previews)
  {
    if (region.project == nullptr)
      continue;
    mix(static_cast<std::uint32_t>(
        reinterpret_cast<std::uintptr_t>(region.project) & 0xffffffffu));
    for (const auto &note : region.project->getNotes())
    {
      mix(static_cast<std::uint32_t>(note.getStartFrame()));
      mix(static_cast<std::uint32_t>(note.getEndFrame()));
      mixFloat(note.getMidiNote());
      mixFloat(note.getPitchOffset());
      mixFloat(note.getPitchDrift());
      mix(static_cast<std::uint32_t>(note.isSelected() ? 1u : 0u));
      mix(static_cast<std::uint32_t>(note.isMuted() ? 2u : 0u));
    }
  }
  return hash;
}

std::vector<float> PianoRollComponent::getBypassCurveCents(int firstFrame,
                                                         int lastFrame) const
{
  std::vector<float> curve;
  if (project == nullptr || lastFrame <= firstFrame)
    return curve;
  const auto &audio = project->getAudioData();
  const auto &f0 = audio.denseF0.empty() ? audio.f0 : audio.denseF0;
  const int total = static_cast<int>(f0.size());
  const int first = juce::jlimit(0, total, firstFrame);
  const int last = juce::jlimit(first, total, lastFrame);
  curve.reserve(static_cast<size_t>(last - first));
  for (int frame = first; frame < last; ++frame)
  {
    const float hz = f0[static_cast<size_t>(frame)];
    const float midi = hz > 0.0f ? 69.0f + 12.0f * std::log2(hz / 440.0f) : 0.0f;
    curve.push_back(midi * 100.0f);
  }
  return curve;
}

void PianoRollComponent::setEngineViewActive(bool active)
{
  if (engineViewActive == active)
    return;
  engineViewActive = active;
  if (engineViewActive)
    ensureEngineBlockMap(); // build before the first paint, not inside it
  repaint();
}

void PianoRollComponent::setGlobalSynthesisEngine(SynthesisEngineType engine)
{
  if (globalSynthesisEngine == engine)
    return;
  globalSynthesisEngine = engine;
  engineBlockCache.valid = false; // the fingerprint also covers it
  if (engineViewActive)
  {
    ensureEngineBlockMap();
    repaint();
  }
}

juce::uint64 PianoRollComponent::computeEngineBlockFingerprint() const
{
  if (project == nullptr)
    return 0;
  // FNV-1a over the cheap fields: times, stored engines, rest/deleted, the
  // global engine and the source buffer. Silence is never scanned here; only
  // when this changes.
  juce::uint64 hash = 1469598103934665603ull;
  auto mix = [&hash](juce::uint64 value)
  {
    hash ^= value;
    hash *= 1099511628211ull;
  };
  const auto &notes = project->getNotes();
  mix(static_cast<juce::uint64>(notes.size()));
  mix(static_cast<juce::uint64>(static_cast<int>(globalSynthesisEngine)));
  const auto &audio = project->getAudioData();
  const auto &source = audio.originalWaveform.getNumSamples() > 0
                           ? audio.originalWaveform
                           : audio.waveform;
  mix(static_cast<juce::uint64>(source.getNumSamples()));
  mix(static_cast<juce::uint64>(
      reinterpret_cast<juce::pointer_sized_int>(source.getReadPointer(0))));
  mix(static_cast<juce::uint64>(static_cast<int>(audio.sampleRate)));
  for (const auto &note : notes)
  {
    mix(static_cast<juce::uint64>(note.getStartFrame()));
    mix(static_cast<juce::uint64>(note.getEndFrame()));
    mix(static_cast<juce::uint64>(note.getSrcStartFrame()));
    mix(static_cast<juce::uint64>(note.getSrcEndFrame()));
    mix(static_cast<juce::uint64>(static_cast<int>(note.getEngine()) + 1));
    mix(note.isRest() ? 1u : 0u);
    mix(note.isDeleted() ? 1u : 0u);
  }
  return hash;
}

void PianoRollComponent::rebuildEngineBlockMap()
{
  engineBlockCache.valid = true;
  engineBlockCache.fingerprint = computeEngineBlockFingerprint();
  engineBlockCache.notePointers.clear();
  engineBlockCache.map.blocks.clear();
  engineBlockCache.map.blockOfNote.clear();
  if (project == nullptr)
    return;

  auto &notes = project->getNotes();
  engineBlockCache.notePointers.reserve(notes.size());
  for (auto &note : notes)
    engineBlockCache.notePointers.push_back(&note);

  const auto &audio = project->getAudioData();
  const auto &source = audio.originalWaveform.getNumSamples() > 0
                           ? audio.originalWaveform
                           : audio.waveform;
  engineBlockCache.map = engineBlocks::buildVisualBlocks(
      notes, globalSynthesisEngine, source,
      static_cast<int>(audio.sampleRate + 0.5), HOP_SIZE);
  ++engineBlockBuildCount;
}

const engineBlocks::VisualBlockMap &PianoRollComponent::ensureEngineBlockMap()
{
  if (project == nullptr)
  {
    engineBlockCache = EngineBlockCache{};
    return engineBlockCache.map;
  }
  const auto fingerprint = computeEngineBlockFingerprint();
  if (!engineBlockCache.valid ||
      fingerprint != engineBlockCache.fingerprint)
    rebuildEngineBlockMap();
  return engineBlockCache.map;
}

std::optional<SynthesisEngineType>
PianoRollComponent::getNoteBlockEngine(const Note &note)
{
  if (project == nullptr || note.isRest())
    return std::nullopt;
  const auto &map = ensureEngineBlockMap();
  const auto *first = project->getNotes().data();
  const auto *last = first + project->getNotes().size();
  if (&note < first || &note >= last)
    return std::nullopt;
  const int index = static_cast<int>(&note - first);
  const int blockIndex = map.blockForNote(index);
  if (blockIndex < 0)
    return std::nullopt;
  return map.blocks[static_cast<size_t>(blockIndex)].engine;
}

std::vector<int> PianoRollComponent::getActiveEngineBlockIndices()
{
  std::vector<int> blocks;
  if (project == nullptr)
    return blocks;
  const auto &map = ensureEngineBlockMap();
  auto *first = project->getNotes().data();
  for (Note *note : getSelectedNotes())
  {
    if (note == nullptr || note->isRest())
      continue;
    const int index = static_cast<int>(note - first);
    const int blockIndex = map.blockForNote(index);
    if (blockIndex >= 0 &&
        std::find(blocks.begin(), blocks.end(), blockIndex) == blocks.end())
      blocks.push_back(blockIndex);
  }
  return blocks;
}

bool PianoRollComponent::hasExplicitEngineSelection() const
{
  if (project == nullptr)
    return false;
  for (const auto &note : project->getNotes())
    if (note.isSelected() && !note.isRest() && !note.isDeleted())
      return true;
  return false;
}

std::vector<Note *> PianoRollComponent::getActiveEngineBlockNotes()
{
  std::vector<Note *> result;
  if (project == nullptr)
    return result;
  const auto &map = ensureEngineBlockMap();
  for (Note *note : getSelectedNotes())
  {
    if (note == nullptr || note->isRest())
      continue;
    const auto *first = project->getNotes().data();
    const int index = static_cast<int>(note - first);
    const int blockIndex = map.blockForNote(index);
    if (blockIndex < 0)
      continue;
    for (const int noteIndex :
         map.blocks[static_cast<size_t>(blockIndex)].noteIndices)
    {
      Note *candidate = &project->getNotes()[static_cast<size_t>(noteIndex)];
      if (std::find(result.begin(), result.end(), candidate) == result.end())
        result.push_back(candidate);
    }
  }
  return result;
}

void PianoRollComponent::setSweepState(bool active, int startFrame,
                                       int endFrame, int remaining)
{
  int sweepStart = startFrame;
  int sweepEnd = endFrame;
  std::optional<juce::Colour> sweepColour;
  bool neutral = false;
  if (active && engineViewActive && project != nullptr &&
      sweepEnd > sweepStart)
  {
    // Expand the dirty range to the first/last note of every visual block it
    // touches. One block sweeps in its engine colour; several (or none) use
    // the neutral colour, still as a border light, never the white line.
    const auto &map = ensureEngineBlockMap();
    std::vector<int> touched;
    for (const auto &block : map.blocks)
      if (block.startFrame < sweepEnd && block.endFrame > sweepStart)
        touched.push_back(block.index);
    if (!touched.empty())
    {
      int firstFrame = std::numeric_limits<int>::max();
      int lastFrame = std::numeric_limits<int>::min();
      for (const int blockIndex : touched)
      {
        const auto &block = map.blocks[static_cast<size_t>(blockIndex)];
        firstFrame = std::min(firstFrame, block.startFrame);
        lastFrame = std::max(lastFrame, block.endFrame);
      }
      sweepStart = firstFrame;
      sweepEnd = lastFrame;
      if (touched.size() == 1)
        sweepColour = engineColours::forEngine(
            map.blocks[static_cast<size_t>(touched.front())].engine);
      else
        neutral = true;
    }
  }

  lastSweepStartFrame = sweepStart;
  lastSweepEndFrame = sweepEnd;
  lastSweepNeutral = neutral;
  lastSweepActive = active;

  if (noteRenderer)
  {
    noteRenderer->setSweepState(active, sweepStart, sweepEnd, remaining);
    noteRenderer->setSweepBorderColour(sweepColour);
  }
  if (previewNoteRenderer)
    previewNoteRenderer->setSweepState(active, startFrame, endFrame,
                                       remaining);
}

void PianoRollComponent::setBypassView(bool active)
{
  if (bypassView == active)
    return;
  bypassView = active;
  repaint();
}

void PianoRollComponent::scrollBarMoved(juce::ScrollBar *scrollBar,
                                        double newRangeStart)
{
  if (scrollBar == &horizontalScrollBar)
  {
    scrollX = clampScrollX(newRangeStart);
    coordMapper->setScrollX(scrollX);

    // Notify scroll changed for synchronization
    if (onScrollChanged)
      onScrollChanged(scrollX);
  }
  else if (scrollBar == &verticalScrollBar)
  {
    scrollY = newRangeStart;
    coordMapper->setScrollY(newRangeStart);
  }
  updatePreviewButtonBounds();
  repaint();
}

void PianoRollComponent::setProject(Project *proj)
{
  // 0.4.0 (V2): a preview of the previous take must not outlive its project.
  if (project != proj && onProjectAuditionCancelRequested)
    onProjectAuditionCancelRequested();
  // A held piano key belongs to the take being left: release it, never let it
  // sound over the new project.
  if (project != proj && pianoKeyAuditionMouseDown)
  {
    pianoKeyAuditionMouseDown = false;
    if (onPianoKeyAuditionFinished)
      onPianoKeyAuditionFinished();
  }
  if (pitchDrawingHandler_)
    pitchDrawingHandler_->cancel();
  liveTimelineEndSeconds = 0.0;
  liveRecordingSampleRate = 0.0;
  project = proj;
  // R5b/D-356: the ghost list belongs to the DOCUMENT, not to the item. A new
  // active project must not clear it (that was the R5 bug: 111 -> 0 ghosts); the
  // painter re-maps host -> project with the offset it publishes now, the same
  // rule frameForRegion applies to the notes.
  hoveredNote = nullptr;
  // D-309: the visual block map belongs to the previous document.
  engineBlockCache = EngineBlockCache{};
  setPreviewPlaybackState(false, 0, 0);
  selectedScaleMode =
      project != nullptr ? project->getScaleMode() : ScaleMode::Chromatic;
  selectedScaleRootNote = project != nullptr ? project->getScaleRootNote() : 0;
  pitchReferenceHz = project != nullptr ? project->getPitchReferenceHz() : 440;
  snapToSemitoneDrag = project != nullptr ? project->getSnapToSemitones() : false;
  dragSnapMode = project != nullptr
                     ? project->getDragSnapMode()
                     : DragSnapMode::Chromatic;
  timelineDisplayMode = project != nullptr
                            ? project->getTimelineDisplayMode()
                            : TimelineDisplayMode::Beats;
  timelineBeatNumerator = project != nullptr ? project->getTimelineBeatNumerator() : 4;
  timelineBeatDenominator =
      project != nullptr ? project->getTimelineBeatDenominator() : 4;
  timelineTempoBpm = project != nullptr ? project->getTimelineTempoBpm() : 120.0;
  timelineGridDivision = project != nullptr
                             ? project->getTimelineGridDivision()
                             : TimelineGridDivision::Quarter;
  timelineSnapCycle = project != nullptr ? project->getTimelineSnapCycle() : false;
  previewScaleRootNote.reset();
  previewScaleMode.reset();

  // Update modular components
  gridRenderer->setProject(proj);
  timelineRenderer->setProject(proj);
  waveformBackgroundRenderer->setProject(proj); // also clears its cache
  noteRenderer->setProject(proj);
  pitchCurveRenderer->setProject(proj); // also clears its cache
  scrollZoomController->setProject(proj);
  pitchEditor->setProject(proj);
  pitchEditor->setSnapToSemitoneDragEnabled(snapToSemitoneDrag);
  pitchEditor->setDragSnapMode(dragSnapMode);
  pitchEditor->setPitchReferenceHz(pitchReferenceHz);
  noteSplitter->setProject(proj);
  pitchToolController->setProject(proj);

  // Note: waveform and base-pitch caches are cleared by their renderers'
  // setProject calls above.

  updatePitchToolHandlesFromSelection();

  updateScrollBars();
  repaint();
}

void PianoRollComponent::beginLiveRecordingWaveform(
    double sampleRate, double timelineOffsetSeconds)
{
  waveformBackgroundRenderer->beginLiveWaveform(sampleRate,
                                                timelineOffsetSeconds);
  liveRecordingSampleRate = sampleRate;
  liveTimelineEndSeconds = std::max(0.0, timelineOffsetSeconds);
  updateScrollBars();
  repaint();
}

void PianoRollComponent::appendLiveRecordingWaveform(
    const juce::AudioBuffer<float> &buffer)
{
  waveformBackgroundRenderer->appendLiveWaveform(buffer);
  if (liveRecordingSampleRate > 0.0)
    liveTimelineEndSeconds +=
        static_cast<double>(buffer.getNumSamples()) / liveRecordingSampleRate;
  updateScrollBars();
  repaint();
}

bool PianoRollComponent::extendTimelineTo(double endSeconds)
{
  const double newEndSeconds = std::max(0.0, endSeconds);
  if (newEndSeconds <= hostTimelineEndSeconds)
    return false;

  hostTimelineEndSeconds = newEndSeconds;
  updateScrollBars();
  repaint();
  return true;
}

void PianoRollComponent::refreshScaleFromProject()
{
  selectedScaleRootNote = project ? project->getScaleRootNote() : 0;
  selectedScaleMode = project ? project->getScaleMode() : ScaleMode::Chromatic;
  previewScaleRootNote.reset();
  previewScaleMode.reset();
  repaint();
}

void PianoRollComponent::setScaleMode(ScaleMode mode)
{
  if (selectedScaleMode == mode && !previewScaleMode.has_value())
    return;

  selectedScaleMode = mode;
  if (project != nullptr)
    project->setScaleMode(mode);
  previewScaleMode.reset();
  repaint();
}

void PianoRollComponent::setScaleRootNote(int noteInOctave)
{
  const int normalized = juce::jlimit(-1, 11, noteInOctave);
  const bool changed = selectedScaleRootNote != normalized;
  if (!changed && !previewScaleRootNote.has_value())
    return;

  selectedScaleRootNote = normalized;
  if (project != nullptr && changed)
    project->setScaleRootNote(normalized);
  previewScaleRootNote.reset();
  repaint();
}

void PianoRollComponent::setScaleRootPreview(std::optional<int> noteInOctave)
{
  std::optional<int> normalizedPreview;
  if (noteInOctave.has_value())
    normalizedPreview = juce::jlimit(-1, 11, *noteInOctave);

  if (previewScaleRootNote == normalizedPreview)
    return;

  previewScaleRootNote = normalizedPreview;
  repaint();
}

void PianoRollComponent::setScaleModePreview(std::optional<ScaleMode> mode)
{
  if (mode.has_value() &&
      (selectedScaleMode == ScaleMode::Chromatic ||
       selectedScaleMode == ScaleMode::None) &&
      !(snapToSemitoneDrag && dragSnapMode == DragSnapMode::Scale))
    mode.reset();

  if (previewScaleMode == mode)
    return;

  previewScaleMode = mode;
  repaint();
}

void PianoRollComponent::setSnapToSemitoneDrag(bool enabled)
{
  if (snapToSemitoneDrag == enabled)
    return;

  snapToSemitoneDrag = enabled;
  if (project != nullptr)
    project->setSnapToSemitones(enabled);
  pitchEditor->setSnapToSemitoneDragEnabled(enabled);
  repaint();
}

void PianoRollComponent::setDragSnapMode(DragSnapMode mode)
{
  if (dragSnapMode == mode)
    return;

  dragSnapMode = mode;
  if (project != nullptr)
    project->setDragSnapMode(mode);
  pitchEditor->setDragSnapMode(mode);
  repaint();
}

void PianoRollComponent::setPitchReferenceHz(int hz)
{
  const int normalized = juce::jlimit(420, 450, hz);
  if (pitchReferenceHz == normalized)
    return;

  pitchReferenceHz = normalized;
  if (project != nullptr)
    project->setPitchReferenceHz(normalized);
  pitchEditor->setPitchReferenceHz(normalized);
  repaint();
}

void PianoRollComponent::setTimelineDisplayMode(TimelineDisplayMode mode)
{
  if (timelineDisplayMode == mode)
    return;

  timelineDisplayMode = mode;
  if (project != nullptr)
    project->setTimelineDisplayMode(mode);
  repaint();
}

void PianoRollComponent::setTimelineBeatSignature(int numerator, int denominator,
                                                 bool persistToProject)
{
  const int normalizedNumerator = juce::jlimit(1, 32, numerator);
  const int normalizedDenominator = normalizeTimelineBeatDenominator(denominator);
  if (timelineBeatNumerator == normalizedNumerator &&
      timelineBeatDenominator == normalizedDenominator)
    return;

  timelineBeatNumerator = normalizedNumerator;
  timelineBeatDenominator = normalizedDenominator;
  if (project != nullptr && persistToProject)
    project->setTimelineBeatSignature(normalizedNumerator, normalizedDenominator);
  repaint();
}

void PianoRollComponent::setTimelineTempoBpm(double bpm, bool persistToProject)
{
  const double normalized = juce::jlimit(20.0, 300.0, bpm);
  if (std::abs(timelineTempoBpm - normalized) < 1.0e-6)
    return;

  timelineTempoBpm = normalized;
  if (project != nullptr && persistToProject)
    project->setTimelineTempoBpm(normalized);
  repaint();
}

void PianoRollComponent::setHostTempoMap(
    std::shared_ptr<const HostTempoMap> tempoMap)
{
  if (hostTempoMap == tempoMap)
    return;

  hostTempoMap = std::move(tempoMap);
  // R3 (D-316): the grid and the ruler now read this map, so a new snapshot
  // must be drawn at once.
  repaint();
}

std::pair<double, double> PianoRollComponent::getVisibleProjectRange() const
{
  // Content x = screen x - pianoKeysWidth + scrollX, so the first content
  // column on screen is scrollX and the last is scrollX + visibleWidth.
  const double pps =
      pixelsPerSecond > 0.0f ? static_cast<double>(pixelsPerSecond) : 1.0;
  return {static_cast<double>(scrollX) / pps,
          (static_cast<double>(scrollX) +
           static_cast<double>(getVisibleContentWidth())) /
              pps};
}

std::size_t PianoRollComponent::getMidiGuideGhostsInViewCount() const
{
  const auto range = getVisibleProjectRange();
  const double offset =
      coordMapper != nullptr ? coordMapper->getTimelineDisplayOffset() : 0.0;
  return countMidiGuideGhostsInProjectWindow(midiGuideGhosts, range.first,
                                             range.second, offset);
}

std::size_t PianoRollComponent::getMidiGuideGhostsVisibleCount() const
{
  if (coordMapper == nullptr)
    return 0;

  // Same pitch window the paint uses: content y in [scrollY, scrollY + height].
  const double pps = static_cast<double>(pixelsPerSemitone);
  if (pps <= 0.0)
    return 0;
  const double pitchTop = MAX_MIDI_NOTE - static_cast<double>(scrollY) / pps;
  const double pitchBottom =
      MAX_MIDI_NOTE -
      (static_cast<double>(scrollY) +
       static_cast<double>(getVisibleContentHeight())) /
          pps;

  const auto range = getVisibleProjectRange();
  const double offset = coordMapper->getTimelineDisplayOffset();
  std::size_t count = 0;
  for (const auto &ghost : midiGuideGhosts.all())
  {
    const double start =
        coordMapper->timelineToProject(ghost.startHostSeconds);
    const double end = coordMapper->timelineToProject(ghost.endHostSeconds);
    if (end < range.first || start > range.second)
      continue;
    if (ghost.pitch < pitchBottom || ghost.pitch > pitchTop)
      continue;
    ++count;
  }
  return count;
}

std::pair<float, float>
PianoRollComponent::getMidiGuideGhostPitchRangeInVisibleTime() const
{
  const std::pair<float, float> none{1.0f, 0.0f};
  if (coordMapper == nullptr || midiGuideLayers.empty())
    return none;

  const auto range = getVisibleProjectRange();
  if (!(range.second > range.first))
    return none;

  const double offset = coordMapper->getTimelineDisplayOffset();
  float minPitch = std::numeric_limits<float>::max();
  float maxPitch = std::numeric_limits<float>::lowest();
  // V3/D-403: every guide that is effectively visible and inside the draw cap.
  // A hidden source must not steer the vertical fit.
  for (const auto &layer : midiGuideLayers)
  {
    if (!layer.visible || !layer.drawn)
      continue;
    for (const auto &ghost : layer.ghosts)
    {
      const double start =
          midiGuideGhostProjectSeconds(ghost.startHostSeconds, offset);
      const double end =
          midiGuideGhostProjectSeconds(ghost.endHostSeconds, offset);
      if (end < range.first || start > range.second)
        continue;
      minPitch = std::min(minPitch, ghost.pitch);
      maxPitch = std::max(maxPitch, ghost.pitch);
    }
  }

  if (minPitch > maxPitch)
    return none;
  return {minPitch, maxPitch};
}

std::pair<float, float> PianoRollComponent::getMidiGuideGhostPitchRange() const
{
  const std::pair<float, float> none{1.0f, 0.0f};
  if (midiGuideGhosts.empty())
    return none;

  float minPitch = std::numeric_limits<float>::max();
  float maxPitch = std::numeric_limits<float>::lowest();
  for (const auto &ghost : midiGuideGhosts.all())
  {
    if (!std::isfinite(ghost.pitch))
      continue;
    minPitch = std::min(minPitch, ghost.pitch);
    maxPitch = std::max(maxPitch, ghost.pitch);
  }

  if (minPitch > maxPitch)
    return none;
  return {minPitch, maxPitch};
}

void PianoRollComponent::setTimelineGridDivision(TimelineGridDivision division)
{
  if (timelineGridDivision == division)
    return;

  timelineGridDivision = division;
  if (project != nullptr)
    project->setTimelineGridDivision(division);
  repaint();
}

void PianoRollComponent::setTimelineSnapCycle(bool enabled)
{
  if (timelineSnapCycle == enabled)
    return;

  timelineSnapCycle = enabled;
  if (project != nullptr)
    project->setTimelineSnapCycle(enabled);
}

void PianoRollComponent::setCycleEditEnabled(bool enabled)
{
  if (cycleEditEnabled == enabled)
    return;

  cycleEditEnabled = enabled;
  if (!enabled && loopDragHandler_)
    loopDragHandler_->cancel();
  setMouseCursor(juce::MouseCursor::NormalCursor);
  repaint();
}

void PianoRollComponent::setUndoManager(PitchUndoManager *manager)
{
  undoManager = manager;
  pitchEditor->setUndoManager(manager);
  noteSplitter->setUndoManager(manager);
}

PitchEditor::DragSnapKind
PianoRollComponent::resolveDragSnapKind(const juce::ModifierKeys &mods) const
{
  using Kind = PitchEditor::DragSnapKind;
  // Option/Alt desactiva el iman (pedido el 2026-11-23, como REAPER/Melodyne).
  // Shift sigue valiendo como alias historico.
  if (mods.isAltDown())
    return Kind::Off;
  if (mods.isShiftDown())
    return Kind::Off;
  if (mods.isCommandDown())
    return Kind::Absolute;
  if (!snapToSemitoneDrag)
    return Kind::Off;
  return absoluteDragSnap ? Kind::Absolute : Kind::Relative;
}

const Project &PianoRollComponent::inspectorOwner(size_t index) const
{
  if (!inspectorEditProjects.empty() &&
      index < inspectorEditProjects.size() &&
      inspectorEditProjects[index] != nullptr)
    return *inspectorEditProjects[index];
  return *project;
}

void PianoRollComponent::setShowAllSmartControls(bool showAll)
{
  showAllSmartControls = showAll;
  updatePitchToolHandlesFromSelection();
  repaint();
}

Note *PianoRollComponent::findContiguousNeighbour(const Note &note,
                                                  bool next) const
{
  if (project == nullptr)
    return nullptr;

  // Same rule as NoteSplitter::findMergeableNotesAt: never across the
  // boundary between two analysed chunks.
  const auto &chunkRanges = project->getAudioData().segmentChunkRanges;
  const auto chunkIndex = [&chunkRanges](const Note &candidate)
  {
    if (chunkRanges.empty())
      return 0;
    const int midpoint = candidate.getSrcStartFrame() +
                         std::max(0, candidate.getSrcDurationFrames()) / 2;
    for (size_t i = 0; i < chunkRanges.size(); ++i)
      if (midpoint >= chunkRanges[i].first && midpoint < chunkRanges[i].second)
        return static_cast<int>(i);
    return -1;
  };
  const int noteChunk = chunkIndex(note);
  if (noteChunk < 0)
    return nullptr;

  for (auto &other : project->getNotes())
  {
    if (&other == &note || other.isRest() || chunkIndex(other) != noteChunk)
      continue;
    const bool joins =
        next ? other.getStartFrame() == note.getEndFrame() &&
                   other.getSrcStartFrame() == note.getSrcEndFrame()
             : other.getEndFrame() == note.getStartFrame() &&
                   other.getSrcEndFrame() == note.getSrcStartFrame();
    if (joins)
      return &other;
  }
  return nullptr;
}

void PianoRollComponent::dropTransientNotePointers()
{
  // Last resort: a gesture still holding note pointers here cannot be
  // committed safely any more (the list may already be rebuilt).
  inspectorEditActive = false;
  inspectorEditNotes.clear();
  inspectorEditProjects.clear();
  if (selectHandler_)
    selectHandler_->cancel();  inspectorEditOldParams.clear();
  inspectorEditSourceMidi.clear();
  hoveredNote = nullptr;
  if (pitchToolHandles)
  {
    pitchToolHandles->clear();
    pitchToolHandles->setHoveredHandleIndex(-1);
  }
  hoveredPitchToolHandle = -1;
  updatePreviewButtonBounds();
  repaint();
}

bool PianoRollComponent::selectAdjacentSegment(bool next)
{
  if (project == nullptr)
    return false;

  std::vector<Note *> ordered;
  for (auto &note : project->getNotes())
    if (!note.isRest())
      ordered.push_back(&note);
  if (ordered.empty())
    return false;
  std::sort(ordered.begin(), ordered.end(), [](const Note *a, const Note *b)
            { return a->getStartFrame() < b->getStartFrame(); });

  // Anchor on the last selected segment when moving right, the first when
  // moving left, so repeated presses walk through the take.
  int anchor = -1;
  for (int i = 0; i < static_cast<int>(ordered.size()); ++i)
    if (ordered[static_cast<size_t>(i)]->isSelected())
    {
      if (next || anchor < 0)
        anchor = i;
      if (!next)
        break;
    }

  int target = anchor < 0 ? (next ? 0 : static_cast<int>(ordered.size()) - 1)
                          : anchor + (next ? 1 : -1);
  target = juce::jlimit(0, static_cast<int>(ordered.size()) - 1, target);

  selectOnlyNote(project, ordered[static_cast<size_t>(target)]);
  updatePitchToolHandlesFromSelection();
  if (onNoteSelected)
    onNoteSelected(ordered[static_cast<size_t>(target)]);
  repaint();
  return true;
}

void PianoRollComponent::selectFollowingSamePitch(Note &note)
{
  if (project == nullptr)
    return;
  const int pitch = static_cast<int>(std::round(note.getAdjustedMidiNote()));
  project->deselectAllNotes();
  for (auto &other : project->getNotes())
    if (!other.isRest() && other.getStartFrame() >= note.getStartFrame() &&
        static_cast<int>(std::round(other.getAdjustedMidiNote())) == pitch)
      DocumentNoteSelection::setNoteSelected(*project, other, true);
  updatePitchToolHandlesFromSelection();
  repaint();
}

void PianoRollComponent::setCursorTime(double time)
{
  if (std::abs(cursorTime - time) < 0.0001)
    return; // Skip if no change

  // Calculate dirty rectangle for cursor position
  // Include full height so the old and new cursor lines are fully repainted.
  auto getCursorRect = [this](double t) -> juce::Rectangle<int>
  {
    float x =
        static_cast<float>(t * pixelsPerSecond - scrollX) + pianoKeysWidth;
    constexpr int cursorHalfWidth = 2;
    int rectX = static_cast<int>(x) - cursorHalfWidth;
    int rectWidth = cursorHalfWidth * 2 + 1;
    return juce::Rectangle<int>(rectX, 0, rectWidth, getHeight());
  };

  const auto oldCursorRect = getCursorRect(cursorTime);
  cursorTime = time;
  const auto cursorDirtyArea =
      oldCursorRect.getUnion(getCursorRect(cursorTime))
          .getIntersection(getLocalBounds());

  // Erase the old playhead and draw the new one in a single paint operation.
  // Separate invalidations can be presented independently when the positions
  // no longer overlap at high horizontal zoom, producing a visible blink.
  if (!cursorDirtyArea.isEmpty())
    repaint(cursorDirtyArea);

  if (onCursorMoved)
    onCursorMoved();
}

void PianoRollComponent::setPlaybackActive(bool active)
{
  if (playbackActive == active)
    return;

  playbackActive = active;
  repaint();
}

void PianoRollComponent::setPixelsPerSecond(float pps, bool centerOnCursor)
{
  float oldPps = pixelsPerSecond;
  const int visibleWidth = getVisibleContentWidth();
  const double totalTime = getTimelineLength();
  const float minPpsX =
      (visibleWidth > 0 && totalTime > 0.0)
          ? std::max(MIN_PIXELS_PER_SECOND,
                     static_cast<float>(visibleWidth / totalTime))
          : MIN_PIXELS_PER_SECOND;
  float newPps =
      juce::jlimit(minPpsX, MAX_PIXELS_PER_SECOND, pps);

  if (std::abs(oldPps - newPps) < 0.01f)
    return; // No significant change

  if (centerOnCursor)
  {
    // Calculate cursor position relative to view
    float cursorX = static_cast<float>(cursorTime * oldPps);
    float cursorRelativeX = cursorX - static_cast<float>(scrollX);

    // Calculate new scroll position to keep cursor at same relative position
    float newCursorX = static_cast<float>(cursorTime * newPps);
    pixelsPerSecond = newPps;
    coordMapper->setPixelsPerSecond(newPps);
    scrollX = clampScrollX(static_cast<double>(newCursorX - cursorRelativeX));
    coordMapper->setScrollX(scrollX);
  }

  pixelsPerSecond = newPps;
  coordMapper->setPixelsPerSecond(newPps);
  updateScrollBars();
  updatePreviewButtonBounds();
  repaint();

  // Don't call onZoomChanged here to avoid infinite recursion
  // The caller is responsible for synchronizing other components
}

void PianoRollComponent::setPixelsPerSemitone(float pps, float anchorContentY)
{
  const float oldPps = pixelsPerSemitone;
  const int visibleHeight = getVisibleContentHeight();
  const float minPpsForFill =
      visibleHeight > 0
          ? static_cast<float>(visibleHeight) / (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1)
          : MIN_PIXELS_PER_SEMITONE;
  const float minPps = std::max(MIN_PIXELS_PER_SEMITONE, minPpsForFill);

  const float newPps = juce::jlimit(minPps, MAX_PIXELS_PER_SEMITONE, pps);
  if (std::abs(oldPps - newPps) < 0.01f)
    return;

  float effectiveAnchorY = anchorContentY;
  if (effectiveAnchorY < 0.0f)
    effectiveAnchorY = static_cast<float>(visibleHeight) * 0.5f;
  effectiveAnchorY = juce::jlimit(0.0f, static_cast<float>(visibleHeight),
                                  effectiveAnchorY);

  const float midiAtAnchor =
      MAX_MIDI_NOTE -
      (effectiveAnchorY + static_cast<float>(scrollY)) / oldPps;

  pixelsPerSemitone = newPps;
  coordMapper->setPixelsPerSemitone(pixelsPerSemitone);

  const double totalHeight =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  const double maxScrollY =
      std::max(0.0, totalHeight - static_cast<double>(visibleHeight));
  const double anchoredScrollY =
      (MAX_MIDI_NOTE - midiAtAnchor) * pixelsPerSemitone - effectiveAnchorY;
  scrollY = juce::jlimit(0.0, maxScrollY, anchoredScrollY);
  coordMapper->setScrollY(scrollY);

  updateScrollBars();
  updatePreviewButtonBounds();
  repaint();
}

void PianoRollComponent::setScrollX(double x)
{
  const double clampedX = clampScrollX(x);

  if (std::abs(scrollX - clampedX) < 0.01)
    return; // No significant change

  scrollX = clampedX;
  coordMapper->setScrollX(clampedX);
  horizontalScrollBar.setCurrentRangeStart(clampedX);

  // Don't call onScrollChanged here to avoid infinite recursion
  // The caller is responsible for synchronizing other components

  repaint();
  updatePreviewButtonBounds();
}

void PianoRollComponent::setScrollY(double y)
{
  const double totalHeight =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  const double maxScrollY = std::max(
      0.0, totalHeight - static_cast<double>(getVisibleContentHeight()));
  const double clampedY = juce::jlimit(0.0, maxScrollY, y);

  if (std::abs(scrollY - clampedY) < 0.01)
    return;

  scrollY = clampedY;
  coordMapper->setScrollY(clampedY);
  verticalScrollBar.setCurrentRangeStart(clampedY);
  updatePreviewButtonBounds();
  repaint();
}

void PianoRollComponent::centerOnPitchRange(float minMidi, float maxMidi)
{
  // Calculate center MIDI note
  float centerMidi = (minMidi + maxMidi) / 2.0f;

  // Calculate Y position for center
  float centerY = midiToY(centerMidi);

  // Get visible height
  int visibleHeight = getHeight() - 8; // scrollbar height

  // Calculate scroll position to center the pitch range
  double newScrollY = centerY - visibleHeight / 2.0;

  // Clamp to valid range
  double totalHeight = (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  newScrollY =
      juce::jlimit(0.0, std::max(0.0, totalHeight - visibleHeight), newScrollY);

  scrollY = newScrollY;
  coordMapper->setScrollY(newScrollY);
  verticalScrollBar.setCurrentRangeStart(newScrollY);
  updatePreviewButtonBounds();
  repaint();
}

bool PianoRollComponent::centerOnCurrentPitchRange()
{
  if (project == nullptr)
    return false;

  float minMidi = std::numeric_limits<float>::max();
  float maxMidi = std::numeric_limits<float>::lowest();
  bool hasNotePitch = false;

  for (const auto &note : project->getNotes())
  {
    if (note.isRest())
      continue;

    const float midi = note.getAdjustedMidiNote();
    minMidi = std::min(minMidi, midi);
    maxMidi = std::max(maxMidi, midi);
    hasNotePitch = true;

    for (const float delta : note.getActiveDeltaPitch())
    {
      minMidi = std::min(minMidi, midi + delta);
      maxMidi = std::max(maxMidi, midi + delta);
    }
  }

  if (!hasNotePitch)
    return false;

  minMidi -= 1.0f;
  maxMidi += 1.0f;
  if (maxMidi - minMidi < 2.0f)
  {
    const float centerMidi = (minMidi + maxMidi) * 0.5f;
    minMidi = centerMidi - 1.0f;
    maxMidi = centerMidi + 1.0f;
  }

  centerOnPitchRange(minMidi, maxMidi);
  return true;
}

void PianoRollComponent::fitPitchRangeToView(float minMidi, float maxMidi)
{
  if (!std::isfinite(minMidi) || !std::isfinite(maxMidi))
    return;

  if (minMidi > maxMidi)
    std::swap(minMidi, maxMidi);

  minMidi = juce::jlimit(static_cast<float>(MIN_MIDI_NOTE),
                         static_cast<float>(MAX_MIDI_NOTE), minMidi);
  maxMidi = juce::jlimit(static_cast<float>(MIN_MIDI_NOTE),
                         static_cast<float>(MAX_MIDI_NOTE), maxMidi);

  const int visibleHeight = getVisibleContentHeight();
  if (visibleHeight <= 0)
    return;

  const float rangeSemitones = std::max(1.0f, maxMidi - minMidi + 1.0f);
  const float minPpsForFill =
      static_cast<float>(visibleHeight) / (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1);
  const float minPps = std::max(MIN_PIXELS_PER_SEMITONE, minPpsForFill);
  pixelsPerSemitone = juce::jlimit(
      minPps, MAX_PIXELS_PER_SEMITONE,
      static_cast<float>(visibleHeight) / rangeSemitones);
  coordMapper->setPixelsPerSemitone(pixelsPerSemitone);

  const double totalHeight =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  const double maxScrollY =
      std::max(0.0, totalHeight - static_cast<double>(visibleHeight));
  const double lowestNoteBottomY =
      (static_cast<double>(MAX_MIDI_NOTE) - static_cast<double>(minMidi) +
       1.0) *
      static_cast<double>(pixelsPerSemitone);

  scrollY = juce::jlimit(
      0.0, maxScrollY,
      lowestNoteBottomY - static_cast<double>(visibleHeight));
  coordMapper->setScrollY(scrollY);

  updateScrollBars();
  updatePreviewButtonBounds();
  repaint();
}

void PianoRollComponent::setEditMode(EditMode mode)
{
  const EditMode previousMode = editMode;
  if (previousMode == EditMode::PitchDrawing && mode != EditMode::PitchDrawing &&
      pitchDrawingHandler_)
  {
    pitchDrawingHandler_->cancel();
  }
  if (previousMode == EditMode::Timing && mode != EditMode::Timing &&
      timingHandler_)
    timingHandler_->cancel();
  editMode = mode;

  if (mode == EditMode::PitchDrawing)
    setHoveredNote(nullptr);

  // Clear split guide when leaving split mode
  if (mode != EditMode::Split && splitHandler_)
  {
    splitHandler_->clearGuide();
  }

  updateMouseCursorForEditMode();

  // Update currentHandler_ based on the new mode
  switch (mode)
  {
  case EditMode::Select:
    currentHandler_ = selectHandler_.get();
    break;
  case EditMode::Split:
    currentHandler_ = splitHandler_.get();
    break;
  case EditMode::PitchDrawing:
    currentHandler_ = pitchDrawingHandler_.get();
    break;
  case EditMode::Timing:
    currentHandler_ = timingHandler_.get();
    break;
  }

  if (mode != EditMode::Select)
  {
    hoveredPitchToolHandle = -1;
    if (pitchToolHandles)
      pitchToolHandles->setHoveredHandleIndex(-1);
  }
  updatePitchToolHandlesFromSelection();
  updatePitchDrawingConfirmationPopup();

  repaint();
}

bool PianoRollComponent::documentBatchApplies() const
{
  // N8 (D-348): the objective is the document selection, read from its entries
  // (each points at a real Note of its own item), never from the project a
  // hover left active. One entry in another item is enough for the batch path:
  // everything inside the active item keeps its own single-item path (and undo).
  if (!hasDocumentSelection())
    return false;
  for (const auto &entry : documentNoteSelection->entries())
    if (entry.project != nullptr && entry.project != project)
      return true;
  return false;
}

std::vector<documentNoteBatch::Target>
PianoRollComponent::documentBatchTargets() const
{
  if (!documentSelectionAvailable())
    return {};
  if (!documentNoteSelection->isEmpty())
    return documentNoteBatch::targetsOf(*documentNoteSelection, *documentNoteIndex);
  // N8 (D-348): no selection in track mode means "all segments", and the
  // objective is every visible note of the document. A temporary set is only a
  // list of pointers: no note and no edit is copied.
  DocumentNoteSelection allVisible;
  allVisible.selectAll(*documentNoteIndex);
  return documentNoteBatch::targetsOf(allVisible, *documentNoteIndex);
}

void PianoRollComponent::notifyBatchProjects(
    const std::vector<Project *> &projects)
{
  bool activeTouched = false;
  for (auto *owner : projects)
  {
    if (owner == nullptr)
      continue;
    if (owner == project)
      activeTouched = true;
  }
  if (activeTouched)
  {
    invalidateBasePitchCache();
    if (onPitchEdited)
      onPitchEdited();
  }
  // N5 (D-345): the render is not asked for per window nor per note: the items
  // that changed go into the gesture's queue, deduplicated by Project, and the
  // flush sends one request for each (D-247: whoever dirties the audio requests
  // its render). Three cuts of one take are one request, not three.
  queueBatchRenders(projects);
  // A delete cleared the flags of its notes: the set must drop them.
  documentNoteSelection->refresh(documentNoteIndex.get());
  applyDocumentSelection();
  flushBatchRenders();
}

std::vector<TrackPitchMacroTarget> PianoRollComponent::batchRenderTargets() const
{
  if (!getTrackEditTargets)
    return {};
  return getTrackEditTargets();
}

bool PianoRollComponent::batchRenderPathAvailable(
    const std::vector<Project *> &projects) const
{
  if (projects.empty())
    return true;
  // No backend target provider at all: this editor publishes no track audio (it
  // is not the plug-in in track mode), so an item of the document cannot be left
  // mute and there is nothing to request.
  if (!getTrackEditTargets)
    return true;
  const auto targets = batchRenderTargets();
  for (auto *owner : projects)
  {
    if (owner == nullptr)
      continue;
    // The active item renders through the editor itself (markRenderDirty and the
    // canvas request), which is the path a single-item edit already uses.
    if (owner == project && onPitchEditFinished)
      continue;
    const auto target = std::find_if(
        targets.begin(), targets.end(),
        [owner](const TrackPitchMacroTarget &candidate)
        { return candidate.project == owner; });
    const bool usable = target != targets.end() &&
                        !(target->isValid && !target->isValid()) &&
                        bool(target->onChanged);
    if (!usable)
      return false;
  }
  return true;
}

void PianoRollComponent::queueBatchRenders(
    const std::vector<Project *> &projects)
{
  for (auto *owner : projects)
    if (owner != nullptr)
      pendingBatchRenders.add(owner, owner == project);
}

bool PianoRollComponent::requestBatchRender(
    const documentRenderBatch::Request &request,
    const std::vector<TrackPitchMacroTarget> &targets)
{
  auto *owner = request.project;
  if (owner == nullptr)
    return false;
  // The active item: the editor's own path (D-249), the same one a single-item
  // edit uses. It marks the dirty range and schedules the render: one request.
  if (request.active && onPitchEditFinished)
  {
    onPitchEditFinished();
    return true;
  }
  // No provider: nothing publishes this item's audio, so there is no request to
  // make and no mute to prevent (the editor is not the ARA track).
  if (!getTrackEditTargets)
    return true;
  for (const auto &target : targets)
    if (target.project == owner)
    {
      if (target.isValid && !target.isValid())
        return false;
      if (!target.onChanged)
        return false;
      // The backend target persists the item's archive and asks the backend for
      // the render of this modification (the same path the track drag uses).
      target.onChanged(true);
      return true;
    }
  return false;
}

void PianoRollComponent::flushBatchRenders()
{
  if (pendingBatchRenders.empty())
    return;
  const auto requests = pendingBatchRenders.take();
  // Once per flush, not once per item: building the targets walks the host's
  // regions and can trigger an analysis request.
  const auto targets = batchRenderTargets();
  const auto outcome = documentRenderBatch::flush(
      requests,
      [this, &targets](const documentRenderBatch::Request &request)
      { return requestBatchRender(request, targets); });
  if (!outcome.complete() && onBatchNotice)
    // A dirty item without a request is heard mute (D-247). It should not
    // happen — the paths that write check this before writing — but saying it
    // is better than leaving the user with an item that never updates.
    onBatchNotice(TR("notice.batch_render_pending"));
}

MidiGuideTrackApplyResult PianoRollComponent::applyMidiGuidePlanToTrack(
    const GuideApplicationPlan &plan, const juce::String &undoName)
{
  // The items the plan reaches, in its order, deduplicated.
  std::vector<Project *> items;
  for (const auto &modification : plan.modifications)
  {
    auto *owner = const_cast<Project *>(modification.project);
    if (owner != nullptr &&
        std::find(items.begin(), items.end(), owner) == items.end())
      items.push_back(owner);
  }

  // N5 (D-345): nothing is written until every item has a path to its render.
  // A guide applied without it would be heard stale or mute (D-247).
  if (!items.empty() && !batchRenderPathAvailable(items))
  {
    if (onBatchNotice)
      onBatchNotice(TR("notice.batch_render_pending"));
    auto blocked = summarizeGuideApplicationPlan(plan, undoName);
    blocked.renderPathMissing = true;
    return blocked;
  }

  auto result = applyMidiGuideTrackPlan(plan, undoName);
  if (result.changes.empty())
    return result;

  // N4 (D-344): one gesture, one document-level undo step. The record of the
  // touched notes was captured before the write by the model layer; undo and
  // redo put every item back and ask for their render through the same notify.
  if (undoManager)
  {
    auto safe = juce::Component::SafePointer<PianoRollComponent>(this);
    auto notify = [safe](const std::vector<Project *> &projects)
    {
      if (!safe)
        return;
      safe->notifyBatchProjects(projects);
      safe->repaint();
    };
    undoManager->addAction(
        std::make_unique<documentNoteBatch::DocumentBatchAction>(
            std::move(result.changes), std::move(notify), undoName));
  }

  notifyBatchProjects(result.projects);
  repaint();
  return result;
}

bool PianoRollComponent::applyDocumentBatch(
    const juce::String &undoName,
    const std::function<documentNoteBatch::Result(
        const std::vector<documentNoteBatch::Target> &)> &operation)
{
  const auto targets = documentBatchTargets();
  // N5 (D-345): nothing is written until every item of the batch has a path to
  // its render. An edit applied without it would be heard mute or stale (D-247),
  // and undoing it afterwards is not what the user asked for.
  if (!batchRenderPathAvailable(documentNoteBatch::projectsOf(targets)))
  {
    if (onBatchNotice)
      onBatchNotice(TR("notice.batch_render_pending"));
    return false;
  }
  // N4: the record has to exist before the operation writes. It covers every
  // note of every item the selection reaches, because a quantize also moves the
  // shared boundaries of unselected neighbours.
  const auto before =
      documentNoteBatch::captureStates(documentNoteBatch::projectsOf(targets));

  const auto result = operation(targets);
  if (result.rejected())
  {
    if (onBatchNotice)
      onBatchNotice(TR("notice.batch_rejected"));
    return false;
  }
  if (!result.applied())
    return false;

  auto changes = documentNoteBatch::changedSince(before);
  if (!changes.empty() && undoManager)
  {
    auto safe = juce::Component::SafePointer<PianoRollComponent>(this);
    auto notify = [safe](const std::vector<Project *> &projects)
    {
      if (!safe)
        return;
      safe->notifyBatchProjects(projects);
      safe->repaint();
    };
    undoManager->addAction(
        std::make_unique<documentNoteBatch::DocumentBatchAction>(
            std::move(changes), std::move(notify), undoName));
  }

  // The items are counted before the operation: a delete clears the flags of
  // its notes and the set drops them, so afterwards there would be nothing left
  // to count and the user would get no message for the one edit that most needs
  // one.
  const int items = documentBatchItemCount(targets);
  notifyBatchProjects(result.projects);
  repaint();
  // The UI says what happened: one step, this many notes of these many items.
  // The item count is the windows the notes are shown in, not the items' count
  // of Project objects: three contiguous cuts of one take are three items of
  // the track and one project, and the user sees three items.
  announceBatchApplied(result.notes, items);
  return true;
}

int PianoRollComponent::documentBatchItemCount(
    const std::vector<documentNoteBatch::Target> &targets) const
{
  std::vector<juce::String> keys;
  for (const auto &target : targets)
    if (target.note != nullptr &&
        std::find(keys.begin(), keys.end(), target.regionKey) == keys.end())
      keys.push_back(target.regionKey);
  return static_cast<int>(keys.size());
}

void PianoRollComponent::announceBatchApplied(int notes, int items)
{
  if (!onBatchNotice || notes <= 0 || items <= 0)
    return;
  onBatchNotice(TR("notice.batch_applied")
                    .replace("{n}", juce::String(notes))
                    .replace("{items}", juce::String(items)));
}

void PianoRollComponent::updatePitchToolHandlesFromSelection()
{
  // The per-note smart-control cluster was retired (2026-11-22): its
  // parameters now live in the left inspector, so hovering a note no longer
  // draws a second floating tool menu around it. The class stays for the
  // layout tests and for the future floating tools section.
  if (!pitchToolHandles)
    return;
  pitchToolHandles->clear();
  hoveredPitchToolHandle = -1;
  pitchToolHandles->setHoveredHandleIndex(-1);
}

Note *PianoRollComponent::findNoteAt(float x, float y)
{
  if (!project)
    return nullptr;

  for (auto &note : project->getNotes())
  {
    // Skip rest notes
    if (note.isRest())
      continue;

    float noteX = framesToSeconds(note.getStartFrame()) * pixelsPerSecond;
    float noteW = framesToSeconds(note.getDurationFrames()) * pixelsPerSecond;
    float noteY = midiToY(note.getAdjustedMidiNote());
    float noteH = pixelsPerSemitone;

    if (x >= noteX && x < noteX + noteW && y >= noteY && y < noteY + noteH)
    {
      return &note;
    }
  }

  return nullptr;
}

Note *PianoRollComponent::findFormantHandleNoteAt(float x, float y)
{
  if (!project)
    return nullptr;

  // 0.3.7 (V3): the formant target is the visible strip, not the note body.
  // The strip can be completely outside the body, so this hit test must not
  // fall back to findNoteAt(). If two strips overlap, the closest centre wins.
  Note *best = nullptr;
  float bestDistance = 0.0f;
  for (auto &note : project->getNotes())
  {
    if (note.isRest() || note.isDeleted())
      continue;

    const auto box = getFormantHandleBounds(note);
    if (!box.contains(x, y))
      continue;

    const float distance = std::abs(x - box.getCentreX()) +
                           std::abs(y - box.getCentreY());
    if (best == nullptr || distance < bestDistance)
    {
      best = &note;
      bestDistance = distance;
    }
  }
  return best;
}

bool PianoRollComponent::isTimingStretchHoverForTest() const
{
  return timingHandler_ != nullptr && timingHandler_->isHoveringStretchForTest();
}

std::optional<std::pair<int, int>>
PianoRollComponent::getSeparationSpacePreviewForTest() const
{
  if (splitHandler_ == nullptr || !splitHandler_->isSpaceDragging())
    return std::nullopt;
  return std::make_pair(splitHandler_->getSpaceStartFrame(),
                        splitHandler_->getSpaceEndFrame());
}

Note *PianoRollComponent::findPreviewButtonNoteAt(float x, float y) const
{
  juce::ignoreUnused(x, y);
  return nullptr;
}

void PianoRollComponent::refreshLocalisedText()
{
  previewButton.setTooltip(TR("tooltip.context_audition"));
  resetButton.setTooltip(TR("tooltip.restore_original"));
}

void PianoRollComponent::showNoteMenuAt(Note &note, juce::Point<int> screenPoint)
{
  showCanvasMenuAt(screenPoint, &note);
}

void PianoRollComponent::showResetMenu(Note &note, juce::Point<int> screenPoint)
{
  juce::PopupMenu menu;
  menu.setLookAndFeel(&pitchPopupMenu::getLookAndFeel());
  const auto targets = getResetTargetNotes(note);
  const auto anyTarget = [&targets](bool (*predicate)(const Note&))
  {
    return std::any_of(targets.begin(), targets.end(),
                       [predicate](const Note* n) { return n && predicate(*n); });
  };
  const bool pitchChanged = anyTarget(hasPitchEdits);
  const bool formantChanged = anyTarget(hasFormantEdits);
  const bool amplitudeChanged = anyTarget(hasAmplitudeEdits);
  const bool timingChanged = anyTarget(hasTimingEdits);
  const bool anyChanged =
      pitchChanged || formantChanged || amplitudeChanged || timingChanged;

  const auto addItem = [&menu](int id, const juce::String& label, bool enabled)
  {
    juce::PopupMenu::Item item(label);
    item.itemID = id;
    item.isEnabled = enabled;
    item.customComponent = std::make_unique<pitchPopupMenu::MenuItemComponent>(
        label, false, std::function<void()>{}, false).release();
    menu.addItem(std::move(item));
  };
  addItem(1, TR("restore.pitch"), pitchChanged);
  addItem(3, TR("restore.formant"), formantChanged);
  addItem(4, TR("restore.amplitude"), amplitudeChanged);
  addItem(2, TR("restore.timing"), timingChanged);
  menu.addSeparator();
  addItem(5, TR("restore.all"), anyChanged);

  juce::Component::SafePointer<PianoRollComponent> safeThis(this);
  Note* notePtr = &note;
  auto options = juce::PopupMenu::Options().withTargetComponent(&resetButton);
  if (!screenPoint.isOrigin())
    options = juce::PopupMenu::Options().withTargetScreenArea(
        juce::Rectangle<int>(screenPoint.x, screenPoint.y, 1, 1));
  menu.showMenuAsync(options,
                     [safeThis, notePtr](int result)
  {
    if (safeThis == nullptr || !safeThis->project || result == 0)
      return;
    auto& notes = safeThis->project->getNotes();
    if (std::none_of(notes.begin(), notes.end(),
                     [notePtr](const Note& candidate)
                     { return &candidate == notePtr; }))
      return;
    if (result == 1)
      safeThis->resetNoteEdits(*notePtr);
    else if (result == 2)
      safeThis->resetNoteTiming(*notePtr);
    else if (result == 3)
      safeThis->resetNoteEdits(*notePtr, NoteRestoreMode::Formant);
    else if (result == 4)
      safeThis->resetNoteEdits(*notePtr, NoteRestoreMode::Amplitude);
    else if (result == 5)
      safeThis->resetNoteEdits(*notePtr, NoteRestoreMode::All);
  });
}

void PianoRollComponent::triggerPreviewForNote(Note &note)
{
  if (!project)
    return;

  auto &notes = project->getNotes();
  auto it = std::find_if(notes.begin(), notes.end(),
                         [&note](const Note &candidate)
                         { return &candidate == &note; });
  if (it == notes.end())
    return;

  const auto sourceRegion = timingRegions::getSourceRegion(*project, note);

  auto isInSameRegion = [&](const Note &candidate)
  {
    return timingRegions::belongsTo(candidate, sourceRegion);
  };

  Note *startNote = &note;
  Note *endNote = &note;

  for (auto prev = it; prev != notes.begin();)
  {
    --prev;
    if (!prev->isRest() && isInSameRegion(*prev))
    {
      startNote = &(*prev);
      break;
    }
  }

  for (auto next = std::next(it); next != notes.end(); ++next)
  {
    if (!next->isRest() && isInSameRegion(*next))
    {
      endNote = &(*next);
      break;
    }
  }

  const int startFrame = std::max(0, startNote->getStartFrame());
  const int endFrame = std::max(startFrame, endNote->getEndFrame());
  setPreviewPlaybackState(endFrame > startFrame, startFrame, endFrame);

  if (endFrame > startFrame && onPreviewRegionRequested)
    onPreviewRegionRequested(startFrame, endFrame);
}

void PianoRollComponent::setPreviewPlaybackState(bool active, int startFrame,
                                                 int endFrame)
{
  previewPlaybackActive = active && endFrame > startFrame;
  previewPlaybackStartFrame = previewPlaybackActive ? startFrame : 0;
  previewPlaybackEndFrame = previewPlaybackActive ? endFrame : 0;
  previewPlaybackCurrentTime =
      previewPlaybackActive ? framesToSeconds(startFrame) : 0.0;
  repaint();
}

void PianoRollComponent::setPreviewPlaybackPosition(double timeSeconds)
{
  if (!previewPlaybackActive)
    return;

  if (std::abs(previewPlaybackCurrentTime - timeSeconds) < 0.0001)
    return;

  previewPlaybackCurrentTime = timeSeconds;
  repaint();
}

void PianoRollComponent::setHoveredNote(Note *note)
{
  if (hoveredNote == note)
    return;

  hoveredNote = note;
  updatePitchToolHandlesFromSelection();
  updatePreviewButtonBounds();
  repaint();
}

void PianoRollComponent::updateScrollBars()
{
  if (project)
  {
    float totalHeight = (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;

    int visibleWidth = getVisibleContentWidth();
    int visibleHeight = getVisibleContentHeight();
    scrollX = clampScrollX(scrollX);
    coordMapper->setScrollX(scrollX);

    horizontalScrollBar.setRangeLimits(
        getTimelineStart() * pixelsPerSecond,
        std::max(getTimelineStart() * pixelsPerSecond +
                     static_cast<double>(visibleWidth),
                 getTimelineDuration() * pixelsPerSecond));
    horizontalScrollBar.setCurrentRange(scrollX, visibleWidth);

    verticalScrollBar.setRangeLimits(0, totalHeight);
    verticalScrollBar.setCurrentRange(scrollY, visibleHeight);
  }
}

void PianoRollComponent::setTrackViewMode(bool shouldShowTrack)
{
  if (trackViewMode == shouldShowTrack)
    return;

  trackViewMode = shouldShowTrack;
  if (coordMapper)
    coordMapper->setViewStartSeconds(getTimelineStart());
  waveformBackgroundRenderer->setProjectDrawRange(getTrackModeActiveSpan());
  invalidateWaveformCache();
  setHoveredNote(nullptr);
  updateScrollBars();
  updatePreviewButtonBounds();
  repaint();
}

void PianoRollComponent::reapplyBasePitchForNote(Note *note)
{
  if (!note || !project)
    return;

  auto &audioData = project->getAudioData();
  int startFrame = note->getStartFrame();
  int endFrame = note->getEndFrame();
  int f0Size = static_cast<int>(audioData.f0.size());

  // Reapply base + delta from dense curves
  for (int i = startFrame; i < endFrame && i < f0Size; ++i)
  {
    float base = (i < static_cast<int>(audioData.basePitch.size()))
                     ? audioData.basePitch[static_cast<size_t>(i)]
                     : 0.0f;
    float delta = (i < static_cast<int>(audioData.deltaPitch.size()))
                      ? audioData.deltaPitch[static_cast<size_t>(i)]
                      : 0.0f;
    audioData.f0[i] = midiToFreq(base + delta);
  }

  // Always set F0 dirty range for synthesis (needed for undo/redo to trigger
  // resynthesis)
  project->markNoteEditDirtyRange(startFrame, endFrame);

  // Trigger repaint
  repaint();
}

void PianoRollComponent::cancelPitchDrawingPreview()
{
  if (pitchDrawingHandler_ && pitchDrawingHandler_->isActive())
    pitchDrawingHandler_->cancel();
}

void PianoRollComponent::updatePitchDrawingConfirmationPopup()
{
  if (!pitchDrawingConfirmationPanel)
    return;

  const bool shouldShow = editMode == EditMode::PitchDrawing && pitchDrawingHandler_ &&
                          pitchDrawingHandler_->hasAnchors();
  pitchDrawingConfirmationPanel->setVisible(shouldShow);
  if (!shouldShow)
    return;

  constexpr int popupWidth = 213;
  constexpr int popupHeight = 30;
  const int canvasWidth = getVisibleContentWidth();
  const int popupX = pianoKeysWidth + std::max(0, (canvasWidth - popupWidth) / 2);
  pitchDrawingConfirmationPanel->setBounds(popupX, headerHeight + 10,
                                     std::min(popupWidth, canvasWidth),
                                     popupHeight);
  pitchDrawingConfirmationPanel->toFront(false);
}
