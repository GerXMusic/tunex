// 0.5.9 (D-499): el zoom vertical tiene un solo dueño visible y se sincroniza.
//
// Criterio escrito ANTES de medir:
//   - Toda escritura real de pixelsPerSemitone se refleja en el slider del
//     workspace en el acto (sin esperar al timer).
//   - Cada escritura deja su origen medible (slider/mcp/restore/fit/test).
//   - Repetir el caso original 3 veces no cambia el valor.

#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/PianoRollWorkspaceView.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>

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

  std::printf("PitchZoomTests: escrituras %d, ultimo origen %s, pps %.2f\n",
              roll.getPpsWriteCount(), roll.getLastPpsOrigin().toRawUTF8(),
              last);
  std::printf("PitchZoomTests passed\n");
  return 0;
}
