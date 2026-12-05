// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

// 0.3.12: one Fade tool for both sides of a note.
//
// The press decides what is being edited and the choice is locked for the rest
// of the drag:
//   - lateral border (16 logical px, capped at half the note): length, 1 ms per
//     pixel inward, with the vertical travel bending the ramp;
//   - curve node of an existing fade: vertical travel bends the curve and
//     horizontal travel changes the length at the same 1 ms/px as the border;
//     reaching the note border snaps the fade to zero.
// Life size and hit size share the same geometry helpers, so the cursor, the
// painter and the click can never disagree. The body never starts a fade: with
// this tool a body press is swallowed so it cannot fall through to the pitch
// drag. One gesture is one FadeAction (one undo step).

#include "../../PianoRollComponent.h"
#include "../../../Undo/FadeAction.h"
#include "../../../Utils/Core/Constants.h"
#include "../../../Utils/Core/NoteFadeEnvelope.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace
{
constexpr float kFadeHandleWidth = 16.0f;
// The node never swallows the outer part of the border: a strip of 4..8 px
// (40% of the fade, capped) stays reserved for the length gesture, so an
// existing fade can always be dragged back to zero.
constexpr float kFadeBorderReserve = 8.0f;
// Moving the node to the note border snaps the fade to zero, so returning it
// stays easy without making the horizontal gesture faster than the border.
constexpr float kFadeNodeEdgeSnap = 6.0f;
constexpr float kFadeCurveHalfRange = 80.0f;
constexpr float kFramesPerMs =
    static_cast<float>(SAMPLE_RATE) / (1000.0f * static_cast<float>(HOP_SIZE));

struct FadeSpan
{
    float x0 = 0.0f;
    float x1 = 0.0f;
    float top = 0.0f;
    float bottom = 0.0f;
    float width() const { return x1 - x0; }
};

FadeSpan fadeSpanFor(const juce::Rectangle<float> &body, float pixelsPerSecond,
                     int frames, bool fadeIn)
{
    FadeSpan span;
    span.top = body.getY() + 1.5f;
    span.bottom = body.getBottom() - 1.5f;

    const float width = juce::jlimit(
        1.0f, body.getWidth(),
        framesToSeconds(frames) * pixelsPerSecond);
    span.x0 = fadeIn ? body.getX() : body.getRight() - width;
    span.x1 = fadeIn ? body.getX() + width : body.getRight();
    return span;
}

float fadeNodeVisualWidth(float fadeWidth)
{
    return juce::jlimit(3.0f, 8.0f, fadeWidth * 0.6f);
}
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
    // Half the note at most, so the two lateral handles never overlap and
    // never reach a neighbouring note.
    const float width =
        juce::jmin(kFadeHandleWidth, body.getWidth() * 0.5f);
    if (fadeIn)
        return {body.getX(), body.getY(), width, body.getHeight()};
    return {body.getRight() - width, body.getY(), width, body.getHeight()};
}

juce::Rectangle<float> PianoRollComponent::getFadeNodeBoundsFor(
    const Note &note, bool fadeIn, int frames, float curve) const
{
    if (frames <= 0)
        return {};

    const auto body = noteBodyBoundsWorld(note);
    if (body.getWidth() <= 0.0f || body.getHeight() <= 0.0f)
        return {};

    const auto span = fadeSpanFor(body, pixelsPerSecond, frames, fadeIn);
    if (span.bottom <= span.top || span.width() <= 0.0f)
        return {};

    // Midpoint of the drawn curve: u = 0.5 and therefore t = 0.5 for both
    // sides, so the node sits at the same relative height on either ramp.
    const float gain = NoteFadeEnvelope::curveGain(0.5f, curve);
    const float centreX = (span.x0 + span.x1) * 0.5f;
    const float centreY = span.bottom - gain * (span.bottom - span.top);
    const float width = fadeNodeVisualWidth(span.width());
    const float height = juce::jlimit(4.0f, 8.0f, body.getHeight() * 0.8f);
    return {centreX - width * 0.5f, centreY - height * 0.5f, width, height};
}

juce::Rectangle<float> PianoRollComponent::getFadeNodeBounds(
    const Note &note, bool fadeIn) const
{
    return getFadeNodeBoundsFor(
        note, fadeIn, fadeIn ? note.getFadeInFrames() : note.getFadeOutFrames(),
        fadeIn ? note.getFadeInCurve() : note.getFadeOutCurve());
}

juce::Rectangle<float> PianoRollComponent::getFadeNodeHitBoundsFor(
    const Note &note, bool fadeIn, int frames, float curve) const
{
    const auto visual = getFadeNodeBoundsFor(note, fadeIn, frames, curve);
    if (visual.isEmpty())
        return {};

    const auto body = noteBodyBoundsWorld(note);
    const auto span = fadeSpanFor(body, pixelsPerSecond, frames, fadeIn);
    // On short fades the hit box narrows with the ramp instead of swallowing
    // the whole lateral border. The outer strip stays reserved for the length
    // gesture, so dragging an existing fade back to zero always has a target.
    const float maxHalfWidth =
        juce::jmax(2.0f, span.width() * 0.5f - 1.0f);
    const float halfWidth = juce::jmin(visual.getWidth() * 0.5f + 3.0f,
                                       maxHalfWidth);
    const float halfHeight =
        juce::jmax(visual.getHeight() * 0.5f + 3.0f, 7.0f);
    const auto centre = visual.getCentre();
    const float borderReserve =
        juce::jlimit(4.0f, kFadeBorderReserve, span.width() * 0.4f);
    float left = centre.x - halfWidth;
    float right = centre.x + halfWidth;
    if (fadeIn)
    {
        left = juce::jmax(left, span.x0 + borderReserve);
        right = juce::jmin(right, span.x1);
    }
    else
    {
        left = juce::jmax(left, span.x0);
        right = juce::jmin(right, span.x1 - borderReserve);
    }
    if (right <= left)
        return {};
    return {left, centre.y - halfHeight, right - left, halfHeight * 2.0f};
}

juce::Rectangle<float> PianoRollComponent::getFadeNodeHitBounds(
    const Note &note, bool fadeIn) const
{
    return getFadeNodeHitBoundsFor(
        note, fadeIn, fadeIn ? note.getFadeInFrames() : note.getFadeOutFrames(),
        fadeIn ? note.getFadeInCurve() : note.getFadeOutCurve());
}

PianoRollComponent::FadeHit
PianoRollComponent::findFadeHitAt(float worldX, float worldY)
{
    FadeHit hit;
    if (project == nullptr || currentEditorTool != EditorTool::Fade)
        return hit;

    Note *note = findNoteAt(worldX, worldY);
    if (note == nullptr || note->isRest() || note->isDeleted())
        return hit;

    // The node of each existing fade wins over the border underneath it. If
    // both nodes overlap on a very short note, the nearest centre wins so each
    // one stays draggable.
    float bestNodeDistance = std::numeric_limits<float>::max();
    for (bool fadeIn : {true, false})
    {
        const int frames = fadeIn ? note->getFadeInFrames()
                                  : note->getFadeOutFrames();
        if (frames <= 0)
            continue;
        const float curve = fadeIn ? note->getFadeInCurve()
                                   : note->getFadeOutCurve();
        const auto nodeHit =
            getFadeNodeHitBoundsFor(*note, fadeIn, frames, curve);
        if (!nodeHit.contains(worldX, worldY))
            continue;
        const float distance = nodeHit.getCentre().getDistanceSquaredFrom(
            juce::Point<float>(worldX, worldY));
        if (distance < bestNodeDistance)
        {
            bestNodeDistance = distance;
            hit.note = note;
            hit.fadeIn = fadeIn;
            hit.onNode = true;
        }
    }
    if (hit.note != nullptr)
        return hit;

    for (bool fadeIn : {true, false})
    {
        if (getFadeHandleBounds(*note, fadeIn)
                .expanded(0.5f)
                .contains(worldX, worldY))
        {
            hit.note = note;
            hit.fadeIn = fadeIn;
            hit.onNode = false;
            return hit;
        }
    }

    return hit;
}

bool PianoRollComponent::beginFadeGestureAt(float worldX, float worldY)
{
    if (project == nullptr || currentEditorTool != EditorTool::Fade)
        return false;

    const FadeHit hit = findFadeHitAt(worldX, worldY);
    if (!hit.isValid())
        return false;

    Note *note = hit.note;
    const bool fadeIn = hit.fadeIn;

    // The clicked note becomes the selection, like every other tool.
    auto selected = getSelectedNotes();
    if (std::find(selected.begin(), selected.end(), note) == selected.end())
    {
        selectOnlyNote(project, note);
        updatePitchToolHandlesFromSelection();
    }

    // Lock the note and the side for the whole drag.
    fadeGesture = hit.onNode ? (fadeIn ? FadeGesture::NodeIn
                                       : FadeGesture::NodeOut)
                             : (fadeIn ? FadeGesture::In : FadeGesture::Out);
    fadeGestureNote = note;
    fadeGestureStartX = worldX;
    fadeGestureStartY = worldY;
    fadeGestureBaseFrames =
        fadeIn ? note->getFadeInFrames() : note->getFadeOutFrames();
    fadeGestureBaseCurve =
        fadeIn ? note->getFadeInCurve() : note->getFadeOutCurve();
    fadeGesturePreviewFrames = fadeGestureBaseFrames;
    fadeGesturePreviewCurve = fadeGestureBaseCurve;

    setMouseCursor(fadeIn ? fadeInMouseCursor : fadeOutMouseCursor);
    repaint();
    return true;
}

void PianoRollComponent::updateFadeGestureAt(float worldX, float worldY)
{
    if (fadeGesture == FadeGesture::None || fadeGestureNote == nullptr)
        return;

    const bool nodeGesture =
        fadeGesture == FadeGesture::NodeIn ||
        fadeGesture == FadeGesture::NodeOut;
    const bool fadeIn =
        fadeGesture == FadeGesture::In || fadeGesture == FadeGesture::NodeIn;

    int frames = fadeGestureBaseFrames;
    if (nodeGesture)
    {
        // The horizontal travel uses exactly the same 1 ms/px as the border,
        // so returning a fade does not run ahead of the rest of the gesture.
        // A small dead zone keeps a purely vertical bend from changing the
        // length, and reaching the note border snaps the fade to zero.
        if (std::abs(worldX - fadeGestureStartX) > 2.0f)
        {
            const auto body = noteBodyBoundsWorld(*fadeGestureNote);
            const bool atOuterEdge =
                fadeIn ? worldX <= body.getX() + kFadeNodeEdgeSnap
                       : worldX >= body.getRight() - kFadeNodeEdgeSnap;
            if (atOuterEdge)
            {
                frames = 0;
            }
            else
            {
                const float inwardPixels =
                    (worldX - fadeGestureStartX) * (fadeIn ? 1.0f : -1.0f);
                const float rawFrames =
                    static_cast<float>(fadeGestureBaseFrames) +
                    inwardPixels * kFramesPerMs;
                frames = 0;
                if (rawFrames > 0.0f)
                    frames = juce::jmax(1, juce::roundToInt(rawFrames));
                frames = juce::jlimit(0, fadeGestureNote->getMaxFadeFrames(),
                                      frames);
            }
        }
    }
    else
    {
        const float inwardPixels =
            (worldX - fadeGestureStartX) * (fadeIn ? 1.0f : -1.0f);
        const float rawFrames =
            static_cast<float>(fadeGestureBaseFrames) +
            inwardPixels * kFramesPerMs;

        frames = 0;
        if (rawFrames > 0.0f)
            frames = juce::jmax(1, juce::roundToInt(rawFrames));
        frames =
            juce::jlimit(0, fadeGestureNote->getMaxFadeFrames(), frames);
    }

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

    const bool fadeIn =
        which == FadeGesture::In || which == FadeGesture::NodeIn;

    FadeAction::Values before = FadeAction::Values::capture(*note);
    FadeAction::Values after = before;
    if (fadeIn)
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
            fadeIn ? "Fade In" : "Fade Out");
        applyRestoreAction(std::move(action));
    }

    updateMouseCursorForEditMode();
    repaint();
}
