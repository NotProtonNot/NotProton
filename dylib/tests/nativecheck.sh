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
ok "a library no installed plugin injects is left out" \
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
printf '[NOTPROTON_OENV]\nlabel = Env\ncompatible_with = native\nenv = OENV_B=1\nenv = OENV_A=1\nenv = HOME=/x\n' > "$plugins/72-oenv.conf"
ok "a plugin's variables set for the game go to open as --env too" \
   "$(env -i PATH="$work/bin:$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" OENV_A='a b' OENV_B=2 \
        sh "$script" waitforexitandrun "$work/Odd.app"; cat "$work/got")" \
   "-n -W --env OENV_A=a b --env OENV_B=2 -a $work/Odd.app --args"
ok "but not ones that aren't set, or that NotProton keeps for itself" \
   "$(env -i PATH="$work/bin:$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" OENV_B=2 \
        sh "$script" waitforexitandrun "$work/Odd.app"; cat "$work/got")" \
   "-n -W --env OENV_B=2 -a $work/Odd.app --args"
rm -f "$plugins/72-oenv.conf"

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

cat > "$work/envs.sh" <<'ENVS'
#!/bin/bash
[ -n "${DYLD_INSERT_LIBRARIES-}" ] || DYLD_INSERT_LIBRARIES=${STEAM_DYLD_INSERT_LIBRARIES-}
printf '%s|%s|%s' "${DYLD_INSERT_LIBRARIES-}" "${DFLT_SET-}" "${DFLT_PATH-}" > "$NP_TEST_OUT"
ENVS
chmod +x "$work/envs.sh"
pdf="$work/home/Library/Application Support/notproton/plugin-defaults"
cp "$L/o.dylib" "$L/d.dylib"
cat > "$plugins/70-dflt.conf" <<EOF
[NOTPROTON_NDFLT]
label = Default
compatible_with = native
inject = 1
requires = $L/d.dylib
env = DFLT_SET=~/x
env = DFLT_PATH=\$HOME/y

[NOTPROTON_NDFLT_WIN]
label = Windows only
inject = 1
requires = $L/p2.dylib

[NOTPROTON_NDFLT_APP]
label = One game
compatible_with = np-native
apps = 220
env = DFLT_SET=app

[NOTPROTON_NDFLT_BAD]
label = Reserved
compatible_with = native
env = DYLD_LIBRARY_PATH=/x
EOF
dflt() {
  env -i PATH="$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" STEAM_COMPAT_APP_ID=10 "$@" \
    sh "$script" waitforexitandrun "$work/envs.sh"
  cat "$work/got"
}
H=$(cd "$work/home" && pwd)
printf 'macos NOTPROTON_NDFLT\nmacos NOTPROTON_NDFLT_WIN\nwindows NOTPROTON_P1\n' > "$pdf"
ok "a row on by default for macOS games goes in with its variables" \
   "$(dflt HOME="$H" NOTPROTON_PLUGIN_LIBS="$L/p.dylib")" "$L/p.dylib:$L/d.dylib|$H/x|$H/y"
ok "once, when the game already has it" \
   "$(dflt HOME="$H" NOTPROTON_PLUGIN_LIBS="$L/d.dylib" DFLT_PATH=/a)" "$L/d.dylib|$H/x|/a:$H/y"
ok "a game turns it off with the row's key" \
   "$(dflt HOME="$H" NOTPROTON_NDFLT=0)" "||"
ok "but not with its on value" \
   "$(dflt HOME="$H" NOTPROTON_NDFLT=1)" "$L/d.dylib|$H/x|$H/y"
printf 'macos NOTPROTON_NDFLT_APP\nmacos NOTPROTON_NDFLT_BAD\n' > "$pdf"
ok "a row for some games stays off for the others" "$(dflt)" "||"
ok "and is on for those" "$(dflt STEAM_COMPAT_APP_ID=220)" "|app|"
ok "a row setting a variable the tool keeps for itself can't be on by default" \
   "$(grep -c "NOTPROTON_NDFLT_BAD" "$work/home/Library/Application Support/notproton/notproton-native.log")" "0"
printf 'not a dylib\n' > "$L/pe.dylib"
cat > "$plugins/71-dflt2.conf" <<EOF
[NOTPROTON_NPE]
label = Windows DLL
compatible_with = native
inject = 1
requires = $L/pe.dylib

[NOTPROTON_NP1]
label = Path one
compatible_with = native
env = DFLT_PATH=/one

[NOTPROTON_NP2]
label = Path two
compatible_with = native
env = DFLT_PATH=/two
EOF
printf 'macos NOTPROTON_NPE\n' > "$pdf"
ok "a row whose file isn't a macOS library is left out" "$(dflt HOME="$H")" "||"
ok "and that is logged" \
   "$(grep -c "skipped NOTPROTON_NPE because $L/pe.dylib isn't a macOS library" "$work/home/Library/Application Support/notproton/notproton-native.log")" "1"
printf 'macos NOTPROTON_NP1\nmacos NOTPROTON_NP2\n' > "$pdf"
ok "two rows adding to one _PATH both land" "$(dflt HOME="$H" DFLT_PATH=/a)" "||/a:/one:/two"
rm -f "$pdf" "$plugins/71-dflt2.conf" "$plugins/70-dflt.conf" "$L/pe.dylib"


cat > "$plugins/73-sub.conf" <<EOF
[NOTPROTON_NSUB]
label = Sub
compatible_with = native
depends = NOTPROTON_NPARENT
env = SUB_SET=1

[NOTPROTON_NPARENT]
label = Parent
compatible_with = native
env = DFLT_SET=parent
EOF
sub() {
  env -i PATH="$PATH" HOME="$work/home" NP_TEST_OUT="$work/got" STEAM_COMPAT_APP_ID=10 "$@" \
    sh "$script" waitforexitandrun "$work/sub.sh"
  cat "$work/got"
}
cat > "$work/sub.sh" <<'SUB'
#!/bin/bash
printf '%s|%s' "${DFLT_SET-}" "${SUB_SET-}" > "$NP_TEST_OUT"
SUB
chmod +x "$work/sub.sh"
printf 'macos NOTPROTON_NSUB\nmacos NOTPROTON_NPARENT\n' > "$pdf"
ok "a sub-option on by default goes in with its parent, named first or not" "$(sub)" "parent|1"
printf 'macos NOTPROTON_NSUB\n' > "$pdf"
ok "and stays out while the parent is off" "$(sub)" "|"
ok "but goes in when the game turns the parent on itself" "$(sub DFLT_SET=parent)" "parent|1"
printf 'macos NOTPROTON_NSUB\nmacos NOTPROTON_NPARENT\n' > "$pdf"
ok "a game turning the parent off keeps it out too" "$(sub NOTPROTON_NPARENT=0)" "|"
rm -f "$pdf" "$plugins/73-sub.conf"

cat > "$plugins/74-sub2.conf" <<EOF
[NOTPROTON_NHP]
label = Home parent
compatible_with = native
env = DFLT_SET=~/p

[NOTPROTON_NHC]
label = Home child
depends = NOTPROTON_NHP
env = SUB_SET=home

[NOTPROTON_NDP]
label = Data parent
compatible_with = native
requires = $L/o.dylib
env = DFLT_SET=data

[NOTPROTON_NDC]
label = Data child
depends = NOTPROTON_NDP
env = SUB_SET=data

[NOTPROTON_ENV_NSLIDE]
label = Slider parent
type = slider
min = 0
max = 10
compatible_with = native

[NOTPROTON_NSC]
label = Slider child
depends = NOTPROTON_ENV_NSLIDE
env = SUB_SET=slide

[NOTPROTON_NGP]
label = Grandparent
compatible_with = native
env = DFLT_SET=gp

[NOTPROTON_NGM]
label = Middle
depends = NOTPROTON_NGP
env = MID=1

[NOTPROTON_NGC]
label = Grandchild
depends = NOTPROTON_NGM
env = SUB_SET=gc
EOF
printf 'macos NOTPROTON_NHC\n' > "$pdf"
ok "a parent the game turned on with a home path counts as on" "$(sub HOME="$H" DFLT_SET="$H/p")" "$H/p|home"
printf 'macos NOTPROTON_NDC\n' > "$pdf"
ok "a parent whose requires isn't injected is on by its variables" "$(sub DFLT_SET=data)" "data|data"
printf 'macos NOTPROTON_NSC\n' > "$pdf"
ok "a parent holding a value counts as on" "$(sub NSLIDE=3)" "|slide"
ok "and one on Default doesn't" "$(sub)" "|"
printf 'macos NOTPROTON_NGC\n' > "$pdf"
ok "a sub-option of a sub-option needs both above it" "$(sub MID=1)" "|"
ok "and goes in once both are on" "$(sub MID=1 DFLT_SET=gp)" "gp|gc"
ok "a sub-option takes the tools its parent names" \
   "$(grep -c 'NOTPROTON_NGC is on by default' "$work/home/Library/Application Support/notproton/notproton-native.log")" "1"
rm -f "$pdf" "$plugins/74-sub2.conf"

cat > "$plugins/75-typed.conf" <<EOF
[NOTPROTON_NPICK]
label = Picker
type = choice
choice = a
choice = b
compatible_with = native

[NOTPROTON_NPC]
label = Picker child
depends = NOTPROTON_NPICK
env = SUB_SET=pick
EOF
printf 'macos NOTPROTON_NPC\n' > "$pdf"
ok "a parent holding a value under its own key counts as on" "$(sub NOTPROTON_NPICK=a)" "|pick"
rm -f "$pdf" "$plugins/75-typed.conf"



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

[ "$failures" -eq 0 ] || exit 1
echo "==> nativecheck: the shim joins the lists, skips plugins it cannot load, and runs a bundle"
