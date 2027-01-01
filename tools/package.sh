#!/bin/sh
# Builds Bleedzer and packs it with wgpu-native and FFmpeg in out/bleedzer-linux-x86_64.tar.gz. Needs patchelf, and
# tools/ffmpeg.sh run for /usr/local.
# It runs on systems at least as new as the one it is built on.
set -eu
cd "$(dirname "$0")/.."
name=bleedzer-linux-x86_64
root=out/$name
wgpu=https://raw.githubusercontent.com/gfx-rs/wgpu-native/v29.0.1.1
. tools/blood.sh

rm -rf "$root"
blood build bleedzer.main -o out/bleedzer
# Libraries whose headers are missing are left out without a word.
for lib in wayland-client xkbcommon xcb xcb-randr wgpu_native harfbuzz fontconfig freetype curl avformat avcodec avutil swresample pulse; do
    patchelf --print-needed out/bleedzer | grep -q "^lib$lib\.so" || { echo "built without $lib" >&2; exit 1; }
done
install -Dm755 out/bleedzer "$root/bin/bleedzer"
install -Dm644 -t "$root/lib" /usr/local/lib/libwgpu_native.so
# Takes out the names of its insides, which only a debugger reads. Those that the program calls by stay.
strip --strip-unneeded "$root/lib/libwgpu_native.so"
# Each distribution has another version of FFmpeg: ours goes along.
for lib in avformat avcodec avutil swresample; do
    so=$(patchelf --print-needed out/bleedzer | grep "^lib$lib\.so")
    install -Dm644 -t "$root/lib" "/usr/local/lib/$so"
    patchelf --set-rpath '$ORIGIN' "$root/lib/$so"
done
patchelf --set-rpath '$ORIGIN/../lib' "$root/bin/bleedzer"
cp -r assets LICENSE README.md "$root"
install -Dm755 -t "$root/tools" tools/install.sh
# With it, the program knows it can update itself, and from what. Between two versions it does not.
git describe --tags --always --dirty > "$root/version"
mkdir "$root/licenses"
cp "$blood/LICENSE" "$root/licenses/Blood-LICENSE.txt"
cp "$blood/THIRD-PARTY-NOTICES.md" "$root/licenses/Blood-THIRD-PARTY-NOTICES.md"
cp "$blood/UNICODE-LICENSE.txt" "$root/licenses/Blood-UNICODE-LICENSE.txt"
cp /usr/local/share/bleedzer-ffmpeg/COPYING.LGPLv2.1 "$root/licenses/FFmpeg-LGPL.txt"
cp /usr/local/share/bleedzer-ffmpeg/ffmpeg-*.tar.xz out/
for l in MIT APACHE; do curl -fsSL -o "$root/licenses/wgpu-native-LICENSE.$l" "$wgpu/LICENSE.$l"; done
tar --format=ustar -czf "$root.tar.gz" --owner=0 --group=0 -C out "$name"
(cd out && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
echo "packed: $root.tar.gz"
