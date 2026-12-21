# TuneX 0.5.20

Editor monofónico de afinación vocal (VST3 / ARA 2), gratis y de código abierto.
Esta versión reúne las mejoras de la línea 0.5 desde la 0.5.16: caché de bloques
del vocoder, desbloqueo del motor al pausar y las dos herramientas nuevas de
edición 0.5.20.

## Qué cambia

**Edición 0.5.20**

- **Transición en multiselección:** el conector de una nota seleccionada
  conserva la selección y aplica el mismo porcentaje (0–100 %, 100 % = 350 ms)
  a las uniones salientes válidas de todas las notas seleccionadas; si se agarra
  un conector fuera de la selección se edita solo esa unión. Respeta huecos,
  límites de región y notas sin unión saliente. Inspector y arrastre comparten
  valor, un gesto es un Deshacer y un clic sin arrastre no edita.
- **Nivelar:** menú con fuerzas de 10, 20, 30, 40 y 50 % en ambos sentidos y
  submenús «Solo subir notas suaves» y «Solo bajar notas fuertes». Calcula el
  nivel de cada nota en dB, excluye silencios/ruido breve y notas inválidas,
  respeta fades y límites de ganancia, publica también los ítems no activos y
  registra un único Deshacer.

**Línea 0.5 anterior**

- **0.5.17:** caché en memoria por bloque del vocoder (tope 256 MiB); repetir o
  deshacer una edición reutiliza los bloques ya inferidos.
- **0.5.19:** el selector de motor se libera al pausar el transporte en REAPER
  mediante un latido de 500 ms; mientras el transporte suena sigue bloqueado.

**Base 0.5.16**

- Audio guardado/exportado y ediciones coherentes; bypass que no lanza render;
  vista, zoom, altura de onda, idioma en Configuración y audición al tocar.
- Configuración muestra `TuneX v0.5.20`.

## Descargas

- **Windows x64:** `TuneX-0.5.20-Windows-x64.zip` (instalador + README + manual
  + desinstalador). También `TuneX-0.5.20-Windows-x64-Setup.exe` suelto.
- **macOS arm64:** `TuneX-0.5.20-macOS-arm64.zip` (paquete + README + manual +
  desinstalador). También `TuneX-0.5.20-macOS-arm64.pkg` suelto.
- **Solo el plugin (Windows):** `TuneX-0.5.20-Windows-x64-VST3.zip`; **no**
  lleva modelos.
- **Modelos (Windows):** `TuneX-0.5.20-Windows-x64-models.zip`.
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

- Construido en GitHub Actions desde `fix/0.5.20-transicion-nivelar` / `main`.
- `pluginval` 1.0.4 strictness 5 **SUCCESS** en los instaladores.
- REAPER aislado: módulo cargado con SHA exacto, `BridgePing=true`, instancia
  cerrada.
- Windows: instalación y desinstalación en máquina limpia, con el SHA del VST3
  instalado comparado con el del ZIP.
- macOS: instalación en el home y `pluginval` 5 en el mismo runner; el paquete
  no se publica si el check falla.
- Los SHA-256 de todos los archivos están en `SHA256SUMS.txt`.
