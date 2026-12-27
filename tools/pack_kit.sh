#!/bin/bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
# The installer's kit folder: what the player's Mac needs to build the ready games, as sources, in the repository's own places.
#   tools/pack_kit.sh <new folder>       DEPS_DIR: the libraries' folder (default build/deps; tools/build_libs.sh fills it).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
KIT="${1:?usage: tools/pack_kit.sh <new folder>}"; DEPS="${DEPS_DIR:-$ROOT/build/deps}"
[ ! -e "$KIT" ] || { echo "$KIT is there already"; exit 1; }
"$ROOT/tools/build_libs.sh" "$DEPS"
mkdir -p "$KIT"/{bin,engine,tools,libs,include,licenses}; KIT="$(cd "$KIT" && pwd)"; cd "$ROOT"
cp installer/probe.py "$KIT/bin/probe"
cp installer/install_steps.sh "$KIT/bin/install_steps.sh"
chmod 755 "$KIT/bin/probe" "$KIT/bin/install_steps.sh"
skip=(--exclude __pycache__ --exclude .DS_Store --exclude tests)
rsync -a "${skip[@]}" engine/x360 "$KIT/engine/"
rsync -a "${skip[@]}" tools/recomp "$KIT/tools/"
rsync -a "${skip[@]}" --exclude vulkan --exclude 'imgui_impl_vulkan.*' overlay mac games third_party "$KIT/"
swiftc -O -o "$KIT/mac/icon/squircle" mac/icon/squircle.swift -target arm64-apple-macos15.0 2>/dev/null ||
  echo "note: no swiftc here, so the icon shape is compiled on the player's Mac"
rsync -a "$DEPS/include/SDL3" "$KIT/include/"
/usr/bin/python3 -IB - "$ROOT" <<'PY' | sort -u | while IFS= read -r lib; do cp "$DEPS/lib/$lib" "$KIT/libs/"; done
import glob, json, sys
for path in glob.glob(sys.argv[1] + "/games/*/game.json"):
    print("\n".join(json.load(open(path))["frameworks"]))
PY
cp -R LICENSES/. "$KIT/licenses/"
cp -R "$DEPS/share/licenses/." "$KIT/licenses/"
cp VERSION LICENSE NOTICE THIRD_PARTY_NOTICES.md "$KIT/"
