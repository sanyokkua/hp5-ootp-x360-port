#!/bin/bash
# The game's .app from the built program: the kit's app (scripts/macos/make_app.py's bundle without its program:
# Frameworks, icon, licences, Info.plist) with the program put in, ad-hoc signed, then moved into place.
#   mac/assemble_app.sh <binary> <kit app> <app path>
set -euo pipefail
BIN="$1" TEMPLATE="$2" APP="$3"
rm -rf "$APP.part"
cp -R "$TEMPLATE" "$APP.part"
cp "$BIN" "$APP.part/Contents/MacOS/SpeedBreaker"
chmod 755 "$APP.part/Contents/MacOS/SpeedBreaker"
codesign --force --sign - "$APP.part" >/dev/null
codesign --verify --deep --strict "$APP.part"
rm -rf "$APP" && mv "$APP.part" "$APP"
