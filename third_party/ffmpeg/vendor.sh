#!/bin/bash
# For the kit's maintainers only: makes src/ again from an official FFmpeg release archive.
#   vendor.sh <ffmpeg-VERSION.tar.xz>
# Copies only the files the XMA1 decoder needs (as the compiler and linker report them), writes a fixed configuration for
# arm64 macOS and applies xma.patch. Players build src/ with build.sh; nothing is downloaded.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SHA=ca9648b3add91f598ae8fecdddc18d8e58adc210efff22fd14a3ed39664aa7da   # ffmpeg-9.0.3.tar.xz
[ $# = 1 ] || { sed -n 3p "$0" >&2; exit 2; }
echo "$SHA  $1" | shasum -a 256 -c - >/dev/null || { echo "vendor.sh: not the expected archive" >&2; exit 1; }
WORK="$(mktemp -d "${TMPDIR:-/tmp}/xma-vendor.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
tar -xf "$1" -C "$WORK"
SRC="$(echo "$WORK"/ffmpeg-*)"
cd "$SRC"
patch -p1 --no-backup-if-mismatch < "$HERE/xma.patch"
# In the source folder, so that the dependency lists hold relative paths.
./configure --cc=clang --arch=arm64 --disable-everything --disable-autodetect --disable-programs --disable-doc \
  --disable-avformat --disable-avdevice --disable-avfilter --disable-swscale --disable-swresample --disable-network \
  --disable-iconv --disable-debug --disable-asm --disable-runtime-cpudetect --enable-pthreads --enable-decoder=xma1 \
  --extra-cflags=-mmacosx-version-min=15.0 > "$WORK/log" 2>&1 || { tail -5 "$WORK/log" >&2; exit 1; }
make -j"$(sysctl -n hw.ncpu)" libavcodec/libavcodec.a libavutil/libavutil.a >> "$WORK/log" 2>&1 || { tail -5 "$WORK/log" >&2; exit 1; }
clang -c -O2 -mmacosx-version-min=15.0 -I. "$HERE/xma_library.c" -o "$WORK/library.o"
clang -dynamiclib -o "$WORK/x.dylib" -Wl,-map,"$WORK/map" "$WORK/library.o" libavcodec/libavcodec.a libavutil/libavutil.a
OBJECTS="$(sed -nE 's/^\[ *[0-9]+\] (lib[a-z]+)\/lib[a-z]+\.a(\[[0-9]+\])?\((.*)\)$/\1\/\3/p' "$WORK/map" | sort -u)"
rm -rf "$HERE/src"; mkdir -p "$HERE/src"
for o in $OBJECTS; do echo "${o%.o}.c"; done > "$HERE/src/files.txt"
{ cat "$HERE/src/files.txt"
  for o in $OBJECTS; do tr -s ' \\' '\n\n' < "${o%.o}.d" | sed 's|^src/||' | grep -E '^(lib|config|compat|\./)' || true; done
  clang -MM -I. "$HERE/xma_library.c" | tr -s ' \\' '\n\n' | grep -E '^(\./)?lib' ; } | sed 's|^\./||' | grep -E '\.(c|h|inc)$' | sort -u > "$WORK/list"
tar -cf - -T "$WORK/list" COPYING.LGPLv2.1 LICENSE.md CREDITS | tar -xf - -C "$HERE/src"
sed -i '' -E 's|^#define FFMPEG_CONFIGURATION .*|#define FFMPEG_CONFIGURATION "xma1 decoder only, see vendor.sh"|' "$HERE/src/config.h"
echo "$(wc -l < "$HERE/src/files.txt") sources, $(wc -l < "$WORK/list") files, $(du -sh "$HERE/src" | cut -f1)"
