#!/bin/bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
# Builds a game from the player's own disc, with Apple's Command Line Tools only. The installer's kit and a repository have the same
# folders (mac/, engine/, overlay/, tools/recomp/, games/<id>/), so this one script serves both (tools/build.sh is the developer's).
#   build_game.sh translate <id> <game folder> <work>              default.xex to C++: <work>/gen; <work>/dump: image.bin, xex_header.bin
#   build_game.sh compile <id> <include> <libs> <work> <out>       with SDL3's headers and library; <out>: the program
# It prints `PROGRESS <0-100> <text>` lines, and on failure one `ERROR <message>` line, exit 1. What is newer than its source is kept:
# a run again goes on. X360_BUILD_JOBS=<n>: compilers at a time. X360_RUNTIME=<folder>: see game.mk.
set -euo pipefail
SRC="$(cd "$(dirname "$0")/.." && pwd)"
PY=(/usr/bin/python3 -IB)
die() { echo "ERROR $1"; exit 1; }
usage() { sed -n '6,7p' "$0" >&2; exit 2; }
[ $# -ge 4 ] || usage
MODE="$1" GAME="$2"
[ -f "$SRC/games/$GAME/game.json" ] || die "This installer does not know the game $GAME."

link() { [ "$(readlink "$2" 2>/dev/null)" = "$1" ] || { rm -rf "$2" && ln -s "$1" "$2"; }; }     # <to> <name in the work folder>
whole() { (cd "$1" && pwd); }

translate() {      # <game folder> <work>
  local game hints=()
  game="$(whole "$1")"
  mkdir -p "$2" && cd "$2"
  mkdir -p gen dump
  link "$SRC" src; link "$game" disc
  echo "PROGRESS 0 Building the translator"
  bash src/tools/recomp/build_recompiler.sh tools >&2 || die "The translator could not be built."
  echo "PROGRESS 20 Reading the game's program"
  tools/xexdump disc/default.xex dump >&2 || die "The game's program could not be read."
  "${PY[@]}" "$SRC/mac/make_program.py" disc/default.xex dump gen >&2 || die "The game's program could not be read."
  echo "PROGRESS 30 Finding the program's functions"
  [ ! -f "src/games/$GAME/hints.json" ] || hints=(--hints "src/games/$GAME/hints.json")
  "${PY[@]}" "$SRC/tools/recomp/analyse.py" dump dump ${hints[@]+"${hints[@]}"} >&2 || die "The game's program could not be analysed."
  echo "PROGRESS 60 Translating the game's program to C++"
  { printf '[main]\nfile_path = "disc/default.xex"\nout_directory_path = "gen"\nswitch_table_file_path = "dump/tables.toml"\nfunctions_are_complete = true\n'
    cat dump/functions.toml "src/games/$GAME/recomp.toml"; } > recomp.toml       # the game's last: it may end in tables
  tools/XenonRecomp recomp.toml src/tools/recomp/xenonrecomp/XenonUtils/ppc_context.h > translate.log 2>&1 || {
    tail -20 translate.log >&2; die "The game's program could not be translated."; }
  grep -v '^Recompiling' translate.log | sort | uniq -c | sort -rn | head -20 >&2 || true
  ! grep -q '^Unrecognized instruction' translate.log || die "The translator does not know an instruction of the game's program (translate.log)."
  [ -s gen/ppc_func_mapping.cpp ] || die "The game's program could not be translated."
  touch gen/.done
  echo "PROGRESS 100 Translated"
}

compile() {        # <include> <libs> <work> <out>
  local include libs work out sdk cxx jobs total made pid libraries
  include="$(whole "$1")" libs="$(whole "$2")" work="$3"
  mkdir -p "$(dirname "$4")" "$work"
  out="$(whole "$(dirname "$4")")/$(basename "$4")"
  cd "$work"
  [ -n "${X360_RUNTIME:-}" ] || [ -f gen/.done ] || die "The game's program has not been translated."
  mkdir -p obj/font
  link "$SRC" src; link "$include" include; link "$libs" libs
  cxx="$(xcrun -f clang++)" && sdk="$(xcrun --sdk macosx --show-sdk-path)" || die "Apple's Command Line Tools are missing."
  jobs="${X360_BUILD_JOBS:-$(/usr/sbin/sysctl -n hw.perflevel0.physicalcpu 2>/dev/null || /usr/sbin/sysctl -n hw.ncpu)}"
  # the menu's font, compiled in
  [ obj/font/overlay_font.inc -nt src/overlay/fonts/Roboto-Medium.ttf ] ||
    /usr/bin/xxd -i < src/overlay/fonts/Roboto-Medium.ttf > obj/font/overlay_font.inc || die "The settings menu's font could not be read."
  printf "'%s'\n" -isysroot "$sdk" -arch arm64 -mmacosx-version-min=15.0 -std=c++20 -O2 -w -DNDEBUG \
    "-DOVERLAY_PREFIX=\"$("${PY[@]}" -c 'import json,sys; print(json.load(open(sys.argv[1]))["prefix"])' "$SRC/games/$GAME/game.json")\"" \
    "-DOVERLAY_PORT_VERSION=\"$(head -1 "$SRC/VERSION")\"" \
    -Igen -Isrc/engine/x360 -Isrc/engine/x360/cpu -Isrc/tools/recomp/xenonrecomp/thirdparty/simde -Isrc/overlay \
    -Isrc/overlay/third_party/imgui -Isrc/overlay/third_party/imgui/backends -Iobj/font -Iinclude > flags.new
  if cmp -s flags.new flags.txt; then rm flags.new; else mv flags.new flags.txt; fi
  libraries="$("${PY[@]}" -c 'import json,sys; print(" ".join(json.load(open(sys.argv[1]))["frameworks"]))' "$SRC/games/$GAME/game.json")"
  [ -z "${X360_RUNTIME:-}" ] || libraries=libSDL3.0.dylib        # a stand-in decodes no sound
  local make=(/usr/bin/make -rR -f src/mac/game.mk "CXX=$cxx" "GAME=$GAME" "LIBRARIES=$libraries" ${X360_RUNTIME:+"RUNTIME=$X360_RUNTIME"})
  total="$("${make[@]}" -s count)" || die "The list of what to compile could not be made."
  nice -n 10 "${make[@]}" -j "$jobs" game > compile.log 2>&1 &
  pid=$!
  trap 'kill $pid 2>/dev/null; exit 143' TERM INT
  while kill -0 $pid 2>/dev/null; do
    made=$(find obj -name '*.o' | wc -l | tr -d ' ')
    [ "$made" -le "$total" ] || made=$total
    echo "PROGRESS $((99 * made / total)) Compiling: $made of $total"
    sleep 2
  done
  wait $pid || { grep -E 'error|Error|Undefined|"_' compile.log | head -40 >&2; die "Compiling the game failed (the log has the compiler's message)."; }
  trap - TERM INT
  cp -c game "$out.part" 2>/dev/null || cp game "$out.part"
  mv "$out.part" "$out"
  echo "PROGRESS 100 Built"
}

case "$MODE $#" in
  "translate 4") translate "$3" "$4" ;;
  "compile 6") compile "$3" "$4" "$5" "$6" ;;
  *) usage ;;
esac
