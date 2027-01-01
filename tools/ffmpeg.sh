#!/bin/sh
# Builds the little of FFmpeg that the sound engine uses, for the package: tools/ffmpeg.sh PREFIX
# On a Mac it builds for it, and from Linux with WINDOWS=1 for Windows (see tools/windows).
# To work on Bleedzer the system's own FFmpeg will do; in /usr/local this one would hide it.
set -eu
[ $# = 1 ] || { echo "usage: tools/ffmpeg.sh PREFIX" >&2; exit 2; }
prefix=$1
name=ffmpeg-9.1
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
curl -fsSL -o "$tmp/$name.tar.xz" "https://ffmpeg.org/releases/$name.tar.xz"
echo "1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433  $tmp/$name.tar.xz" | shasum -a 256 -c -
tar -xJf "$tmp/$name.tar.xz" -C "$tmp"
cd "$tmp/$name"
case ${WINDOWS:+Windows}$(uname -s) in
    Windows*) set -- --toolchain=msvc --cc=cl --host-cc=cc --host-ld=cc --target-os=win64 --arch=x86_64 --enable-cross-compile --ld=link --ar=llvm-ar --nm=llvm-nm --windres=llvm-rc ;;
    Darwin) set -- --cc=clang --install-name-dir=@rpath --extra-cflags=-mmacosx-version-min=15.0 --extra-ldflags=-mmacosx-version-min=15.0 ;;
    *) set -- --cc=clang ;;
esac
# No assembler needed: this decodes hundreds of times faster than it sounds. What decode.c takes, and no more.
./configure --prefix="$prefix" "$@" --enable-shared --disable-static --disable-x86asm \
    --disable-autodetect --disable-everything --disable-programs --disable-doc --disable-debug --disable-network \
    --disable-avdevice --disable-avfilter --disable-swscale \
    --enable-demuxer=mp3,aac,flac,wav,ogg,mov --enable-parser=mpegaudio,aac,flac,opus,vorbis \
    --enable-decoder=mp3float,aac,flac,alac,opus,vorbis,pcm_s16le,pcm_s24le,pcm_f32le > "$tmp/log" || { tail -n 25 "$tmp/log" ffbuild/config.log >&2; exit 1; }
# It keeps how it was configured, and with it the folder of whoever built it.
sed "s|--prefix=[^ \"]*|--prefix=.|" config.h > "$tmp/config.h" && cat "$tmp/config.h" > config.h
make -j"$(getconf _NPROCESSORS_ONLN)" install >> "$tmp/log" 2>&1 || { tail -n 40 "$tmp/log" >&2; exit 1; }
# Its license asks for the source to go along with it.
mkdir -p "$prefix/share/bleedzer-ffmpeg"
cp COPYING.LGPLv2.1 "$tmp/$name.tar.xz" "$prefix/share/bleedzer-ffmpeg"
[ "$(id -u)" != 0 ] || [ "$(uname -s)" != Linux ] || ldconfig
echo "installed: $name in $prefix"
