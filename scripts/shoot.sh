#!/bin/sh
# shoot.sh <name> <seconds> <dump-every> "<input script>": run with frame dumps and make a contact sheet.
S=${SHOOT_DIR:-${TMPDIR:-/tmp}/hp5-shots}; mkdir -p "$S"
T=$S/$1; rm -rf "$T.frames"; mkdir -p "$T.frames"
NFSMW_DUMP_FRAMES="$T.frames" NFSMW_DUMP_EVERY=$3 NFSMW_INPUT_SCRIPT="$4" scripts/run_dev.sh "$T" "$2"
cd "$T.frames" && ffmpeg -loglevel error -y -pattern_type glob -i 'frame_*.ppm' -vf "scale=384:-1,tile=6x6" -frames:v 1 "$S/sheet-$1.png"
echo "$(ls | wc -l) frames, sheet $S/sheet-$1.png"; tail -1 "$T/stdout.log"
