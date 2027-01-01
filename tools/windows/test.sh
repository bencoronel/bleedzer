#!/bin/bash
# Builds test.c with the Windows parts of desk and sound, and runs it in Wine, in a prefix of its own.
set -eu
cd "$(dirname "$0")/../.."
. tools/windows/env.sh
out=$win/test
mkdir -p "$out"
"$BLOOD_CC" --target=x86_64-pc-windows-msvc -std=c17 -O2 -Wall -Wextra -Isound/win -o "$out/test.exe" tools/windows/test.c \
    desk/{desk,media,tray}_win.c sound/{sound,decode,out_null,out_win}.c \
    -l{user32,gdi32,shell32,shlwapi,advapi32,ole32,runtimeobject,avformat,avcodec,avutil,swresample,avrt}
cp "$win"/deps/bin/*.dll "$out"
cd "$out"
WINEPREFIX="$win/test-prefix" WINEDEBUG=${WINEDEBUG:--all} timeout 120 wine test.exe
