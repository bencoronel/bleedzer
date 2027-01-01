#!/bin/sh
# Puts Bleedzer in ~/.local, with its entry in the applications menu. No sudo.
# In the source it builds it first; in a downloaded package it is already built.
# tools/install.sh --remove takes it out again; settings, queue and session stay.
set -eu
cd "$(dirname "$0")/.."
home=$HOME/.local/lib/bleedzer
command=$HOME/.local/bin/bleedzer
data=${XDG_DATA_HOME:-$HOME/.local/share}
entry=$data/applications/bleedzer.desktop
icons=$data/icons/hicolor

if [ "${1:-}" = --remove ]; then
    rm -rf "$home"
    rm -f "$command" "$entry" "$icons"/*/apps/bleedzer.svg
    echo "removed"
    exit 0
fi
[ $# = 0 ] || { echo "usage: tools/install.sh [--remove]" >&2; exit 2; }

if [ -x bin/bleedzer ]; then
    built=bin/bleedzer
    install -Dm644 -t "$home/lib" lib/*
else
    . ./env.sh
    blood build bleedzer.main -o out/bleedzer
    built=out/bleedzer
fi
# The program looks for its fonts in ../assets/fonts.
install -Dm755 "$built" "$home/bin/bleedzer"
install -Dm644 -t "$home/assets/fonts" assets/fonts/*
# Only a packaged one updates itself.
if [ "$built" = bin/bleedzer ] && [ -f version ]; then install -Dm644 version "$home/version"; else rm -f "$home/version"; fi
mkdir -p "$(dirname "$command")" "$(dirname "$entry")"
ln -sf "$home/bin/bleedzer" "$command"
install -Dm644 assets/icons/bleedzer.svg "$icons/scalable/apps/bleedzer.svg"
for n in 16 22 24 32; do install -Dm644 assets/icons/bleedzer-small.svg "$icons/${n}x$n/apps/bleedzer.svg"; done
# So that desktops with an icon cache look again.
touch "$icons"
# Plasma keeps the old picture until it is told.
dbus-send --session --type=signal /KIconLoader org.kde.KIconLoader.iconChanged int32:0 2>/dev/null || true
# Its name is the window's app id: that is how the taskbar finds the icon. It must not claim deezer://.
cat > "$entry" <<END
[Desktop Entry]
Type=Application
Name=Bleedzer
Comment=Unofficial Deezer player
Comment[es]=Reproductor no oficial de Deezer
Exec="$home/bin/bleedzer"
Icon=bleedzer
StartupWMClass=Bleedzer
Categories=AudioVideo;Audio;Player;
Keywords=deezer;music;podcast;
END
echo "installed: open Bleedzer from the applications menu, or run $command"
