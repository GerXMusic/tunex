#!/bin/bash
# TuneX - Copyright (C) 2026 GerX
# Part of TuneX, a modified version of PitchNet. Licensed under the GNU
# Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#
# Builds the macOS installer from an unpacked macOS release folder (the one
# that goes into TuneX-<version>-macOS-<arch>.zip), so the installer holds
# exactly the files of the zip:
#
#   packaging/macos/build-pkg.sh <release folder> <version> <output .pkg> [<TuneX MIDI Guide.vst3>]
#
# The optional fourth argument (or TUNEX_MIDI_GUIDE) adds the standalone
# companion as an optional choice; it must be a bundle that was already built
# and tested in the same cloud run, never a local build (D-276).
# The installer puts everything into the current user's home, at the same
# places as the manual steps in INSTALL-macOS.txt, so it replaces a manual
# install instead of adding a second copy, and needs no administrator
# password:
#   ~/Library/Audio/Plug-Ins/VST3/TuneX.vst3
#   ~/Library/Audio/Plug-Ins/Components/TuneX.component (can be left out)
#   ~/Library/Application Support/GerX/TuneX/models, with the licence
#   texts of the zip next to it (LICENSE, THIRD_PARTY_NOTICES.txt,
#   MODIFICATIONS.md, licenses/)
# Files installed by Installer are not quarantined, so the plug-ins need no
# "Open Anyway" or xattr step; only the unsigned .pkg itself does.
set -euo pipefail

if [ $# -lt 3 ] || [ $# -gt 4 ]; then
    echo "usage: $0 <release folder> <version> <output .pkg> [<TuneX MIDI Guide.vst3>]" >&2
    exit 1
fi
src=$1
version=$2
out=$3
guide=${4:-${TUNEX_MIDI_GUIDE:-}}
here=$(cd "$(dirname "$0")" && pwd)

docs=(LICENSE THIRD_PARTY_NOTICES.txt MODIFICATIONS.md README.md MANUAL.md UNINSTALL-macOS.command licenses)
for item in "TuneX.vst3" "TuneX.component" models "${docs[@]}"; do
    [ -e "$src/$item" ] || { echo "missing: $src/$item" >&2; exit 1; }
done

if [ -n "$guide" ]; then
    [ -d "$guide" ] || { echo "MIDI Guide bundle not found: $guide" >&2; exit 1; }
    guide_src=$(dirname "$guide")
    guide_item=$(basename "$guide")
    [ "$guide_item" = "TuneX MIDI Guide.vst3" ] || {
        echo "the MIDI Guide bundle must be named TuneX MIDI Guide.vst3: $guide" >&2; exit 1; }
    codesign --verify --deep --strict "$guide" 2>/dev/null || {
        echo "the MIDI Guide bundle is not signed (even ad hoc): $guide" >&2; exit 1; }
fi

work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT

# One component package per choice. Each root holds only what goes into its
# install location.
component() {
    local name=$1 location=$2 root=$3
    shift 3
    mkdir -p "$work/root-$name"
    local item
    for item in "$@"; do
        ditto --noextattr --noqtn --noacl "$root/$item" "$work/root-$name/$item"
    done
    # Installer "relocates" a bundle to wherever a bundle with the same
    # identifier already is (a build folder, another disk). Turn that off so
    # the plug-in always lands in the plug-in folder. Also install it even if
    # the bundle on disk has a newer version (going back to an older release).
    pkgbuild --analyze --root "$work/root-$name" "$work/$name.plist" >/dev/null
    local i=0
    while plutil -extract "$i" xml1 -o /dev/null "$work/$name.plist" 2>/dev/null; do
        plutil -replace "$i.BundleIsRelocatable" -bool NO "$work/$name.plist"
        plutil -replace "$i.BundleIsVersionChecked" -bool NO "$work/$name.plist"
        i=$((i + 1))
    done
    # D-300: a bundle installed by an older version can hold a backup such as
    # TuneX.old.vst3. Installer merges payloads, so remove the previous bundle
    # before writing the new one. Only the plug-in components get a preinstall;
    # the models folder is intentionally not emptied (users may add models).
    local scripts_dir="$here/scripts/$name"
    if [ -d "$scripts_dir" ]; then
        chmod +x "$scripts_dir/preinstall"
        pkgbuild --root "$work/root-$name" \
            --component-plist "$work/$name.plist" \
            --identifier "com.gerx.tunex.$name" \
            --version "$version" \
            --install-location "$location" \
            --scripts "$scripts_dir" \
            "$work/built-$name.pkg" >/dev/null
    else
        pkgbuild --root "$work/root-$name" \
            --component-plist "$work/$name.plist" \
            --identifier "com.gerx.tunex.$name" \
            --version "$version" \
            --install-location "$location" \
            "$work/built-$name.pkg" >/dev/null
    fi
    strip_xattrs "$name"
}

# pkgbuild stores every extended attribute as a "._" entry in the payload,
# and macOS gives each file this script creates a com.apple.provenance
# attribute that cannot be removed. Installer would put those attributes
# (which only mean something on this Mac) on the user's files. Rebuild the
# payload and the bill of materials with cpio and mkbom, which store no
# attributes.
strip_xattrs() {
    local name=$1 expanded="$work/expanded-$name"
    pkgutil --expand "$work/built-$name.pkg" "$expanded"
    (cd "$work/root-$name" && find . | cpio -o --format odc -R 0:0 2>/dev/null) | gzip -9 > "$expanded/Payload"
    # Keep pkgbuild's list (and its ownership) without the "._" entries.
    lsbom "$expanded/Bom" | grep -v '/\._' > "$work/bom-$name.txt"
    rm "$expanded/Bom"
    mkbom -i "$work/bom-$name.txt" "$expanded/Bom"
    local files
    files=$(cd "$work/root-$name" && find . | wc -l | tr -d ' ')
    sed -i '' -E "s/numberOfFiles=\"[0-9]+\"/numberOfFiles=\"$files\"/" "$expanded/PackageInfo"
    pkgutil --flatten "$expanded" "$work/pkgs/$name.pkg"
    # Check what will actually be installed.
    if gzip -dc "$expanded/Payload" | cpio -it 2>/dev/null | grep -Eq '(^|/)\._'; then
        echo "attribute entries left in the $name payload" >&2
        exit 1
    fi
}

mkdir -p "$work/pkgs"
component vst3 "/Library/Audio/Plug-Ins/VST3" "$src" "TuneX.vst3"
component au "/Library/Audio/Plug-Ins/Components" "$src" "TuneX.component"
component models "/Library/Application Support/GerX/TuneX" "$src" models "${docs[@]}"
if [ -n "$guide" ]; then
    component midiguide "/Library/Audio/Plug-Ins/VST3" "$guide_src" "$guide_item"
fi

mkdir -p "$work/resources"
for lang in en ja; do
    mkdir -p "$work/resources/$lang.lproj"
    for f in "$here/installer/$lang.lproj/"*; do
        sed "s/@VERSION@/$version/g" "$f" > "$work/resources/$lang.lproj/$(basename "$f")"
    done
done
sed "s/@VERSION@/$version/g" "$here/installer/distribution.xml" > "$work/distribution.xml"
if [ -z "$guide" ]; then
    # El bloque marcado describe la eleccion opcional del companero; sin bundle
    # no puede quedar ninguna referencia a un paquete que no existe.
    sed -i '' '/<!-- MIDIGUIDE:BEGIN -->/,/<!-- MIDIGUIDE:END -->/d' "$work/distribution.xml"
fi

mkdir -p "$(dirname "$out")"
productbuild --distribution "$work/distribution.xml" \
    --resources "$work/resources" \
    --package-path "$work/pkgs" \
    "$out"
echo "built $out"
