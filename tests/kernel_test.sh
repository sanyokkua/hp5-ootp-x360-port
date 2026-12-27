#!/bin/bash
# Tests of the Xbox 360 kernel layer, with a made-up program instead of a game: kernel_test.sh <build dir>
set -e
D=$1; [ -n "$D" ] || { echo "usage: kernel_test.sh <build dir>"; exit 2; }
S=$(cd "$(dirname "$0")/.." && pwd); mkdir -p "$D"; D=$(cd "$D" && pwd)
cat > "$D/ppc_config.h" <<'C'
#pragma once
#define PPC_CONFIG_H_INCLUDED
#define PPC_IMAGE_BASE 0x82000000ull
#define PPC_IMAGE_SIZE 0x10000ull
#define PPC_CODE_BASE 0x82001000ull
#define PPC_CODE_SIZE 0x1000ull
C
cp "$S/tools/recomp/xenonrecomp/XenonUtils/ppc_context.h" "$D/ppc_context.h"
CC="clang++ -std=c++20 -O2 -g -mcpu=apple-m1 -mmacosx-version-min=15.0 -fno-strict-aliasing -Wall -Wextra -Wno-unused-parameter -Wno-ignored-qualifiers $CXXFLAGS"
I="-isystem $D -I$S/engine/x360 -I$S/engine/x360/cpu -isystem $S/tools/recomp/xenonrecomp/thirdparty/simde"
jobs=()
for f in "$S"/engine/x360/kernel/*.cpp "$S"/engine/x360/cpu/cpu.cpp "$S"/tests/kernel_test.cpp; do
  $CC $I -c "$f" -o "$D/$(basename "$f" .cpp).o" & jobs+=($!)
done
for j in "${jobs[@]}"; do wait "$j"; done
$CC "$D"/*.o -o "$D/kernel_test"
rm -rf "$D/data"; mkdir -p "$D/data/home"
export HOME="$D/data/home"
"$D/kernel_test" "$D/data" first
"$D/kernel_test" "$D/data" second   # after a restart: saves and settings are still there
rm -rf "$D/data"
