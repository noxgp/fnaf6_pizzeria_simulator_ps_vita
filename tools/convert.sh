#!/bin/sh
# FNaF Pizzeria Simulator Vita - data tool for Linux and Android (Termux).
#   Linux:  sh convert.sh
#   Termux: see TUTORIAL.md ("Android") for the one-time setup, then: sh convert.sh
cd "$(dirname "$0")"
echo "Folder: $PWD"; echo
PY=python3; command -v $PY >/dev/null 2>&1 || PY=python
if ! command -v $PY >/dev/null 2>&1; then echo "Python 3 is not installed (Linux: sudo apt install python3 python3-pip / Termux: pkg install python)."; exit 1; fi
APK=$(ls *.apk 2>/dev/null | head -1)
[ -z "$APK" ] && { echo "No APK in this folder. Copy your Pizzeria Simulator APK (1.0.6) here."; exit 1; }
[ -f FNaFPS_Vita.vpk ] || { echo "FNaFPS_Vita.vpk is missing: download it from the Releases page and put it here."; exit 1; }
echo "APK: $APK"; echo

echo "[1/3] Checking Python packages..."
if ! $PY -c "import numpy, PIL, lz4, soundfile, miniaudio" 2>/dev/null; then
  if [ -n "$TERMUX_VERSION" ]; then
    $PY -m pip install --quiet lz4 soundfile miniaudio || { echo "pip failed - see TUTORIAL.md (Android)."; exit 1; }
  else
    $PY -m pip install --quiet --user numpy pillow lz4 soundfile miniaudio 2>/dev/null || \
    $PY -m pip install --quiet --user --break-system-packages numpy pillow lz4 soundfile miniaudio || { echo "pip failed."; exit 1; }
  fi
fi

VPK=FNaFPS_Vita.vpk
if [ -f icon.png ] && [ -f bg.png ]; then
  echo "[2/3] Adding your icon and background..."
  START=""; [ -f startup.png ] && START=startup.png
  $PY customize_vpk.py FNaFPS_Vita.vpk icon.png bg.png $START || exit 1
  VPK=FNaFPS_Vita_custom.vpk
else
  echo "[2/3] No icon.png + bg.png, keeping the default icon."
fi

echo "[3/3] Building the game data and the full VPK (a few minutes)..."
$PY build_data.py "$APK" --vpk "$VPK" || exit 1
echo; echo "DONE: fnafps_data/FNaFPS_Vita_full.vpk - install it with VitaShell (keep it for yourself)"
