<div align="center">
  <h1>TuneX</h1>
  <p>Editor monofónico de afinación vocal, estilo VariAudio/Melodyne, como plugin VST3 / ARA 2.<br>
  A monophonic vocal pitch editor with VariAudio/Melodyne-style controls, shipped as a VST3 / ARA 2 plug-in.</p>
</div>

TuneX es **gratis y de código abierto** (AGPL-3.0). No se vende. Está pensado
para voces monofónicas: afinar, mover notas, corregir vibrato, modelar
formantes, separar sílabas, crear armonías y trabajar con guías MIDI.

- **[Manual ilustrado de TuneX](MANUAL.md):** primera edición en REAPER, referencia
  por herramienta y GIF de los gestos. En el ZIP, abre `docs/manual/index.html`
  para leerlo en el navegador y reproducir los GIF.
- **Descargas:** [github.com/GerXMusic/tunex/releases](https://github.com/GerXMusic/tunex/releases).
- **Código:** [github.com/GerXMusic/tunex](https://github.com/GerXMusic/tunex).

## Novedades 0.7.1

- **Salida publicada sin subgraves añadidos:** el audio editado que TuneX
  entrega al DAW o exporta ya no suma energía por debajo de 35 Hz en los tramos
  donde la edición cambia la señal. El grave original se conserva y, si no hay
  exceso, el audio sale intacto. La versión se consulta en **Ajustes → Acerca de**.
- **Proyectos anteriores:** al abrir por primera vez un proyecto guardado con
  una versión anterior, la limpieza se aplica una sola vez al audio procesado
  archivado.

## Novedades 0.7.0

- **Mantenimiento sin cambios de audio:** limpieza interna de código y archivos
  sin uso, sin tocar el render, las leyes de compatibilidad ni el formato de
  proyecto. La versión se consulta en **Ajustes → Acerca de**.
- **Barra superior más limpia:** solo controles visibles y mensaje de estado no
  modal para análisis, grabación y avisos; el aviso de análisis se limpia al
  terminar.
- **PSOLA y Pitchcore sin vocoder:** editar con el motor clásico o Pitchcore ya
  no carga los pesos neuronales; el vocoder solo se usa cuando el plan tiene
  bloques de Vocoder.
- **Acerca de:** `TuneX v0.7.0` con el texto localizado; el diálogo de notas de
  terceros conserva el tema activo y el aviso completo de licencias.

## Novedades 0.6.12

- **Manual ilustrado:** guía inicial para REAPER, mapa del editor y ocho GIF de
  edición. La versión HTML funciona sin conexión y viene con los instaladores.
- **Capas reunidas:** Guías MIDI, Voces y Macros de armonía en un panel. La
  importación MIDI distingue pistas y canales; puedes fijar filas y ponerles
  alias.
- **Ajustes por pestañas:** temas Oscuro, Gris y Claro, ocho acentos, contraste,
  brillo, saturación y atajos editables. Textos revisados en seis idiomas.
- **Referencias de edición:** La4 en Hz, grilla con tresillos y mejor lectura de
  las curvas, guías y colores del motor. La versión se consulta en **Acerca de**.

## Novedades 0.6.3

- **Ediciones ARA compartidas entre items.** Cuando un item con TuneX se corta
  en dos o dos instancias comparten la misma modificacion ARA, la edicion
  confirmada en una ventana se adopta al abrir o activar la otra, tambien al
  cerrar y guardar. Una ventana con un estado anterior ya no puede pisar una
  edicion mas nueva ni publicar un render atrasado. La reapertura reutiliza el
  analisis de fuente ya hidratado, sin pedir un analisis nuevo.
- **Version visible:** Configuracion muestra `TuneX v0.6.3`.

## Novedades 0.6.2

- **Tiempo sin Rubber Band R3.** La herramienta Tiempo vuelve al camino de
  PSOLA en Clasico y Pitchcore y al retime de mel en Vocoder. Elimina el timbre
  metalico dentro de la nota estirada, los clicks de los bordes exteriores y
  la cancelacion en fronteras compartidas. Se corrige ademas el hueco de una
  nota que pisaba el cuerpo expandido de la vecina.
- **Version visible:** Configuracion muestra `TuneX v0.6.2`.

## Novedades 0.6.1

- **Arreglo visual de ediciones de tiempo.** Tras estirar o comprimir notas
  con Rubber Band R3 (0.6.0), el blob, la curva F0 y el rayado de sibilantes
  leen la onda y la energia en las coordenadas de destino del render, no en el
  tramo de fuente desplazado. Corrige la linea F0 cortada en notas expandidas
  y el blob deformado o cortado en la nueva frontera.
- **Version visible:** Configuracion muestra `TuneX v0.6.1`.

## Novedades 0.6.0

- **Tiempo con Rubber Band R3 (Finer).** Las ediciones de tiempo (mover y
  estirar fronteras, cuantizar) se resuelven en una etapa comun offline con
  Rubber Band R3. El ataque audible queda en la nueva posicion en Clasico,
  Pitchcore y Vocoder; las notas vecinas no se tocan. Si el pase solo cambia
  tiempo se entrega el audio de R3 directamente; si ademas hay afinacion o
  formante, el motor elegido recibe la fuente ya alineada y solo aplica su
  parte. Incluye cruce suave en fronteras compartidas (legato).
- **Version visible:** Configuracion muestra `TuneX v0.6.0`.
- **Licencia:** Rubber Band 4.0.0 se incluye en `third_party/rubberband`
  (GPLv2 o posterior; ver `THIRD_PARTY_NOTICES.txt`).
- **Incluye 0.5.21:** Pitch Offset global alinea blobs, curva F0 y edicion
  (la rama 0.6.0 esta rebasada sobre `fix/0.5.21-pitch-offset-ui`).

## Novedades 0.5.20

- **Transicion en multiseleccion.** Arrastrar el conector de una union o mover
  el control Transition del inspector aplica el mismo porcentaje a todas las
  uniones salientes validas de las notas seleccionadas, tambien con Ctrl/Cmd+A
  en vista pista. La derecha participa en el suavizado aunque no este
  seleccionada; huecos, cambios de region y notas sin union saliente se
  respetan. Un gesto = un Deshacer.
- **Macro Nivelar.** Nuevo menu con fuerza 10, 20, 30, 40 y 50 % en ambos
  sentidos y submenus para subir solo las notas suaves o bajar solo las
  fuertes. Trabaja sobre la seleccion (o el item/pista activa), mide el nivel
  en dB, respeta fades y limites de ganancia, publica tambien los items no
  activos y se deshace en un solo paso.
- **Cache de bloques del vocoder (0.5.17).** Repetir o deshacer una edicion
  reutiliza los bloques ya inferidos del vocoder (cache en memoria con tope
  de 256 MiB).
- **Desbloqueo al pausar (0.5.19).** El selector de motor se libera al pausar
  el transporte en REAPER gracias a un latido de 500 ms; con el transporte
  sonando se sigue bloqueando el cambio de motor.
- **Version visible:** Configuracion muestra `TuneX v0.5.20`.

## Qué incluye

- **Editor de piano roll** con notas, forma de onda, curva de tono original y
  curva editada; zoom, desplazamiento y cursor de reproducción.
- **Herramientas de edición:** seleccionar/mover, dibujar tono, borrar trazos,
  tiempo (mover y estirar), formante, amplitud, fades de ganancia, separar y
  unir notas, silenciar y eliminar.
- **Tres motores:** **Clásico (PSOLA)**, **Vocoder neuronal** y **Pitchcore**.
  Se eligen por proyecto y, si hace falta, por bloque de notas. El cambio de
  motor se bloquea mientras el transporte suena (0.5.8).
- **Armonía a un clic:** tercera, cuarta, quinta, sexta u octava, arriba o
  abajo, según la escala elegida.
- **Guías MIDI:** importar un archivo o recibir MIDI del proyecto mediante el
  [compañero o el ReaScript](MANUAL.md#importar-y-usar-una-guía).
- **ARA 2:** lectura directa del audio en hosts compatibles. Consulta la
  [limitación de captura sin ARA](MANUAL.md#trabajar-sin-ara).
- **Deshacer/rehacer, guardar y reabrir** con el estado del editor.
- **Seis idiomas:** español, inglés, japonés, coreano, chino simplificado y
  chino tradicional.

## Requisitos

- **Windows 10/11 x64** (build DirectML).
- **macOS 13 o superior en Apple silicon (arm64)**. La build publicada no corre
  en Macs Intel.
- Un **DAW con VST3**. Para ARA 2 hace falta un host compatible (por ejemplo
  REAPER 7.86 o Cubase). En macOS el ARA va por **VST3**; el Audio Unit se
  incluye para inserto normal (REAPER no soporta ARA en AU y Logic en Apple
  Silicon nativo tampoco).
- **Modelos de IA** incluidos en los instaladores. Si usas el ZIP manual,
  sigue las instrucciones de [MANUAL.md](MANUAL.md#instalación-manual).
- En Windows, el **Microsoft Visual C++ Redistributable x64** (el instalador lo
  incluye).

## Instalación rápida

### Windows

1. Descarga el ZIP de Windows x64 de la versión que quieras instalar,
   descomprímelo y ejecuta el `Setup.exe` incluido.
2. Si SmartScreen avisa, elige **Más información > Ejecutar de todas formas**
   (el instalador no está firmado).
3. Reinicia el DAW y vuelve a escanear plugins.

Desinstalar: **Configuración > Aplicaciones > TuneX**, o el
`UNINSTALL-Windows.cmd` que viene en el ZIP.

### macOS

1. Descarga el ZIP de macOS arm64 de la versión que quieras instalar,
   descomprímelo y abre el `.pkg` incluido.
2. Si Gatekeeper lo bloquea, ve a **Ajustes del Sistema > Privacidad y
   seguridad** y pulsa **Abrir igualmente** (el paquete no está notarizado).
3. Reinicia el DAW y vuelve a escanear plugins.

Desinstalar: ejecuta `UNINSTALL-macOS.command` del ZIP, o borra el VST3, el AU
y `~/Library/Application Support/GerX/TuneX` (ver el manual).

## Cosas a tener en cuenta

- **Es monofónico.** Una voz por instancia; para coros o instrumentos
  polifónicos no es la herramienta adecuada.
- **El análisis tarda.** En una toma larga (unos 4 minutos) la primera nota
  puede tardar 10–13 s; la UI sigue respondiendo.
- **Memoria.** Una instancia con una toma larga puede llegar a ~1,8 GB de pico.
  Cierra el editor cuando no lo uses.
- **El conteo y las fronteras de notas pueden variar** entre análisis por el
  modelo GAME (no determinista). El audio de una misma sesión no cambia por
  eso.
- **La edición de tiempo funciona con los tres motores** en 0.7.1; consulta
  [Tiempo y separación](MANUAL.md#tiempo-y-separación).
- **El vocoder usa pesos CC BY-NC-SA 4.0**: el proyecto se puede publicar
  gratis, pero no vender ni usar como parte de un producto o servicio de pago.
- **Los instaladores no están firmados ni notarizados.** Windows SmartScreen y
  macOS Gatekeeper avisarán.
- **Los pesos del vocoder van aparte en el código**, con su licencia y NOTICE.
  Los instaladores ya los incluyen.

## Origen, linaje y licencia

La cadena real del proyecto es:

1. **HachiTune** — proyecto original de KCKT0112 y colaboradores; es la fuente
   de la que parte todo.
2. **PitchNet 0.7.2** — Session Loops, commit `8787321`; derivado modificado de
   HachiTune.
3. **Kinu Tune** — fork de **Keinoaza**, **el derivado principal y la base
   directa de TuneX**. Se desarrolló del 2026-10-19 al 2026-10-22 (Kinu Tune
   0.1.0 a 0.1.3). Usaba el código de fabricante `Kein` y los códigos de plugin
   `Kntu` (release) / `Kntd` (desarrollo).
4. **TuneX (Germán Aguirre, alias GerX)** — desde 2026-11-22: identidad propia, compilación y
   validación en macOS por CI, empaquetado de modelos, migración de la carpeta
   de modelos y cambios de editor y motor. **D-272** renombró el producto de
   **Kinu Tune** a **TuneX**, **cambió el código de plugin a `TunX` / `TunD`**
   y conservó el fabricante `Kein`. Por eso el host ve un plugin distinto y los
   proyectos guardados como Kinu Tune no migran solos: hay que insertar TuneX.

TuneX **no es un fork directo de PitchNet**: es la continuación de **Kinu
Tune**, que a su vez es un fork de PitchNet 0.7.2, que usa la fuente de
HachiTune.

- Copyright (C) 2026 **Keinoaza** (Kinu Tune, 2026-10-19 a 2026-10-22)
- Copyright (C) 2026 **Germán Aguirre (GerX)** (TuneX desde 2026-11-22)
- Copyright (C) 2026 **Session Loops** y colaboradores (PitchNet)
- Copyright de los colaboradores de **HachiTune**

Software libre bajo **GNU Affero General Public License v3** (ver
[LICENSE](LICENSE)), **sin garantía**. Al distribuir copias o versiones
modificadas hay que conservar los avisos y ofrecer el código fuente, como exige
la AGPLv3. Los cambios están en [MODIFICATIONS.md](MODIFICATIONS.md) y las
licencias de terceros en [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

TuneX no está afiliado ni respaldado por Session Loops, los colaboradores de
HachiTune, OpenVPI, Steinberg, Celemony ni Apple. Cubase y VariAudio son marcas
de Steinberg Media Technologies GmbH. VST es una marca registrada de Steinberg.
Melodyne y ARA son marcas de Celemony Software GmbH. Logic Pro y Audio Units son
marcas de Apple Inc.
