#include "NoteSplitter.h"
#include "VisiblePitch.h"
#include "../../Domain/NoteAmplitude.h"
#include "../../Utils/Core/Constants.h"
#include "../../Utils/Core/CurveResampler.h"
#include "../../Utils/Core/PitchToolOperations.h"
#include "../../Domain/NotePitch.h"
#include <algorithm>
#include <cmath>

namespace
{
float calculatePitchCenter(const AudioData& audioData, int startFrame,
                           int endFrame, float fallback)
{
    const int f0Size = static_cast<int>(audioData.f0.size());
    const int start = std::clamp(startFrame, 0, f0Size);
    const int end = std::clamp(endFrame, start, f0Size);

    double midiSum = 0.0;
    int voicedCount = 0;
    for (int frame = start; frame < end; ++frame) {
        const bool voiced = audioData.voicedMask.empty() ||
                            (frame < static_cast<int>(audioData.voicedMask.size()) &&
                             audioData.voicedMask[static_cast<size_t>(frame)]);
        const float f0 = audioData.f0[static_cast<size_t>(frame)];
        if (voiced && f0 > 0.0f && std::isfinite(f0)) {
            midiSum += freqToMidi(f0);
            ++voicedCount;
        }
    }

    if (voicedCount > 0)
        return static_cast<float>(midiSum / voicedCount);

    // D-303: sin f0 (proyecto sin analisis cargado, o tramo entero sordo) la
    // curva compuesta tambien se puede leer de base + delta en el mismo rango.
    const int curveSize = static_cast<int>(
        std::min(audioData.basePitch.size(), audioData.deltaPitch.size()));
    const int curveStart = std::clamp(startFrame, 0, curveSize);
    const int curveEnd = std::clamp(endFrame, curveStart, curveSize);
    for (int frame = curveStart; frame < curveEnd; ++frame) {
        const float base = audioData.basePitch[static_cast<size_t>(frame)];
        if (base > 0.0f && std::isfinite(base)) {
            midiSum += base + audioData.deltaPitch[static_cast<size_t>(frame)];
            ++voicedCount;
        }
    }

    return voicedCount > 0
               ? static_cast<float>(midiSum / voicedCount)
               : fallback;
}
}

Note* NoteSplitter::findNoteAt(float x, float y) {
    if (!project || !coordMapper)
        return nullptr;

    float pixelsPerSecond = coordMapper->getPixelsPerSecond();
    float pixelsPerSemitone = coordMapper->getPixelsPerSemitone();

    for (auto& note : project->getNotes()) {
        if (note.isRest())
            continue;

        float noteX = framesToSeconds(note.getStartFrame()) * pixelsPerSecond;
        float noteW = framesToSeconds(note.getDurationFrames()) * pixelsPerSecond;
        float noteY = coordMapper->midiToY(
            pianoRollPitch::visibleMidiForModel(project, note.getAdjustedMidiNote()));
        float noteH = pixelsPerSemitone;

        if (x >= noteX && x < noteX + noteW && y >= noteY && y < noteY + noteH) {
            return &note;
        }
    }

    return nullptr;
}

bool NoteSplitter::splitNoteAtFrame(Note* note, int splitFrame,
                                    bool addUndoAction) {
    if (!note || !project)
        return false;

    int startFrame = note->getStartFrame();
    int endFrame = note->getEndFrame();

    // Keep at least one analysis frame on each side of the split.
    if (splitFrame <= startFrame || splitFrame >= endFrame)
        return false;

    // Store original note data for undo
    Note originalNote = *note;

    // 0.3.12: the outer fades survive a cut; the new inner edges do not.
    const int parentFadeInFrames = note->getFadeInFrames();
    const int parentFadeOutFrames = note->getFadeOutFrames();
    const float parentFadeInCurve = note->getFadeInCurve();
    const float parentFadeOutCurve = note->getFadeOutCurve();

    // D-303: el corte separa dos centros. El visible/editable de cada mitad
    // pasa a ser la media local de la curva blanca actual; el de audio (el que
    // construye la base del motor) se conserva en renderCenterOffset para que
    // el corte no mueva la afinacion. Se capturan ANTES de mutar la nota.
    const float parentEditCenter = note->getAdjustedMidiNote();
    const float parentSource = note->getLastNonMacroMidiNote();
    const float parentAudioCenter = note->getMidiNote() + note->getPitchOffset() +
                                    note->getRenderCenterOffset();
    const float parentOriginal = note->getOriginalMidiNote();
    const auto& audioForSplit = project->getAudioData();
    const float leftMean =
        calculatePitchCenter(audioForSplit, startFrame, splitFrame, parentEditCenter);
    const float rightMean =
        calculatePitchCenter(audioForSplit, splitFrame, endFrame, parentEditCenter);

    // D-308: a split used to rebuild each half's tilt ramp from its own new
    // duration, so an inclined note jumped by 2*tilt at the cut. The fix is to
    // commit the parent's transformed contour into `bakedDeltaPitch` and leave
    // both halves neutral (all three tilt layers = 0). The baked curve is the
    // parent's active delta (resampled to its frame count) plus the three
    // ramps evaluated over the parent's frames, split at the cut. The base is
    // the render centre, which both halves keep in renderCenterOffset, so the
    // composite curve (base + delta) is the same before and after the split.
    const int parentFrames = endFrame - startFrame;
    std::vector<float> parentCurve = note->getActiveDeltaPitch();
    if (!parentCurve.empty() &&
        static_cast<int>(parentCurve.size()) != parentFrames)
        parentCurve = CurveResampler::resampleLinear(parentCurve, parentFrames);
    // 0.3.0 V6: bake the parent's FULL transformed contour, in the same order
    // the curve writer applies it (modulation, drift, tilt, scale/offset), and
    // neutralise those parameters on both halves. D-308 only baked the tilt
    // ramps; with modulation active, re-scaling a baked contour around each
    // half's new centre moved the cut. Baking all of it makes the cut neutral
    // with tilt and modulation together.
    if (!parentCurve.empty())
    {
        if (std::abs(note->getVibrato() - 1.0f) > 0.001f)
            parentCurve = PitchToolOperations::scaleVibrato(
                parentCurve, note->getVibrato());
        parentCurve = PitchToolOperations::scalePitchDrift(
            parentCurve, note->getPitchDrift());
    }
    if (!parentCurve.empty() && parentCurve.size() > 1)
    {
        const float parentTilt = note->getTilt();
        const float parentFineLeft = note->getTiltFineLeft();
        const float parentFineRight = note->getTiltFineRight();
        const float invLastIndex = 1.0f / static_cast<float>(parentCurve.size() - 1);
        for (size_t i = 0; i < parentCurve.size(); ++i)
        {
            const float p = static_cast<float>(i) * invLastIndex;
            parentCurve[i] += parentTilt * (1.0f - 2.0f * p);
            if (p < 0.5f)
                parentCurve[i] += parentFineLeft * (1.0f - 2.0f * p);
            else if (p > 0.5f)
                parentCurve[i] += parentFineRight * (2.0f * p - 1.0f);
        }
    }
    if (!parentCurve.empty())
    {
        const float parentScale = note->getDeltaScale();
        const float parentOffset = note->getDeltaOffset();
        if (std::abs(parentScale - 1.0f) > 0.0001f ||
            std::abs(parentOffset) > 0.0001f)
            for (auto &value : parentCurve)
                value = value * parentScale + parentOffset;
    }
    std::vector<float> leftBaked, rightBaked;
    if (!parentCurve.empty())
    {
        const int splitOffset =
            std::clamp(splitFrame - startFrame, 0,
                       static_cast<int>(parentCurve.size()));
        leftBaked.assign(parentCurve.begin(), parentCurve.begin() + splitOffset);
        rightBaked.assign(parentCurve.begin() + splitOffset, parentCurve.end());
    }

    // Create the second note (right part)
    Note secondNote;
    secondNote.setStartFrame(splitFrame);
    secondNote.setEndFrame(endFrame);
    const int srcStartFrame = note->getSrcStartFrame();
    const int srcEndFrame = note->getSrcEndFrame();
    const double splitRatio = static_cast<double>(splitFrame - startFrame) /
                              static_cast<double>(endFrame - startFrame);
    const int sourceDuration = srcEndFrame - srcStartFrame;
    const int sourceSplitCandidate =
        srcStartFrame + static_cast<int>(
                            std::lround(splitRatio * sourceDuration));
    const int srcSplitFrame = sourceDuration >= 2
                                  ? std::clamp(sourceSplitCandidate,
                                               srcStartFrame + 1,
                                               srcEndFrame - 1)
                                  : std::clamp(sourceSplitCandidate,
                                               srcStartFrame, srcEndFrame);
    secondNote.setSrcStartFrame(srcSplitFrame);
    secondNote.setSrcEndFrame(srcEndFrame);
    NotePitch::restore(secondNote, note->getMidiNote(), note->getLastNonMacroMidiNote());
    secondNote.setLyric(note->getLyric());
    secondNote.setPhoneme(note->getPhoneme());
    secondNote.setVolumeDb(note->getVolumeDb());
    // N9 (D-349): the half does not copy the flag here. addNote() may move every
    // Note of the project, so the selection set is rebuilt from the flags right
    // after the insert and the new half inherits through it
    // (inheritSelectionToNewNote, below).
    const bool inheritSelection = note->isSelected();
    // 0.3.0 V6: each half keeps the source note's per-note engine (the block
    // law still decides what the renderer actually uses).
    secondNote.setEngine(note->getEngine());
    secondNote.setBlockEngineOverride(note->getBlockEngineOverride());
    secondNote.setFormantShift(note->getFormantShift());
    secondNote.setSmoothLeftFrames(note->getSmoothLeftFrames());
    secondNote.setSmoothRightFrames(note->getSmoothRightFrames());
    secondNote.setTransitionOutMs(note->getTransitionOutMs());
    // D-225: the transition belongs to the union with the note on the right,
    // so the tail keeps the original value and the new inner union (first
    // part -> second part) starts at 0.
    note->setTransitionOutMs(0);
    secondNote.setPitchOffset(0.0f);

    // Split originalDeltaPitch if available.
    if (note->hasOriginalDeltaPitch()) {
        const auto& origDelta = note->getOriginalDeltaPitch();
        int splitOffset = splitFrame - startFrame;
        splitOffset = std::max(0, std::min(splitOffset, static_cast<int>(origDelta.size())));
        std::vector<float> leftDelta(origDelta.begin(), origDelta.begin() + splitOffset);
        std::vector<float> rightDelta(origDelta.begin() + splitOffset, origDelta.end());
        note->setOriginalDeltaPitch(std::move(leftDelta));
        secondNote.setOriginalDeltaPitch(std::move(rightDelta));
    } else {
        // Fallback: extract from global deltaPitch if originalDeltaPitch is missing
        auto& audioData = project->getAudioData();
        const int totalFrames = static_cast<int>(audioData.deltaPitch.size());
        if (totalFrames > 0) {
            int leftLen = splitFrame - startFrame;
            int rightLen = endFrame - splitFrame;
            if (leftLen > 0) {
                std::vector<float> leftDelta(static_cast<size_t>(leftLen));
                for (int i = 0; i < leftLen; ++i) {
                    int gIdx = startFrame + i;
                    if (gIdx >= 0 && gIdx < totalFrames)
                        leftDelta[static_cast<size_t>(i)] = audioData.deltaPitch[static_cast<size_t>(gIdx)];
                }
                note->setOriginalDeltaPitch(std::move(leftDelta));
            }
            if (rightLen > 0) {
                std::vector<float> rightDelta(static_cast<size_t>(rightLen));
                for (int i = 0; i < rightLen; ++i) {
                    int gIdx = splitFrame + i;
                    if (gIdx >= 0 && gIdx < totalFrames)
                        rightDelta[static_cast<size_t>(i)] = audioData.deltaPitch[static_cast<size_t>(gIdx)];
                }
                secondNote.setOriginalDeltaPitch(std::move(rightDelta));
            }
        }
    }

    // Keep per-note pitch data aligned with the new frame ranges.
    if (note->hasDeltaPitch()) {
        const auto& delta = note->getDeltaPitch();
        int splitOffset = splitFrame - startFrame;
        splitOffset = std::clamp(splitOffset, 0, static_cast<int>(delta.size()));
        std::vector<float> leftDelta(delta.begin(), delta.begin() + splitOffset);
        std::vector<float> rightDelta(delta.begin() + splitOffset, delta.end());
        note->setDeltaPitch(std::move(leftDelta));
        secondNote.setDeltaPitch(std::move(rightDelta));
    }

    // 0.4.0 (V5): the manual pencil layer is sliced at the same cut. Both
    // halves keep the parent's render centre (above), so the relative heights
    // and the local time of the trace stay exactly where they were.
    if (note->hasPencilFrames()) {
        std::vector<float> pencilPitch = note->getPencilPitch();
        std::vector<std::uint8_t> pencilMask = note->getPencilMask();
        if (static_cast<int>(pencilPitch.size()) != parentFrames)
            pencilPitch = CurveResampler::resampleLinear(pencilPitch, parentFrames);
        if (static_cast<int>(pencilMask.size()) != parentFrames) {
            const int sourceFrames = static_cast<int>(pencilMask.size());
            std::vector<std::uint8_t> resampled(
                static_cast<size_t>(parentFrames), 0);
            for (int i = 0; i < parentFrames; ++i) {
                const double position =
                    parentFrames > 1
                        ? static_cast<double>(i) *
                              static_cast<double>(sourceFrames - 1) /
                              static_cast<double>(parentFrames - 1)
                        : 0.0;
                const int index = std::clamp(
                    static_cast<int>(std::lround(position)), 0,
                    std::max(0, sourceFrames - 1));
                if (index < sourceFrames)
                    resampled[static_cast<size_t>(i)] =
                        pencilMask[static_cast<size_t>(index)];
            }
            pencilMask = std::move(resampled);
        }
        const int splitOffset = std::clamp(splitFrame - startFrame, 0, parentFrames);
        std::vector<float> leftPitch(pencilPitch.begin(),
                                     pencilPitch.begin() + splitOffset);
        std::vector<float> rightPitch(pencilPitch.begin() + splitOffset,
                                      pencilPitch.end());
        std::vector<std::uint8_t> leftMask(pencilMask.begin(),
                                           pencilMask.begin() + splitOffset);
        std::vector<std::uint8_t> rightMask(pencilMask.begin() + splitOffset,
                                            pencilMask.end());
        note->setPencil(std::move(leftPitch), std::move(leftMask));
        secondNote.setPencil(std::move(rightPitch), std::move(rightMask));
    }

    // D-308: the tilt contour is already committed in the baked delta above;
    // both halves stay neutral so no ramp is rebuilt from the new durations.
    if (!leftBaked.empty() || !rightBaked.empty())
    {
        note->setBakedDeltaPitch(std::move(leftBaked));
        secondNote.setBakedDeltaPitch(std::move(rightBaked));
    }
    note->setTilt(0.0f);
    note->setTiltFineLeft(0.0f);
    note->setTiltFineRight(0.0f);
    secondNote.setTilt(0.0f);
    secondNote.setTiltFineLeft(0.0f);
    secondNote.setTiltFineRight(0.0f);
    // 0.3.0 V6: the contour is already baked above; these parameters must not
    // transform it a second time on either half.
    note->setVibrato(1.0f);
    note->setPitchDrift(1.0f);
    note->setDeltaScale(1.0f);
    note->setDeltaOffset(0.0f);
    secondNote.setVibrato(1.0f);
    secondNote.setPitchDrift(1.0f);
    secondNote.setDeltaScale(1.0f);
    secondNote.setDeltaOffset(0.0f);

    const auto& f0Values = note->getF0Values();
    if (!f0Values.empty()) {
        int splitOffset = splitFrame - startFrame;
        splitOffset = std::clamp(splitOffset, 0, static_cast<int>(f0Values.size()));
        std::vector<float> leftF0(f0Values.begin(), f0Values.begin() + splitOffset);
        std::vector<float> rightF0(f0Values.begin() + splitOffset, f0Values.end());
        note->setF0Values(std::move(leftF0));
        secondNote.setF0Values(std::move(rightF0));
    }

    // D-303: cortar no mueve la afinacion, pero cada mitad vuelve a mostrar y a
    // editar su propia media local.
    //
    // El centro visible/editable de cada mitad pasa a ser la media de la curva
    // blanca actual en su tramo; la correccion (lastNonMacro - midi) se lleva
    // el mismo delta que el centro. El centro de AUDIO no cambia: se conserva en
    // renderCenterOffset como (centro original - media local), y la base que
    // construye el motor sigue saliendo del centro original. Las curvas de
    // desviacion se reparten tal cual, asi que la curva compuesta (base +
    // delta) queda identica y solo cambian los bordes.
    //
    // D-285 (2.3) no recentraba por esto: mover el centro de la base dejaba un
    // escalon de 14,6 c medido en SplitPitchNeutralityTests. Ese escalon ya no
    // puede ocurrir porque la base no depende del centro visible.
    const auto& audioData = project->getAudioData();
    NotePitch::restore(*note, leftMean, parentSource + (leftMean - parentEditCenter));
    note->setRenderCenterOffset(parentAudioCenter - leftMean);
    note->setPitchOffset(0.0f);
    NotePitch::restore(secondNote, rightMean,
                       parentSource + (rightMean - parentEditCenter));
    secondNote.setRenderCenterOffset(parentAudioCenter - rightMean);
    secondNote.setPitchOffset(0.0f);
    secondNote.setOriginalMidiNote(parentOriginal);

    // Modify the first note (left part)
    note->setEndFrame(splitFrame);
    note->setSrcEndFrame(srcSplitFrame);

    // 0.3.12: conservative fade policy. The left half keeps the fade-in at the
    // outer left border (clamped to its own half), the right half keeps the
    // fade-out at the outer right border. Both new inner edges start with no
    // fade, which is what the gesture would produce if the note had been cut
    // before the fades were edited.
    note->setFadeInFrames(parentFadeInFrames);
    note->setFadeInCurve(parentFadeInCurve);
    note->setFadeOutFrames(0);
    note->setFadeOutCurve(0.0f);
    secondNote.setFadeInFrames(0);
    secondNote.setFadeInCurve(0.0f);
    secondNote.setFadeOutFrames(parentFadeOutFrames);
    secondNote.setFadeOutCurve(parentFadeOutCurve);

    NoteAmplitude::update(*note, audioData);
    NoteAmplitude::update(secondNote, audioData);

    // Splitting is a structural edit, so both segments inherit the source
    // note's processing state rather than treating the new tail as clean.
    // D-459: and both are DIRTY even when the parent was not. A cut changes
    // the boundaries; inheriting a clean state meant the editor showed two
    // notes while no block was re-rendered, so the audio kept the original
    // note and the part of the «s» that had to be cut stayed audible.
    const bool sourceHasRenderedEdit = originalNote.hasRenderedEdit();
    note->setDirty(true);
    note->setSynthDirty(true);
    note->setRenderedEdit(sourceHasRenderedEdit);
    secondNote.setDirty(true);
    secondNote.setSynthDirty(true);
    secondNote.setRenderedEdit(sourceHasRenderedEdit);

    // Save first note BEFORE addNote (addNote may invalidate note pointer due to vector reallocation)
    Note firstNote = *note;

    // D-459: the cut has to reach the renderer. The dirty range covers both
    // halves (and the padding every other edit uses), and the project is
    // marked modified so the plugin persists it.
    {
        const int frameCount = project->getAudioData().getNumFrames();
        project->setF0DirtyRange(std::max(0, startFrame - 24),
                                 std::min(frameCount, endFrame + 24));
        project->setModified(true);
    }

    // Add the second note to project
    if (Note* secondAdded = project->addNote(secondNote); secondAdded != nullptr)
        DocumentNoteSelection::inheritSelectionToNewNote(*project, *secondAdded,
                                                         inheritSelection);

    // Create undo action - don't pass callback to avoid lifetime issues
    // UI refresh is handled by UndoManager's onUndoRedo callback
    if (addUndoAction && undoManager) {
        auto action = std::make_unique<NoteSplitAction>(
            project, originalNote, firstNote, secondNote, nullptr);
        undoManager->addAction(std::move(action));
    }

    if (onNoteSplit)
        onNoteSplit();

    return true;
}

bool NoteSplitter::splitNoteWithSpace(Note* note, int holeStartFrame,
                                      int holeEndFrame) {
    if (!note || !project || note->isRest() || note->isDeleted())
        return false;

    const int noteStart = note->getStartFrame();
    const int noteEnd = note->getEndFrame();
    // V6 (0.3.7): the hole may touch either border, so limit it to the target
    // note instead of rejecting it. One analysis frame is the minimum; a hole
    // that would swallow the whole note is not a separation (no half remains).
    if (holeStartFrame > holeEndFrame)
        std::swap(holeStartFrame, holeEndFrame);
    holeStartFrame = juce::jlimit(noteStart, noteEnd, holeStartFrame);
    holeEndFrame = juce::jlimit(noteStart, noteEnd, holeEndFrame);
    if (holeEndFrame - holeStartFrame < 1)
        return false;
    if (holeStartFrame == noteStart && holeEndFrame == noteEnd)
        return false;

    const Note originalNote = *note;

    const auto markGap = [this](Note &gap) {
        // A tombstone, not a deletion: deleted + rest so the UI hides it and
        // the archive persists it, plus `gap` so the renderer cuts the exact
        // span with 2 ms edge fades.
        gap.setGap(true);
        gap.setDeleted(true);
        gap.setRest(true);
        // 0.3.12: a tombstone has no gain envelope of its own.
        gap.setFadeInFrames(0);
        gap.setFadeOutFrames(0);
        gap.setFadeInCurve(0.0f);
        gap.setFadeOutCurve(0.0f);
        DocumentNoteSelection::setNoteSelected(*project, gap, false);
    };
    const auto prepare = [](Note &part) {
        part.markDirty();
        part.markSynthDirty();
    };

    std::vector<Note> parts;

    if (holeStartFrame == noteStart) {
        // The hole starts at the left border: only the right half remains.
        if (!splitNoteAtFrame(note, holeEndFrame, /*addUndoAction=*/false))
            return false;
        Note *gap = project->getNoteAtFrame(noteStart);
        Note *right = project->getNoteAtFrame(holeEndFrame);
        if (gap == nullptr || right == nullptr ||
            gap->getEndFrame() != holeEndFrame ||
            right->getStartFrame() != holeEndFrame ||
            right->getEndFrame() != noteEnd)
            return false;
        markGap(*gap);
        prepare(*gap);
        prepare(*right);
        parts = {*gap, *right};
    } else if (holeEndFrame == noteEnd) {
        // The hole ends at the right border: only the left half remains.
        if (!splitNoteAtFrame(note, holeStartFrame, /*addUndoAction=*/false))
            return false;
        Note *left = project->getNoteAtFrame(noteStart);
        Note *gap = project->getNoteAtFrame(holeStartFrame);
        if (left == nullptr || gap == nullptr ||
            left->getEndFrame() != holeStartFrame ||
            gap->getStartFrame() != holeStartFrame ||
            gap->getEndFrame() != noteEnd)
            return false;
        markGap(*gap);
        prepare(*left);
        prepare(*gap);
        parts = {*left, *gap};
    } else {
        // Interior: cut the right border first, then the left one.
        if (!splitNoteAtFrame(note, holeEndFrame, /*addUndoAction=*/false))
            return false;
        Note *leftPart = nullptr;
        for (auto &candidate : project->getNotes())
            if (candidate.getStartFrame() == noteStart) {
                leftPart = &candidate;
                break;
            }
        if (leftPart == nullptr || leftPart->getEndFrame() != holeEndFrame)
            return false;
        if (!splitNoteAtFrame(leftPart, holeStartFrame,
                              /*addUndoAction=*/false))
            return false;

        Note *left = project->getNoteAtFrame(noteStart);
        Note *middle = project->getNoteAtFrame(holeStartFrame);
        Note *right = project->getNoteAtFrame(holeEndFrame);
        if (left == nullptr || middle == nullptr || right == nullptr ||
            left->getEndFrame() != holeStartFrame ||
            middle->getStartFrame() != holeStartFrame ||
            middle->getEndFrame() != holeEndFrame ||
            right->getStartFrame() != holeEndFrame ||
            right->getEndFrame() != noteEnd)
            return false;
        markGap(*middle);
        prepare(*left);
        prepare(*middle);
        prepare(*right);
        parts = {*left, *middle, *right};
    }

    const int frameCount = project->getAudioData().getNumFrames();
    project->setF0DirtyRange(std::max(0, noteStart - 24),
                             std::min(frameCount, noteEnd + 24));
    project->setModified(true);

    if (undoManager) {
        auto action = std::make_unique<NoteSeparateSpaceAction>(
            project, originalNote, std::move(parts), nullptr);
        undoManager->addAction(std::move(action));
    }

    if (onNoteSplit)
        onNoteSplit();

    return true;
}

bool NoteSplitter::splitNoteAtX(Note* note, float x) {
    if (!note || !coordMapper)
        return false;

    // Convert X coordinate to frame
    float pixelsPerSecond = coordMapper->getPixelsPerSecond();
    double time = x / pixelsPerSecond;
    int frame = static_cast<int>(time * SAMPLE_RATE / HOP_SIZE);

    return splitNoteAtFrame(note, frame);
}

std::pair<Note*, Note*> NoteSplitter::findMergeableNotesAt(float x, float y)
{
    if (!project || !coordMapper)
        return {};

    const auto &chunkRanges = project->getAudioData().segmentChunkRanges;
    const auto getRegionIndex = [&chunkRanges](const Note &note)
    {
        if (chunkRanges.empty())
            return 0;

        const int midpoint = note.getSrcStartFrame() +
                             std::max(0, note.getSrcDurationFrames()) / 2;
        for (size_t i = 0; i < chunkRanges.size(); ++i)
            if (midpoint >= chunkRanges[i].first && midpoint < chunkRanges[i].second)
                return static_cast<int>(i);
        return -1;
    };

    auto &notes = project->getNotes();
    const float pixelsPerSecond = coordMapper->getPixelsPerSecond();
    const float pixelsPerSemitone = coordMapper->getPixelsPerSemitone();
    constexpr float boundaryHitPadding = 5.0f;

    for (size_t i = 0; i < notes.size(); ++i)
    {
        auto &left = notes[i];
        if (left.isRest())
            continue;

        for (size_t j = i + 1; j < notes.size(); ++j)
        {
            auto &right = notes[j];
            if (right.isRest())
                continue;

            // Only expose merge on a true split: the output and source frame
            // ranges must remain continuous across the boundary.
            if (left.getEndFrame() != right.getStartFrame() ||
                left.getSrcEndFrame() != right.getSrcStartFrame() ||
                getRegionIndex(left) < 0 || getRegionIndex(left) != getRegionIndex(right))
                break;

            const float boundaryX = 0.5f * framesToSeconds(
                left.getEndFrame() + right.getStartFrame()) * pixelsPerSecond;
            const float lineTop = std::min(
                coordMapper->midiToY(pianoRollPitch::visibleMidiForModel(
                    project, left.getAdjustedMidiNote())),
                coordMapper->midiToY(pianoRollPitch::visibleMidiForModel(
                    project, right.getAdjustedMidiNote())));
            const float lineBottom = std::max(
                coordMapper->midiToY(pianoRollPitch::visibleMidiForModel(
                    project, left.getAdjustedMidiNote())),
                coordMapper->midiToY(pianoRollPitch::visibleMidiForModel(
                    project, right.getAdjustedMidiNote()))) + pixelsPerSemitone;

            if (std::abs(x - boundaryX) <= boundaryHitPadding &&
                y >= lineTop && y <= lineBottom)
                return {&left, &right};

            break;
        }
    }

    return {};
}

bool NoteSplitter::mergeNotes(Note *first, Note *second)
{
    if (!project || !first || !second || first->isRest() || second->isRest() ||
        first->getEndFrame() != second->getStartFrame() ||
        first->getSrcEndFrame() != second->getSrcStartFrame())
        return false;

    const Note firstNote = *first;
    const Note secondNote = *second;
    Note mergedNote = firstNote;
    mergedNote.setEndFrame(secondNote.getEndFrame());
    mergedNote.setSrcEndFrame(secondNote.getSrcEndFrame());

    // 0.3.12: keep the two OUTER fades and drop the interior ones (the first
    // note's fade-out and the second note's fade-in disappear with the seam).
    mergedNote.setFadeInFrames(firstNote.getFadeInFrames());
    mergedNote.setFadeInCurve(firstNote.getFadeInCurve());
    mergedNote.setFadeOutFrames(secondNote.getFadeOutFrames());
    mergedNote.setFadeOutCurve(secondNote.getFadeOutCurve());

    NoteAmplitude::update(mergedNote, project->getAudioData());

    auto append = [](auto left, const auto &right)
    {
        left.insert(left.end(), right.begin(), right.end());
        return left;
    };
    mergedNote.setF0Values(append(firstNote.getF0Values(), secondNote.getF0Values()));

    // Restore a single pitch center over the merged duration. Each half may
    // have been rebased when it was split, so convert its deviations through
    // the current absolute pitch before expressing them around the new center.
    //
    // D-303: los dos centros que importan son los de AUDIO (visible + offset).
    // Si las dos mitades comparten centro de audio vienen de un corte: base y
    // delta ya son comunes, asi que solo se concatenan (rebasarlos moveria la
    // curva) y la nota unida muestra la media local de la union. Si no lo
    // comparten se mantiene el camino de recalculo/rebase con los centros de
    // audio.
    const float firstAudio =
        firstNote.getAdjustedMidiNote() + firstNote.getRenderCenterOffset();
    const float secondAudio =
        secondNote.getAdjustedMidiNote() + secondNote.getRenderCenterOffset();
    const bool sameCenter = std::abs(firstAudio - secondAudio) <= 1.0e-4f;
    const float mergedPitchCenter =
        calculatePitchCenter(project->getAudioData(), mergedNote.getStartFrame(),
                             mergedNote.getEndFrame(), firstAudio);
    const auto mergeDeviation = [mergedPitchCenter](
                                  const std::vector<float> &firstValues,
                                  float firstCenter,
                                  const std::vector<float> &secondValues,
                                  float secondCenter)
    {
        std::vector<float> values;
        values.reserve(firstValues.size() + secondValues.size());
        for (const auto value : firstValues)
            values.push_back(value + firstCenter - mergedPitchCenter);
        for (const auto value : secondValues)
            values.push_back(value + secondCenter - mergedPitchCenter);
        return values;
    };
    if (sameCenter) {
        // Misma base: concatenar sin rebasar. Los valores ya son relativos al
        // mismo centro de audio.
        mergedNote.setOriginalDeltaPitch(
            append(firstNote.getOriginalDeltaPitch(),
                   secondNote.getOriginalDeltaPitch()));
        mergedNote.setDeltaPitch(
            append(firstNote.getDeltaPitch(), secondNote.getDeltaPitch()));
        if (firstNote.hasBakedDeltaPitch() || secondNote.hasBakedDeltaPitch()) {
            mergedNote.setBakedDeltaPitch(append(
                firstNote.getActiveDeltaPitch(), secondNote.getActiveDeltaPitch()));
        }
    } else {
        mergedNote.setOriginalDeltaPitch(mergeDeviation(
            firstNote.getOriginalDeltaPitch(), firstNote.getOriginalMidiNote(),
            secondNote.getOriginalDeltaPitch(), secondNote.getOriginalMidiNote()));
        mergedNote.setDeltaPitch(mergeDeviation(
            firstNote.getDeltaPitch(), firstAudio,
            secondNote.getDeltaPitch(), secondAudio));
        if (firstNote.hasBakedDeltaPitch() || secondNote.hasBakedDeltaPitch()) {
            const auto& firstActive = firstNote.hasBakedDeltaPitch()
                                          ? firstNote.getBakedDeltaPitch()
                                          : firstNote.getOriginalDeltaPitch();
            const auto& secondActive = secondNote.hasBakedDeltaPitch()
                                           ? secondNote.getBakedDeltaPitch()
                                           : secondNote.getOriginalDeltaPitch();
            mergedNote.setBakedDeltaPitch(mergeDeviation(
                firstActive, firstAudio, secondActive, secondAudio));
        }
    }
    // 0.4.0 (V5): merge the manual pencil layer. Offsets are relative to the
    // render centre, so each half is rebased to the merged centre and the two
    // masks are concatenated. No artificial step is added: the edge ramp of
    // the composition smooths a painted run against its underlying contour.
    if (firstNote.hasPencilFrames() || secondNote.hasPencilFrames())
    {
        auto resamplePitch = [](const std::vector<float>& source, int frames)
        {
            if (frames <= 0)
                return std::vector<float>();
            if (static_cast<int>(source.size()) == frames)
                return source;
            if (source.empty())
                return std::vector<float>(static_cast<size_t>(frames), 0.0f);
            return CurveResampler::resampleLinear(source, frames);
        };
        auto resampleMask = [](const std::vector<std::uint8_t>& source, int frames)
        {
            std::vector<std::uint8_t> mask(static_cast<size_t>(std::max(0, frames)), 0);
            if (source.empty() || frames <= 0)
                return mask;
            const int sourceFrames = static_cast<int>(source.size());
            for (int i = 0; i < frames; ++i)
            {
                const double position =
                    frames > 1 ? static_cast<double>(i) *
                                     static_cast<double>(sourceFrames - 1) /
                                     static_cast<double>(frames - 1)
                               : 0.0;
                const int index = std::clamp(
                    static_cast<int>(std::lround(position)), 0, sourceFrames - 1);
                mask[static_cast<size_t>(i)] = source[static_cast<size_t>(index)];
            }
            return mask;
        };

        const int firstFrames = std::max(0, firstNote.getDurationFrames());
        const int secondFrames = std::max(0, secondNote.getDurationFrames());
        auto firstPitch = resamplePitch(firstNote.getPencilPitch(), firstFrames);
        auto secondPitch = resamplePitch(secondNote.getPencilPitch(), secondFrames);
        auto firstMask = resampleMask(firstNote.getPencilMask(), firstFrames);
        auto secondMask = resampleMask(secondNote.getPencilMask(), secondFrames);
        const float mergedRenderCentre =
            sameCenter ? firstAudio : mergedPitchCenter;
        const float firstRenderCentre = firstNote.getRenderAdjustedMidiNote();
        const float secondRenderCentre = secondNote.getRenderAdjustedMidiNote();
        for (auto& value : firstPitch)
            value += firstRenderCentre - mergedRenderCentre;
        for (auto& value : secondPitch)
            value += secondRenderCentre - mergedRenderCentre;
        firstPitch.insert(firstPitch.end(), secondPitch.begin(), secondPitch.end());
        firstMask.insert(firstMask.end(), secondMask.begin(), secondMask.end());
        mergedNote.setPencil(std::move(firstPitch), std::move(firstMask));
    }

    if (sameCenter) {
        // D-303: la referencia de correccion se conserva ponderando por
        // duracion, porque cada mitad pudo recentrarse en su media local.
        const float firstFrames =
            static_cast<float>(std::max(1, firstNote.getDurationFrames()));
        const float secondFrames =
            static_cast<float>(std::max(1, secondNote.getDurationFrames()));
        const float mergedSource =
            (firstNote.getLastNonMacroMidiNote() * firstFrames +
             secondNote.getLastNonMacroMidiNote() * secondFrames) /
            (firstFrames + secondFrames);
        NotePitch::restore(mergedNote, mergedPitchCenter, mergedSource);
        mergedNote.setRenderCenterOffset(firstAudio - mergedPitchCenter);
        mergedNote.setOriginalMidiNote(firstNote.getOriginalMidiNote());
    } else {
        // Merging is pitch-neutral: keep the first segment's gap between the
        // Correct Pitch reference (the sung pitch) and the pitch.
        NotePitch::restore(mergedNote, mergedPitchCenter,
                           mergedPitchCenter + firstNote.getLastNonMacroMidiNote() -
                               firstNote.getMidiNote());
        mergedNote.setRenderCenterOffset(0.0f);
        mergedNote.setOriginalMidiNote(mergedPitchCenter);
    }
    mergedNote.setPitchOffset(0.0f);
    const bool isDirty = firstNote.isDirty() || secondNote.isDirty();
    const bool isSynthDirty = firstNote.isSynthDirty() || secondNote.isSynthDirty();
    mergedNote.setDirty(isDirty);
    mergedNote.setRenderedEdit(firstNote.hasRenderedEdit() ||
                               secondNote.hasRenderedEdit());
    if (isSynthDirty)
        mergedNote.markSynthDirty();
    else
        mergedNote.setSynthDirty(false);

    *first = mergedNote;
    project->removeNoteByStartFrame(secondNote.getStartFrame());

    if (undoManager)
        undoManager->addAction(std::make_unique<NoteMergeAction>(
            project, firstNote, secondNote, mergedNote, nullptr));

    if (onNoteSplit)
        onNoteSplit();

    return true;
}
