#!/bin/bash
# The players' DMG: "Harry Potter and the Order of the Phoenix Installer.app" with its kit (XenonRecomp, the runtime as
# compiled objects, the app's libraries for macOS 15+). No game code and no game data: the installer recompiles and
# builds the game on the player's Mac from their own disc image. Checked by tests/dmg_no_game_code.sh before it is
# called done.
#   tools/make_dmg.sh      -> build/dmg/Harry-Potter-Order-of-the-Phoenix-<version>.dmg (+ .sha256), and the LGPL
#                             source archive <same>-third-party-source.tar.xz (tools/make_source_archive.sh)
# Needs: scripts/macos/build_deps.sh build/deps (the app's libraries and FFmpeg-XMA for macOS 15), Homebrew's cmake,
# ninja, python3 and molten-vk (make_app.py bundles it), Apple's Command Line Tools, and this Mac's USA disc extracted
# in game-hp5/files (kit.py records the recompiled code's hashes; tests/dmg_no_game_code.sh checks against it).
# The release build is build/kit: Apple's clang from the Command Line Tools (the player's compiler) for the runtime
# and the recompiled code alike, against build/deps.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"
export PATH="/opt/homebrew/bin:$PATH"
VERSION="$(cat VERSION)"
NAME="Harry Potter and the Order of the Phoenix"
OUT=build/dmg; STAGE="$OUT/stage"; APP="$STAGE/$NAME Installer.app"; KIT="$APP/Contents/Resources/kit"
DMG="$OUT/Harry-Potter-Order-of-the-Phoenix-$VERSION.dmg"
DEPS="$ROOT/build/deps"
[ -z "$(git status --porcelain -- runtime recomp config thirdparty mac installer tools CMakeLists.txt VERSION CHANGELOG.md)" ] \
  || { echo "uncommitted changes in the kit's sources: commit them first"; exit 1; }
[ -f "$DEPS/lib/libSDL3.0.dylib" ] && [ -f "$DEPS/ffmpeg-xma/lib/libavcodec.a" ] \
  || { echo "run scripts/macos/build_deps.sh build/deps first"; exit 1; }
[ -f game-hp5/files/default.xex ] || { echo "no game-hp5/files/default.xex (this Mac's USA disc, extracted)"; exit 1; }
CC="$(xcrun -f clang)"; CXX="$(xcrun -f clang++)"

# the recompiler, from the vendored sources (thirdparty/XenonRecomp = upstream + patches/xenonrecomp)
XR=build/kit-xenonrecomp
[ -f "$XR/build.ninja" ] || cmake -Wno-deprecated -S thirdparty/XenonRecomp -B "$XR" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER="$CC" -DCMAKE_CXX_COMPILER="$CXX" -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 -DCMAKE_OSX_ARCHITECTURES=arm64 \
  "-DCMAKE_C_FLAGS=-ffile-prefix-map=$ROOT=." "-DCMAKE_CXX_FLAGS=-include cstdlib -ffile-prefix-map=$ROOT=." >/dev/null
ninja -C "$XR" XenonRecomp >/dev/null
# the runtime (and, to link and test it here, the recompiled code of this Mac's disc)
[ -f build/kit/build.ninja ] || cmake -S . -B build/kit -G Ninja -DCMAKE_BUILD_TYPE=Release -DSB_GAME=hp5 \
  -DCMAKE_C_COMPILER="$CC" -DCMAKE_CXX_COMPILER="$CXX" -DCMAKE_PREFIX_PATH="$DEPS" -DFFMPEG_XMA="$DEPS/ffmpeg-xma" >/dev/null
ninja -C build/kit SpeedBreaker >/dev/null   # the CMake target; the program is runtime/hpootp

rm -rf "$OUT" && mkdir -p "$APP/Contents/MacOS"
# the kit: XenonRecomp, its config, the runtime's objects, the app without its program (tools/kit.py); our scripts
python3 -I tools/kit.py build/kit "$XR/XenonRecomp/XenonRecomp" "$KIT"
mkdir -p "$KIT/mac/icon" "$KIT/licenses"
cp mac/build_game.sh mac/assemble_app.sh mac/make_icon.sh mac/import_disc.py mac/xiso.py "$KIT/mac/"
cp mac/icon/xex_title_image.py mac/icon/squircle.swift "$KIT/mac/icon/"
swiftc -O -o "$KIT/mac/icon/squircle" mac/icon/squircle.swift -target arm64-apple-macos15.0 2>/dev/null || echo "note: no swiftc, squircle compiled at install"
# the installer
cp installer/install.sh "$APP/Contents/MacOS/installer" && chmod 755 "$APP/Contents/MacOS/installer"
cp installer/clt.sh installer/progress.js "$KIT/"
echo "$VERSION" > "$KIT/VERSION"
cat > "$APP/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>$NAME Installer</string>
  <key>CFBundleIdentifier</key><string>io.github.sanyokkua.hp5ootp.installer</string>
  <key>CFBundleExecutable</key><string>installer</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>$VERSION</string>
  <key>CFBundleVersion</key><string>$VERSION</string>
  <key>LSMinimumSystemVersion</key><string>15.0</string>
</dict></plist>
PLIST
# licences and notices
cp -R LICENSES/. "$KIT/licenses/"
cp -R "$DEPS/share/licenses/." "$KIT/licenses/"
cp COPYING NOTICE THIRD_PARTY_NOTICES.md "$KIT/"
echo "$NAME for Mac $VERSION ($(git rev-parse --short HEAD)): the source of everything in this kit is https://github.com/sanyokkua/hp5-ootp-x360-port/tree/v$VERSION (thirdparty/XenonRecomp = hedge-dev's XenonRecomp ddd128b with patches/xenonrecomp; runtime/ = SpeedBreaker by project(u) and contributors, by way of the NFS: ProStreet and Undercover ports; FFmpeg 7.1.1 with patches/ffmpeg, built by scripts/macos/build_deps.sh)" > "$KIT/SOURCE.txt"
codesign --force --sign - "$APP" >/dev/null 2>&1
# the DMG's other files
cp docs/dmg/read-me-first.txt "$STAGE/Read me first.txt"
cp THIRD_PARTY_NOTICES.md "$STAGE/Third-party notices.md"
ln -s /Applications "$STAGE/Applications"
hdiutil create -quiet -volname "$NAME" -srcfolder "$STAGE" -fs HFS+ -format UDZO "$DMG"
(cd "$OUT" && shasum -a 256 "$(basename "$DMG")" > "$(basename "$DMG").sha256")
tests/dmg_no_game_code.sh "$DMG"
echo "dmg: $DMG ($(du -h "$DMG" | cut -f1))"
# the LGPL source archive published next to it
tools/make_source_archive.sh
