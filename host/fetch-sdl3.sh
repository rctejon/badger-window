#!/bin/bash
# Downloads the official SDL3 release, checks it and unpacks SDL3.framework to $BADGER_HOME/sdl3 (macOS only).
# On Linux use the system's SDL3 (build.sh finds it with pkg-config).
set -euo pipefail
version=3.4.22
# SHA-256 split with "-"
sha=9f5e89-a9280b-25ed82-fc74f6-47d56f-c75e5a-ac10da-3e7985-1db43c-972536-5231
home=${BADGER_HOME:-$HOME/.badger-vm}
dmg=$home/dl/sdl3/SDL3-$version.dmg
url=https://github.com/libsdl-org/SDL/releases/download/release-$version/SDL3-$version.dmg

good() { [ -f "$1" ] && [ "$(shasum -a 256 "$1" | cut -d' ' -f1)" = "${sha//-/}" ]; }

mkdir -p "$home/dl/sdl3" "$home/sdl3"
if ! good "$dmg"; then
  curl -fL --retry 3 -o "$dmg.part" "$url"
  good "$dmg.part" || { rm -f "$dmg.part"; echo "SDL3: wrong SHA-256, nothing unpacked" >&2; exit 1; }
  mv "$dmg.part" "$dmg"
fi
mount=$(mktemp -d)
new=$home/sdl3/.new.$$
trap 'hdiutil detach -quiet "$mount" 2>/dev/null || true; rmdir "$mount" 2>/dev/null || true; rm -rf "$new"' EXIT
hdiutil attach -quiet -readonly -nobrowse -mountpoint "$mount" "$dmg"
mkdir "$new"
ditto "$mount/SDL3.xcframework/macos-arm64_x86_64/SDL3.framework" "$new/SDL3.framework"
cp "$mount/LICENSE.txt" "$new/LICENSE.txt"
rm -rf "$home/sdl3/SDL3.framework"
mv "$new/SDL3.framework" "$home/sdl3/SDL3.framework"
mv -f "$new/LICENSE.txt" "$home/sdl3/LICENSE.txt"
echo "SDL3 $version is in $home/sdl3"
