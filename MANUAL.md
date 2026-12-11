# TuneX 0.5.16 — manual de uso

Este manual cubre lo básico para empezar, las herramientas, los motores y las
cosas que conviene saber. TuneX es un editor **monofónico** de afinación: una
voz por instancia.

## 1. Instalación

### Windows (instalador)

1. Ejecuta `TuneX-0.5.16-Windows-x64-Setup.exe`.
2. SmartScreen puede avisar porque el instalador no está firmado:
   **Más información > Ejecutar de todas formas**.
3. El instalador copia el VST3, los modelos de IA, las licencias y el
   redistribuible de Visual C++.
4. Reinicia el DAW y vuelve a escanear plugins.

El VST3 queda en `C:\Program Files\Common Files\VST3\TuneX.vst3` y los modelos
en `C:\ProgramData\GerX\TuneX\models`.

### macOS (instalador)

1. Abre `TuneX-0.5.16-macOS-arm64.pkg`.
2. Si Gatekeeper lo bloquea, ve a **Ajustes del Sistema > Privacidad y
   seguridad** y pulsa **Abrir igualmente**.
3. El paquete instala el VST3, el Audio Unit (opcional), los modelos y las
   licencias en tu carpeta de usuario.
4. Reinicia el DAW y vuelve a escanear.

Si el plugin sigue sin aparecer, ejecuta en Terminal y reinicia el DAW:

```bash
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/TuneX.vst3 \
  ~/Library/Audio/Plug-Ins/Components/TuneX.component
```

### Instalación manual

**Windows:** copia `TuneX.vst3` a `C:\Program Files\Common Files\VST3\` y la
carpeta `models` a `%APPDATA%\GerX\TuneX\models` (o a
`%PROGRAMDATA%\GerX\TuneX\models`). Hace falta el VC++ Redistributable x64.

**macOS:** copia `TuneX.vst3` a `~/Library/Audio/Plug-Ins/VST3/` y, si quieres
el AU, `TuneX.component` a `~/Library/Audio/Plug-Ins/Components/`. Copia
`models` a `~/Library/Application Support/GerX/TuneX/models`.

## 2. Primer arranque

1. Inserta TuneX en una pista de voz.
2. En un host con ARA 2, abre el editor ARA del plugin y deja que analice el
   proyecto. En una toma de 4 minutos la primera nota puede tardar 10–13 s.
3. Sin ARA, el plugin funciona como inserto normal: captura el audio de la
   pista y lo analiza.
4. Elige el motor en el panel **Motor** (ver más abajo).
5. Empieza a editar.

## 3. La ventana

- **Barra superior:** reproducción, posición, zoom, herramientas, ajustes,
  guardar/exportar y el **indicador de render** (cambia de color según el motor
  del pase; ya no hay barra blanca sobre las notas).
- **Piano roll:** las notas de la voz, la forma de onda y la curva de tono.
  Arriba, la regla de tiempo.
- **Rail izquierdo:** paneles de **Motor**, **Armonía**, **Capas/Guías MIDI**,
  **Inspector** y **Ajustes**.
- **Inspector:** parámetros de la nota seleccionada (afinación, modulación,
  formante, amplitud, tiempo, motor, fades…).
- **Teclado de referencia:** a la izquierda del piano roll; sirve para oír
  notas y ver la tónica estimada.

## 4. Conceptos

- **Nota:** un segmento de voz con una altura estable. Se puede mover, afinar,
  estirar, separar, unir, silenciar o eliminar.
- **Curva de tono:** la línea que sigue la afinación dentro de la nota. La
  curva gris es la original; la blanca/azul es la editada.
- **Bloque:** una frase de notas contiguas. El motor se puede cambiar por
  bloque.
- **Motor:** el algoritmo que resintetiza el audio.
- **Análisis:** TuneX detecta notas y afinación; es necesario antes de editar.

## 5. Herramientas

La barra de herramientas (y sus atajos de función, si el host los pasa) incluye:

- **Seleccionar / mover:** selecciona notas; arrastra para moverlas en tiempo o
  altura. Con modificadores puedes imantar a la escala o mover solo el tono.
- **Tono:** dibuja la curva de afinación. El lápiz pinta el tono; la goma borra
  el trazo. La curva se puede editar también con el inspector.
- **Tiempo:** mueve una nota o estira su borde. La barra compartida entre dos
  notas mueve las dos.
- **Formante:** desplaza los formantes sin cambiar la altura.
- **Amplitud:** cambia el volumen de la nota.
- **Fades:** fade in/out por nota (ganancia).
- **Separar:** corta una nota en dos. **Unir:** junta notas contiguas.
- **Silenciar / eliminar:** la nota deja de sonar o se convierte en un hueco.

Con una nota seleccionada, el **inspector** permite ajustar valores con
precisión. **Doble clic** sobre una nota restablece sus ediciones. **Ctrl/Cmd+Z**
deshace y **Ctrl/Cmd+Mayús+Z** rehace.

### Consejos de edición

- Trabaja con zoom alto para dibujar curvas; el zoom bajo es para navegar.
- La curva solo se puede pintar donde hay voz; las consonantes y el silencio
  no se pintan.
- Si una nota se mueve en el tiempo, su análisis de origen se conserva: el
  estirado no reinventa la voz.
- Al separar una nota, las dos mitades se afinan según su propia media.
- La goma del lápiz borra el trazo, no la nota.

## 6. Motores

En el panel **Motor**:

- **Clásico (PSOLA):** motor propio, ligero y predecible. Buen punto de partida.
- **Vocoder:** motor neuronal (PC-NSF-HiFiGAN). Más natural en voces, más
  pesado; sus pesos son CC BY-NC-SA 4.0.
- **Pitchcore:** motor propio del proyecto para edición de tono. **No reajusta
  el tiempo** (no usa `sourceFrame`); para mover/estirar usa Clásico o Vocoder.

Hay un motor **global del proyecto** y un motor **por bloque** (sustituye al
global en esa frase). El selector de bloque solo se activa con una selección
explícita.

**Mientras el transporte suena no se puede cambiar de motor.** El selector se
deshabilita y el rail explica por qué; al parar vuelve a estar disponible. Es
deliberado: un cambio de motor re-renderiza el proyecto y, si suena, se oiría
una mezcla transitoria de dos motores.

## 7. Armonía

1. Elige la **escala** y la **tónica** en el panel de armonía.
2. Selecciona las notas (o no selecciones nada para aplicar a todas).
3. Pulsa el intervalo: **3.ª, 4.ª, 5.ª, 6.ª u 8.ª**, arriba o abajo.
4. La tercera mayor o menor la decide la escala elegida.

La armonía crea o modifica las notas necesarias; se puede deshacer.

## 8. Guías MIDI

El panel de capas/guías permite:

- **Importar del proyecto:** lee el MIDI del proyecto del DAW (si el host lo
  expone) y lo usa como guía.
- **Ver fantasmas:** muestra las notas de la guía detrás de las notas reales.
- **Capas por pista:** activa/desactiva cada guía con el ojo; la guía activa
  manda.
- **Aplicar:** lleva la guía a las notas editables, con undo.

Las guías se guardan con el proyecto y se pueden reabrir.

## 9. Reproducción y audición

- **Play/Pausa/Stop** en la barra superior; en modo plugin el transporte lo
  manda el DAW.
- **Audición de nota:** al seleccionar o arrastrar una nota se puede oír el
  resultado (según el ajuste de audición).
- **Teclado de referencia:** pulsa las teclas para oír notas; muestra la tónica
  estimada cuando hay evidencia.
- **Auto-scroll:** sigue el cursor durante la reproducción; si lo apagas, la
  vista se queda donde está.

## 10. Guardar, reabrir y exportar

- **Guardar:** guarda el proyecto del DAW; el estado de TuneX viaja con él
  (análisis, ediciones, motores por bloque, guías).
- **Reabrir:** el editor restaura el estado y no vuelve a analizar si ya estaba
  guardado.
- **Exportar audio/MIDI:** desde el menú de la barra superior; exporta el audio
  procesado o las notas.

## 11. Problemas frecuentes

- **No aparece el plugin:** reinicia el DAW y vuelve a escanear. En Windows
  comprueba el VC++ Redistributable; en macOS revisa Privacidad y seguridad.
- **No analiza / tarda mucho:** es normal en tomas largas; espera a la primera
  nota. Si no arranca, revisa que los modelos estén en su carpeta.
- **El selector de motor no responde:** el transporte está sonando. Páralo.
- **Se oye una mezcla rara al cambiar de motor:** no cambies con Play activo;
  el bloqueo existe para evitarlo.
- **La curva se ve cortada:** solo se dibuja donde hay voz; consonantes y
  silencios no llevan curva.
- **Memoria alta:** una toma larga con el vocoder puede llegar a ~1,8 GB.
  Cierra el editor o usa Clásico.
- **Las notas cambian de número entre análisis:** GAME no es determinista; el
  audio de la misma sesión no cambia por eso.

## 12. Desinstalación

### Windows

- **Configuración > Aplicaciones > TuneX**, o
- ejecuta `UNINSTALL-Windows.cmd` del ZIP (pide permisos de administrador).
- Para borrar también los modelos y las licencias, acepta la pregunta del
  desinstalador.

### macOS

- Ejecuta `UNINSTALL-macOS.command` del ZIP, o
- borra a mano:
  `~/Library/Audio/Plug-Ins/VST3/TuneX.vst3`,
  `~/Library/Audio/Plug-Ins/Components/TuneX.component` y
  `~/Library/Application Support/GerX/TuneX`.

## 13. Licencia, origen y créditos

TuneX es software libre **AGPL-3.0**, gratis, sin garantía. Su linaje es:

1. **HachiTune** (KCKT0112 y colaboradores): fuente original.
2. **PitchNet 0.7.2** (Session Loops): derivado de HachiTune.
3. **Kinu Tune** (Keinoaza, 2026-10-19 a 2026-10-22): fork de PitchNet y
   **base directa de TuneX**; versiones 0.1.0 a 0.1.3. Códigos: fabricante
   `Kein`, plugin `Kntu` (release) / `Kntd` (desarrollo).
4. **TuneX** (Germán Aguirre, alias GerX, desde 2026-11-22): continuación de Kinu Tune. **D-272** la
   renombró y cambió el código de plugin a `TunX` / `TunD`; conserva el
   fabricante `Kein`. Los proyectos de Kinu Tune no migran solos.

Los modelos GAME y el vocoder PC-NSF-HiFiGAN son **CC BY-NC-SA 4.0**
(OpenVPI): se puede usar y redistribuir gratis, pero no vender. Los textos
completos están en `LICENSE`, `THIRD_PARTY_NOTICES.txt` y `licenses/`.

Código fuente: <https://github.com/GerXMusic/tunex>.
