#!/bin/bash
# Boot gate: runs the dev build for N seconds in a throwaway HOME on game-hp5/files: START at the title, the settings menu
# opened and closed (F1), three presented frames captured (NFSMW_CHECK_PRESENT_SEC: after post-processing and the UI).
# Passes when the game is still running at the end (no crash or hang report) and the last capture is not black.
#   tools/smoke.sh [seconds=60] [binary=build/hp5/runtime/hpootp]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SECS="${1:-60}"; BIN="$(cd "$(dirname "${2:-$ROOT/build/hp5/runtime/hpootp}")" && pwd)/$(basename "${2:-hpootp}")"
[[ -x "$BIN" ]] || { echo "smoke: no $BIN (cmake --build build/hp5)"; exit 1; }
[[ -f "$ROOT/game-hp5/files/default.xex" ]] || { echo "smoke: no game-hp5/files (your disc, extracted)"; exit 1; }
T="$(mktemp -d "${TMPDIR:-/tmp}/hp5-smoke.XXXXXX")"
mkdir -p "$T/home" "$T/run/build"
set +e
( cd "$T/run" && HOME="$T/home" NFSMW_GAME_DIR="$ROOT/game-hp5/files" NFSMW_MUTE=1 \
  NFSMW_INPUT_SCRIPT="12:START,20:START" NFSMW_UI_KEYS="$((SECS - 20)):F1,$((SECS - 17)):F1" \
  NFSMW_CHECK_PRESENT_SEC="$((SECS - 18)),$((SECS - 8)),$((SECS - 5))" timeout "$SECS" "$BIN" > "$T/run.log" 2>&1 )
rc=$?
set -e
[[ $rc -eq 124 ]] || { echo "smoke: FAIL (the game ended with $rc before ${SECS}s) — $T/run.log"; tail -20 "$T/run.log"; exit 1; }
REPORT="$(find "$T/home" -type f \( -name 'crash-*.txt' -o -name 'hang-*.txt' \) | head -1)"
[[ -z "$REPORT" ]] || { echo "smoke: FAIL (a crash or hang report: $REPORT)"; exit 1; }
LAST="$(ls "$T/run/build"/present_check_*.ppm 2>/dev/null | sort | tail -1)"
[[ -n "$LAST" ]] || { echo "smoke: FAIL (no presented-frame captures)"; exit 1; }
MEAN="$(python3 -I -c '
import sys
d = open(sys.argv[1], "rb").read()
parts = d.split(b"\n", 3)            # P6, size, max, pixels (no comments in the runtime'"'"'s files)
px = parts[3]
print(sum(px[::97]) // max(1, len(px[::97])))' "$LAST")"
[[ "$MEAN" -gt 8 ]] || { echo "smoke: FAIL (last frame black, mean $MEAN) — $LAST"; exit 1; }
echo "smoke: OK ${SECS}s, $(ls "$T/run/build"/present_check_*.ppm | wc -l | tr -d ' ') captures, last mean $MEAN, $(grep -m1 '\[build\]' "$T/run.log") ($T)"
