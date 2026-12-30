# Manual de TuneX

**TuneX 0.7.1 · Guía de usuario en español**

Afina una toma, ajusta el ritmo de una frase o cambia su expresión nota a nota.
TuneX trabaja sobre grabaciones **monofónicas**: una voz o un instrumento que toca
una nota a la vez. En un DAW compatible con ARA 2, puedes editar desde el proyecto y
seguir trabajando con los archivos de audio originales.

![Una frase vocal analizada en el editor de TuneX, con las notas en violeta y la curva de afinación en blanco.](docs/manual/media/portada.png)

| Si quieres… | Empieza aquí |
| --- | --- |
| Abrir el plugin y probarlo con una voz | [Tu primera edición](#tu-primera-edición) |
| Entender lo que ves en pantalla | [Cómo leer el editor](#cómo-leer-el-editor) |
| Afinar una nota, conservar su vibrato o dibujar encima | [Afinación y curvas](#afinación-y-curvas) |
| Mover un ataque, alargar una vocal o cortar una sílaba | [Tiempo y separación](#tiempo-y-separación) |
| Cambiar timbre o volumen | [Formantes, amplitud y fades](#formantes-amplitud-y-fades) |
| Corregir, cuantizar o nivelar varias notas | [Macros](#macros) |
| Afinar con una referencia MIDI o preparar una segunda voz | [Capas, guías MIDI y armonía](#capas-guías-midi-y-armonía) |
| Elegir motor, guardar o resolver un problema | [Motores y ajustes](#motores-y-ajustes) · [Guardar y entregar](#guardar-y-entregar) · [Resolver problemas](#resolver-problemas) |

Las imágenes y los GIF muestran TuneX en REAPER 7.86 con un fragmento de
una toma vocal. Las animaciones son silenciosas e incluyen instrucciones en
texto. En Markdown, pulsa la miniatura de un gesto para abrir su GIF. En la
copia descargada, `docs/manual/index.html` abre la edición para navegador y
permite reproducir y detener los GIF.

## Instalación

Descarga el paquete correspondiente desde las
[publicaciones de TuneX](https://github.com/GerXMusic/tunex/releases). Este manual
describe la versión **0.7.1**; puedes comprobar la que cargó tu DAW en
**Ajustes → Acerca de**.

| Sistema | Formato y requisitos |
| --- | --- |
| Windows 10/11, x64 | VST3. Para la distribución de Windows se incluye DirectML; el instalador también incluye el redistribuible de Visual C++ x64. |
| macOS 13 o posterior, Apple silicon | VST3 y Audio Unit. La distribución `arm64` es para Apple silicon. Usa VST3 para el flujo ARA de este manual. |

El DAW debe admitir **ARA 2** para abrir el audio de la pista o el ítem
directamente. REAPER usa ARA con VST3. Si tu DAW admite el plugin como inserto
pero carece de ARA —por ejemplo, el AU en Logic Pro nativo en Apple silicon—,
consulta [la limitación de captura](#trabajar-sin-ara).

### Con el instalador

- **Windows:** extrae el ZIP y abre `TuneX-<versión>-Windows-x64-Setup.exe`.
  Instala el bundle en `C:\Program Files\Common Files\VST3\TuneX.vst3` y los
  modelos en `C:\ProgramData\GerX\TuneX\models`. SmartScreen puede mostrar un
  aviso porque el instalador no está firmado.
- **macOS:** extrae el ZIP y abre `TuneX-<versión>-macOS-arm64.pkg`. El paquete
  instala en tu carpeta de usuario. Si macOS bloquea el paquete oficial por
  falta de notarización, puedes autorizarlo desde **Ajustes del Sistema →
  Privacidad y seguridad → Abrir igualmente**.

Cierra y vuelve a abrir el DAW al actualizar. Si TuneX no está en la lista de
efectos, vuelve a escanear los plugins. Un proyecto abierto puede seguir usando
el módulo anterior hasta reiniciar el DAW.

Los instaladores incluyen la edición para navegador. También puedes abrirla
después de instalar:

- **Windows:** `C:\Program Files\GerX\TuneX\docs\manual\index.html`.
- **macOS:** `~/Library/Application Support/GerX/TuneX/docs/manual/index.html`.

### Instalación manual

Conserva `TuneX.vst3` como bundle completo, con su carpeta `Contents`.
Para una instalación sin instalador también necesitas el paquete de **modelos**;
en Windows, instala el redistribuible de Visual C++ x64 si no está presente.

| Componente | Windows | macOS |
| --- | --- | --- |
| VST3 | `C:\Program Files\Common Files\VST3\TuneX.vst3` | `~/Library/Audio/Plug-Ins/VST3/TuneX.vst3` |
| AU (opcional) | — | `~/Library/Audio/Plug-Ins/Components/TuneX.component` |
| Modelos | `%APPDATA%\GerX\TuneX\models` o `%PROGRAMDATA%\GerX\TuneX\models` | `~/Library/Application Support/GerX/TuneX/models` |

Evita una carpeta `models` dentro de otra `models`. Una instalación anterior
puede conservar modelos en `Keinoaza/TuneX`; si el análisis informa que falta
uno, comprueba qué copia de los modelos está usando el plugin.

## Tu primera edición

### Abrir una toma con ARA en REAPER

1. Coloca un clip de voz en una pista vacía. Una frase corta y seca facilita
   distinguir los ataques y el vibrato. Deja el transporte parado.
2. En **Options → Preferences → Plug-ins → ARA**, comprueba que esté marcada
   **Enable ARA for plug-ins that support it**. Si cambias esta preferencia,
   reinicia REAPER.
3. Abre **FX** en la pista y agrega **VST3: TuneX (GerX)**. Ese es el camino para
   editar los ítems de la pista desde la misma instancia. Si quieres trabajar
   con un solo ítem, abre su cadena **Take FX** y agrega TuneX ahí; elige uno
   de los dos flujos para esa toma.
4. Abre la interfaz del efecto. TuneX lee el audio mediante ARA y muestra
   **Analizando audio…** mientras detecta la afinación y los límites. Espera
   hasta ver los segmentos de voz. En otros DAW, abre TuneX mediante el flujo
   ARA que ofrece ese host.

![Recorte de las preferencias de REAPER: la categoría ARA está seleccionada y la casilla para habilitar ARA aparece marcada y resaltada.](docs/manual/media/reaper-ara.png)

*La casilla de habilitar ARA es independiente de la que agrupa las ediciones de las copias.*

![Cadena FX de la pista Voz principal en REAPER con VST3: TuneX (GerX) seleccionado y el piano roll abierto.](docs/manual/media/reaper.png)

*En la cadena FX de la pista, abre TuneX. Las notas de la voz aparecen al terminar el análisis.*

### Mover, comparar y deshacer

1. Elige la **herramienta principal** (la flecha, `F1`). Haz clic en el centro
   de un segmento y arrástralo un poco **hacia arriba**. Su fila cambia; la
   duración y el lugar que ocupa dentro de la frase se mantienen.
2. Suelta y espera a que termine la resíntesis. Si solo buscabas corregir una
   nota desafinada, puedes usar **doble clic en el cuerpo** o ajustar el
   deslizador **Afinación** del panel **Nota** para dosificar la corrección.
3. Pulsa **Bypass** —a la derecha de la rejilla— y escucha el mismo pasaje
   desde el DAW. En gris ves la nota, la onda y la curva de la fuente. Pulsa
   otra vez para volver a la edición.
4. Usa la flecha **Deshacer** de TuneX si prefieres el estado anterior.
   Guarda desde el DAW cuando estés conforme.

[![GIF: un arrastre vertical con la herramienta principal sube una nota manteniendo sus dos bordes en el tiempo.](docs/manual/media/afinar.png)](docs/manual/media/afinar.gif)

*El cuerpo de la nota sirve para cambiar su altura. Un borde lateral se usa para ajustar el tiempo.*

[![GIF: el botón Bypass alterna entre la fuente gris y la versión editada en violeta.](docs/manual/media/bypass.png)](docs/manual/media/bypass.gif)

*Bypass compara dos estados conservando las ediciones. Deshacer retira la última acción del historial.*

### Trabajar sin ARA

En un inserto normal, el DAW entrega a TuneX el audio a medida que lo reproduce.
Ese modo depende de **Capturar** para llevar una pasada de audio al editor.
En **0.7.1**, la barra del plugin no expone ese botón, así que un inserto
sin ARA no permite iniciar una captura nueva desde la interfaz. Para editar
una nueva toma con esta versión, abre el VST3 en un host compatible con ARA.

## Cómo leer el editor

![Mapa numerado del editor: modos, herramientas, escala y rejilla, paneles laterales, regla y teclado, nota seleccionada, zoom y minimapa.](docs/manual/media/editor.png)

| En la imagen | Para qué sirve |
| --- | --- |
| **1 · Básico / Avanzado** | Avanzado añade Formante, Amplitud y Fade, las macros Separar S y Nivelar y el selector de motor por bloque. |
| **2 · Herramientas** | Pulsa un icono para usarlo. Deja el puntero encima de un grupo para desplegar sus variantes. El clic derecho en el piano roll también abre una barra de herramientas. |
| **3 · Escala, tempo, rejilla y acciones** | Define la referencia musical y la división de tiempo. El número de tempo refleja el contexto del proyecto. Junto a la rejilla están Bypass, Deshacer y Rehacer. |
| **4 · Columna lateral** | Abre **Nota** para ver parámetros, **Motor** para el render o **Capas** para trabajar con otras voces y guías. El engranaje inferior abre **Ajustes**. |
| **5 · Regla y teclado** | La regla sitúa las notas en el tiempo: haz clic para mover el cursor. El teclado indica la altura y muestra la tónica cuando hay una referencia que dibujar. |
| **6 · Nota y curva** | El segmento muestra la posición y la duración; la silueta interior representa la forma de onda y la línea clara, la afinación instantánea. El borde blanco identifica la selección. |
| **7 · Vista** | Zoom, altura visual de la onda y minimapa. El zoom vertical cambia la distancia entre semitonos; **Altura de onda** solo cambia el dibujo dentro de las notas. |

El borde izquierdo de una nota representa su inicio; el derecho, su final. Cuando
dos segmentos forman parte de la misma frase, la curva puede pasar de uno a otro.
Una **franja rayada** señala un tramo sibilante detectado. Un salto en la curva
puede corresponder a una consonante sin tono definido o a silencio.

### Seleccionar y navegar

- **Una nota:** haz clic en el cuerpo con la herramienta principal. Para sumar
  o quitar notas de la selección, usa `Ctrl` en Windows o `⌘` en macOS al hacer
  clic. Arrastra desde un espacio vacío para encerrar varias en un recuadro.
- **Varias notas:** usa **Seleccionar todo** (`Ctrl/⌘ + A`) para editar en el
  ámbito actual. Revisa **Objetivo** en el inspector antes de tocar un
  deslizador o lanzar una macro: algunas acciones, sin selección, van a todas
  las notas de su ámbito.
- **Encuadrar la frase:** `Mayús + F` muestra la línea de tiempo completa.
  Rueda sobre la regla para acercarte o alejarte en tiempo; sobre el teclado
  para cambiar el zoom vertical. Arrastra el minimapa o usa **Mano** para
  moverte sin editar.
- **Escuchar:** en **Ajustes → General**, activa **Escuchar notas del piano**
  para usar el teclado como referencia y **Audición vocal al seleccionar**
  para oír una muestra breve al elegir una sola nota. Para juzgar el enlace
  entre sílabas, reproduce la frase completa desde el DAW.

## Afinación y curvas

### Corregir el centro o cambiar la nota

| Si oyes… | Haz esto |
| --- | --- |
| La nota que querías, pero un poco alta o baja | Selecciónala y mueve **Afinación** en **Nota**. Un valor intermedio conserva parte de la desviación; doble clic en el cuerpo la corrige al 100 %. |
| Una altura musical equivocada | Arrastra el cuerpo arriba o abajo hasta la fila de destino. Usa la cuadrícula como referencia y comprueba la nota con el teclado. |
| Un movimiento demasiado rígido al arrastrar | Mantén `Alt/⌥` **mientras arrastras** el cuerpo para evitar temporalmente el imán. `Mayús + ↑/↓` también permite ajustes en cents. |

El control **Escala** de arriba reúne **Tónica**, **Modo** y **Ajustar a escala**.
Puedes decidir la tonalidad tú mismo y activar el ajuste si quieres que el
arrastre siga sus grados. La **tónica estimada** es una pista que sale del
análisis; por sí sola no corrige ninguna nota. Comprueba las notas de paso,
alteraciones y adornos que quieras conservar.

### Vibrato, deriva, inclinación y transición

**Modulación de afinación** cambia el tamaño de la ondulación alrededor del
centro. A **100 %** mantiene la modulación, cerca de **0 %** la aplana. Baja el
valor si la nota está en la fila correcta pero su vibrato se abre demasiado.
**Deriva de afinación** controla la tendencia lenta de la curva, por ejemplo
si la nota cae gradualmente al sostenerla. Puedes corregir esa deriva y
conservar la vibración más rápida.

[![GIF: se reduce Modulación de afinación del 100 al 37 por ciento y la curva se estrecha sin mover el cuerpo.](docs/manual/media/modulacion.png)](docs/manual/media/modulacion.gif)

*El 37 % permite ver el efecto en el GIF. Ajusta el valor según la frase.*

- **Inclinación** rota la curva alrededor del centro sin desplazar el cuerpo.
  Usa **Inclinar izquierda** o **Inclinar derecha** para intervenir solo en
  el ataque o el final. En el grupo **Tono** también están los gestos de
  Modulación e Inclinación.
- **Transición** suaviza el paso de la nota seleccionada a la siguiente.
  Selecciona la nota de la izquierda y cambia **Transición** en **Nota**, o
  arrastra verticalmente el conector de una unión editable. **Off** deja la
  unión sin ese ajuste. Un hueco o el borde de una región puede dejar el control
  desactivado. Con varias notas seleccionadas se ajustan sus uniones salientes
  válidas.

### Lápiz y curva de nodos

**Lápiz** sirve para dibujar un final, rescatar un ataque o rediseñar una
inflexión solo en el tramo que te interesa.

1. Acerca el zoom al pasaje. Pasa el puntero sobre **Curva de nodos** (el
   icono de línea quebrada) y elige **Lápiz**.
2. Arrastra con el **botón izquierdo** de izquierda a derecha siguiendo la
   altura deseada. TuneX aplica el trazo donde detecta voz; las consonantes sin
   tono y el silencio quedan fuera. El gesto no añade notas al proyecto.
3. Para recuperar un tramo de la curva previa, arrastra con el **botón derecho**
   **sobre la línea dibujada**. Si el puntero queda lejos del trazo, no lo
   alcanza la goma.

[![GIF: el lápiz redibuja la curva en un tramo vocal y el botón derecho devuelve un tramo a su curva anterior.](docs/manual/media/lapiz.png)](docs/manual/media/lapiz.gif)

Para controlar una inflexión con pocos puntos, elige **Curva de nodos**. Pon
un nodo en un tramo de nota con un clic, arrástralo y añade otro para definir
la forma. Usa el botón derecho sobre un nodo para quitarlo. Confirma o cancela
la previsualización con los botones que aparecen en el editor.

## Tiempo y separación

### Desplazar o estirar sin cambiar la altura

Activa **Tiempo** (`F5`), en el último grupo de la barra. Si te interesa
solo el ataque o el final, arrastra el borde correspondiente. El interior
de la nota también toma su borde más cercano. En una **frontera compartida**,
la barra ajusta ambas notas: al alargar una, acortas la otra.

[![GIF: la barra de Tiempo se desplaza hacia la derecha y ajusta ambas notas contiguas.](docs/manual/media/frontera.png)](docs/manual/media/frontera.gif)

*Este gesto conserva los bordes exteriores del par.*

Para desplazar un tramo entero, arrastra desde una zona vacía para seleccionar
las barras que lo delimitan. Luego arrastra una de las barras seleccionadas
desde fuera del cuerpo de las notas para mover el grupo de límites. Si alguna
barra es compartida, su movimiento también afecta a la nota vecina.

Usa **Cuantizar tiempo** si quieres acercar varios límites a una misma división
rítmica; usa **Tiempo** si necesitas resolver a mano una sílaba específica.
La edición de tiempo está disponible con Clásico, Pitchcore y Vocoder en
esta versión.

### Separar, unir o abrir un hueco

| Acción | Gesto |
| --- | --- |
| **Separar** | Elige **Separación** (`F6`) y haz clic dentro de la nota donde deba quedar el corte. Con la herramienta principal, un doble clic en la franja superior también corta. |
| **Unir** | En **Separación**, vuelve sobre un corte y haz clic cuando aparezca el cursor de unión. También puedes elegir **Unir anterior** o **Unir siguiente** en **Nota** cuando el vecino sea compatible. |
| **Separación con espacio** | Despliega el grupo **Tiempo**, elige la variante con espacio y arrastra dentro de una nota para abrir el tramo que quieres silenciar. |

[![GIF: un clic divide una vocal en dos segmentos y otro, en el mismo corte con el cursor de unión, vuelve a unirlos.](docs/manual/media/separar.png)](docs/manual/media/separar.gif)

Trata por separado los tramos que cumplen funciones distintas: el ataque,
una vocal sostenida o la salida. Las mitades del corte pueden adoptar centros
visuales distintos aunque todavía no las hayas afinado. La unión requiere
segmentos contiguos compatibles; un hueco real o una frontera de región puede
impedirla.

## Formantes, amplitud y fades

Pasa a **Avanzado**. Si la nota ya está bien afinada pero suena con un peso
distinto del resto de la frase, prueba **Formantes** antes de moverla otra vez.
Los formantes describen el timbre de la vocal; modificar el control desplaza
esas resonancias manteniendo el objetivo de afinación.

- **Formante (`F3`):** arrastra verticalmente la franja de formante que aparece
  sobre la nota. La franja empieza centrada y sigue el desplazamiento, así que
  puede quedar por encima o por debajo del cuerpo. También puedes ajustar
  **Formantes** en **Nota**. Empieza con cambios pequeños y compara la
  consonante y la vocal juntas.
- **Amplitud (`F4`):** arrastra verticalmente sobre la nota, o ajusta
  **Amplitud** en **Nota**. El control está en dB. Si el problema solo está en
  un extremo, usa un fade.
- **Fade:** pasa el cursor sobre el grupo **Amplitud** y elige **Fade**.
  Desde el borde izquierdo arrastra hacia dentro para una entrada gradual;
  desde el derecho, para una salida. Arrastra el nodo de una rampa existente
  en vertical para curvarla y en horizontal para variar su duración.

[![GIF: el gesto desde el borde izquierdo crea una rampa de ganancia en la entrada del segmento.](docs/manual/media/fade.png)](docs/manual/media/fade.gif)

**Silenciar** conserva el segmento para **Reactivar** más tarde.
**Eliminar** retira el segmento editable y deja su tramo en silencio.
Ambas acciones se deshacen en TuneX. Para recortar solo una consonante,
prueba con [Separar S](#macros) o divídela a mano y ajusta su ganancia antes de
eliminarla.

## Macros

Las macros del panel **Nota** aceleran ajustes de varias notas. Selecciona
primero el pasaje que quieras cambiar y revisa el contador **Objetivo**.
Si lo dejas sin selección, el ámbito que indica la interfaz puede abarcar
todo el ítem o la pista activa. Empieza con una frase y escucha el resultado
en contexto antes de repetir en otras regiones.

| Macro | Dónde y qué hace |
| --- | --- |
| **Corregir afinación** | En Básico y Avanzado. Lleva las notas objetivo al semitono o grado de la escala más cercano según el ajuste de escala, con fuerza del 100 %. Usa **Afinación** para conservar parte de la desviación original. |
| **Cuantizar tiempo** | En Básico y Avanzado. Acerca los límites de las notas a la **rejilla** del editor, con el tempo del proyecto. Ofrece **25, 50, 75 o 100 %**. Elige antes la división arriba (`1/4`, `1/8`, tresillos, etc.). |
| **Separar S** | En Avanzado. Separa un tramo sibilante detectado de la parte vocal. Revisa el rayado y ajusta la ganancia del nuevo segmento si hace falta. Si no detecta un tramo apto, no hay corte. |
| **Nivelar** | En Avanzado. Acerca los niveles hacia su media en pasos de **10 a 50 %**. Puedes hacerlo en ambos sentidos, **Solo subir notas suaves** o **Solo bajar notas fuertes**. |

![Menú Cuantizar tiempo en Nota, con las cuatro fuerzas de 25 a 100 por ciento.](docs/manual/media/cuantizar.png)

*Una fuerza baja acerca el ritmo a la rejilla y deja parte del fraseo original.*

## Capas, guías MIDI y armonía

**Capas** reúne **Guías MIDI**, **Voces** y **Macros de armonía**. Una guía
dibujada con contorno punteado es una referencia de altura y posición; los
segmentos de la grabación siguen siendo las notas editables.

### Importar y usar una guía

1. En **Capas → Guías MIDI**, pulsa **Importar MIDI** y elige un `.mid` o
   `.midi` de referencia. Si el archivo contiene varias pistas o canales con
   notas, puedes elegir la guía correspondiente en la lista.
2. Selecciona su fila y comprueba que el contorno punteado coincide **en el
   tiempo** con la toma. El ojo controla la visibilidad de esa capa.
   **Ver guía / Ocultar guía** controla la visualización de guías en el roll.
3. Si quieres llevar la voz a la referencia, pulsa **Aplicar a guía**. TuneX
   busca correspondencias temporales y cambia la **altura** de las notas
   emparejadas, manteniendo su modulación y su posición en el tiempo. Revisa
   el número de notas aplicadas y saltadas: puede actuar sobre varios ítems
   del destino, no solo sobre la nota que tengas seleccionada.
4. Compara o usa **Deshacer**. Para retirar solo la referencia, selecciona
   su fila y pulsa **Quitar MIDI**. Si ya aplicaste la guía, quitarla no
   deshace el cambio de afinación.

[![GIF: una nota se aparta de su rectángulo punteado y Aplicar a guía vuelve a alinear sus alturas.](docs/manual/media/guia.png)](docs/manual/media/guia.gif)

*En el ejemplo, el MIDI se obtuvo de la misma toma para mostrar la coincidencia antes y después.*

En REAPER también puedes enviar el MIDI del proyecto con el VST3 compañero
**TuneX MIDI Guide** (Windows x64) o el
[ReaScript de envío](https://github.com/GerXMusic/tunex/blob/main/tools/reaper/tunex_send_midi_guide.lua).
Con el compañero, insértalo en la pista que contiene los ítems MIDI y usa
**Capturar** con una pasada de reproducción continua desde antes del primer
ítem hasta después del último. Después abre **Capas** en TuneX. ARA aporta el
contexto de audio; el archivo, el compañero y el ReaScript son las vías para
traer MIDI.

### Organizar voces y guías

- El **ojo** muestra u oculta una capa; la **chincheta** fija su fila arriba.
  Puedes fijar más de una. Haz doble clic en un nombre para asignar un alias.
  Renombrar una voz aquí no cambia el nombre de su pista en el DAW.
- Una guía recibida para otra pista puede quedar como **solo lectura**. Si
  su nombre efectivo coincide con el de **una sola** voz, TuneX puede ofrecer
  **Aplicar → Nombre** para aplicar a esa voz. Si hay dos coincidencias,
  asigna nombres distintos antes de intentarlo.
- Si ves la guía pero no empareja notas, compara el tiempo donde empieza el
  MIDI con el del ítem de audio. Confirma el tempo, la pista de destino y que
  el pasaje ya se analizó. Un MIDI fuera del ítem se puede visualizar sin
  tener notas donde aplicarlo.

### Preparar una armonía

1. Si quieres conservar la voz principal, crea otra pista con una copia de la
   toma y su propia edición de TuneX. Comprueba que puedes editar la copia
   de forma independiente antes de aplicar el intervalo.
2. Configura la **Tónica** y el **Modo** en la barra. Para intervalos
   diatónicos, elige una escala de siete notas, por ejemplo Mayor o Menor.
3. En **Capas → Macros de armonía**, pulsa **Subir** o **Bajar** junto a
   **3.ª, 4.ª, 5.ª, 6.ª u 8.ª**. Si no seleccionaste notas, el intervalo
   afecta a todas las notas aptas del ítem activo.
4. Escucha la línea en relación con la principal. La macro transpone la
   voz que estás editando; ambas voces sonarán juntas si conservas las dos
   pistas y las reproduces en el DAW.

![Panel Macros de armonía con los cinco intervalos y un botón Subir y Bajar para cada uno.](docs/manual/media/armonia.png)

## Motores y ajustes

### Elegir el sonido del render

El panel lateral **Motor** decide cómo TuneX convierte las notas editadas en
audio. El **Motor del proyecto** es el predeterminado. En **Avanzado**,
selecciona una nota de la frase para ver el **Motor del bloque**. **Seguir
global** hace que el bloque vuelva a usar el motor del proyecto. El contorno
coloreado de las notas en el panel Motor ayuda a reconocer el motor efectivo.

| Motor | Cuándo probarlo |
| --- | --- |
| **Clásico (PSOLA)** | Para retoques de tono, tiempo o una primera pasada ligera. Trabaja sobre la grabación y suele terminar antes. |
| **Pitchcore** | Para comparar el carácter del motor propio en un pasaje. También admite ajustes de tiempo en 0.7.1. |
| **Vocoder** | Para cambios de altura o timbre donde quieras comparar con resíntesis neuronal. Necesita los pesos del modelo y puede tardar más. Consulta su [licencia](#créditos-y-licencias). |

Detén o pausa el transporte antes de cambiar de motor, y deja que el nuevo
render termine. Un bloque agrupa notas de una frase. Si no hay una separación
suficiente donde pueda cambiar el motor, prueba con el bloque completo o con
el motor del proyecto.

![Panel Motor con Clásico seleccionado como motor del proyecto y Seguir global para el bloque de la nota.](docs/manual/media/motor.png)

### Configurar análisis, interfaz y audición

El engranaje abre **Ajustes**. La pestaña **Motor** de Ajustes configura el
**análisis e inferencia**; el panel lateral **Motor** elige el algoritmo de
resíntesis de la edición.

| Pestaña | Qué puedes cambiar |
| --- | --- |
| **General** | Idioma, cifrado americano (`C–D–E`) o latino (`Do–Re–Mi`), audición del teclado y de la voz al seleccionar. |
| **Motor** | Dispositivo de inferencia (CPU o la aceleración disponible en tu build), GPU si corresponde, detector de tono, referencia La4 y grilla por defecto. |
| **Temas** | Oscuro, Gris o Claro, color de acento y ajustes de Saturación, Contraste y Brillo. Los faders tienen su punto neutro en 0 %. |
| **Atajos** | Selecciona un comando para **Asignar…**, **Quitar** o **Restablecer** su combinación. |
| **Depuración** | Capas de inspección del análisis. Déjalas ocultas durante la edición normal. |
| **Acerca de** | Versión cargada, descripción, créditos y licencias. |

![Ajustes de Motor: dispositivo de inferencia, GPU, detector, afinación de referencia y grilla.](docs/manual/media/ajustes-motor.png)

*La referencia La4 es 440 Hz de fábrica. Cámbiala si el resto del proyecto usa otra afinación, por ejemplo 442 Hz. Cambiar la referencia redefine los objetivos de afinación; el detector sigue midiendo la voz grabada.*

![Pestaña Temas con las muestras Oscuro, Gris y Claro y los controles de Saturación, Contraste y Brillo.](docs/manual/media/ajustes-temas.png)

## Guardar y entregar

- **Guardar en el DAW** conserva las ediciones y las guías con el proyecto.
  Conserva también sus archivos de audio. Para verificar el guardado, reabre
  el proyecto y comprueba la misma nota y la guía.
- **Renderizar para entregar:** desactiva Bypass, comprueba que terminó el
  render de TuneX y usa el render o bounce de tu DAW sobre la pista, el ítem
  o la mezcla que necesitas. Si debes enviar un archivo que suene igual sin
  el plugin, entrega ese render junto a tu sesión editable.
- **Sin subgraves añadidos al publicar:** el audio editado que TuneX entrega
  al DAW o exporta no suma energía por debajo de 35 Hz en los tramos donde la
  edición cambia la señal; el grave original se conserva y el resto de la toma
  queda intacto. Al abrir un proyecto guardado con una versión anterior, esa
  limpieza se aplica una sola vez al audio procesado archivado.
- **Exportar notas:** en una pista MIDI necesitas datos de nota. En la app
  independiente, **Archivo → Exportar MIDI…**; en el plugin puedes asignar
  **Exportar MIDI…** en **Ajustes → Atajos** si el DAW no expone un menú.
  El MIDI conserva alturas de nota discretas y duraciones; la curva expresiva,
  los formantes y el timbre pertenecen al WAV renderizado.
- **Revertir con precisión:** el clic derecho ofrece **Restablecer → Tono,
  Formante, Amplitud, Tiempo** o **Todas las ediciones**. Para recuperar la
  última acción usa **Deshacer** dentro de TuneX. El historial de TuneX y el
  del DAW son controles distintos.

Si cortas un ítem de REAPER que ya tiene TuneX, algunas ventanas pueden
compartir la misma modificación ARA. En ese caso, una edición reaparece al
abrir cualquiera de los ítems que la comparten. Si necesitas dos versiones
independientes de la misma toma, crea una copia de audio independiente antes
de editarlas.

## Atajos y gestos

`Ctrl/⌘` significa **Ctrl en Windows** y **Comando en macOS**. Estos son los
atajos de fábrica. Da foco a TuneX al usarlos; si el DAW captura una tecla,
usa la barra de TuneX o prueba otra combinación en **Ajustes → Atajos**.

| Tecla o gesto | Resultado |
| --- | --- |
| `F1` / `F2` | Herramienta principal / Tono. |
| `F3` / `F4` | Formante / Amplitud (en Avanzado). |
| `F5` / `F6` | Tiempo / Separación. |
| `Ctrl/⌘ + A` | Seleccionar todo en el ámbito del editor. |
| `Ctrl/⌘ + Z` | Deshacer en TuneX. |
| `Ctrl/⌘ + Mayús + Z` | Rehacer; en Windows también tienes `Ctrl + Y`. |
| `Ctrl/⌘ + Mayús + P` / `Ctrl/⌘ + Mayús + T` | Corregir afinación / abrir la fuerza de Cuantizar tiempo. |
| `↑/↓` / `Mayús + ↑/↓` | Mover la selección por pasos de afinación / por cents. |
| `←/→` | Ir a la nota anterior o siguiente. |
| `Mayús + F` | Encuadrar la línea de tiempo. |
| Rueda sobre regla / teclado | Zoom horizontal / vertical. |
| `Ctrl/⌘` + rueda sobre el roll | Zoom en ambos ejes alrededor del cursor. Añade `Mayús` para limitarlo al eje vertical. |
| Arrastrar con el botón central | Desplazar la vista cuando el cursor está sobre la cuadrícula. |
| Doble clic con la herramienta principal | En el cuerpo, corrige el centro. En la franja superior, corta. Sobre un corte compatible, une. |

## Resolver problemas

| Qué ves u oyes | Qué comprobar |
| --- | --- |
| **TuneX no aparece en la lista de efectos** | Comprueba la arquitectura del paquete y la carpeta VST3. Reinicia y reescanea el DAW. En Windows, revisa el redistribuible de Visual C++; en macOS, revisa la autorización del paquete oficial. |
| **El roll está vacío y el DAW no abrió TuneX en modo ARA** | Comprueba el formato VST3, la preferencia ARA y el modo en que insertaste el efecto. Reinicia el DAW tras activar ARA y vuelve a cargar el efecto. |
| **El roll está vacío después de cargar la toma** | Espera la detección, encuadra con `Mayús + F` y busca un tramo de voz sostenida en el ítem. Si aparece un aviso de modelos, verifica la ruta de instalación y prueba **CPU** en Ajustes → Motor si el error es de inferencia. |
| **No puedo cambiar de motor** | Para o pausa el transporte. Para motor por bloque, entra en **Avanzado**, selecciona una nota y comprueba que el bloque admita el cambio. |
| **El editor muestra el cambio pero al reproducir oigo el original** | Comprueba el Bypass de TuneX y el bypass del DAW. Confirma que estás en el ítem correcto y deja terminar la resíntesis antes de volver a reproducir. |
| **Al dibujar, la línea se interrumpe** | Acerca el zoom. El lápiz sigue el tramo con voz; en huecos y consonantes sin tono no hay una curva que pintar. |
| **El MIDI está visible, pero no cambia notas** | Activa la voz de destino y verifica el solape en tiempo. Revisa el texto de notas saltadas o el estado de solo lectura de la guía. |
| **Las teclas hacen que cambie algo en el DAW** | Haz clic en el editor para darle foco. Prueba el botón equivalente. Si hay un conflicto, reasigna el atajo en TuneX. |
| **Un nuevo análisis divide algunas sílabas de otra forma** | Volver a detectar las notas puede cambiar ligeramente el número o sus fronteras. Guarda el proyecto para conservar el análisis editado. |

Si necesitas
[reportar un problema](https://github.com/GerXMusic/tunex/issues), indica la
versión de **Acerca de**, sistema, DAW, formato, modo ARA o captura, motor y
pasos para repetirlo. Una captura del estado del editor ayuda a identificar
qué operación quedó pendiente.

### Desinstalar

- **Windows:** cierra el DAW y usa **Configuración → Aplicaciones → TuneX**
  si se instaló por esa vía. También puedes usar `UNINSTALL-Windows.cmd`
  incluido en el ZIP. El desinstalador distingue plugin y modelos.
- **macOS:** cierra el DAW y abre `UNINSTALL-macOS.command` incluido en el ZIP,
  o retira los bundles de la [tabla de instalación](#instalación-manual) y la
  carpeta de modelos si ya no la necesitas.

## Créditos y licencias

TuneX es gratuito y de código abierto bajo **AGPL-3.0**. Germán Aguirre
(GerX) continúa el trabajo iniciado con **HachiTune** (KCKT0112 y
colaboradores), desarrollado después en **PitchNet 0.7.2** (Session Loops) y
**Kinu Tune** (Keinoaza). Los proyectos guardados con el identificador de Kinu
Tune no cargan automáticamente el nuevo plugin como reemplazo.

El detector FCPE se distribuye bajo MIT; el código de ARA 2, bajo Apache-2.0;
JUCE, bajo AGPL. Los pesos de **PC-NSF-HiFiGAN** y los modelos **GAME** tienen
condiciones **CC BY-NC-SA 4.0**. Consulta los
[avisos y licencias de terceros](https://github.com/GerXMusic/tunex/blob/main/THIRD_PARTY_NOTICES.txt)
y la [licencia del código](https://github.com/GerXMusic/tunex/blob/main/LICENSE).
TuneX se distribuye sin garantía. No está afiliado a Celemony, Steinberg,
Apple ni a los proyectos y autores de los que deriva.
