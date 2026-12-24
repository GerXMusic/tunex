#pragma once

#include "../JuceHeader.h"
#include "Note.h"
#include "MidiGuide.h"
#include <cstdint>
#include <optional>
#include <vector>
#include <memory>
#include <utility>

class DocumentNoteSelection;

/**
 * Container for audio data and extracted features.
 */
struct AudioData
{
    struct SegmentDebugEvent
    {
        int startFrame = 0;
        int endFrame = 0;
        int attachedStartFrame = 0;
        float midiNote = 0.0f;
        bool isRest = false;
        float durationSeconds = 0.0f;
        int durationFrames = 0;
    };

    struct SegmentDebugChunk
    {
        int chunkIndex = 0;
        int startFrame = 0;
        int endFrame = 0;
        int shortRestThreshold = 0;
        std::vector<SegmentDebugEvent> events;
    };

    juce::AudioBuffer<float> waveform;
    juce::AudioBuffer<float> originalWaveform; // pristine copy for blend (never modified after analysis)

    int sampleRate = 44100;
    double timelineOffsetSeconds = 0.0;
    // Absolute host-timeline ranges occupied by ARA playback regions.
    // Empty for standalone/non-ARA projects.
    std::vector<std::pair<double, double>> playbackRegionRanges;

    // Extracted features
    std::vector<std::vector<float>> melSpectrogram;      // [T, NUM_MELS]
    // Pitch analysis stages, all aligned to the vocoder/mel frame grid.
    std::vector<float> rawF0;                            // [T] detector observations (0 = unvoiced)
    std::vector<float> cleanedF0;                        // [T] rawF0 after isolated-jump repair
    std::vector<float> denseF0;                          // [T] cleanedF0 with log-domain UV interpolation
    std::vector<float> f0;                               // [T] current composed/edited dense F0
    std::vector<float> baseF0;                           // [T] (cached base pitch in Hz)
    std::vector<float> basePitch;                        // [T] base pitch in MIDI (dense)
    std::vector<float> deltaPitch;                       // [T] delta pitch in MIDI (dense)
    std::vector<bool> voicedMask;                        // [T] uv mask (true = voiced, F0-based)
    std::vector<bool> vadMask;                           // [T] energy-based VAD (true = has audio energy, captures consonants)
    std::vector<std::pair<int, int>> segmentChunkRanges; // [N] GAME slicer chunks in frame range [start, end)
    std::vector<SegmentDebugChunk> segmentDebugChunks;   // raw GAME outputs for debug visualization

    float getDuration() const
    {
        if (waveform.getNumSamples() == 0)
            return 0.0f;
        return static_cast<float>(waveform.getNumSamples()) / sampleRate;
    }

    int getNumFrames() const
    {
        return static_cast<int>(melSpectrogram.size());
    }
};

/**
 * Loop playback range in seconds.
 */
struct LoopRange
{
    double startSeconds = 0.0;
    double endSeconds = 0.0;
    bool enabled = false;

    bool isValid() const { return enabled && endSeconds > startSeconds; }
};

/**
 * Scale mode used for piano-roll grid coloring.
 */
enum class ScaleMode : int
{
    None = -1,
    Chromatic = 0,
    Major,
    Minor,
    Blues,
    Dorian,
    HarmonicMinor,
    Locrian,
    Lydian,
    MajorPentatonic,
    MelodicMinor,
    MinorPentatonic,
    Mixolydian,
    Phrygian,
    PhrygianDominant,
    WholeTone
};

enum class DragSnapMode : int
{
    Chromatic = 0,
    Scale
};

/**
 * Timeline ruler mode.
 */
enum class TimelineDisplayMode : int
{
    Beats = 0,
    Time
};

/**
 * Beat-grid subdivision expressed as note denominator (1/x).
 */
enum class TimelineGridDivision : int
{
    Whole = 1,
    Half = 2,
    Quarter = 4,
    Eighth = 8,
    Sixteenth = 16,
    ThirtySecond = 32,
    // 0.6.6: ternary (triplet) subdivisions. Values are distinct ids kept in
    // the project/config JSON; the note ratio lives in
    // timelineGridQuarterNotesFor().
    HalfTriplet = 128,
    QuarterTriplet = 256,
    EighthTriplet = 512,
    SixteenthTriplet = 1024,
    ThirtySecondTriplet = 2048
};

inline bool isTimelineGridTriplet(TimelineGridDivision division)
{
    switch (division)
    {
    case TimelineGridDivision::HalfTriplet:
    case TimelineGridDivision::QuarterTriplet:
    case TimelineGridDivision::EighthTriplet:
    case TimelineGridDivision::SixteenthTriplet:
    case TimelineGridDivision::ThirtySecondTriplet:
        return true;
    default:
        return false;
    }
}

inline double timelineGridQuarterNotesFor(TimelineGridDivision division)
{
    constexpr double triplet = 2.0 / 3.0;
    switch (division)
    {
    case TimelineGridDivision::Whole:              return 4.0;
    case TimelineGridDivision::Half:               return 2.0;
    case TimelineGridDivision::Quarter:            return 1.0;
    case TimelineGridDivision::Eighth:             return 0.5;
    case TimelineGridDivision::Sixteenth:          return 0.25;
    case TimelineGridDivision::ThirtySecond:       return 0.125;
    case TimelineGridDivision::HalfTriplet:        return 2.0 * triplet;
    case TimelineGridDivision::QuarterTriplet:     return 1.0 * triplet;
    case TimelineGridDivision::EighthTriplet:      return 0.5 * triplet;
    case TimelineGridDivision::SixteenthTriplet:   return 0.25 * triplet;
    case TimelineGridDivision::ThirtySecondTriplet:return 0.125 * triplet;
    }
    return 1.0;
}

inline const char* timelineGridDivisionLabel(TimelineGridDivision division)
{
    switch (division)
    {
    case TimelineGridDivision::Whole:               return "1/1";
    case TimelineGridDivision::Half:                return "1/2";
    case TimelineGridDivision::Quarter:             return "1/4";
    case TimelineGridDivision::Eighth:              return "1/8";
    case TimelineGridDivision::Sixteenth:           return "1/16";
    case TimelineGridDivision::ThirtySecond:        return "1/32";
    case TimelineGridDivision::HalfTriplet:         return "1/2T";
    case TimelineGridDivision::QuarterTriplet:      return "1/4T";
    case TimelineGridDivision::EighthTriplet:       return "1/8T";
    case TimelineGridDivision::SixteenthTriplet:    return "1/16T";
    case TimelineGridDivision::ThirtySecondTriplet: return "1/32T";
    }
    return "1/4";
}

inline bool isValidTimelineGridDivisionValue(int value)
{
    switch (static_cast<TimelineGridDivision>(value))
    {
    case TimelineGridDivision::Whole:
    case TimelineGridDivision::Half:
    case TimelineGridDivision::Quarter:
    case TimelineGridDivision::Eighth:
    case TimelineGridDivision::Sixteenth:
    case TimelineGridDivision::ThirtySecond:
    case TimelineGridDivision::HalfTriplet:
    case TimelineGridDivision::QuarterTriplet:
    case TimelineGridDivision::EighthTriplet:
    case TimelineGridDivision::SixteenthTriplet:
    case TimelineGridDivision::ThirtySecondTriplet:
        return true;
    default:
        return false;
    }
}

struct MacroParameters
{
    // Defaults follow VariAudio use: the scale is shown and pitch drags snap
    // (Absolute in the inspector).
    ScaleMode scaleMode = ScaleMode::Major;
    int projectKeyRoot = 0;
    ScaleMode projectKeyMode = ScaleMode::Major;
    bool projectKeyInitialized = false;
    int pitchReferenceHz = 440;
    bool snapToSemitones = true;
    DragSnapMode dragSnapMode = DragSnapMode::Chromatic;
    TimelineDisplayMode timelineDisplayMode = TimelineDisplayMode::Beats;
    int timelineBeatNumerator = 4;
    int timelineBeatDenominator = 4;
    double timelineTempoBpm = 120.0;
    TimelineGridDivision timelineGridDivision = TimelineGridDivision::Quarter;
    bool timelineSnapCycle = false;
};

/**
 * Project data container.
 */
class Project
{
public:
    Project();
    ~Project() = default;

    // Presentation state saved with the project; zero size uses app defaults.
    int uiWidth = 0;
    int uiHeight = 0;
    bool thumbnailVisible = false;

    // File operations
    void setFilePath(const juce::File &file) { filePath = file; }
    juce::File getFilePath() const { return filePath; }
    void setProjectFilePath(const juce::File &file) { projectFilePath = file; }
    juce::File getProjectFilePath() const { return projectFilePath; }
    void setAudioSha256(const juce::String &sha) { audioSha256 = sha; }
    juce::String getAudioSha256() const { return audioSha256; }
    juce::String getName() const { return name; }
    void setName(const juce::String &n) { name = n; }

    // Audio data
    AudioData &getAudioData() { return audioData; }
    const AudioData &getAudioData() const { return audioData; }

    // Notes
    std::vector<Note> &getNotes() { return notes; }
    const std::vector<Note> &getNotes() const { return notes; }
    // N9 (D-349): returns the inserted note, which is not always the last one:
    // the vector stays sorted by start frame.
    Note *addNote(Note note);
    void clearNotes() { notes.clear(); }

    // D-311: MIDI guides materialized in the project. Song-level, stored in
    // quarters, never read during render. Additive JSON key "midiGuides".
    std::vector<GuideSource> &getMidiGuides() { return midiGuides; }
    const std::vector<GuideSource> &getMidiGuides() const { return midiGuides; }
    void setMidiGuides(std::vector<GuideSource> guides)
    {
        midiGuides = std::move(guides);
        modified = true;
    }

    Note *getNoteAtFrame(int frame);
    std::vector<Note *> getNotesInRange(int startFrame, int endFrame);
    std::vector<Note *> getSelectedNotes();
    bool removeNoteByStartFrame(int startFrame);
    std::vector<Note *> getDirtyNotes();
    // A completed render clears the dirty flags on the project it rendered.
    // The persistent project must take that state back as well, or the next
    // edit re-renders every note and untouched blocks stop being bit-exact.
    void applyRenderedNoteState(const Project &rendered);
    // A dirty note is restored from the pristine source only when it is
    // neutral *and* no project-wide edit (pitch/formant) or per-note engine
    // choice changes what should be rendered. Otherwise the neutral reset
    // would overwrite the very synthesis the edit asked for.
    bool shouldResetNeutralNoteToOriginal(const Note &note) const;
    // D-248: predicado unico de "esta nota tiene una edicion audible". Lo usan
    // hasRegionEdits, markEditedNotesDirty y el reset. El motor explicito y el
    // mute cuentan: antes solo se miraba isNeutralForOriginalWaveform() (que no
    // conoce el motor) y un cambio solo de motor no marcaba nada.
    static bool noteHasAudioRelevantEdit(const Note &note);
    // True when the project's audio differs from the raw ARA source and must
    // therefore be published with the region. It is the inverse of "every
    // note is neutral", extended with the edits that live outside a note's
    // pitch fields: a project-wide pitch/formant offset and an explicit
    // per-note engine choice (the engine changes the rendered timbre even
    // when the note's pitch is untouched).
    bool hasRegionEdits() const;
    void selectAllNotes(bool includeRests = false);
    void deselectAllNotes();
    // N9 (D-349): the document selection owns the selection. When the document
    // is published it points at its set here, so this item's select-all /
    // deselect-all are set changes; nullptr means clip mode (or an item no
    // window shows), where this project's flags are their own truth. Never
    // freed here, and the set detaches itself before it goes away.
    DocumentNoteSelection *noteSelection = nullptr;
    void clearAllDirty();
    // D-251 (S4): limpia solo lo que este pase renderizó. Una edición que
    // llega mientras el render está en vuelo no estaba en @p dirtyNotes y
    // conserva su dirty; el rango F0 solo se limpia si nadie lo extendió
    // (setF0DirtyRange solo crece), así que una edición nueva lo deja puesto
    // para el pase siguiente.
    void clearDirtyForPass(const std::vector<std::pair<int, std::uint64_t>>
                               &dirtyNotes,
                           int f0Start, int f0End,
                           std::uint64_t f0Revision);

    // Global settings
    float getGlobalPitchOffset() const { return globalPitchOffset; }
    void setGlobalPitchOffset(float offset) { globalPitchOffset = offset; }

    // D-260 (S5): bypass del editor. Es estado del documento, no un flag
    // estatico: al activarlo se publica el original con un crossfade corto en
    // los bordes de la region, y al apagarlo vuelve el procesado.
    bool isBypassProcessing() const { return bypassProcessing; }
    void setBypassProcessing(bool value)
    {
        if (bypassProcessing != value)
        {
            bypassProcessing = value;
            modified = true;
        }
    }
    // Buffer autoritativo para el publish (procesado u original con crossfade).
    juce::AudioBuffer<float> buildPublishAudio() const;
    // 0.5.9 (D-494): buffer que se persiste como audio editado. Es el render
    // procesado, sin la vista de bypass: guardar con bypass activo no puede
    // convertir el original en el audio del archivo.
    juce::AudioBuffer<float> buildPersistenceAudio() const;

    // 0.5.9 (D-494): revisión del modelo (huella de notas y parámetros
    // audibles) y revisión del modelo que produjo el audio persistido. Se
    // guardan en el archivo para decidir si el audio está vigente al cargar.
    std::uint64_t computeModelFingerprint() const;
    std::uint64_t getModelRevision() const { return modelRevision; }
    void setModelRevision(std::uint64_t revision) { modelRevision = revision; }
    std::uint64_t getAudioRevision() const { return audioRevision; }
    void setAudioRevision(std::uint64_t revision) { audioRevision = revision; }

    float getFormantShift() const { return formantShift; }
    void setFormantShift(float shift) { formantShift = shift; }

    float getVolume() const { return volume; }
    void setVolume(float vol) { volume = vol; }

    // Engine this document was last rendered with (D-174, I-19). Absent in
    // documents written before the field existed and in fresh projects: those
    // follow the process/user preference, which stays the default for new
    // work. Once the user picks an engine for a document, the choice travels
    // inside the Project (and therefore inside the ARA/plugin archive), so a
    // second document with a different engine is not overwritten by whichever
    // one was modified last.
    const std::optional<SynthesisEngineType> &getSynthesisEngine() const
    {
        return synthesisEngine;
    }
    void setSynthesisEngine(SynthesisEngineType type)
    {
        synthesisEngine = type;
        modified = true;
    }
    void clearSynthesisEngine() { synthesisEngine.reset(); }

    // Per-project pitch-center correction strength (0-100%).  ARA regions
    // carry their own Project, so this remains independent per region.
    float getPitchCenter() const { return pitchCenter; }
    void setPitchCenter(float amount)
    {
        const float normalized = juce::jlimit(0.0f, 100.0f, amount);
        if (std::abs(pitchCenter - normalized) > 0.0001f)
        {
            pitchCenter = normalized;
            modified = true;
        }
    }

    // Get adjusted F0 with all modifications applied
    std::vector<float> getAdjustedF0() const;

    // Get adjusted F0 for a specific frame range
    std::vector<float> getAdjustedF0ForRange(int startFrame, int endFrame) const;

    // D-285/2, corregido en D-286: cuanto se desvia la BASE (la curva que se
    // construye solo con los centros de las notas) del centro de cada nota, en
    // semitonos. Cero con un proyecto consistente; ~el salto si la base quedo
    // desfasada de las notas (por ejemplo tras restaurar un archivo).
    // NO mide la curva compuesta (base + delta): la vibracion, el portamento y
    // el drift viven en el delta y son legitimos; medirlos convertia un
    // proyecto sano en "desfasado". Si falta la base, cae a la curva compuesta.
    float maxCurveNotesDisagreement() const;

    // Get frame range that needs resynthesis (based on dirty notes)
    // Returns {-1, -1} if no dirty notes
    std::pair<int, int> getDirtyFrameRange() const;

    // Check if any notes are dirty
    bool hasDirtyNotes() const;

    // Mark every note whose edits reach the audio (the inverse of
    // Note::isNeutralForOriginalWaveform) for re-rendering, and set the F0
    // dirty range over their span exactly as an edit of those notes would.
    // Used when the rendering engine changes: the audio was made by the
    // previous engine, so the same notes must be rendered again by the new
    // one. A project-wide pitch offset or formant shift reaches every note.
    // Returns the number of notes marked; nothing is marked when it is 0.
    int markEditedNotesDirty();

    // OBSOLETO desde D-292 (no gobierna el render): el recorrido por bloques
    // vive ahora en renderPlan::Plan, inmutable por cadena. Se conserva porque
    // markEditedNotesDirty sigue construyendo el plan por compatibilidad y
    // porque el test de D-289 lo inspecciona; el backend ya no lo lee.
    bool hasEditedBlockPlan() const;
    bool nextEditedBlockRange(int &startFrame, int &endFrame);

    // D-197: edited notes are grouped into blocks separated by D-129 silence.
    // Only one block is marked dirty per render, so two distant edits no
    // longer force a single render spanning the whole gap between them.

    // F0 curve dirty tracking (for pitch tools and undo/redo)
    void setF0DirtyRange(int startFrame, int endFrame);

    // The one F0 dirty range for note edits that re-render audio (pitch drag,
    // nudge, snap, pitch macro, pitch tools, formant, curve drawing) and for
    // their undo, redo and Restore. Pass the edited notes' own frame span; it
    // is padded by 60 frames each side. This range sets the synthesiser's
    // render window, so an edit, its undo and its Restore must mark it the
    // same way or the re-rendered audio around the note differs and clicks.
    void markNoteEditDirtyRange(int startFrame, int endFrame);
    void clearF0DirtyRange();
    bool hasF0DirtyRange() const;
    std::pair<int, int> getF0DirtyRange() const;
    std::uint64_t getF0DirtyRevision() const { return f0DirtyRevision; }

    // Modified state
    bool isModified() const { return modified; }
    void setModified(bool mod) { modified = mod; }

    // Loop range
    const LoopRange &getLoopRange() const { return loopRange; }
    void setLoopRange(double startSeconds, double endSeconds);
    void setLoopEnabled(bool enabled);
    void clearLoopRange();

    // Piano-roll scale visualization
    ScaleMode getScaleMode() const {
        const auto mode = macroParameters->scaleMode;
        return mode == ScaleMode::None || mode == ScaleMode::Chromatic ? mode : getPreferredScaleMode();
    }
    void setScaleMode(ScaleMode mode);
    ScaleMode getPreferredScaleMode() const { return useProjectKey ? getProjectKeyMode() : preferredScaleMode; }
    void setPreferredScaleMode(ScaleMode mode);
    int getScaleRootNote() const { return useProjectKey ? getProjectKeyRoot() : scaleRootNote; }
    void setScaleRootNote(int noteInOctave);
    // 0.4.0 (V4): a detection exists only when the evidence rule passed. The
    // default (Do mayor) is NOT a detection, so a project that never qualified
    // shows "no estimate" instead of inventing a key.
    void setDetectedKey(int root, ScaleMode mode) {
        detectedKeyRoot = juce::jlimit(0, 11, root);
        detectedKeyMode = mode;
        detectedKeyValid = true;
        modified = true;
    }
    void setDetectedKeyInvalid() {
        if (!detectedKeyValid)
            return;
        detectedKeyValid = false;
        modified = true;
    }
    bool hasDetectedKey() const { return detectedKeyValid; }
    int getDetectedScaleRootNote() const { return detectedKeyRoot; }
    ScaleMode getDetectedScaleMode() const { return detectedKeyMode; }
    int getRegionKeyRoot() const { return scaleRootNote; }
    ScaleMode getRegionKeyMode() const { return preferredScaleMode; }
    bool getUseProjectKey() const { return useProjectKey; }
    void setUseProjectKey(bool inherit);
    int getProjectKeyRoot() const { return macroParameters->projectKeyRoot; }
    ScaleMode getProjectKeyMode() const { return macroParameters->projectKeyMode; }
    void setProjectKey(int root, ScaleMode mode);

    int getPitchReferenceHz() const { return macroParameters->pitchReferenceHz; }
    void setPitchReferenceHz(int hz);
    bool getSnapToSemitones() const { return macroParameters->snapToSemitones; }
    void setSnapToSemitones(bool enabled);
    DragSnapMode getDragSnapMode() const { return macroParameters->dragSnapMode; }
    void setDragSnapMode(DragSnapMode mode);

    // Timeline/grid settings
    TimelineDisplayMode getTimelineDisplayMode() const { return macroParameters->timelineDisplayMode; }
    void setTimelineDisplayMode(TimelineDisplayMode mode);
    int getTimelineBeatNumerator() const { return macroParameters->timelineBeatNumerator; }
    int getTimelineBeatDenominator() const { return macroParameters->timelineBeatDenominator; }
    void setTimelineBeatSignature(int numerator, int denominator);
    double getTimelineTempoBpm() const { return macroParameters->timelineTempoBpm; }
    void setTimelineTempoBpm(double bpm);
    TimelineGridDivision getTimelineGridDivision() const { return macroParameters->timelineGridDivision; }
    void setTimelineGridDivision(TimelineGridDivision division);
    bool getTimelineSnapCycle() const { return macroParameters->timelineSnapCycle; }
    void setTimelineSnapCycle(bool enabled);

    std::shared_ptr<MacroParameters> getMacroParameters() const
    {
        return macroParameters;
    }
    void setMacroParameters(std::shared_ptr<MacroParameters> parameters);

private:
    juce::String name = "Untitled";
    juce::File filePath;
    juce::File projectFilePath;
    juce::String audioSha256;

    AudioData audioData;
    std::vector<Note> notes;
    // D-311: materialized MIDI guides (quarters, song level).
    std::vector<GuideSource> midiGuides;

    float globalPitchOffset = 0.0f;
    float formantShift = 0.0f;
    // D-260: bypass del editor (estado del documento).
    bool bypassProcessing = false;
    float volume = 0.0f; // dB
    float pitchCenter = 0.0f;

    // Per-document engine choice; absent = follow the shared preference.
    std::optional<SynthesisEngineType> synthesisEngine;

    // F0 direct edit dirty range
    int f0DirtyStart = -1;
    int f0DirtyEnd = -1;
    // D-253: revisión del rango F0 para el cierre por pase.
    std::uint64_t f0DirtyRevision = 0;

    // D-197 (OBSOLETO desde D-292): plan padded del ultimo markEditedNotesDirty.
    // El render ya no lo consume: usa renderPlan::Plan, inmutable por cadena.
    std::vector<std::pair<int, int>> editedBlockRanges;
    int editedBlockCursor = -1;

    bool modified = false;

    // 0.5.9 (D-494): revisiones de modelo/audio persistidas con el archivo.
    std::uint64_t modelRevision = 0;
    std::uint64_t audioRevision = 0;

    LoopRange loopRange;
    bool useProjectKey = true;
    int detectedKeyRoot = 0;
    ScaleMode detectedKeyMode = ScaleMode::Major;
    bool detectedKeyValid = false;
    ScaleMode preferredScaleMode = ScaleMode::Major;
    int scaleRootNote = 0; // 0 = C, 1 = C#, ..., 11 = B
    std::shared_ptr<MacroParameters> macroParameters;
};

