# TuneX MIDI Guide (C2)

VST3 independiente para Windows x64. La prueba de identidad de C1 cubre
REAPER 7.86/x64 con carga nativa. El botón **Capturar** arma la instancia
en C2; la recolección de eventos y el reemplazo de la guía son C3.

Para construir los dos bundles desde la rama de trabajo:
`gh workflow run windows-vst3.yml --ref feat/midi-guide-c1-c4 -f midi_guide=true`.
Descargar los artefactos en una carpeta temporal y configurar su ruta VST3
en un perfil desechable de REAPER. `TuneX.vst3` de trabajo permanece instalado.

Para comprobar el host, definir `TUNEX_C2_FIXTURE_DIR` en una carpeta nueva
bajo `%TEMP%\opencode\c2-midi-guide`, copiar allí `reaper.ini` temporal con
los artefactos **al final** de `vstpath64` (después de las rutas VST3
predeterminadas) y ejecutar el REAPER existente. Usar esa misma carpeta como
`TEMP` y `TMP` para aislar el MCP del editor de trabajo. Comprobar las rutas y
SHA de ambos módulos del proceso: REAPER puede encontrar también el TuneX
instalado por coincidencia de ID.

```text
reaper.exe -newinst -nosplash -cfgfile <perfil>\reaper.ini -new <repo>\midi-guide\check-presence-reaper.lua
```

El ReaScript usa dos pestañas desechables, dos pistas `Coros` por pestaña,
una fuente vacía en A y otra en B. Comprueba si el anfitrión permite dos
instancias del compañero en una pista y comprueba por el MCP local el texto
real del panel de TuneX y el contador de guías persistibles en cada pestaña.
La evidencia queda en `result.txt`.
