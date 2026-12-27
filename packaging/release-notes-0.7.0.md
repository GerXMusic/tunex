# TuneX 0.7.0

Editor gratuito y de código abierto para afinar y ajustar el tiempo de
grabaciones monofónicas en un DAW con VST3 y ARA 2.

## Qué cambia desde 0.6.12

- **Limpieza interna sin cambios de audio:** se retiraron el panel clásico
  oculto y archivos o controles sin uso. No se tocaron el render, las leyes de
  compatibilidad del sonido ni el formato de proyecto; los proyectos guardados
  siguen abriéndose igual.
- **Barra superior más chica y clara:** quedan solo los controles visibles. El
  estado de análisis, grabación y avisos aparece en una línea no modal y el
  aviso de análisis se limpia al terminar.
- **PSOLA y Pitchcore más livianos:** editar con Clásico o Pitchcore ya no carga
  los pesos del vocoder. El vocoder solo se carga cuando el plan de render
  incluye bloques de Vocoder.
- **Ajustes y Acerca de:** `SettingsComponent` se dividió en dos archivos por
  responsabilidad; **Ajustes → Acerca de** muestra `TuneX v0.7.0` y el diálogo
  de notas de terceros conserva el tema activo y el aviso completo de licencias.
- **Canal de desarrollo:** el canal MCP local ya no crea `%TEMP%\tunex-mcp` si
  el directorio no existe. La versión se consulta en **Ajustes → Acerca de**.

## Qué descargar

| Para | Descarga |
| --- | --- |
| **Windows 10/11 x64** | [ZIP de Windows](https://github.com/GerXMusic/tunex/releases/download/v0.7.0/TuneX-0.7.0-Windows-x64.zip) o [instalador `.exe`](https://github.com/GerXMusic/tunex/releases/download/v0.7.0/TuneX-0.7.0-Windows-x64-Setup.exe). Incluye VST3 con DirectML, modelos y Visual C++ Redistributable. |
| **macOS 13+ en Apple silicon** | [ZIP de macOS](https://github.com/GerXMusic/tunex/releases/download/v0.7.0/TuneX-0.7.0-macOS-arm64.zip) o [instalador `.pkg`](https://github.com/GerXMusic/tunex/releases/download/v0.7.0/TuneX-0.7.0-macOS-arm64.pkg). Incluye VST3, AU y modelos. |
| **Instalación manual en Windows** | [VST3 suelto](https://github.com/GerXMusic/tunex/releases/download/v0.7.0/TuneX-0.7.0-Windows-x64-VST3.zip) y [ZIP de modelos](https://github.com/GerXMusic/tunex/releases/download/v0.7.0/TuneX-0.7.0-Windows-x64-models.zip). |
| **Manual sin instalar el plugin** | [Manual offline con imágenes y GIF](https://github.com/GerXMusic/tunex/releases/download/v0.7.0/TuneX-0.7.0-Manual-ES.zip) o [manual en GitHub](https://github.com/GerXMusic/tunex/blob/v0.7.0/MANUAL.md). |

Los ZIP de cada sistema incluyen el instalador, el desinstalador y el manual.
Extrae el ZIP completo y abre `docs/manual/index.html` en el navegador para
ver la edición ilustrada. El manual y sus medios también se copian al instalar.
Las sumas de los archivos publicados están en
[`SHA256SUMS.txt`](https://github.com/GerXMusic/tunex/releases/download/v0.7.0/SHA256SUMS.txt).

## Compatibilidad

- Usa **VST3 con ARA 2** para abrir y analizar una toma nueva. En 0.7.0 la
  interfaz del inserto sin ARA no muestra el control para iniciar una captura.
- Reinicia el DAW después de instalar o actualizar. La versión cargada se
  muestra en **Ajustes → Acerca de**.
- Los instaladores se distribuyen **sin firma de editor ni notarización**.
  Los bundles de macOS llevan firma ad hoc. Consulta el
  [capítulo de instalación](https://github.com/GerXMusic/tunex/blob/v0.7.0/MANUAL.md#instalación)
  si el sistema muestra un aviso.
- El código se distribuye bajo **AGPL-3.0**. Los modelos tienen sus licencias
  y avisos incluidos; consulta las condiciones de **CC BY-NC-SA 4.0** para el
  vocoder y GAME.

## Verificación

- Construido en GitHub Actions desde `main` en los workflows de Windows y
  macOS; los detalles de los runs y las sumas SHA-256 se agregan al publicar.
- Windows: `check-vst3.ps1` y `check-installer.ps1 -CheckManual`;
  `pluginval` 1.0.4 strictness 5.
- macOS: instalación en el home del runner, verificación del manual y del
  `moduleinfo.json`, y `pluginval` 1.0.4 strictness 5.
