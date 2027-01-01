# source this from the root: Blood on the PATH, building for Windows from Linux.
. ./env.sh
win=${BLEEDZER_WIN:-$HOME/.cache/bleedzer-win}
export BLOOD_CC="$win/bin/clang" BLOOD_CPU=x86-64
# Blood only lets a package read headers from the system's, and for Windows these are the ones.
export INCLUDE="$win/deps/include;$win/sdk/crt/include;$win/sdk/sdk/include/ucrt;$win/sdk/sdk/include/um;$win/sdk/sdk/include/shared;$win/sdk/sdk/include/winrt"
