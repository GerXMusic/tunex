// A1 (D-410) - barra fantasma fuera y color del indicador de render por motor.
//
// Criterio escrito ANTES de medir:
//   - El pase Overlay del piano roll, con el barrido en render y la vista
//     normal (cajon Motor cerrado), no puede cambiar NI UN pixel: el estado
//     del render vive en la barra superior. Antes de A1 dibujaba una linea
//     blanca de 2 px a altura completa y esta prueba lo delata.
//   - Con el cajon Motor abierto se conserva el encendido de bordes: el pase
//     Body dibuja los bordes del motor y el barrido los ilumina.
//   - El color del indicador es por motor: Clasico (PSOLA) azul #4FA8FF,
//     Vocoder rojo #FF4D5A (el rojo de la paleta), Pitchcore amarillo #FFD84D.
//     La paleta D-309 de notas y del cajon no cambia (forEngine sigue con su
//     naranja de vocoder).
//   - Un pase con bloques de varios motores usa el motor con mas bloques; un
//     empate, el motor del documento; sin bloques, Clasico.
//   - El color se aplica al empezar el render y se restaura al cerrarlo, bien
//     o mal; carga y exportacion conservan el color por defecto.
#include "../Source/Audio/EditorController.h"
#include "../Source/Models/EngineBlocks.h"
#include "../Source/Models/Project.h"
#include "../Source/UI/EngineColours.h"
#include "../Source/UI/MainComponent.h"
#include "../Source/UI/PianoRoll/CoordinateMapper.h"
#include "../Source/UI/PianoRoll/NoteRenderer.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/ToolbarComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>
#include <iostream>
#include <vector>

// Friend of MainComponent (see there).
struct MainComponentTestAccess {
  MainComponent &mc;

  static void wire(MainComponent &mc, EditorController &controller,
                   PitchUndoManager &history) {
    mc.editorController = &controller;
    mc.undoManager = &history;
    mc.pianoRoll.setProject(controller.getProject());
    mc.pianoRoll.setUndoManager(&history);
  }

  ToolbarComponent &toolbar() { return mc.toolbar; }
  PianoRollComponent &pianoRoll() { return mc.pianoRoll; }
  void resynthesizeIncremental() { mc.resynthesizeIncremental(); }
};

namespace {

constexpr int kSampleRate = 48000;
constexpr int kHop = HOP_SIZE;
constexpr int kFrames = 620;
constexpr int kNoteStartFrame = 40;
constexpr int kNoteEndFrame = 80;

// Tres frases separadas por silencio (D-129): A de tres notas, B y C de una.
constexpr int kA0 = 40, kA1 = 120, kA2 = 200, kAEnd = 280;
constexpr int kB0 = 320, kBEnd = 400;
constexpr int kC0 = 440, kCEnd = 500;

float midiHz(float midi) {
  return 440.0f * std::pow(2.0f, (midi - 69.0f) / 12.0f);
}

juce::AudioBuffer<float> makeSignal(int frames) {
  juce::AudioBuffer<float> buffer(1, frames * kHop);
  double phase = 0.0;
  for (int i = 0; i < buffer.getNumSamples(); ++i) {
    phase += 2.0 * 3.14159265358979323846 * midiHz(60.0f) / kSampleRate;
    buffer.setSample(0, i, 0.3f * static_cast<float>(std::sin(phase)));
  }
  return buffer;
}

// Senal con voz solo dentro de las frases: los huecos son silencio digital,
// que es lo que D-129 exige para que una frase pueda cambiar de motor.
juce::AudioBuffer<float> makePhraseSignal(int frames) {
  juce::AudioBuffer<float> buffer(1, frames * kHop);
  double phase = 0.0;
  for (int i = 0; i < buffer.getNumSamples(); ++i) {
    const int frame = i / kHop;
    const bool voiced =
        (frame >= kA0 && frame < kAEnd) || (frame >= kB0 && frame < kBEnd) ||
        (frame >= kC0 && frame < kCEnd);
    if (!voiced) {
      phase = 0.0;
      buffer.setSample(0, i, 0.0f);
      continue;
    }
    phase += 2.0 * 3.14159265358979323846 * midiHz(60.0f) / kSampleRate;
    buffer.setSample(0, i, 0.3f * static_cast<float>(std::sin(phase)));
  }
  return buffer;
}

void addNote(Project &project, int start, int end, float midi) {
  Note note(start, end, midi);
  note.setOriginalMidiNote(midi);
  note.setDeltaPitch(std::vector<float>(end - start, 0.0f));
  note.setOriginalDeltaPitch(note.getDeltaPitch());
  project.addNote(note);
}

Project makeProject() {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  const auto signal = makeSignal(kFrames);
  audio.originalWaveform.makeCopyOf(signal);
  audio.waveform.makeCopyOf(signal);
  addNote(project, kNoteStartFrame, kNoteEndFrame, 60.0f);
  return project;
}

Project makePhraseProject() {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  const auto signal = makePhraseSignal(kFrames);
  audio.originalWaveform.makeCopyOf(signal);
  audio.waveform.makeCopyOf(signal);
  addNote(project, kA0, kA1, 57.0f);
  addNote(project, kA1, kA2, 59.0f);
  addNote(project, kA2, kAEnd, 60.0f);
  addNote(project, kB0, kBEnd, 62.0f);
  addNote(project, kC0, kCEnd, 64.0f);
  return project;
}

juce::Image paintOverlay(NoteRenderer &renderer, int width, int height) {
  juce::Image image(juce::Image::ARGB, width, height, true);
  juce::Graphics g(image);
  g.fillAll(juce::Colour(0xFF202020u));
  renderer.draw(g, NoteRenderer::Pass::Overlay, false, width);
  return image;
}

int countDifferentPixels(const juce::Image &left, const juce::Image &right) {
  if (left.getWidth() != right.getWidth() || left.getHeight() != right.getHeight())
    return -1;
  int different = 0;
  for (int y = 0; y < left.getHeight(); ++y)
    for (int x = 0; x < left.getWidth(); ++x)
      if (left.getPixelAt(x, y) != right.getPixelAt(x, y))
        ++different;
  return different;
}

// (a) El pase Overlay con el barrido activo en vista normal no cambia nada.
void testOverlaySweepDrawsNothingInNormalView() {
  Project project = makeProject();
  CoordinateMapper mapper;
  mapper.setPixelsPerSecond(100.0f);
  mapper.setPixelsPerSemitone(6.0f);

  NoteRenderer renderer;
  renderer.setProject(&project);
  renderer.setCoordinateMapper(&mapper);

  const int width = 900;
  const int height = 700;

  renderer.setSweepState(false, 0, 0, 0);
  const auto idle = paintOverlay(renderer, width, height);

  // El rango del barrido cubre la nota: en el peor caso, la barra cae dentro
  // del lienzo, que es justo lo que el usuario veia.
  renderer.setSweepState(true, kNoteStartFrame, kNoteEndFrame, 1);
  const auto sweeping = paintOverlay(renderer, width, height);

  const int different = countDifferentPixels(idle, sweeping);
  std::printf("A1 overlay: %d pixeles distintos con el barrido activo (lim 0)\n",
              different);
  CHECK(different == 0);
}

// (a2) El cajon Motor sigue encendiendo bordes: el pase Body con el barrido
// activo pinta mas pixeles que sin el. Si A1 hubiera apagado tambien el borde,
// esta prueba lo delataria.
void testEngineViewBorderStillLights() {
  Project project = makePhraseProject();
  engineBlocks::VisualBlockMap map = engineBlocks::buildVisualBlocks(
      project.getNotes(), SynthesisEngineType::Psola,
      project.getAudioData().originalWaveform, kSampleRate, kHop);
  CoordinateMapper mapper;
  mapper.setPixelsPerSecond(100.0f);
  mapper.setPixelsPerSemitone(6.0f);

  auto paintBody = [&](NoteRenderer &renderer) {
    juce::Image image(juce::Image::ARGB, 900, 700, true);
    juce::Graphics g(image);
    g.fillAll(juce::Colour(0xFF202020u));
    renderer.draw(g, NoteRenderer::Pass::Body, false, 900);
    return image;
  };

  NoteRenderer idle;  // cuerpo sin barrido, con bordes de motor
  idle.setProject(&project);
  idle.setCoordinateMapper(&mapper);
  idle.setEngineBlockView(true, &map, {});
  idle.setSweepState(false, 0, 0, 0);
  const auto idleImage = paintBody(idle);

  NoteRenderer lit;  // el mismo cuerpo con el barrido de borde
  lit.setProject(&project);
  lit.setCoordinateMapper(&mapper);
  lit.setEngineBlockView(true, &map, {});
  lit.setSweepBorderColour(engineColours::forEngine(SynthesisEngineType::Psola));
  // El barrido arranca en la segunda nota de A: la primera ya quedo detras del
  // borde en el primer frame (fase 0), que es el unico instante medible sin
  // esperar 0,9 s. Asi el encendido se ve en pixeles.
  lit.setSweepState(true, kA1, kAEnd, 1);
  const auto litImage = paintBody(lit);

  const int different = countDifferentPixels(idleImage, litImage);
  std::printf("A1 cajon Motor: %d pixeles de borde encendidos (> 0)\n", different);
  CHECK(different > 0);
}

// (b) La paleta del indicador y la regla de mayoria.
void testIndicatorColoursAndMajority() {
  using Engine = SynthesisEngineType;
  CHECK(engineColours::forRenderIndicator(Engine::Psola) ==
        juce::Colour(0xFF4FA8FFu));
  CHECK(engineColours::forRenderIndicator(Engine::Vocoder) ==
        juce::Colour(0xFFFF4D5Au));
  CHECK(engineColours::forRenderIndicator(Engine::Pitchcore) ==
        juce::Colour(0xFFFFD84Du));
  // D-309 intacta: el naranja del vocoder sigue en la paleta de notas/cajon.
  CHECK(engineColours::forEngine(Engine::Vocoder) ==
        juce::Colour(0xFFFF9F43u));
  CHECK(engineColours::defaultProgress() == juce::Colour(0xFFFF5600u));

  const auto majority = [](std::vector<Engine> blocks, Engine document) {
    return engineBlocks::majorityEngineForIndicator(blocks, document);
  };
  CHECK(majority({Engine::Vocoder}, Engine::Psola) == Engine::Vocoder);
  CHECK(majority({Engine::Psola, Engine::Vocoder, Engine::Vocoder},
                 Engine::Psola) == Engine::Vocoder);
  CHECK(majority({Engine::Pitchcore, Engine::Pitchcore, Engine::Psola},
                 Engine::Vocoder) == Engine::Pitchcore);
  // Empate: manda el motor del documento.
  CHECK(majority({Engine::Psola, Engine::Vocoder}, Engine::Pitchcore) ==
        Engine::Pitchcore);
  CHECK(majority({Engine::Vocoder, Engine::Psola}, Engine::Psola) ==
        Engine::Psola);
  // Sin bloques: Clasico, aunque el documento diga otra cosa.
  CHECK(majority({}, Engine::Vocoder) == Engine::Psola);
  std::printf("A1 mayoria: 5 casos + sin datos -> Clasico\n");
}

// (c) Resolucion sobre el proyecto real: bloques visuales del pase.
void testPassEngineFromVisualBlocks() {
  Project project = makePhraseProject();
  PianoRollComponent roll;
  roll.setSize(1200, 700);
  roll.setProject(&project);
  auto &notes = project.getNotes();

  // Motor del documento = Pitchcore; A explicita Psola, B explicita Vocoder.
  roll.setGlobalSynthesisEngine(SynthesisEngineType::Pitchcore);
  notes[0].setEngine(NoteEngine::Psola);  // primera nota de A
  notes[3].setEngine(NoteEngine::Vocoder);  // unica nota de B

  const auto blockA = roll.getNoteBlockEngine(notes[0]);
  const auto blockB = roll.getNoteBlockEngine(notes[3]);
  const auto blockC = roll.getNoteBlockEngine(notes[4]);
  CHECK(blockA.has_value() && *blockA == SynthesisEngineType::Psola);
  CHECK(blockB.has_value() && *blockB == SynthesisEngineType::Vocoder);
  CHECK(blockC.has_value() && *blockC == SynthesisEngineType::Pitchcore);

  // Un solo bloque manda su motor.
  CHECK(roll.getRenderIndicatorEngine(kA0, kAEnd) ==
        SynthesisEngineType::Psola);
  CHECK(roll.getRenderIndicatorEngine(kB0, kBEnd) ==
        SynthesisEngineType::Vocoder);

  // A + B: empate (1 bloque cada uno) -> motor del documento.
  CHECK(roll.getRenderIndicatorEngine(kA0, kBEnd) ==
        SynthesisEngineType::Pitchcore);

  // A + B + C: Pitchcore gana por mayoria (2 bloques de 3).
  CHECK(roll.getRenderIndicatorEngine(kA0, kCEnd) ==
        SynthesisEngineType::Pitchcore);

  // Fuera de toda nota: sin datos -> Clasico.
  CHECK(roll.getRenderIndicatorEngine(kCEnd + 20, kCEnd + 40) ==
        SynthesisEngineType::Psola);
  // Rango vacio/invertido: tambien sin datos.
  CHECK(roll.getRenderIndicatorEngine(kAEnd, kAEnd) ==
        SynthesisEngineType::Psola);

  std::printf("A1 pase: A=PSOLA B=Vocoder C=Pitchcore; empate->doc; "
              "sin datos->Clasico\n");
}

// (d) La barra aplica el color al empezar y lo restaura al cerrar.
void testToolbarAppliesAndRestoresColour() {
  ToolbarComponent bar;
  bar.setSize(1495, 60);
  const auto byDefault = engineColours::defaultProgress();
  CHECK(bar.getProgressBarColour() == byDefault);

  // Carga/guardado/exportacion: color por defecto.
  bar.showProgress("Guardando...");
  CHECK(bar.getProgressBarColour() == byDefault);
  bar.hideProgress();
  CHECK(bar.getProgressBarColour() == byDefault);

  // Render Clasico: azul, y un mensaje de paso no lo cambia.
  bar.showRenderProgress("Sintetizando...", SynthesisEngineType::Psola);
  CHECK(bar.getProgressBarColour() == engineColours::forRenderIndicator(
                                          SynthesisEngineType::Psola));
  bar.showProgress("Sintetizando 2...");
  CHECK(bar.getProgressBarColour() == engineColours::forRenderIndicator(
                                          SynthesisEngineType::Psola));
  bar.hideProgress();
  CHECK(bar.getProgressBarColour() == byDefault);

  // Render Vocoder: rojo; al cerrar vuelve el color por defecto.
  bar.showRenderProgress("Sintetizando...", SynthesisEngineType::Vocoder);
  CHECK(bar.getProgressBarColour() == juce::Colour(0xFFFF4D5Au));
  bar.hideProgress();
  CHECK(bar.getProgressBarColour() == byDefault);

  // Render Pitchcore: amarillo.
  bar.showRenderProgress("Sintetizando...", SynthesisEngineType::Pitchcore);
  CHECK(bar.getProgressBarColour() == juce::Colour(0xFFFFD84Du));
  bar.hideProgress();
  CHECK(bar.getProgressBarColour() == byDefault);
  std::printf("A1 barra: aplica por motor y restaura al cerrar\n");
}

// (e) El camino real: el pase arranca en el color del motor y el cierre de la
// barra (finishBackendRender) lo devuelve al color por defecto.
void testRenderPassColoursTheBarEndToEnd() {
  EditorController controller(false);
  PitchUndoManager history(100);
  MainComponent mc(false); // plugin: sin dispositivo de audio
  *controller.getProject() = makePhraseProject();
  MainComponentTestAccess::wire(mc, controller, history);
  MainComponentTestAccess access{mc};

  auto &project = *controller.getProject();
  project.getNotes()[0].setEngine(NoteEngine::Vocoder);
  access.pianoRoll().setGlobalSynthesisEngine(SynthesisEngineType::Psola);

  // El bloque de la frase A es Vocoder: el pase que la cubre tiene que pintar
  // la barra en rojo. El backend no hace nada: el pase se cierra a mano.
  int requests = 0;
  mc.setOnRequestBackendRender([&requests](const Project &) { ++requests; });

  project.getNotes()[0].markDirty();
  project.getNotes()[0].markSynthDirty();
  access.resynthesizeIncremental();

  CHECK(requests == 1);
  CHECK(access.toolbar().getProgressBarColour() ==
        engineColours::forRenderIndicator(SynthesisEngineType::Vocoder));

  // Cierre fallido: la barra vuelve al color por defecto (y no se queda roja).
  mc.finishBackendRender(false);
  CHECK(access.toolbar().getProgressBarColour() ==
        engineColours::defaultProgress());

  // Y un cierre bueno hace lo mismo.
  access.resynthesizeIncremental();
  CHECK(requests == 2);
  CHECK(access.toolbar().getProgressBarColour() ==
        engineColours::forRenderIndicator(SynthesisEngineType::Vocoder));
  mc.finishBackendRender(true);
  CHECK(access.toolbar().getProgressBarColour() ==
        engineColours::defaultProgress());

  std::printf("A1 end-to-end: rojo con Vocoder al empezar, default al cerrar\n");
}

} // namespace

int main() {
  std::cout << std::unitbuf;
  testOverlaySweepDrawsNothingInNormalView();
  testEngineViewBorderStillLights();
  testIndicatorColoursAndMajority();
  testPassEngineFromVisualBlocks();
  testToolbarAppliesAndRestoresColour();
  testRenderPassColoursTheBarEndToEnd();
  std::printf("RenderIndicatorTests: en verde\n");
  return 0;
}
