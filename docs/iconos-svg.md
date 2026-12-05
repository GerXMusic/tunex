# Iconos SVG editables (0.3.12)

Los iconos de herramienta, de la barra superior, del rail y de los cursores
pueden reemplazarse por arte propio **sin tocar C++**. Basta con dejar un
`<nombre>.svg` en `Resources/images/`: `juce_add_binary_data` lo incrusta y
`drawGuiIcon` lo usa en lugar de la figura vectorial interna.

Si el archivo no existe, se dibuja el icono de código de siempre. Nada se rompe
por dejar la carpeta vacía.

## Reglas del SVG

- Lienzo **cuadrado** con `viewBox="0 0 24 24"` (el icono se centra y escala
  dentro de su caja; el marco no se deforma).
- Formas **rellenas**, no trazos finos. Un trazo de 1 px se ve quebrado a 12 px
  de cursor: convertir trazo a contorno en el editor de vectores.
- Color **negro** (`#000000`) en relleno y trazo: el código reemplaza el negro
  por el color del tema (normal, hover, activo). No usar blanco ni colores fijos,
  salvo que se quiera que ese elemento no cambie con el estado.
- Fondo **transparente**, sin sombras ni degradados a color.
- Un archivo por icono. Nada de sprites ni tiras de estados: el estado lo pinta
  la app.

## Nombres de archivo

El nombre del archivo define el recurso incrustado. `juce_add_binary_data`
conserva `[A-Za-z0-9_]`, convierte `.` en `_` y **elimina** `-` y espacios. Por
eso todos los nombres van con guion bajo. Ejemplo: `pitch_tool.svg` →
`pitch_tool_svg`.

| Icono | Archivo |
|---|---|
| Rail: notas / inspector | `notes.svg` |
| Rail: motor | `engine.svg` |
| Rail: capas / pistas | `tracks.svg` |
| Rail: armonía | `harmony.svg` |
| Rail: guía MIDI | `midiguide.svg` |
| Rail: ajustes | `settings.svg` |
| Herramienta Mano / principal | `main_tool.svg` |
| Herramienta Tono | `pitch_tool.svg` |
| Herramienta Formante | `formant_tool.svg` |
| Herramienta Amplitud | `amplitude_tool.svg` |
| Herramienta Separación (tijera) | `separation_tool.svg` |
| Herramienta Tiempo | `timing_tool.svg` |
| Herramienta Mano (pan) | `pan_tool.svg` |
| Herramienta Lupa | `zoom_tool.svg` |
| Nodos de curva | `curve_nodes.svg` |
| Lápiz | `pencil_tool.svg` |
| Modulación | `pitch_modulation.svg` |
| Inclinación | `pitch_tilt.svg` |
| Separación por espacio | `separation_space.svg` |
| Fade in | `fade_in_tool.svg` |
| Fade out | `fade_out_tool.svg` |
| Menú (tres puntos) | `menu.svg` |
| Cerrar | `close.svg` |
| Flechas de submenú | `chevron_down.svg`, `chevron_left.svg`, `chevron_right.svg` |
| Play | `play.svg` |
| Stop | `stop.svg` |
| Loop | `loop.svg` |
| Deshacer | `undo.svg` |
| Rehacer | `redo.svg` |
| Grabar | `record.svg` |
| Audición | `audition.svg` |

## Qué se actualiza solo

- Barra fija y tarjeta flotante (comparten `toolIconStrip`).
- Píldora del clic derecho (`ToolPill`).
- Rail lateral (`SideRail`).
- **Cursores de herramienta**: `makeToolCursorImage` compone la flecha con el
  mismo `drawGuiIcon`, así que el badge del cursor usa el SVG automáticamente.
  `makeOutlinedToolCursorImage`, el cursor de stretch y el de transición también.

## Qué sigue siendo PNG

- Cursores de corte, unión y lupa de Ctrl: `split-cursor.png`,
  `merge-cursor.png`, `zoom.png` (~32–40 px; se reducen a la mitad al cargar).
- Logo: `logo.png`.
- Botones legacy y ocultos en 0.3.11 (`play.png`, `stop.png`, `select.png`,
  `split.png`, `drawing.png`, `timing.png`, `scroll.png`, `side.png`,
  `tracks.png`, `region.png`, `audition.png`, `record.png`). Son tiras
  verticales de estados; no sirven de molde para arte nuevo.
- `undo.png` y `redo.png` se usan todavía en la barra (también tiras
  verticales). Se pueden reemplazar por `undo.svg` / `redo.svg` con el gancho
  nuevo, que además sale nítido.

## Cómo probarlo

1. Copiar los SVG a `Resources/images/`.
2. Compilar (en esta máquina el VST3 se enlaza en la nube):
   `powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\traer-build-nube.ps1 -Disparar`
3. Para validar solo que compila el gancho, en local:
   `build-safe.ps1 -BuildDir build-dml -Config Release -Target ToolCatalogTests`

El `GLOB CONFIGURE_DEPENDS` de `CMakeLists.txt` detecta los archivos nuevos;
si no aparecen, volver a configurar (`cmake -S . -B build-dml ...`).
