# TuneX 0.5.16

Editor monofónico de afinación vocal (VST3 / ARA 2), gratis y de código abierto.
Esta versión cierra la tanda de **estabilidad de render y edición** que empezó en
0.5.9: lo que se ve, lo que suena y lo que se guarda vuelven a ser lo mismo.

## Qué cambia

**Render, guardado y exportación**

- El archivo del proyecto guarda siempre la forma de onda **procesada** y una
  huella de revisión del modelo y del audio. Un render que llega tarde ya no pisa
  una edición más nueva, y al reabrir no se carga un audio atrasado.
- Con el editor cerrado, una edición pendiente se resuelve antes de exportar; la
  exportación offline no sirve audio de una revisión anterior.
- Abrir o cerrar el editor sin editar ya no dispara un render.

**Bypass**

- El bypass es presentación, no una edición: conmutarlo no lanza un render ni
  marca notas.
- El botón, la curva y el audio cambian juntos. La vista de fuente se dibuja
  igual en el item activo y en los vecinos, con la forma de onda y la F0 de la
  fuente.

**Vista e idioma**

- Cambiar de pista conserva el encuadre, el zoom y la altura de onda; el
  auto-encuadre solo actúa en la primera apertura.
- El **idioma** se mudó a **Configuración > General**.
- La altura de onda se guarda y se aplica también a las capas cacheadas.
- Configuración muestra la versión: `TuneX v0.5.16`.

**Audición**

- Con la audición vocal activa y el transporte parado, tocar una nota suena. Con
  el host reproduciendo sigue sin audicionar, como corresponde.

## Descargas

- **Windows x64:** `TuneX-0.5.16-Windows-x64.zip` (instalador + README + manual
  + desinstalador). También `TuneX-0.5.16-Windows-x64-Setup.exe` suelto.
- **macOS arm64:** `TuneX-0.5.16-macOS-arm64.zip` (paquete + README + manual +
  desinstalador). También `TuneX-0.5.16-macOS-arm64.pkg` suelto.
- **Solo el plugin (Windows):** `TuneX-0.5.16-Windows-x64-VST3.zip`; **no**
  lleva modelos.
- **Modelos (Windows):** `TuneX-0.5.16-Windows-x64-models.zip`.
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

El compañero **TuneX MIDI Guide (GerX)** no cambia en esta versión: sigue siendo
un VST3 independiente para Windows x64. El plugin principal no lo necesita para
funcionar.

## Verificación

- Construido en GitHub Actions desde `fix/0.5.9-estabilidad`.
- `pluginval` 1.0.4 strictness 5 **SUCCESS** en los dos instaladores.
- Windows: instalación y desinstalación en máquina limpia, con el SHA del VST3
  instalado comparado con el del ZIP.
- macOS: instalación en el home y `pluginval` 5 en el mismo runner; el paquete
  no se publica si el check falla.
- Los SHA-256 de todos los archivos están en `SHA256SUMS.txt`.
