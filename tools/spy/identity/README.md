# Sonda de identidad de C1 (REAPER VST3/ARA)

Componentes desechables «TuneX Identity Probe» (receptor ARA) y «TuneX
Identity Emitter» (emisor VST3 sin ARA), con IDs distintos. Registran los
padres VST3 que devuelve `IReaperHostApplication`, el controlador ARA
enlazado y las secuencias asignadas al renderer. La pista de un renderer
puede venir de la toma que declaró el host. Intercambia solo un testigo de
prueba por el estado volátil de REAPER; no captura MIDI ni intercambia guías.
La muestra y el intercambio ocurren en el temporizador de JUCE, fuera del
callback de audio. El registro necesita `TUNEX_C1_PROBE_LOG`.

## Repetir en Windows

1. Usar los artefactos del receptor y el emisor o reproducirlos con
   `windows-vst3.yml`, `--ref <rama-de-trabajo>` e `identity_probe=true`.
   `identity_source=true` selecciona el emisor. Extraer los dos artefactos
   `TuneX-C1-identity-probe` en una carpeta temporal. Usar el directorio
   que contiene ambos bundles como `vstpath64` en el `reaper.ini` de un
   perfil temporal. No copiar los bundles a la instalación del usuario.
2. Definir `TUNEX_C1_FIXTURE_DIR` como una carpeta vacía donde escribir
   los fixtures, y `TUNEX_C1_PROBE_LOG` como una ruta de log en esa carpeta.
   Arrancar el REAPER existente con
   `-newinst -cfgfile <perfil>/reaper.ini -new <ruta>/IdentityFixture.lua`.
   El script crea A y B con el mismo ID persistido y cuatro pistas `Coros`.
   Registra las referencias por pestaña, cambia la activa, cierra B y lo reabre.
3. Abrir `B.rpp` de la prueba en otro proceso con `TUNEX_C1_FIXTURE_COPY=1`,
   otro perfil y otro log, pasando el `.rpp` y luego el `.lua` al comando.
   El script comprueba que el estado volátil del primer proceso no es visible;
   se deshabilita el emisor en la copia, para exigir `received=none` en ARA.
4. Comprobar las trazas con `python check_identity.py <fixtures> <log-copia>`.
   Los dos directorios deben contener su propio `probe.txt`; `fixture.txt` y
   `copy.txt` están juntos en el primero.

Control de identidad: los padres deben coincidir **con el proyecto y la pista
de su inserción**, aunque cambie la pestaña activa. Se cotejan los punteros y
GUID del log VST3 con `EnumProjects`/`GetTrackGUID` del `.lua`; el controlador
ARA se compara entre A y B a la vez, y cada `received` debe corresponder al
GUID de pista del emisor de su propio proyecto. Reabrir B debe emitir una sesión
nueva; el testigo anterior no se puede entregar usando la nueva clave, aunque
la dirección del proyecto se haya reciclado. Las pistas homónimas y los IDs
archivados duplicados se mantienen como controles.
