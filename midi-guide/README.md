# TuneX MIDI Guide

VST3 independiente para Windows x64 y macOS (Universal 2). El alcance medido
de identidad es REAPER 7.86 con carga nativa (x64 en Windows; Apple Silicon e
Intel en macOS). Para capturar, detén el transporte, coloca el cursor antes
del primer ítem MIDI de la pista, pulsa **Capturar**, reproduce una pasada
completa y detén el transporte después del último ítem. El nombre provisional
se puede sustituir. Usa una sola instancia del compañero por pista. REAPER
permite insertar dos, pero cada una captura por separado y la fila conserva la
última pasada válida. La pista debe estar desarmada y sin recepciones MIDI
activas. En macOS la verificación nativa está en `VERIFICACION-macOS.md`.

## Perfil de prueba (2026-12-02)

No se crea un perfil vacío para las pruebas de host. Un perfil vacío arranca
sin el tema, los JSFX ni las rutas VST del usuario y el proyecto muestra
«Project Load Warning» por plugins ausentes; esa no es una prueba válida.
`tools/reaper/new-reaper-profile.ps1` siembra el perfil desde
`%APPDATA%\REAPER` (licencia, tema, `Effects`, presets, plantillas y caché de
plugins), enlaza las carpetas de recursos y **añade** los artefactos de prueba
al final de `vstpath64` sin quitar las rutas del usuario. Al terminar, cierra
la instancia de prueba; no se dejan REAPER abiertos con proyectos de prueba.

TuneX muestra las guías del proyecto aunque aún no esté guardado. En una
pista con varias fuentes prevalece el compañero, seguido de ReaScript y del
archivo MIDI asociado a esa pista. **Aplicar** requiere que la guía y la pista
ARA activa tengan el mismo GUID; las guías de otras pistas sirven de referencia.
Al guardar el proyecto se guardan sus guías: se pueden reabrir sin el compañero.

Para construir los dos bundles desde la rama de trabajo:
`gh workflow run windows-vst3.yml --ref feat/midi-guide-macos -f ref=<SHA-completo> -f midi_guide=true`.
Descargar los artefactos en una carpeta temporal y configurar su ruta VST3
en un perfil desechable de REAPER. `TuneX.vst3` de trabajo permanece instalado.

En macOS, una sola tanda produce los dos VST3 Universal 2:
`gh workflow run macos-plugin.yml --ref feat/midi-guide-macos -f ref=<SHA-completo> -f arch=universal2 -f midi_guide=true`.
El pase nativo en REAPER (C1–C5) se hace con
`tools/reaper/start-reaper-test-macos.sh`; el detalle está en
`VERIFICACION-macOS.md`.

Para comprobar el host, crear el perfil desechable con
`tools/reaper/new-reaper-profile.ps1` (`New-ReaperTestProfile`), que lo siembra
desde `%APPDATA%\REAPER` (licencia incluida: sin ella REAPER abre en
evaluación, D-418) y deja los artefactos **al final** de `vstpath64` (después de
las rutas VST3 predeterminadas). Usar esa misma carpeta como `TEMP` y `TMP` para
aislar el MCP del editor de trabajo. Comprobar las rutas y SHA de ambos módulos
del proceso: REAPER puede encontrar también el TuneX instalado por coincidencia
de ID.

```powershell
. "$repo\tools\reaper\new-reaper-profile.ps1"
$ini = New-ReaperTestProfile -Path $profile -VstPaths @(
    '%COMMONPROGRAMFILES%\VST3', (Split-Path -Parent $bundleA), (Split-Path -Parent $bundleB)) -AudioMode 4
```

```text
reaper.exe -newinst -nosplash -cfgfile <perfil>\reaper.ini -new <repo>\midi-guide\check-presence-reaper.lua
```

El ReaScript usa dos pestañas desechables, dos pistas `Coros` por pestaña,
una fuente vacía en A y otra en B. Comprueba si el anfitrión permite dos
instancias del compañero en una pista y comprueba por el MCP local el texto
real del panel de TuneX y el contador de guías persistibles en cada pestaña.
La evidencia queda en `result.txt`.

## Prueba de captura (C3)

El mismo perfil desechable se puede usar con el nuevo compañero y el TuneX
validado en C2. Para compilar solo el compañero, añade `-f midi_guide_only=true`.
Usa una carpeta distinta bajo `%TEMP%\opencode\c3-midi-guide` como
`TUNEX_C3_FIXTURE_DIR` y apunta `TUNEX_C3_REFERENCE_SCRIPT` a
`tools/reaper/tunex_send_midi_guide.lua`. Ejecuta `check-capture-reaper.lua`
en el REAPER del perfil de prueba. El fixture usa la salida por archivo del
ReaScript y la redirige al perfil; compara inicio, fin y altura por nota en dos mapas
de tempo. El resultado y los JSON de ambas fuentes quedan junto al perfil.

## Prueba de documento (C4)

Usa `check-document-reaper.lua` en un perfil temporal bajo
`%TEMP%\opencode\c4-midi-guide`, con ambos bundles. Define
`TUNEX_C4_FIXTURE_DIR` en una carpeta nueva `fixture-*`,
`TUNEX_C4_AUDIO` en el WAV de control (`Renders/Clase A/1-Original.wav`)
y `TUNEX_C4_REFERENCE_SCRIPT` en el ReaScript de esta rama.
Arranca con `TUNEX_C4_STAGE=initial`, un perfil `initial` y un proyecto vacío.
El script comprueba precedencia, recaptura, audio de control y dos proyectos,
y escribe `with-guide.rpp` con el compañero quitado.

En otro proceso usa el perfil `restored`, abre `with-guide.rpp`, pasa el
mismo script y `TUNEX_C4_STAGE=restored`. Cuando `restored.txt` diga
`READY C4 remove`, ejecuta `invoke-remove-reaper.ps1` con el PID de ese
perfil y la carpeta `fixture-*`; invoca el botón accesible sin ratón ni
teclado. Abre el `without-guide.rpp` resultante en otro perfil (`deleted`)
con `TUNEX_C4_STAGE=deleted`. Guarda los logs de cada etapa junto a los RPP.
