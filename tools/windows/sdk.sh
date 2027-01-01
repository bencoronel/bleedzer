#!/bin/sh
# Gets what it takes to build for Windows from Linux: the headers and libraries of Microsoft, and wrappers for clang.
# Microsoft's license covers them: see https://go.microsoft.com/fwlink/?LinkId=2086102, and pass --accept-license.
set -eu
[ "${1:-}" = --accept-license ] || { echo "usage: tools/windows/sdk.sh --accept-license" >&2; exit 2; }
win=${BLEEDZER_WIN:-$HOME/.cache/bleedzer-win}
xwin=xwin-0.10.0-x86_64-unknown-linux-musl
mkdir -p "$win/bin" "$win/xwin"
if [ ! -d "$win/sdk/crt" ]; then
    curl -fsSL -o "$win/xwin/$xwin.tar.gz" "https://github.com/Jake-Shadle/xwin/releases/download/0.10.0/$xwin.tar.gz"
    echo "d870eb4b2f390878af6da1ccd3cf321d22fcb72720984853b4be732ae597fc88  $win/xwin/$xwin.tar.gz" | sha256sum -c -
    tar -xzf "$win/xwin/$xwin.tar.gz" --strip-components=1 -C "$win/xwin"
    "$win/xwin/xwin" --accept-license --arch x86_64 --cache-dir "$win/xwin/cache" splat --output "$win/sdk"
fi
# The runtime of C that goes along with the program. The rest is in Windows since 10.
if [ ! -f "$win/sdk/redist/vcruntime140.dll" ]; then
    sum=4aaf54db0bfc9435f7c3660e1a00237a4b556042bfeea64bde44c2e0194e6ee5
    curl -fsSL -o "$win/xwin/redist.vsix" "https://download.visualstudio.microsoft.com/download/pr/45d3b8dd-bced-4b37-9974-142f748d710c/$sum/Microsoft.VC.14.44.17.14.CRT.Redist.X64.base.vsix"
    echo "$sum  $win/xwin/redist.vsix" | sha256sum -c -
    mkdir -p "$win/sdk/redist"
    bsdtar -xOf "$win/xwin/redist.vsix" '*/x64/Microsoft.VC143.CRT/vcruntime140.dll' > "$win/sdk/redist/vcruntime140.dll.part"
    [ -s "$win/sdk/redist/vcruntime140.dll.part" ]
    mv "$win/sdk/redist/vcruntime140.dll.part" "$win/sdk/redist/vcruntime140.dll"
fi
# For Blood, which calls it as the clang of any system. BLEEDZER_RES, the icon, goes in when it links.
cat > "$win/bin/clang" <<END
#!/bin/sh
s='$win/sdk'; d='$win/deps'
res=\${BLEEDZER_RES:-}
for a; do case \$a in -c|-E|-S|-v|--version|-print*) res= ;; esac; done
exec /usr/bin/clang -Wno-unused-command-line-argument -fuse-ld=lld -isystem "\$d/include" -isystem "\$s/crt/include" -isystem "\$s/sdk/include/ucrt" \\
    -isystem "\$s/sdk/include/um" -isystem "\$s/sdk/include/shared" -isystem "\$s/sdk/include/winrt" \\
    -L"\$d/lib" -L"\$d/bin" -L"\$s/crt/lib/x86_64" -L"\$s/sdk/lib/um/x86_64" -L"\$s/sdk/lib/ucrt/x86_64" "\$@" \${res:+"\$res"}
END
# For FFmpeg, which expects those of Visual Studio.
cat > "$win/bin/cl" <<END
#!/bin/sh
s='$win/sdk'
exec clang-cl --target=x86_64-pc-windows-msvc -Wno-everything -imsvc "\$s/crt/include" -imsvc "\$s/sdk/include/ucrt" -imsvc "\$s/sdk/include/um" -imsvc "\$s/sdk/include/shared" "\$@"
END
cat > "$win/bin/link" <<END
#!/bin/sh
s='$win/sdk'
exec lld-link "/libpath:\$s/crt/lib/x86_64" "/libpath:\$s/sdk/lib/um/x86_64" "/libpath:\$s/sdk/lib/ucrt/x86_64" "\$@"
END
cat > "$win/bin/lib.exe" <<END
#!/bin/sh
exec llvm-lib "\$@"
END
# FFmpeg reads from it only the names that a library has: dumpbin.exe -linkermember:1 LIBRARY
cat > "$win/bin/dumpbin.exe" <<END
#!/bin/sh
echo "public symbols"
echo
llvm-nm --defined-only -g "\$2" | awk 'NF == 3 { print "  " \$1 " " \$3 }'
END
chmod +x "$win/bin"/*
echo "ready: $win"
