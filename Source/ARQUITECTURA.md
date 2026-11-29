<!-- TuneX - Copyright (C) 2026 Keinoaza
Part of TuneX, a modified version of PitchNet. Licensed under the GNU
Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md. -->

# Arquitectura de TuneX

Mapa para quien llega nuevo: qué caja hace qué, por dónde viaja el audio y dónde
buscar cuando algo falla. Las rutas son relativas a `Source/` salvo que se diga
otra cosa. Estado: rama `fix/realtime-consolidation`, fase V8 (D-408, 2026-11-29).
Cuando una fase mueva código, este mapa se actualiza en el mismo commit: si un
archivo citado aquí ya no existe, el mapa está viejo. Aquí se nombran funciones y
archivos, nunca números de línea (se mueven solos).

## Las cajas

| Caja | Qué hace (una frase) | Dónde vive hoy |
|---|---|---|
| `UI` | ventana, piano roll, inspector, diálogos y todo lo que se pinta | `UI/` |
| `App/Interfaces` | contratos entre el plugin y la UI (`IMainView`, factory) y los tipos que ambos comparten (`RegionPreview.h`) | `App/Interfaces/` (la implementación de la fábrica sigue en `UI/MainViewFactory.cpp`) |
| `Plugin` | host VST3/ARA: estado, captura, regiones, scheduler de publicación | `Plugin/` |
| `Audio` | motor, síntesis, IO, tiempo real, avisos del editor y mapa de tempo del host | `Audio/`, `Audio/DSP/` (mel), `Audio/Engine/` (tempo y transporte) |
| `Undo` | acciones reversibles sobre `Models` | `Undo/` |
| `Models` | `Project`, `Note`, `RenderPlan`, serialización, guías MIDI, lotes de documento y las copias de valores de una nota (`NoteEditState`, `NoteTimingState`) | `Models/` |
| `Domain` | reglas de pitch y escala que conocen `Models` | `Domain/` |
| `Utils/Core` | cadenas, archivos, logging, plataforma, curvas de pitch | `Utils/Core/` |
| `Utils/Settings` | ajustes persistidos del editor (`SettingsManager`); lee la elección de motor | `Utils/Settings/` |
| `pitchcore` | render matemático puro (F0 → segmentar → PSOLA/espectral/neuronal → WAV) | `codigo/pitchcore/`, sin JUCE |

**`Domain` (F2.5, D-389).** `Utils` se partió en dos: `Utils/Core` es hoja y
`Domain/` guarda las reglas que conocen `Models` (`NotePitch`,
`PitchCurveProcessor`, `NoteAmplitude`, `ScaleUtils`, `HarmonyUtils`,
`TimingRegionUtils`, `TransformParams`, `PitchMacroScope`, `BasePitchPreview` y
la declaración `MelRebuild.h`). `Models` y `Domain` se incluyen mutuamente; el
ciclo que se rompió es `Utils ↔ Models`. Ese `Models ↔ Domain` sigue aceptado
mientras no haya una decisión que mueva esas reglas (D-408).

## Dos flujos que hay que tener en la cabeza

**Audio (host → altavoz):**
`host` → `PitchNetDocumentController` (`Plugin/ARADocumentController.cpp`) →
`Project` de la región (`PitchNetAudioProcessor::araRegions`) → `Note` →
`renderPlan::build` (`Models/RenderPlan.cpp`) → `IncrementalSynthesizer`
(`Audio/Synthesis/`) → búfer publicado → `PitchNetPlaybackRenderer::renderProcessedRegions`
(`Plugin/Ara/AraPlaybackRegionMix.cpp`) → `host`. La lectura del audio publicado
es una carga atómica de un snapshot inmutable (`Plugin/Ara/AudioPublication.h`).

**Edición (gesto → render):**
`UI` (piano roll / inspector) → `Undo` (`Undo/*Action.h`) → `Project` →
`MainComponent::markRenderDirty()` (fachada del controlador persistente) →
`RenderUiState` (`UI/Main/RenderUiState.h`) → `DeferredRenderQueue` →
`RenderUiController::serviceEditRender()` / cadena de flush →
`IncrementalSynthesizer` → publish. El timer y el canal MCP leen
`RenderUiSnapshot` por valor (V7, D-407).

## Dónde buscar si falla…

| Síntoma | Primer sitio |
|---|---|
| El diálogo «Acerca de» | `UI/Dialogs/AboutDialog.{h,cpp}` (`AboutContent`, los avisos de terceros salen de `BinaryData::THIRD_PARTY_NOTICES_txt`; `showAboutDialog()`); `MainComponent::showAboutPopup()` solo delega; se abre desde el menú en `UI/MainComponent.cpp` |
| Un aviso del análisis (modelo ausente o ilegible, inferencia vacía, vocoder, runtime ONNX, modelos GAME) | se publica con `EditorController::publishEditorNotice` y viaja como `EditorNotice` (`Audio/EditorNotice.h`); lo pinta el rail en `UI/Main/TimerController.cpp` (`takeEditorNotice`). Nada de ese camino abre una ventana |
| El undo de una nota | `Undo/NoteActions.h`, `Undo/PitchUndoManager.h`; tras un cambio de historial se llama `MainComponent::afterHistoryChange` y `PianoRollComponent::dropTransientNotePointers()` |
| El estado guardado o restaurado de una nota («restablecer») | `Models/NoteEditState.h` (`NoteEditState::capture`, `defaultsFor`, `applyTo`, `hasPitchEdits`) y `Undo/ResetNoteEditsAction.cpp` |
| El audio de una nota muda | se decide en `Note::isMuted()` (`Models/Note.h`), `Project::shouldResetNeutralNoteToOriginal` / `noteHasAudioRelevantEdit` (`Models/Project.cpp`) y se escribe por `documentNoteBatch::setMuted` (`Models/DocumentNoteBatch.cpp`) |
| El corte / la unión | geometría en `UI/PianoRoll/NoteSplitter.cpp` (`splitNote`, `mergeNotes`); gesto en `UI/PianoRoll/States/SplitHandler.cpp` y `PianoRollComponent.cpp`; undo en `Undo/InspectorEditAction.h` / `NoteActions.h` |
| La inclinación (tilt) | datos en `Models/Note.h` (`tilt`, `tiltFineLeft`, `tiltFineRight`); matemática en `Utils/Core/PitchToolOperations.cpp` (`tiltDeltaPitch`) y `Domain/PitchCurveProcessor.cpp` (`collectNoteSegments`); UI en `UI/VariAudioInspector.cpp` y `UI/PianoRoll/PitchToolHandles.h` |
| El tempo del host | `Models/HostTempoMap.h`, `Audio/Engine/HostTempoMap.cpp` y `Audio/Engine/HostSyncService.cpp`; en ARA lo lee `Plugin/ARATempoMapReader.{h,cpp}` |
| La guía MIDI | `Models/MidiGuide.h`, `DocumentMidiGuides.h`, `MidiGuidePersistence.cpp`, `MidiGuideTrackApply.cpp`; panel en `UI/MidiGuidePanel.cpp`; importación en `Models/MidiGuideImporter.cpp` |
| El estado al guardar/reabrir | `Models/ProjectSerializer.cpp` (`toBinaryArchive`/`fromBinaryArchive`, `FORMAT_VERSION`); estado del plugin en `PitchNetAudioProcessor::getStateInformation` / `setStateInformation` (`Plugin/PluginProcessor.cpp`) |
| El análisis ARA | `EditorController::analyzeAudio` y `analyzeAudioAsync` (`Audio/EditorController.cpp`); ciclo ARA en `Plugin/ARADocumentController.cpp` |
| La captura no-ARA | `Plugin/NonAraCaptureController.{h,cpp}` (`processBlock`, `finalizeCapture`) |

## Las cinco preguntas del lector nuevo

1. **«Acerca de»**: `MainComponent::showAboutPopup()` (`UI/MainComponent.cpp`) delega
   en `showAboutDialog()` (`UI/Dialogs/AboutDialog.h`); el contenido está en
   `AboutContent` (`UI/Dialogs/AboutDialog.cpp`) y los avisos de terceros son
   `BinaryData::THIRD_PARTY_NOTICES_txt`.
2. **Nota muteada**: `Note::isMuted()` (`Models/Note.h`); el render lo trata
   como edición audible en `Project::noteHasAudioRelevantEdit`
   (`Models/Project.cpp`).
3. **Scheduler que no drena**: el estado está en `UI/Main/RenderUiState.h` (dueño)
   y la cola en `UI/Main/DeferredRenderQueue.h`; el audio se degrada en el
   callback ARA (`PitchNetPlaybackRenderer::renderProcessedRegions`,
   `Plugin/Ara/AraPlaybackRegionMix.cpp`): se oye el último audio publicado y,
   si nunca hubo, silencio.
4. **Estado ARA de una región**: `PitchNetAudioProcessor::araRegions`
   (`Plugin/PluginProcessor.h`), serializado por `serializeAraRegionProject`
   (`Plugin/PluginProcessor.cpp`), que llama `ProjectSerializer::toBinaryArchive`
   en modo `hostBackedARA`.
5. **Curva de ratio de pitch**: `IncrementalSynthesizer::buildPitchRatioCurve`
   (`Audio/Synthesis/IncrementalSynthesizer.cpp`), con `interpolateF0` e
   `interpolateMelFrame` en el mismo archivo.

## Reglas de dependencia

```
UI → App / Audio / Undo / Models / Domain / Utils
Plugin → App / Audio / Models / Undo / Utils
Undo → Models / Domain / Utils/Core
Models ↔ Domain → Utils/Core
App/Interfaces → Models (solo lectura) y nada de UI
Utils/Settings → Models / Audio / Utils/Core
pitchcore: STL y nada más (sin JUCE, sin Models del plugin)
```

- `UI` puede incluir `App`, `Audio`, `Models`, `Undo`, `Domain`, `Utils`; **no**
  incluye internos de `Plugin` ni `pitchcore` directamente.
- `Plugin` puede incluir `Audio`, `Models`, `Undo`, `Utils`, `App`; **no** widgets
  de `UI` ni `pitchcore` directamente. Su única inclusión directa desde `UI` es
  `UI/CursorFollowPolicy.h` (lógica pura, sin JUCE ni widgets): la excepción está
  escrita y el checker la permite por nombre.
- `Audio` puede incluir `Models`, `Domain`, `Utils/Core` y `pitchcore`; **no** `UI`
  ni `Plugin`.
- `Undo` solo toca `Models`, `Domain` y `Utils/Core`; **no** `UI`, `Audio` ni
  `Plugin`. La copia de valores que necesita una acción vive en `Models`
  (`NoteEditState`, `NoteTimingState`, `documentNoteBatch::NoteState`), no en
  `Undo` ni en `UI`.
- `Models` depende de `Domain` y `Utils/Core`; **no** `Audio`, `UI`, `Plugin` ni
  `Undo`.
- `Domain` son las reglas de pitch/escala que conocen `Models`; solo puede
  incluir `Models` y `Utils/Core`, nunca `UI`, `Audio`, `Plugin` ni `Undo`.
- `App/Interfaces` declara contratos y los tipos compartidos con la vista
  (`RegionPreview.h`); puede nombrar `Models` y no puede depender de `UI`: si
  necesitaba un tipo de `UI`, ese tipo se mueve aquí (V8, D-408).
- `Utils/Core` no conoce nada del dominio.
- `Utils/Settings` puede leer `Models` y `Audio` para la elección de motor; no
  conoce `UI`, `Plugin`, `Undo` ni `App`.
- Si un archivo nuevo necesita romper esta tabla, primero se escribe la excepción
  en `dev-rules.md` / `dev-rules.es.md` y la guardia (`tools/check-modularity.py`,
  `tests/SourceGuard.cmake`) en el mismo commit; no se descubre después.
- El comentario de cabecera de `tools/check-modularity.py` es la lista exacta que
  se comprueba hoy; esta tabla y esa lista tienen que decir lo mismo.

## Mapa de archivos

Los diez que hay que conocer:

| Archivo | Por qué |
|---|---|
| `Main.cpp` | entrada de la app de escritorio; crea la ventana y el `MainComponent` |
| `UI/MainComponent.{h,cpp}` | cáscara del editor: comandos, proyecto activo, fachadas del render; el constructor reparte su cuerpo en `MainComponentSetup.cpp`, `MainComponentState.cpp` y `MainComponentWiring.cpp` (D-397) |
| `UI/PianoRollComponent.{h,cpp}` | piano roll: dibujo, ratón, herramientas y estados |
| `Plugin/PluginProcessor.{h,cpp}` | `AudioProcessor` VST3/ARA, estado, regiones, captura |
| `Plugin/ARADocumentController.{h,cpp}` | documento ARA: ciclo de vida y publicación |
| `Models/Project.{h,cpp}` | raíz del modelo: notas, región, sucio, undo de estado |
| `Models/Note.h` | la nota: pitch, tiempo, mute, tilt, motor |
| `Models/RenderPlan.{h,cpp}` | plan inmutable de un render (bloques + revisión) |
| `Audio/EditorController.{h,cpp}` | backend del editor: análisis, síntesis, publicación y avisos (canal en `Audio/EditorControllerNotice.cpp`) |
| `Audio/Synthesis/IncrementalSynthesizer.cpp` | render por bloques y curva de ratio |
| `Undo/NoteActions.h` | acciones reversibles de nota (pitch, mute, borrar) |

El resto, por carpeta:

- `UI/PianoRoll/` — render del piano roll (`NoteRenderer`, `PitchCurveRenderer`,
  `TimelineRenderer`, `WaveformBackgroundRenderer`), estados del ratón
  (`States/`, incluidos `SplitHandler` y `TimingHandler`), herramientas
  (`PitchToolController`, `PitchToolHandles`), scroll/zoom, overview.
- `UI/Main/` — piezas de `MainComponent` ya extraídas: `RenderUiController`
  (dueño del pipeline) con `RenderUiState`/`RenderUiSnapshot`, `RenderCompletion`,
  `DeferredRenderQueue`, `RenderState`, `AuditionController`, `AuditionOutput`,
  `TimerController`, `CommandController`, `MenuHandler`, `MainComponent_ProjectIO`,
  `ProjectLifecycleController`, `MidiGuideController`, `HostTransportController`,
  `SettingsOverlayController`, `ExportHelper`, `ExportController`, `EditorTooltip`,
  `FileDropController`, `HostAudioTimeline`, `MainLayout` y la implementación de
  `SettingsManager` (su cabecera vive en `Utils/Settings/`).
- `UI/Components/`, `UI/Workspace/`, `UI/Dialogs/` — widgets, paneles y diálogos.
- `App/Interfaces/` — `IMainView.h`, `MainViewFactory.h` y `RegionPreview.h`
  (`MainViewRegionPreview`, la ventana de una región tal como la pintan el índice,
  el dibujo y el hit-test).
- `Plugin/` — además del processor y el documento ARA: `NonAraCaptureController`,
  `ARATempoMapReader`, `RenderControllers.h`, la captura (`Capture/`), el puente
  de render (`Render/PluginRenderBridge.cpp`) y las piezas ARA (`Ara/`: publicación
  de audio, remuestreo, mezcla de regiones, preview del editor, ciclo de vida).
- `Audio/Synthesis/` — `IncrementalSynthesizer`, `PsolaSynthesizer`,
  `PitchcoreSynthesizer`, formantes, el worker asíncrono del render
  (`AsyncRenderWorker.h`) y los tipos del trabajo de apply.
- `Audio/Render/` — el borde del render: `RenderEdge`, `RenderSafety` (staging,
  vuelta atrás, last-good) y la caracterización de sus pre/postcondiciones.
- `Audio/DSP/` — `MelSpectrogram` y `MelRebuild` (restauración del mel de un
  archivo antiguo, declarada en `Domain/MelRebuild.h`).
- `Audio/Engine/` — mapa de tempo del host (la cabecera `HostTempoMap.h` vive en
  `Models/`), transporte del plugin (`PluginTransportController`), sincronía
  (`HostSyncService`) y cuantización.
- `Audio/IO/` — importación/exportación de audio y MIDI.
- `Models/` — `Note`, `Project`, `RenderPlan`, serialización, guías MIDI, lotes
  de documento (`Document*`), las copias de valores de una nota (`NoteEditState.h`,
  `NoteTimingState.h`), `SynthesisEngineType.h`, `EngineBlocks.h`, `HostTempoMap.h`
  y `MidiGuideImporter`.
- `Domain/` — reglas de pitch y escala que conocen `Models` (`NotePitch`,
  `PitchCurveProcessor`, `NoteAmplitude`, `ScaleUtils`, `HarmonyUtils`,
  `TimingRegionUtils`, `TransformParams`, `PitchMacroScope`, `BasePitchPreview`)
  y la declaración `MelRebuild.h`.
- `Undo/` — una acción por familia: nota, mute, borrar, drag, timing, pitch
  drawing, inspector; `ResetNoteEditsAction` (restablecer), `TrackDragAction`
  (arrastre de pistas) y el antiguo `UndoManager.h` viven aquí.
- `Utils/Core/` — pitch de bajo nivel (`PitchToolOperations`, `BasePitchCurve`,
  `CurveResampler`), ONNX, plataforma, localización y snapshots inmutables;
  `Utils/UI/` es la parte de utilidades que sí pinta.
- `Utils/Diagnostics/` — `AraDiagnostics.h`.
- `Utils/Settings/` — `SettingsManager.h` y `ExportSettings.h`.
