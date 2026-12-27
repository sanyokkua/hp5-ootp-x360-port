#!/bin/bash
# Builds XenonRecomp and xexdump with the Command Line Tools' clang.   build_recompiler.sh <out folder>
# SPDX-License-Identifier: MIT
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; src="$here/xenonrecomp"; tp="$src/thirdparty"
out="${1:?usage: build_recompiler.sh <out folder>}"; mkdir -p "$out/obj"; out="$(cd "$out" && pwd)"
newest="$(ls -t "$src"/Xenon*/*.h | head -1)"
inc=(-I"$src/XenonUtils" -I"$src/XenonAnalyse" -I"$src/XenonRecomp" -I"$tp/disasm" -I"$tp/fmt/include" -I"$tp/simde"
     -I"$tp/libmspack/libmspack/mspack" -I"$tp/tiny-AES-c" -I"$tp/TinySHA1" -I"$tp/tomlplusplus/include" -I"$tp/xxHash")
flags=(-O2 -w -arch arm64 -mmacosx-version-min=15.0)
one() {   # one source file to one object
    local o; o="$out/obj/$(basename "$1").o"
    [ "$o" -nt "$1" ] && [ "$o" -nt "$newest" ] && return 0
    case "$1" in */XenonRecomp/XenonRecomp/*|*/xenonrecomp/XenonRecomp/*) clang++ -std=c++20 -include pch.h "${flags[@]}" "${inc[@]}" -c "$1" -o "$o" ;;
                 *.c) clang "${flags[@]}" "${inc[@]}" -c "$1" -o "$o" ;;
                 *) clang++ -std=c++20 "${flags[@]}" "${inc[@]}" -c "$1" -o "$o" ;; esac
}
files=("$src"/XenonUtils/*.cpp "$src"/XenonAnalyse/function.cpp "$src"/XenonRecomp/{main,recompiler,recompiler_config,test_recompiler}.cpp
       "$tp"/disasm/{disasm,ppc-dis}.c "$tp"/fmt/src/format.cc "$tp"/libmspack/libmspack/mspack/lzxd.c "$tp"/tiny-AES-c/aes.c
       "$tp"/xxHash/xxhash.c "$here"/xexdump.cpp)
pids=(); for f in "${files[@]}"; do one "$f" & pids+=($!); done
for p in "${pids[@]}"; do wait "$p"; done
cd "$out/obj"
common=(disasm.cpp.o xex.cpp.o image.cpp.o xdbf_wrapper.cpp.o xex_patcher.cpp.o memory_mapped_file.cpp.o disasm.c.o ppc-dis.c.o lzxd.c.o aes.c.o)
clang++ "${flags[@]}" main.cpp.o recompiler.cpp.o recompiler_config.cpp.o test_recompiler.cpp.o function.cpp.o format.cc.o xxhash.c.o "${common[@]}" -o ../XenonRecomp
clang++ "${flags[@]}" xexdump.cpp.o "${common[@]}" -o ../xexdump
