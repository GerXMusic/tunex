#include "../../Models/EngineBlocks.h"

#include <algorithm>
#include <cmath>

namespace engineBlocks {

SynthesisEngineType effectiveEngine(const Note &note,
                                    SynthesisEngineType globalEngine) {
    // D-181: the engine is exactly what the note stores. A large pitch move
    // no longer changes it behind the user's back.
    SynthesisEngineType requested = globalEngine;
    if (const auto mapped = noteEngineToSynthesisEngine(note.getEngine()))
        requested = *mapped;
    return requested;
}

std::optional<SilenceRun>
findSilenceRun(const juce::AudioBuffer<float> &source, int sampleRate,
               int fromSample, int toSample) {
    if (source.getNumChannels() <= 0 || sampleRate <= 0 ||
        source.getNumSamples() <= 0)
        return std::nullopt;

    const int totalSamples = source.getNumSamples();
    fromSample = std::clamp(fromSample, 0, totalSamples);
    toSample = std::clamp(toSample, fromSample, totalSamples);
    if (toSample - fromSample <= 0)
        return std::nullopt;

    const int window = std::max(1, static_cast<int>(std::lround(
                                       sampleRate * kSilenceWindowMs / 1000.0)));
    const int hop = std::max(1, static_cast<int>(std::lround(
                                    sampleRate * kSilenceHopMs / 1000.0)));
    const int minFrames = std::max(
        1, static_cast<int>(std::ceil(kSilenceMinMs / kSilenceHopMs)));

    // Every window must sit inside the gap: the caller bounds the search to
    // the space between two notes, and a window reaching into a note would
    // measure audio that is not in the gap.
    if (toSample - fromSample < window)
        return std::nullopt;

    const float *data = source.getReadPointer(0);
    const float floorLinear = std::pow(10.0f, kSilenceFloorDbfs / 20.0f);
    const int numFrames = 1 + (toSample - fromSample - window) / hop;

    auto frameIsSilent = [&](int frame) {
        const int start = fromSample + frame * hop;
        double energy = 0.0;
        for (int i = 0; i < window; ++i)
            energy += static_cast<double>(data[start + i]) *
                      static_cast<double>(data[start + i]);
        const double rms = std::sqrt(energy / window);
        const double db = 20.0 * std::log10(std::max(rms, static_cast<double>(
                                                              floorLinear)));
        return db < static_cast<double>(kSilenceThresholdDbfs);
    };

    SilenceRun best;
    bool found = false;
    int frame = 0;
    while (frame < numFrames) {
        if (!frameIsSilent(frame)) {
            ++frame;
            continue;
        }
        const int runStart = frame;
        while (frame < numFrames && frameIsSilent(frame))
            ++frame;
        const int runFrames = frame - runStart;
        if (runFrames < minFrames)
            continue;

        SilenceRun candidate;
        candidate.startSample = fromSample + runStart * hop;
        candidate.endSample = fromSample + (frame - 1) * hop + window;
        if (!found || candidate.getNumSamples() > best.getNumSamples()) {
            best = candidate;
            found = true;
        }
    }

    if (!found)
        return std::nullopt;
    return best;
}


bool canChangeEngineAfter(const Note &previous, const Note &note,
                          const juce::AudioBuffer<float> &source,
                          int sampleRate, int hopSize) {
    if (hopSize <= 0)
        return false;
    // D-262 (T8): the silence that decides the engine is measured on the
    // SOURCE coordinates. A timing edit moves the note in the timeline but
    // does not change the audio that separates the two source spans, so moving
    // a boundary across an engine limit must not change the engine on its own.
    const int sourceGapStart = previous.getSrcEndFrame() * hopSize;
    const int sourceGapEnd = note.getSrcStartFrame() * hopSize;
    if (sourceGapEnd <= sourceGapStart)
        return false;
    if (static_cast<double>(sourceGapEnd - sourceGapStart) * 1000.0 /
            sampleRate <
        kSilenceMinMs)
        return false;
    // The notes must still be separated in the timeline: an engine boundary
    // is only usable where the output has somewhere to splice.
    if (note.getStartFrame() <= previous.getEndFrame())
        return false;
    return findSilenceRun(source, sampleRate, sourceGapStart, sourceGapEnd)
        .has_value();
}

std::vector<Block> buildPlan(const std::vector<Note> &notes, int startFrame,
                             int endFrame, SynthesisEngineType globalEngine,
                             const juce::AudioBuffer<float> &source,
                             int sampleRate, int hopSize) {
    std::vector<Block> blocks;
    if (endFrame <= startFrame)
        return blocks;

    std::vector<const Note *> range;
    for (const auto &note : notes) {
        if (note.isRest())
            continue;
        if (note.getEndFrame() <= startFrame || note.getStartFrame() >= endFrame)
            continue;
        range.push_back(&note);
    }
    std::stable_sort(range.begin(), range.end(),
                     [](const Note *a, const Note *b) {
                         return a->getStartFrame() < b->getStartFrame();
                     });

    if (range.empty()) {
        blocks.push_back({startFrame, endFrame, globalEngine});
        return blocks;
    }

    Block current;
    current.startFrame = startFrame;
    current.engine = effectiveEngine(*range.front(), globalEngine);

    const Note *previous = range.front();
    SynthesisEngineType blockEngine = current.engine;
    for (size_t i = 1; i < range.size(); ++i) {
        const Note &note = *range[i];
        const auto requested = effectiveEngine(note, globalEngine);
        if (requested == blockEngine) {
            previous = &note;
            continue;
        }
        if (!canChangeEngineAfter(*previous, note, source, sampleRate,
                                  hopSize)) {
            // No usable silence: the note belongs to the current block and
            // renders with the block's engine (D-125/D-129). Its own request
            // is not honoured, and that is the point of the rule.
            previous = &note;
            continue;
        }

        const auto gapStart = previous->getEndFrame() * hopSize;
        const auto gapEnd = note.getStartFrame() * hopSize;
        // D-262 (T8): locate the silence in the SOURCE span, then map its
        // midpoint into the timeline gap (they are identical when the notes
        // were not retimed).
        const int sourceGapStart = previous->getSrcEndFrame() * hopSize;
        const int sourceGapEnd = note.getSrcStartFrame() * hopSize;
        const auto run =
            findSilenceRun(source, sampleRate, sourceGapStart, sourceGapEnd);
        int boundaryFrame = (previous->getEndFrame() + note.getStartFrame()) / 2;
        if (run && sourceGapEnd > sourceGapStart) {
            const int midSample = (run->startSample + run->endSample) / 2;
            const double proportion =
                static_cast<double>(midSample - sourceGapStart) /
                static_cast<double>(sourceGapEnd - sourceGapStart);
            boundaryFrame = static_cast<int>(std::lround(
                static_cast<double>(gapStart) +
                proportion * static_cast<double>(gapEnd - gapStart)));
            if (hopSize > 0)
                boundaryFrame = static_cast<int>(std::lround(
                    static_cast<double>(boundaryFrame) / hopSize));
        }
        boundaryFrame =
            std::clamp(boundaryFrame, previous->getEndFrame(),
                       note.getStartFrame());
        boundaryFrame = std::max(boundaryFrame, current.startFrame + 1);
        boundaryFrame = std::min(boundaryFrame, endFrame - 1);

        if (boundaryFrame <= current.startFrame) {
            previous = &note;
            continue;
        }

        current.endFrame = boundaryFrame;
        blocks.push_back(current);
        current.startFrame = boundaryFrame;
        blockEngine = requested;
        current.engine = requested;
        previous = &note;
    }

    current.endFrame = endFrame;
    if (current.endFrame > current.startFrame)
        blocks.push_back(current);
    return blocks;
}

SynthesisEngineType
majorityEngineForIndicator(const std::vector<SynthesisEngineType> &blockEngines,
                           SynthesisEngineType documentEngine) {
    // A1 (D-410): sin bloques no hay dato que ensenar; el indicador arranca en
    // Clasico. Un empate no lo decide el orden del vector: lo decide el motor
    // del documento, que es el que el usuario tiene elegido.
    if (blockEngines.empty())
        return SynthesisEngineType::Psola;

    // Vocoder = 0, Psola = 1, Pitchcore = 2 (SynthesisEngineType.h).
    constexpr size_t kEngineCount = 3;
    size_t counts[kEngineCount] = {0, 0, 0};
    for (const auto engine : blockEngines) {
        const size_t index = static_cast<size_t>(engine);
        if (index < kEngineCount)
            ++counts[index];
    }

    size_t maxCount = 0;
    for (size_t i = 0; i < kEngineCount; ++i)
        maxCount = std::max(maxCount, counts[i]);

    size_t tied = 0;
    size_t best = kEngineCount;
    for (size_t i = 0; i < kEngineCount; ++i) {
        if (counts[i] != maxCount)
            continue;
        ++tied;
        best = i;
    }

    const size_t documentIndex = static_cast<size_t>(documentEngine);
    const bool documentValid = documentIndex < kEngineCount;
    // Empate entre motores: manda el del documento (el que el usuario tiene
    // elegido), aunque este pase no tenga ningun bloque suyo.
    if (tied > 1)
        return documentValid ? documentEngine : SynthesisEngineType::Psola;
    return static_cast<SynthesisEngineType>(best);
}

EngineEditPlan planEngineEdits(const std::vector<Note> &notes,
                               const std::vector<int> &selection,
                               NoteEngine requested,
                               SynthesisEngineType globalEngine,
                               const juce::AudioBuffer<float> &source,
                               int sampleRate, int hopSize) {
    EngineEditPlan plan;
    if (notes.empty() || selection.empty())
        return plan;

    SynthesisEngineType requestedEngine = globalEngine;
    if (const auto mapped = noteEngineToSynthesisEngine(requested))
        requestedEngine = *mapped;

    std::vector<int> order;
    order.reserve(notes.size());
    for (int i = 0; i < static_cast<int>(notes.size()); ++i)
        order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return notes[static_cast<size_t>(a)].getStartFrame() <
               notes[static_cast<size_t>(b)].getStartFrame();
    });

    auto isSelected = [&](int index) {
        return std::find(selection.begin(), selection.end(), index) !=
               selection.end();
    };

    // The engine the block currently being walked renders with. Notes that are
    // not selected still move it: the plan has to see the project as it is.
    const Note *previous = nullptr;
    SynthesisEngineType blockEngine = globalEngine;
    bool haveBlock = false;

    for (int index : order) {
        const Note &note = notes[static_cast<size_t>(index)];
        if (note.isRest())
            continue;
        const auto stored = effectiveEngine(note, globalEngine);
        if (!haveBlock) {
            blockEngine = stored;
            haveBlock = true;
        }

        const bool selected = isSelected(index);
        const auto wanted = selected ? requestedEngine : stored;
        NoteEngine next = selected ? requested : note.getEngine();
        if (wanted == blockEngine) {
            // Same engine as the current block, regardless of whether the
            // stored value is explicit or Inherit.
            if (selected)
                next = requested;
        } else if (previous == nullptr ||
                   canChangeEngineAfter(*previous, note, source, sampleRate,
                                        hopSize)) {
            blockEngine = wanted;
        } else {
            // The engine request cannot start a new block here. A selected
            // note is refused and stored as the engine it will actually use;
            // an unselected note simply inherits the current block.
            if (selected) {
                ++plan.refused;
                plan.refusals.push_back({index, requested,
                                         EngineRefusalReason::NoSilence});
                next = blockEngine == globalEngine
                           ? NoteEngine::Inherit
                           : noteEngineFromSynthesisEngine(blockEngine);
            }
        }

        // The stored choice matters even when its current sound equals the
        // global engine: choosing Inherit must actually remove an override,
        // and a refused request must store the engine the block will use.
        if (selected && next != note.getEngine())
            plan.edits.push_back({index, note.getEngine(), next});
        previous = &note;
    }

    return plan;
}

VisualBlockMap buildVisualBlocks(const std::vector<Note> &notes,
                                 SynthesisEngineType globalEngine,
                                 const juce::AudioBuffer<float> &source,
                                 int sampleRate, int hopSize) {
    VisualBlockMap map;
    map.blockOfNote.assign(notes.size(), -1);

    std::vector<size_t> order;
    order.reserve(notes.size());
    for (size_t i = 0; i < notes.size(); ++i)
        if (!notes[i].isRest())
            order.push_back(i);
    if (order.empty())
        return map;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return notes[a].getStartFrame() < notes[b].getStartFrame();
    });

    auto startBlock = [&](size_t position) {
        VisualBlock block;
        block.index = static_cast<int>(map.blocks.size());
        block.engine = effectiveEngine(notes[order[position]], globalEngine);
        block.firstNote = static_cast<int>(order[position]);
        return block;
    };
    VisualBlock current = startBlock(0);
    current.noteIndices.push_back(static_cast<int>(order[0]));
    size_t firstPosition = 0;
    for (size_t i = 1; i < order.size(); ++i) {
        const bool samePhrase = !canChangeEngineAfter(
            notes[order[i - 1]], notes[order[i]], source, sampleRate, hopSize);
        if (samePhrase) {
            current.noteIndices.push_back(static_cast<int>(order[i]));
            continue;
        }
        current.startFrame = notes[order[firstPosition]].getStartFrame();
        current.endFrame = notes[order[i - 1]].getEndFrame();
        current.lastNote = static_cast<int>(order[i - 1]);
        if (current.endFrame > current.startFrame) {
            for (const int index : current.noteIndices)
                map.blockOfNote[static_cast<size_t>(index)] = current.index;
            map.blocks.push_back(std::move(current));
        }
        firstPosition = i;
        current = startBlock(i);
        current.noteIndices.push_back(static_cast<int>(order[i]));
    }
    current.startFrame = notes[order[firstPosition]].getStartFrame();
    current.endFrame = notes[order.back()].getEndFrame();
    current.lastNote = static_cast<int>(order.back());
    if (current.endFrame > current.startFrame) {
        for (const int index : current.noteIndices)
            map.blockOfNote[static_cast<size_t>(index)] = current.index;
        map.blocks.push_back(std::move(current));
    }
    return map;
}

BlockEngineEdit planBlockEngineEdit(const std::vector<Note> &notes,
                                    int anchorIndex, NoteEngine requested,
                                    SynthesisEngineType globalEngine,
                                    const juce::AudioBuffer<float> &source,
                                    int sampleRate, int hopSize,
                                    float benefitMinSemitones,
                                    float benefitMaxSemitones) {
    BlockEngineEdit plan;
    if (anchorIndex < 0 || anchorIndex >= static_cast<int>(notes.size()))
        return plan;
    const auto &anchor = notes[static_cast<size_t>(anchorIndex)];
    if (anchor.isRest())
        return plan;

    // D-258: the unit is the silence-delimited phrase that contains the anchor
    // (D-129), not the engine run: two phrases with the same engine share an
    // engine block, and choosing an engine may not reach across silence.
    // D-309: the phrase is the same map the engine drawer paints, so the
    // gesture and the colours cannot disagree.
    const auto map = buildVisualBlocks(notes, globalEngine, source, sampleRate,
                                       hopSize);
    const int blockIndex = map.blockForNote(anchorIndex);
    if (blockIndex < 0)
        return plan;
    const auto &block = map.blocks[static_cast<size_t>(blockIndex)];

    SynthesisEngineType wanted = globalEngine;
    if (const auto mapped = noteEngineToSynthesisEngine(requested))
        wanted = *mapped;

    for (const int index : block.noteIndices) {
        const auto &note = notes[static_cast<size_t>(index)];

        plan.blockNotes.push_back(index);
        const auto before = effectiveEngine(note, globalEngine);
        if (before != wanted) {
            ++plan.overwritten;
            plan.changesSound = true;
        }
        if (note.getEngine() != requested)
            plan.edits.push_back({index, note.getEngine(), requested});

        const float shift = note.getAdjustedMidiNote() - note.getOriginalMidiNote();
        if (shift < benefitMinSemitones || shift > benefitMaxSemitones)
            plan.outOfBenefitRange.push_back(index);
    }
    return plan;
}

int countOutOfBenefitRange(const std::vector<Note> &notes,
                           float benefitMinSemitones,
                           float benefitMaxSemitones) {
    int count = 0;
    for (const auto &note : notes) {
        if (note.isRest())
            continue;
        const float shift =
            note.getAdjustedMidiNote() - note.getOriginalMidiNote();
        if (shift < benefitMinSemitones || shift > benefitMaxSemitones)
            ++count;
    }
    return count;
}

std::vector<Block> blocksToCommit(const std::vector<Block> &plan,
                                  int dirtyStart, int dirtyEnd) {
    std::vector<Block> selected;
    if (plan.empty())
        return selected;

    const int first = std::min(dirtyStart, dirtyEnd);
    const int last = std::max(dirtyStart, dirtyEnd);
    const bool isPoint = (first == last);

    for (const auto &block : plan) {
        const bool intersects =
            isPoint ? (block.startFrame <= first && first < block.endFrame)
                    : (block.startFrame < last && block.endFrame > first);
        if (intersects)
            selected.push_back(block);
    }

    if (selected.empty()) {
        // The dirty range sits outside the plan (clamped override, a range
        // before the first block): commit the block that owns its start, or
        // the first one. Never return nothing when there is a plan to write.
        for (const auto &block : plan) {
            if (block.startFrame <= first && first < block.endFrame) {
                selected.push_back(block);
                break;
            }
        }
        if (selected.empty())
            selected.push_back(plan.front());
    }

    return selected;
}

std::vector<CommitRange>
commitRangesForNotes(const std::vector<Note> &notes,
                     const std::vector<Block> &plan, bool hasDirtyNoteAnchors,
                     int f0DirtyStart, int f0DirtyEnd, int renderStartFrame,
                     int renderEndFrame) {
    std::vector<CommitRange> ranges;

    auto addRange = [&](int start, int end) {
        if (end <= start)
            return;
        const bool duplicate = std::any_of(
            ranges.begin(), ranges.end(), [&](const CommitRange &range) {
                return range.startFrame == start && range.endFrame == end;
            });
        if (!duplicate)
            ranges.push_back({start, end});
    };

    // D-250: the commit unit is the note phrase inside the engine block, not
    // the whole block. An engine block only breaks where the engine changes, so
    // a phrase separated from the next one by silence lives in the SAME block;
    // committing the whole block rewrote the neighbouring phrase with a
    // different grain phase (S6: 0.6068 of difference in the block nobody
    // edited). Silence inside a block is still a phase boundary, so the commit
    // of an anchor stops at the middle of the silence around its phrase: the
    // splice stays inaudible and untouched phrases stay bit for bit.
    constexpr int kPhraseGapToleranceFrames = 1;
    std::vector<size_t> sortedNotes;
    sortedNotes.reserve(notes.size());
    for (size_t i = 0; i < notes.size(); ++i)
        // D-299: la lapida eliminada sigue siendo un ancla de commit, aunque
        // sea un rest; el silencio se aplica al final del pase.
        if (!notes[i].isRest() || notes[i].isDeleted())
            sortedNotes.push_back(i);
    std::stable_sort(sortedNotes.begin(), sortedNotes.end(),
                     [&](size_t a, size_t b) {
                         return notes[a].getStartFrame() <
                                notes[b].getStartFrame();
                     });

    // V6 (D-406): una sola pasada precomputa lo que antes se buscaba dentro de
    // cada ancla. `sortedPosition` era una busqueda lineal por nota sucia y la
    // expansion de frase volvia a recorrer las vecinas: con N notas y N/2
    // sucias el coste era cuadratico (medido: 40,9 ms con 8000 notas contiguas
    // y 4000 sucias, contra 0,1 ms con una sola). Ahora la posicion de cada
    // nota y los dos extremos de su frase se leen en O(1); el resultado es el
    // mismo y el test V6 fija la huella de los rangos.
    std::vector<size_t> positionOf(notes.size(), sortedNotes.size());
    for (size_t i = 0; i < sortedNotes.size(); ++i)
        positionOf[sortedNotes[i]] = i;

    std::vector<size_t> phraseFirst(sortedNotes.size(), 0);
    std::vector<size_t> phraseLast(sortedNotes.size(), 0);
    if (!sortedNotes.empty()) {
        size_t groupStart = 0;
        for (size_t i = 0; i < sortedNotes.size(); ++i) {
            if (i > groupStart &&
                notes[sortedNotes[i]].getStartFrame() -
                        notes[sortedNotes[i - 1]].getEndFrame() >
                    kPhraseGapToleranceFrames)
                groupStart = i;
            phraseFirst[i] = groupStart;
        }
        size_t groupEnd = sortedNotes.size() - 1;
        for (size_t i = sortedNotes.size(); i-- > 0;) {
            if (i < groupEnd &&
                notes[sortedNotes[i + 1]].getStartFrame() -
                        notes[sortedNotes[i]].getEndFrame() >
                    kPhraseGapToleranceFrames)
                groupEnd = i;
            phraseLast[i] = groupEnd;
        }
    }

    // Commits the phrase that owns @p noteIndex, clipped to its engine block.
    auto addPhraseFor = [&](size_t noteIndex) {
        const auto &note = notes[noteIndex];
        const auto blocks = blocksToCommit(plan, note.getStartFrame(),
                                           note.getEndFrame());
        if (blocks.empty())
            return;
        const Block *block = &blocks.front();
        for (const auto &candidate : blocks) {
            if (candidate.startFrame <= note.getStartFrame() &&
                note.getStartFrame() < candidate.endFrame) {
                block = &candidate;
                break;
            }
        }

        size_t position = positionOf[noteIndex];
        if (position >= sortedNotes.size())
            return;
        size_t first = phraseFirst[position];
        size_t last = phraseLast[position];

        int start = notes[sortedNotes[first]].getStartFrame();
        int end = notes[sortedNotes[last]].getEndFrame();
        if (first == 0 ||
            notes[sortedNotes[first - 1]].getEndFrame() <= block->startFrame) {
            start = block->startFrame;
        } else {
            start = std::max(
                block->startFrame,
                (notes[sortedNotes[first - 1]].getEndFrame() + start) / 2);
        }
        if (last + 1 >= sortedNotes.size() ||
            notes[sortedNotes[last + 1]].getStartFrame() >= block->endFrame) {
            end = block->endFrame;
        } else {
            end = std::min(
                block->endFrame,
                (end + notes[sortedNotes[last + 1]].getStartFrame()) / 2);
        }
        addRange(start, end);
    };

    if (hasDirtyNoteAnchors) {
        for (size_t index = 0; index < notes.size(); ++index) {
            const auto &note = notes[index];
            if ((note.isRest() && !note.isDeleted()) || !note.isDirty())
                continue;
            if (note.getEndFrame() <= renderStartFrame ||
                note.getStartFrame() >= renderEndFrame)
                continue;
            addPhraseFor(index);
        }
    }
    if (!hasDirtyNoteAnchors && f0DirtyStart >= 0 && f0DirtyEnd > f0DirtyStart) {
        for (const auto &block :
             blocksToCommit(plan, f0DirtyStart, f0DirtyEnd))
            addRange(block.startFrame, block.endFrame);
    }

    std::sort(ranges.begin(), ranges.end(),
              [](const CommitRange &a, const CommitRange &b) {
                  return a.startFrame < b.startFrame;
              });
    return ranges;
}

}  // namespace engineBlocks
