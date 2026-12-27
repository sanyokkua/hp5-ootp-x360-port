#!/bin/bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
# games/hp5/tests/test.sh [work folder]
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; WORK="${1:-$HERE/../../../build/game-test}"; mkdir -p "$WORK"
xcrun clang++ -std=c++20 -Wall -Wextra "$HERE/picture_step_test.cpp" -o "$WORK/picture_step_test" && "$WORK/picture_step_test"
