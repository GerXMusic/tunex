// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

// V8 (D-408): el canal de avisos del editor, separado de EditorController.cpp.
//
// Es el unico camino por el que el analisis presenta un problema (modelos GAME,
// modelo ausente o ilegible, inferencia vacia, vocoder, runtime ONNX): publica
// estado y el timer del editor lo pinta en el rail. Nada de aqui abre ventanas.
// El lock solo protege este pequeno estado de presentacion; no toca el audio ni
// se toma en el hilo de audio.

#include "EditorController.h"
#include "../Utils/Core/AppLogger.h"

#include <utility>

bool EditorController::takeEditorNotice(EditorNotice &out)
{
  const juce::ScopedLock lock(noticeLock);
  if (pendingNotice.kind == EditorNotice::Kind::None)
    return false;
  out = pendingNotice;
  pendingNotice = {};
  return true;
}

void EditorController::publishEditorNotice(EditorNotice notice)
{
  // A problem with no headline would leave the rail blank; derive one from the
  // first line instead of inventing text.
  if (notice.kind != EditorNotice::Kind::None &&
      notice.kind != EditorNotice::Kind::Clear && notice.summary.isEmpty())
    notice.summary = notice.detail.upToFirstOccurrenceOf("\n", false, false);

  {
    const juce::ScopedLock lock(noticeLock);
    pendingNotice = notice;
  }
  if (notice.isProblem())
    LOG(notice.summary + ": " + notice.detail.replace("\n", " | "));
}

void EditorController::publishEditorNotice(EditorNotice::Kind kind,
                                          juce::String summary,
                                          juce::String detail)
{
  EditorNotice notice;
  notice.kind = kind;
  notice.summary = std::move(summary);
  notice.detail = std::move(detail);
  publishEditorNotice(std::move(notice));
}
