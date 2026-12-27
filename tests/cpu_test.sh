#!/bin/bash
# SPDX-License-Identifier: MIT
# Tests of the CPU layer.   cpu_test.sh <build folder>
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; root="$(dirname "$here")"; out="${1:?usage: cpu_test.sh <build folder>}"; mkdir -p "$out/config"
xr="$root/tools/recomp/xenonrecomp"
printf '#pragma once\n#define PPC_CONFIG_H_INCLUDED\n#define PPC_IMAGE_BASE 0x82000000ull\n#define PPC_IMAGE_SIZE 0x10000ull\n#define PPC_CODE_BASE 0x82000000ull\n#define PPC_CODE_SIZE 0x1000ull\n' > "$out/config/ppc_config.h"
flags=(-std=c++20 -O2 -mcpu=apple-m1 -mmacosx-version-min=15.0 -fno-strict-aliasing -ffp-contract=off -w -I"$out/config"
       -I"$root/engine/x360/cpu" -I"$xr/XenonUtils" -I"$xr/thirdparty/simde")
clang++ "${flags[@]}" "$here/cpu_ops_test.cpp" -o "$out/cpu_ops_test" & p1=$!
clang++ "${flags[@]}" "$here/cpu_fault_test.cpp" "$root/engine/x360/cpu/cpu.cpp" "$root/engine/x360/kernel/memory.cpp" -o "$out/cpu_fault_test" & p2=$!
wait $p1; wait $p2
"$out/cpu_ops_test"; "$out/cpu_fault_test"
