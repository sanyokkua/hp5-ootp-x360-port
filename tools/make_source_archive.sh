#!/bin/bash
# The complete source of the LGPL code in the installer's kit, published next to each release's DMG (as the SpeedBreaker
# releases do): FFmpeg 7.1.1 as released + this project's patch + the build script with its configure options, and
# libmspack as XenonRecomp carries it. The rest of the kit's source (GPL-3.0-or-later and the permissive parts) is this
# repository at the release's tag.
#   tools/make_source_archive.sh  -> build/dmg/Harry-Potter-Order-of-the-Phoenix-<version>-third-party-source.tar.xz (+ .sha256)
# Needs FFmpeg's archive from scripts/macos/build_deps.sh (build/deps/downloads; downloaded and checked if missing).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"
VERSION="$(cat VERSION)"
NAME="Harry-Potter-Order-of-the-Phoenix-$VERSION-third-party-source"
OUT=build/dmg; STAGE="$OUT/src-stage"; DIR="$STAGE/$NAME"
FF=ffmpeg-7.1.1.tar.xz
FF_SHA=733984395e0dbbe5c046abda2dc49a5544e7e0e1e2366bba849222ae9e3a03b1   # scripts/macos/build_deps.sh's pin
FF_FILE=build/deps/downloads/$FF
if [ ! -f "$FF_FILE" ]; then
  mkdir -p build/deps/downloads
  curl -fsSL -o "$FF_FILE.part" "https://ffmpeg.org/releases/$FF" && mv "$FF_FILE.part" "$FF_FILE"
fi
echo "$FF_SHA  $FF_FILE" | shasum -a 256 -c - >/dev/null || { echo "make_source_archive: $FF_FILE isn't FFmpeg 7.1.1's archive"; exit 1; }
rm -rf "$STAGE" && mkdir -p "$DIR/ffmpeg" "$DIR/libmspack"
cp "$FF_FILE" patches/ffmpeg/*.patch scripts/build_ffmpeg_xma.sh "$DIR/ffmpeg/"
cp -R thirdparty/XenonRecomp/thirdparty/libmspack/. "$DIR/libmspack/"
cat > "$DIR/README.txt" <<TXT
Harry Potter and the Order of the Phoenix for Mac $VERSION - source code of the LGPL components
==============================================================================================

The installer's kit carries two LGPL libraries by others, linked into the game on the player's Mac.
Their complete source, as built:

ffmpeg/
  $FF      FFmpeg 7.1.1, the official release archive (LGPL-2.1-or-later), SHA-256 $FF_SHA
  *.patch                  the change made to it (applied with patch -p1), from SpeedBreaker
  build_ffmpeg_xma.sh      how the decoder-only static build (libavcodec.a, libavutil.a) is configured and built

libmspack/                 libmspack (LGPL-2.1), as XenonRecomp carries it; its LZX decoder (mspack/lzxd.c) is
                           compiled into the runtime and into XenonRecomp

The rest of the kit's source (GPL-3.0-or-later, and the permissive licences in THIRD_PARTY_NOTICES.md) is the
project's repository at the tag v$VERSION: https://github.com/sanyokkua/hp5-ootp-x360-port
TXT
# reproducible-ish: fixed owner and order
(cd "$STAGE" && COPYFILE_DISABLE=1 tar --uid 0 --gid 0 --uname root --gname wheel -cf - "$NAME" | xz -9 -T0 > "../$NAME.tar.xz")
rm -rf "$STAGE"
(cd "$OUT" && shasum -a 256 "$NAME.tar.xz" > "$NAME.tar.xz.sha256")
echo "source archive: $OUT/$NAME.tar.xz ($(du -h "$OUT/$NAME.tar.xz" | cut -f1))"
