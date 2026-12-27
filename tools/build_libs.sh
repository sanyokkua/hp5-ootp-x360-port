#!/bin/bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
# The libraries every Xbox 360 port links, for macOS 15 and later: SDL3 (tools/build_deps.sh; needs cmake and ninja) and libxma, the
# sound decoder (third_party/ffmpeg).   tools/build_libs.sh [folder]      default build/deps; what is there and current is kept
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
mkdir -p "${1:-$ROOT/build/deps}/lib"; DEPS="$(cd "${1:-$ROOT/build/deps}" && pwd)"
[ -f "$DEPS/lib/libSDL3.0.dylib" ] || "$ROOT/tools/build_deps.sh" --sdl3-only "$DEPS"
XMA="$ROOT/third_party/ffmpeg"
if [ ! -f "$DEPS/lib/libxma.dylib" ] || [ -n "$(find "$XMA" -newer "$DEPS/lib/libxma.dylib" -type f | head -1)" ]; then
  "$XMA/build.sh" "$DEPS/lib"
fi
