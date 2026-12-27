#!/bin/bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
# The install script of the porting kit's installer, for Xbox 360 ports. It ships as kit/bin/install_steps.sh.
#
# The installer app runs it with PORT_SOURCE, PORT_APP, PORT_DATA, PORT_SAVES, PORT_LOGS, PORT_KIT, PORT_WORK, PORT_GAME,
# PORT_MODE (install|rebuild|reinstall) and PORT_JOBS set, and reads its stdout lines (porting kit, docs/release-and-installer.md
# section 2.4): STEP, PROGRESS, CREATED, LOG, ERROR, DONE.
#
# Rules this script keeps:
#  - every path it creates inside a target or PORT_WORK is announced with CREATED before it is written;
#  - the player's saves and settings are never announced (they are kept on a rollback and on Remove), and the new
#    app is built in PORT_WORK and swapped into PORT_APP as the very last action.
set -u

# A folder given with a slash at its end: the names made from it ("<data>.part", "<app>/Contents/") would miss.
while [[ "${PORT_DATA:-}" == ?*/ ]]; do PORT_DATA="${PORT_DATA%/}"; done
while [[ "${PORT_APP:-}" == ?*/ ]]; do PORT_APP="${PORT_APP%/}"; done
GAME="${PORT_GAME:-}"

fail() { echo "ERROR $1"; exit 1; }
created() { echo "CREATED $1"; }
make_dir() { [ -d "$1" ] || { created "$1"; mkdir -p "$1" || fail "Could not create $1."; }; }
run_step() { echo "STEP $1"; "step_$1"; echo "DONE $1"; }

# Runs a command and passes its stdout lines (PROGRESS, ERROR, ...) on. When it fails, the script ends: with the
# command's own ERROR line, or with the message given as the first argument when it printed none.
run_relayed() {
  local fallback="$1" line rc=1 saw_error=0
  shift
  while IFS= read -r line; do
    case "$line" in
      "@exit "*) rc="${line#@exit }" ;;
      ERROR*) saw_error=1; echo "$line" ;;
      *) echo "$line" ;;
    esac
  done < <("$@"; echo "@exit $?")
  [ "$rc" = 0 ] && return 0
  [ "$saw_error" = 1 ] && exit 1
  fail "$fallback"
}

step_clt() {
  if ! { dir="$(xcode-select -p 2>/dev/null)" && [ -d "$dir" ] && xcrun --find clang >/dev/null 2>&1 &&
         xcrun --find make >/dev/null 2>&1 && /usr/bin/python3 -IB -c pass >/dev/null 2>&1; }; then
    fail "Apple's Command Line Tools are missing. Open Terminal, type: xcode-select --install   Wait until it finishes, then press Try again."
  fi
}

# The game's title (games/<id>/game.json); "the game" when it cannot be read.
game_title() {
  /usr/bin/python3 -IB -c 'import json,sys; print(json.load(open(sys.argv[1]))["title"])' \
    "$PORT_KIT/games/$GAME/game.json" 2>/dev/null || echo "the game"
}

# True while a program from inside the installed app runs (the game): its app is the one being replaced.
game_running() {
  local cmd
  [ -d "$PORT_APP" ] || return 1
  while IFS= read -r cmd; do
    case "$cmd" in "$PORT_APP/Contents/"*) return 0 ;; esac
  done < <(/bin/ps -axww -o command= 2>/dev/null)
  return 1
}

quit_message() { echo "Quit $(game_title) first (it is running), then press Try again."; }

# At the end of the app step, while Stop still works: the player may have started the game during the build. Waits
# up to PORT_GAME_WAIT seconds (default 10 minutes) for it to quit.
wait_for_game() {
  local waited=0 limit="${PORT_GAME_WAIT:-600}"
  game_running || return 0
  echo "PROGRESS 95 Waiting: Quit $(game_title) to finish the install."
  while game_running; do
    [ "$waited" -ge "$limit" ] && fail "$(quit_message)"
    sleep 1; waited=$((waited + 1))
  done
}

# Why a disc image or folder cannot be used, in `problem`; empty when it can.
check_source() {
  local answer
  answer="$(/usr/bin/python3 -IB "$PORT_KIT/bin/probe" "$1")" || { problem="It could not be read."; return; }
  problem="$(printf '%s' "$answer" | /usr/bin/python3 -IB -c '
import json, sys
answer = json.load(sys.stdin)
if answer["verdict"] != "ok":
    text = answer["message"] or "That disc image is not the one this port supports."
elif answer["game_id"] != sys.argv[1]:
    text = "This disc image now holds another game than the one chosen. Start the installer again and pick your disc image."
else:
    text = ""
print("".join(c if c.isprintable() else " " for c in text))' "$GAME")" || problem="It could not be read."
}

step_disc() {
  game_running && fail "$(quit_message)"
  # most Mac disks ignore case
  case "$(printf %s "$PORT_DATA/" | tr '[:upper:]' '[:lower:]')" in "$(graphics_folder | tr '[:upper:]' '[:lower:]')"/*) fail "The game keeps its own work files in $(graphics_folder). Choose another folder for the game data." ;; esac
  if [ "$PORT_MODE" != rebuild ]; then
    # the probe already said ok when the disc was chosen; the player may have moved or swapped the file since
    check_source "${PORT_SOURCE:-}"
    [ -n "$problem" ] || return 0
    # Reinstall uses the disc image of the first install and never asks for one: without it the installed files do.
    [ "$PORT_MODE" = reinstall ] || fail "$problem"
    echo "LOG The disc image of the first install cannot be used ($problem) Using the installed game files."
    PORT_MODE=rebuild
  fi
  # a copy that was killed half way is undone first, so the build never goes on with a file missing
  run_relayed "An earlier copy of the game files that was cut short could not be undone." \
    /usr/bin/python3 -IB "$PORT_KIT/mac/copy_disc.py" --recover "$PORT_DATA"
  check_source "$PORT_DATA"
  [ -z "$problem" ] || fail "The game files in $PORT_DATA cannot be used: $problem Close this window and open the installer again, choose Remove (your saves are kept), then install from your disc image."
  [ ! -f "$PORT_KIT/games/$GAME/files.json" ] || run_relayed "The game files in $PORT_DATA could not be checked." \
    /usr/bin/python3 -IB "$PORT_KIT/mac/copy_disc.py" --game "$GAME" --check "$PORT_DATA"
}

step_copy() {
  [ "$PORT_MODE" = rebuild ] && return 0
  # copy_disc.py fills "<data>.part" and renames it, or merges it into an existing folder; it undoes that itself when it fails or
  # is stopped
  trap 'rm -rf "$PORT_DATA.part"; exit 143' TERM INT
  [ -e "$PORT_DATA" ] || created "$PORT_DATA"
  run_relayed "The game files could not be copied from the disc image." \
    /usr/bin/python3 -IB "$PORT_KIT/mac/copy_disc.py" --game "$GAME" "$PORT_SOURCE" "$PORT_DATA"
  trap - TERM INT
}

step_translate() {
  local name
  make_dir "$PORT_WORK"
  run_relayed "The game's program could not be translated." \
    bash "$PORT_KIT/mac/build_game.sh" translate "$GAME" "$PORT_DATA" "$PORT_WORK"
  for name in image.bin xex_header.bin; do           # the program's data, which the app loads from the game's folder
    [ -e "$PORT_DATA/$name" ] || created "$PORT_DATA/$name"
    cp "$PORT_WORK/dump/$name" "$PORT_DATA/$name.part" && mv "$PORT_DATA/$name.part" "$PORT_DATA/$name" ||
      fail "The game's program could not be written to $PORT_DATA."
  done
}

step_compile() {
  X360_BUILD_JOBS="${PORT_JOBS:-}" run_relayed "The game code could not be compiled." \
    bash "$PORT_KIT/mac/build_game.sh" compile "$GAME" "$PORT_KIT/include" "$PORT_KIT/libs" "$PORT_WORK" "$PORT_WORK/$GAME"
}

step_app() {
  local icon="$PORT_WORK/$GAME.icns"
  echo "PROGRESS 10 Making the icon from the disc's title image"
  if ! bash "$PORT_KIT/mac/make_icon.sh" "$PORT_DATA/image.bin" "$icon" >/dev/null; then
    echo "LOG No icon could be made; the app gets the plain one."
    icon=-
  fi
  rm -rf "$PORT_WORK/app.new"                        # of a run that died without a rollback
  make_dir "$PORT_WORK/app.new"
  echo "PROGRESS 50 Assembling the app"
  bash "$PORT_KIT/mac/assemble_app.sh" "$PORT_KIT/games/$GAME/game.json" "$PORT_WORK/$GAME" "$PORT_KIT/libs" "$icon" "$PORT_WORK/app.new" \
    "$(cat "$PORT_KIT/VERSION")" || fail "The app could not be put together."
  prepare_graphics
  wait_for_game
}

# prepare_progress: the program's own 0 to 100 as this step's 60 to 94.
# The new app compiles the game's shaders from the player's files into PORT_WORK/graphics; put_graphics moves them to where the app looks,
# after the swap, so a Stop leaves nothing. When this fails, the app does it before its first menu.
prepare_progress() {
  local word percent text
  while read -r word percent text; do
    [ "$word" != PROGRESS ] || echo "PROGRESS $((60 + percent * 34 / 100)) $text ($percent%)"
  done
}

prepare_graphics() {
  local program="$PORT_WORK/app.new/Contents/MacOS/$GAME" pid rc=0
  echo "PROGRESS 60 Preparing the graphics"
  rm -rf "$PORT_WORK/graphics"
  make_dir "$PORT_WORK/graphics"
  "$program" --prepare "$PORT_DATA" "$PORT_WORK/graphics" > >(prepare_progress) &
  pid=$!
  trap 'kill $pid 2>/dev/null; wait $pid; exit 143' TERM INT
  wait $pid || rc=$?
  trap - TERM INT
  [ "$rc" = 0 ] || echo "LOG The graphics could not be prepared; the game does it at its first start."
}

graphics_folder() { echo "$HOME/Library/Application Support/$(game_title)/cache/gpu"; }

put_graphics() {
  local to
  to="$(graphics_folder)"
  if [ -f "$PORT_WORK/graphics/prepared/index.bin" ]; then
    mkdir -p "$to" && rm -rf "$to/prepared" && mv "$PORT_WORK/graphics/prepared" "$to/prepared" ||
      echo "LOG The prepared graphics could not be put in place; the game makes them at its first start."
  fi
  rm -rf "$PORT_WORK/graphics"
}

step_finish() {
  # The commit: the installer offers no Stop here, and a Stop signal sent just before is ignored from the first line to the end
  # of the script, so the run never ends after the swap and before DONE (the player would have the new app while the installer
  # reports a rollback). Everything that can fail comes before the swap.
  trap '' TERM INT
  game_running && fail "$(quit_message)"
  # the build work goes; the new app waits in PORT_WORK/app.new for the swap
  find "$PORT_WORK" -mindepth 1 -maxdepth 1 ! -name app.new ! -name graphics -exec rm -rf {} +
  [ -d "$PORT_WORK/app.new" ] || fail "The new app was not built."
  swap_app
  put_graphics
  rmdir "$PORT_WORK" 2>/dev/null || true             # nothing is left in it
}

# The old app is moved aside inside PORT_WORK, the new one renamed into place, then the old one deleted. Anything that
# fails before the rename leaves the old app where it was: an EXIT trap puts it back if the script ends with no app in
# place. app.old is not announced (a rollback must never delete the only app), and PORT_APP is announced once the rename has worked.
restore_old_app() {
  if [ ! -e "$PORT_APP" ] && [ -e "$PORT_WORK/app.old" ]; then mv "$PORT_WORK/app.old" "$PORT_APP"; fi
}

swap_app() {
  trap restore_old_app EXIT
  if [ -e "$PORT_APP" ]; then
    mv "$PORT_APP" "$PORT_WORK/app.old" || fail "The old app could not be moved aside: $PORT_APP"
  fi
  # on another volume mv copies, and a full disk leaves half an app: it goes, and the EXIT trap brings the old one back
  mv "$PORT_WORK/app.new" "$PORT_APP" || { rm -rf "$PORT_APP"; fail "The new app could not be put in place: $PORT_APP"; }
  created "$PORT_APP"
  trap - EXIT
  rm -rf "$PORT_WORK/app.old"
}

# when sourced (by the tests), only the functions are defined
[ "${BASH_SOURCE[0]}" = "$0" ] || return 0
[ -f "$PORT_KIT/games/$GAME/game.json" ] || fail "The installer did not say which game to build."
for id in clt disc copy translate compile app finish; do run_step "$id"; done
exit 0
