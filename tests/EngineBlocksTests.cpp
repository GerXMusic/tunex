// Engine blocks (M2 paso 2, D-125 + D-129).
//
// The rule under test: a note may render with a different engine only when a
// usable silence (D-129: -55 dBFS for at least 20 ms) sits between it and the
// previous note. Otherwise the note inherits the block's engine. These checks
// exercise the grouping itself, the silence probe, and the predicate the UI
// will use to refuse a change, all without rendering a single sample.

#include "../Source/Models/EngineBlocks.h"
#include "../Source/Models/Note.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <cmath>
#include <iostream>
#include <vector>

namespace {

constexpr int kSampleRate = 48000;
constexpr int kHop = HOP_SIZE;  // frames the notes live on
constexpr int kFrames = 60;

// A source where everything is a steady tone (-12 dBFS) except the spans
// explicitly cleared, which are digital silence.
juce::AudioBuffer<float> makeSource(std::vector<std::pair<int, int>> silent) {
    juce::AudioBuffer<float> buffer(1, kFrames * kHop);
    for (int i = 0; i < buffer.getNumSamples(); ++i) {
        const float value =
            0.25f * std::sin(2.0f * 3.14159265f * 220.0f *
                             static_cast<float>(i) / kSampleRate);
        buffer.setSample(0, i, value);
    }
    for (const auto &span : silent) {
        for (int s = span.first; s < span.second && s < buffer.getNumSamples();
             ++s)
            buffer.setSample(0, s, 0.0f);
    }
    return buffer;
}

Note makeNote(int startFrame, int endFrame, NoteEngine engine, float midi = 60.0f) {
    Note note(startFrame, endFrame, midi);
    note.setEngine(engine);
    return note;
}

void checkPlanCoversRange(const std::vector<engineBlocks::Block> &plan,
                          int startFrame, int endFrame) {
    CHECK(!plan.empty());
    CHECK(plan.front().startFrame == startFrame);
    CHECK(plan.back().endFrame == endFrame);
    for (size_t i = 0; i < plan.size(); ++i) {
        CHECK(plan[i].endFrame > plan[i].startFrame);
        if (i > 0)
            CHECK(plan[i].startFrame == plan[i - 1].endFrame);
    }
}

void testFindSilenceRunNeedsTwentyMilliseconds() {
    // 10 ms of silence: too short to be a frontier.
    {
        auto source = makeSource({{kHop * 10, kHop * 10 + 480}});
        CHECK(!engineBlocks::findSilenceRun(source, kSampleRate, kHop * 10,
                                            kHop * 12)
                   .has_value());
    }
    // 30 ms of silence: usable, and the run never reaches outside it.
    {
        const int from = kHop * 10;
        const int to = kHop * 14;
        const int silentStart = from + 400;
        const int silentEnd = silentStart + kSampleRate * 30 / 1000;
        auto source = makeSource({{silentStart, silentEnd}});
        const auto run =
            engineBlocks::findSilenceRun(source, kSampleRate, from, to);
        CHECK(run.has_value());
        if (run) {
            CHECK(run->startSample >= from);
            CHECK(run->endSample <= to);
            CHECK(run->startSample >= silentStart);
            CHECK(run->endSample <= silentEnd);
            CHECK(run->getNumSamples() >= kSampleRate * 20 / 1000);
        }
    }
}

void testSilenceRunRejectsTone() {
    auto source = makeSource({});
    CHECK(!engineBlocks::findSilenceRun(source, kSampleRate, kHop * 10,
                                        kHop * 20)
               .has_value());
}

void testSingleEngineIsOneBlock() {
    auto source = makeSource({});
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
        makeNote(12, 20, NoteEngine::Psola),
        makeNote(20, 28, NoteEngine::Psola),
    };
    const auto plan = engineBlocks::buildPlan(notes, 0, kFrames,
                                              SynthesisEngineType::Vocoder,
                                              source, kSampleRate, kHop);
    CHECK(plan.size() == 1);
    CHECK(plan.front().startFrame == 0);
    CHECK(plan.front().endFrame == kFrames);
    CHECK(plan.front().engine == SynthesisEngineType::Psola);
    checkPlanCoversRange(plan, 0, kFrames);
}

void testDifferentEngineWithoutSilenceInherits() {
    // Two touching notes asking for different engines: no room for a frontier,
    // so the second one renders with the block's engine.
    auto source = makeSource({});
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
        makeNote(12, 20, NoteEngine::Pitchcore),
    };
    const auto plan = engineBlocks::buildPlan(notes, 0, kFrames,
                                              SynthesisEngineType::Psola,
                                              source, kSampleRate, kHop);
    CHECK(plan.size() == 1);
    CHECK(plan.front().engine == SynthesisEngineType::Psola);
    checkPlanCoversRange(plan, 0, kFrames);
}

void testDifferentEngineWithSilenceSplits() {
    // A 100 ms gap with 30 ms of digital silence inside: two blocks, and the
    // boundary falls inside the silence, never inside a note.
    const int gapStart = 12 * kHop;
    const int gapEnd = 22 * kHop;
    const int silentStart = gapStart + 1200;
    const int silentEnd = silentStart + kSampleRate * 30 / 1000;
    auto source = makeSource({{silentStart, silentEnd}});
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
        makeNote(22, 30, NoteEngine::Pitchcore),
    };
    const auto plan = engineBlocks::buildPlan(notes, 0, kFrames,
                                              SynthesisEngineType::Psola,
                                              source, kSampleRate, kHop);
    CHECK(plan.size() == 2);
    CHECK(plan[0].engine == SynthesisEngineType::Psola);
    CHECK(plan[1].engine == SynthesisEngineType::Pitchcore);
    CHECK(plan[1].startFrame * kHop >= silentStart);
    CHECK(plan[1].startFrame * kHop <= silentEnd);
    checkPlanCoversRange(plan, 0, kFrames);
}

void testSilenceOutsideTheGapDoesNotSplit() {
    // The silence is inside the second note, not between the notes: the note
    // cannot change engine because it has no gap at all.
    auto source = makeSource({{22 * kHop + 400, 22 * kHop + 4000}});
    std::vector<Note> notes{
        makeNote(4, 18, NoteEngine::Psola),
        makeNote(18, 30, NoteEngine::Pitchcore),
    };
    const auto plan = engineBlocks::buildPlan(notes, 0, kFrames,
                                              SynthesisEngineType::Psola,
                                              source, kSampleRate, kHop);
    CHECK(plan.size() == 1);
    CHECK(plan.front().engine == SynthesisEngineType::Psola);
}

void testInheritFollowsTheBlockEngine() {
    // Inherit asks for nothing: it renders with the instance engine and never
    // forces a frontier, even with plenty of silence around.
    const int silentStart = 12 * kHop + 800;
    const int silentEnd = silentStart + kSampleRate * 40 / 1000;
    auto source = makeSource({{silentStart, silentEnd}});
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Inherit),
        makeNote(22, 30, NoteEngine::Inherit),
    };
    const auto plan = engineBlocks::buildPlan(notes, 0, kFrames,
                                              SynthesisEngineType::Vocoder,
                                              source, kSampleRate, kHop);
    CHECK(plan.size() == 1);
    CHECK(plan.front().engine == SynthesisEngineType::Vocoder);

    // Inherit is resolved from the current global preference each time; the
    // per-note field does not pin or mutate that preference.
    const auto classicPlan = engineBlocks::buildPlan(
        notes, 0, kFrames, SynthesisEngineType::Psola, source, kSampleRate,
        kHop);
    CHECK(classicPlan.size() == 1);
    CHECK(classicPlan.front().engine == SynthesisEngineType::Psola);
}

void testExplicitEngineEqualToGlobalDoesNotSplit() {
    const int silentStart = 12 * kHop + 800;
    const int silentEnd = silentStart + kSampleRate * 40 / 1000;
    auto source = makeSource({{silentStart, silentEnd}});
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Inherit),
        makeNote(22, 30, NoteEngine::Psola),
    };
    const auto plan = engineBlocks::buildPlan(notes, 0, kFrames,
                                              SynthesisEngineType::Psola,
                                              source, kSampleRate, kHop);
    CHECK(plan.size() == 1);
    CHECK(plan.front().engine == SynthesisEngineType::Psola);
}

void testEmptyRangeUsesGlobalEngine() {
    auto source = makeSource({});
    const std::vector<Note> notes;
    const auto plan = engineBlocks::buildPlan(notes, 10, 20,
                                              SynthesisEngineType::Pitchcore,
                                              source, kSampleRate, kHop);
    CHECK(plan.size() == 1);
    CHECK(plan.front().startFrame == 10);
    CHECK(plan.front().endFrame == 20);
    CHECK(plan.front().engine == SynthesisEngineType::Pitchcore);
}

void testRestsDoNotCarryAnEngine() {
    // A rest between the notes widens the gap; the engine frontier needs the
    // silence in the audio, not the rest's existence, but the rest itself is
    // never a block with its own engine.
    const int silentStart = 12 * kHop + 800;
    const int silentEnd = silentStart + kSampleRate * 40 / 1000;
    auto source = makeSource({{silentStart, silentEnd}});
    Note rest(12, 22, 0.0f);
    rest.setRest(true);
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
        rest,
        makeNote(22, 30, NoteEngine::Pitchcore),
    };
    const auto plan = engineBlocks::buildPlan(notes, 0, kFrames,
                                              SynthesisEngineType::Psola,
                                              source, kSampleRate, kHop);
    CHECK(plan.size() == 2);
    CHECK(plan[0].engine == SynthesisEngineType::Psola);
    CHECK(plan[1].engine == SynthesisEngineType::Pitchcore);
    checkPlanCoversRange(plan, 0, kFrames);
}

void testPredicateMatchesThePlan() {
    // The UI's predicate and the renderer's plan must agree: if
    // canChangeEngineAfter says no, buildPlan does not split; if it says yes,
    // it does.
    const int silentStart = 12 * kHop + 800;
    const int silentEnd = silentStart + kSampleRate * 40 / 1000;
    auto source = makeSource({{silentStart, silentEnd}});

    const Note first = makeNote(4, 12, NoteEngine::Psola);
    const Note withSilence = makeNote(22, 30, NoteEngine::Pitchcore);
    const Note withoutSilence = makeNote(12, 20, NoteEngine::Pitchcore);

    CHECK(engineBlocks::canChangeEngineAfter(first, withSilence, source,
                                             kSampleRate, kHop));
    CHECK(!engineBlocks::canChangeEngineAfter(first, withoutSilence, source,
                                              kSampleRate, kHop));

    const auto split = engineBlocks::buildPlan(
        {first, withSilence}, 0, kFrames, SynthesisEngineType::Psola, source,
        kSampleRate, kHop);
    CHECK(split.size() == 2);

    const auto merged = engineBlocks::buildPlan(
        {first, withoutSilence}, 0, kFrames, SynthesisEngineType::Psola,
        source, kSampleRate, kHop);
    CHECK(merged.size() == 1);
}

void testSelectionMovesTogetherWhenThereIsSilence() {
    // Two notes selected, a usable silence between them: both take the
    // requested engine, and the stored field matches what will render.
    const int silentStart = 12 * kHop + 800;
    const int silentEnd = silentStart + kSampleRate * 40 / 1000;
    auto source = makeSource({{silentStart, silentEnd}});
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
        makeNote(22, 30, NoteEngine::Psola),
    };
    const auto plan = engineBlocks::planEngineEdits(
        notes, {0, 1}, NoteEngine::Pitchcore, SynthesisEngineType::Psola,
        source, kSampleRate, kHop);
    CHECK(plan.refused == 0);
    CHECK(plan.edits.size() == 2);
    for (const auto &edit : plan.edits)
        CHECK(edit.next == NoteEngine::Pitchcore);
}

void testSelectionRefusesWhenThereIsNoSilence() {
    // Touching notes: only the first can break away. The second keeps the
    // block's engine and is reported as refused, so the UI can say so.
    auto source = makeSource({});
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
        makeNote(12, 20, NoteEngine::Psola),
    };
    const auto plan = engineBlocks::planEngineEdits(
        notes, {1}, NoteEngine::Vocoder, SynthesisEngineType::Psola, source,
        kSampleRate, kHop);
    CHECK(plan.refused == 1);
    CHECK(plan.edits.size() == 1);
    if (!plan.edits.empty())
        CHECK(plan.edits.front().next == NoteEngine::Inherit);
}

void testRefusedNoteGetsTheBlockEngineStored() {
    // A project can hold a pinned engine that the renderer ignores (written by
    // an older build, or by a rule that changed). Asking for it again does not
    // grant it: the field is corrected to the engine that does render it.
    auto source = makeSource({});
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
        makeNote(12, 20, NoteEngine::Vocoder),
    };
    const auto plan = engineBlocks::planEngineEdits(
        notes, {1}, NoteEngine::Vocoder, SynthesisEngineType::Psola, source,
        kSampleRate, kHop);
    CHECK(plan.refused == 1);
    CHECK(plan.edits.size() == 1);
    if (!plan.edits.empty()) {
        CHECK(plan.edits.front().previous == NoteEngine::Vocoder);
        // The block renders with the global engine (PSOLA), so the field goes
        // back to Inherit rather than pinning a copy of it.
        CHECK(plan.edits.front().next == NoteEngine::Inherit);
    }
}

void testInheritRequestReturnsANoteToTheGlobalEngine() {
    auto source = makeSource({{12 * kHop + 800,
                               12 * kHop + 800 + kSampleRate * 40 / 1000}});
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
        makeNote(22, 30, NoteEngine::Pitchcore),
    };
    const auto plan = engineBlocks::planEngineEdits(
        notes, {1}, NoteEngine::Inherit, SynthesisEngineType::Psola, source,
        kSampleRate, kHop);
    CHECK(plan.refused == 0);
    CHECK(plan.edits.size() == 1);
    if (!plan.edits.empty())
        CHECK(plan.edits.front().next == NoteEngine::Inherit);
}

void testInheritClearsAnOverrideEvenWhenAudioAlreadyUsesGlobal() {
    auto source = makeSource({});
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
    };
    const auto plan = engineBlocks::planEngineEdits(
        notes, {0}, NoteEngine::Inherit, SynthesisEngineType::Psola, source,
        kSampleRate, kHop);
    CHECK(plan.refused == 0);
    CHECK(plan.edits.size() == 1);
    if (!plan.edits.empty())
        CHECK(plan.edits.front().next == NoteEngine::Inherit);
}

void testUnselectedContiguousRequestDoesNotSplitTheBlock() {
    // The middle note asks for Pitchcore but has no silence before it, so it
    // remains in the PSOLA block. The selected third note also asks for PSOLA
    // and needs no boundary because the block already renders that engine.
    auto source = makeSource({});
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
        makeNote(12, 20, NoteEngine::Pitchcore),
        makeNote(20, 28, NoteEngine::Inherit),
    };
    const auto plan = engineBlocks::planEngineEdits(
        notes, {2}, NoteEngine::Psola, SynthesisEngineType::Psola, source,
        kSampleRate, kHop);
    CHECK(plan.refused == 0);
    CHECK(plan.edits.size() == 1);
    if (!plan.edits.empty())
        CHECK(plan.edits.front().next == NoteEngine::Psola);
}

void testRestsDoNotBecomeThePreviousNoteForEngineEdits() {
    // Rest placeholders carry no engine and must not create or break a block.
    auto source = makeSource({});
    Note rest(12, 22, 0.0f);
    rest.setRest(true);
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
        rest,
        makeNote(22, 30, NoteEngine::Psola),
    };
    const auto plan = engineBlocks::planEngineEdits(
        notes, {2}, NoteEngine::Vocoder, SynthesisEngineType::Psola, source,
        kSampleRate, kHop);
    CHECK(plan.refused == 1);
    CHECK(plan.edits.size() == 1);
    if (!plan.edits.empty())
        CHECK(plan.edits.front().next == NoteEngine::Inherit);
}

void testTwoTouchingNotesWithDifferentEnginesKeepOneEngine() {
    // The case the user called absurd: two contiguous notes, no silence,
    // different engines. The plan must not produce two motors there.
    auto source = makeSource({});
    std::vector<Note> notes{
        makeNote(0, 10, NoteEngine::Vocoder),
        makeNote(10, 20, NoteEngine::Pitchcore),
        makeNote(20, 30, NoteEngine::Psola),
    };
    const auto plan = engineBlocks::buildPlan(notes, 0, 30,
                                              SynthesisEngineType::Vocoder,
                                              source, kSampleRate, kHop);
    CHECK(plan.size() == 1);
    CHECK(plan.front().engine == SynthesisEngineType::Vocoder);
}

void testPitchcoreRequestSurvivesALargeShift() {
    // D-181: the engine only changes when it is chosen. A Pitchcore note
    // moved +500 cents keeps Pitchcore even when the vocoder is loaded; the
    // old D-180c heuristic silently rewrote it to Vocoder.
    auto source = makeSource({});
    Note shifted(20, 40, 65.0f);  // original 60, target 65: +500 cents.
    shifted.setOriginalMidiNote(60.0f);
    shifted.setEngine(NoteEngine::Pitchcore);

    const auto plan = engineBlocks::buildPlan(
        {shifted}, 0, kFrames, SynthesisEngineType::Pitchcore, source,
        kSampleRate, kHop);
    CHECK(plan.size() == 1);
    CHECK(plan.front().engine == SynthesisEngineType::Pitchcore);

    // The same large shift with an explicit Vocoder request stays Vocoder:
    // the request is honoured in both directions.
    Note explicitVocoder(20, 40, 65.0f);
    explicitVocoder.setOriginalMidiNote(60.0f);
    explicitVocoder.setEngine(NoteEngine::Vocoder);
    const auto vocoderPlan = engineBlocks::buildPlan(
        {explicitVocoder}, 0, kFrames, SynthesisEngineType::Pitchcore, source,
        kSampleRate, kHop);
    CHECK(vocoderPlan.size() == 1);
    CHECK(vocoderPlan.front().engine == SynthesisEngineType::Vocoder);
}

void testRefusalNamesTheNoteTheRequestAndTheCause() {
    // D-185: a refused request must be explainable. The UI shows the note, what
    // it asked for, and that D-129 found no usable silence before it.
    auto source = makeSource({});
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
        makeNote(12, 20, NoteEngine::Psola),
    };
    const auto refused = engineBlocks::planEngineEdits(
        notes, {1}, NoteEngine::Vocoder, SynthesisEngineType::Psola, source,
        kSampleRate, kHop);
    CHECK(refused.refused == 1);
    CHECK(refused.refusals.size() == 1);
    if (!refused.refusals.empty()) {
        CHECK(refused.refusals.front().noteIndex == 1);
        CHECK(refused.refusals.front().requested == NoteEngine::Vocoder);
        CHECK(refused.refusals.front().reason ==
              engineBlocks::EngineRefusalReason::NoSilence);
    }

    // An accepted request carries no refusal: note 123 in the D-184 project.
    auto withSilence = makeSource(
        {{12 * kHop + 800, 12 * kHop + 800 + kSampleRate * 40 / 1000}});
    std::vector<Note> gapped{
        makeNote(4, 12, NoteEngine::Psola),
        makeNote(22, 30, NoteEngine::Psola),
    };
    const auto accepted = engineBlocks::planEngineEdits(
        gapped, {1}, NoteEngine::Vocoder, SynthesisEngineType::Psola,
        withSilence, kSampleRate, kHop);
    CHECK(accepted.refused == 0);
    CHECK(accepted.refusals.empty());
}

void testBlocksToCommitSelectsWholeBlocks() {
    // D-239: the commit unit is the engine block. A dirty note inside one
    // block selects that whole block; a range that crosses a boundary selects
    // both; a point selects its own block; an empty plan selects nothing.
    using engineBlocks::Block;
    using engineBlocks::blocksToCommit;
    std::vector<Block> plan = {
        {0, 100, SynthesisEngineType::Psola},
        {100, 200, SynthesisEngineType::Pitchcore},
        {200, 300, SynthesisEngineType::Psola},
    };

    auto inside = blocksToCommit(plan, 120, 150);
    CHECK(inside.size() == 1);
    if (!inside.empty()) {
        CHECK(inside.front().startFrame == 100);
        CHECK(inside.front().endFrame == 200);
        CHECK(inside.front().engine == SynthesisEngineType::Pitchcore);
    }

    auto crossing = blocksToCommit(plan, 90, 110);
    CHECK(crossing.size() == 2);
    if (crossing.size() == 2) {
        CHECK(crossing[0].startFrame == 0);
        CHECK(crossing[1].startFrame == 100);
    }

    auto point = blocksToCommit(plan, 250, 250);
    CHECK(point.size() == 1);
    if (!point.empty())
        CHECK(point.front().startFrame == 200);

    auto outside = blocksToCommit(plan, 400, 450);
    CHECK(outside.size() == 1);
    if (!outside.empty())
        CHECK(outside.front().startFrame == 0);

    CHECK(blocksToCommit({}, 0, 10).empty());
}

void testCommitRangesUseTheWholeBlockForEveryEngine() {
    // D-239: PSOLA, Pitchcore and the vocoder all commit the whole engine
    // block. The block is the render unit; no engine gets a note-sized splice.
    using engineBlocks::CommitRange;
    using engineBlocks::commitRangesForNotes;
    std::vector<engineBlocks::Block> plan = {
        {0, 100, SynthesisEngineType::Psola},
        {100, 200, SynthesisEngineType::Vocoder},
        {200, 300, SynthesisEngineType::Psola},
    };

    std::vector<Note> notes;
    Note psolaNote(20, 40, 60.0f);
    psolaNote.markDirty();
    Note vocoderNote(120, 150, 62.0f);
    vocoderNote.markDirty();
    notes.push_back(psolaNote);
    notes.push_back(vocoderNote);

    const auto ranges =
        commitRangesForNotes(notes, plan, true, -1, -1, 0, 300);
    CHECK(ranges.size() == 2);
    if (ranges.size() == 2) {
        CHECK(ranges[0].startFrame == 0);
        CHECK(ranges[0].endFrame == 100);
        CHECK(ranges[1].startFrame == 100);
        CHECK(ranges[1].endFrame == 200); // the vocoder block, not the note
    }

    // Adjacent edited notes in the same block merge into one span, so the
    // commit mask does not fade at the shared note boundary.
    std::vector<Note> adjacent;
    Note vocoderA(120, 150, 62.0f);
    vocoderA.markDirty();
    Note vocoderB(150, 180, 64.0f);
    vocoderB.markDirty();
    adjacent.push_back(vocoderA);
    adjacent.push_back(vocoderB);
    const auto merged =
        commitRangesForNotes(adjacent, plan, true, -1, -1, 0, 300);
    CHECK(merged.size() == 1);
    if (!merged.empty()) {
        CHECK(merged.front().startFrame == 100);
        CHECK(merged.front().endFrame == 200);
    }

    // A dirty note outside this pass selects nothing; the F0 fallback is not
    // used while there is a dirty anchor.
    Note outside(400, 420, 60.0f);
    outside.markDirty();
    const auto none =
        commitRangesForNotes({outside}, plan, true, 0, 300, 0, 300);
    CHECK(none.empty());

    // No dirty anchor: the F0 range selects whole blocks for every engine.
    const auto f0 =
        commitRangesForNotes({}, plan, false, 120, 150, 0, 300);
    CHECK(f0.size() == 1);
    if (!f0.empty()) {
        CHECK(f0.front().startFrame == 100);
        CHECK(f0.front().endFrame == 200);
    }
}

// D-267 (T5): el conteo que publica el canal es el mismo predicado del aviso.
void testCountOutOfBenefitRange() {
    std::vector<Note> notes;
    notes.push_back(makeNote(0, 10, NoteEngine::Inherit, 60.0f));  // 0 st
    notes.push_back(makeNote(10, 20, NoteEngine::Inherit, 60.0f));  // +2 st
    notes.push_back(makeNote(20, 30, NoteEngine::Inherit, 60.0f));  // +2,5 st
    notes.push_back(makeNote(30, 40, NoteEngine::Inherit, 60.0f));  // -1,5 st
    notes.push_back(makeNote(40, 50, NoteEngine::Inherit, 60.0f));  // +2,6 st
    notes[1].setMidiNote(62.0f);
    notes[2].setMidiNote(62.5f);
    notes[3].setMidiNote(58.5f);
    notes[4].setMidiNote(62.6f);
    Note rest(50, 60, 60.0f);
    rest.setRest(true);
    rest.setMidiNote(70.0f);
    notes.push_back(rest);

    // El limite es abierto: -1,5 y +2,5 estan dentro; +2,6 fuera.
    const int count = engineBlocks::countOutOfBenefitRange(notes);
    std::cout << "countOutOfBenefitRange = " << count << " (esperado 1)\n";
    CHECK(count == 1);
}

// D-309: el mapa visual agrupa por silencio de D-258, no por motor.
void testVisualBlocksGroupBySilence() {
    // Sin silencio, dos motores distintos siguen siendo una sola frase.
    auto source = makeSource({});
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
        makeNote(12, 20, NoteEngine::Pitchcore),
        makeNote(20, 28, NoteEngine::Inherit),
    };
    auto map = engineBlocks::buildVisualBlocks(
        notes, SynthesisEngineType::Psola, source, kSampleRate, kHop);
    CHECK(map.blocks.size() == 1);
    CHECK(map.blocks.front().noteIndices.size() == 3);
    CHECK(map.blocks.front().engine == SynthesisEngineType::Psola);
    CHECK(map.blocks.front().firstNote == 0);
    CHECK(map.blocks.front().lastNote == 2);
    CHECK(map.blocks.front().startFrame == 4);
    CHECK(map.blocks.front().endFrame == 28);
    CHECK(map.blockForNote(0) == 0);
    CHECK(map.blockForNote(2) == 0);

    // Silencio de 30 ms entre las dos: dos frases visuales aunque el motor sea
    // el mismo (el bloque del renderer las fusionaria).
    const int silentStart = 12 * kHop + 800;
    const int silentEnd = silentStart + kSampleRate * 40 / 1000;
    source = makeSource({{silentStart, silentEnd}});
    std::vector<Note> separated{
        makeNote(4, 12, NoteEngine::Psola),
        makeNote(22, 30, NoteEngine::Psola),
    };
    map = engineBlocks::buildVisualBlocks(
        separated, SynthesisEngineType::Psola, source, kSampleRate, kHop);
    CHECK(map.blocks.size() == 2);
    CHECK(map.blockForNote(0) == 0);
    CHECK(map.blockForNote(1) == 1);
    CHECK(map.blocks[0].endFrame == 12);
    CHECK(map.blocks[1].startFrame == 22);
}

// D-309: una nota rest no es bloque y no corta la frase por si sola (lo hace
// el silencio del audio); las notas del bloque llevan el motor de la primera.
void testVisualBlocksSkipRestsAndResolveFirstEngine() {
    const int silentStart = 12 * kHop + 800;
    const int silentEnd = silentStart + kSampleRate * 40 / 1000;
    auto source = makeSource({{silentStart, silentEnd}});
    Note rest(12, 22, 0.0f);
    rest.setRest(true);
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
        rest,
        makeNote(22, 30, NoteEngine::Inherit),
    };
    const auto map = engineBlocks::buildVisualBlocks(
        notes, SynthesisEngineType::Vocoder, source, kSampleRate, kHop);
    CHECK(map.blocks.size() == 2);
    CHECK(map.blockForNote(1) == -1);
    CHECK(map.blocks[0].noteIndices.size() == 1);
    CHECK(map.blocks[1].noteIndices.size() == 1);
    // La primera nota de cada frase manda; Inherit resuelve al global.
    CHECK(map.blocks[0].engine == SynthesisEngineType::Psola);
    CHECK(map.blocks[1].engine == SynthesisEngineType::Vocoder);
}

// D-309: el gesto de bloque y el color no pueden discrepar.
void testVisualBlockMatchesTheGesture() {
    const int silentStart = 12 * kHop + 800;
    const int silentEnd = silentStart + kSampleRate * 40 / 1000;
    auto source = makeSource({{silentStart, silentEnd}});
    std::vector<Note> notes{
        makeNote(4, 12, NoteEngine::Psola),
        makeNote(22, 30, NoteEngine::Pitchcore),
    };
    const auto map = engineBlocks::buildVisualBlocks(
        notes, SynthesisEngineType::Psola, source, kSampleRate, kHop);
    for (int anchor = 0; anchor < 2; ++anchor) {
        const auto plan = engineBlocks::planBlockEngineEdit(
            notes, anchor, NoteEngine::Vocoder, SynthesisEngineType::Psola,
            source, kSampleRate, kHop);
        const int blockIndex = map.blockForNote(anchor);
        CHECK(blockIndex >= 0);
        CHECK(plan.blockNotes ==
              map.blocks[static_cast<size_t>(blockIndex)].noteIndices);
    }
}

}  // namespace

int main() {    testFindSilenceRunNeedsTwentyMilliseconds();
    testSilenceRunRejectsTone();
    testSingleEngineIsOneBlock();
    testDifferentEngineWithoutSilenceInherits();
    testDifferentEngineWithSilenceSplits();
    testSilenceOutsideTheGapDoesNotSplit();
    testInheritFollowsTheBlockEngine();
    testExplicitEngineEqualToGlobalDoesNotSplit();
    testEmptyRangeUsesGlobalEngine();
    testRestsDoNotCarryAnEngine();
    testPredicateMatchesThePlan();
    testSelectionMovesTogetherWhenThereIsSilence();
    testSelectionRefusesWhenThereIsNoSilence();
    testRefusedNoteGetsTheBlockEngineStored();
    testInheritRequestReturnsANoteToTheGlobalEngine();
    testInheritClearsAnOverrideEvenWhenAudioAlreadyUsesGlobal();
    testUnselectedContiguousRequestDoesNotSplitTheBlock();
    testRestsDoNotBecomeThePreviousNoteForEngineEdits();
    testTwoTouchingNotesWithDifferentEnginesKeepOneEngine();
    testPitchcoreRequestSurvivesALargeShift();
    testRefusalNamesTheNoteTheRequestAndTheCause();
    testBlocksToCommitSelectsWholeBlocks();
    testCommitRangesUseTheWholeBlockForEveryEngine();
    testCountOutOfBenefitRange();
    testVisualBlocksGroupBySilence();
    testVisualBlocksSkipRestsAndResolveFirstEngine();
    testVisualBlockMatchesTheGesture();

    std::cout << "EngineBlocksTests: all checks passed\n";
    return 0;
}
