#!/bin/bash
# SPDX-License-Identifier: MIT
# Shader translator tests on the GPU: shader_test.sh <build dir> [microcode files to translate and compile]
set -e
build=${1:?build directory}; shift
tests=$(cd "$(dirname "$0")" && pwd)
gpu=$tests/../engine/x360/gpu
mkdir -p "$build"
for tool in shader_test shader_compile; do
    clang++ -std=c++20 -O1 -g -fobjc-arc -Wall -Wextra -mmacosx-version-min=15.0 -I"$gpu" "$tests/$tool.mm" "$gpu/ucode.cpp" "$gpu/shader_msl.cpp" "$gpu/disc_shaders.cpp" \
        -framework Metal -framework Foundation -framework CoreGraphics -o "$build/$tool"
done
"$build/shader_test"
[ $# -eq 0 ] || "$build/shader_compile" "$@"
