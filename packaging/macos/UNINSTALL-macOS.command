#!/bin/bash
# TuneX 0.5.8 - manual uninstaller for macOS.
# Removes the VST3, the Audio Unit and (optionally) the models and license
# texts installed in the user's home. System-wide copies need sudo.

set -u

echo "TuneX uninstaller"
echo

user_paths=(
  "$HOME/Library/Audio/Plug-Ins/VST3/TuneX.vst3"
  "$HOME/Library/Audio/Plug-Ins/Components/TuneX.component"
)

for path in "${user_paths[@]}"; do
  if [ -e "$path" ]; then
    echo "Removing $path"
    rm -rf "$path"
  fi
done

system_paths=(
  "/Library/Audio/Plug-Ins/VST3/TuneX.vst3"
  "/Library/Audio/Plug-Ins/Components/TuneX.component"
)

for path in "${system_paths[@]}"; do
  if [ -e "$path" ]; then
    echo "Removing system copy $path (needs administrator permission)"
    sudo rm -rf "$path"
  fi
done

echo
read -r -p "Remove AI models and license texts too? [y/N] " answer
case "$answer" in
  [yY]*)
    rm -rf "$HOME/Library/Application Support/GerX/TuneX"
    if [ -e "/Library/Application Support/GerX/TuneX" ]; then
      sudo rm -rf "/Library/Application Support/GerX/TuneX"
    fi
    echo "Models and license texts removed."
    ;;
  *)
    echo "Models and license texts kept."
    ;;
esac

echo
echo "TuneX uninstalled. Restart your DAW and rescan plug-ins if it is open."
read -r -p "Press Return to close..." _
