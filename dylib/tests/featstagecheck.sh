#!/bin/sh
# Tests the plugin part of compat_run.sh.
set -e
SRC="${1:-$(dirname "$0")/../feats/compat_run.sh}"
[ -f "$SRC" ] || { echo "featstagecheck: $SRC not present, skipped"; exit 0; }

# The loop reads descriptors through the shared reader, so that comes along with it.
conf=$(awk '/^np_conf_normalise\(\) \(/ { f = 1 }
            f { print }
            /^np_conf_log\(\) \{/ { g = 1 }
            g && /^}$/ { exit }' "$SRC")
block=$(sed -n '/^np_env_reserved() {/,/^}$/p; /^np_feat_dir=/,/^NP_FEAT_LIST$/p' "$SRC")
case "$conf$block" in
  *np_conf_normalise*np_env_reserved*np_feat_stage*np_feat_over*) ;;
  *) echo "FAIL: the plugin loop was not found in $SRC"; exit 1 ;;
esac

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
feats="$work/Library/Application Support/notproton/plugins"
sys32="$work/pfx/drive_c/windows/system32"
mkdir -p "$work/stage" "$sys32" "$feats" "$work/lib"
printf 'ours\n' > "$work/stage/d3d11.dll"
printf 'ours\n' > "$work/stage/dxgi.dll"
printf 'dylib\n' > "$work/lib/feat.dylib"
printf '%s\n%s\n' "$conf" "$block" > "$work/block.sh"

conf() {
  cat > "$feats/$1"
}
reset() {
  rm -f "$feats"/*.conf "$work"/pwned*
  restore
}
restore() {
  printf 'shipped\n' > "$sys32/d3d11.dll"
  rm -f "$sys32/dxgi.dll"
}
# Output: line 1 WINEDLLOVERRIDES, line 2 the dylibs, then the env lines.
run() {
  # shellcheck disable=SC2016 # expanded by the inner shell
  # An installed tool always has a flavor, and a row that names nothing is read as rosetta,
  # so that is the standing case here; a case that cares passes its own after this one.
  env -i PATH="$PATH" HOME="$work" np_support="$work/Library/Application Support/notproton" \
    log="$work/log" WINEPREFIX="$work/pfx" WINEDLLOVERRIDES="steamclient=n;lsteamclient=b" \
    np_flavor=rosetta "$@" \
    sh -c 'set -e; . "$1/block.sh"; printf "%s\n%s\n%s" "$WINEDLLOVERRIDES" "$np_feat_dylibs" "$np_feat_envs"' \
    sh "$work"
}
line() {
  printf '%s\n' "$1" | sed -n "$2p"
}

fail=0
ok() { if [ "$2" = "$3" ]; then echo "  ok    $1"; else
  echo "  FAIL  $1 (want [$3], got [$2])"; fail=1; fi; }

reset
conf 50-test.conf <<EOF
[NOTPROTON_TESTFEAT]
label = Test
section = dev
on = 1
stage = $work/stage
overrides = d3d11,dxgi=n
EOF
ln "$sys32/d3d11.dll" "$work/link.dll"
out=$(run NOTPROTON_TESTFEAT=1)
ok "the staged DLL replaces the shipped one" "$(cat "$sys32/d3d11.dll")" "ours"
ok "every file in the directory is staged" "$(cat "$sys32/dxgi.dll")" "ours"
ok "staging does not write through the old file" "$(cat "$work/link.dll")" "shipped"
ok "the overrides are appended, not assigned" "$(line "$out" 1)" "steamclient=n;lsteamclient=b;d3d11,dxgi=n"

inode=$(stat -f %i "$sys32/d3d11.dll")
run NOTPROTON_TESTFEAT=1 > /dev/null
ok "an unchanged DLL is left alone" "$(stat -f %i "$sys32/d3d11.dll")" "$inode"
printf 'clobbered\n' > "$sys32/d3d11.dll"
run NOTPROTON_TESTFEAT=1 > /dev/null
ok "a DLL a game overwrote is put back" "$(cat "$sys32/d3d11.dll")" "ours"

restore
out=$(run NOTPROTON_TESTFEAT=0)
ok "a plugin switched off stages nothing" "$(cat "$sys32/d3d11.dll")" "shipped"
ok "and adds no overrides" "$(line "$out" 1)" "steamclient=n;lsteamclient=b"

sed "s|^stage = .*|stage = $work/missing|" "$feats/50-test.conf" > "$work/x.conf"
mv -f "$work/x.conf" "$feats/50-test.conf"
out=$(run NOTPROTON_TESTFEAT=1)
ok "a missing stage directory still launches" "$(line "$out" 1)" "steamclient=n;lsteamclient=b;d3d11,dxgi=n"

reset
printf '[NOTPROTON_CR]\r\nlabel = CR\r\non = 1 \r\noverrides = cr=n\r\n' > "$feats/10-cr.conf"
out=$(run NOTPROTON_CR=1)
ok "trailing whitespace and CR are trimmed" "$(line "$out" 1)" "steamclient=n;lsteamclient=b;cr=n"

reset
conf 10-first.conf <<EOF
[NOTPROTON_DUP]
label = First
overrides = first=n
EOF
conf 20-second.conf <<EOF
[NOTPROTON_DUP]
label = Second
overrides = second=n
EOF
out=$(run NOTPROTON_DUP=1)
ok "the first file for a key wins" "$(line "$out" 1)" "steamclient=n;lsteamclient=b;first=n"

reset
conf 10-nolabel.conf <<EOF
[NOTPROTON_NOLABEL]
overrides = nolabel=n
EOF
conf 20-section.conf <<EOF
[NOTPROTON_SECTION]
label = Section
section = other
overrides = section=n
EOF
out=$(run NOTPROTON_NOLABEL=1 NOTPROTON_SECTION=1)
ok "a plugin needs a label and the dev section" "$(line "$out" 1)" "steamclient=n;lsteamclient=b"

reset
conf 10-evil.conf <<EOF
[NOTPROTON_A:-}\$(touch $work/pwned-key)\${X]
label = Evil
EOF
conf 20-env.conf <<EOF
[NOTPROTON_ENV]
label = Env
env = GOOD=a "b" \$(touch $work/pwned-value) \$HOME/x\$HOMEy
env = TILDE=~/build/a.dll
env = MID=a~/b
env = LATER=2
EOF
# An env line that is not NAME=VALUE now loses the whole plugin rather than being
# skipped on its own: a plugin half-applied is worse than one that says it is refused.
conf 21-badenv.conf <<EOF
[NOTPROTON_BADENV]
label = Bad env
env = AB\$(touch $work/pwned-env)=1
overrides = bad=n
EOF
conf 22-noval.conf <<EOF
[NOTPROTON_NOVAL]
label = No value
env = NOVALUE
overrides = noval=n
EOF
out=$(run NOTPROTON_ENV=1 NOTPROTON_BADENV=1 NOTPROTON_NOVAL=1)
ok "a key is never evaluated" "$(find "$work" -name 'pwned*' | wc -l | tr -d ' ')" "0"
ok "env lines are kept newest first, with \$HOME filled in" \
  "$(line "$out" 3)|$(line "$out" 4)|$(line "$out" 5)|$(line "$out" 6)" \
  "LATER=2|MID=a~/b|TILDE=$work/build/a.dll|GOOD=a \"b\" \$(touch $work/pwned-value) $work/x${work}y"
ok "a plugin whose env line is not NAME=VALUE is refused whole" "$(line "$out" 1)" "steamclient=n;lsteamclient=b"
ok "and says which field lost it" \
   "$(grep -c 'refused, bad-value:env' "$work/log")" "2"

reset
conf 10-parent.conf <<EOF
[NOTPROTON_PARENT]
label = Parent
requires = $work/lib/missing.dylib
requires = $work/lib/feat.dylib
inject = 1
EOF
conf 20-child.conf <<EOF
[NOTPROTON_CHILD]
label = Child
depends = NOTPROTON_PARENT
overrides = child=n
EOF
conf 30-choice-parent.conf <<EOF
[NOTPROTON_CHOICE_PARENT]
label = Mode
type = choice
choice = fast = Fast
choice = quality = Quality
EOF
conf 40-choice-child.conf <<EOF
[NOTPROTON_CHOICE_CHILD]
label = Fast extra
depends = NOTPROTON_CHOICE_PARENT
overrides = fastchild=n
EOF
out=$(run NOTPROTON_PARENT=1 NOTPROTON_CHILD=1)
ok "the first existing requires is injected" "$(line "$out" 2)" "$work/lib/feat.dylib"
ok "a child of an active parent applies" "$(line "$out" 1)" "steamclient=n;lsteamclient=b;child=n"
out=$(run NOTPROTON_CHILD=1)
ok "a child of a parent switched off does not" "$(line "$out" 1)" "steamclient=n;lsteamclient=b"
out=$(run NOTPROTON_CHOICE_PARENT=quality NOTPROTON_CHOICE_CHILD=1)
ok "a child of a choice parent holding a value applies" "$(line "$out" 1)" "steamclient=n;lsteamclient=b;fastchild=n"
out=$(run NOTPROTON_CHOICE_CHILD=1)
ok "a child of a choice parent on Default does not" "$(line "$out" 1)" "steamclient=n;lsteamclient=b"
rm -f "$work/lib/feat.dylib"
out=$(run NOTPROTON_PARENT=1 NOTPROTON_CHILD=1)
ok "nor does a child of a parent not installed" "$(line "$out" 1)|$(line "$out" 2)" "steamclient=n;lsteamclient=b|"
printf 'dylib\n' > "$work/lib/feat.dylib"

reset
# A value is as long as a line allows now; only the line and the caps still bind.
conf 10-long.conf <<EOF
[NOTPROTON_LONG]
label = Long
on = 0123456789012345678901234567890123
overrides = long=n
EOF
conf 20-five.conf <<EOF
[NOTPROTON_FIVE]
label = Five
requires = m1
requires = m2
requires = m3
requires = m4
requires = $work/lib/feat.dylib
overrides = five=n
EOF
{ printf '[NOTPROTON_LINE]\nlabel = Line\noverrides = line=n\n# '
  head -c 2100 /dev/zero | tr '\0' x; echo; } > "$feats/30-line.conf"
out=$(run NOTPROTON_LONG=0123456789012345678901234567890123 NOTPROTON_FIVE=1 NOTPROTON_LINE=1)
ok "a long line and a fifth requires are refused, a long value is not" \
   "$(line "$out" 1)" "steamclient=n;lsteamclient=b;long=n"

reset
conf B.conf <<EOF
[NOTPROTON_ORDER]
label = Upper
overrides = upper=n
EOF
conf a.conf <<EOF
[NOTPROTON_ORDER]
label = Lower
overrides = lower=n
EOF
out=$(run LANG=en_US.UTF-8 NOTPROTON_ORDER=1)
ok "files sort by byte, as in webpatch.c" "$(line "$out" 1)" "steamclient=n;lsteamclient=b;upper=n"

reset
mkdir -p "$work/co:lon"
printf 'dylib\n' > "$work/co:lon/feat.dylib"
conf 10-colon.conf <<EOF
[NOTPROTON_COLON]
label = Colon
requires = $work/co:lon/feat.dylib
inject = 1
EOF
out=$(run NOTPROTON_COLON=1)
ok "a dylib path with a colon is not loaded" "$(line "$out" 2)" ""

reset
conf 10-reserved.conf <<EOF
[NOTPROTON_RES]
label = Reserved
env = NOTPROTON_FEATURE_DYLIBS=/evil.dylib
env = WINEPREFIX=/elsewhere
env = DXVK_HUD=1
EOF
out=$(run NOTPROTON_RES=1)
ok "env cannot replace what the launcher sets" "$(line "$out" 3)|$(line "$out" 4)" "DXVK_HUD=1|"

# The same names NOTPROTON_ENV_ is kept from, and no others: envpasscheck holds that side.
reset
conf 10-same.conf <<EOF
[NOTPROTON_SAME]
label = Same
env = HOME=/elsewhere
env = NOTPROTON_ANYTHING=1
env = WINEDEBUG=+loaddll
EOF
out=$(run NOTPROTON_SAME=1)
ok "env is kept from HOME and NOTPROTON_ as NOTPROTON_ENV_ is, and Wine's own settings pass" \
  "$(line "$out" 3)|$(line "$out" 4)" "WINEDEBUG=+loaddll|"

reset
mkdir -p "$sys32/dxgi.dll"
conf 10-dir.conf <<EOF
[NOTPROTON_DIR]
label = Dir
stage = $work/stage
EOF
run NOTPROTON_DIR=1 > /dev/null
ok "staging skips a directory in the way" "$(find "$sys32/dxgi.dll" -type f | wc -l | tr -d ' ')|$(cat "$sys32/d3d11.dll")" "0|ours"
rmdir "$sys32/dxgi.dll"

# shellcheck disable=SC2016
feat_at=$(($(grep -n 'set -- --env "$np_feat_env" "$@"$' "$SRC" | cut -d: -f1) - 1))
feat_loop=$(sed -n "$feat_at,/^NP_FEAT_ENVS\$/p" "$SRC")
# shellcheck disable=SC2016 # Match the literal $(env.
forward_at=$(grep -n '^[[:space:]]*for name in $(env .*CX_APPLEGPTK' "$SRC" | cut -d: -f1)
ok "plugin env is prepended before the forwarded settings" "$([ "$feat_at" -lt "$forward_at" ] && echo yes)" "yes"
# shellcheck disable=SC2016 # expanded by the inner shell
args=$(np_feat_envs='LATER=2
GOOD=a b
' sh -c 'f=$1; set -- --args game; eval "$f"; printf "[%s]" "$@"' sh "$feat_loop" 2>&1 || true)
ok "plugin env reaches open in order" "$args" "[--env][GOOD=a b][--env][LATER=2][--args][game]"

# shellcheck disable=SC2016 # Match the literal heredoc.
launcher=$(sed -n '/^[[:space:]]*cat > "\$loader_macos\/launcher" <<LAUNCHER$/,/^LAUNCHER$/p' "$SRC")
inject=$(loader_macos="$work" WINELOADER=x loader_root="$work" HOME="$work" \
  sh -c 'eval "$1"; sed -n "/^shim=/,/NOTPROTON_GAME_CWD/p" "$loader_macos/launcher"' sh "$launcher")
mkdir -p "$work/Library/Application Support/notproton"
: > "$work/Library/Application Support/notproton/overlay-shim.dylib"
# A plugin names what it is compatible with, and the launch has to agree with the panel about
# it: a row hidden under one runner must not quietly apply there.
reset
conf 10-picky.conf <<EOF
[NOTPROTON_PICKY]
label = Picky
compatible_with = notproton-fex*
overrides = picky=n
EOF
conf 20-any.conf <<EOF
[NOTPROTON_ANY]
label = Any
compatible_with = *
overrides = any=n
EOF
out=$(run np_tool_name=notproton-26.3 NOTPROTON_PICKY=1 NOTPROTON_ANY=1)
ok "a plugin for other tools does not apply" "$(line "$out" 1)" \
   "steamclient=n;lsteamclient=b;any=n"
out=$(run np_tool_name=notproton-fex-rosetta NOTPROTON_PICKY=1 NOTPROTON_ANY=1)
ok "and does on a tool its pattern matches" "$(line "$out" 1)" \
   "steamclient=n;lsteamclient=b;picky=n;any=n"

# A flavor is matched the same way a folder name is, so a plugin can name the layer rather
# than every install of it.
reset
conf 10-flavour.conf <<EOF
[NOTPROTON_FEXONLY]
label = FEX only
compatible_with = fex
overrides = fexonly=n
EOF
conf 20-quiet.conf <<EOF
[NOTPROTON_QUIET]
label = Said nothing
overrides = quiet=n
EOF
out=$(run np_tool_name=notproton-fex-rosetta np_flavor=fex \
         NOTPROTON_FEXONLY=1 NOTPROTON_QUIET=1)
ok "a flavor matches, and a row that said nothing is left out" "$(line "$out" 1)" \
   "steamclient=n;lsteamclient=b;fexonly=n"
out=$(run np_tool_name=notproton-26.3 NOTPROTON_FEXONLY=1 NOTPROTON_QUIET=1)
ok "and on rosetta it is the other way round" "$(line "$out" 1)" \
   "steamclient=n;lsteamclient=b;quiet=n"

# A row says it once for everything underneath it, so a sub-option does not repeat the claim.
reset
conf 10-inherit.conf <<EOF
[NOTPROTON_PARENT]
label = Parent
compatible_with = fex
on = 1
[NOTPROTON_CHILD]
label = Child
depends = NOTPROTON_PARENT
overrides = child=n
EOF
out=$(run np_tool_name=notproton-fex-rosetta np_flavor=fex \
         NOTPROTON_PARENT=1 NOTPROTON_CHILD=1)
ok "a child takes its parent's answer" "$(line "$out" 1)" \
   "steamclient=n;lsteamclient=b;child=n"
out=$(run np_tool_name=notproton-26.3 NOTPROTON_PARENT=1 NOTPROTON_CHILD=1)
ok "and loses it where the parent has none" "$(line "$out" 1)" \
   "steamclient=n;lsteamclient=b"

# shellcheck disable=SC2016 # expanded by the inner shell
dyld=$(env -i HOME="$work" STEAM_DYLD_INSERT_LIBRARIES=/o.dylib NOTPROTON_FEATURE_DYLIBS=/f.dylib \
  sh -c 'eval "$1"; printf "%s|%s" "$DYLD_INSERT_LIBRARIES" "${NOTPROTON_OVERLAY_SHIM:+shim}"' sh "$inject")
ok "plugin dylibs load after the overlay" "$dyld" \
  "$work/Library/Application Support/notproton/overlay-shim.dylib:/o.dylib:/f.dylib|shim"
# shellcheck disable=SC2016 # expanded by the inner shell
dyld=$(env -i HOME="$work" NOTPROTON_FEATURE_DYLIBS=/f.dylib \
  sh -c 'eval "$1"; printf "%s|%s" "$DYLD_INSERT_LIBRARIES" "${NOTPROTON_OVERLAY_SHIM:+shim}"' sh "$inject")
ok "plugin dylibs load without the overlay shim" "$dyld" "/f.dylib|"

fex=$(sed -n '/^shortcut_game_id() {/,/^}$/p; /^fex_overlay() {/,/^}$/p' "$SRC")
support="$work/Library/Application Support/notproton"
shortcut=11221654761612771328
mkdir -p "$work/steam"
: > "$work/steam/npload.so"
: > "$support/overlay-shim.dylib"
overlay() {
  : > "$work/log"
  # shellcheck disable=SC2016 # expanded by the inner shell
  env -i PATH="$PATH" np_support="$support" log="$work/log" np_feat_envs=KEPT=1 wine_unix=/w/aarch64-unix \
    prefix_steam="$work/steam" STEAM_DYLD_INSERT_LIBRARIES=/a.dylib:/b.dylib SteamGameId="$shortcut" \
    NOTPROTON_FEX_OVERLAY=1 "$@" sh -c 'set -e; eval "$1"; fex_overlay; printf "%s" "$np_feat_envs"' sh "$fex"
}
ok "FEX shortcut, the overlay loads behind the shim" "$(overlay)" "NOTPROTON_PLUGIN_LIBS=$support/overlay-shim.dylib:/a.dylib:/b.dylib
KEPT=1"
ok "FEX Steam game, the overlay is left to lsteamclient" "$(overlay SteamGameId=730)" KEPT=1
ok "FEX, no game ID, no overlay" "$(overlay SteamGameId=)" KEPT=1
ok "FEX shortcut, the overlay is off unless turned on" "$(overlay NOTPROTON_FEX_OVERLAY=)" KEPT=1
ok "and a 0 keeps it off" "$(overlay NOTPROTON_FEX_OVERLAY=0)" KEPT=1
ok "FEX shortcut, nothing to load without Steam's overlay" "$(overlay STEAM_DYLD_INSERT_LIBRARIES=)" KEPT=1
ok "Rosetta keeps the insert list" "$(overlay wine_unix=/w/x86_64-unix)" KEPT=1
ok "FEX shortcut without npload.so" "$(overlay prefix_steam="$work/none")|$(grep -c "npload.so isn't staged" "$work/log")" "KEPT=1|1"
rm "$support/overlay-shim.dylib"
ok "FEX shortcut without the shim" "$(overlay)" "NOTPROTON_PLUGIN_LIBS=/a.dylib:/b.dylib
KEPT=1"

[ "$fail" -eq 0 ] || exit 1
echo "==> featstagecheck: plugins stage into the prefix and extend the overrides"
