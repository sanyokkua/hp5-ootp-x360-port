#!/bin/sh
# run_dev.sh <scratch-home> [seconds]: run the dev build on game-hp5/files with a throwaway HOME.
H=$1; S=${2:-60}; rm -rf "$H"; mkdir -p "$H"
HOME="$H" NFSMW_GAME_DIR="$PWD/game-hp5/files" NFSMW_STUB_CONTINUE=${NFSMW_STUB_CONTINUE:-1} \
  timeout "$S" build/hp5/runtime/SpeedBreaker > "$H/stdout.log" 2>&1
echo "exit $?" >> "$H/stdout.log"
