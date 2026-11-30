#!/bin/sh
# The native shim: what a game's command actually receives, including when that command is a
# shell script. /bin/bash is SIP-protected, so this exercises the real scrub, not a model of it.
set -e
script=${1:?usage: nativecheck.sh <native_run.sh>}
work=out/nativecheck
rm -rf "$work"
mkdir -p "$work/home"

failures=0
ok() {
  if [ "$2" = "$3" ]; then return 0; fi
  echo "FAIL $1"
  echo "  want: $3"
  echo "  got:  $2"
  failures=$((failures + 1))
}

# Stands in for dota.sh and every other Valve launch script: it restores the insert itself,
# and only when DYLD_INSERT_LIBRARIES arrived empty.
cat > "$work/game.sh" <<'GAME'
#!/bin/bash
if [ "$STEAM_DYLD_INSERT_LIBRARIES" != "" ] && [ "$DYLD_INSERT_LIBRARIES" == "" ]; then
   export DYLD_INSERT_LIBRARIES="$STEAM_DYLD_INSERT_LIBRARIES"
fi
printf '%s' "$DYLD_INSERT_LIBRARIES" > "$NP_TEST_OUT"
GAME
chmod +x "$work/game.sh"

run() {
  env -i PATH="$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" \
    STEAM_DYLD_INSERT_LIBRARIES="$1" NOTPROTON_PLUGIN_LIBS="$2" \
    sh "$script" waitforexitandrun "$work/game.sh"
  cat "$work/got"
}

ok "a script game sees the overlay and the plugins" \
   "$(run /o.dylib /p1.dylib:/p2.dylib)" "/o.dylib:/p1.dylib:/p2.dylib"
ok "with no plugins switched on it sees the overlay unchanged" \
   "$(run /o.dylib '')" "/o.dylib"
ok "and with no overlay staged it still sees the plugins" \
   "$(run '' /p1.dylib)" "/p1.dylib"

# Nothing to insert must leave the variable alone rather than export an empty one.
cat > "$work/plain.sh" <<'PLAIN'
#!/bin/bash
printf '%s' "${DYLD_INSERT_LIBRARIES-unset}" > "$NP_TEST_OUT"
PLAIN
chmod +x "$work/plain.sh"
env -i PATH="$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" \
  sh "$script" waitforexitandrun "$work/plain.sh"
ok "an empty list exports nothing" "$(cat "$work/got")" "unset"

# The verb is the manifest's, not the game's, so only a verb is dropped.
cat > "$work/args.sh" <<'ARGS'
#!/bin/bash
printf '%s' "$*" > "$NP_TEST_OUT"
ARGS
chmod +x "$work/args.sh"
env -i PATH="$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" \
  sh "$script" waitforexitandrun "$work/args.sh" -novid +map dm
ok "the game keeps its own arguments" "$(cat "$work/got")" "-novid +map dm"

# A bundle cannot be exec'd, so it goes through open(1). A stub on PATH records the command the
# shim builds, which is the part we own; what open then does with it is measured, not modelled.
mkdir -p "$work/bin" "$work/Game.app"
cat > "$work/bin/open" <<'OPEN'
#!/bin/sh
printf '%s\n' "$*" > "$NP_TEST_OUT"
OPEN
chmod +x "$work/bin/open"

open_cmd() {
  env -i PATH="$work/bin:$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" \
    STEAM_DYLD_INSERT_LIBRARIES="$1" NOTPROTON_PLUGIN_LIBS="$2" \
    sh "$script" waitforexitandrun "$work/Game.app" ${3+"$3"} ${4+"$4"}
  cat "$work/got"
}

ok "a bundle is opened, with the insert handed over as --env" \
   "$(open_cmd /o.dylib /p.dylib)" \
   "-n -W --env DYLD_INSERT_LIBRARIES=/o.dylib:/p.dylib -a $work/Game.app --args"
ok "the game's own arguments go after --args, which open needs last" \
   "$(open_cmd /o.dylib /p.dylib -novid)" \
   "-n -W --env DYLD_INSERT_LIBRARIES=/o.dylib:/p.dylib -a $work/Game.app --args -novid"
ok "and with nothing to insert no --env is passed at all" \
   "$(open_cmd '' '' -novid)" "-n -W -a $work/Game.app --args -novid"

# Only a real bundle. A path inside one is a Mach-O and is exec'd as before.
mkdir -p "$work/Game.app/Contents/MacOS"
cp "$work/args.sh" "$work/Game.app/Contents/MacOS/Game"
env -i PATH="$work/bin:$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" \
  sh "$script" waitforexitandrun "$work/Game.app/Contents/MacOS/Game" -novid
ok "an executable inside a bundle is exec'd, not opened" "$(cat "$work/got")" "-novid"

# Only a directory is a bundle. A plain file named .app cannot be a game anyway -- macOS kills
# an exec of one -- but the guard still has to keep it away from open rather than guess.
# Left unexecutable so the exec fails quietly: macOS kills an exec of a file named .app, and the
# shell reports that itself, which the guard under test has nothing to do with.
: > "$work/notabundle.app"
rm -f "$work/got"
env -i PATH="$work/bin:$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" \
  sh "$script" waitforexitandrun "$work/notabundle.app" -novid 2>/dev/null || true
ok "a .app that is not a directory is never handed to open" \
   "$([ -f "$work/got" ] && echo opened || echo no)" "no"

[ "$failures" -eq 0 ] || exit 1
echo "==> nativecheck: the shim joins the lists, reaches a script game, and opens a bundle"
