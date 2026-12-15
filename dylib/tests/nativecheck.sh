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
echo 'int np_fixture;' | "${CC:-cc}" -arch arm64 -arch x86_64 -dynamiclib -x c -o "$work/lib/o.dylib" -
for l in p1 p2 p; do cp "$work/lib/o.dylib" "$work/lib/$l.dylib"; done
L=$(cd "$work/lib" && pwd)
plugins="$work/home/Library/Application Support/notproton/plugins"
mkdir -p "$plugins"
for l in p1 p2 p gone arm x86; do
  printf '[NOTPROTON_%s]\nlabel = %s\ninject = 1\nrequires = %s\n\n' "$(echo "$l" | tr "[:lower:]" "[:upper:]")" "$l" "$L/$l.dylib"
done > "$plugins/50-test.conf"
printf '[NOTPROTON_ENVONLY]\nlabel = Env only\nrequires = %s\n' "$L/o.dylib" > "$plugins/60-env.conf"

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
printf '[NOTPROTON_PORT]\nlabel = Port\nnative_port = Game.app\ninject = 1\nrequires = %s\n' "$L/o.dylib" > "$plugins/port.conf"
ok "a port cannot authorize a library for injection" \
   "$(run "$L/o.dylib" "$L/o.dylib:$L/p1.dylib")" "$L/o.dylib:$L/p1.dylib"
cp "$L/o.dylib" "$L/stale.dylib"
ok "so is one from a plugin that was removed" \
   "$(run "" "$L/stale.dylib:$L/p1.dylib")" "$L/p1.dylib"
ok "and that is logged" \
   "$(grep -c "skipped $L/stale.dylib, no installed plugin injects it" "$work/home/Library/Application Support/notproton/notproton-native.log")" "1"
mv "$plugins/50-test.conf" "$plugins/50-test.off"
ok "with no plugins installed only the overlay goes in" \
   "$(run "$L/o.dylib" "$L/p1.dylib")" "$L/o.dylib"
mv "$plugins/50-test.off" "$plugins/50-test.conf"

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

env -i PATH="$work/bin:$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" \
  sh "$script" waitforexitandrun /System/Applications/Calculator.app
ok "an Apple app is opened" "$(cat "$work/got")" "-n -W -a /System/Applications/Calculator.app --args"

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
: > "$work/home/Library/Application Support/notproton/notproton-native.log"
env -i PATH="$PATH" HOME="$work/home" \
  NOTPROTON_PLUGIN_LIBS="$L/arm.dylib:$L/x86.dylib" \
  sh "$script" waitforexitandrun "$work/x86game" 2>/dev/null || true
ok "an Intel game gets only the plugins with Intel code" \
   "$(grep '^plugins:' "$work/home/Library/Application Support/notproton/notproton-native.log")" \
   "plugins: $L/x86.dylib"

mkdir -p "$work/cs"
cat > "$work/cs/codesign" <<'CS'
#!/bin/sh
echo "CodeDirectory v=20500 size=1 flags=0x10000(runtime) hashes=1+1 location=embedded" >&2
[ -z "$NP_TEST_ENT" ] || printf '<plist><dict><key>%s</key><true/></dict></plist>' "$NP_TEST_ENT"
CS
chmod +x "$work/cs/codesign"
nlog="$work/home/Library/Application Support/notproton/notproton-native.log"
hardened() {
  : > "$nlog"
  env -i PATH="$work/cs:$PATH" HOME="$work/home" NP_TEST_ENT="$1" \
    NOTPROTON_PLUGIN_LIBS="$L/x86.dylib" \
    sh "$script" waitforexitandrun "$work/x86game" 2>/dev/null || true
  grep -c '^hardened runtime' "$nlog" || true
}
ok "a hardened game is logged as not taking plugins" "$(hardened '')" "1"
ok "unless it allows DYLD_* variables" \
   "$(hardened com.apple.security.cs.allow-dyld-environment-variables)" "0"

mkdir -p "$work/ab" "$work/Uni.app/Contents/MacOS"
cat > "$work/ab/arch" <<'ARCH'
#!/bin/sh
printf '%s' "$1" > "$NP_TEST_OUT"
[ "$2" != -e ] || printf ' %s' "$3" >> "$NP_TEST_OUT"
ARCH
cat > "$work/ab/sysctl" <<'SYSCTL'
#!/bin/sh
echo "${NP_TEST_ARM-1}"
SYSCTL
chmod +x "$work/ab/arch" "$work/ab/sysctl"
uni='\312\376\272\276\000\000\000\002'
uni="$uni"'\001\000\000\007\000\000\000\003\000\000\000\000\000\000\000\000\000\000\000\000'
uni="$uni"'\001\000\000\014\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
# shellcheck disable=SC2059
printf "$uni" > "$work/Uni.app/Contents/MacOS/Uni"
chmod +x "$work/Uni.app/Contents/MacOS/Uni"
cp "$work/Uni.app/Contents/MacOS/Uni" "$work/unigame"
up="$work/Uni.app/Contents/Info.plist"
/usr/libexec/PlistBuddy -c "Add :CFBundleExecutable string Uni" -c "Add :CFBundleIdentifier string com.test.uni" "$up" >/dev/null
picked() {
  rm -f "$work/got"
  env -i PATH="$work/ab:$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" ${2+NP_TEST_ARM="$2"} \
    STEAM_DYLD_INSERT_LIBRARIES="${3-}" sh "$script" waitforexitandrun "$1"
  cat "$work/got"
}
ok "a universal app runs native, as LaunchServices would" "$(picked "$work/Uni.app")" "-arm64"
ok "the insert goes through arch's -e" \
   "$(picked "$work/Uni.app" 1 "$L/o.dylib")" "-arm64 DYLD_INSERT_LIBRARIES=$L/o.dylib"
ok "a bare universal binary runs x86_64, as Steam spawns one" "$(picked "$work/unigame")" "-x86_64"
ok "an Intel Mac runs x86_64" "$(picked "$work/Uni.app" 0)" "-x86_64"
/usr/libexec/PlistBuddy -c "Add :LSArchitecturePriority array" \
  -c "Add :LSArchitecturePriority:0 string x86_64" -c "Add :LSArchitecturePriority:1 string arm64" "$up" >/dev/null
ok "LSArchitecturePriority is followed" "$(picked "$work/Uni.app")" "-x86_64"
/usr/libexec/PlistBuddy -c "Delete :LSArchitecturePriority" "$up" >/dev/null
lsp="$work/home/Library/Preferences/com.apple.LaunchServices/com.apple.LaunchServices.plist"
mkdir -p "${lsp%/*}"
/usr/libexec/PlistBuddy -c "Add :Architectures(arm64):com.test.uni array" \
  -c "Add :Architectures(arm64):com.test.uni:0 string bookmark" \
  -c "Add :Architectures(arm64):com.test.uni:1 string x86_64" "$lsp" >/dev/null
ok "and so is Open using Rosetta" "$(picked "$work/Uni.app")" "-x86_64"

own="$work/home/Library/Application Support/notproton/ownlaunch"
cat > "$own" <<'OWN'
#!/bin/sh
printf '%s\n' "$*" > "$HOME/own-args"
while [ "${1#/}" = "$1" ]; do export "${1?}"; shift; done
exec "$@"
OWN
chmod +x "$own"
W=$(cd "$work" && pwd)
owned() { cat "$work/home/own-args" 2>/dev/null; rm -f "$work/home/own-args"; }
env -i PATH="$work/bin:$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" STEAM_DYLD_INSERT_LIBRARIES="$L/o.dylib" \
  sh "$script" waitforexitandrun "$W/Game.app" -novid
ok "with ownlaunch installed a bundle's executable is still exec'd with its insert" \
   "$(cat "$work/got")" "-novid|$L/o.dylib"
ok "through ownlaunch, the insert as an argument" \
   "$(owned)" "DYLD_INSERT_LIBRARIES=$L/o.dylib $W/Game.app/Contents/MacOS/Game -novid"
ok "arch goes through it too, with the insert left on arch's -e" \
   "$(picked "$W/Uni.app" 1 "$L/o.dylib")|$(owned)" \
   "-x86_64 DYLD_INSERT_LIBRARIES=$L/o.dylib|$W/ab/arch -x86_64 -e DYLD_INSERT_LIBRARIES=$L/o.dylib $W/Uni.app/Contents/MacOS/Uni"
bundle Odd.app '' '' -novid >/dev/null
ok "a bundle that is opened skips it, LaunchServices already makes the game its own" "$(owned)" ""
rm -f "$own"

# Run the ULTRAKILL example and temporary plugins through the links the manager uses.
native="$W/np-native"
game="$W/External drive/Player's Game"
mkdir -p "$native" "$game" "$W/home/Applications"
cp "$script" "$native/run"
chmod +x "$native/run"
cp examples/plugins/40-ultrakill.conf "$plugins/"
cat > "$plugins/41-fixtures.conf" <<'CONF'
[NOTPROTON_SCRIPT]
label = Script
apps = 43
native_port = launch.sh
hide_launch = DXVK

[NOTPROTON_SHARED]
label = Shared engine
native_port = ~/Engine/launch.sh

[NOTPROTON_DETECTED]
label = Detected engine
present = */gameinfo.txt
native_port = ~/Engine/launch.sh

[NOTPROTON_EXTERNAL]
label = External
apps = 44
native_port = ~/Applications/External Game.app/
pass_paths = Game.bin
CONF
cat > "$work/port" <<'PORT'
#!/bin/sh
printf '<%s>\n' "$PWD" "$0" "$@" "$STEAM_DYLD_INSERT_LIBRARIES" > "$NP_TEST_OUT"
printf '%s %s' "$SteamAppId" "$SteamGameId" > "$NP_TEST_OUT.ids"
PORT
chmod +x "$work/port"
cp "$work/port" "$game/launch.sh"
for app in "$game/ULTRAKILL.app" "$W/home/Applications/External Game.app"; do
  mkdir -p "$app/Contents/MacOS"
  cp "$work/port" "$app/Contents/MacOS/Port"
  /usr/libexec/PlistBuddy -c "Add :CFBundleExecutable string Port" "$app/Contents/Info.plist" >/dev/null
done
port() {
  tool="$native/np-port-$1"
  mkdir -p "$tool"
  [ -L "$tool/run" ] || ln -s ../run "$tool/run"
  shift
  rm -f "$work/got"
  env -i PATH="$W/bin:$PATH" HOME="$W/home" NP_TEST_OUT="$W/got" STEAM_COMPAT_INSTALL_PATH="${install-$game}" \
    STEAM_COMPAT_APP_ID="$appid" SteamAppId="${other_id:-$appid}" SteamGameId="${game_id:-$appid}" STEAM_DYLD_INSERT_LIBRARIES="$L/o.dylib" \
    NOTPROTON_PLUGIN_LIBS="$L/p1.dylib" "$tool/./run" "$@"
}
expect_port() {
  want=$(printf '<%s>\n' "$game" "$@" "$L/o.dylib:$L/p1.dylib")
  ok "port argv, working directory and inserts for $appid" "$(cat "$work/got")" "$want"
}

appid=1229490
port 1229490-ULTRAKILL waitforexitandrun 'C:\games\ultrakill.EXE' -FORCE-D3D11 -logFile 'a b'
expect_port "$game/ULTRAKILL.app/Contents/MacOS/Port" -FORCE-D3D11 -logFile 'a b'
mv "$game" "$W/Moved Game"
game="$W/Moved Game"
port 1229490-ULTRAKILL run /old/ULTRAKILL.exe
expect_port "$game/ULTRAKILL.app/Contents/MacOS/Port"
port 1229490-ULTRAKILL run /old/AlternateLauncher.exe -novid
expect_port "$game/ULTRAKILL.app/Contents/MacOS/Port" -novid
port 1229490-ULTRAKILL run legacycompat/iscriptevaluator.exe
[ ! -f "$work/got" ] || ok "Steam helper was skipped" ran skipped
ok "native path queries do not launch a game" "$(port 1229490-ULTRAKILL getnativepath '/x y')" '/x y'
if other_id=123 port 1229490-ULTRAKILL run ULTRAKILL.exe 2>"$work/error"; then
  ok "conflicting app IDs" accepted refused
fi
grep -q 'Expected Steam AppID' "$work/error"
unset other_id
mv "$game/ULTRAKILL.app" "$game/Missing.app"
if port 1229490-ULTRAKILL run ULTRAKILL.exe 2>"$work/error"; then
  ok "missing target" accepted refused
fi
grep -Fq "$game/ULTRAKILL.app" "$work/error"

appid=43
# shellcheck disable=SC2016
literal='$(touch BAD) * $HOME; "quoted"'
port 43-SCRIPT run Client.exe -steam -disabledxvk -game "My mod" "$literal" '' 'a\b'
expect_port "$game/launch.sh" -steam -disabledxvk -game "My mod" "$literal" '' 'a\b'
[ ! -f "$game/BAD" ]
appid=44
real="$game/Game.bin"
touch "$real"
for exe in "$game/launcher/Launcher.exe" "$game/Game.exe"; do
  port 44-EXTERNAL run "$exe" '+a b'
  expect_port "$W/home/Applications/External Game.app/Contents/MacOS/Port" "$real" "$game" '+a b'
done
mkdir "$game/launcher"
install="" port 44-EXTERNAL run "$game/launcher/Launcher.exe"
expect_port "$W/home/Applications/External Game.app/Contents/MacOS/Port" "$real" "$game"
unset install
rm "$real"
if port 44-EXTERNAL run "$exe" 2>"$work/error"; then
  ok "missing Windows executable" accepted refused
fi
grep -Fq "$real" "$work/error"

mkdir -p "$W/home/Engine" "$game/One Mod"
cp "$work/port" "$W/home/Engine/launch.sh"
appid=220
game_id=12135177933039861980
port any-SHARED waitforexitandrun hl2.exe -steam -game "$game/One Mod"
expect_port "$W/home/Engine/launch.sh" -steam -game "$game/One Mod"
ok "preserve the mod ID" "$(cat "$work/got.ids")" "$appid $game_id"
appid=0
other_id=220 port any-SHARED run Client.exe
ok "fall back to SteamAppId and preserve the mod ID" "$(cat "$work/got.ids")" "220 $game_id"
unset other_id game_id
appid=221
port any-SHARED run Game.exe -game "Another Mod"
expect_port "$W/home/Engine/launch.sh" -game "Another Mod"
port any-SHARED run "$game/_CommonRedist/setup.exe"
[ ! -f "$work/got" ] || ok "shared launcher skips redistributables" ran skipped
touch "$game/One Mod/gameinfo.txt"
port 221-DETECTED run Client.exe -game "One Mod"
expect_port "$W/home/Engine/launch.sh" -game "One Mod"
rm "$game/One Mod/gameinfo.txt"
if port 221-DETECTED run Client.exe 2>"$work/error"; then
  ok "a stale file match" accepted refused
fi
grep -q 'No matching files' "$work/error"

# Config paths are literal, even when they contain shell syntax.
appid=42
cat > "$plugins/49-literal.conf" <<'CONF'
[NOTPROTON_LITERAL]
label = Literal
apps = 42
native_port = $(touch BAD).sh
CONF
# shellcheck disable=SC2016
target='$(touch BAD).sh'
cp "$work/port" "$game/$target"
port 42-LITERAL run Game.exe
expect_port "$game/$target"
[ ! -f "$game/BAD" ]
mkdir -p "$W/home/.config/notproton/plugins"
mv "$plugins/49-literal.conf" "$W/home/.config/notproton/plugins/"
port 42-LITERAL run Game.exe
expect_port "$game/$target"
rm "$W/home/.config/notproton/plugins/49-literal.conf"
if port 42-LITERAL run Game.exe 2>"$work/error"; then
  ok "removed plugin" accepted refused
fi
grep -q 'NOTPROTON_LITERAL' "$work/error"

[ "$failures" -eq 0 ] || exit 1
echo "==> nativecheck: the shim joins the lists, skips plugins it cannot load, and runs a bundle"
