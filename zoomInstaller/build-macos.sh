#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
work="$PWD/build/zoom-macos"
out="$PWD/output/ZoomInstaller"
mkdir -p "$work" "$out"
export PYINSTALLER_CONFIG_DIR="$work/cache"
"${PYTHON:-python3}" -m PyInstaller --clean --noconfirm --onedir --windowed \
  --name ZoomInstaller --distpath "$work/dist" --workpath "$work" --specpath "$work" \
  "$PWD/zoomInstaller/installer.py"
app="$work/dist/ZoomInstaller.app"
codesign --verify --deep --strict "$app"
if [[ -e "$out/ZoomInstaller.app" ]]; then
  mv "$out/ZoomInstaller.app" "$(mktemp -d "$work/previous.XXXXXX")/"
fi
mv "$app" "$out/"
cp zoomInstaller/README.md "$out/README.txt"
