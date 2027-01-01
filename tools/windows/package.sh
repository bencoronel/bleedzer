#!/bin/bash
# Builds Bleedzer for Windows and packs it in out/bleedzer-windows-x86_64.zip and .tar.gz. Needs sdk.sh and deps.sh run, bsdtar,
# rsvg-convert and ImageMagick.
set -euo pipefail
cd "$(dirname "$0")/../.."
. tools/windows/env.sh
name=bleedzer-windows-x86_64
root=out/$name
. tools/blood.sh
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT

for n in 16 20 24 32 48 64 256; do
    rsvg-convert -w $n -h $n "assets/icons/bleedzer$([ $n -gt 32 ] || echo -small).svg" -o "$tmp/$n.png"
done
# Version 6 of ImageMagick calls it convert.
"$(command -v magick || command -v convert)" "$tmp"/{16,20,24,32,48,64,256}.png "$tmp/bleedzer.ico"
echo '1 ICON "bleedzer.ico"' > "$tmp/bleedzer.rc"
(cd "$tmp" && llvm-rc /FO bleedzer.res bleedzer.rc)

rm -rf "$root"
mkdir -p "$root/bin" "$root/assets" "$root/licenses"
BLEEDZER_RES=$tmp/bleedzer.res blood build bleedzer.main -o "$root/bin/bleedzer.exe" --target windows-x64
cp "$win"/deps/bin/*.dll "$win/sdk/redist/vcruntime140.dll" "$root/bin"
cp -r assets/fonts "$root/assets"
cp LICENSE README.md "$root"
# With it, the program knows it can update itself, and from what. Between two versions it does not.
git describe --tags --always --dirty > "$root/version"
for f in LICENSE:LICENSE.txt THIRD-PARTY-NOTICES.md:THIRD-PARTY-NOTICES.md UNICODE-LICENSE.txt:UNICODE-LICENSE.txt; do
    cp "$blood/${f%%:*}" "$root/licenses/Blood-${f#*:}"
done
cp "$win/deps/licenses/curl-LICENSE.txt" "$root/licenses"
cp "$win/deps/share/bleedzer-ffmpeg/COPYING.LGPLv2.1" "$root/licenses/FFmpeg-LGPL.txt"
cp "$win"/deps/share/bleedzer-ffmpeg/ffmpeg-*.tar.xz out/

llvm-readobj --file-headers "$root/bin/bleedzer.exe" | grep IMAGE_SUBSYSTEM_WINDOWS_GUI > /dev/null || { echo "it would open a console" >&2; exit 1; }
llvm-readobj --coff-resources "$root/bin/bleedzer.exe" | grep 'Type: ICON' > /dev/null || { echo "built without the icon" >&2; exit 1; }
rm -f "$root.zip"
bsdtar -a -cf "$root.zip" --uid 0 --gid 0 -C out "$name"
# The same, as the program reads it when it updates itself.
bsdtar --format=ustar -czf "$root.tar.gz" --uid 0 --gid 0 -C out "$name"
(cd out && sha256sum "$name.zip" > "$name.zip.sha256")
echo "packed: $root.zip"
