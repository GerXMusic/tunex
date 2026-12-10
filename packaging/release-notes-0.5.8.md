# TuneX 0.5.8

Editor monofónico de afinación vocal (VST3 / ARA 2), gratis y de código
abierto. Esta versión cierra la línea 0.5 y **se publica** con instaladores
para Windows y macOS.

## Qué cambia

- **La barra blanca del render ya no aparece sobre las notas.** El estado del
  render vive en la barra superior y su color indica el motor del pase:
  Clásico azul, Vocoder rojo, Pitchcore amarillo. Con el cajón **Motor**
  abierto, los bordes de las notas se siguen encendiendo como antes.
- **El selector de motor ya no se queda bloqueado.** Tras una ráfaga de
  Play/Pausa el host manda: el selector se desbloquea en cuanto el transporte
  para, el aviso desaparece y el canal MCP acepta el cambio. Abrir el editor
  con el host reproduciendo deja el selector deshabilitado, como debe.
- **Sin repintado de 60 Hz con el cajón Motor cerrado:** menos trabajo de
  pintura durante el render.
- **Textos corregidos** (acentos y eñes) en el rail y en el canal MCP.
- **Audio sin cambios** respecto de 0.5.7 en la misma sesión.

## Descargas

- **Windows x64:** `TuneX-0.5.8-Windows-x64.zip` (instalador + README + manual
  + desinstalador). También `TuneX-0.5.8-Windows-x64-Setup.exe` suelto.
- **macOS arm64:** `TuneX-0.5.8-macOS-arm64.zip` (paquete + README + manual +
  desinstalador). También `TuneX-0.5.8-macOS-arm64.pkg` suelto.
- **Solo el plugin (Windows):** `TuneX-0.5.8-Windows-x64-VST3.zip`; **no**
  lleva modelos.
- **Modelos (Windows):** `TuneX-0.5.8-Windows-x64-models.zip`.
- `SHA256SUMS.txt` con todos los archivos.

## Instalación

**Windows:** descomprime el ZIP y ejecuta el `Setup.exe`. SmartScreen avisará
porque no está firmado: **Más información > Ejecutar de todas formas**. El
instalador incluye los modelos y el VC++ Redistributable. Reinicia el DAW y
reescanea.

**macOS:** descomprime el ZIP y abre el `.pkg`. Si Gatekeeper lo bloquea, ve a
**Ajustes del Sistema > Privacidad y seguridad > Abrir igualmente**. Reinicia
el DAW y reescanea. El ARA en Mac va por **VST3**; el AU es para inserto normal.

Manual completo: `MANUAL.md` dentro de cada ZIP.

## Desinstalación

- **Windows:** Configuración > Aplicaciones > TuneX, o
  `UNINSTALL-Windows.cmd` del ZIP (pide administrador; permite borrar también
  los modelos).
- **macOS:** `UNINSTALL-macOS.command` del ZIP, o borra el VST3, el AU y
  `~/Library/Application Support/GerX/TuneX`.

## Compañero TuneX MIDI Guide 0.1.1

El compañero **TuneX MIDI Guide** pasa a mostrarse como **`TuneX MIDI Guide
(GerX)`** (antes Keinoaza), con copyright de Germán Aguirre (GerX). Es un VST3
independiente para Windows x64; no cambia el plugin principal. El bundle id
técnico se conserva para no romper proyectos que ya lo tengan insertado.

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

## Verificación

- Módulo Windows/macOS construido en GitHub Actions; `pluginval` 1.0.4
  strictness 5 **SUCCESS** en ambos instaladores.
- Windows: instalación y desinstalación verificadas en máquina limpia, con el
  SHA del VST3 instalado comparado con el del ZIP.
- macOS: instalación en el home y `pluginval` 5 en el mismo runner; el paquete
  no se publica si falla.
- Código y decisiones: <https://github.com/GerXMusic/tunex> y
  <https://github.com/GerXMusic/Pitchcore> (ramas `fix/0.5.8-motores` y
  `docs/0.5.8`).

## Licencia

AGPL-3.0. Linaje: **HachiTune** (fuente) -> **PitchNet 0.7.2** (Session
Loops) -> **Kinu Tune** (Keinoaza, 2026-10-19 a 2026-10-22, base directa de
TuneX) -> **TuneX** (Germán Aguirre, alias GerX, desde 2026-11-22; renombrada
por D-272). Modelos
GAME y PC-NSF-HiFiGAN: CC BY-NC-SA 4.0 (OpenVPI). Ver `LICENSE`,
`THIRD_PARTY_NOTICES.txt` y `licenses/`.
