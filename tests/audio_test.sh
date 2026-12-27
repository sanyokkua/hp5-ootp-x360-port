#!/bin/bash
# Sound test:   audio_test.sh <build folder> [folder of .xma streams]
#   SDL3_DIR=<folder with include/SDL3 and lib/libSDL3.0.dylib>: a finished SDL3 (else build_deps.sh makes one)
#   NO_DEVICE=1: leave the Mac's sound device alone (it is opened at volume 0)
# The streams come from the tester's own game (tests/xma_streams.py takes them out); without them the decoder is not tested.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; KIT="$HERE/.."
[ $# -ge 1 ] || { sed -n 2p "$0" >&2; exit 2; }
mkdir -p "$1"; OUT="$(cd "$1" && pwd)"
SDL="${SDL3_DIR:-$OUT/deps}"
[ -f "$SDL/lib/libSDL3.0.dylib" ] || {
  TOOL="$KIT/tools/build_deps.sh"; [ -f "$TOOL" ] || TOOL="$KIT/../common/tools/build_deps.sh"      # a port, or the kit
  "$TOOL" --sdl3-only "$SDL"
}
"$KIT/third_party/ffmpeg/build.sh" "$OUT"
cat > "$OUT/ppc_config.h" <<'C'
#pragma once
#define PPC_CONFIG_H_INCLUDED
#define PPC_IMAGE_BASE 0x82000000ull
#define PPC_IMAGE_SIZE 0x1000ull
#define PPC_CODE_BASE 0x82000000ull
#define PPC_CODE_SIZE 0x1000ull
C
RECOMP="$KIT/tools/recomp/xenonrecomp"
clang++ -std=c++20 -O2 -g -Wall -Wextra -Wno-unused-parameter -arch arm64 -mmacosx-version-min=15.0 -DSIMDE_ENABLE_NATIVE_ALIASES ${EXTRA_FLAGS:-} \
  -I"$OUT" -I"$KIT/engine/x360" -I"$KIT/third_party/ffmpeg" -isystem "$SDL/include" -isystem "$RECOMP/XenonUtils" -isystem "$RECOMP/thirdparty/simde" \
  "$HERE/audio_test.cpp" "$KIT"/engine/x360/audio/*.cpp -o "$OUT/audio_test" \
  "$OUT/libxma.dylib" "$SDL/lib/libSDL3.0.dylib" -Wl,-rpath,"$OUT" -Wl,-rpath,"$SDL/lib"
"$OUT/audio_test" "${@:2}"
