#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
work="$PWD/build/zoom-macos"
out="$PWD/output/ZoomInstaller"
mkdir -p "$work" "$out"
stage=$(mktemp -d "$work/native.XXXXXX")
app="$stage/ZoomInstaller.app"
mkdir -p "$app/Contents/"{MacOS,Resources}
"${PYTHON:-python3}" -B zoomInstaller/native_resources.py "$app/Contents/Resources" --mac
cp zoomInstaller/Info.plist "$app/Contents/"
xcrun clang++ -std=c++20 -fobjc-arc -Oz -DNDEBUG -Wl,-dead_strip \
  -arch arm64 -arch x86_64 -mmacosx-version-min=11.0 \
  zoomInstaller/mac.mm -framework AppKit -lz -o "$app/Contents/MacOS/ZoomInstaller"
strip -x "$app/Contents/MacOS/ZoomInstaller"
codesign --sign - "$app"
codesign --verify --deep --strict "$app"
ditto -c -k --norsrc --noextattr --keepParent "$app" "$stage/mac.zip"
mkdir "$stage/previous"
for file in ZoomInstaller.app mac.zip; do
  if [[ -e "$out/$file" ]]; then
    mv "$out/$file" "$stage/previous/"
  fi
  mv "$stage/$file" "$out/"
done
