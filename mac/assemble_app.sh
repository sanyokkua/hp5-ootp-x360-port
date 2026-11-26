#!/bin/bash
# The game's .app from the built program: the kit's app (scripts/macos/make_app.py's bundle without its program:
# Frameworks, licences, Info.plist) with the program and the icon (mac/make_icon.sh, from the player's disc; "-" for
# none) put in, ad-hoc signed, then moved into place.
#   mac/assemble_app.sh <binary> <kit app> <icon .icns or -> <app path>
set -euo pipefail
BIN="$1" TEMPLATE="$2" ICON="$3" APP="$4"
rm -rf "$APP.part"
cp -R "$TEMPLATE" "$APP.part"
cp "$BIN" "$APP.part/Contents/MacOS/hpootp"
chmod 755 "$APP.part/Contents/MacOS/hpootp"
[[ "$ICON" == - ]] || cp "$ICON" "$APP.part/Contents/Resources/AppIcon.icns"
codesign --force --sign - "$APP.part" >/dev/null
codesign --verify --deep --strict "$APP.part"
rm -rf "$APP" && mv "$APP.part" "$APP"
