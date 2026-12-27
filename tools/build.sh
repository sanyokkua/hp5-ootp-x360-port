#!/bin/bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
# The developer's build of one game, as the player's Mac makes it (mac/build_game.sh).   tools/build.sh [<game id>]
# The id may be left out when the repository has one game. Folders, by environment:
#   GAME_DIR    the disc's files, only read (default game/<id>; mac/copy_disc.py --game <id> <image> game/<id> fills it)
#   BUILD_DIR   everything made (default build/release/<id>); the program is <BUILD_DIR>/<id>
#   DEPS_DIR    the libraries (default build/deps; tools/build_libs.sh fills it)
# The program is translated again when tools/recomp or the game's recomp.toml or hints.json changed since, or with TRANSLATE=1.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ID="${1:-$(cd "$ROOT/games" && ls -d */ | tr -d /)}"
[ -f "$ROOT/games/$ID/game.json" ] || { sed -n '4,9p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
GAME_DIR="${GAME_DIR:-$ROOT/game/$ID}" BUILD_DIR="${BUILD_DIR:-$ROOT/build/release/$ID}" DEPS_DIR="${DEPS_DIR:-$ROOT/build/deps}"
[ -f "$GAME_DIR/default.xex" ] || { echo "no default.xex in $GAME_DIR (GAME_DIR)"; exit 1; }
"$ROOT/tools/build_libs.sh" "$DEPS_DIR"
done="$BUILD_DIR/gen/.done"
if [ -n "${TRANSLATE:-}" ] || [ ! -f "$done" ] ||
   [ -n "$(find "$ROOT/tools/recomp" "$ROOT/games/$ID"/recomp.toml "$ROOT/games/$ID"/hints.json "$ROOT/mac/make_program.py" -type f -newer "$done" 2>/dev/null | head -1)" ]; then
  "$ROOT/mac/build_game.sh" translate "$ID" "$GAME_DIR" "$BUILD_DIR"
fi
"$ROOT/mac/build_game.sh" compile "$ID" "$DEPS_DIR/include" "$DEPS_DIR/lib" "$BUILD_DIR" "$BUILD_DIR/$ID"
install_name_tool -add_rpath "$(cd "$DEPS_DIR/lib" && pwd)" "$BUILD_DIR/$ID" 2>/dev/null
codesign --force --sign - "$BUILD_DIR/$ID" 2>/dev/null
echo "built: $BUILD_DIR/$ID"
