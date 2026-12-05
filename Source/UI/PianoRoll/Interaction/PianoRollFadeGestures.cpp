// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

// 0.3.13: Fade in / Fade out gestures.
//
// The gesture starts on the lateral border of a note (8 px), drags inward for
// the length (1 ms per pixel) and uses the vertical travel of the same drag
// for the curvature (-1..+1 over +-80 px). The body does not start a fade:
// with these tools a press on the body is swallowed so it cannot fall through
// to the pitch drag. One gesture is one FadeAction (one undo step).

#include "../../PianoRollComponent.h"
#include "../../../Undo/FadeAction.h"
#include "../../../Utils/Core/Constants.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr float kFadeHandleWidth = 8.0f;
constexpr float kFadeCurveHalfRange = 80.0f;
constexpr float kFramesPerMs =
    static_cast<float>(SAMPLE_RATE) / (1000.0f * static_cast<float>(HOP_SIZE));
} // namespace

juce::Rectangle<float>
PianoRollComponent::noteBodyBoundsWorld(const Note &note) const
{
    const float x =
        framesToSeconds(note.getStartFrame()) * pixelsPerSecond;
    const float w =
        framesToSeconds(note.getEndFrame() - note.getStartFrame()) *
        pixelsPerSecond;
    const float y = midiToY(note.getAdjustedMidiNote());
    return {x, y, juce::jmax(1.0f, w), juce::jmax(1.0f, pixelsPerSemitone)};
}

juce::Rectangle<float>
PianoRollComponent::getFadeHandleBounds(const Note &note, bool fadeIn) const
{
    const auto body = noteBodyBoundsWorld(note);
    const float width = juce::jmin(kFadeHandleWidth, body.getWidth());
    if (fadeIn)
        return {body.getX(), body.getY(), width, body.getHeight()};
    return {body.getRight() - width, body.getY(), width, body.getHeight()};
}

bool PianoRollComponent::beginFadeGestureAt(float worldX, float worldY)
{
    if (project == nullptr)
        return false;
    const bool fadeIn = currentEditorTool == EditorTool::FadeIn;
    if (!fadeIn && currentEditorTool != EditorTool::FadeOut)
        return false;

    Note *note = findNoteAt(worldX, worldY);
    if (note == nullptr || note->isRest() || note->isDeleted())
        return false;

    const auto handle = getFadeHandleBounds(*note, fadeIn);
    if (!handle.expanded(0.5f).contains(worldX, worldY))
        return false;

    // The clicked note becomes the selection, like every other tool.
    auto selected = getSelectedNotes();
    if (std::find(selected.begin(), selected.end(), note) == selected.end())
    {
        selectOnlyNote(project, note);
        updatePitchToolHandlesFromSelection();
    }

    fadeGesture = fadeIn ? FadeGesture::In : FadeGesture::Out;
    fadeGestureNote = note;
    fadeGestureStartX = worldX;
    fadeGestureStartY = worldY;
    fadeGestureBaseFrames =
        fadeIn ? note->getFadeInFrames() : note->getFadeOutFrames();
    fadeGestureBaseCurve =
        fadeIn ? note->getFadeInCurve() : note->getFadeOutCurve();
    fadeGesturePreviewFrames = fadeGestureBaseFrames;
    fadeGesturePreviewCurve = fadeGestureBaseCurve;

    setMouseCursor(canvasCursorForCurrentTool());
    repaint();
    return true;
}

void PianoRollComponent::updateFadeGestureAt(float worldX, float worldY)
{
    if (fadeGesture == FadeGesture::None || fadeGestureNote == nullptr)
        return;

    const float inwardPixels =
        (worldX - fadeGestureStartX) *
        (fadeGesture == FadeGesture::In ? 1.0f : -1.0f);
    const float rawFrames =
        static_cast<float>(fadeGestureBaseFrames) + inwardPixels * kFramesPerMs;

    int frames = 0;
    if (rawFrames > 0.0f)
        frames = juce::jmax(1, juce::roundToInt(rawFrames));
    frames = juce::jlimit(0, fadeGestureNote->getMaxFadeFrames(), frames);

    const float curve = juce::jlimit(
        -1.0f, 1.0f,
        fadeGestureBaseCurve +
            (fadeGestureStartY - worldY) / kFadeCurveHalfRange);

    fadeGesturePreviewFrames = frames;
    fadeGesturePreviewCurve = curve;
    repaint();
}

void PianoRollComponent::endFadeGesture()
{
    if (fadeGesture == FadeGesture::None)
        return;

    const FadeGesture which = fadeGesture;
    Note *note = fadeGestureNote;
    fadeGesture = FadeGesture::None;
    fadeGestureNote = nullptr;

    if (note == nullptr || project == nullptr)
    {
        updateMouseCursorForEditMode();
        repaint();
        return;
    }

    FadeAction::Values before = FadeAction::Values::capture(*note);
    FadeAction::Values after = before;
    if (which == FadeGesture::In)
    {
        after.inFrames = fadeGesturePreviewFrames;
        after.inCurve = fadeGesturePreviewCurve;
    }
    else
    {
        after.outFrames = fadeGesturePreviewFrames;
        after.outCurve = fadeGesturePreviewCurve;
    }

    if (before != after)
    {
        std::vector<FadeAction::Entry> entries;
        entries.push_back({note, before, after});
        auto action = std::make_unique<FadeAction>(
            *project, std::move(entries),
            which == FadeGesture::In ? "Fade In" : "Fade Out");
        applyRestoreAction(std::move(action));
    }

    updateMouseCursorForEditMode();
    repaint();
}
