#!/bin/bash
# Builds FFmpeg and curl for Windows from Linux, in ~/.cache/bleedzer-win/deps. After tools/windows/sdk.sh.
set -eu
win=${BLEEDZER_WIN:-$HOME/.cache/bleedzer-win}
root=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$win/src" "$win/deps/lib" "$win/deps/include"

# curl, over the TLS and the certificates of Windows, inside the program: only what net.c uses.
curl_build() {
    local name=curl-8.24.0 to=$win/src/curl
    curl -fsSL -o "$win/src/$name.tar.xz" "https://github.com/curl/curl/releases/download/curl-8_24_0/$name.tar.xz"
    echo "fc2186817a3966cc99567da5d7284bcd5ed0538d654a634f666ebeeeebe4b174  $win/src/$name.tar.xz" | sha256sum -c -
    rm -rf "$to"; mkdir "$to"; tar -xJf "$win/src/$name.tar.xz" -C "$to" --strip-components=1
    [ -x "$win/py/bin/cmake" ] || { python3 -m venv "$win/py"; "$win/py/bin/pip" -q install cmake==4.1.2; }
    cd "$to"
    "$win/py/bin/cmake" -G "Unix Makefiles" -B b -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=AMD64 -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_COMPILER="$win/bin/clang" -DCMAKE_C_COMPILER_TARGET=x86_64-pc-windows-msvc -DCMAKE_RC_COMPILER=llvm-rc -DCMAKE_AR=/usr/bin/llvm-ar \
        -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL -DCMAKE_INSTALL_PREFIX="$win/deps" \
        -DBUILD_SHARED_LIBS=OFF -DBUILD_CURL_EXE=OFF -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF -DENABLE_CURL_MANUAL=OFF -DBUILD_TESTING=OFF \
        -DCURL_USE_SCHANNEL=ON -DHTTP_ONLY=ON -DCURL_DISABLE_LDAP=ON -DCURL_DISABLE_LDAPS=ON -DUSE_WIN32_LDAP=OFF -DCURL_ZLIB=OFF -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF -DUSE_NGHTTP2=OFF -DCURL_USE_LIBPSL=OFF -DUSE_LIBIDN2=OFF -DUSE_WIN32_IDN=OFF
    make -C b -j"$(nproc)" install
    mkdir -p "$win/deps/licenses"; cp COPYING "$win/deps/licenses/curl-LICENSE.txt"
}
ffmpeg_build() { PATH="$win/bin:$PATH" WINDOWS=1 "$root/tools/ffmpeg.sh" "$win/deps"; }

curl_build > "$win/src/curl.log" 2>&1 & c=$!
ffmpeg_build > "$win/src/ffmpeg.log" 2>&1 & f=$!
wait $c || { tail -30 "$win/src/curl.log"; exit 1; }
wait $f || { tail -30 "$win/src/ffmpeg.log"; exit 1; }
echo "ready: $win/deps"
