#!/bin/sh
# The page and both run scripts must agree on which plugins can be on by default.
set -e
EMIT=${1:?usage: plugin-defaults-parity.sh panel-emit}
SRC="$(dirname "$0")/../feats/compat_run.sh"

rules=$(awk '/^np_conf_normalise\(\) \(/ { r = 1 } r { print } r && /^np_home_path\(\) \{/ { h = 1 } h && /^}/ { r = h = 0 }
             /^np_env_reserved\(\) \{/ { u = 1 } u { print } u && /^np_feat_for_tool\(\) \{/ { t = 1 } t && /^}/ { exit }' "$SRC")
case "$rules" in
  *np_conf_normalise*np_feat_default_ok*np_feat_for_tool*) ;;
  *) echo "FAIL: the plugin rules were not found in $SRC"; exit 1 ;;
esac

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
plugins="$work/Library/Application Support/notproton/plugins"
mkdir -p "$plugins" "$work/lib"
printf '\317\372\355\376\014\000\000\001' > "$work/lib/mac.dylib"
printf 'MZ' > "$work/lib/win.dll"
cat > "$plugins/10-parity.conf" <<EOF
[NOTPROTON_PLAIN]
label = Plain
env = PLAIN=1

[NOTPROTON_NATIVE]
label = Native
compatible_with = native
env = NATIVE=1

[NOTPROTON_NPNATIVE]
label = Np native
compatible_with = np-native
env = NPNATIVE=1

[NOTPROTON_BOTH]
label = Both
compatible_with = rosetta
compatible_with = native
env = BOTH=1

[NOTPROTON_DYLIB]
label = Dylib
compatible_with = *
inject = 1
requires = lib/mac.dylib

[NOTPROTON_GONE]
label = Gone
compatible_with = *
inject = 1
requires = lib/gone.dylib

[NOTPROTON_DLL]
label = Dll
compatible_with = *
inject = 1
requires = lib/win.dll

[NOTPROTON_DATA]
label = Data
compatible_with = *
requires = lib/mac.dylib

[NOTPROTON_RESERVED]
label = Reserved
compatible_with = *
env = DYLD_FALLBACK_LIBRARY_PATH=/x

[NOTPROTON_HOMEVAR]
label = Home
compatible_with = native
env = HOME=/x

[NOTPROTON_STAGE32]
label = Stage32
compatible_with = *
env = S=1
stage32 = lib/win.dll

[NOTPROTON_PRESENT]
label = Present
compatible_with = *
env = P=1
present = game.exe

[NOTPROTON_CHOICE]
label = Choice
type = choice
choice = a
choice = b

[NOTPROTON_LAUNCH]
label = Launch
compatible_with = *
env = L=1
launch = Launcher = launcher.exe =

[NOTPROTON_ZERO]
label = Zero
on = 0
env = Z=1

[NOTPROTON_SAME]
label = Same
on = yes
off = yes
env = SAME=1

[NOTPROTON_NATIVEKID]
label = Native kid
depends = NOTPROTON_NATIVE
env = NK=1

[NOTPROTON_PLAINKID]
label = Plain kid
depends = NOTPROTON_PLAIN
env = PK=1

[NOTPROTON_GRANDKID]
label = Grandkid
depends = NOTPROTON_NATIVEKID
env = GK=1
EOF

page=$(HOME="$work" "$EMIT" live | tr '{' '\n' |
  sed -n -e 's/^"k":"\(NOTPROTON_[A-Z0-9_]*\)".*"de":\([0-3]\).*/\1 \2/p' -e t \
         -e 's/^"k":"\(NOTPROTON_[A-Z0-9_]*\)".*/\1 0/p' | sort)

# shellcheck disable=SC2016 # expanded by the inner shell
scripts=$(env -i PATH="$PATH" HOME="$work" sh -c '
  eval "$1"
  np_conf_feat_table=$(np_conf_normalise "$HOME/Library/Application Support/notproton/plugins" "" plugin "")
  np_conf_ids "$np_conf_feat_table" | while IFS= read -r id; do
    b=0
    np_tool_name=notproton np_flavor=rosetta
    if np_feat_default_ok "$id" windows && np_feat_for_tool "$id"; then b=1; fi
    np_tool_name=notproton-fex np_flavor=fex
    if [ "$b" = 0 ] && np_feat_default_ok "$id" windows && np_feat_for_tool "$id"; then b=1; fi
    np_tool_name=np-native np_flavor=native
    if np_feat_default_ok "$id" macos && np_feat_for_tool "$id"; then b=$((b + 2)); fi
    echo "$id $b"
  done' sh "$rules" | sort)

fail=0
total=$(printf '%s\n' "$page" | grep -c .)
if [ "$total" -lt 19 ]; then
  echo "  FAIL  the page listed $total of the 19 plugins"
  fail=1
fi
if [ "$page" != "$scripts" ]; then
  echo "  FAIL  the page and the run scripts disagree"
  printf '%s\n' "$page" > "$work/page"
  printf '%s\n' "$scripts" > "$work/scripts"
  diff "$work/page" "$work/scripts" | sed -n 's/^[<>]/    &/p'
  fail=1
fi
want='NOTPROTON_BOTH 3
NOTPROTON_CHOICE 0
NOTPROTON_DATA 1
NOTPROTON_DLL 1
NOTPROTON_DYLIB 3
NOTPROTON_GONE 3
NOTPROTON_GRANDKID 2
NOTPROTON_HOMEVAR 0
NOTPROTON_LAUNCH 0
NOTPROTON_NATIVE 2
NOTPROTON_NATIVEKID 2
NOTPROTON_NPNATIVE 2
NOTPROTON_PLAIN 1
NOTPROTON_PLAINKID 1
NOTPROTON_PRESENT 1
NOTPROTON_RESERVED 1
NOTPROTON_SAME 0
NOTPROTON_STAGE32 1
NOTPROTON_ZERO 0'
if [ "$page" != "$want" ]; then
  echo "  FAIL  the page doesn't give the expected sections"
  printf '%s\n' "$want" > "$work/want"
  printf '%s\n' "$page" > "$work/page"
  diff "$work/want" "$work/page" | sed -n 's/^[<>]/    &/p'
  fail=1
fi
[ "$fail" = 0 ] || exit 1
echo "==> plugin-defaults-parity: the page and both run scripts agree on $total plugins"
