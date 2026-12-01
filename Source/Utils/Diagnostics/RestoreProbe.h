#pragma once

#include "../../JuceHeader.h"

// TEMPORAL (diagnostico): traza incondicional del camino de restauracion ARA,
// para poder observarlo sin activar la build de diagnostico (cuyos bloques
// #if antiguos ya no compilan). Se borra junto con las llamadas a
// restoreProbe(). Escribe en %TEMP%/tunex-restore-probe.log.
inline void restoreProbe(const juce::String &m) {
  static const juce::File f =
      juce::File::getSpecialLocation(juce::File::tempDirectory)
          .getChildFile("tunex-restore-probe.log");
  f.appendText(m + "\n");
}
