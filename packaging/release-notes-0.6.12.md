# TuneX 0.6.12

Editor gratuito y de código abierto para afinar y ajustar el tiempo de
grabaciones monofónicas en un DAW con VST3 y ARA 2.

## Qué cambia desde 0.6.3

- **Manual ilustrado en español:** 13 capítulos, primera edición guiada en
  REAPER, mapa del editor y ocho animaciones de gestos reales. La edición HTML
  se abre sin conexión y tiene búsqueda y controles de reproducción de GIF.
- **Capas:** Guías MIDI, Voces y Macros de armonía reunidas en un panel con
  desplazamiento. El ojo controla la visibilidad, la chincheta fija la fila
  y el doble clic permite renombrarla.
- **MIDI multipista:** los archivos pueden aportar una guía por pista y canal
  con notas. Es posible vincular una guía con una voz por nombre si la
  coincidencia es única.
- **Interfaz y ajustes:** tres temas (Oscuro, Gris y Claro), ocho colores de
  acento, faders de saturación, contraste y brillo, atajos editables, textos
  revisados en seis idiomas y nuevos créditos en **Acerca de**.
- **Referencias de edición:** afinación La4 configurable en Hz, grilla con
  tresillos y cuantización alineada al compás. Los controles de zoom, el
  panel Motor, el aviso de análisis y las guías se adaptan al tema.

## Qué descargar

| Para | Descarga |
| --- | --- |
| **Windows 10/11 x64** | [ZIP de Windows](https://github.com/GerXMusic/tunex/releases/download/v0.6.12/TuneX-0.6.12-Windows-x64.zip) o [instalador `.exe`](https://github.com/GerXMusic/tunex/releases/download/v0.6.12/TuneX-0.6.12-Windows-x64-Setup.exe). Incluye VST3 con DirectML, modelos y Visual C++ Redistributable. |
| **macOS 13+ en Apple silicon** | [ZIP de macOS](https://github.com/GerXMusic/tunex/releases/download/v0.6.12/TuneX-0.6.12-macOS-arm64.zip) o [instalador `.pkg`](https://github.com/GerXMusic/tunex/releases/download/v0.6.12/TuneX-0.6.12-macOS-arm64.pkg). Incluye VST3, AU y modelos. |
| **Instalación manual en Windows** | [VST3 suelto](https://github.com/GerXMusic/tunex/releases/download/v0.6.12/TuneX-0.6.12-Windows-x64-VST3.zip) y [ZIP de modelos](https://github.com/GerXMusic/tunex/releases/download/v0.6.12/TuneX-0.6.12-Windows-x64-models.zip). |
| **Manual sin instalar el plugin** | [Manual offline con imágenes y GIF](https://github.com/GerXMusic/tunex/releases/download/v0.6.12/TuneX-0.6.12-Manual-ES.zip) o [manual en GitHub](https://github.com/GerXMusic/tunex/blob/v0.6.12/MANUAL.md). |

Los ZIP de cada sistema incluyen el instalador, el desinstalador y el manual.
Extrae el ZIP completo y abre `docs/manual/index.html` en el navegador para
ver la edición ilustrada. El manual y sus medios también se copian al instalar.
Las sumas de los archivos publicados están en
[`SHA256SUMS.txt`](https://github.com/GerXMusic/tunex/releases/download/v0.6.12/SHA256SUMS.txt).

## Compatibilidad

- Usa **VST3 con ARA 2** para abrir y analizar una toma nueva. En 0.6.12 la
  interfaz del inserto sin ARA no muestra el control para iniciar una captura.
- Reinicia el DAW después de instalar o actualizar. La versión cargada se
  muestra en **Ajustes → Acerca de**.
- Los instaladores se distribuyen **sin firma de editor ni notarización**.
  Los bundles de macOS llevan firma ad hoc. Consulta el
  [capítulo de instalación](https://github.com/GerXMusic/tunex/blob/v0.6.12/MANUAL.md#instalación)
  si el sistema muestra un aviso.
- El código se distribuye bajo **AGPL-3.0**. Los modelos tienen sus licencias
  y avisos incluidos; consulta las condiciones de **CC BY-NC-SA 4.0** para el
  vocoder y GAME.
