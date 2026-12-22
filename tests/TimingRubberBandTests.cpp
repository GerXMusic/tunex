// 0.6.0: ediciones de tiempo con Rubber Band R3 sobre el camino real del
// sintetizador (IncrementalSynthesizer + TimingAction), sin modelos ONNX.
//
// Comprueba:
//   1. Estirar una nota (mover sus dos fronteras) con PSOLA y con Pitchcore:
//      el ataque audible cae en la nueva posicion, las notas vecinas quedan
//      intactas y ambos motores producen el mismo audio (tiempo puro = R3
//      directo, sin rodeo por el motor).
//   2. La misma edicion mas +2 st en la nota: los dos motores siguen poniendo
//      el ataque en su sitio y la F0 del interior sube ~2 st. El motor recibe
//      la fuente ya alineada y solo aplica tono.

#include "../Source/Audio/Synthesis/IncrementalSynthesizer.h"
#include "../Source/Audio/Vocoder.h"
#include "../Source/Audio/DSP/MelSpectrogram.h"
#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Models/Project.h"
#include "../Source/Undo/TimingAction.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

constexpr int kRate = SAMPLE_RATE; // 44100
constexpr int kHop = HOP_SIZE;     // 512
constexpr int kTotalFrames = 340;

struct SynthNote { int start; int end; float midi; };
const std::vector<SynthNote> kNotes = {
    {40, 80, 57.0f},   // A3
    {95, 140, 59.0f},  // B3 (la que se estira)
    {150, 200, 62.0f}, // D4
    {215, 260, 57.0f}, // A3
};

double midiHz(double midi) {
    return 440.0 * std::pow(2.0, (midi - 69.0) / 12.0);
}

juce::AudioBuffer<float> makePhrase() {
    juce::AudioBuffer<float> buffer(1, kTotalFrames * kHop);
    buffer.clear();
    const int fade = kRate / 200; // 5 ms
    for (const auto &note : kNotes) {
        const double frequency = midiHz(note.midi);
        const int first = note.start * kHop;
        const int last = note.end * kHop;
        double phase = 0.0;
        for (int i = first; i < last; ++i) {
            phase += 2.0 * 3.14159265358979323846 * frequency / kRate;
            float value = 0.30f * static_cast<float>(std::sin(phase)) +
                          0.12f * static_cast<float>(std::sin(2.0 * phase)) +
                          0.06f * static_cast<float>(std::sin(3.0 * phase));
            if (i - first < fade)
                value *= static_cast<float>(i - first) / static_cast<float>(fade);
            if (last - 1 - i < fade)
                value *= static_cast<float>(last - 1 - i) / static_cast<float>(fade);
            buffer.setSample(0, i, value);
        }
    }
    return buffer;
}

Project makeProject() {
    Project project;
    auto &audio = project.getAudioData();
    audio.sampleRate = kRate;
    const auto phrase = makePhrase();
    audio.originalWaveform.makeCopyOf(phrase);
    audio.waveform.makeCopyOf(phrase);
    audio.melSpectrogram.assign(static_cast<size_t>(kTotalFrames),
                                std::vector<float>(NUM_MELS, 1.0f));
    audio.denseF0.assign(static_cast<size_t>(kTotalFrames), 0.0f);
    audio.voicedMask.assign(static_cast<size_t>(kTotalFrames), false);
    audio.f0.assign(static_cast<size_t>(kTotalFrames), 0.0f);
    for (const auto &note : kNotes) {
        for (int frame = note.start; frame < note.end; ++frame) {
            audio.voicedMask[static_cast<size_t>(frame)] = true;
            audio.denseF0[static_cast<size_t>(frame)] =
                static_cast<float>(midiHz(note.midi));
        }
        Note n(note.start, note.end, note.midi);
        n.setOriginalMidiNote(note.midi);
        n.setOriginalDeltaPitch(std::vector<float>(note.end - note.start, 0.0f));
        project.addNote(n);
    }
    for (int frame = 0; frame < kTotalFrames; ++frame)
        audio.f0[static_cast<size_t>(frame)] = audio.denseF0[static_cast<size_t>(frame)];
    PitchCurveProcessor::rebuildBaseFromNotes(project);
    return project;
}

// Frase legato: dos notas del mismo tono y fase continua que comparten la
// frontera 80. Sirve para medir la costura cuando esa frontera se mueve.
Project makeLegatoProject() {
    Project project;
    auto &audio = project.getAudioData();
    audio.sampleRate = kRate;
    juce::AudioBuffer<float> buffer(1, kTotalFrames * kHop);
    buffer.clear();
    const double frequency = midiHz(59.0);
    double phase = 0.0;
    const int first = 40 * kHop;
    const int last = 120 * kHop;
    const int fade = kRate / 200;
    for (int i = first; i < last; ++i) {
        phase += 2.0 * 3.14159265358979323846 * frequency / kRate;
        float value = 0.30f * static_cast<float>(std::sin(phase)) +
                      0.12f * static_cast<float>(std::sin(2.0 * phase)) +
                      0.06f * static_cast<float>(std::sin(3.0 * phase));
        if (i - first < fade)
            value *= static_cast<float>(i - first) / static_cast<float>(fade);
        if (last - 1 - i < fade)
            value *= static_cast<float>(last - 1 - i) / static_cast<float>(fade);
        buffer.setSample(0, i, value);
    }
    audio.originalWaveform.makeCopyOf(buffer);
    audio.waveform.makeCopyOf(buffer);
    audio.melSpectrogram.assign(static_cast<size_t>(kTotalFrames),
                                std::vector<float>(NUM_MELS, 1.0f));
    audio.denseF0.assign(static_cast<size_t>(kTotalFrames), 0.0f);
    audio.voicedMask.assign(static_cast<size_t>(kTotalFrames), false);
    audio.f0.assign(static_cast<size_t>(kTotalFrames), 0.0f);
    for (int frame = 40; frame < 120; ++frame) {
        audio.voicedMask[static_cast<size_t>(frame)] = true;
        audio.denseF0[static_cast<size_t>(frame)] = static_cast<float>(frequency);
        audio.f0[static_cast<size_t>(frame)] = static_cast<float>(frequency);
    }
    for (int index = 0; index < 2; ++index) {
        const int start = index == 0 ? 40 : 80;
        const int end = index == 0 ? 80 : 120;
        Note note(start, end, 59.0f);
        note.setOriginalMidiNote(59.0f);
        note.setOriginalDeltaPitch(std::vector<float>(end - start, 0.0f));
        project.addNote(note);
    }
    PitchCurveProcessor::rebuildBaseFromNotes(project);
    return project;
}

// Estira la nota 1 de [95,140) a [90,148) por el mismo camino que el raton:
// TimingAction/applyNoteTimingStates (marca dirty y reconstruye la curva).
void stretchNoteOne(Project &project) {
    auto &note = project.getNotes()[1];
    std::vector<NoteTimingState> before{NoteTimingState::capture(note)};
    note.setStartFrame(90);
    note.setEndFrame(148);
    note.markDirty();
    note.markSynthDirty();
    PitchCurveProcessor::rebuildBaseFromNotes(project);
    project.setF0DirtyRange(80 - 24, 160 + 24);
}

bool renderAndWait(Project &project, SynthesisEngineType engine,
                   Vocoder *vocoder = nullptr) {
    IncrementalSynthesizer synth;
    synth.setProject(&project);
    if (vocoder != nullptr)
        synth.setVocoder(vocoder);
    synth.setSynthesisEngine(engine);
    for (auto &note : project.getNotes())
        note.clearDirty();
    project.setF0DirtyRange(0, static_cast<int>(project.getAudioData().denseF0.size()));

    std::atomic<bool> finished{false};
    std::atomic<bool> ok{false};
    synth.synthesizeRegion(nullptr, [&](bool success) {
        ok.store(success);
        finished.store(true);
    });
    const double deadline = juce::Time::getMillisecondCounterHiRes() + 60000.0;
    while (!finished.load() &&
           juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(5);
    return finished.load() && ok.load();
}

// Primer tramo de 1 ms con RMS por encima del 10 % del pico de la busqueda.
int detectOnset(const juce::AudioBuffer<float> &buffer, int fromSample, int toSample) {
    const int n = std::min(buffer.getNumSamples(), toSample);
    const int first = std::max(0, fromSample);
    if (first >= n)
        return -1;
    float peak = 0.0f;
    for (int i = first; i < n; ++i)
        peak = std::max(peak, std::abs(buffer.getSample(0, i)));
    if (peak <= 0.0f)
        return -1;
    const int window = kRate / 1000;
    const float threshold = 0.10f * peak;
    for (int i = first; i + window <= n; i += window / 2) {
        float sumSq = 0.0f;
        for (int k = 0; k < window; ++k) {
            const float s = buffer.getSample(0, i + k);
            sumSq += s * s;
        }
        if (std::sqrt(sumSq / static_cast<float>(window)) > threshold)
            return i;
    }
    return -1;
}

double maxAbsDiff(const juce::AudioBuffer<float> &a,
                  const juce::AudioBuffer<float> &b, int from, int to) {
    double worst = 0.0;
    for (int i = std::max(0, from); i < std::min({to, a.getNumSamples(), b.getNumSamples()}); ++i)
        worst = std::max(worst, std::abs(static_cast<double>(a.getSample(0, i)) -
                                         static_cast<double>(b.getSample(0, i))));
    return worst;
}

// F0 por autocorrelacion normalizada en el centro de un tramo periodico.
double estimateHz(const juce::AudioBuffer<float> &buffer, int fromSample, int toSample) {
    const int length = 4096;
    const int centre = (fromSample + toSample) / 2;
    const int start = std::max(0, std::min(centre - length / 2,
                                          buffer.getNumSamples() - length - 400));
    const float *x = buffer.getReadPointer(0, start);
    double best = -1.0;
    int bestLag = 0;
    // Rango de periodo 147-441 Hz: cubre la nota (247 Hz) y su +2 st (277 Hz)
    // sin caer en el multiplo 2*T, que en ventana corta puntua casi igual.
    for (int lag = 100; lag <= 300; ++lag) {
        double dot = 0.0, e0 = 0.0, e1 = 0.0;
        for (int i = 0; i < length; ++i) {
            const double a = x[i];
            const double b = x[i + lag];
            dot += a * b;
            e0 += a * a;
            e1 += b * b;
        }
        const double score = (e0 > 1e-12 && e1 > 1e-12) ? dot / std::sqrt(e0 * e1) : 0.0;
        if (score > best) {
            best = score;
            bestLag = lag;
        }
    }
    return bestLag > 0 ? static_cast<double>(kRate) / static_cast<double>(bestLag) : 0.0;
}

} // namespace

int main() {
    for (SynthesisEngineType engine :
         {SynthesisEngineType::Psola, SynthesisEngineType::Pitchcore}) {
        const char *name = engine == SynthesisEngineType::Psola ? "PSOLA" : "Pitchcore";

        // 1. Solo tiempo: estirar [95,140) -> [90,148).
        {
            Project project = makeProject();
            const auto original = project.getAudioData().waveform;
            stretchNoteOne(project);
            CHECK(renderAndWait(project, engine));
            const auto &out = project.getAudioData().waveform;
            CHECK(out.getNumSamples() == original.getNumSamples());

            const int onset = detectOnset(out, 88 * kHop, 110 * kHop);
            CHECK(onset >= 0);
            const double errorFrames =
                std::abs(static_cast<double>(onset) - 90.0 * kHop) / kHop;
            std::printf("[%s] solo tiempo: onset %.2f frames, error %.2f frames\n",
                        name, onset / static_cast<double>(kHop), errorFrames);
            CHECK(errorFrames <= 1.0);

            // Vecinas intactas fuera del tramo de la nota estirada (margen de
            // 12 frames para el commit y sus fades).
            const double outsideLeft = maxAbsDiff(out, original, 0, 70 * kHop);
            const double outsideRight = maxAbsDiff(out, original, 160 * kHop,
                                                    kTotalFrames * kHop);
            const double inside = maxAbsDiff(out, original, 91 * kHop, 147 * kHop);
            std::printf("[%s] solo tiempo: diff fuera izq %.3g, der %.3g, dentro %.3g\n",
                        name, outsideLeft, outsideRight, inside);
            // Identidad practicamente exacta: el commit puede redondear 1 ULP
            // (~3e-8, -150 dBFS) al recomponer la mascara fuera del tramo.
            CHECK(outsideLeft <= 1.0e-6);
            CHECK(outsideRight <= 1.0e-6);
            CHECK(inside > 0.01);
        }

        // 2. Tiempo + afinacion: misma nota, ademas +2 st.
        {
            Project project = makeProject();
            stretchNoteOne(project);
            auto &note = project.getNotes()[1];
            note.setPitchOffset(2.0f);
            note.markDirty();
            note.markSynthDirty();
            PitchCurveProcessor::rebuildBaseFromNotes(project);
            CHECK(renderAndWait(project, engine));
            const auto &out = project.getAudioData().waveform;

            const int onset = detectOnset(out, 88 * kHop, 110 * kHop);
            CHECK(onset >= 0);
            const double errorFrames =
                std::abs(static_cast<double>(onset) - 90.0 * kHop) / kHop;
            const double hz = estimateHz(out, 100 * kHop, 138 * kHop);
            const double cents = 1200.0 * std::log2(hz / midiHz(59.0));
            std::printf("[%s] tiempo + 2 st: onset error %.2f frames, F0 %.2f Hz (%+.1f cents)\n",
                        name, errorFrames, hz, cents);
            CHECK(errorFrames <= 1.0);
            CHECK(std::abs(cents - 200.0) < 25.0);
        }
    }

    // 3. Tiempo puro: los dos motores devuelven exactamente lo mismo porque
    //    el pase lo resuelve la etapa comun R3 y no pasa por el motor.
    {
        Project a = makeProject();
        Project b = makeProject();
        stretchNoteOne(a);
        stretchNoteOne(b);
        CHECK(renderAndWait(a, SynthesisEngineType::Psola));
        CHECK(renderAndWait(b, SynthesisEngineType::Pitchcore));
        const double diff = maxAbsDiff(a.getAudioData().waveform,
                                       b.getAudioData().waveform, 0,
                                       kTotalFrames * kHop);
        std::printf("Tiempo puro PSOLA vs Pitchcore: max diff %.3g\n", diff);
        CHECK(diff == 0.0);
    }

    // 3b. Frontera compartida (legato): [40,80)+[80,120) -> [40,90)+[90,120).
    //     La costura en 90 no debe introducir un salto audible.
    {
        Project control = makeLegatoProject();
        Project edited = makeLegatoProject();
        auto &notes = edited.getNotes();
        notes[0].setEndFrame(90);
        notes[0].markDirty();
        notes[0].markSynthDirty();
        notes[1].setStartFrame(90);
        notes[1].markDirty();
        notes[1].markSynthDirty();
        PitchCurveProcessor::rebuildBaseFromNotes(edited);
        edited.setF0DirtyRange(40 - 24, 120 + 24);
        CHECK(renderAndWait(control, SynthesisEngineType::Psola));
        CHECK(renderAndWait(edited, SynthesisEngineType::Psola));

        auto maxJump = [](const juce::AudioBuffer<float> &buffer, int from, int to) {
            double worst = 0.0;
            for (int i = from + 1; i < to; ++i)
                worst = std::max(worst, std::abs(static_cast<double>(buffer.getSample(0, i)) -
                                                 static_cast<double>(buffer.getSample(0, i - 1))));
            return worst;
        };
        const double controlJump =
            maxJump(control.getAudioData().waveform, 86 * kHop, 94 * kHop);
        const double seamJump =
            maxJump(edited.getAudioData().waveform, 86 * kHop, 94 * kHop);
        const int firstOnset = detectOnset(edited.getAudioData().waveform,
                                           38 * kHop, 50 * kHop);
        CHECK(firstOnset >= 0);
        const double onsetError =
            std::abs(static_cast<double>(firstOnset) - 40.0 * kHop) / kHop;
        std::printf("Legato frontera 80->90: salto max control %.4f, costura %.4f; "
                    "onset inicio error %.2f frames\n",
                    controlJump, seamJump, onsetError);
        CHECK(onsetError <= 1.0);
        CHECK(seamJump <= std::max(controlJump * 2.5, controlJump + 0.03));
    }

    // 4. Vocoder (opcional si el modelo esta junto al repo): tiempo + 2 st.
    //    Usa mel real calculado sobre la frase, no la mel constante de los
    //    casos PSOLA/Pitchcore, para que el contexto del vocoder sea valido.
    {
        const juce::File modelDir(TIMING_RB_MODELS_DIR);
        const juce::File model = modelDir.getChildFile("pc_nsf_hifigan.onnx");
        if (model.existsAsFile()) {
            Vocoder vocoder;
            if (vocoder.loadModel(model)) {
                auto prepareProject = []() {
                    Project project = makeProject();
                    auto &audio = project.getAudioData();
                    MelSpectrogram melComputer(kRate, N_FFT, kHop, NUM_MELS, FMIN, FMAX);
                    const auto computed = melComputer.compute(
                        audio.originalWaveform.getReadPointer(0),
                        audio.originalWaveform.getNumSamples(), 1);
                    audio.melSpectrogram.assign(computed.begin(),
                                                computed.begin() + kTotalFrames);
                    stretchNoteOne(project);
                    return project;
                };
                // 4a. Tiempo puro en Vocoder: tambien lo resuelve R3 directo.
                {
                    Project pure = prepareProject();
                    CHECK(renderAndWait(pure, SynthesisEngineType::Vocoder, &vocoder));
                    const int onset = detectOnset(pure.getAudioData().waveform,
                                                  88 * kHop, 110 * kHop);
                    CHECK(onset >= 0);
                    const double errorFrames =
                        std::abs(static_cast<double>(onset) - 90.0 * kHop) / kHop;
                    Project reference = makeProject();
                    stretchNoteOne(reference);
                    CHECK(renderAndWait(reference, SynthesisEngineType::Psola));
                    const double diff = maxAbsDiff(pure.getAudioData().waveform,
                                                   reference.getAudioData().waveform,
                                                   0, kTotalFrames * kHop);
                    std::printf("[Vocoder] solo tiempo: onset error %.2f frames, "
                                "diff vs PSOLA %.3g\n", errorFrames, diff);
                    CHECK(errorFrames <= 1.0);
                    CHECK(diff <= 1.0e-6);
                }
                // 4a-bis. Estirado extremo con Vocoder (25->112 y 12->45
                // tramas, como la nota editada del proyecto Haru): sin saltos
                // de clic en los bordes exteriores ni en la costura.
                {
                    Project diag = makeLegatoProject();
                    auto &da = diag.getAudioData();
                    MelSpectrogram mc(kRate, N_FFT, kHop, NUM_MELS, FMIN, FMAX);
                    const auto comp = mc.compute(da.originalWaveform.getReadPointer(0),
                                                 da.originalWaveform.getNumSamples(), 1);
                    da.melSpectrogram.assign(comp.begin(), comp.begin() + kTotalFrames);
                    auto &dn = diag.getNotes();
                    dn[0].setSrcStartFrame(40); dn[0].setSrcEndFrame(65);
                    dn[0].setStartFrame(40); dn[0].setEndFrame(152);
                    dn[0].markDirty(); dn[0].markSynthDirty();
                    dn[1].setSrcStartFrame(65); dn[1].setSrcEndFrame(77);
                    dn[1].setStartFrame(152); dn[1].setEndFrame(197);
                    dn[1].setPitchOffset(-0.35f);
                    dn[1].markDirty(); dn[1].markSynthDirty();
                    PitchCurveProcessor::rebuildBaseFromNotes(diag);
                    diag.setF0DirtyRange(20, 220);
                    CHECK(renderAndWait(diag, SynthesisEngineType::Vocoder, &vocoder));
                    const auto &out = da.waveform;
                    double worst = 0.0; int worstAt = -1;
                    for (int i = 40 * kHop; i < 197 * kHop; ++i) {
                        const double d = std::abs(static_cast<double>(out.getSample(0, i)) -
                                                  static_cast<double>(out.getSample(0, i - 1)));
                        if (d > worst) { worst = d; worstAt = i; }
                    }
                    double edgeWorst = 0.0;
                    for (int f : {40, 152, 197}) {
                        const int ss = f * kHop;
                        for (int i = ss - 8; i <= ss + 8; ++i)
                            edgeWorst = std::max(edgeWorst,
                                                 std::abs(static_cast<double>(out.getSample(0, i)) -
                                                          static_cast<double>(out.getSample(0, i - 1))));
                    }
                    std::printf("[Vocoder extremo] peor salto %.4f en frame %.3f; bordes %.4f\n",
                                worst, worstAt / static_cast<double>(kHop), edgeWorst);
                    CHECK(worst <= 0.06);
                    CHECK(edgeWorst <= 0.06);
                }

                // 4b. Tiempo + afinacion: R3 alinea y el Vocoder aplica +2 st.
                {
                    Project project = prepareProject();
                    auto &note = project.getNotes()[1];
                    note.setPitchOffset(2.0f);
                    note.markDirty();
                    note.markSynthDirty();
                    PitchCurveProcessor::rebuildBaseFromNotes(project);
                    CHECK(renderAndWait(project, SynthesisEngineType::Vocoder, &vocoder));
                    const auto &out = project.getAudioData().waveform;
                    const int onset = detectOnset(out, 88 * kHop, 112 * kHop);
                    CHECK(onset >= 0);
                    const double errorFrames =
                        std::abs(static_cast<double>(onset) - 90.0 * kHop) / kHop;
                    const double hz = estimateHz(out, 100 * kHop, 138 * kHop);
                    const double cents = 1200.0 * std::log2(hz / midiHz(59.0));
                    std::printf("[Vocoder] tiempo + 2 st: onset error %.2f frames, "
                                "F0 %.2f Hz (%+.1f cents)\n", errorFrames, hz, cents);
                    // El vocoder neuronal tiene su propio transitorio de ataque;
                    // aqui se vigila que el tiempo siga en su sitio (<=2 tramas)
                    // y que el tono objetivo (+2 st) se aplique.
                    CHECK(errorFrames <= 2.0);
                    CHECK(std::abs(cents - 200.0) < 35.0);
                }
            } else {
                std::printf("Vocoder: modelo presente pero no cargo; caso omitido\n");
            }
        } else {
            std::printf("Vocoder: modelo ausente; caso omitido\n");
        }
    }

    // 5. Estirado extremo solo-tiempo (25 -> 112 tramas y 12 -> 45) con el
    //    audio de origen continuando fuera de la nota: el borde exterior debe
    //    cruzar contra la base sin clic (antes daba un salto de 0.16).
    {
        Project p = makeLegatoProject();
        auto &nt = p.getNotes();
        nt[0].setSrcStartFrame(40);
        nt[0].setSrcEndFrame(65);
        nt[0].setStartFrame(40);
        nt[0].setEndFrame(152);
        nt[0].markDirty();
        nt[0].markSynthDirty();
        nt[1].setSrcStartFrame(65);
        nt[1].setSrcEndFrame(77);
        nt[1].setStartFrame(152);
        nt[1].setEndFrame(197);
        nt[1].markDirty();
        nt[1].markSynthDirty();
        PitchCurveProcessor::rebuildBaseFromNotes(p);
        p.setF0DirtyRange(20, 220);
        CHECK(renderAndWait(p, SynthesisEngineType::Psola));
        const auto &out = p.getAudioData().waveform;
        double worst = 0.0; int worstAt = -1;
        for (int i = 40 * kHop; i < 197 * kHop; ++i) {
            const double d = std::abs(static_cast<double>(out.getSample(0, i)) -
                                      static_cast<double>(out.getSample(0, i - 1)));
            if (d > worst) { worst = d; worstAt = i; }
        }
        double endJump = 0.0;
        for (int i = 197 * kHop - 8; i <= 197 * kHop + 8; ++i)
            endJump = std::max(endJump,
                               std::abs(static_cast<double>(out.getSample(0, i)) -
                                        static_cast<double>(out.getSample(0, i - 1))));
        std::printf("[PSOLA extremo] peor salto %.4f en frame %.3f; borde final %.4f\n",
                    worst, worstAt / static_cast<double>(kHop), endJump);
        CHECK(worst <= 0.06);
        CHECK(endJump <= 0.06);
    }

    std::printf("TimingRubberBandTests OK\n");
    return 0;
}
