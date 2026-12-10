// 0.5.9 (D-499): el zoom vertical tiene un solo dueño visible y se sincroniza.
//
// Criterio escrito ANTES de medir:
//   - Toda escritura real de pixelsPerSemitone se refleja en el slider del
//     workspace en el acto (sin esperar al timer).
//   - Cada escritura deja su origen medible (slider/mcp/restore/fit/test).
//   - Repetir el caso original 3 veces no cambia el valor.

#include "../Source/Models/Project.h"
#include "../Source/UI/MainComponent.h"
#include "../Source/UI/PianoRoll/ZoomSyncPolicy.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/PianoRollWorkspaceView.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>

// Friend of MainComponent (see there).
struct MainComponentTestAccess {
  MainComponent &mc;
  void sizeRoll(int w, int h) { mc.pianoRoll.setSize(w, h); }
  float pps() const { return mc.pianoRoll.getPixelsPerSemitone(); }
  bool verticalFitDone() const { return mc.firstVerticalFitDone; }
  bool horizontalFocusDone() const { return mc.firstHorizontalFocusDone; }
};

int main() {
  juce::ScopedJuceInitialiser_GUI gui;

  PianoRollComponent roll;
  roll.setSize(820, 480);
  PianoRollWorkspaceView view(roll);
  view.setSize(820, 540);

  roll.setPixelsPerSemitone(20.0f, -1.0f, "test");
  CHECK(roll.getLastPpsOrigin() == "test");
  CHECK(std::abs(view.getZoomYSliderValue() - roll.getPixelsPerSemitone()) <
        0.01f);

  const int before = roll.getPpsWriteCount();
  roll.fitPitchRangeToView(48.0f, 72.0f);
  CHECK(roll.getPpsWriteCount() == before + 1);
  CHECK(roll.getLastPpsOrigin() == "fit");
  std::printf("after fit: roll=%.3f slider=%.3f\n",
              static_cast<double>(roll.getPixelsPerSemitone()),
              static_cast<double>(view.getZoomYSliderValue()));
  CHECK(std::abs(view.getZoomYSliderValue() - roll.getPixelsPerSemitone()) <
        0.01f);

  // Repetir el caso original tres veces: el valor final es estable.
  float last = 0.0f;
  for (int i = 0; i < 3; ++i) {
    roll.setPixelsPerSemitone(16.0f, -1.0f, "test");
    last = roll.getPixelsPerSemitone();
    CHECK(std::abs(view.getZoomYSliderValue() - last) < 0.01f);
  }
  CHECK(std::abs(last - 16.0f) < 0.01f);

  // 0.5.12 (D-503): mientras se arrastra el slider, el piano roll no le
  // devuelve el valor (el pulgar manda); fuera del arrastre, sí.
  CHECK(!shouldWriteSliderFromPianoRoll(true, false));
  CHECK(!shouldWriteSliderFromPianoRoll(true, true));
  CHECK(!shouldWriteSliderFromPianoRoll(false, true));
  CHECK(shouldWriteSliderFromPianoRoll(false, false));

  // 0.5.11 (D-502): al reabrir el editor, la vista guardada manda sobre el
  // auto-encuadre de primera apertura (zoom vertical conservado).
  {
    MainComponent mc(false);
    MainComponentTestAccess access{mc};
    access.sizeRoll(800, 480);
    MainViewViewportState state;
    state.valid = true;
    state.pixelsPerSecond = 100.0f;
    state.pixelsPerSemitone = 17.5f;
    mc.restoreViewportState(state);
    CHECK(std::abs(access.pps() - 17.5f) < 0.01f);
    CHECK(access.verticalFitDone());
    CHECK(access.horizontalFocusDone());
  }

  std::printf("PitchZoomTests: escrituras %d, ultimo origen %s, pps %.2f\n",
              roll.getPpsWriteCount(), roll.getLastPpsOrigin().toRawUTF8(),
              last);
  std::printf("PitchZoomTests passed\n");
  return 0;
}
