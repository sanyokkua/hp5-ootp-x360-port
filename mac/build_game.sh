#!/bin/bash
# Builds the game's program on the player's Mac from their own default.xex (the installer carries no recompiled game
# code; Apple's Command Line Tools only, no Homebrew):
#   mac/build_game.sh <kit> <game dir> <frameworks dir> <work dir> <out binary> [progress file]
# kit (tools/kit.py): bin/XenonRecomp, recomp/ (config + ppc.sha256), include/, lib/ (runtime objects, static libraries,
# link.txt, cflags.txt). frameworks: the app's Contents/Frameworks (SDL3, Vulkan loader, glslang, SPIRV-Tools).
# Steps: XenonRecomp default.xex -> ppc-hp5/*.cpp, checked against ppc.sha256; compile on the performance cores into
# libNfsmwRecompLib.a; link with the runtime. Progress lines "N text" (N = 10..92) go to the progress file.
# HP5_BUILD_JOBS=<n> sets the compile jobs. Adapted from the NFSU2 port's mac/build_game.sh (from NFSU2Deadware's, MIT).
set -uo pipefail
KIT=$1 GAME=$2 FW=$3 WORK=$4 OUT=$5 PROG="${6:-/dev/null}"
mkdir -p "$WORK" "$(dirname "$OUT")"
abs() { (cd "$(dirname "$1")" && echo "$(pwd -P)/$(basename "$1")"); }
KIT="$(abs "$KIT")" GAME="$(abs "$GAME")" FW="$(abs "$FW")" WORK="$(abs "$WORK")" OUT="$(abs "$OUT")"
report() { echo "$1 $2" >> "$PROG"; echo "build_game: [$1%] [${SECONDS} s] $2"; }
die() { echo "build_game: ERROR $1" >&2; exit 1; }
CC="$(xcrun -f clang++)" || die "no clang (Command Line Tools)"
SDK="$(xcrun --show-sdk-path 2>/dev/null)"
[[ -d "$SDK" ]] || die "no macOS SDK in the Command Line Tools (xcrun --show-sdk-path)"
[[ -f "$GAME/default.xex" ]] || die "no default.xex in $GAME"
echo "build_game: $("$CC" --version | head -1), SDK $SDK"
PPC="$WORK/ppc-hp5"

# 1. recompile (XenonRecomp's paths are relative to its config: the work dir mirrors the repository's layout)
if [[ ! -f "$PPC/.done" ]]; then
  report 10 "Translating the game's program (default.xex) to C++"
  rm -rf "$WORK/config" "$WORK/game-hp5" "$PPC"
  mkdir -p "$WORK/config/hp5" "$WORK/game-hp5/files" "$PPC"
  cp "$KIT"/recomp/config/hp5/*.toml "$WORK/config/hp5/"
  ln -s "$GAME/default.xex" "$WORK/game-hp5/files/default.xex"
  "$KIT/bin/XenonRecomp" "$WORK/config/hp5/hp5.toml" "$KIT/recomp/ppc_context.h" > "$WORK/recomp.log" 2>&1 \
    || die "XenonRecomp failed: $(tail -2 "$WORK/recomp.log")"
  # the same code the release was tested with, file by file
  (cd "$PPC" && /usr/bin/shasum -a 256 -s -c "$KIT/recomp/ppc.sha256") \
    || die "the recompiled code differs from the tested one: $( (cd "$PPC" && /usr/bin/shasum -a 256 -c "$KIT/recomp/ppc.sha256" 2>&1) | grep -v ': OK$' | head -3)"
  [[ "$(ls "$PPC" | wc -l | tr -d ' ')" == "$(wc -l < "$KIT/recomp/ppc.sha256" | tr -d ' ')" ]] || die "XenonRecomp made other files than expected"
  touch "$PPC/.done"
fi

# 2. compile (objects newer than their source are kept)
mkdir -p "$WORK/obj"
srcs=("$PPC"/*.cpp); n=${#srcs[@]}
(( n > 1 )) || die "no recompiled code"
jobs=${HP5_BUILD_JOBS:-$(/usr/sbin/sysctl -n hw.perflevel0.physicalcpu 2>/dev/null || /usr/sbin/sysctl -n hw.ncpu)}
{ printf '"%s"\n' -isysroot "$SDK"; sed -e "s#@KIT@#$KIT#g" -e "s#@PPC@#$PPC#g" -e 's/.*/"&"/' "$KIT/lib/cflags.txt"; } > "$WORK/flags.rsp"
export CC WORK
done_n() { find "$WORK/obj" -name '*.o' | wc -l | tr -d ' '; }
: > "$WORK/compile.log"
printf '%s\0' "${srcs[@]}" | xargs -0 -P "$jobs" -n 1 bash -c '
  s="$1"; o="$WORK/obj/$(basename "${s%.cpp}").o"
  [[ -f "$o" && "$o" -nt "$s" ]] && exit 0
  nice -n 10 "$CC" @"$WORK/flags.rsp" -c "$s" -o "$o.tmp" 2>>"$WORK/compile.log" && mv "$o.tmp" "$o"' _ &
cpid=$!
while kill -0 $cpid 2>/dev/null; do
  report $((15 + 70 * $(done_n) / n)) "Compiling the game: $(done_n) of $n files ($jobs at a time)"
  sleep 2
done
wait $cpid
(( $(done_n) == n )) || die "compile failed: $(grep -m2 error "$WORK/compile.log")"

# 3. archive and link (as the CMake build: the runtime's own functions replace recompiled ones by name)
report 88 "Linking the game"
rm -f "$PPC/libNfsmwRecompLib.a"
/usr/bin/libtool -static -o "$PPC/libNfsmwRecompLib.a" "$WORK"/obj/*.o > "$WORK/link.log" 2>&1 || die "libtool failed: $(tail -2 "$WORK/link.log")"
FWA="$(cd "$FW" && pwd)"
args=(); while IFS= read -r l; do l="${l//@KIT@/$KIT}"; l="${l//@PPC@/$PPC}"; args+=("${l//@FW@/$FWA}"); done < "$KIT/lib/link.txt"
"$CC" -isysroot "$SDK" -arch arm64 -mmacosx-version-min=15.0 -Wl,-search_paths_first -Wl,-headerpad_max_install_names \
  -Wl,-rpath,@executable_path/../Frameworks -o "$OUT.tmp" "${args[@]}" >> "$WORK/link.log" 2>&1 \
  || die "link failed: $(grep -m2 -i error "$WORK/link.log")"
mv "$OUT.tmp" "$OUT"
echo "build_game: $OUT"
