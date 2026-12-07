#include "PitchCurveProcessor.h"
#include "PencilCoverage.h"
#include "../Utils/Core/BasePitchCurve.h"
#include "../Utils/Core/CurveResampler.h"
#include "../Utils/Core/PitchToolOperations.h"
#include "../Utils/Core/AppLogger.h"
#include "../Utils/Core/Constants.h"
#include <algorithm>
#include <cmath>

namespace
{
    inline float safeFreqToMidi(float freq)
    {
        if (freq <= 0.0f)
            return 0.0f;
        return freqToMidi(freq);
    }

    void ensureSizes(AudioData& audioData, int totalFrames)
    {
        if (totalFrames <= 0)
            return;

        if (audioData.basePitch.size() != static_cast<size_t>(totalFrames))
            audioData.basePitch.assign(static_cast<size_t>(totalFrames), 0.0f);
        if (audioData.deltaPitch.size() != static_cast<size_t>(totalFrames))
            audioData.deltaPitch.assign(static_cast<size_t>(totalFrames), 0.0f);
    }

    const std::vector<float>& sourceDeltaFor(const Note& note)
    {
        return note.getActiveDeltaPitch();
    }

    // 0.4.0 (V5): the pencil is a layer ON TOP of the transformed underlying
    // contour. Inside a covered run the target F0 is renderCentre + pencil,
    // which is written back as a delta against the composed base. The first
    // and last three frames of every run ramp softly from/to the underlying
    // curve; outside the runs nothing is touched, so the F0 stays bit
    // identical to a pass without pencil. Frames marked unvoiced keep the
    // underlying value: the pencil never invents voice.
    constexpr int kPencilEdgeRampFrames = 3;

    // 0.4.1 (V3): two sides of the same covered join are one stroke. The ramp
    // at the stroke's own ends stays, but a run that ends exactly at a note
    // boundary whose neighbour continues the covered run must not fade to the
    // underlying transition there.
    // 0.4.4: touching masks are not enough. Two separate strokes can end and
    // start at the same edge at different heights; joining them suppressed both
    // ramps and left a vertical cut (measured 3.000 st in the synthetic case).
    // A join also requires the drawn targets to be continuous across the edge.
    constexpr float kPencilJoinMaxStepSt = 0.35f;

    bool notePencilCoversLeftEdge(const Note& note)
    {
        const auto& mask = note.getPencilMask();
        return !mask.empty() && mask.front() != 0;
    }

    bool notePencilCoversRightEdge(const Note& note)
    {
        const auto& mask = note.getPencilMask();
        return !mask.empty() && mask.back() != 0;
    }

    float pencilDrawnTargetAt(const Note& note, int local)
    {
        const auto& pitch = note.getPencilPitch();
        if (pitch.empty())
            return 0.0f;
        const int index = juce::jlimit(
            0, static_cast<int>(pitch.size()) - 1, local);
        // 0.4.16 (D-463): the gesture stores against the visible adjusted
        // centre (midi + pitchOffset + renderCenterOffset). The layer and the
        // display must read the same centre; using getRenderMidiNote() here
        // shifted the drawn line by -pitchOffset on every moved note.
        return note.getRenderAdjustedMidiNote() +
               pitch[static_cast<size_t>(index)];
    }

    // D-460: the largest step a stroke already had at its own edge. A
    // continuous trace crossing a boundary has a step there of the same order
    // as the steepest one it just made.
    float pencilMaxStep(const Note& note, bool rightEdge, int frames = 4)
    {
        const auto& pitch = note.getPencilPitch();
        const int count = static_cast<int>(pitch.size());
        if (count < 2)
            return 0.0f;
        const int span = std::min(frames, count - 1);
        if (span <= 0)
            return 0.0f;
        float worst = 0.0f;
        if (rightEdge)
            for (int i = count - span; i < count - 1; ++i)
                worst = std::max(worst, std::abs(pitch[static_cast<size_t>(i + 1)] -
                                                 pitch[static_cast<size_t>(i)]));
        else
            for (int i = 0; i < span; ++i)
                worst = std::max(worst, std::abs(pitch[static_cast<size_t>(i + 1)] -
                                                 pitch[static_cast<size_t>(i)]));
        return worst;
    }

    bool pencilTargetsContinuous(const Note& left, const Note& right)
    {
        const auto& leftPitch = left.getPencilPitch();
        const auto& rightPitch = right.getPencilPitch();
        if (leftPitch.empty() || rightPitch.empty())
            return false;
        const float step =
            std::abs(pencilDrawnTargetAt(left,
                                         static_cast<int>(leftPitch.size()) - 1) -
                     pencilDrawnTargetAt(right, 0));
        if (step <= kPencilJoinMaxStepSt)
            return true;
        // A steep but continuous stroke: the edge step is consistent with the
        // steepest step the stroke just made on either side. Cutting a note in
        // two used to break such a stroke in two and move the target up to
        // ~85 c next to the cut.
        const float localStep = std::max(pencilMaxStep(left, true),
                                         pencilMaxStep(right, false));
        return step <= std::max(kPencilJoinMaxStepSt, 1.5f * localStep);
    }

    int noteRegionIndex(const AudioData& audioData, const Note& note)
    {
        if (audioData.segmentChunkRanges.empty())
            return 0;
        const int midpoint =
            note.getSrcStartFrame() + std::max(0, note.getSrcDurationFrames()) / 2;
        for (size_t i = 0; i < audioData.segmentChunkRanges.size(); ++i)
            if (midpoint >= audioData.segmentChunkRanges[i].first &&
                midpoint < audioData.segmentChunkRanges[i].second)
                return static_cast<int>(i);
        return -1;
    }

    bool isPaintablePencilNote(const Note& note)
    {
        return !note.isRest() && !note.isDeleted() && !note.isGap() &&
               !note.isMuted();
    }

    // 0.4.2 (V2.1): one eligibility rule for the interface, the curve and the
    // pencil. A join is paintable when the two notes touch within one frame
    // (the same tolerance the connector uses), belong to the same source
    // region and BOTH pencil masks reach the shared edge. A real gap or a
    // region change cuts it. Each edge is decided on its own: an open end of
    // the note must not cancel a valid join at the other end.
    //
    // 0.4.16 (D-463): the raw voice mask is no longer part of this rule. The
    // gesture already decides coverage with the destination->source acoustic
    // test; once it painted the edge, an unvoiced detector frame on a vowel
    // must not split the stroke back into two ramped runs.
    std::pair<bool, bool> pencilJoinFlags(const Project& project,
                                          const Note& note)
    {
        bool joinedLeft = false;
        bool joinedRight = false;
        if (!isPaintablePencilNote(note))
            return {false, false};
        const auto& audioData = project.getAudioData();
        const int start = note.getStartFrame();
        const int end = note.getEndFrame();
        const int region = noteRegionIndex(audioData, note);

        for (const auto& other : project.getNotes())
        {
            if (&other == &note || !isPaintablePencilNote(other))
                continue;
            if (noteRegionIndex(audioData, other) != region)
                continue;
            if (std::abs(other.getEndFrame() - start) <= 1 &&
                notePencilCoversRightEdge(other) &&
                pencilTargetsContinuous(other, note))
                joinedLeft = true;
            if (std::abs(other.getStartFrame() - end) <= 1 &&
                notePencilCoversLeftEdge(other) &&
                pencilTargetsContinuous(note, other))
                joinedRight = true;
        }
        return {joinedLeft, joinedRight};
    }

    void applyPencilLayer(const Project& project, const Note& note,
                          int startFrame, std::vector<float>& delta,
                          bool joinedLeft = false, bool joinedRight = false)
    {
        const auto& audioData = project.getAudioData();
        if (!note.hasPencilFrames() || delta.empty())
            return;

        const int frames = static_cast<int>(delta.size());
        const auto& sourcePitch = note.getPencilPitch();
        const auto& sourceMask = note.getPencilMask();
        if (sourcePitch.empty() || sourceMask.empty())
            return;

        std::vector<float> pitch;
        if (static_cast<int>(sourcePitch.size()) == frames)
            pitch = sourcePitch;
        else
            pitch = CurveResampler::resampleLinear(sourcePitch, frames);

        std::vector<std::uint8_t> mask(static_cast<size_t>(frames), 0);
        if (static_cast<int>(sourceMask.size()) == frames)
            mask = sourceMask;
        else
        {
            const int sourceFrames = static_cast<int>(sourceMask.size());
            for (int i = 0; i < frames; ++i)
            {
                const double position =
                    frames > 1 ? static_cast<double>(i) *
                                     static_cast<double>(sourceFrames - 1) /
                                     static_cast<double>(frames - 1)
                               : 0.0;
                const int index = juce::jlimit(
                    0, sourceFrames - 1, static_cast<int>(std::lround(position)));
                mask[static_cast<size_t>(i)] = sourceMask[static_cast<size_t>(index)];
            }
        }

        // 0.4.16 (D-463): same visible centre the gesture stored against. The
        // base pitch includes pitchOffset, so using the plain render centre
        // here made the stored delta land a pitchOffset below the drawn line.
        const float renderCentre = note.getRenderAdjustedMidiNote();
        const auto& basePitch = audioData.basePitch;

        auto pencilDeltaAt = [&](int local)
        {
            const int global = startFrame + local;
            if (global < 0 || global >= static_cast<int>(basePitch.size()))
                return delta[static_cast<size_t>(local)];
            // 0.4.16 (D-463): the mask is the gesture's explicit coverage.
            // The raw voice mask used to veto a frame here even after the
            // gesture had painted it, so an unvoiced onset frame could never
            // reach the drawn target. Silence and consonants are excluded by
            // the gesture's acoustic rule, not by this second gate.
            return renderCentre + pitch[static_cast<size_t>(local)] -
                   basePitch[static_cast<size_t>(global)];
        };

        int local = 0;
        while (local < frames)
        {
            if (mask[static_cast<size_t>(local)] == 0)
            {
                ++local;
                continue;
            }
            int runStart = local;
            while (local < frames && mask[static_cast<size_t>(local)] != 0)
                ++local;
            const int runEnd = local; // exclusive
            const int runLength = runEnd - runStart;
            const int ramp = juce::jlimit(1, juce::jmax(1, runLength / 2),
                                          kPencilEdgeRampFrames);
            // A covered run that continues into the adjacent note is interior
            // at that shared edge: no fade to the transition underneath.
            // 0.4.17 (D-464): a run that ends because the next frame is a
            // consonant, a silence or a real gap does not return to the base.
            // The F0 simply stops at the last vowel. The soft ramp is kept
            // only when the neighbouring frame is another paintable vowel
            // (the stroke's own edge, or the D-449 touching-strokes case).
            auto adjacentFrameCoverable = [&](int globalFrame)
            {
                for (const auto& other : project.getNotes())
                {
                    if (!isPaintablePencilNote(other))
                        continue;
                    if (other.containsFrame(globalFrame))
                        return PencilCoverage::frameCoverable(project, other,
                                                              globalFrame);
                }
                return false;
            };
            const bool leftAdjacentCoverable =
                runStart > 0
                    ? adjacentFrameCoverable(startFrame + runStart - 1)
                    : (!joinedLeft &&
                       adjacentFrameCoverable(startFrame - 1));
            const bool rightAdjacentCoverable =
                runEnd < frames
                    ? adjacentFrameCoverable(startFrame + runEnd)
                    : (!joinedRight &&
                       adjacentFrameCoverable(startFrame + frames));
            const bool rampLeft =
                !(joinedLeft && runStart == 0) && leftAdjacentCoverable;
            const bool rampRight =
                !(joinedRight && runEnd == frames) && rightAdjacentCoverable;
            for (int i = runStart; i < runEnd; ++i)
            {
                const int fromLeft = i - runStart;
                const int fromRight = runEnd - 1 - i;
                const int edge = juce::jmin(fromLeft, fromRight);
                float factor = 1.0f;
                const bool onLeftEdge = fromLeft < ramp && rampLeft;
                const bool onRightEdge = fromRight < ramp && rampRight;
                if (onLeftEdge || onRightEdge)
                    factor = 0.5f - 0.5f * std::cos(
                                                juce::MathConstants<float>::pi *
                                                static_cast<float>(edge + 1) /
                                                static_cast<float>(ramp + 1));
                const float underlying = delta[static_cast<size_t>(i)];
                const float pencil = pencilDeltaAt(i);
                delta[static_cast<size_t>(i)] =
                    underlying + (pencil - underlying) * factor;
            }
        }
    }

    // 0.4.1 (V3): the join continuity and boundary glide run after
    // writeNoteDeltas and overwrite the frames around a join. Re-apply the
    // pencil over the same window so the user's trace wins over the transition
    // inside its coverage; erasing its mask reveals the glided transition.
    void applyPencilOverWindow(Project& project, int rangeStart, int rangeEnd)
    {
        auto& audioData = project.getAudioData();
        const int totalFrames = audioData.getNumFrames();
        const int from = juce::jmax(0, rangeStart);
        const int to = juce::jmin(totalFrames, rangeEnd);
        if (totalFrames <= 0 || from >= to)
            return;

        for (auto& note : project.getNotes())
        {
            if (note.isRest() || !note.hasPencilFrames())
                continue;
            const int startFrame = note.getStartFrame();
            const int endFrame = note.getEndFrame();
            if (endFrame <= from || startFrame >= to)
                continue;
            const int frames = endFrame - startFrame;
            if (frames <= 0)
                continue;

            std::vector<float> local(static_cast<size_t>(frames), 0.0f);
            for (int i = 0; i < frames; ++i)
            {
                const int global = startFrame + i;
                if (global >= from && global < to &&
                    global < static_cast<int>(audioData.deltaPitch.size()))
                    local[static_cast<size_t>(i)] =
                        audioData.deltaPitch[static_cast<size_t>(global)];
            }
            const auto flags = pencilJoinFlags(project, note);
            applyPencilLayer(project, note, startFrame, local, flags.first,
                             flags.second);
            for (int i = 0; i < frames; ++i)
            {
                const int global = startFrame + i;
                if (global >= from && global < to &&
                    global < static_cast<int>(audioData.deltaPitch.size()))
                    audioData.deltaPitch[static_cast<size_t>(global)] =
                        local[static_cast<size_t>(i)];
            }
        }
    }

    PitchToolOperations::AdjacentNoteContext buildAdjacentContext(
        const std::vector<Note>& allNotes, const Note& targetNote)
    {
        PitchToolOperations::AdjacentNoteContext ctx;

        const Note* prevNote = nullptr;
        int prevNoteEndFrame = -1;
        for (const auto& candidate : allNotes) {
            if (&candidate == &targetNote || candidate.isRest())
                continue;
            const int candidateEnd = candidate.getEndFrame();
            if (candidateEnd <= targetNote.getStartFrame() && candidateEnd > prevNoteEndFrame) {
                prevNote = &candidate;
                prevNoteEndFrame = candidateEnd;
            }
        }

        const Note* nextNote = nullptr;
        int nextNoteStartFrame = std::numeric_limits<int>::max();
        for (const auto& candidate : allNotes) {
            if (&candidate == &targetNote || candidate.isRest())
                continue;
            const int candidateStart = candidate.getStartFrame();
            if (candidateStart >= targetNote.getEndFrame() && candidateStart < nextNoteStartFrame) {
                nextNote = &candidate;
                nextNoteStartFrame = candidateStart;
            }
        }

        if (prevNote) {
            const auto& prevDelta = sourceDeltaFor(*prevNote);
            if (!prevDelta.empty()) {
                ctx.hasLeft = true;
                ctx.leftBoundaryDelta = prevDelta.back();
            }
        }
        if (nextNote) {
            const auto& nextDelta = sourceDeltaFor(*nextNote);
            if (!nextDelta.empty()) {
                ctx.hasRight = true;
                ctx.rightBoundaryDelta = nextDelta.front();
            }
        }

        return ctx;
    }

    std::vector<BasePitchCurve::NoteSegment> collectNoteSegments(const std::vector<Note>& notes)
    {
        std::vector<BasePitchCurve::NoteSegment> segments;
        segments.reserve(notes.size());

        for (const auto& note : notes)
        {
            if (note.isRest())
                continue;

            BasePitchCurve::NoteSegment seg;
            seg.startFrame = note.getStartFrame();
            seg.endFrame = note.getEndFrame();
            // D-303: la base sale del centro de RENDER (visible + offset), que
            // es el que el motor siempre uso. Una nota cortada tiene un centro
            // visible nuevo (la media local) y conserva el de audio original.
            const float audioCenter = note.getMidiNote() + note.getPitchOffset() +
                                      note.getRenderCenterOffset();
            // Base pitch already includes per-note offset. D-308: the base is
            // the render centre itself; tilt (general and fines) lives only in
            // the delta, anchored at this centre, so the body never moves.
            seg.midiNote = audioCenter;
            // D-182: how far this note was moved from where it was sung.
            seg.shiftSemitones = audioCenter - note.getOriginalMidiNote();
            segments.push_back(seg);
        }

        // Ensure segments are sorted by start frame for stable generation
        std::sort(segments.begin(), segments.end(),
                  [](const auto& a, const auto& b) { return a.startFrame < b.startFrame; });
        return segments;
    }

    // D-182: the jump the user hears when a melody is inverted is born in the
    // target curve, not in the engine. The base pitch is a smoothed step and
    // the stored delta is relative to the *original* base; moving one side of
    // a boundary leaves the other side's delta carrying the old 80 ms step,
    // so widening the base alone only removes part of it. The fix smooths the
    // shift itself (target - source), which is the quantity an edit changes,
    // and then writes it back into the global delta. The source contour is not
    // touched: target = source + smooth(shift), which is the same model as the
    // core's buildPitchCurve() and preserves D-053.
    // Chosen by measurement (D-182): 0.24 s removed 49 % of the boundary
    // step but left one extra detector hit at the 6477 frontier; 0.36 s is
    // the next measured value and is compared in the same run.
    constexpr double kEditedBoundaryGlideSec = 0.36;
    // 60 cents: below that the difference is intonation, not the edit the
    // user made. It keeps boundaries like +12/+46 and +6/-48 cents out of the
    // glide; the measured 54-cent boundary was the only one that got worse.
    constexpr float kEditedBoundaryMinShiftDeltaSemitones = 0.60f;

    // D-189: the D-182 glide is NOT adopted (negative listening, 2026-11-06),
    // so it must be off by default. It stays in the code behind this switch;
    // the tests enable it explicitly to attribute behaviour.
    bool gEditedBoundaryGlideEnabled = false;
    // A gap is an onset, not a legato note frontier. The source contour there
    // is the singer's attack and must not be smoothed away (D-053); only
    // contiguous notes get the glide.
    constexpr int kEditedBoundaryMaxGapFrames = 1;

    std::vector<int> collectEditedBoundaryFrames(const std::vector<Note>& notes)
    {
        std::vector<const Note*> ordered;
        ordered.reserve(notes.size());
        for (const auto& note : notes)
            if (!note.isRest())
                ordered.push_back(&note);
        std::sort(ordered.begin(), ordered.end(),
                  [](const Note* a, const Note* b) {
                      if (a->getStartFrame() != b->getStartFrame())
                          return a->getStartFrame() < b->getStartFrame();
                      return a->getEndFrame() < b->getEndFrame();
                  });

        std::vector<int> boundaries;
        for (size_t i = 1; i < ordered.size(); ++i)
        {
            const int gap = ordered[i]->getStartFrame() -
                            ordered[i - 1]->getEndFrame();
            if (gap > kEditedBoundaryMaxGapFrames)
                continue;
            // D-303: the shift is measured between the two render centers, not
            // the visible ones: a cut note's half carries its own visible
            // center but the same audio center as the original.
            const float left = ordered[i - 1]->getMidiNote() +
                               ordered[i - 1]->getPitchOffset() +
                               ordered[i - 1]->getRenderCenterOffset() -
                               ordered[i - 1]->getOriginalMidiNote();
            const float right = ordered[i]->getMidiNote() +
                                ordered[i]->getPitchOffset() +
                                ordered[i]->getRenderCenterOffset() -
                                ordered[i]->getOriginalMidiNote();
            const bool anyEdited =
                std::abs(left) > 0.001f || std::abs(right) > 0.001f;
            if (anyEdited &&
                std::abs(right - left) >=
                    kEditedBoundaryMinShiftDeltaSemitones)
                boundaries.push_back(
                    (ordered[i - 1]->getEndFrame() +
                     ordered[i]->getStartFrame()) / 2);
        }
        return boundaries;
    }

    // D-205: the base is smoothed (80 ms cosine) but the delta is composed note
    // by note, so two adjacent notes whose stored deltas do not meet leave a
    // step in the composed f0. Replace that step with the same cosine ramp
    // centred on the join. Only joins with an audible delta step are touched
    // (D-182 uses the same 60-cent criterion), so a continuous analysis delta
    // stays bit-identical and the D-182 glide is not modified.
    constexpr double kDeltaJoinWindowSec = 0.080;
    constexpr float kDeltaJoinMinStepCents = 60.0f;
    // D-223/D-224: share of the D-221 ramp over the D-205 baseline. Melodyne
    // exposes one control (a duration) and keeps the mix internal; the value
    // lives in the header so the regression test reads the same number.

    // D-225: one legato union of the canonical layout. The windows are fixed
    // by the union itself (the two note lengths and the left note's
    // transitionOutMs); no other union, and no rebuild range, can change them.
    struct DeltaJoin
    {
        int boundary = 0;
        int transitionMs = 0;
        // 0.3.0 (V5): share of the ramp that replaces the baseline. 0.50 is the
        // legacy law (saved projects, no key); new transitions carry 0.55.
        float mix = 0.50f;
        bool oldAudible = false;
        float step = 0.0f;
        // D-205 baseline: fixed 80 ms cosine around the boundary.
        int pass1First = 0;
        int pass1Last = 0;
        // D-221/D-223 user transition: half on each side of the boundary.
        int half = 0;
        int first = 0;
        int last = 0;

        int windowFirst() const
        {
            return transitionMs > 0 ? std::min(pass1First, first) : pass1First;
        }
        int windowLast() const
        {
            return transitionMs > 0 ? std::max(pass1Last, last) : pass1Last;
        }
    };

    std::vector<const Note*> collectOrderedNotes(const Project& project)
    {
        std::vector<const Note*> ordered;
        ordered.reserve(project.getNotes().size());
        for (const auto& note : project.getNotes())
            if (!note.isRest())
                ordered.push_back(&note);
        std::sort(ordered.begin(), ordered.end(),
                  [](const Note* a, const Note* b) {
                      if (a->getStartFrame() != b->getStartFrame())
                          return a->getStartFrame() < b->getStartFrame();
                      return a->getEndFrame() < b->getEndFrame();
                  });
        return ordered;
    }

    int deltaJoinBaseHalf(double hopSec)
    {
        return std::max(
            1, static_cast<int>(std::lround(0.5 * kDeltaJoinWindowSec / hopSec)));
    }

    // D-225: the canonical join layout. Note lengths and the left note's
    // transition define the window:
    //   userHalf = round(0.5 * transitionOutMs / hop)
    //   noteHalf = max(1, floor(min(lenLeft, lenRight) / 2))
    //   half     = min(userHalf, noteHalf)
    // Each side stops at half the shorter note, so the whole window never
    // passes that note's midpoint from the boundary and two contiguous unions
    // can touch at the midpoint but never overlap. `step` and `oldAudible` are
    // sampled from the delta as it is when the layout is built (before pass 1).
    std::vector<DeltaJoin> buildDeltaJoins(
        const std::vector<const Note*>& ordered,
        const std::vector<float>& deltaPitch, int totalFrames, double hopSec)
    {
        std::vector<DeltaJoin> joins;
        const int baseHalf = deltaJoinBaseHalf(hopSec);
        for (size_t i = 1; i < ordered.size(); ++i)
        {
            // 0.4.2 (V2.1): the same ±1 contact the connector and the pencil
            // accept. A real gap is an onset, not a legato join (D-053).
            if (std::abs(ordered[i]->getStartFrame() -
                         ordered[i - 1]->getEndFrame()) > 1)
                continue;
            const int boundary = ordered[i]->getStartFrame();
            if (boundary <= 0 || boundary >= totalFrames)
                continue;

            DeltaJoin join;
            join.boundary = boundary;
            join.transitionMs = ordered[i - 1]->getTransitionOutMs();
            join.mix = ordered[i - 1]->effectiveTransitionMix();
            join.step =
                deltaPitch[static_cast<size_t>(boundary)] -
                deltaPitch[static_cast<size_t>(boundary - 1)];
            join.oldAudible =
                std::abs(join.step) * 100.0f >= kDeltaJoinMinStepCents;
            join.pass1First = std::max(0, boundary - baseHalf);
            join.pass1Last = std::min(totalFrames - 1, boundary + baseHalf);

            if (join.transitionMs > 0)
            {
                const int lenLeft =
                    ordered[i - 1]->getEndFrame() - ordered[i - 1]->getStartFrame();
                const int lenRight = ordered[i]->getEndFrame() - boundary;
                const int userHalf = std::max(
                    1, static_cast<int>(std::lround(
                           0.5 * (static_cast<double>(join.transitionMs) / 1000.0) /
                           hopSec)));
                const int noteHalf =
                    std::max(1, std::min(lenLeft, lenRight) / 2);
                join.half = std::min(userHalf, noteHalf);
                join.first = std::max(0, boundary - join.half);
                join.last = std::min(totalFrames - 1, boundary + join.half);
            }
            joins.push_back(join);
        }
        return joins;
    }

    // D-225: the partial rebuild computes only the joins the global rebuild
    // computes, so its window must contain every join window that crosses it.
    // 0.4.3 (V2): the expansion is NOT clamped to the padded range. A join
    // window that crosses the window edge (e.g. a 350 ms transition starting
    // after the padded end) must be contained whole; otherwise the partial
    // rebuild skips it while it still zeroed part of its window, and the
    // preview diverges from the full rebuild. The hard bounds are the audio.
    void expandRangeForJoins(const std::vector<DeltaJoin>& joins, int lo, int hi,
                             int& start, int& end)
    {
        bool changed = true;
        while (changed)
        {
            changed = false;
            for (const auto& join : joins)
            {
                const int first = join.windowFirst();
                const int last = join.windowLast();
                if (last < start || first >= end)
                    continue;
                if (first < start)
                {
                    const int next = std::max(lo, first);
                    if (next < start)
                    {
                        start = next;
                        changed = true;
                    }
                }
                if (last + 1 > end)
                {
                    const int next = std::min(hi, last + 1);
                    if (next > end)
                    {
                        end = next;
                        changed = true;
                    }
                }
            }
        }
    }

    bool joinWindowInside(const DeltaJoin& join, int rangeStart, int rangeEnd)
    {
        return join.windowFirst() >= rangeStart && join.windowLast() < rangeEnd;
    }

    void applyDeltaJoinContinuity(Project& project, int totalFrames,
                                  int rangeStart = 0, int rangeEnd = -1)
    {
        auto& audioData = project.getAudioData();
        if (totalFrames <= 0 ||
            static_cast<int>(audioData.deltaPitch.size()) < totalFrames ||
            // D-222 pass 2 reads basePitch as well; guard it so a partially
            // built curve can never be indexed out of bounds.
            static_cast<int>(audioData.basePitch.size()) < totalFrames)
            return;

        if (rangeEnd < 0 || rangeEnd > totalFrames)
            rangeEnd = totalFrames;
        if (rangeStart < 0)
            rangeStart = 0;

        const double hopSec =
            static_cast<double>(HOP_SIZE) /
            static_cast<double>(std::max(1, audioData.sampleRate));
        const auto ordered = collectOrderedNotes(project);
        const auto joins =
            buildDeltaJoins(ordered, audioData.deltaPitch, totalFrames, hopSec);
        if (joins.empty())
            return;

        // D-222 pass 1: the current join smoothing (80 ms cosine, only for
        // audible delta steps). This is exactly what the product did before
        // the user transition and is the baseline the blend mixes against.
        for (const auto& join : joins)
        {
            if (!join.oldAudible ||
                !joinWindowInside(join, rangeStart, rangeEnd))
                continue;
            const int halfFrames = deltaJoinBaseHalf(hopSec);
            const int first = join.pass1First;
            const int last = join.pass1Last;
            const double span = static_cast<double>(2 * halfFrames);
            for (int frame = first; frame <= last; ++frame)
            {
                const double t = std::clamp(
                    static_cast<double>(frame - (join.boundary - halfFrames)) / span,
                    0.0, 1.0);
                const double w = 0.5 * (1.0 - std::cos(M_PI * t));
                auto& value = audioData.deltaPitch[static_cast<size_t>(frame)];
                if (frame < join.boundary)
                    value += static_cast<float>(join.step * w);
                else
                    value -= static_cast<float>(join.step * (1.0 - w));
            }
        }

        // D-222/D-223 pass 2: blend the requested smoothstep with the baseline
        // using the fixed engine share.
        // The ramp endpoints are the baseline values at the window edges, so
        // the curve is continuous for every blend and the blend never moves
        // those edges. alpha = 0 leaves the baseline untouched (pass 1),
        // alpha = 1 replaces the window with the v3 ramp.
        for (const auto& join : joins)
        {
            if (join.transitionMs <= 0 ||
                !joinWindowInside(join, rangeStart, rangeEnd))
                continue;
            const int first = join.first;
            const int last = join.last;
            if (first >= last)
                continue;
            const float fromTarget =
                audioData.basePitch[static_cast<size_t>(first)] +
                audioData.deltaPitch[static_cast<size_t>(first)];
            const float toTarget =
                audioData.basePitch[static_cast<size_t>(last)] +
                audioData.deltaPitch[static_cast<size_t>(last)];
            if (fromTarget <= 0.0f || toTarget <= 0.0f)
                continue;
            const double span = static_cast<double>(last - first);
            const float alpha = join.mix;
            for (int frame = first; frame <= last; ++frame)
            {
                const double t = std::clamp(
                    static_cast<double>(frame - first) / span, 0.0, 1.0);
                const double s = t * t * (3.0 - 2.0 * t); // smoothstep
                const float base =
                    audioData.basePitch[static_cast<size_t>(frame)];
                if (base <= 0.0f)
                    continue;
                const float baseline =
                    base + audioData.deltaPitch[static_cast<size_t>(frame)];
                const float ramp =
                    fromTarget +
                    static_cast<float>(toTarget - fromTarget) * static_cast<float>(s);
                const float target = baseline + alpha * (ramp - baseline);
                audioData.deltaPitch[static_cast<size_t>(frame)] = target - base;
            }
        }
    }

    // D-225: frames covered by a user transition. The D-182 glide must not
    // overwrite them (the user's transition wins).
    std::vector<uint8_t> transitionWindowMask(const Project& project,
                                              int totalFrames)
    {
        std::vector<uint8_t> mask(static_cast<size_t>(std::max(0, totalFrames)), 0);
        const auto& audioData = project.getAudioData();
        if (totalFrames <= 0 ||
            static_cast<int>(audioData.deltaPitch.size()) < totalFrames)
            return mask;
        const double hopSec =
            static_cast<double>(HOP_SIZE) /
            static_cast<double>(std::max(1, audioData.sampleRate));
        const auto ordered = collectOrderedNotes(project);
        const auto joins =
            buildDeltaJoins(ordered, audioData.deltaPitch, totalFrames, hopSec);
        for (const auto& join : joins)
        {
            if (join.transitionMs <= 0 || join.last <= join.first)
                continue;
            for (int frame = join.first; frame <= join.last; ++frame)
                mask[static_cast<size_t>(frame)] = 1;
        }
        return mask;
    }

    // D-189: rangeStart/rangeEnd limit which boundaries are re-smoothed. The
    // partial rebuild paths pass their padded window so a preview never
    // re-smooths the whole project, which made the drag path-dependent.
    void applyEditedBoundaryGlide(Project& project, int totalFrames,
                                  int rangeStart = 0, int rangeEnd = -1)
    {
        if (!gEditedBoundaryGlideEnabled)
            return;
        auto& audioData = project.getAudioData();
        if (totalFrames <= 0 ||
            static_cast<int>(audioData.basePitch.size()) < totalFrames ||
            static_cast<int>(audioData.deltaPitch.size()) < totalFrames ||
            static_cast<int>(audioData.denseF0.size()) < totalFrames)
            return;

        auto boundaries = collectEditedBoundaryFrames(project.getNotes());
        if (rangeEnd >= 0)
            boundaries.erase(
                std::remove_if(boundaries.begin(), boundaries.end(),
                               [rangeStart, rangeEnd](int boundary) {
                                   return boundary < rangeStart ||
                                          boundary >= rangeEnd;
                               }),
                boundaries.end());
        if (boundaries.empty())
            return;

        const double hopSec =
            static_cast<double>(HOP_SIZE) /
            static_cast<double>(std::max(1, audioData.sampleRate));
        const int halfFrames = std::max(
            1, static_cast<int>(std::lround(0.5 * kEditedBoundaryGlideSec /
                                            hopSec)));

        std::vector<float> shift(static_cast<size_t>(totalFrames), 0.0f);
        std::vector<uint8_t> valid(static_cast<size_t>(totalFrames), 0);
        for (int frame = 0; frame < totalFrames; ++frame)
        {
            const float sourceHz = audioData.denseF0[static_cast<size_t>(frame)];
            const float base = audioData.basePitch[static_cast<size_t>(frame)];
            if (sourceHz <= 0.0f || base <= 0.0f)
                continue;
            const float target =
                base + audioData.deltaPitch[static_cast<size_t>(frame)];
            shift[static_cast<size_t>(frame)] = target - freqToMidi(sourceHz);
            valid[static_cast<size_t>(frame)] = 1;
        }

        // Cosine kernel over the glide width.
        std::vector<double> kernel(static_cast<size_t>(2 * halfFrames + 1), 0.0);
        double kernelSum = 0.0;
        for (int j = -halfFrames; j <= halfFrames; ++j)
        {
            const double x =
                M_PI * static_cast<double>(j) /
                static_cast<double>(halfFrames + 1);
            const double w = 0.5 * (1.0 + std::cos(x));
            kernel[static_cast<size_t>(j + halfFrames)] = w;
            kernelSum += w;
        }
        if (kernelSum <= 0.0)
            return;
        for (auto& w : kernel)
            w /= kernelSum;

        // Wide shift at every frame, then blend it in only around boundaries
        // where an edit changed the shift.
        std::vector<float> wide(static_cast<size_t>(totalFrames), 0.0f);
        for (int frame = 0; frame < totalFrames; ++frame)
        {
            if (!valid[static_cast<size_t>(frame)])
                continue;
            double acc = 0.0;
            double weight = 0.0;
            for (int j = -halfFrames; j <= halfFrames; ++j)
            {
                const int idx = std::clamp(frame + j, 0, totalFrames - 1);
                if (!valid[static_cast<size_t>(idx)])
                    continue;
                const double w = kernel[static_cast<size_t>(j + halfFrames)];
                acc += shift[static_cast<size_t>(idx)] * w;
                weight += w;
            }
            if (weight > 0.0)
                wide[static_cast<size_t>(frame)] =
                    static_cast<float>(acc / weight);
        }

        std::vector<float> blend(static_cast<size_t>(totalFrames), 0.0f);
        for (const int boundary : boundaries)
        {
            const int first = std::max(0, boundary - halfFrames);
            const int last = std::min(totalFrames - 1, boundary + halfFrames);
            for (int frame = first; frame <= last; ++frame)
            {
                const double distance =
                    std::fabs(static_cast<double>(frame - boundary)) /
                    static_cast<double>(halfFrames);
                const float w = static_cast<float>(
                    0.5 * (1.0 + std::cos(
                                     M_PI * std::min(1.0, distance))));
                blend[static_cast<size_t>(frame)] =
                    std::max(blend[static_cast<size_t>(frame)], w);
            }
        }

        // D-225: the user's transition wins over the D-182 glide; do not
        // overwrite frames covered by an active transition window.
        const auto transitionMask = transitionWindowMask(project, totalFrames);
        for (int frame = 0; frame < totalFrames; ++frame)
        {
            const float w = blend[static_cast<size_t>(frame)];
            if (w <= 0.0f || !valid[static_cast<size_t>(frame)])
                continue;
            if (frame < static_cast<int>(transitionMask.size()) &&
                transitionMask[static_cast<size_t>(frame)] != 0)
                continue;
            const float sourceMidi =
                freqToMidi(audioData.denseF0[static_cast<size_t>(frame)]);
            const float smoothed =
                shift[static_cast<size_t>(frame)] +
                w * (wide[static_cast<size_t>(frame)] -
                     shift[static_cast<size_t>(frame)]);
            const float target = sourceMidi + smoothed;
            audioData.deltaPitch[static_cast<size_t>(frame)] =
                target - audioData.basePitch[static_cast<size_t>(frame)];
        }
    }
} // namespace

namespace PitchCurveProcessor
{
    std::vector<float> interpolateWithUvMask(const std::vector<float>& pitchHz,
                                             const std::vector<bool>& uvMask)
    {
        if (pitchHz.empty())
            return {};

        const int n = static_cast<int>(pitchHz.size());
        std::vector<float> dense(pitchHz);

        auto isVoicedFrame = [&](int i) -> bool {
            if (i < 0 || i >= n)
                return false;

            const bool hasPitch = pitchHz[static_cast<size_t>(i)] > 0.0f;
            if (!hasPitch)
                return false;

            // If uvMask is provided, respect it (out-of-range treated as unvoiced).
            // If uvMask is missing, fall back to pitch presence.
            if (!uvMask.empty())
                return i < static_cast<int>(uvMask.size()) && uvMask[static_cast<size_t>(i)];
            return true;
        };

        int nextVoiced = -1;
        auto findNext = [&](int idx) -> int {
            for (int i = idx; i < n; ++i)
            {
                if (isVoicedFrame(i))
                    return i;
            }
            return -1;
        };

        int lastVoiced = -1;
        nextVoiced = findNext(0);

        for (int i = 0; i < n; ++i)
        {
            const bool voiced = isVoicedFrame(i);
            if (voiced)
            {
                lastVoiced = i;
                if (i == nextVoiced)
                    nextVoiced = findNext(i + 1);
                continue;
            }

            // Update next voiced lazily
            if (nextVoiced != -1 && nextVoiced < i)
                nextVoiced = findNext(i + 1);

            float prevVal = (lastVoiced >= 0) ? dense[static_cast<size_t>(lastVoiced)] : 0.0f;
            float nextVal = (nextVoiced >= 0) ? dense[static_cast<size_t>(nextVoiced)] : 0.0f;

            if (prevVal <= 0.0f && nextVal <= 0.0f)
            {
                dense[static_cast<size_t>(i)] = 0.0f;
                continue;
            }

            if (prevVal <= 0.0f)
            {
                dense[static_cast<size_t>(i)] = nextVal;
                continue;
            }
            if (nextVal <= 0.0f)
            {
                dense[static_cast<size_t>(i)] = prevVal;
                continue;
            }

            const float t = (nextVoiced > i) ? static_cast<float>(i - lastVoiced) /
                                               static_cast<float>(nextVoiced - lastVoiced)
                                             : 0.0f;
            const float logA = std::log(prevVal);
            const float logB = std::log(nextVal);
            dense[static_cast<size_t>(i)] = std::exp(logA * (1.0f - t) + logB * t);
        }

        return dense;
    }

    void rebuildCurvesFromSource(Project& project,
                                 const std::vector<float>& sourcePitchHz)
    {
        auto& audioData = project.getAudioData();
        const int totalFrames = static_cast<int>(sourcePitchHz.size());
        ensureSizes(audioData, totalFrames);

        // Ensure delta is built from a dense F0 source that includes UV
        // head/tail fill (same behavior expectation as F0 interpolation).
        std::vector<float> denseSource = sourcePitchHz;
        if (!audioData.voicedMask.empty() &&
            audioData.voicedMask.size() == sourcePitchHz.size())
        {
            denseSource = interpolateWithUvMask(sourcePitchHz, audioData.voicedMask);
        }

        auto segments = collectNoteSegments(project.getNotes());
        if (!segments.empty())
        {
            audioData.basePitch = BasePitchCurve::generateForNotes(segments, totalFrames);
        }

        if (audioData.basePitch.size() != static_cast<size_t>(totalFrames))
        {
            // Fallback: derive base from source pitch directly
            audioData.basePitch.assign(static_cast<size_t>(totalFrames), 0.0f);
            for (int i = 0; i < totalFrames; ++i)
                audioData.basePitch[static_cast<size_t>(i)] = safeFreqToMidi(denseSource[i]);
        }

        // Dense delta: midi(source) - base
        audioData.deltaPitch.assign(static_cast<size_t>(totalFrames), 0.0f);
        for (int i = 0; i < totalFrames; ++i)
        {
            const float base = audioData.basePitch[static_cast<size_t>(i)];
            const float midi = safeFreqToMidi(denseSource[i]);
            audioData.deltaPitch[static_cast<size_t>(i)] = midi - base;
        }

        // Initialize originalDeltaPitch in each note from computed deltaPitch
        // This preserves the pristine pitch curve for non-destructive transformations
        for (auto& note : project.getNotes())
        {
            if (note.isRest()) continue;

            const int startFrame = note.getStartFrame();
            const int endFrame = note.getEndFrame();
            const int numFrames = endFrame - startFrame;

            if (numFrames <= 0) continue;

            std::vector<float> origDelta(static_cast<size_t>(numFrames));
            for (int i = 0; i < numFrames; ++i)
            {
                const int globalIdx = startFrame + i;
                if (globalIdx >= 0 && globalIdx < totalFrames)
                    origDelta[static_cast<size_t>(i)] = audioData.deltaPitch[static_cast<size_t>(globalIdx)];
            }
            note.setOriginalDeltaPitch(std::move(origDelta));
        }

        // 0.4.0 (V5): a project loaded without its dense curves can still own
        // a manual trace. Compose it over the freshly rebuilt delta with the
        // same layer used by every other reconstruction path.
        for (auto& note : project.getNotes())
        {
            if (note.isRest() || !note.hasPencilFrames())
                continue;
            const int startFrame = note.getStartFrame();
            const int numFrames = note.getEndFrame() - startFrame;
            if (numFrames <= 0)
                continue;
            std::vector<float> local(static_cast<size_t>(numFrames), 0.0f);
            for (int i = 0; i < numFrames; ++i)
            {
                const int globalIdx = startFrame + i;
                if (globalIdx >= 0 && globalIdx < totalFrames)
                    local[static_cast<size_t>(i)] =
                        audioData.deltaPitch[static_cast<size_t>(globalIdx)];
            }
            const auto flags = pencilJoinFlags(project, note);
            applyPencilLayer(project, note, startFrame, local, flags.first,
                             flags.second);
            for (int i = 0; i < numFrames; ++i)
            {
                const int globalIdx = startFrame + i;
                if (globalIdx >= 0 && globalIdx < totalFrames)
                    audioData.deltaPitch[static_cast<size_t>(globalIdx)] =
                        local[static_cast<size_t>(i)];
            }
        }

        // D-205 is not applied here: this is the detection/initial-load path
        // and the unedited analysis curve stays bit-identical. The join
        // smoother runs when an edit rebuilds the target (rebuildBaseFromNotes
        // and the preview paths).

        // Cache base F0 (Hz) for backwards compatibility
        audioData.baseF0.resize(static_cast<size_t>(totalFrames));
        for (int i = 0; i < totalFrames; ++i)
            audioData.baseF0[static_cast<size_t>(i)] = midiToFreq(audioData.basePitch[static_cast<size_t>(i)]);

        composeF0InPlace(project, /*applyUvMask=*/false);
    }

    std::vector<float> getDriftPreviewResponse(const Project& project, const Note& note)
    {
        const int frames = note.getEndFrame() - note.getStartFrame();
        if (frames <= 0 || sourceDeltaFor(note).empty()) return {};
        auto source = CurveResampler::resampleLinear(sourceDeltaFor(note), frames);
        const auto context = buildAdjacentContext(project.getNotes(), note);
        auto zero = PitchToolOperations::applyAllTransformations(source,
            note.getTilt(), note.getTiltFineLeft(), note.getTiltFineRight(),
            note.getVibrato(), note.getSmoothLeftFrames(),
            note.getSmoothRightFrames(), context, 0.0f);
        auto one = PitchToolOperations::applyAllTransformations(source,
            note.getTilt(), note.getTiltFineLeft(), note.getTiltFineRight(),
            note.getVibrato(), note.getSmoothLeftFrames(),
            note.getSmoothRightFrames(), context, 1.0f);
        for (size_t i = 0; i < one.size(); ++i)
            one[i] = (one[i] - zero[i]) * note.getDeltaScale();
        return one;
    }

    // D-225: write each note's transformed delta into [rangeStart, rangeEnd)
    // only. The global rebuild passes the whole file; the partial rebuilds pass
    // their expanded window, so a note that merely overlaps the window is not
    // rewritten outside it.
    namespace
    {
        void writeNoteDeltas(Project& project, int totalFrames, int rangeStart,
                             int rangeEnd)
        {
            auto& audioData = project.getAudioData();
            const auto& allNotes = project.getNotes();
            for (const auto& note : allNotes)
            {
                if (note.isRest())
                    continue;

                // A committed baked contour overrides the immutable analysis
                // contour. Legacy projects may only have deltaPitch.
                const auto& rawSourceData = sourceDeltaFor(note);
                if (rawSourceData.empty())
                    continue;

                const int startFrame = note.getStartFrame();
                const int endFrame = note.getEndFrame();
                const int numFrames = endFrame - startFrame;
                if (numFrames <= 0)
                    continue;

                // Resample stored delta to match the current output frame count.
                std::vector<float> resampledBuf;
                const std::vector<float>* sourceDataPtr = &rawSourceData;
                if (static_cast<int>(rawSourceData.size()) != numFrames)
                {
                    resampledBuf =
                        CurveResampler::resampleLinear(rawSourceData, numFrames);
                    sourceDataPtr = &resampledBuf;
                }
                const auto& sourceData = *sourceDataPtr;

                auto adjacentContext = buildAdjacentContext(allNotes, note);

                std::vector<float> transformedDelta =
                    PitchToolOperations::applyAllTransformations(
                        sourceData, note.getTilt(), note.getTiltFineLeft(),
                        note.getTiltFineRight(), note.getVibrato(),
                        note.getSmoothLeftFrames(),
                        note.getSmoothRightFrames(), adjacentContext,
                        note.getPitchDrift());

                const float dScale = note.getDeltaScale();
                const float dOffset = note.getDeltaOffset();
                if (std::abs(dScale - 1.0f) > 0.0001f ||
                    std::abs(dOffset) > 0.0001f)
                {
                    for (auto& v : transformedDelta)
                        v = v * dScale + dOffset;
                }

                // 0.4.2 (V2.1): the pencil is not applied here. The underlying
                // transition (join continuity and boundary glide) is computed
                // first and the pencil layer is applied once at the end, over
                // the rebuilt window; applying it twice double-ramped its edges
                // and changed the target between preview and commit.
                for (int i = 0;
                     i < numFrames && i < static_cast<int>(transformedDelta.size());
                     ++i)
                {
                    const int globalIdx = startFrame + i;
                    if (globalIdx < 0 || globalIdx >= totalFrames)
                        continue;
                    if (globalIdx < rangeStart || globalIdx >= rangeEnd)
                        continue;
                    audioData.deltaPitch[static_cast<size_t>(globalIdx)] =
                        transformedDelta[static_cast<size_t>(i)];
                }
            }
        }
    } // namespace

    void rebuildBaseFromNotes(Project& project)
    {
        auto& audioData = project.getAudioData();
        const int totalFrames = audioData.getNumFrames();
        ensureSizes(audioData, totalFrames);

        auto segments = collectNoteSegments(project.getNotes());
        if (!segments.empty())
        {
            audioData.basePitch = BasePitchCurve::generateForNotes(segments, totalFrames);
        }

        if (audioData.basePitch.size() != static_cast<size_t>(totalFrames))
        {
            audioData.basePitch.assign(static_cast<size_t>(totalFrames), 0.0f);
        }

        // CRITICAL: Rebuild deltaPitch from Note objects NON-DESTRUCTIVELY
        // Clear global deltaPitch first
        audioData.deltaPitch.assign(static_cast<size_t>(totalFrames), 0.0f);

        // Composite each note's deltaPitch curve (WITH transformations applied)
        // into audioData.deltaPitch.
        writeNoteDeltas(project, totalFrames, 0, totalFrames);

        // D-205: make the composed delta continuous at contiguous joins.
        applyDeltaJoinContinuity(project, totalFrames);

        // D-182: smooth the edited note boundaries before caching F0.
        applyEditedBoundaryGlide(project, totalFrames);
        // 0.4.1 (V3): the pencil wins over the glide/transition inside its run.
        applyPencilOverWindow(project, 0, totalFrames);

        // Update cached baseF0
        audioData.baseF0.resize(static_cast<size_t>(totalFrames));
        for (int i = 0; i < totalFrames; ++i)
            audioData.baseF0[static_cast<size_t>(i)] = midiToFreq(audioData.basePitch[static_cast<size_t>(i)]);

        composeF0InPlace(project, /*applyUvMask=*/false);
    }

    void rebuildBaseFromNotesForDrag(Project& project, const std::vector<Note*>& affectedNotes)
    {
        auto& audioData = project.getAudioData();
        const int totalFrames = audioData.getNumFrames();
        ensureSizes(audioData, totalFrames);

        // 1. Regenerate basePitch from ALL notes (needed for correct pitch display)
        auto segments = collectNoteSegments(project.getNotes());
        if (!segments.empty())
        {
            audioData.basePitch = BasePitchCurve::generateForNotes(segments, totalFrames);
        }

        if (audioData.basePitch.size() != static_cast<size_t>(totalFrames))
        {
            audioData.basePitch.assign(static_cast<size_t>(totalFrames), 0.0f);
        }

        // 2. Only rebuild deltaPitch for the affected notes (not all notes)
        //    First, zero the affected range in the global deltaPitch array
        int minFrame = totalFrames;
        int maxFrame = 0;
        for (auto* note : affectedNotes)
        {
            if (!note || note->isRest())
                continue;
            minFrame = std::min(minFrame, note->getStartFrame());
            maxFrame = std::max(maxFrame, note->getEndFrame());
        }
        if (minFrame >= maxFrame)
            return;

        // D-183 R6: the D-182 glide writes into the transition window, which
        // reaches into the neighbouring notes. Rebuild every note that
        // overlaps that window, not only the dragged ones, or the next drag
        // leaves glided delta outside the zeroed range and the restore is not
        // exact.
        constexpr int kGlidePadFrames = 32;
        minFrame = std::max(0, minFrame - kGlidePadFrames);
        maxFrame = std::min(totalFrames, maxFrame + kGlidePadFrames);

        // D-225: the D-205 pass 1 and the user transition windows can reach
        // past the padded range, so it is expanded until it contains every
        // join window that crosses it. The expansion is clamped to the padded
        // range, so nothing outside it is written.
        const double hopSec =
            static_cast<double>(HOP_SIZE) /
            static_cast<double>(std::max(1, audioData.sampleRate));
        const auto orderedNow = collectOrderedNotes(project);
        const auto layout = buildDeltaJoins(orderedNow, audioData.deltaPitch,
                                            totalFrames, hopSec);
        const int padStart = minFrame;
        const int padEnd = maxFrame;
        int windowStart = padStart;
        int windowEnd = padEnd;
        // 0.4.3 (V2): expand to the audio bounds, not to the padded range, so a
        // neighbouring transition that crosses the edge is rebuilt whole.
        expandRangeForJoins(layout, 0, totalFrames, windowStart, windowEnd);
        minFrame = windowStart;
        maxFrame = windowEnd;

        for (int i = minFrame; i < maxFrame; ++i)
            audioData.deltaPitch[static_cast<size_t>(i)] = 0.0f;

        writeNoteDeltas(project, totalFrames, minFrame, maxFrame);

        // D-205: same join continuity inside the rebuilt window.
        applyDeltaJoinContinuity(project, totalFrames, minFrame, maxFrame);

        // D-182: smooth the edited note boundaries before caching F0. D-189:
        // limited to this padded window so the next drag step is exact.
        applyEditedBoundaryGlide(project, totalFrames, minFrame, maxFrame);
        // 0.4.1 (V3): re-apply the pencil over the same rebuilt window.
        applyPencilOverWindow(project, minFrame, maxFrame);

        // 3. Update baseF0 only for the affected range
        audioData.baseF0.resize(static_cast<size_t>(totalFrames));
        for (int i = minFrame; i < maxFrame; ++i)
            audioData.baseF0[static_cast<size_t>(i)] = midiToFreq(audioData.basePitch[static_cast<size_t>(i)]);

        // 4. Recompose f0 only for the affected range (with padding for smoothing)
        const int f0Start = std::max(0, minFrame - 60);
        const int f0End = std::min(totalFrames, maxFrame + 60);
        for (int i = f0Start; i < f0End; ++i)
        {
            const float base = audioData.basePitch[static_cast<size_t>(i)];
            const float delta = audioData.deltaPitch[static_cast<size_t>(i)];
            audioData.f0[static_cast<size_t>(i)] = midiToFreq(base + delta);
        }
    }

    void rebuildDeltaForNotes(Project& project, const std::vector<Note*>& affectedNotes)
    {
        auto& audioData = project.getAudioData();
        const int totalFrames = audioData.getNumFrames();
        if (totalFrames <= 0 || affectedNotes.empty())
            return;

        int minAffectedFrame = totalFrames;
        int maxAffectedFrame = 0;

        for (auto* note : affectedNotes)
        {
            if (!note || note->isRest())
                continue;
            minAffectedFrame = std::min(minAffectedFrame, note->getStartFrame());
            maxAffectedFrame = std::max(maxAffectedFrame, note->getEndFrame());
        }
        if (minAffectedFrame >= maxAffectedFrame)
            return;

        // D-189: the D-182 glide reads the per-frame shift from deltaPitch and
        // writes into the neighbouring notes. This preview path used to refresh
        // only the edited notes, so a second preview smoothed already-smoothed
        // values: the drag drifted and the commit recalculated a different
        // curve. Rebuild every note that overlaps the glide window (D-183).
        constexpr int kGlidePadFrames = 32;
        const int padStart = std::max(0, minAffectedFrame - kGlidePadFrames);
        const int padEnd = std::min(totalFrames, maxAffectedFrame + kGlidePadFrames);

        // D-225: preview must compute exactly the joins the commit computes in
        // this window. The window is expanded (inside the padded range) until
        // it contains every D-205 pass-1 and transition window that crosses
        // it, then notes are written clipped to it: no frame outside the
        // padded range changes.
        const double hopSec =
            static_cast<double>(HOP_SIZE) /
            static_cast<double>(std::max(1, audioData.sampleRate));
        const auto orderedNow = collectOrderedNotes(project);
        const auto layout = buildDeltaJoins(orderedNow, audioData.deltaPitch,
                                            totalFrames, hopSec);
        int windowStart = padStart;
        int windowEnd = padEnd;
        // 0.4.3 (V2): expand to the audio bounds, not to the padded range, so a
        // neighbouring transition that crosses the edge is rebuilt whole.
        expandRangeForJoins(layout, 0, totalFrames, windowStart, windowEnd);

        for (int i = windowStart; i < windowEnd; ++i)
            audioData.deltaPitch[static_cast<size_t>(i)] = 0.0f;

        writeNoteDeltas(project, totalFrames, windowStart, windowEnd);

        // D-205: same join continuity, over the same canonical layout as the
        // commit path.
        applyDeltaJoinContinuity(project, totalFrames, windowStart, windowEnd);

        // D-182: an edited boundary can smooth the delta a little past the
        // affected notes, so recompose with padding. D-189 limits the glide to
        // this rebuilt window so the preview is idempotent.
        applyEditedBoundaryGlide(project, totalFrames, windowStart, windowEnd);
        // 0.4.1 (V3): re-apply the pencil over the rebuilt window.
        applyPencilOverWindow(project, windowStart, windowEnd);

        // Recompose f0 only for the rebuilt window.
        {
            const int rangeStart = std::max(0, windowStart - 32);
            const int rangeEnd = std::min(totalFrames, windowEnd + 32);
            for (int i = rangeStart; i < rangeEnd; ++i)
            {
                const float base = audioData.basePitch[static_cast<size_t>(i)];
                const float delta = audioData.deltaPitch[static_cast<size_t>(i)];
                audioData.f0[static_cast<size_t>(i)] = midiToFreq(base + delta);
            }
        }
    }

    void setEditedBoundaryGlideEnabled(bool enabled)
    {
        gEditedBoundaryGlideEnabled = enabled;
    }

    std::vector<float> composeF0(const Project& project,
                                 bool applyUvMask,
                                 float globalPitchOffset)
    {
        const auto& audioData = project.getAudioData();
        const int totalFrames = static_cast<int>(audioData.basePitch.size());
        std::vector<float> result(static_cast<size_t>(totalFrames), 0.0f);

        for (int i = 0; i < totalFrames; ++i)
        {
            bool isVoiced = (i < static_cast<int>(audioData.voicedMask.size())) ? audioData.voicedMask[i] : true;
            if (applyUvMask && !isVoiced)
                continue;

            const float base = audioData.basePitch[static_cast<size_t>(i)];
            const float delta = (i < static_cast<int>(audioData.deltaPitch.size()))
                                    ? audioData.deltaPitch[static_cast<size_t>(i)]
                                    : 0.0f;
            const float midi = base + delta + globalPitchOffset;
            result[static_cast<size_t>(i)] = midiToFreq(midi);
        }

        return result;
    }

    void composeF0InPlace(Project& project,
                          bool applyUvMask,
                          float globalPitchOffset)
    {
        auto composed = composeF0(project, applyUvMask, globalPitchOffset);
        auto& audioData = project.getAudioData();
        audioData.f0 = std::move(composed);
    }
} // namespace PitchCurveProcessor
