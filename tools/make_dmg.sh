#!/bin/bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
# The players' DMG: "<name> - Installer <version>.app" (the porting kit's SwiftUI installer) with its kit (tools/pack_kit.sh): sources and SDL3, no
# game code, no game data. The installer builds the game on the player's Mac from their own disc. tests/dmg_no_game_code.sh checks it.
#   tools/make_dmg.sh <disc> <BUILD_DIR> [<disc> <BUILD_DIR>]...    -> build/dmg/<Title-with-dashes>-<version>.dmg (+ .sha256)
# For each ready game its disc (image or folder) and the folder tools/build.sh built it in: the check compares the DMG with both.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"
[ $# -ge 2 ] && [ $(($# % 2)) = 0 ] || { sed -n '6,7p' "$0"; exit 2; }
json() { /usr/bin/python3 -IB -c 'import json,sys; print(json.load(open(sys.argv[1]))[sys.argv[2]])' installer/installer.json "$1"; }
NAME="$(json title)" VERSION="$(cat VERSION)"
[ "$(json version)" = "$VERSION" ] || { echo "installer/installer.json and VERSION differ: make them the same"; exit 1; }
[ -z "$(git status --porcelain)" ] || { echo "uncommitted changes: commit them first"; exit 1; }
/usr/bin/python3 -IB tools/kit_check.py || exit 1           # the shared code is the porting kit's (kit.lock)
OUT="$ROOT/build/dmg"; STAGE="$OUT/stage"; KIT="$OUT/kit"; DASHED="${NAME// /-}"; DMG="$OUT/${DASHED//\'/}-$VERSION.dmg"
rm -rf "$OUT"; mkdir -p "$STAGE"
tools/pack_kit.sh "$KIT"
echo "$NAME for Mac $VERSION ($(git rev-parse --short HEAD)): the source of everything in this kit is $(json source)/tree/v$VERSION" > "$KIT/SOURCE.txt"
installer/build_installer.sh "$STAGE" --config "$ROOT/installer/installer.json" --changelog "$ROOT/CHANGELOG.md" --kit "$KIT"
installer/dmg/pack_dmg.sh "$STAGE" "$DMG"      # adds the read-me, the news and the credits, then packs
tests/dmg_no_game_code.sh "$DMG" "$@"
echo "dmg: $DMG ($(du -h "$DMG" | cut -f1))"
