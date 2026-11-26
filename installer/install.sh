#!/bin/bash
# Harry Potter and the Order of the Phoenix Installer: the bundle's executable. The game is built on the player's Mac from
# their own disc image:
#   1. Apple's Command Line Tools (clt.sh)
#   2. the disc image (Xbox 360, USA): its game files into ~/Library/Application Support/Harry Potter and the Order of the
#      Phoenix/game, every file checked by SHA-256 (default.xex first), with the marker the game's own installer writes
#   3. XenonRecomp on default.xex, its output checked against the tested one, compiled with clang and linked
#      (mac/build_game.sh)
#   4. the icon from the game's title image (mac/make_icon.sh: the disc's art, made here, never in the download)
#   5. "Harry Potter and the Order of the Phoenix.app" in /Applications (~/Applications when /Applications isn't
#      writable), then opened
# The installer holds no game code or data. Same flow as the other ports' installers (HP2, NFSU2, the HP Xbox ports).
# Environment: HP5_IMPORT_ISO=<iso> (no file dialog), HP5_INSTALL_DIR=<folder> (where the app goes), HP5_NO_UI=1 (no
# dialogs, no progress window, no opening: tests), HP5_BUILD_JOBS=<n>.
set -uo pipefail
RES="$(cd "$(dirname "$0")/../Resources" && pwd)"
KIT="$RES/kit"
VERSION="$(cat "$KIT/VERSION")"
TITLE="Harry Potter and the Order of the Phoenix"
USER_DIR="$HOME/Library/Application Support/$TITLE"
GAME="$USER_DIR/game"
WORK="$USER_DIR/build"
TEMPLATE="$KIT/app/$TITLE.app"
APP_NAME="$TITLE.app"
MANIFEST="$KIT/manifest_hp5.inc"
mkdir -p "$USER_DIR/logs" "$WORK"
LOG="$USER_DIR/logs/install.log"
PROG="$WORK/progress.txt"
exec >"$LOG" 2>&1
echo "installer $VERSION, macOS $(sw_vers -productVersion), $(date)"
: > "$PROG"
START=$(date +%s)

ui() { [ -z "${HP5_NO_UI:-}" ]; }
alert() { ui && /usr/bin/osascript -e "display alert \"$TITLE\" message \"$1\" as critical" >/dev/null 2>&1; echo "alert: $1"; }
fail() { echo "100 ERROR: $1" >> "$PROG"; alert "$1

The log: ~/Library/Application Support/$TITLE/logs/install.log"; exit 1; }
say() { echo "$1 $2" >> "$PROG"; echo "== [$(( $(date +%s) - START )) s] $2"; }

# where the app goes
if [ -n "${HP5_INSTALL_DIR:-}" ]; then DEST="$HP5_INSTALL_DIR"
elif [ -w /Applications ]; then DEST=/Applications
else DEST="$HOME/Applications"; fi
mkdir -p "$DEST"

# built already: open it, or build it again
if [ -d "$DEST/$APP_NAME" ] && ui; then
  choice=$(/usr/bin/osascript -e "button returned of (display dialog \"$TITLE is installed in $DEST.\" buttons {\"Rebuild\", \"Quit\", \"Play\"} default button \"Play\" with title \"$TITLE\")" 2>/dev/null)
  case "$choice" in
    Play) open "$DEST/$APP_NAME"; exit 0 ;;
    Rebuild) ;;
    *) exit 0 ;;
  esac
fi

# 1. Command Line Tools
bash "$KIT/clt.sh" "$PROG" || fail "Apple's Command Line Tools are needed to build the game. In Terminal: xcode-select --install"

# 2. the disc (skipped when the game's files are there from an earlier install, by this installer or the game's own)
MVER="$(sed -n 's/^MANIFEST_INFO("\([^"]*\)".*/\1/p' "$MANIFEST")"
XEX_SIZE="$(sed -n 's/^MANIFEST_FILE("default.xex", \([0-9]*\)ull.*/\1/p' "$MANIFEST")"
installed() {
  grep -q "^manifest_version = \"$MVER\"" "$GAME/.nfsmw-install" 2>/dev/null \
    && [ "$(stat -f %z "$GAME/default.xex" 2>/dev/null)" = "$XEX_SIZE" ]
}
if ! installed; then
  ISO="${HP5_IMPORT_ISO:-}"
  if [ -z "$ISO" ]; then
    ui || fail "no disc image (HP5_IMPORT_ISO)"
    ISO=$(/usr/bin/osascript -e "POSIX path of (choose file with prompt \"Choose your disc image of $TITLE (Xbox 360, USA):\" of type {\"iso\", \"public.iso-image\", \"public.data\"})" 2>/dev/null) || exit 0
  fi
  [ -f "$ISO" ] || fail "No such disc image: $ISO"
  free_mb=$(df -m "$USER_DIR" | awk 'NR==2 {print $4}')
  [ "${free_mb:-0}" -ge 7000 ] || fail "The game needs about 7 GB of free disk space (4.6 GB for its files, the rest while it is built); $free_mb MB are free."
  ui && { /usr/bin/osascript -l JavaScript "$KIT/progress.js" "$PROG" >/dev/null 2>&1 & }
  say 2 "Copying and checking the game's files from the disc image (4.6 GB)"
  /usr/bin/python3 -I "$KIT/mac/import_disc.py" "$ISO" "$GAME" "$MANIFEST"
  case $? in
    0) ;;
    3) fail "That file is not an Xbox 360 disc image." ;;
    4) fail "That disc image is not $TITLE." ;;
    5) fail "This edition of $TITLE is not supported yet. Supported: the Xbox 360 USA disc." ;;
    6) fail "A file on that disc image does not match the known USA disc: the image may be damaged. Make it again from the disc." ;;
    *) fail "Copying the disc image failed." ;;
  esac
else
  echo "the game's files are already in $GAME"
  ui && { /usr/bin/osascript -l JavaScript "$KIT/progress.js" "$PROG" >/dev/null 2>&1 & }
fi

# 3. the game's program: recompiled, compiled, linked
rm -rf "$WORK/game"
bash "$KIT/mac/build_game.sh" "$KIT" "$GAME" "$TEMPLATE/Contents/Frameworks" "$WORK/game" "$WORK/hpootp" "$PROG" \
  || fail "Building the game failed."

# 4. the icon, from the game's title image (none if that fails: the app still works)
say 94 "Making the icon from the game's title image"
ICON="$WORK/AppIcon.icns"
bash "$KIT/mac/make_icon.sh" "$GAME/default.xex" "$ICON" || { echo "no icon (mac/make_icon.sh failed)"; ICON=-; }

# 5. the app
say 95 "Putting $TITLE in $DEST"
bash "$KIT/mac/assemble_app.sh" "$WORK/hpootp" "$TEMPLATE" "$ICON" "$DEST/$APP_NAME" \
  || fail "Putting the app in $DEST failed."
rm -rf "$WORK/game" "$WORK/hpootp" "$WORK/AppIcon.icns"   # the build's copy of the game's code goes; the game's files stay
say 100 "Done: $TITLE is in $DEST"
echo "installed: $DEST/$APP_NAME in $(( $(date +%s) - START )) s"
ui && { sleep 1; open "$DEST/$APP_NAME"; }
exit 0
