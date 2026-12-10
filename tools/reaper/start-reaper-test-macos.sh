#!/usr/bin/env bash
# TuneX - unica puerta para una instancia REAPER DE PRUEBA en macOS (D-445).
#
# Equivalente macOS de tools/reaper/start-reaper-test.ps1:
#   - siembra un perfil aislado desde ~/Library/Application Support/REAPER
#     (licencia incluida: sin ella REAPER abre en evaluacion);
#   - copia el proyecto y sus medios, y comprueba ANTES de arrancar que todo
#     FILE del .rpp existe (sin «Replace missing file»);
#   - arranca con audio dummy y un Scripts propio con SOLO el puente MCP;
#   - verifica por ruta y SHA-256 los DOS modulos cargados (TuneX y
#     TuneX MIDI Guide) y espera el PING del puente;
#   - aisla TuneX con TUNEX_CONFIG_DIR dentro del perfil (JUCE en macOS usa
#     ~/Library y no respeta HOME);
#   - salvo --keep-open, cierra la instancia al terminar, tambien si falla.
#
# Uso:
#   tools/reaper/start-reaper-test-macos.sh \
#     --bundle-dir <carpeta con TuneX.vst3 y TuneXMidiGuide.vst3> --keep-open
#
# Variables de entorno:
#   REAPER_APP   ruta a REAPER.app (por defecto /Applications/REAPER.app)

set -euo pipefail

BUNDLE_DIR=""
PROJECT=""
ROOT="${TMPDIR:-/tmp}/tunex-reaper-test"
MEDIA=()
EXPECT_SHA=""
EXPECT_GUIDE_SHA=""
REQUIRE="TuneX,TuneXMidiGuide"
KEEP_OPEN=0
TIMEOUT=180
REAPER_APP="${REAPER_APP:-/Applications/REAPER.app}"
ALLOW_EVAL=0

usage() { sed -n '2,30p' "$0" | sed 's/^# \{0,1\}//'; }

while [[ $# -gt 0 ]]; do
    case "$1" in
        --bundle-dir) BUNDLE_DIR="$2"; shift 2 ;;
        --project) PROJECT="$2"; shift 2 ;;
        --root) ROOT="$2"; shift 2 ;;
        --media) MEDIA+=("$2"); shift 2 ;;
        --expect-sha) EXPECT_SHA="$2"; shift 2 ;;
        --expect-guide-sha) EXPECT_GUIDE_SHA="$2"; shift 2 ;;
        --require) REQUIRE="$2"; shift 2 ;;
        --keep-open) KEEP_OPEN=1; shift ;;
        --allow-evaluation) ALLOW_EVAL=1; shift ;;
        --timeout) TIMEOUT="$2"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "opcion desconocida: $1" >&2; exit 2 ;;
    esac
done

[[ -n "$BUNDLE_DIR" ]] || { echo "falta --bundle-dir" >&2; exit 2; }
[[ -d "$BUNDLE_DIR" ]] || { echo "BundleDir no existe: $BUNDLE_DIR" >&2; exit 2; }
BUNDLE_DIR="$(cd "$BUNDLE_DIR" && pwd)"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/../.." && pwd)"
REAPER_BIN="$REAPER_APP/Contents/MacOS/REAPER"
[[ -x "$REAPER_BIN" ]] || { echo "No encuentro REAPER en $REAPER_BIN" >&2; exit 2; }

SOURCE_RES="$HOME/Library/Application Support/REAPER"
if [[ ! -f "$SOURCE_RES/reaper-license.rk" ]]; then
    if [[ "$ALLOW_EVAL" -eq 1 ]]; then
        echo "Aviso: sin licencia en '$SOURCE_RES'; REAPER abrira en evaluacion." >&2
    else
        echo "No hay licencia en '$SOURCE_RES': el perfil abriria REAPER en evaluacion." >&2
        echo "Usa un REAPER registrado o pasa --allow-evaluation para una prueba funcional." >&2
        exit 2
    fi
fi
[[ -f "$SOURCE_RES/reaper.ini" ]] || {
    echo "No hay reaper.ini del usuario en '$SOURCE_RES'." >&2; exit 2; }

PROJECT="${PROJECT:-$SCRIPT_DIR/editor-fixture.rpp}"
[[ -f "$PROJECT" ]] || { echo "proyecto no existe: $PROJECT" >&2; exit 2; }
PROJECT="$(cd "$(dirname "$PROJECT")" && pwd)/$(basename "$PROJECT")"

find_bundle() {
    local name="$1"
    if [[ -d "$BUNDLE_DIR/$name" ]]; then echo "$BUNDLE_DIR/$name"; return; fi
    local hit
    hit="$(find "$BUNDLE_DIR" -maxdepth 3 -type d -name "$name" -print -quit)"
    [[ -n "$hit" ]] && echo "$hit"
}
TUNEX_BUNDLE="$(find_bundle TuneX.vst3)"
GUIDE_BUNDLE="$(find_bundle 'TuneX MIDI Guide.vst3')"

sha_of() { shasum -a 256 "$1" | awk '{print toupper($1)}'; }
bundle_exe() { find "$1/Contents/MacOS" -maxdepth 1 -type f -print -quit; }

TUNEX_EXE=""; TUNEX_HASH=""
GUIDE_EXE=""; GUIDE_HASH=""
if [[ -n "$TUNEX_BUNDLE" ]]; then
    TUNEX_EXE="$(bundle_exe "$TUNEX_BUNDLE")"
    TUNEX_HASH="$(sha_of "$TUNEX_EXE")"
fi
if [[ -n "$GUIDE_BUNDLE" ]]; then
    GUIDE_EXE="$(bundle_exe "$GUIDE_BUNDLE")"
    GUIDE_HASH="$(sha_of "$GUIDE_EXE")"
fi
if [[ -z "$EXPECT_SHA" && -n "$TUNEX_HASH" ]]; then EXPECT_SHA="$TUNEX_HASH"; fi
if [[ -z "$EXPECT_GUIDE_SHA" && -n "$GUIDE_HASH" ]]; then EXPECT_GUIDE_SHA="$GUIDE_HASH"; fi

rm -rf "$ROOT"
mkdir -p "$ROOT/profile" "$ROOT/Media" "$ROOT/config" "$ROOT/tmp"
PROFILE="$ROOT/profile"
INI="$PROFILE/reaper.ini"

# --- perfil sembrado ---------------------------------------------------------
shopt -s nullglob
for f in "$SOURCE_RES"/reaper.ini "$SOURCE_RES"/reaper-license.rk \
         "$SOURCE_RES"/reaper-install-rev.txt "$SOURCE_RES"/reaper-*.ini; do
    base="$(basename "$f")"
    [[ "$base" == "reaper-wndpos.ini" || "$base" == "reaper-extstate.ini" ]] && continue
    cp -f "$f" "$PROFILE/"
done
shopt -u nullglob
[[ -f "$PROFILE/reaper-license.rk" ]] || { echo "La licencia no se copio al perfil." >&2; exit 2; }

for name in Effects ColorThemes Data presets FXChains KeyMaps OSC MIDINoteNames \
            MouseMaps LangPack ReaImGui ProjectTemplates TrackTemplates \
            AutomationItems Cursors; do
    [[ -d "$SOURCE_RES/$name" ]] && ln -s "$SOURCE_RES/$name" "$PROFILE/$name"
done

# --- proyecto y medios -------------------------------------------------------
PROJECT_COPY="$ROOT/$(basename "$PROJECT")"
SOURCE_HASH="$(sha_of "$PROJECT")"
cp -f "$PROJECT" "$PROJECT_COPY"

if [[ ${#MEDIA[@]} -eq 0 ]]; then
    MEDIA=("$(cd "$REPO/.." && pwd)/Renders/Clase A/1-Original.wav")
fi
for item in "${MEDIA[@]}"; do
    [[ -e "$item" ]] || continue
    if [[ -d "$item" ]]; then cp -R "$item"/. "$ROOT/Media/"; else cp -f "$item" "$ROOT/Media/"; fi
done

MISSING=()
while IFS= read -r ref; do
    if [[ "$ref" = /* ]]; then candidate="$ref"; else candidate="$(dirname "$PROJECT_COPY")/$ref"; fi
    [[ -e "$candidate" ]] || MISSING+=("$candidate")
done < <(sed -nE 's/^[[:space:]]*FILE[[:space:]]+"(.*)"[[:space:]]*$/\1/p' "$PROJECT_COPY")
if [[ ${#MISSING[@]} -gt 0 ]]; then
    printf 'Medios ausentes; no arranco para no dejar «Replace missing file»:\n' >&2
    printf '  %s\n' "${MISSING[@]}" >&2
    exit 2
fi

# --- ini: rutas VST, audio dummy, sin superficies ----------------------------
set_ini() { # set_ini <section> <key> <value>
    awk -v section="$1" -v key="$2" -v value="$3" '
        BEGIN { done=0; seen=0 }
        /^[[:space:]]*\[(.+)\][[:space:]]*$/ {
            if (inSection && !done) { print key "=" value; done=1 }
            tag=$0; sub(/^[[:space:]]*\[/,"",tag); sub(/\][[:space:]]*$/,"",tag)
            inSection=(tolower(tag)==tolower(section)); if (inSection) seen=1
            print; next
        }
        inSection && !done && $0 ~ "^[[:space:]]*" key "[[:space:]]*=" { print key "=" value; done=1; next }
        { print }
        END {
            if (inSection && !done) print key "=" value
            if (!seen) { print "[" section "]"; print key "=" value }
        }' "$INI" > "$INI.tmp" && mv "$INI.tmp" "$INI"
}
existing_vst="$(sed -nE 's/^[[:space:]]*vstpath(64)?[[:space:]]*=[[:space:]]*//p' "$INI" | head -n1)"
vst_paths="$BUNDLE_DIR"
[[ -n "$existing_vst" ]] && vst_paths="$existing_vst;$vst_paths"
set_ini REAPER vstpath "$vst_paths"
set_ini REAPER vstpath64 "$vst_paths"
set_ini REAPER splash 0
set_ini audioconfig mode 4
set_ini audioconfig dummy_srate 48000
set_ini audioconfig dummy_blocksize 256
grep -vE '^[[:space:]]*csurf_[0-9]+[[:space:]]*=' "$INI" > "$INI.tmp" && mv "$INI.tmp" "$INI" || true

# --- puente MCP: Scripts real con SOLO el puente -----------------------------
BRIDGE_DIR="$PROFILE/mcp_bridge"
mkdir -p "$BRIDGE_DIR" "$PROFILE/Scripts"
BRIDGE_SRC="$SOURCE_RES/Scripts/pitchcore_mcp_bridge.lua"
[[ -f "$BRIDGE_SRC" ]] || BRIDGE_SRC="$SCRIPT_DIR/pitchcore_mcp_bridge.lua"
[[ -f "$BRIDGE_SRC" ]] || BRIDGE_SRC="$REPO/../Pitchcore/tools/pitchcore_mcp_bridge.lua"
[[ -f "$BRIDGE_SRC" ]] || {
    echo "No encuentro el puente; instala con: python Pitchcore/tools/reaper_mcp.py --install-bridge" >&2; exit 2; }
cp -f "$BRIDGE_SRC" "$PROFILE/Scripts/pitchcore_mcp_bridge.lua"
rm -f "$PROFILE/Scripts/__startup.lua"

# --- arranque ----------------------------------------------------------------
echo "[mac] $(uname -m)  perfil $PROFILE" >&2
env TUNEX_CONFIG_DIR="$ROOT/config" TEMP="$ROOT/tmp" TMPDIR="$ROOT/tmp" \
    "$REAPER_BIN" -newinst -nosplash -cfgfile "$INI" "$PROJECT_COPY" \
    "$PROFILE/Scripts/pitchcore_mcp_bridge.lua" >"$ROOT/reaper.log" 2>&1 &
PID=$!

RESULT="$ROOT/launch.json"
json_escape() { printf '%s' "$1" | sed 's/\\/\\\\/g; s/"/\\"/g'; }
write_result() {
    local ok="$1" instance="$2" ping="$3" modules="$4"
    cat > "$RESULT" <<JSON
{"Pid":$PID,"Ini":"$(json_escape "$INI")","ProjectCopy":"$(json_escape "$PROJECT_COPY")","SourceSha256":"$SOURCE_HASH","ModulePath":"$(json_escape "$TUNEX_BUNDLE")","ModuleSha256":"$TUNEX_HASH","GuidePath":"$(json_escape "$GUIDE_BUNDLE")","GuideSha256":"$GUIDE_HASH","ExpectSha":"$EXPECT_SHA","ExpectGuideSha":"$EXPECT_GUIDE_SHA","InstanceId":"$instance","BridgePing":$ping,"ModulesLoaded":"$modules","Ok":$ok}
JSON
}

close_instance() {
    kill -TERM "$PID" 2>/dev/null || true
    for _ in $(seq 1 40); do kill -0 "$PID" 2>/dev/null || break; sleep 0.2; done
    kill -0 "$PID" 2>/dev/null && kill -KILL "$PID" 2>/dev/null || true
}

mapfile -t WANT < <(printf '%s' "$REQUIRE" | tr ',' '\n' | sed '/^$/d')
module_loaded() { # module_loaded <bundle>
    vmmap -w "$PID" 2>/dev/null | grep -F "$1/Contents/MacOS/" >/dev/null 2>&1 && return 0
    lsof -p "$PID" 2>/dev/null | grep -F "$1/Contents/MacOS/" >/dev/null 2>&1
}
OK=0
INSTANCE=""
PING=false
MODULES=""
cleanup() {
    if [[ "$OK" -ne 1 || "$KEEP_OPEN" -ne 1 ]]; then close_instance; fi
    if [[ -n "$INSTANCE" ]]; then
        rm -f "$SOURCE_RES/mcp_bridge/registry/$INSTANCE.json" 2>/dev/null || true
    fi
    write_result "$([[ "$OK" -eq 1 ]] && echo true || echo false)" "$INSTANCE" "$PING" "$MODULES"
}
trap cleanup EXIT

deadline=$(( $(date +%s) + TIMEOUT ))
while :; do
    kill -0 "$PID" 2>/dev/null || { echo "REAPER salio antes de cargar los modulos." >&2; exit 1; }
    loaded=""
    ready=1
    for want in "${WANT[@]}"; do
        case "$want" in
            TuneX) bundle="$TUNEX_BUNDLE" ;;
            TuneXMidiGuide) bundle="$GUIDE_BUNDLE" ;;
            *) bundle="$(find_bundle "$want")" ;;
        esac
        if [[ -n "$bundle" ]] && module_loaded "$bundle"; then
            loaded+="${loaded:+,}$want"
        else
            ready=0
        fi
    done
    if [[ "$ready" -eq 1 ]]; then MODULES="$loaded"; break; fi
    [[ $(date +%s) -lt $deadline ]] || { echo "No cargaron: $REQUIRE (cargados: ${loaded:-ninguno})." >&2; exit 1; }
    sleep 0.7
done

if [[ -n "$EXPECT_SHA" && "$TUNEX_HASH" != "$EXPECT_SHA" ]]; then
    echo "TuneX del bundle no coincide por SHA: $TUNEX_HASH != $EXPECT_SHA" >&2; exit 1
fi
if [[ -n "$EXPECT_GUIDE_SHA" && "$GUIDE_HASH" != "$EXPECT_GUIDE_SHA" ]]; then
    echo "MIDI Guide del bundle no coincide por SHA: $GUIDE_HASH != $EXPECT_GUIDE_SHA" >&2; exit 1
fi

printf '{"pid":%d}\n' "$PID" > "$BRIDGE_DIR/owner.json"

# PING del puente en ESTE perfil
token="$(date +%s%N)"
printf 'PING \n' > "$BRIDGE_DIR/p$token.req"
ping_deadline=$(( $(date +%s) + 30 ))
while [[ $(date +%s) -lt $ping_deadline ]]; do
    sleep 0.15
    if [[ -f "$BRIDGE_DIR/p$token.resp" ]]; then
        head="$(head -c 2 "$BRIDGE_DIR/p$token.resp" 2>/dev/null || true)"
        rm -f "$BRIDGE_DIR/p$token.resp"
        [[ "$head" == "OK" ]] && { PING=true; break; }
    fi
done
if [[ "$PING" != true ]]; then rm -f "$BRIDGE_DIR/p$token.req"; echo "El puente MCP no respondio en $BRIDGE_DIR." >&2; exit 1; fi

registry="$SOURCE_RES/mcp_bridge/registry"
instance_deadline=$(( $(date +%s) + 20 ))
while [[ $(date +%s) -lt $instance_deadline && -z "$INSTANCE" ]]; do
    sleep 0.2
    for f in "$registry"/*.json; do
        [[ -f "$f" ]] || continue
        if grep -Fq "$(printf '%s' "$PROFILE" | sed 's/[\/&]/\\&/g')" "$f" 2>/dev/null; then
            INSTANCE="$(basename "$f" .json)"
            break
        fi
    done
done
[[ -n "$INSTANCE" ]] || { echo "El puente responde pero no publico identidad en $registry." >&2; exit 1; }

OK=1
echo "OK arch=$(uname -m) pid=$PID instance=$INSTANCE modules=$MODULES"
cat "$RESULT"
