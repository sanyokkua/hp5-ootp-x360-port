#!/bin/bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
# The players' DMG holds no game code and no game data: mounts it read-only and runs tests/no_game_code.py on it.
#   tests/dmg_no_game_code.sh <dmg> <disc> <BUILD_DIR> [<disc> <BUILD_DIR>]...
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
[ $# -ge 3 ] && [ -f "$1" ] || { echo "usage: $0 <dmg> <disc> <BUILD_DIR>..." >&2; exit 2; }
DMG="$1"; shift
MNT="$(mktemp -d "${TMPDIR:-/tmp}/portdmg.XXXXXX")"
hdiutil attach -quiet -nobrowse -readonly -mountpoint "$MNT" "$DMG" || { rmdir "$MNT"; echo "could not mount $DMG" >&2; exit 2; }
trap 'hdiutil detach -quiet "$MNT"; rmdir "$MNT"' EXIT
/usr/bin/python3 -IB "$ROOT/tests/no_game_code.py" "$MNT" "$@"
