# Modifications

TuneX is the continuation of **Kinu Tune**, a modified version of
[PitchNet](https://github.com/SessionLoops/PitchNet) 0.7.2 by Session Loops,
which is itself a modified derivative of
[HachiTune](https://github.com/KCKT0112/HachiTune). **Kinu Tune** (Keinoaza,
2026-10-19 to 2026-10-22, versions 0.1.0 - 0.1.3) is the main derivative and
the direct base of TuneX; TuneX was renamed from Kinu Tune in D-272. This file
is the notice of modification required by section 5(a) of the GNU Affero
General Public License, version 3.

- Modified by: Keinoaza (2026-10-19 to 2026-10-22, **Kinu Tune** 0.1.0 - 0.1.3)
  and Germán Aguirre (alias **GerX**; from 2026-11-22, **TuneX**: own vendor identity, macOS CI build and
  validation, model packaging, model-folder migration, editor and engine
  changes)
- Date of modification: 2026-10-19 (first release, Kinu Tune 0.1.0); continued through 2026-10-22 (Kinu Tune 0.1.3) and from 2026-11-22 onwards (TuneX)
- Based on: SessionLoops/PitchNet commit `8787321` ("Disable file logging in release builds")
- License of the modified work: GNU Affero General Public License, version 3 (see [LICENSE](LICENSE))

The full history of the changes is in the git log of this repository.

## Summary of changes

### Identity
- Product name TuneX; vendor identity **GerX** (the alias of **Germán
  Aguirre**) since 2026-11-22 (earlier builds used the vendor of the Keinoaza
  fork). The 4-character manufacturer
  code **`Kein`** is kept from Kinu Tune. **D-272 changed the plug-in code**
  from Kinu Tune's `Kntu` (release) / `Kntd` (development) to **`TunX`**
  (release) / **`TunD`** (development); hosts see a different plug-in ID, so
  projects saved with Kinu Tune do not migrate automatically and TuneX has to
  be inserted again. Bundle id `com.gerx.tunex` (`com.gerx.tunex.dev` for
  development builds).
- Settings folder `~/Library/TuneX/` (macOS), logs `~/Library/Logs/TuneX/`, models
  `~/Library/Application Support/GerX/TuneX/models/`. Builds before the rename
  read `~/Library/Application Support/Keinoaza/TuneX/models/` as a read-only
  fallback, so an existing install keeps finding its models.
- New icon and logo images.
- Version number set to 0.1.0, then 0.1.1, 0.1.2 and 0.1.3.

### Privacy
- The online update check of PitchNet is disabled.
- ONNX Runtime telemetry is turned off as far as the documented API allows:
  official ONNX Runtime builds for Windows pass usage events to Windows
  TraceLogging by default, so every ONNX Runtime environment (FCPE and RMVPE
  pitch detectors, GAME, vocoder) calls `DisableTelemetryEvents()` right after it
  is created. Two limits of the official ONNX Runtime binary remain: the one
  start-up event that ONNX Runtime writes while creating its first
  environment (the ONNX Runtime version and build type) comes before this
  call, and ONNX Runtime turns its events back on when a Windows
  event-tracing session enables them again later (until TuneX next
  creates an environment). ONNX Runtime has no telemetry on other platforms.

### Windows loading
- The Windows plug-in links the Visual C++ runtime statically, so it no longer
  depends on the msvcp140.dll a host ships (an older one made it crash on
  insert).
- ONNX Runtime is loaded only from the copy bundled next to the plug-in, on
  every platform through `OnnxRuntime::initialise` (`ORT_API_MANUAL_INIT`);
  the older onnxruntime.dll Windows has in System32 is never used. When the
  bundled copy cannot be loaded (on Windows usually because the Microsoft
  Visual C++ Redistributable is missing), analysis and AI resynthesis are
  turned off instead of crashing, and the editor says how to fix it.

### Cubase VariAudio-style editing
- Notes drawn as rectangular segments with the pitch name on hover; the
  original pitch curve of an edited segment stays visible in grey.
- Smart controls on the hovered segment (straighten curve, correct pitch, glue,
  tilt, formant, volume), shown when zoomed in; "Default" or "Show All".
- Pitch Snap Mode Absolute / Relative / Off, with Shift / Cmd / Alt overrides
  while dragging; arrow keys follow the snap mode; Shift+arrows move by cents;
  left/right arrows select the previous/next segment; Shift-double-click selects
  every later segment of the same pitch.
- A click only selects a segment; Option/Alt-click splits it.
- Double-click resets a segment to its analysed state.
- Dragging on empty space scrolls the view; Option/Alt + wheel or drag zooms
  vertically.
- Zoom Full: Shift+F, or Option/Alt-double-click where there is no segment.
  The widest horizontal zoom was lowered so that a song-length take fits on
  screen; grid and ruler lines thin out when zoomed far out.
- Live audition while dragging a segment: the whole segment repeats with a
  0.3 s pause until the mouse is released (ARA, non-ARA plugin and standalone).
  In ARA hosts the audition is played by the editor renderer of the edited
  track.

### Arreglo visual de tiempo (0.6.1)
- `NoteRenderer` muestrea la onda de destino ya renderizada cuando la nota
  tiene una edicion de tiempo con el render al dia; mientras hay preview o
  render pendiente usa la fuente original estirada al ancho visual.
- `PitchCurveRenderer` y `PencilCoverage` miden energia y acustica sobre la
  trama de destino que dibujan cuando el render esta al dia; la mascara de voz
  sigue mapeandose desde la trama de fuente.
- `tests/TimingVisualTests.cpp`: mide el grosor del blob, la linea F0, la
  cobertura del lapiz y el preview sin render sobre el piano roll real.

### Ediciones ARA compartidas entre items (0.6.3)
- `PitchNetAudioModification` numera cada cambio real de su archivo de proyecto
  (revision monotona; escribir los mismos bytes no avanza la revision) y lo
  entrega junto al archivo. Cada procesador recuerda en `AraRegionState` la
  modificacion duena de la clave y la ultima revision adoptada.
- `AraSharedProjectSync.cpp`: `publishAraRegionArchive` publica el archivo en
  la modificacion y rechaza una escritura de una instancia cuya cache esta en
  una revision anterior; `syncAraRegionWithSharedArchive` adopta el archivo
  compartido mas nuevo; `flushActiveAraRegionToSharedArchive` solo vuelca el
  proyecto vivo de la region activa.
- Al reabrir o activar una region se sincroniza la cache; al cerrar, una
  ventana atrasada no republica; el guardado ARA lee el archivo de la
  modificacion compartida; un render iniciado contra una revision anterior se
  descarta antes de tocar archivo o audio.
- `adoptSourceDerivedProjectData` reutiliza `originalWaveform` y el mel ya
  hidratados del proyecto anterior, de modo que sincronizar no exige reanalizar
  la fuente.
- `tests/AraSharedProjectSyncTests.cpp`: revision del archivo, sincronizacion
  entre dos procesadores con una misma modificacion, rechazo de escritura
  atrasada y conservacion de la hidratacion.

### Tiempo sin Rubber Band R3 en el render (0.6.2)
- PSOLA y Vocoder vuelven a su camino de tiempo anterior a 0.6.0: granos
  sincronizados a la voz y mel retimada. Pitchcore construye su fuente alineada
  con PSOLA a pitch 1.0 en lugar de Rubber Band R3.
- `applyNoteTimingToSourceFrames` y `applyNoteTimingToMel` no dejan que el
  hueco de una nota pise el cuerpo de otra en una frontera compartida.
- `tests/TimingRubberBandTests.cpp`: cobertura de fase armonica en el cuerpo,
  frontera compartida con evento de amplitud y criterios actualizados.
- Rubber Band R3 y `RubberBandTimeStretch` se conservan compilados con su test,
  pero ya no intervienen en el render de tiempo.

### Tiempo con Rubber Band R3 (0.6.0)
- Vendorizado Rubber Band Library 4.0.0 (`third_party/rubberband`, GPLv2+,
  compatible con AGPLv3) y compilado como `rubberband_r3` estatico.
- Nuevo `Source/Audio/Synthesis/RubberBandTimeStretch.h/.cpp`: envoltorio
  offline con `OptionEngineFiner` (R3), pitch 1.0, comprobacion de
  `getEngineVersion()==3`, contexto a ambos lados y recorte exacto del cuerpo.
- `IncrementalSynthesizer` resuelve las ediciones de tiempo en una etapa comun
  de fuente alineada: R3 estira cada cuerpo de nota y las costuras compartidas
  se cruzan con pesos complementarios usando el contexto estirado. Si el pase
  solo cambia tiempo (sin tono ni formante) entrega la fuente alineada directo,
  sin pasar por el motor; con tono/formante el motor elegido recibe la fuente
  alineada, F0/voz y mel en coordenadas de destino y aplica solo tono/formante.
  Los pases sin ediciones de tiempo siguen el camino 0.5.20 intacto.
- `tests/RubberBandR3Tests.cpp` y `tests/TimingRubberBandTests.cpp`;
  `TimingAudioTests` deja de eximir a Pitchcore del retime.

### Inspector (left column)
- "Tools": smart controls, pitch snap mode, and segment sliders (Correct Pitch,
  Flatten Curve, Pitch Drift, Shift Formant, Volume), each drag one undo step.
- "Editor Scale": root and scale menus, "Use Project Key" switch, snap to scale.
  Replaces the toolbar key/scale button, which was removed.
- "Harmony": one-click scale-degree shifts (3rd, 4th, 5th, 6th up/down, octave
  up/down) for the selection or every note; major/minor thirds follow the
  scale.
- The column scrolls when the editor is shorter than its content.
- The toolbar Pitch Center / Pitch Drift popup button was removed (the same
  adjustments are in the inspector).

### Correct Pitch reference
- Correct Pitch measures from the sung pitch of a segment. Every edit that
  moves a segment's pitch (harmony, arrow keys, drags, track-view drags, the
  other smart controls, tilt reset, snap to semitone) now carries that
  reference along (ScaleUtils::carriedCorrectionSource) instead of replacing
  it with the moved pitch, so the slider keeps its value and effect after a
  move; split and merge keep the gap between reference and pitch. Undo and
  redo restore it.
- The Correct Pitch smart control uses the same reference and scale as the
  inspector slider; neither jumps when a gesture starts.
- Drag-end code reads the f0 size after rebuilding the pitch curves.
- A right/Ctrl click on the cycle ruler no longer arms a cycle drag that took
  over the next drag anywhere in the editor.
- Every write of a note's pitch and its Correct Pitch reference goes through
  Source/Utils/NotePitch.h; the undo actions take the references as required
  arguments.

### Audition output
- The dragged segment's feedback, the piano key tone and the region preview
  sound through one owner (Source/UI/Main/AuditionOutput.h), which holds the
  host preview and audition callbacks. A source that starts takes the output
  from the previous one; play, pause and stop silence the dragged segment and
  the piano key. Behaviour changes where two sources used to fight over the
  output: a piano key or a drag now finishes a running region preview, a
  region preview now stops a sounding drag or key loop, and a transport
  command now also stops a held piano key.

### Rendering engine (AI Resynthesis / Classic)
- Switching the engine re-renders every note whose edits reach the audio
  (Project::markEditedNotesDirty, MainComponent::rerenderEditedNotes). Upstream
  only stored the setting; the audio rendered by the previous engine stayed
  until the next edit, and only that edit's range changed.
- In the plug-in, every EditorController the processor creates shares one
  SynthesisEnginePreference (Source/Plugin/RenderControllers.h), initialised
  from the saved preference. Upstream bound the editor to one controller while
  the controllers that render the canvas region and the background
  modifications kept the default engine, so Classic never rendered in the host.
- A status line under the engine radios names the engine of the running or
  last render ("Last render: Classic"), since release builds write no log.

### Defaults
- Pitch Snap Mode Absolute, smart controls "Show All", scale shown in the piano
  roll, for new projects. Saved projects keep their saved settings.

### Notices
- THIRD_PARTY_NOTICES.txt: TuneX notice added at the top; GAME and
  PC-NSF-HiFiGAN model weights are listed with their CC BY-NC-SA 4.0 license;
  VST 3 SDK notice added; TuneX binary releases do not include rmvpe.onnx.
- licenses/: the vocoder notice from OpenVPI (unchanged), ONNX Runtime license
  and third-party notices, Apache License 2.0, ARA SDK notice, and the licenses
  of the components compiled in through JUCE.
- Resources/fonts/*-OFL.txt: the SIL Open Font License texts of the bundled fonts.
- `.github/workflows/build.yml` (upstream CI) removed; `.github/workflows/windows-release.yml`
  builds the Windows release; packaging/INSTALL-*.txt are the install notes in
  the release zips. From 0.1.1 the macOS release also contains the Audio Unit
  (`TuneX.component`) besides the VST3.
- Installers: the upstream PitchNet.pkgproj and PitchNet.iss are not used.
  `packaging/macos/build-pkg.sh` builds a macOS package that installs into the
  user's home; `packaging/windows/TuneX.iss` is the Windows installer, built
  and checked by `.github/workflows/windows-installer.yml`. Both are made from
  the files of the release zips.

### Tests and checks
- New unit tests: HarmonyIntervalTests, HarmonyApplyTests,
  VariAudioControlTests, VariAudioInspectorTests, AuditionOutputTests,
  AuditionHandoffTests, SynthesisEngineShareTests, and RenderSnapshots (renders
  the piano roll and inspector to PNG files).
- tests/SourceGuard.cmake: fails when code outside the allowed files writes a
  note's pitch directly, calls the engine's audition loop directly, or creates
  a plug-in EditorController outside Source/Plugin/RenderControllers.h.
- `.github/workflows/ci.yml` runs the unit tests on macOS and builds the Windows
  VST3 on every push; `PITCHNET_REQUIRE_MODELS=OFF` lets it configure without
  the macOS Core ML vocoder.
- dev-rules.md lists the design rules to keep when changing the code.
- cmake/StripBuildRpaths.cmake removes absolute rpaths (the build machine's
  ONNX Runtime folder) from the macOS bundles after linking and fails the build
  if one is left.
- tests/ModelInferenceTests.cpp loads the shipped models and checks analysis
  and synthesis with numbers (FCPE reports a tone's pitch, GAME finds the note,
  the vocoder and PSOLA shift it by a minor third). It is the one test the CI
  Windows job also runs, so Windows is known to analyse and synthesise.
- cmake/DependencyHashes.cmake records the SHA-256 of every archive CMake
  downloads (ONNX Runtime, the DirectML NuGet packages, the GAME models); a
  download that does not match stops the configure step. The GitHub Actions
  workflows pin the actions they use to commit ids instead of tags.
- tools/windows/check-vst3.ps1 (run by both workflows) creates the Windows
  plug-in in a minimal host (tools/windows/vst3-instantiate) on the runner's
  runtime, on an older Visual C++ runtime and in clean Windows containers with
  and without the redistributable, and runs pluginval.
  OnnxRuntimeAvailabilityTests checks that nothing calls ONNX Runtime when it
  could not be loaded.

## Files

New files:

- `MODIFICATIONS.md`, `licenses/*`, `Resources/fonts/*-OFL.txt`
- `.github/workflows/windows-release.yml`, `.github/workflows/ci.yml`,
  `packaging/INSTALL-macOS.txt`, `packaging/INSTALL-Windows.txt`, `dev-rules.md`
- `.github/workflows/windows-installer.yml`, `packaging/macos/build-pkg.sh`,
  `packaging/macos/installer/*`, `packaging/windows/TuneX.iss`,
  `tools/windows/check-installer.ps1`
- `Source/UI/HarmonyPanel.h`, `Source/UI/HarmonyPanel.cpp`
- `Source/UI/VariAudioInspector.h`, `Source/UI/VariAudioInspector.cpp`
- `Source/Undo/InspectorEditAction.h`
- `Source/Utils/HarmonyUtils.h`, `Source/Utils/NotePitch.h`
- `Source/UI/Main/AuditionOutput.h`
- `cmake/StripBuildRpaths.cmake`
- `tools/windows/check-vst3.ps1`, `tools/windows/vst3-instantiate/*`
- `tests/HarmonyApplyTests.cpp`, `tests/HarmonyIntervalTests.cpp`,
  `tests/RenderSnapshots.cpp`, `tests/VariAudioControlTests.cpp`,
  `tests/VariAudioInspectorTests.cpp`, `tests/AuditionOutputTests.cpp`,
  `tests/AuditionHandoffTests.cpp`, `tests/SourceGuard.cmake`,
  `tests/OnnxRuntimeAvailabilityTests.cpp`

Removed files:

- `Source/UI/ScaleSelectionControl.h`, `Source/UI/ScaleSelectionControl.cpp`
- `.github/workflows/build.yml`

Modified files (changed by Keinoaza on or after 2026-10-19):

- `.gitignore`, `CMakeLists.txt`, `README.md`, `THIRD_PARTY_NOTICES.txt`, `tests/CMakeLists.txt`
- `Resources/images/icon.png`, `Resources/images/logo.png`
- `Resources/lang/en.json`, `es.json`, `ja.json`, `ko.json`, `zh.json`, `zh-TW.json`
- `Source/Main.cpp`
- `Source/Audio/AudioEngine.h/.cpp`, `Source/Audio/ResampledLoopAudition.h/.cpp`
- `Source/Audio/FCPEPitchDetector.cpp`, `Source/Audio/GAMEDetector.cpp`,
  `Source/Audio/RMVPEPitchDetector.cpp`, `Source/Audio/Vocoder.cpp`
- `Source/Models/Note.h`, `Source/Models/Project.h`, `Source/Models/ProjectSerializer.cpp`
- `Source/Plugin/ARADocumentController.h/.cpp`, `Source/Plugin/PluginEditor.cpp`,
  `Source/Plugin/PluginProcessor.h/.cpp`
- `Source/UI/Commands.h`, `Source/UI/IMainView.h`, `Source/UI/MainComponent.h/.cpp`,
  `Source/UI/Main/SettingsManager.cpp`, `Source/UI/ParameterPanel.h/.cpp`,
  `Source/UI/PianoRollComponent.h/.cpp`, `Source/UI/PianoRollWorkspaceView.cpp`,
  `Source/UI/ToolbarComponent.h/.cpp`, `Source/UI/Workspace/WorkspaceComponent.h/.cpp`
- `Source/UI/PianoRoll/GridRenderer.cpp`, `NoteRenderer.h/.cpp`,
  `PianoRollInteractionContext.h/.cpp`, `PitchEditor.h/.cpp`,
  `NoteSplitter.cpp`, `PitchToolController.cpp`, `PitchToolHandles.h/.cpp`,
  `States/LoopDragHandler.cpp`, `States/PitchDrawingHandler.cpp`,
  `States/SelectHandler.h/.cpp`, `TimelineRenderer.cpp`,
  `WaveformBackgroundRenderer.h/.cpp`
- `Source/Plugin/AraDiagnostics.h`, `Source/Utils/AppLogger.h` (comments)
- `Source/Audio/EditorController.cpp`, `Source/UI/GpuDeviceList.cpp`,
  `Source/UI/SettingsComponent.cpp`
- `Source/Utils/OnnxRuntime.h`, `Source/Utils/OnnxRuntimeLoader.h/.cpp`
- `Source/Utils/Constants.h`, `Source/Utils/Localization.h`, `Source/Utils/OnnxRuntime.cpp`,
  `Source/Utils/PitchMacroScope.h`, `Source/Utils/PlatformPaths.h`, `Source/Utils/ScaleUtils.h`,
  `Source/Utils/TransformParams.h`
- `Source/Undo/DragActions.h`, `Source/Undo/NoteActions.h`
