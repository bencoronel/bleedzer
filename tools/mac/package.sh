#!/bin/bash
# EXPERIMENTAL: nobody has built this, nor run Bleedzer on a Mac, yet.
# On a Mac with Apple silicon: builds Bleedzer and packs it in out/bleedzer-macos-arm64.dmg. Needs Blood in the PATH,
# the command line tools of Xcode, and FFmpeg once: sudo tools/ffmpeg.sh /usr/local. bleedzer.icns is assets/icons as a Mac wants it.
set -euo pipefail
cd "$(dirname "$0")/../.."
[ "$(uname -sm)" = "Darwin arm64" ] || { echo "it runs on a Mac with Apple silicon" >&2; exit 1; }
echo "experimental: nobody has built or tried Bleedzer on a Mac yet" >&2
deps=/usr/local # the only place of the kind that Blood reads headers from
name=bleedzer-macos-arm64
app=out/$name/Bleedzer.app/Contents
. tools/blood.sh
export MACOSX_DEPLOYMENT_TARGET=15.0

[ -f "$deps/share/bleedzer-ffmpeg/COPYING.LGPLv2.1" ] || { echo "run first: sudo tools/ffmpeg.sh $deps" >&2; exit 1; }
rm -rf "out/$name"
mkdir -p "$app"/{MacOS,Frameworks,Resources/assets,Resources/licenses}
blood build bleedzer.main -o "$app/MacOS/bleedzer"
for lib in avformat avcodec avutil swresample; do
    dylib=$(otool -L "$app/MacOS/bleedzer" | grep -o "lib$lib\.[0-9]*\.dylib" | head -n 1)
    [ -n "$dylib" ] || { echo "built without $lib" >&2; exit 1; }
    cp -L "$deps/lib/$dylib" "$app/Frameworks"
done
install_name_tool -delete_rpath "$deps/lib" -add_rpath @executable_path/../Frameworks "$app/MacOS/bleedzer"
cp tools/mac/bleedzer.icns "$app/Resources"
cp -R assets/fonts "$app/Resources/assets"
cp LICENSE "$app/Resources/licenses/Bleedzer-LICENSE.txt"
cp "$blood/LICENSE" "$app/Resources/licenses/Blood-LICENSE.txt"
cp "$blood/THIRD-PARTY-NOTICES.md" "$app/Resources/licenses/Blood-THIRD-PARTY-NOTICES.md"
cp "$blood/UNICODE-LICENSE.txt" "$app/Resources/licenses/Blood-UNICODE-LICENSE.txt"
cp "$deps/share/bleedzer-ffmpeg/COPYING.LGPLv2.1" "$app/Resources/licenses/FFmpeg-LGPL.txt"
cp "$deps"/share/bleedzer-ffmpeg/ffmpeg-*.tar.xz out/
version=$(git describe --tags --abbrev=0)
sed "s/@VERSION@/${version#v}/" > "$app/Info.plist" <<'END'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>io.github.bleedzer</string>
<key>CFBundleName</key><string>Bleedzer</string>
<key>CFBundleExecutable</key><string>bleedzer</string>
<key>CFBundleIconFile</key><string>bleedzer</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleVersion</key><string>@VERSION@</string>
<key>CFBundleShortVersionString</key><string>@VERSION@</string>
<key>CFBundleDevelopmentRegion</key><string>en</string>
<key>CFBundleLocalizations</key><array><string>en</string><string>es</string></array>
<key>LSMinimumSystemVersion</key><string>15.0</string>
<key>LSApplicationCategoryType</key><string>public.app-category.music</string>
<key>NSHighResolutionCapable</key><true/>
<key>CFBundleURLTypes</key><array><dict>
<key>CFBundleURLName</key><string>Deezer login</string>
<key>CFBundleURLSchemes</key><array><string>deezer</string></array>
<key>LSHandlerRank</key><string>Alternate</string>
</dict></array>
</dict></plist>
END
plutil -lint "$app/Info.plist"
# Signed by nobody: without this it would not even run, and with it the person still has to allow it.
codesign --force --sign - "$app"/Frameworks/*.dylib
codesign --force --sign - "out/$name/Bleedzer.app"
codesign --verify --strict "out/$name/Bleedzer.app"
ln -s /Applications "out/$name/Applications"
rm -f "out/$name.dmg"
hdiutil create -volname Bleedzer -srcfolder "out/$name" -format UDZO "out/$name.dmg"
(cd out && shasum -a 256 "$name.dmg" > "$name.dmg.sha256")
echo "packed: out/$name.dmg"
