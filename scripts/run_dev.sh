#!/bin/sh
# run_dev.sh <scratch-home> [seconds]: run the dev build on game-hp5/files with a throwaway HOME.
# SAVE_FROM=<dir>: copy a save folder (a player folder's save/, from an earlier run) into the fresh HOME first,
# to test "Continue adventure". KEEP_HOME=1: keep the HOME as it is (no wipe) for a second run on the same data.
H=$1; S=${2:-60}
[ "${KEEP_HOME:-0}" = 1 ] || rm -rf "$H"
mkdir -p "$H"
if [ -n "$SAVE_FROM" ]; then
  P="$H/Library/Application Support/Harry Potter and the Order of the Phoenix"
  mkdir -p "$P" && rm -rf "$P/save" && cp -R "$SAVE_FROM" "$P/save"
fi
HOME="$H" NFSMW_GAME_DIR="$PWD/game-hp5/files" NFSMW_STUB_CONTINUE=${NFSMW_STUB_CONTINUE:-1} \
  timeout "$S" build/hp5/runtime/SpeedBreaker > "$H/stdout.log" 2>&1
echo "exit $?" >> "$H/stdout.log"
