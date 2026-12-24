# TuneX 0.6.3

Editor monofónico de afinación vocal (VST3 / ARA 2), gratis y de código abierto.
Esta versión reúne la línea 0.6 hasta la 0.6.3: el render de Tiempo sin Rubber Band
R3 y la sincronización de ediciones ARA entre instancias que comparten un ítem.

## Qué cambia

**Edición ARA compartida (0.6.3)**

- **Ediciones entre ítems ARA:** al cortar un ítem con TuneX o compartir una misma
  modificación ARA entre instancias, la edición confirmada en una ventana se adopta
  al abrir o activar la otra. Cerrar una ventana atrasada ya no pisa una edición más
  nueva, el guardado lee el estado compartido y un render atrasado se descarta. La
  reapertura reutiliza el análisis hidratado sin volver a analizar la fuente.
- **Versión visible:** Configuración muestra `TuneX v0.6.3`.

**Tiempo sin Rubber Band R3 (0.6.2)**

- La herramienta Tiempo (mover y estirar fronteras, comprimir, cuantizar) vuelve al
  camino de PSOLA en Clásico y Pitchcore y al retime de mel en Vocoder. Elimina el
  timbre metálico dentro del cuerpo estirado, los clics de los bordes exteriores y
  la cancelación en fronteras compartidas. Se corrige además el hueco de una nota
  que pisaba el cuerpo expandido de su vecina.

**Correcciones visuales de tiempo (0.6.1)**

- Tras estirar o comprimir notas, el blob, la curva F0 y el rayado de sibilantes
  leen la onda y la energía en las coordenadas de destino del render.

**Base 0.6.0 y 0.5.20**

- Incluye el cruce suave en fronteras compartidas y las mejoras de la línea 0.5:
  caché de bloques del vocoder, desbloqueo del motor al pausar, Transición en
  multiselección y macro Nivelar.
- Configuración muestra `TuneX v0.6.3`.

## Descargas

- **Windows x64:** `TuneX-0.6.3-Windows-x64.zip` (instalador + README + manual
  + desinstalador). También `TuneX-0.6.3-Windows-x64-Setup.exe` suelto.
- **macOS arm64:** `TuneX-0.6.3-macOS-arm64.zip` (paquete + README + manual +
  desinstalador). También `TuneX-0.6.3-macOS-arm64.pkg` suelto.
- **Solo el plugin (Windows):** `TuneX-0.6.3-Windows-x64-VST3.zip`; **no**
  lleva modelos.
- **Modelos (Windows):** `TuneX-0.6.3-Windows-x64-models.zip`.
- `SHA256SUMS.txt` con todos los archivos.

## Instalación

**Windows:** descomprime el ZIP y ejecuta el `Setup.exe`. SmartScreen avisará
porque no está firmado: **Más información > Ejecutar de todas formas**. El
instalador incluye los modelos y el VC++ Redistributable. Reinicia el DAW y
reescanea.

**macOS:** descomprime el ZIP y abre el `.pkg`. Si Gatekeeper lo bloquea, ve a
**Ajustes del Sistema > Privacidad y seguridad > Abrir igualmente**. Reinicia el
DAW y reescanea. El ARA en Mac va por **VST3**; el AU es para inserto normal.

Manual completo: `MANUAL.md` dentro de cada ZIP.

## Desinstalación

- **Windows:** Configuración > Aplicaciones > TuneX, o
  `UNINSTALL-Windows.cmd` del ZIP (pide administrador; permite borrar también
  los modelos).
- **macOS:** `UNINSTALL-macOS.command` del ZIP, o borra el VST3, el AU y
  `~/Library/Application Support/GerX/TuneX`.

## Requisitos y avisos

- Windows 10/11 x64; macOS 13+ en Apple silicon (arm64).
- Host con VST3. ARA 2 opcional pero recomendado.
- **Sin firma ni notarización:** Windows SmartScreen y macOS Gatekeeper
  avisarán.
- **Es monofónico.** Una voz por instancia.
- El análisis de una toma larga puede tardar 10–13 s; la primera nota tarda.
- El conteo de notas de GAME puede variar entre análisis (no determinista).
- El motor **Pitchcore no reajusta el tiempo**.
- El vocoder usa pesos **CC BY-NC-SA 4.0**: uso gratuito, no venta.
- Una instancia con una toma larga puede llegar a ~1,8 GB de pico.

## Compañero TuneX MIDI Guide

El compañero **TuneX MIDI Guide (GerX)** sigue como VST3 independiente para
Windows x64. El plugin principal no lo necesita para funcionar.

## Verificación

- Construido en GitHub Actions desde `fix/0.6.3-ara-sync-items` / `main`.
- `pluginval` 1.0.4 strictness 5 **SUCCESS** en los instaladores.
- REAPER aislado: módulo cargado con SHA exacto, `BridgePing=true`, instancia
  cerrada.
- Windows: instalación y desinstalación en máquina limpia, con el SHA del VST3
  instalado comparado con el del ZIP.
- macOS: instalación en el home y `pluginval` 5 en el mismo runner; el paquete
  no se publica si el check falla.
- Los SHA-256 de todos los archivos están en `SHA256SUMS.txt`.
