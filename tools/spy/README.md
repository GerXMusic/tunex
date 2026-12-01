# TuneX Spy — sonda MIDI de C0

VST3 desechable para Windows x64. Se registra como **TuneX Spy** (*Fx / Tools*), con
una entrada de eventos MIDI, sin buses de audio ni salida MIDI. Usar en una pista de
prueba: los eventos no pasan a los dispositivos siguientes. No tiene editor.

## Compilar

Desde la raíz de `tunex-d309`, con Visual Studio 2026 y el submódulo de JUCE ya
presente:

```powershell
cmake -S tools/spy -B tools/spy/build -G "Visual Studio 18 2026" -A x64
powershell -NoProfile -ExecutionPolicy Bypass -File "..\Pitchcore\tools\windows\build-safe.ps1" `
  -BuildDir "$PWD\tools\spy\build" -Config Release -Target TuneXSpy -Priority Idle
```

El resultado es la carpeta `tools/spy/build/TuneXSpy.vst3`. Copiar la carpeta completa
a una ruta VST3 que escanee el host. Para retirarla, quitar las instancias, cerrar
el host (incluido su proceso puente si lo usa) y retirar la copia. El CMake usa solo
cabeceras del SDK VST3 que ya contiene JUCE; no descarga dependencias. No hay
binario CLAP en esta fase: no se encontraron las cabeceras del SDK en el entorno local.

## Leer la medición

El módulo añade líneas a `%TEMP%\tunex-spy.log` del proceso que lo carga. Cada línea
incluye `format`, `pid` e `instance`. Usar una instancia a la vez y conservar también
el PID del DAW para detectar un proceso anfitrión separado. El escaneo puede crear
instancias breves con solo `mark=load`/`unload`.

- `processing_start` y `processing_stop` son llamadas de ciclo de vida VST3.
  `play` y `stop` indican un cambio de transporte observado en `process()`;
  si el host deja de llamar al plugin al parar, `stop` puede faltar.
- `mode` distingue `realtime`, `prefetch` y `offline` según VST3. Si se pidió un
  bounce offline pero entró con otro modo, registrar las dos cosas.
- `events` cuenta los eventos del bus de entrada VST3, con `note_on`, `note_off` y
  `live` (bandera del host) como controles. No cuenta MIDI que el host decide no
  presentar como evento VST3, como posibles mensajes mapeados a parámetros.
- `ppq` es el rango de `Event::ppqPosition` tal como llega. `ppq_from_offset` es
  el rango calculado con `block_ppq`, tempo, frecuencia y desplazamiento en
  muestras. `NA` indica que no hubo valor utilizable. Un `ppq=0..0` repetido
  lejos del comienzo del proyecto debe contrastarse con `ppq_from_offset`.
- `track_name` y `track_color` figuran como «no disponible» en VST3. No se usan
  extensiones privadas del host.
- El hilo de audio solo encola; el hilo de escritura vacía la cola al cerrar.
  Un `mark=overflow` invalida el recuento. Una carga con silencio total en el log
  puede indicar otro `%TEMP%` o falta de permiso para escribir.
