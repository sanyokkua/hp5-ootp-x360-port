#!/bin/bash
# SPDX-License-Identifier: MIT
# Tests of the recompiler's output for single instructions.   recompiler_test.sh <build folder>
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; recomp="$(dirname "$here")/tools/recomp"; out="${1:?usage: recompiler_test.sh <build folder>}"
bash "$recomp/build_recompiler.sh" "$out"
src="$recomp/xenonrecomp"; tp="$src/thirdparty"; cd "$out/obj"
clang++ -std=c++20 -O1 -w -arch arm64 -mmacosx-version-min=15.0 -include "$src/XenonRecomp/pch.h" -I"$src/XenonUtils" -I"$src/XenonAnalyse" \
  -I"$src/XenonRecomp" -I"$tp/disasm" -I"$tp/fmt/include" -I"$tp/simde" -I"$tp/tomlplusplus/include" -I"$tp/xxHash" "$here/recompiler_test.cpp" \
  recompiler.cpp.o recompiler_config.cpp.o function.cpp.o format.cc.o xxhash.c.o disasm.cpp.o xex.cpp.o image.cpp.o xdbf_wrapper.cpp.o \
  xex_patcher.cpp.o memory_mapped_file.cpp.o disasm.c.o ppc-dis.c.o lzxd.c.o aes.c.o -o ../recompiler_test
../recompiler_test
