#!/bin/bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
# Runs the developer's build (tools/build.sh) with a player folder of its own: saves, settings, caches and logs are in PLAYER_DIR
# (default <BUILD_DIR>/player), never the installed game's.   tools/play.sh [<game id>]     GAME_DIR, BUILD_DIR: as in tools/build.sh
# Other variables pass through. The log goes to the terminal; without one, to PLAYER_DIR/logs.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ID="${1:-$(cd "$ROOT/games" && ls -d */ | tr -d /)}"
GAME_DIR="${GAME_DIR:-$ROOT/game/$ID}" BUILD_DIR="${BUILD_DIR:-$ROOT/build/release/$ID}"
PLAYER_DIR="${PLAYER_DIR:-$BUILD_DIR/player}"
PREFIX="$(/usr/bin/python3 -IB -c 'import json,sys; print(json.load(open(sys.argv[1]))["prefix"])' "$ROOT/games/$ID/game.json")"
mkdir -p "$PLAYER_DIR/home"
exec env "HOME=$PLAYER_DIR/home" "${PREFIX}_PLAYER_DIR=$PLAYER_DIR" "X360_GAME_DIR=$GAME_DIR" "X360_IMAGE_DIR=$BUILD_DIR/dump" "$BUILD_DIR/$ID"
