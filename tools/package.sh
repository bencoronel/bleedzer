#!/bin/sh
# Builds Bleedzer and packs it with wgpu-native in out/bleedzer-linux-x86_64.tar.gz. Needs patchelf.
# It runs on systems at least as new as the one it is built on.
set -eu
cd "$(dirname "$0")/.."
name=bleedzer-linux-x86_64
root=out/$name
wgpu=https://raw.githubusercontent.com/gfx-rs/wgpu-native/v29.0.1.1
blood=$(dirname "$(readlink -f "$(command -v blood)")")

rm -rf "$root"
blood build bleedzer.main -o out/bleedzer
# Libraries whose headers are missing are left out without a word.
for lib in wayland-client xkbcommon xcb xcb-randr wgpu_native harfbuzz fontconfig freetype curl mpv systemd; do
    patchelf --print-needed out/bleedzer | grep -q "^lib$lib\.so" || { echo "built without $lib" >&2; exit 1; }
done
install -Dm755 out/bleedzer "$root/bin/bleedzer"
install -Dm644 -t "$root/lib" /usr/local/lib/libwgpu_native.so
patchelf --set-rpath '$ORIGIN/../lib' "$root/bin/bleedzer"
cp -r assets docs LICENSE README.md "$root"
install -Dm755 -t "$root/tools" tools/install.sh
mkdir "$root/licenses"
cp "$blood/LICENSE" "$root/licenses/Blood-LICENSE.txt"
cp "$blood/THIRD-PARTY-NOTICES.md" "$root/licenses/Blood-THIRD-PARTY-NOTICES.md"
cp "$blood/UNICODE-LICENSE.txt" "$root/licenses/Blood-UNICODE-LICENSE.txt"
for l in MIT APACHE; do curl -fsSL -o "$root/licenses/wgpu-native-LICENSE.$l" "$wgpu/LICENSE.$l"; done
tar -czf "$root.tar.gz" --owner=0 --group=0 -C out "$name"
(cd out && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
echo "packed: $root.tar.gz"
