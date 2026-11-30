#!/bin/sh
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

cat > "$work/game.sh" <<'GAME'
#!/bin/bash
if [ "$STEAM_DYLD_INSERT_LIBRARIES" != "" ] && [ "$DYLD_INSERT_LIBRARIES" == "" ]; then
   export DYLD_INSERT_LIBRARIES="$STEAM_DYLD_INSERT_LIBRARIES"
fi
printf '%s' "$DYLD_INSERT_LIBRARIES" > "$NP_TEST_OUT"
GAME
chmod +x "$work/game.sh"

mkdir -p "$work/lib"
for l in o p1 p2 p; do : > "$work/lib/$l.dylib"; done
L=$work/lib

run() {
  env -i PATH="$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" \
    STEAM_DYLD_INSERT_LIBRARIES="$1" NOTPROTON_PLUGIN_LIBS="$2" \
    sh "$script" waitforexitandrun "$work/game.sh"
  cat "$work/got"
}

ok "a script game sees the overlay and the plugins" \
   "$(run "$L/o.dylib" "$L/p1.dylib:$L/p2.dylib")" "$L/o.dylib:$L/p1.dylib:$L/p2.dylib"
ok "with no plugins switched on it sees the overlay unchanged" \
   "$(run "$L/o.dylib" '')" "$L/o.dylib"
ok "and with no overlay staged it still sees the plugins" \
   "$(run '' "$L/p1.dylib")" "$L/p1.dylib"
ok "a plugin that is not there is left out" \
   "$(run "$L/o.dylib" "$L/gone.dylib:$L/p1.dylib")" "$L/o.dylib:$L/p1.dylib"

cat > "$work/plain.sh" <<'PLAIN'
#!/bin/bash
printf '%s' "${DYLD_INSERT_LIBRARIES-unset}" > "$NP_TEST_OUT"
PLAIN
chmod +x "$work/plain.sh"
env -i PATH="$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" \
  sh "$script" waitforexitandrun "$work/plain.sh"
ok "an empty list exports nothing" "$(cat "$work/got")" "unset"

cat > "$work/args.sh" <<'ARGS'
#!/bin/bash
[ -n "${DYLD_INSERT_LIBRARIES-}" ] || DYLD_INSERT_LIBRARIES=${STEAM_DYLD_INSERT_LIBRARIES-}
printf '%s|%s' "$*" "${DYLD_INSERT_LIBRARIES-}" > "$NP_TEST_OUT"
ARGS
chmod +x "$work/args.sh"
env -i PATH="$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" \
  sh "$script" waitforexitandrun "$work/args.sh" -novid +map dm
ok "the game keeps its own arguments" "$(cat "$work/got")" "-novid +map dm|"

mkdir -p "$work/bin" "$work/Game.app/Contents/MacOS" "$work/Odd.app"
cat > "$work/bin/open" <<'OPEN'
#!/bin/sh
printf '%s\n' "$*" > "$NP_TEST_OUT"
OPEN
chmod +x "$work/bin/open"
cp "$work/args.sh" "$work/Game.app/Contents/MacOS/Game"
/usr/libexec/PlistBuddy -c "Add :CFBundleExecutable string Game" "$work/Game.app/Contents/Info.plist" >/dev/null

bundle() {
  env -i PATH="$work/bin:$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" \
    STEAM_DYLD_INSERT_LIBRARIES="$2" NOTPROTON_PLUGIN_LIBS="$3" \
    sh "$script" waitforexitandrun "$work/$1" ${4+"$4"}
  cat "$work/got"
}

ok "a bundle's executable is exec'd, so Stop in Steam reaches the game" \
   "$(bundle Game.app "$L/o.dylib" "$L/p.dylib" -novid)" "-novid|$L/o.dylib:$L/p.dylib"
ok "a trailing slash on the bundle is fine" \
   "$(bundle Game.app/ '' '' -novid)" "-novid|"
ok "a bundle with no executable to find is opened, with the insert handed over as --env" \
   "$(bundle Odd.app "$L/o.dylib" "$L/p.dylib" -novid)" \
   "-n -W --env DYLD_INSERT_LIBRARIES=$L/o.dylib:$L/p.dylib -a $work/Odd.app --args -novid"
ok "and with nothing to insert no --env is passed at all" \
   "$(bundle Odd.app '' '' -novid)" "-n -W -a $work/Odd.app --args -novid"

env -i PATH="$work/bin:$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" \
  sh "$script" waitforexitandrun "$work/Game.app/Contents/MacOS/Game" -novid
ok "an executable inside a bundle is exec'd as it is" "$(cat "$work/got")" "-novid|"

mkdir -p "$work/Bare.app/Contents/MacOS"
printf '#!/bin/sh\n' > "$work/Bare.app/Contents/MacOS/Bare"
/usr/libexec/PlistBuddy -c "Add :CFBundleExecutable string Bare" "$work/Bare.app/Contents/Info.plist" >/dev/null
ok "a bundle whose executable is not executable is opened" \
   "$(bundle Bare.app '' '' -novid)" "-n -W -a $work/Bare.app --args -novid"

ok "getcompatpath answers with the path it was given" \
   "$(env -i PATH="$PATH" HOME="$work/home" sh "$script" getcompatpath "/g/My Game")" "/g/My Game"

: > "$work/notabundle.app"
rm -f "$work/got"
env -i PATH="$work/bin:$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" \
  sh "$script" waitforexitandrun "$work/notabundle.app" -novid 2>/dev/null || true
ok "a .app that is not a directory is never handed to open" \
   "$([ -f "$work/got" ] && echo opened || echo no)" "no"

printf '\317\372\355\376\007\000\000\001' > "$work/x86game"
printf '\317\372\355\376\014\000\000\001' > "$L/arm.dylib"
cp "$work/x86game" "$L/x86.dylib"
mkdir -p "$work/home/Library/Application Support/notproton"
env -i PATH="$PATH" HOME="$work/home" \
  NOTPROTON_PLUGIN_LIBS="$L/arm.dylib:$L/x86.dylib" \
  sh "$script" waitforexitandrun "$work/x86game" 2>/dev/null || true
ok "an Intel game gets only the plugins with Intel code" \
   "$(grep '^plugins:' "$work/home/Library/Application Support/notproton/notproton-native.log")" \
   "plugins: $L/x86.dylib"

[ "$failures" -eq 0 ] || exit 1
echo "==> nativecheck: the shim joins the lists, skips plugins it cannot load, and runs a bundle"
