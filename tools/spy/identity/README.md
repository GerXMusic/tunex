# Sonda de identidad de C1 (REAPER VST3/ARA)

Componente desechable «TuneX Identity Probe», con IDs propios. Registra los
padres VST3 que devuelve `IReaperHostApplication`, el controlador ARA
enlazado y las secuencias asignadas al renderer. La pista de un renderer
puede venir de la toma que declaró el host. Intercambia solo un testigo de
prueba por el estado volátil de REAPER; no captura MIDI ni intercambia guías.
La muestra y el intercambio ocurren en el temporizador de JUCE, fuera del
callback de audio. El registro necesita `TUNEX_C1_PROBE_LOG`.

## Repetir en Windows

1. Ejecutar `windows-vst3.yml` con `--ref <rama-de-trabajo>` e
   `identity_probe=true`. Extraer `TuneX-C1-identity-probe` en una carpeta
   temporal. Usar el directorio que contiene el bundle como `vstpath64`
   en el `reaper.ini` de un perfil temporal. No copiar el bundle a la
   instalación del usuario.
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

Control de identidad: los padres deben coincidir **con el proyecto y la pista
de su inserción**, aunque cambie la pestaña activa. Se cotejan los punteros y
GUID del log VST3 con `EnumProjects`/`GetTrackGUID` del `.lua`; el controlador
ARA se compara entre A y B a la vez, y cada `received` debe corresponder al
GUID de pista del emisor de su propio proyecto. Reabrir B debe emitir una sesión
nueva; el testigo anterior no se puede entregar usando la nueva clave, aunque
la dirección del proyecto se haya reciclado. Las pistas homónimas y los IDs
archivados duplicados se mantienen como controles.
