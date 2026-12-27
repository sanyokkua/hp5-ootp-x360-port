#!/bin/bash
# Builds libxma.dylib (FFmpeg's XMA decoder, LGPL 2.1 or later) from src/:   build.sh <output folder>
# To use a changed FFmpeg, change src/, run this again and put the new libxma.dylib in place of the app's.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
[ $# = 1 ] || { sed -n 2p "$0" >&2; exit 2; }
mkdir -p "$1"; OUT="$(cd "$1" && pwd)"
OBJ="$(mktemp -d "${TMPDIR:-/tmp}/xma-build.XXXXXX")"
trap 'rm -rf "$OBJ"' EXIT
FLAGS=(-arch arm64 -mmacosx-version-min=15.0 -O3 -fno-math-errno -fno-signed-zeros -std=c17 -fvisibility=hidden -w
       -D_ISOC11_SOURCE -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE -DHAVE_AV_CONFIG_H -DBUILDING_avcodec -DBUILDING_avutil -I"$HERE/src"
       "-ffile-prefix-map=$HERE/=")      # its checks name their source file: without this Mac's folders
export HERE OBJ
compile() { clang "${@:2}" -c "$HERE/src/$1" -o "$OBJ/$(echo "$1" | tr / _).o"; }
export -f compile
xargs -P "$(sysctl -n hw.ncpu)" -I{} bash -c 'compile "$@"' _ {} "${FLAGS[@]}" < "$HERE/src/files.txt"
clang -arch arm64 -mmacosx-version-min=15.0 -O2 -std=c17 -Wall -I"$HERE/src" -c "$HERE/xma_library.c" -o "$OBJ/xma_library.o"
printf '_xma_library_%s\n' open close flush decode > "$OBJ/exports"
clang -arch arm64 -mmacosx-version-min=15.0 -dynamiclib -install_name @rpath/libxma.dylib -o "$OUT/libxma.dylib" "$OBJ"/*.o \
  -Wl,-exported_symbols_list,"$OBJ/exports" -Wl,-dead_strip -Wl,-x -Wl,-headerpad_max_install_names
