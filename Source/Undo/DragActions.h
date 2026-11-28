#pragma once

#include "UndoableAction.h"
#include "F0FrameEdit.h"
#include "../Models/Note.h"
#include "../Domain/NotePitch.h"
#include <cmath>
#include <vector>
#include <functional>

/**
 * Action for dragging a note to change pitch (MIDI note + F0 values).
 */
class NotePitchDragAction : public UndoableAction
{
public:
    // oldSource/newSource: the Correct Pitch reference before and after the
    // drag (see NotePitch).
    NotePitchDragAction(Note *note, std::vector<float> *f0Array,
                        float oldMidi, float newMidi,
                        std::vector<F0FrameEdit> f0Edits,
                        std::function<void(Note *)> onNoteChanged,
                        float oldSource, float newSource)
        : note(note), f0Array(f0Array), oldMidi(oldMidi), newMidi(newMidi),
          f0Edits(std::move(f0Edits)), onNoteChanged(onNoteChanged),
          oldSource(oldSource), newSource(newSource) {}

    void undo() override
    {
        if (note)
        {
            NotePitch::restore(*note, oldMidi, oldSource);
            note->markDirty();
            note->markSynthDirty();
        }
        if (f0Array)
        {
            for (const auto &e : f0Edits)
            {
                if (e.idx >= 0 && e.idx < static_cast<int>(f0Array->size()))
                    (*f0Array)[e.idx] = e.oldF0;
            }
        }
        if (onNoteChanged && note)
        {
            onNoteChanged(note);
        }
    }

    void redo() override
    {
        if (note)
        {
            NotePitch::restore(*note, newMidi, newSource);
            note->markDirty();
            note->markSynthDirty();
        }
        if (f0Array)
        {
            for (const auto &e : f0Edits)
            {
                if (e.idx >= 0 && e.idx < static_cast<int>(f0Array->size()))
                    (*f0Array)[e.idx] = e.newF0;
            }
        }
        if (onNoteChanged && note)
        {
            onNoteChanged(note);
        }
    }

    juce::String getName() const override { return "Drag Note Pitch"; }

private:
    Note *note;
    std::vector<float> *f0Array;
    float oldMidi;
    float newMidi;
    std::vector<F0FrameEdit> f0Edits;
    std::function<void(Note *)> onNoteChanged;
    float oldSource;
    float newSource;
};

/**
 * Action for dragging multiple notes to change pitch.
 */
class MultiNotePitchDragAction : public UndoableAction
{
public:
    // oldSources/newSources: Correct Pitch references before and after the
    // drag, one per note (see NotePitch).
    MultiNotePitchDragAction(std::vector<Note *> notes, std::vector<float> *f0Array,
                             std::vector<float> oldMidis, float pitchDelta,
                             std::vector<F0FrameEdit> f0Edits,
                             std::function<void(const std::vector<Note *> &)> onNotesChanged,
                             std::vector<float> oldSources,
                             std::vector<float> newSources)
        : notes(std::move(notes)), f0Array(f0Array), oldMidis(std::move(oldMidis)),
          pitchDelta(pitchDelta), f0Edits(std::move(f0Edits)), onNotesChanged(onNotesChanged),
          oldSources(std::move(oldSources)), newSources(std::move(newSources)) {}

    void undo() override
    {
        for (size_t i = 0; i < notes.size() && i < oldMidis.size() && i < oldSources.size(); ++i)
        {
            if (notes[i])
            {
                NotePitch::restore(*notes[i], oldMidis[i], oldSources[i]);
                notes[i]->markDirty();
                notes[i]->markSynthDirty();
            }
        }
        if (f0Array)
        {
            for (const auto &e : f0Edits)
            {
                if (e.idx >= 0 && e.idx < static_cast<int>(f0Array->size()))
                    (*f0Array)[e.idx] = e.oldF0;
            }
        }
        if (onNotesChanged)
            onNotesChanged(notes);
    }

    void redo() override
    {
        for (size_t i = 0; i < notes.size() && i < oldMidis.size() && i < newSources.size(); ++i)
        {
            if (notes[i])
            {
                NotePitch::restore(*notes[i], oldMidis[i] + pitchDelta, newSources[i]);
                notes[i]->markDirty();
                notes[i]->markSynthDirty();
            }
        }
        if (f0Array)
        {
            for (const auto &e : f0Edits)
            {
                if (e.idx >= 0 && e.idx < static_cast<int>(f0Array->size()))
                    (*f0Array)[e.idx] = e.newF0;
            }
        }
        if (onNotesChanged)
            onNotesChanged(notes);
    }

    juce::String getName() const override { return "Drag Multiple Notes"; }

private:
    std::vector<Note *> notes;
    std::vector<float> *f0Array;
    std::vector<float> oldMidis;
    float pitchDelta;
    std::vector<F0FrameEdit> f0Edits;
    std::function<void(const std::vector<Note *> &)> onNotesChanged;
    std::vector<float> oldSources;
    std::vector<float> newSources;
};

/**
 * Action for nudging selected notes by keyboard (up/down, octave).
 */
class MultiNoteMidiNudgeAction : public UndoableAction
{
public:
    // oldSources/newSources: Correct Pitch references before and after the
    // move, one per note (see NotePitch).
    MultiNoteMidiNudgeAction(std::vector<Note *> notes,
                             std::vector<float> oldMidis,
                             std::vector<float> newMidis,
                             std::function<void(const std::vector<Note *> &)> onNotesChanged,
                             std::vector<float> oldSources,
                             std::vector<float> newSources)
        : notes(std::move(notes)),
          oldMidis(std::move(oldMidis)),
          newMidis(std::move(newMidis)),
          onNotesChanged(std::move(onNotesChanged)),
          oldSources(std::move(oldSources)),
          newSources(std::move(newSources)) {}

    void undo() override
    {
        for (size_t i = 0; i < notes.size() && i < oldMidis.size() && i < oldSources.size(); ++i)
        {
            if (!notes[i])
                continue;
            NotePitch::restore(*notes[i], oldMidis[i], oldSources[i]);
            notes[i]->markDirty();
            notes[i]->markSynthDirty();
        }
        if (onNotesChanged)
            onNotesChanged(notes);
    }

    void redo() override
    {
        for (size_t i = 0; i < notes.size() && i < newMidis.size() && i < newSources.size(); ++i)
        {
            if (!notes[i])
                continue;
            NotePitch::restore(*notes[i], newMidis[i], newSources[i]);
            notes[i]->markDirty();
            notes[i]->markSynthDirty();
        }
        if (onNotesChanged)
            onNotesChanged(notes);
    }

    juce::String getName() const override { return "Nudge Note Pitch"; }

private:
    std::vector<Note *> notes;
    std::vector<float> oldMidis;
    std::vector<float> newMidis;
    std::function<void(const std::vector<Note *> &)> onNotesChanged;
    std::vector<float> oldSources;
    std::vector<float> newSources;
};

/**
 * Undoable pitch macro, including note centers and drift scales. This
 * preserves the per-project Pitch Center setting shown by the dialog.
 */
class PitchCenterCorrectionAction : public UndoableAction
{
public:
    using ChangeCallback = std::function<void(float, const std::vector<Note *> &)>;

    PitchCenterCorrectionAction(std::vector<Note *> notes,
                                std::vector<float> oldMidis,
                                std::vector<float> newMidis,
                                std::vector<float> oldDrifts,
                                std::vector<float> newDrifts,
                                float oldPitchCenter,
                                float newPitchCenter,
                                ChangeCallback onChanged = nullptr)
        : notes(std::move(notes)), oldMidis(std::move(oldMidis)),
          newMidis(std::move(newMidis)), oldDrifts(std::move(oldDrifts)),
          newDrifts(std::move(newDrifts)), oldPitchCenter(oldPitchCenter),
          newPitchCenter(newPitchCenter), onChanged(std::move(onChanged)) {}

    void undo() override { apply(oldMidis, oldDrifts, oldPitchCenter); }
    void redo() override { apply(newMidis, newDrifts, newPitchCenter); }
    juce::String getName() const override { return "Pitch Macro"; }

private:
    void apply(const std::vector<float> &midis, const std::vector<float> &drifts, float pitchCenter)
    {
        for (size_t i = 0; i < notes.size() && i < midis.size(); ++i)
        {
            if (!notes[i]) continue;
            NotePitch::applyCorrection(*notes[i], midis[i]);
            notes[i]->setPitchDrift(drifts[i]);
            notes[i]->markDirty();
            notes[i]->markSynthDirty();
        }
        if (onChanged) onChanged(pitchCenter, notes);
    }

    std::vector<Note *> notes;
    std::vector<float> oldMidis, newMidis;
    std::vector<float> oldDrifts, newDrifts;
    float oldPitchCenter = 0.0f, newPitchCenter = 0.0f;
    ChangeCallback onChanged;
};
