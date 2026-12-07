// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.4.0 (V6): free-hand pencil and right-button eraser.
//
// The gesture writes the same note layer the model saves (pencilPitch and
// pencilMask) and recomposes with PitchCurveProcessor, so what the canvas shows
// during the drag is exactly the committed target. One gesture produces one
// PencilAction and exactly one render request.

#include "../PianoRollComponent.h"
#include "../../Domain/PitchCurveProcessor.h"
#include "../../Utils/Core/Constants.h"
#include "../../Utils/Core/CurveResampler.h"
#include "../../Undo/PencilAction.h"
#include "VisualWaveformEnvelope.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace
{
constexpr float kEraserRadiusPx = 6.0f;
constexpr float kRightDragThresholdPx = 3.0f;

bool isPencilPaintableNote(const Note *note)
{
    return note != nullptr && !note->isRest() && !note->isDeleted() &&
           !note->isGap() && !note->isMuted();
}

// 0.4.16 (D-463): the pencil is an explicit edit, so its coverage cannot use
// the detector's voiced mask alone. The line has to reach the first and last
// frame of every note the gesture crosses, and those frames are often marked
// unvoiced at onsets and offsets even when the audio is still a vowel. The
// same linear destination->source map the renderer uses (D-458) decides where
// to look. A silent frame or a sibilant (consonant) frame stays open: the
// pencil never invents pitch there. When there is no waveform the old voice
// rule is kept, which is also what old/synthetic projects rely on.
constexpr float kPencilAudibleRms = 0.008f;

int pencilSourceFrame(const Note &note, int destinationFrame)
{
    const int dstStart = note.getStartFrame();
    const int dstLength = std::max(1, note.getEndFrame() - dstStart);
    const int srcStart = note.getSrcStartFrame();
    const int srcLength = std::max(1, note.getSrcEndFrame() - srcStart);
    const double offset = static_cast<double>(destinationFrame - dstStart);
    const int mapped = srcStart + static_cast<int>(std::lround(
                                    offset * static_cast<double>(srcLength) /
                                    static_cast<double>(dstLength)));
    return juce::jlimit(srcStart, srcStart + srcLength - 1, mapped);
}

bool pencilFrameCoverable(const Project &project, const Note &note,
                          int destinationFrame)
{
    const auto &audio = project.getAudioData();
    const int sourceFrame = pencilSourceFrame(note, destinationFrame);
    const bool voiced =
        audio.voicedMask.empty() ||
        (sourceFrame >= 0 &&
         sourceFrame < static_cast<int>(audio.voicedMask.size()) &&
         audio.voicedMask[static_cast<size_t>(sourceFrame)]);
    if (voiced)
        return true;
    if (audio.waveform.getNumChannels() <= 0 ||
        audio.waveform.getNumSamples() <= 0)
        return false;

    const auto acoustics = VisualWaveformEnvelope::measureFrame(
        audio.waveform.getReadPointer(0), audio.waveform.getNumSamples(),
        HOP_SIZE, sourceFrame);
    if (!acoustics.valid || acoustics.rms <= kPencilAudibleRms)
        return false;
    return !VisualWaveformEnvelope::isSibilantFrame(false, acoustics);
}
} // namespace

int PianoRollComponent::secondsToPencilFrame(float worldX) const
{
    if (project == nullptr)
        return -1;
    const double time = xToTime(worldX);
    const int frame = static_cast<int>(std::lround(
        static_cast<double>(time) * static_cast<double>(SAMPLE_RATE) /
        static_cast<double>(HOP_SIZE)));
    const int total = project->getAudioData().getNumFrames();
    return total > 0 ? juce::jlimit(0, total - 1, frame) : -1;
}

float PianoRollComponent::pencilMidiAt(float worldY) const
{
    float midi = yToMidi(worldY - pixelsPerSemitone * 0.5f);
    if (project != nullptr)
        midi -= project->getGlobalPitchOffset();
    return juce::jlimit(static_cast<float>(MIN_MIDI_NOTE),
                        static_cast<float>(MAX_MIDI_NOTE), midi);
}

void PianoRollComponent::capturePencilBefore(Note &note)
{
    const auto exists = std::find_if(
        pencilBefore.begin(), pencilBefore.end(),
        [&note](const PencilNoteSnapshot &snapshot)
        { return snapshot.note == &note; });
    if (exists != pencilBefore.end())
        return;
    pencilBefore.push_back({&note, note.getPencilPitch(), note.getPencilMask()});
}

void PianoRollComponent::ensurePencilSize(Note &note)
{
    const int frames = std::max(0, note.getDurationFrames());
    if (frames <= 0)
        return;
    auto &pitch = note.getPencilPitchMutable();
    auto &mask = note.getPencilMaskMutable();
    if (static_cast<int>(pitch.size()) == frames &&
        static_cast<int>(mask.size()) == frames)
        return;

    std::vector<float> newPitch(static_cast<size_t>(frames), 0.0f);
    std::vector<std::uint8_t> newMask(static_cast<size_t>(frames), 0);
    if (!pitch.empty())
    {
        const auto resampled = CurveResampler::resampleLinear(pitch, frames);
        std::copy(resampled.begin(),
                  resampled.begin() + std::min<int>(frames, resampled.size()),
                  newPitch.begin());
    }
    if (!mask.empty())
    {
        const int sourceFrames = static_cast<int>(mask.size());
        for (int i = 0; i < frames; ++i)
        {
            const double position =
                frames > 1 ? static_cast<double>(i) *
                                 static_cast<double>(sourceFrames - 1) /
                                 static_cast<double>(frames - 1)
                           : 0.0;
            const int index = juce::jlimit(
                0, sourceFrames - 1, static_cast<int>(std::lround(position)));
            newMask[static_cast<size_t>(i)] = mask[static_cast<size_t>(index)];
        }
    }
    note.setPencil(std::move(newPitch), std::move(newMask));
}

void PianoRollComponent::applyPencilFrames(
    const std::vector<int> &frames, const std::vector<float> &midiValues)
{
    if (project == nullptr)
        return;
    std::vector<Note *> affected;
    for (size_t i = 0; i < frames.size(); ++i)
    {
        const int frame = frames[i];

        // 0.4.3 (V2): cover every paintable note that contains the frame. In an
        // overlap getNoteAtFrame returned the first note and left the second
        // note's first frame without coverage, which cut the start of its
        // stroke and its join ramp. Each edge is covered on its own note.
        for (auto &candidate : project->getNotes())
        {
            if (!candidate.containsFrame(frame))
                continue;
            if (!isPencilPaintableNote(&candidate))
                continue;
            // 0.4.16 (D-463): the coverage rule is the gesture's, not the raw
            // voice mask. It reaches the note edges through detector dropouts
            // on vowels and still stops on silence or a consonant.
            if (!pencilFrameCoverable(*project, candidate, frame))
                continue;
            capturePencilBefore(candidate);
            ensurePencilSize(candidate);
            const int local = frame - candidate.getStartFrame();
            if (local < 0 ||
                local >= static_cast<int>(candidate.getPencilPitch().size()) ||
                local >= static_cast<int>(candidate.getPencilMask().size()))
                continue;
            auto &pitch = candidate.getPencilPitchMutable();
            auto &mask = candidate.getPencilMaskMutable();
            pitch[static_cast<size_t>(local)] =
                midiValues[i] - candidate.getRenderAdjustedMidiNote();
            mask[static_cast<size_t>(local)] = 1;
            candidate.markDirty();
            candidate.markSynthDirty();
            if (std::find(affected.begin(), affected.end(), &candidate) ==
                affected.end())
                affected.push_back(&candidate);
        }
    }

    if (affected.empty())
        return;
    PitchCurveProcessor::rebuildDeltaForNotes(*project, affected);
    invalidateBasePitchCache();
    repaint();
}

float PianoRollComponent::pencilVisibleMidiAt(int frame) const
{
    if (frame < 0)
        return 0.0f;
    if (frame < static_cast<int>(pencilEraseReferenceMidi.size()))
        return pencilEraseReferenceMidi[static_cast<size_t>(frame)];
    if (project == nullptr)
        return 0.0f;
    const auto &audio = project->getAudioData();
    if (frame < static_cast<int>(audio.basePitch.size()) &&
        frame < static_cast<int>(audio.deltaPitch.size()))
        return audio.basePitch[static_cast<size_t>(frame)] +
               audio.deltaPitch[static_cast<size_t>(frame)];
    return 0.0f;
}

void PianoRollComponent::capturePencilEraseReference()
{
    pencilEraseReferenceMidi.clear();
    if (project == nullptr)
        return;
    const auto &audio = project->getAudioData();
    const int total = audio.getNumFrames();
    if (total <= 0)
        return;
    pencilEraseReferenceMidi.resize(static_cast<size_t>(total), 0.0f);
    for (int frame = 0; frame < total; ++frame)
    {
        const float base =
            frame < static_cast<int>(audio.basePitch.size())
                ? audio.basePitch[static_cast<size_t>(frame)]
                : 0.0f;
        const float delta =
            frame < static_cast<int>(audio.deltaPitch.size())
                ? audio.deltaPitch[static_cast<size_t>(frame)]
                : 0.0f;
        pencilEraseReferenceMidi[static_cast<size_t>(frame)] = base + delta;
    }
}

bool PianoRollComponent::isPencilDrawingAt(float worldX, float worldY) const
{
    if (project == nullptr)
        return false;
    const int center = secondsToPencilFrame(worldX);
    if (center < 0)
        return false;
    const double framesPerPixel =
        static_cast<double>(SAMPLE_RATE) /
        (static_cast<double>(HOP_SIZE) *
         std::max(1.0f, pixelsPerSecond));
    const int half = std::max(1, static_cast<int>(std::ceil(
                                     kEraserRadiusPx * framesPerPixel)));
    const float globalOffset = project->getGlobalPitchOffset();
    for (int frame = std::max(0, center - half);
         frame <= center + half; ++frame)
    {
        const Note *note = project->getNoteAtFrame(frame);
        if (note == nullptr || !note->hasPencilFrames())
            continue;
        const int local = frame - note->getStartFrame();
        if (local < 0 ||
            local >= static_cast<int>(note->getPencilMask().size()) ||
            note->getPencilMask()[static_cast<size_t>(local)] == 0)
            continue;
        // 0.4.3 (V2.3): the click detects the visible composite curve, ramps
        // included, not the raw target stored in the pencil.
        const float drawnMidi = pencilVisibleMidiAt(frame);
        const float drawnY =
            midiToY(drawnMidi + globalOffset) + pixelsPerSemitone * 0.5f;
        if (std::abs(drawnY - worldY) <= kEraserRadiusPx)
            return true;
    }
    return false;
}

bool PianoRollComponent::erasePencilAt(float worldX, float worldY,
                                       std::vector<Note *> &affected)
{
    if (project == nullptr)
        return false;
    const int center = secondsToPencilFrame(worldX);
    if (center < 0)
        return false;
    const double framesPerPixel =
        static_cast<double>(SAMPLE_RATE) /
        (static_cast<double>(HOP_SIZE) *
         std::max(1.0f, pixelsPerSecond));
    const int half = std::max(1, static_cast<int>(std::ceil(
                                     kEraserRadiusPx * framesPerPixel)));
    const float globalOffset = project->getGlobalPitchOffset();
    bool changed = false;
    for (int frame = std::max(0, center - half);
         frame <= center + half; ++frame)
    {
        // The brush compares against the fixed composite geometry of the
        // gesture, never against the curve the previous segment just moved.
        const float drawnMidi = pencilVisibleMidiAt(frame);
        const float drawnY =
            midiToY(drawnMidi + globalOffset) + pixelsPerSemitone * 0.5f;
        if (std::abs(drawnY - worldY) > kEraserRadiusPx)
            continue;
        // Clear the coverage of every paintable note under this frame; all of
        // them use the same global visible height.
        for (auto &note : project->getNotes())
        {
            if (!note.containsFrame(frame) || !note.hasPencilFrames())
                continue;
            if (!isPencilPaintableNote(&note))
                continue;
            const int local = frame - note.getStartFrame();
            if (local < 0 ||
                local >= static_cast<int>(note.getPencilMask().size()) ||
                note.getPencilMask()[static_cast<size_t>(local)] == 0)
                continue;
            capturePencilBefore(note);
            auto &mask = note.getPencilMaskMutable();
            mask[static_cast<size_t>(local)] = 0;
            note.markDirty();
            note.markSynthDirty();
            if (std::find(affected.begin(), affected.end(), &note) ==
                affected.end())
                affected.push_back(&note);
            changed = true;
        }
    }
    return changed;
}

void PianoRollComponent::erasePencilInRange(float worldX, float worldY)
{
    erasePencilAlongSegment({worldX, worldY}, {worldX, worldY});
}

void PianoRollComponent::erasePencilAlongSegment(juce::Point<float> from,
                                                 juce::Point<float> to)
{
    if (project == nullptr)
        return;
    // 0.4.2 (V2.2): a fast right drag must not leave gaps. Sweep the whole
    // path one pixel at a time instead of only the column under each event.
    const float distance = from.getDistanceFrom(to);
    const int steps = juce::jmax(1, static_cast<int>(std::ceil(distance)));
    std::vector<Note *> affected;
    for (int i = 0; i <= steps; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        erasePencilAt(from.x + (to.x - from.x) * t,
                      from.y + (to.y - from.y) * t, affected);
    }
    if (affected.empty())
        return;
    // Recomposition stays inside the touched notes and their join seams.
    PitchCurveProcessor::rebuildDeltaForNotes(*project, affected);
    invalidateBasePitchCache();
    repaint();
}

void PianoRollComponent::repaintPencilEraser(const juce::Point<float> &from,
                                             const juce::Point<float> &to)
{
    auto footprint = [this](const juce::Point<float> &world)
    {
        const float screenX = PianoRollComponent::pianoKeysWidth + world.x -
                              static_cast<float>(scrollX);
        const float screenY = PianoRollComponent::headerHeight + world.y -
                              static_cast<float>(scrollY);
        return juce::Rectangle<float>(
                   screenX - kEraserRadiusPx - 1.0f,
                   screenY - kEraserRadiusPx - 1.0f,
                   2.0f * (kEraserRadiusPx + 1.0f),
                   2.0f * (kEraserRadiusPx + 1.0f));
    };
    repaint(footprint(from)
                .getUnion(footprint(to))
                .getSmallestIntegerContainer());
}

bool PianoRollComponent::beginPencilGestureAt(const juce::MouseEvent &e,
                                              float worldX, float worldY)
{
    if (project == nullptr)
        return false;
    pencilPointerWorld = {worldX, worldY};

    if (e.mods.isPopupMenu() || e.mods.isRightButtonDown())
    {
        pencilRightPress = true;
        pencilRightDragged = false;
        pencilRightDownPosition = {worldX, worldY};
        // 0.4.3 (V2.3): freeze the visible curve before the first erase of the
        // gesture; detection and the whole sweep read the same geometry.
        capturePencilEraseReference();
        pencilRightOnDrawing = isPencilDrawingAt(worldX, worldY);
        pencilLastEraseWorld = {worldX, worldY};
        pencilHasLastEraseWorld = true;
        if (pencilRightOnDrawing)
        {
            pencilEraseActive = true;
            setMouseCursor(eraserMouseCursor);
            erasePencilInRange(worldX, worldY);
        }
        repaint();
        return true;
    }

    if (!e.mods.isLeftButtonDown())
        return false;

    pencilStrokeActive = true;
    pencilEraseActive = false;
    pencilHasLastEraseWorld = false;
    pencilLastFrame = -1;
    updatePencilGestureAt(e, worldX, worldY);
    return true;
}

bool PianoRollComponent::updatePencilGestureAt(const juce::MouseEvent &,
                                               float worldX, float worldY)
{
    pencilPointerWorld = {worldX, worldY};
    if (project == nullptr)
        return false;

    if (pencilRightPress)
    {
        const juce::Point<float> current{worldX, worldY};
        const juce::Point<float> previous =
            pencilHasLastEraseWorld ? pencilLastEraseWorld : current;
        if (pencilRightDownPosition.getDistanceFrom(current) >
            kRightDragThresholdPx)
            pencilRightDragged = true;
        if (pencilRightDragged || pencilRightOnDrawing)
        {
            if (!pencilEraseActive)
            {
                pencilEraseActive = true;
                setMouseCursor(eraserMouseCursor);
            }
            erasePencilAlongSegment(previous, current);
        }
        // 0.4.2 (V2.2): the footprint follows the pointer even when the mask
        // under it does not change (outside the drawing, or between frames).
        repaintPencilEraser(previous, current);
        pencilLastEraseWorld = current;
        pencilHasLastEraseWorld = true;
        return true;
    }

    if (!pencilStrokeActive)
        return false;

    const int frame = secondsToPencilFrame(worldX);
    if (frame < 0)
        return true;
    const float midi = pencilMidiAt(worldY);

    if (pencilLastFrame < 0)
    {
        applyPencilFrames({frame}, {midi});
        pencilLastFrame = frame;
        pencilLastMidi = midi;
        return true;
    }

    const int fromFrame = pencilLastFrame;
    const float fromMidi = pencilLastMidi;
    if (frame == fromFrame)
    {
        applyPencilFrames({frame}, {midi});
    }
    else
    {
        const int step = frame > fromFrame ? 1 : -1;
        std::vector<int> frames;
        std::vector<float> values;
        const int span = std::abs(frame - fromFrame);
        frames.reserve(static_cast<size_t>(std::max(0, span)));
        values.reserve(static_cast<size_t>(std::max(0, span)));
        // 0.4.16 (D-463): pass every interpolated frame. applyPencilFrames
        // decides coverage per note, with the destination->source map and the
        // acoustic rule, so the stroke reaches the note edges instead of
        // stopping at the first detector dropout.
        for (int f = fromFrame + step;; f += step)
        {
            const float t = static_cast<float>(std::abs(f - fromFrame)) /
                            static_cast<float>(span);
            frames.push_back(f);
            values.push_back(fromMidi + (midi - fromMidi) * t);
            if (f == frame)
                break;
        }
        // Light symmetric smoothing in time. A linear slope is preserved
        // exactly ((x-1 + 2x + x+1)/4), and only the newly painted frames are
        // touched, so backtracking keeps its last pass.
        if (values.size() >= 3)
        {
            std::vector<float> smoothed = values;
            for (size_t i = 1; i + 1 < values.size(); ++i)
                smoothed[i] = 0.25f * values[i - 1] + 0.5f * values[i] +
                              0.25f * values[i + 1];
            applyPencilFrames(frames, smoothed);
        }
        else
        {
            applyPencilFrames(frames, values);
        }
    }

    pencilLastFrame = frame;
    pencilLastMidi = midi;
    return true;
}

bool PianoRollComponent::endPencilGestureAt(const juce::MouseEvent &e,
                                            float worldX, float worldY)
{
    if (!pencilStrokeActive && !pencilRightPress)
        return false;

    bool openMenu = false;
    if (pencilRightPress)
    {
        openMenu = !pencilRightDragged && !pencilRightOnDrawing;
        pencilRightPress = false;
        pencilEraseActive = false;
        setMouseCursor(canvasCursorForCurrentTool());
        repaint();
    }
    pencilStrokeActive = false;
    pencilHasLastEraseWorld = false;
    finishPencilGesture();

    if (openMenu)
    {
        Note *note = project != nullptr
                         ? project->getNoteAtFrame(secondsToPencilFrame(worldX))
                         : nullptr;
        showCanvasMenuAt(e.getScreenPosition(), note);
    }
    return true;
}

void PianoRollComponent::finishPencilGesture()
{
    std::vector<PencilAction::Entry> entries;
    for (const auto &snapshot : pencilBefore)
    {
        if (snapshot.note == nullptr)
            continue;
        const auto &pitch = snapshot.note->getPencilPitch();
        const auto &mask = snapshot.note->getPencilMask();
        if (pitch == snapshot.pitch && mask == snapshot.mask)
            continue;
        entries.push_back({snapshot.note, snapshot.pitch, snapshot.mask, pitch,
                           mask});
    }
    pencilBefore.clear();
    pencilLastFrame = -1;
    pencilEraseActive = false;
    pencilHasLastEraseWorld = false;
    pencilEraseReferenceMidi.clear();
    if (entries.empty())
        return;

    int dirtyStart = std::numeric_limits<int>::max();
    int dirtyEnd = std::numeric_limits<int>::min();
    for (const auto &entry : entries)
    {
        if (entry.note == nullptr)
            continue;
        dirtyStart = std::min(dirtyStart, entry.note->getStartFrame());
        dirtyEnd = std::max(dirtyEnd, entry.note->getEndFrame());
    }
    if (undoManager != nullptr)
        undoManager->addAction(
            std::make_unique<PencilAction>(*project, std::move(entries)));
    project->setModified(true);
    if (dirtyStart <= dirtyEnd)
        project->markNoteEditDirtyRange(dirtyStart, dirtyEnd);
    invalidateBasePitchCache();
    if (onPitchEdited)
        onPitchEdited();
    // Exactly one render request per committed gesture.
    if (onPitchEditFinished)
        onPitchEditFinished();
    repaint();
}

void PianoRollComponent::cancelPencilGesture()
{
    if (project != nullptr)
    {
        std::vector<Note *> affected;
        for (const auto &snapshot : pencilBefore)
        {
            if (snapshot.note == nullptr)
                continue;
            snapshot.note->setPencil(snapshot.pitch, snapshot.mask);
            snapshot.note->markDirty();
            snapshot.note->markSynthDirty();
            affected.push_back(snapshot.note);
        }
        if (!affected.empty())
            PitchCurveProcessor::rebuildDeltaForNotes(*project, affected);
    }
    pencilBefore.clear();
    pencilEraseReferenceMidi.clear();
    pencilStrokeActive = false;
    pencilEraseActive = false;
    pencilRightPress = false;
    pencilRightDragged = false;
    pencilRightOnDrawing = false;
    pencilLastFrame = -1;
    pencilHasLastEraseWorld = false;
    if (project != nullptr)
        invalidateBasePitchCache();
    setMouseCursor(canvasCursorForCurrentTool());
    repaint();
}
