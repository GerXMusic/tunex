# Verificación macOS de TuneX MIDI Guide (C1–C5)

Este documento fija los criterios que acredita el Mac con REAPER nativo. El
runner solo acredita compilación y `pluginval` de su arquitectura. Los
fixtures son los de D-413..D-417, portados a macOS (TMPDIR, `/` y
`TUNEX_CONFIG_DIR`).

## Artefactos de una sola tanda (V3)

Un solo SHA produce, en `macos-plugin.yml`:

- `TuneX-macOS-universal2.zip` (`TuneX.vst3`, Universal 2).
- `TuneXMidiGuide-macOS-universal2.zip` (`TuneX MIDI Guide.vst3`, Universal 2).
- `macos-build-info-universal2` con commit, arquitecturas, versión, firma ad
  hoc y SHA-256 de cada ejecutable.

El control Windows x64 sale de `windows-vst3.yml` con `midi_guide=true`, sobre
el mismo SHA.

Descomprimir ambos zips en una carpeta, p. ej.
`$TMPDIR/opencode/tunex-macos/`, de modo que la carpeta contenga
`TuneX.vst3` y `TuneX MIDI Guide.vst3`.

## Arnés

```bash
tools/reaper/start-reaper-test-macos.sh \
  --bundle-dir "$TMPDIR/opencode/tunex-macos" \
  --expect-sha  <SHA de TuneX-macOS-universal2/BUILD-INFO> \
  --expect-guide-sha <SHA de TuneXMidiGuide-macOS-universal2/BUILD-INFO> \
  --require TuneX,TuneXMidiGuide --keep-open
```

El arnés siembra el perfil desde `~/Library/Application Support/REAPER`,
valida que todo `FILE` del `.rpp` existe, arranca con audio dummy, comprueba
los DOS módulos por `vmmap`/`lsof` y SHA, y espera el PING del puente en el
perfil. Escribe `launch.json` con PID, rutas, SHA e `InstanceId`. Con
`--keep-open` deja la instancia para la pasada manual; sin él la cierra.

`TUNEX_CONFIG_DIR` apunta a `<root>/config`, así que las guías live, los
sidecars y los ajustes de TuneX no tocan los del usuario.

## C1 — Identidad

1. Dos pestañas (proyectos) y, en cada una, dos pistas homónimas `Coros`.
2. Insertar el compañero en una pista de cada pestaña y abrir TuneX (ARA) en
   la pista correcta con el editor cerrado.
3. PASS: cada compañero publica solo en su pista y proyecto; ninguna entrega
   cruza de pestaña ni de pista homónima; al reabrir se abre una sesión nueva
   (no se reutiliza la ruta de la sesión anterior).

## C2 — Presencia

1. Con el editor de TuneX cerrado, el compañero debe seguir enlazado y
   publicar su etiqueta (`Coros N` si no se le puso nombre).
2. PASS: la fila de la guía aparece en TuneX para esa pista; el latido no
   caduca entre consultas; dos instancias del compañero en la misma pista no
   mezclan etiquetas (la última presencia válida manda).

## C3 — Captura

1. Transporte parado; cursor antes del primer ítem MIDI; **Capturar**.
2. Reproducir una pasada completa y parar. Repetir cerrando con **Pausa**.
3. PASS: una entrega por pasada válida; misma cantidad y alturas que el
   ReaScript de referencia (`tools/reaper/tunex_send_midi_guide.lua`), con
   inicios y fines a ≤ 1e-8 cuartos. Una pasada incompleta (stop antes del
   último ítem, salto o cambio de rango) conserva la guía anterior y no
   entrega nada.

## C4 — Documento

1. Precedencia: con compañero, ReaScript y MIDI asociado en la misma pista,
   gana el compañero.
2. **Aplicar** exige que la guía y la pista ARA activa tengan el mismo GUID;
   una guía de otra pista solo sirve de referencia.
3. El audio de control es idéntico hasta pulsar **Aplicar**.
4. Guardar, quitar el compañero y reabrir: la guía sigue; borrarla no
   reaparece al reabrir.
5. PASS: los cinco puntos anteriores. En Windows x64 se repite el flujo
   principal como control de regresión.

## C5 — Importación

1. Transporte parado; **Importar del proyecto**.
2. Cubrir mapa de tempo, offset/playrate de ítem, ítems y tomas mudas, notas
   mudas, duplicados y ítems recortados/en bucle.
3. PASS: paridad con el ReaScript (mismo recuento y alturas, ≤ 1e-8 cuartos en
   cada inicio y fin); dos proyectos conservan su propio commit; la
   importación no altera el audio de control.

## Evidencia

Guardar en `$TMPDIR/opencode/midi-guide-macos/<fecha>/`:

- `launch.json` del arnés (PID, SHA, módulos, instancia).
- `BUILD-INFO.txt` de la tanda.
- `result.txt` / `*.txt` de cada fixture.
- Salida de `pluginval` de la arquitectura nativa.
- `uname -m`, versión de REAPER y de macOS.

## Límites

- Un Universal 2 solo se considera acreditado cuando pasa en Apple Silicon
  **y** en Intel; el runner no ejecuta la mitad que no es su arquitectura.
- La aprobación de que «suena bien» es del usuario (D-126).
- Publicar, instalar en el entorno de trabajo o hacer merge requiere
  autorización explícita.
