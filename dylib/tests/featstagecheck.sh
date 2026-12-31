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
block=$(sed -n '/^shortcut_game_id() {/,/^}$/p; /^np_env_reserved() {/,/^np_feat_list=/p
                /^np_clone() {/,/^# A variant can bring/p
                /^stage_step="plugins"$/,/^game_cwd=/p' "$SRC")
case "$conf$block" in
  *np_conf_normalise*np_env_reserved*np_feat_stage*np_feat_over*np_plugin_host*) ;;
  *) echo "FAIL: the plugin loop was not found in $SRC"; exit 1 ;;
esac

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
feats="$work/Library/Application Support/notproton/plugins"
sys32="$work/pfx/drive_c/windows/system32"
mkdir -p "$work/stage" "$sys32" "$feats" "$work/lib"
fat_dylib() {
  printf '\312\376\272\276\000\000\000\002' > "$1"
  printf '\001\000\000\007\000\000\000\003\000\000\000\000\000\000\000\000\000\000\000\000' >> "$1"
  printf '\001\000\000\014\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000' >> "$1"
}
printf 'ours\n' > "$work/stage/d3d11.dll"
printf 'ours\n' > "$work/stage/dxgi.dll"
fat_dylib "$work/lib/feat.dylib"
# shellcheck disable=SC2016 # expanded by the inner shell
stub='np_variant_read() { case " ${NP_TEST_VARIANTS:-} " in (*" $1 "*) return 0 ;; esac; return 1; }
np_variant_for_tool() { return 0; }
same_volume() { [ -z "${NP_TEST_OTHER_VOLUME:-}" ]; }
volume_clones() { [ -n "${NP_TEST_OTHER_VOLUME:-}" ]; }'
printf '%s\n%s\n%s\n' "$stub" "$conf" "$block" > "$work/block.sh"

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
  env -i PATH="$PATH" HOME="$work" np_support="$work/Library/Application Support/notproton" \
    log="$work/log" WINEPREFIX="$work/pfx" WINEDLLOVERRIDES="steamclient=n;lsteamclient=b" \
    wine_unix="$work/x86_64-unix" np_flavor=rosetta "$@" \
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
keep="$work/pfx/.notproton-staged"
rm -rf "$keep"
conf 50-test.conf <<EOF
[NOTPROTON_TESTFEAT]
label = Test
on = 1
stage = $work/stage
EOF
game="verb=waitforexitandrun"
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
ok "what a plugin replaces is kept" "$(cat "$keep/original/d3d11.dll")|$(ls "$keep/original")" "shipped|d3d11.dll"
run NOTPROTON_TESTFEAT=0 verb=run > /dev/null
ok "a helper run puts nothing back" "$(cat "$sys32/d3d11.dll")" "ours"
: > "$work/log"
run NOTPROTON_TESTFEAT=0 "$game" > /dev/null
ok "switched off, the replaced DLL is back" "$(cat "$sys32/d3d11.dll")" "shipped"
ok "and one the prefix never had is gone" "$([ -e "$sys32/dxgi.dll" ] || echo gone)" "gone"
ok "nothing is left on record" "$(find "$keep" -type f | wc -l | tr -d ' ')" "0"
ok "logged" "$(grep -c "d3d11.dll in system32 is put back\|dxgi.dll is removed from system32" "$work/log")" "2"

run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
printf 'clobbered\n' > "$sys32/dxgi.dll"
rm -f "$feats/50-test.conf"
run "$game" > /dev/null
ok "a deleted plugin's DLL is put back too" "$(cat "$sys32/d3d11.dll")" "shipped"
ok "a DLL something else wrote since is left alone" "$(cat "$sys32/dxgi.dll")" "clobbered"

restore
conf 50-test.conf <<EOF
[NOTPROTON_TESTFEAT]
label = Test
on = 1
stage = $work/stage
EOF
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
printf 'ours v2\n' > "$work/stage/d3d11.dll"
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
ok "an updated plugin DLL keeps the first original" "$(cat "$sys32/d3d11.dll")|$(cat "$keep/original/d3d11.dll")" "ours v2|shipped"
printf 'by wine\n' > "$sys32/d3d11.dll"
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
ok "a DLL replaced under the plugin becomes the original" "$(cat "$keep/original/d3d11.dll")" "by wine"
printf 'ours\n' > "$work/stage/d3d11.dll"

reset
rm -rf "$keep"
conf 50-test.conf <<EOF
[NOTPROTON_TESTFEAT]
label = Test
on = 1
stage = $work/stage
EOF
printf 'ours\n' > "$sys32/dxgi.dll"
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
run NOTPROTON_TESTFEAT=0 "$game" > /dev/null
ok "an identical DLL the prefix already had stays" "$(cat "$sys32/dxgi.dll")|$(cat "$sys32/d3d11.dll")" "ours|shipped"

reset
rm -rf "$keep"
conf 50-test.conf <<EOF
[NOTPROTON_TESTFEAT]
label = Test
on = 1
stage = $work/stage
EOF
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
: > "$work/log"
chmod a-w "$sys32"
run NOTPROTON_TESTFEAT=0 "$game" > /dev/null || true
chmod u+w "$sys32"
ok "a restore that fails keeps the record" \
   "$(cat "$sys32/d3d11.dll")|$(cat "$keep/original/d3d11.dll" 2>/dev/null)|$(find "$keep/from-plugins" -type f | sed 's|.*/||' | sort | tr '\n' ' ')" "ours|shipped|d3d11.dll dxgi.dll "
ok "and says so" "$(grep -c "failed to restore" "$work/log")" "2"
run NOTPROTON_TESTFEAT=0 "$game" > /dev/null
ok "the next launch puts it back" \
   "$(cat "$sys32/d3d11.dll")|$([ -e "$sys32/dxgi.dll" ] || echo gone)|$(find "$keep" -type f | wc -l | tr -d ' ')" "shipped|gone|0"

reset
rm -rf "$keep"
conf 50-test.conf <<EOF
[NOTPROTON_TESTFEAT]
label = Test
on = 1
stage = $work/stage
EOF
mkdir -p "$keep/from-plugins" "$keep/original"
chmod a-w "$keep/from-plugins"
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null || true
chmod u+w "$keep/from-plugins"
ok "unrecorded DLL is not staged" "$(cat "$sys32/d3d11.dll")|$([ -e "$sys32/dxgi.dll" ] || echo gone)" "shipped|gone"
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
run NOTPROTON_TESTFEAT=0 "$game" > /dev/null
ok "and the original survives" "$(cat "$sys32/d3d11.dll")" "shipped"

reset
rm -rf "$keep"
conf 50-test.conf <<EOF
[NOTPROTON_TESTFEAT]
label = Test
on = 1
stage = $work/stage
EOF
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
rm -f "$sys32/d3d11.dll" "$sys32/dxgi.dll"
run NOTPROTON_TESTFEAT=0 "$game" > /dev/null
ok "deleted plugin DLL gets its original back" \
   "$(cat "$sys32/d3d11.dll" 2>/dev/null)|$([ -e "$sys32/dxgi.dll" ] || echo gone)|$(find "$keep" -type f | wc -l | tr -d ' ')" "shipped|gone|0"

reset
rm -rf "$keep"
conf 50-test.conf <<EOF
[NOTPROTON_TESTFEAT]
label = Test
on = 1
stage = $work/stage
EOF
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
mv "$work/stage/d3d11.dll" "$work/stage/D3D11.dll"
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
mv "$work/stage/D3D11.dll" "$work/stage/d3d11.dll"
ok "a DLL renamed to other capitals stays while the plugin is on" "$(cat "$sys32/d3d11.dll")" "ours"

wow="$work/pfx/drive_c/windows/syswow64"
reset
rm -rf "$keep" "$wow"
mkdir -p "$work/stage32"
printf 'ours32\n' > "$work/stage32/d3d11.dll"
conf 50-test.conf <<EOF
[NOTPROTON_TESTFEAT]
label = Test
on = 1
stage32 = $work/stage32
EOF
: > "$work/log"
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
ok "stage32 without syswow64 copies nothing" "$(grep -c "prefix has no syswow64" "$work/log")|$(cat "$sys32/d3d11.dll")" "1|shipped"
mkdir -p "$wow"
printf 'shipped32\n' > "$wow/d3d11.dll"
conf 50-test.conf <<EOF
[NOTPROTON_TESTFEAT]
label = Test
on = 1
stage = $work/stage
stage32 = $work/stage32
EOF
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
ok "stage32 goes to syswow64 and stage to system32" "$(cat "$wow/d3d11.dll")|$(cat "$sys32/d3d11.dll")" "ours32|ours"
ok "each keeps its own original" "$(cat "$keep/syswow64/original/d3d11.dll")|$(cat "$keep/original/d3d11.dll")" "shipped32|shipped"
ok "each folder gets only its own files" "$([ -e "$sys32/dxgi.dll" ] && cat "$sys32/dxgi.dll")|$([ -e "$wow/dxgi.dll" ] || echo gone)" "ours|gone"
conf 50-test.conf <<EOF
[NOTPROTON_TESTFEAT]
label = Test
on = 1
stage = $work/stage
EOF
: > "$work/log"
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
ok "a name staged into system32 doesn't hold syswow64's" "$(cat "$wow/d3d11.dll")|$(cat "$sys32/d3d11.dll")" "shipped32|ours"
ok "logged" "$(grep -c "d3d11.dll in syswow64 is put back" "$work/log")" "1"
conf 50-test.conf <<EOF
[NOTPROTON_TESTFEAT]
label = Test
on = 1
stage32 = $work/stage32
EOF
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
ok "and the other way around" "$(cat "$wow/d3d11.dll")|$(cat "$sys32/d3d11.dll")" "ours32|shipped"
run NOTPROTON_TESTFEAT=0 "$game" > /dev/null
ok "switched off, syswow64 has its DLL back" "$(cat "$wow/d3d11.dll")|$(find "$keep" -type f | wc -l | tr -d ' ')" "shipped32|0"
rm -f "$wow/d3d11.dll"
mkdir -p "$work/i386-windows"
printf '%064d%s %s\n' 0 "Wine builtin DLL" i386 > "$work/i386-windows/d3d11.dll"
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
run NOTPROTON_TESTFEAT=0 "$game" > /dev/null
ok "a DLL syswow64 never had comes back as the runner's i386 one" "$(grep -c "builtin DLL i386" "$wow/d3d11.dll")" "1"
rm -rf "$work/i386-windows" "$wow" "$work/stage32"
conf 50-test.conf <<EOF
[NOTPROTON_TESTFEAT]
label = Test
on = 1
stage = $work/stage
EOF

restore
rm -rf "$keep"
plugins="$work/compatdata/notproton-template/plugins"
cache="$plugins/NOTPROTON_TESTFEAT/system32"
run_other() { run STEAM_COMPAT_DATA_PATH="$work/compatdata/1" NP_TEST_OTHER_VOLUME=1 "$@"; }
mkdir -p "$work/compatdata/1"
run_other NOTPROTON_TESTFEAT=1 "$game" > /dev/null
ok "a plugin on another drive is kept beside that drive's templates" \
  "$(cat "$cache/d3d11.dll")|$(cat "$sys32/d3d11.dll")|$(cat "$keep/from-plugins/d3d11.dll")" "ours|ours|ours"
printf 'newer\n' > "$work/stage/d3d11.dll"
run_other NOTPROTON_TESTFEAT=1 "$game" > /dev/null
ok "a changed plugin DLL refreshes the drive's copy" "$(cat "$cache/d3d11.dll")|$(cat "$sys32/d3d11.dll")" "newer|newer"
printf 'ours\n' > "$work/stage/d3d11.dll"
run_other NOTPROTON_TESTFEAT=1 "$game" > /dev/null
touch -t 202001010000 "$cache/d3d11.dll"
run_other NOTPROTON_TESTFEAT=1 "$game" > /dev/null
ok "a plugin still in use keeps the drive's copy fresh" "$(find "$cache" -name d3d11.dll -mtime +30)|$(cat "$cache/d3d11.dll")" "|ours"
mkdir -p "$plugins/NOTPROTON_GONE/syswow64" "$plugins/not-ours/system32" "$work/elsewhere"
printf 'old\n' > "$plugins/NOTPROTON_GONE/syswow64/d3d9.dll"
printf 'old\n' > "$plugins/not-ours/system32/d3d9.dll"
printf 'old\n' > "$work/elsewhere/d3d9.dll"
ln -s "$work/elsewhere" "$plugins/NOTPROTON_LINKED"
touch -t 202001010000 "$plugins/NOTPROTON_GONE/syswow64/d3d9.dll" "$plugins/not-ours/system32/d3d9.dll" \
  "$work/elsewhere/d3d9.dll"
mkdir -p "$work/elsewhere/system32" && cp -p "$work/elsewhere/d3d9.dll" "$work/elsewhere/system32/"
variants="$work/compatdata/notproton-template/variants"
mkdir -p "$variants/crossover-27.0.0.41303-fex/lib/dxmt/aarch64-windows" "$variants/crossover-27.0.0.41428-fex/lib/dxmt/aarch64-windows"
printf 'old\n' > "$variants/crossover-27.0.0.41303-fex/lib/dxmt/aarch64-windows/d3d11.dll"
printf 'new\n' > "$variants/crossover-27.0.0.41428-fex/lib/dxmt/aarch64-windows/d3d11.dll"
touch -t 202001010000 "$variants/crossover-27.0.0.41303-fex/lib/dxmt/aarch64-windows/d3d11.dll"
run STEAM_COMPAT_DATA_PATH="$work/compatdata/1" NOTPROTON_TESTFEAT=0 "$game" > /dev/null
ok "an old runner's variant DLLs no prefix used for 30 days go with their folders" \
  "$([ -e "$variants/crossover-27.0.0.41303-fex" ] && echo kept)|$(cat "$variants/crossover-27.0.0.41428-fex/lib/dxmt/aarch64-windows/d3d11.dll")" "|new"
ok "a DLL no prefix used for 30 days is removed with its folders" \
  "$([ -e "$plugins/NOTPROTON_GONE" ] && echo kept)|$(grep -c 'removed unused cached DLLs from plugins/NOTPROTON_GONE/syswow64 (1)' "$work/log")" "|1"
ok "a folder that isn't a plugin's is left alone" "$(cat "$plugins/not-ours/system32/d3d9.dll")" "old"
ok "a linked folder is not swept" "$(cat "$work/elsewhere/system32/d3d9.dll")" "old"
ok "the cache in use stays" "$(cat "$cache/d3d11.dll")" "ours"
touch -t 202001010000 "$cache/d3d11.dll" "$cache/dxgi.dll"
run STEAM_COMPAT_DATA_PATH="$work/compatdata/1" NOTPROTON_TESTFEAT=1 "$game" > /dev/null
ok "removing the drive's copy leaves the prefix's alone" \
  "$([ -e "$cache" ] && echo kept)|$(cat "$sys32/d3d11.dll")|$(cat "$keep/from-plugins/d3d11.dll")" "|ours|ours"
restore
rm -rf "$keep" "$work/compatdata/notproton-template" "$work/elsewhere"
mkdir -p "$work/elsewhere" "$work/compatdata/notproton-template"
ln -s "$work/elsewhere" "$work/compatdata/notproton-template/plugins"
run_other NOTPROTON_TESTFEAT=1 "$game" > /dev/null
ok "a linked cache folder is not written through" "$(ls "$work/elsewhere")|$(cat "$sys32/d3d11.dll")" "|ours"
restore
rm -rf "$keep" "$work/compatdata/notproton-template" "$work/elsewhere"
run STEAM_COMPAT_DATA_PATH="$work/compatdata/1" NOTPROTON_TESTFEAT=1 "$game" > /dev/null
ok "a plugin on the prefix's drive needs no copy there" \
  "$([ -e "$work/compatdata/notproton-template" ] && echo made)|$(cat "$sys32/d3d11.dll")" "|ours"
restore
rm -rf "$keep" "$work/compatdata"

builtin_dll() { printf '%064d%s %s\n' 0 "Wine builtin DLL" "$1"; }
mkdir -p "$work/x86_64-windows"
builtin_dll new > "$work/x86_64-windows/d3d11.dll"
builtin_dll new > "$work/x86_64-windows/dxgi.dll"
restore
rm -rf "$keep"
builtin_dll old > "$sys32/d3d11.dll"
printf 'native\n' > "$sys32/dxgi.dll"
run NOTPROTON_TESTFEAT=1 "$game" > /dev/null
run NOTPROTON_TESTFEAT=0 "$game" > /dev/null
ok "a builtin comes back from the runner, not from the copy" "$(cmp -s "$sys32/d3d11.dll" "$work/x86_64-windows/d3d11.dll" && echo same)" "same"
ok "a native DLL comes back as it was" "$(cat "$sys32/dxgi.dll")" "native"
rm -rf "$work/x86_64-windows" "$keep"
restore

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
fat_dylib "$work/lib/feat.dylib"

reset
conf 10-toggle.conf <<EOF
[NOTPROTON_TOP]
label = Top
overrides = top=n
EOF
conf 20-button.conf <<EOF
[NOTPROTON_TOP_FILES]
label = Files
type = button
open = Documents
depends = NOTPROTON_TOP
EOF
conf 30-under.conf <<EOF
[NOTPROTON_UNDER_BUTTON]
label = Under
depends = NOTPROTON_TOP_FILES
overrides = under=n
EOF
out=$(run NOTPROTON_TOP=1 NOTPROTON_UNDER_BUTTON=1)
ok "a row under a button row applies while the toggle above it is on" "$(line "$out" 1)" "steamclient=n;lsteamclient=b;top=n;under=n"
out=$(run NOTPROTON_UNDER_BUTTON=1)
ok "and not while it's off" "$(line "$out" 1)" "steamclient=n;lsteamclient=b"
out=$(run NOTPROTON_TOP=1 NOTPROTON_TOP_FILES=1)
ok "a button row does nothing set on its own" "$(line "$out" 1)" "steamclient=n;lsteamclient=b;top=n"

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
fat_dylib "$work/co:lon/feat.dylib"
conf 10-colon.conf <<EOF
[NOTPROTON_COLON]
label = Colon
requires = $work/co:lon/feat.dylib
inject = 1
EOF
out=$(run NOTPROTON_COLON=1)
ok "a dylib path with a colon is not loaded" "$(line "$out" 2)" ""

reset
printf '\317\372\355\376\007\000\000\001' > "$work/lib/x86.dylib"
printf 'text\n' > "$work/lib/text.dylib"
conf 10-arch.conf <<EOF
[NOTPROTON_X86]
label = X86
requires = $work/lib/x86.dylib
inject = 1
[NOTPROTON_TEXT]
label = Text
requires = $work/lib/text.dylib
inject = 1
EOF
: > "$work/log"
out=$(run NOTPROTON_X86=1 NOTPROTON_TEXT=1)
ok "an x86_64 dylib loads into Rosetta's Wine" "$(line "$out" 2)" "$work/lib/x86.dylib"
out=$(run wine_unix="$work/aarch64-unix" NOTPROTON_X86=1)
ok "and is skipped on arm64 Wine rather than aborting the game" "$(line "$out" 2)" ""
ok "which is logged" "$(grep -c 'X86 is skipped as .* has no arm64 code' "$work/log")" "1"
ok "a file that is no Mach-O is skipped" "$(grep -c 'TEXT is skipped as .* has no x86_64 code' "$work/log")" "1"

reset
conf 10-shared.conf <<EOF
[NOTPROTON_SHARED]
label = Shared
requires = $work/lib/feat.dylib
inject = 1
env = SHARED_HUD=1
env = SHARED_PATH=~/hud
[NOTPROTON_ENVONLY]
label = Env only
env = ENVONLY=2
[NOTPROTON_STAGED]
label = Staged
env = STAGED=1
overrides = staged=n
EOF
out=$(run NOTPROTON_PLUGIN_LIBS="$work/lib/feat.dylib" SHARED_HUD=1 SHARED_PATH="/a:$work/hud")
ok "the shared form turns a plugin on" "$(line "$out" 2)" "$work/lib/feat.dylib"
out=$(run NOTPROTON_PLUGIN_LIBS="$work/lib/feat.dylib" SHARED_HUD=0 SHARED_PATH="$work/hud")
ok "but only with its variables as the plugin sets them" "$(line "$out" 2)" ""
out=$(run NOTPROTON_PLUGIN_LIBS="$work/other.dylib" SHARED_HUD=1 SHARED_PATH="$work/hud")
ok "a saved dylib no plugin names is not loaded" "$(line "$out" 2)" ""
out=$(run ENVONLY=2)
ok "an env-only plugin is on when its variable is" "$(line "$out" 3 | grep -c '^ENVONLY=2$')" "1"
out=$(run STAGED=1)
ok "a plugin that stages files needs its own switch" "$(line "$out" 1)" "steamclient=n;lsteamclient=b"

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
conf 10-patha.conf <<EOF
[NOTPROTON_PATHA]
label = Path A
env = GST_PLUGIN_PATH=~/a
env = OTHER=1
EOF
conf 20-pathb.conf <<EOF
[NOTPROTON_PATHB]
label = Path B
env = GST_PLUGIN_PATH=~/b
env = OTHER=2
EOF
out=$(run NOTPROTON_PATHA=1 NOTPROTON_PATHB=1)
ok "two plugins setting one *_PATH get both folders" \
  "$(printf '%s\n' "$out" | grep -c '^GST_PLUGIN_PATH=')|$(printf '%s\n' "$out" | grep '^GST_PLUGIN_PATH=')" \
  "1|GST_PLUGIN_PATH=$work/a:$work/b"
ok "other variables still take the last value" "$(printf '%s\n' "$out" | grep -c '^OTHER=')" "2"
out=$(run NOTPROTON_PATHB=1)
ok "one plugin's *_PATH is left alone" "$(printf '%s\n' "$out" | grep '^GST_PLUGIN_PATH=')" "GST_PLUGIN_PATH=$work/b"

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

launcher() {
  # shellcheck disable=SC2016 # expanded by the inner shell
  env -i PATH="$PATH" HOME="$work" np_support="$work/Library/Application Support/notproton" \
    log="$work/log" WINEPREFIX="$work/pfx" np_flavor=rosetta verb=waitforexitandrun "$@" \
    sh -c 'set -e; . "$1/block.sh"; printf "%s" "$np_feat_launcher"' sh "$work"
}
printf 'exe\n' > "$work/lib/first.exe"
printf 'exe\n' > "$work/lib/second.exe"
reset
conf 10-first.conf <<EOF
[NOTPROTON_FIRST]
label = First
launcher = lib/first.exe
EOF
conf 20-second.conf <<EOF
[NOTPROTON_SECOND]
label = Second
launcher = lib/second.exe
EOF
conf 30-gone.conf <<EOF
[NOTPROTON_GONE]
label = Gone
launcher = lib/missing.exe
EOF
ok "a launcher is resolved from the home folder" "$(launcher NOTPROTON_SECOND=1)" "$work/lib/second.exe"
: > "$work/log"
ok "the first file's launcher wins" "$(launcher NOTPROTON_FIRST=1 NOTPROTON_SECOND=1)" "$work/lib/first.exe"
ok "and the log names the one that lost" "$(grep -c "NOTPROTON_SECOND's launcher is skipped" "$work/log")" "1"
ok "a launcher that isn't there is skipped" "$(launcher NOTPROTON_GONE=1)" ""
ok "a launcher is only used to start the game" "$(launcher NOTPROTON_FIRST=1 verb=run)" ""

present() {
  # shellcheck disable=SC2016 # expanded by the inner shell
  env -i PATH="$PATH" HOME="$work" np_support="$work/Library/Application Support/notproton" \
    log="$work/log" WINEPREFIX="$work/pfx" np_flavor=rosetta NOTPROTON_HERE=1 SteamGameId="$1" \
    sh -c 'set -e; b=$1; shift; . "$b/block.sh"; printf "%s" "$np_feat_envs"' sh "$work" "$2"
}
mkdir -p "$work/hub/games/A Game"
printf 'exe\n' > "$work/hub/launcher.exe"
printf 'exe\n' > "$work/hub/games/A Game/game.exe"
reset
conf 10-here.conf <<EOF
[NOTPROTON_HERE]
label = Here
present = games/*/game.exe
env = HERE=1
EOF
shortcut=12884901892328521728
ok "a shortcut with the file gets the row" \
  "$(present "$shortcut" "$work/hub/launcher.exe" | grep -c '^HERE=1$')" 1
ok "a shortcut without it doesn't" \
  "$(present "$shortcut" "$work/lib/first.exe" | grep -c '^HERE=1$')" 0
ok "neither does a Steam game, file or not" \
  "$(present 220240 "$work/hub/launcher.exe" | grep -c '^HERE=1$')" 0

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
ok "a flavor matches, and a row that said nothing runs on FEX too" "$(line "$out" 1)" \
   "steamclient=n;lsteamclient=b;fexonly=n;quiet=n"
out=$(run np_tool_name=notproton-26.3 NOTPROTON_FEXONLY=1 NOTPROTON_QUIET=1)
ok "and on rosetta only the row that said nothing" "$(line "$out" 1)" \
   "steamclient=n;lsteamclient=b;quiet=n"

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

reset
conf 10-old.conf <<EOF
[NOTPROTON_OLD]
label = Old
tools = notproton-26.3
overrides = old=n
EOF
ok "tools still names a tool" "$(line "$(run np_tool_name=notproton-26.3 NOTPROTON_OLD=1)" 1)" \
   "steamclient=n;lsteamclient=b;old=n"
ok "and leaves the others out" \
   "$(line "$(run np_tool_name=notproton-fex-rosetta np_flavor=fex NOTPROTON_OLD=1)" 1)" \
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

host="$work/Library/Application Support/notproton/plugin-host.dylib"
reset
conf 10-patch.conf <<EOF
[NOTPROTON_PATCHA]
label = Patch A
patch = winegstreamer.dll: 31 d2 e8 ?? 75=eb | 31 d2 e9 ?? 75=eb
patch = D3DMetal: 31=b0 c0=01 c3 90
[NOTPROTON_PATCHB]
label = Patch B
patch = winemac.drv: 48 8b 0b 41=42 b8
EOF
rm -f "$host"
: > "$work/log"
out=$(run NOTPROTON_PATCHA=1 NOTPROTON_PATCHB=1)
ok "patches without the plugin host load nothing" "$(line "$out" 2)|$(line "$out" 3)" "|"
ok "and the launch log says why" "$(grep -c "plugin-host.dylib is missing" "$work/log")" "1"
: > "$host"
out=$(run NOTPROTON_PATCHA=1 NOTPROTON_PATCHB=1)
ok "patches load the plugin host" "$(line "$out" 2)" "$host"
ok "and hand it every active plugin's patches" "$(line "$out" 3)" \
   "NOTPROTON_PLUGIN_PATCHES=NOTPROTON_PATCHA:winegstreamer.dll: 31 d2 e8 ?? 75=eb | 31 d2 e9 ?? 75=eb;NOTPROTON_PATCHA:D3DMetal: 31=b0 c0=01 c3 90;NOTPROTON_PATCHB:winemac.drv: 48 8b 0b 41=42 b8"
out=$(run NOTPROTON_PATCHA=1 NOTPROTON_PATCHB=0)
ok "a plugin switched off hands over none" "$(line "$out" 3)" \
   "NOTPROTON_PLUGIN_PATCHES=NOTPROTON_PATCHA:winegstreamer.dll: 31 d2 e8 ?? 75=eb | 31 d2 e9 ?? 75=eb;NOTPROTON_PATCHA:D3DMetal: 31=b0 c0=01 c3 90"
out=$(run NOTPROTON_PATCHA=0 NOTPROTON_PATCHB=0)
ok "no active patches load no host" "$(line "$out" 2)|$(line "$out" 3)" "|"

conf 20-inject.conf <<EOF
[NOTPROTON_INJECTED]
label = Injected
on = 1
inject = 1
requires = lib/feat.dylib
EOF
out=$(run NOTPROTON_PATCHA=0 NOTPROTON_PATCHB=0 NOTPROTON_INJECTED=1)
ok "inject plugin, no host" "$(line "$out" 2)" "$work/lib/feat.dylib"
out=$(run NOTPROTON_PATCHA=1 NOTPROTON_PATCHB=0 NOTPROTON_INJECTED=1)
ok "patches and inject plugin" "$(line "$out" 2)" "$host:$work/lib/feat.dylib"
: > "$host"
: > "$work/log"
out=$(run NOTPROTON_PATCHA=1 NOTPROTON_PATCHB=1 NOTPROTON_INJECTED=1 wine_unix="$work/aarch64-unix")
ok "FEX, no loader staged" "$(line "$out" 2)|$(printf '%s' "$out" | grep -c NOTPROTON_PLUGIN_LIBS)" "|0"
ok "logged" "$(grep -c "plugin loader isn't staged" "$work/log")" "1"
mkdir -p "$work/steam"
: > "$work/steam/npload.so"
out=$(run NOTPROTON_PATCHA=1 NOTPROTON_PATCHB=0 NOTPROTON_INJECTED=1 wine_unix="$work/aarch64-unix" \
  prefix_steam="$work/steam")
ok "FEX, nothing inserted" "$(line "$out" 2)" ""
ok "FEX, the patched ntdll gets the libraries" "$(line "$out" 3)" "NOTPROTON_PLUGIN_LIBS=$host:$work/lib/feat.dylib"
out=$(run NOTPROTON_PATCHA=0 NOTPROTON_PATCHB=0 NOTPROTON_INJECTED=0 wine_unix="$work/aarch64-unix" \
  prefix_steam="$work/steam")
ok "FEX, no plugins, no libraries" "$(printf '%s' "$out" | grep -c NOTPROTON_PLUGIN_LIBS)" "0"
shortcut=11221654761612771328
out=$(run NOTPROTON_PATCHA=0 NOTPROTON_PATCHB=0 NOTPROTON_INJECTED=0 wine_unix="$work/aarch64-unix" \
  prefix_steam="$work/steam" STEAM_DYLD_INSERT_LIBRARIES="$work/a.dylib:$work/b.dylib" SteamGameId=$shortcut NOTPROTON_FEX_OVERLAY=1)
ok "FEX shortcut, the overlay rides the plugin loader behind the shim" "$(line "$out" 3)" \
   "NOTPROTON_PLUGIN_LIBS=$work/Library/Application Support/notproton/overlay-shim.dylib:$work/a.dylib:$work/b.dylib"
out=$(run NOTPROTON_PATCHA=0 NOTPROTON_PATCHB=0 NOTPROTON_INJECTED=1 wine_unix="$work/aarch64-unix" \
  prefix_steam="$work/steam" STEAM_DYLD_INSERT_LIBRARIES="$work/a.dylib" SteamGameId=$shortcut NOTPROTON_FEX_OVERLAY=1)
ok "FEX shortcut, plugins load after the overlay" "$(line "$out" 3)" \
   "NOTPROTON_PLUGIN_LIBS=$work/Library/Application Support/notproton/overlay-shim.dylib:$work/a.dylib:$work/lib/feat.dylib"
out=$(run NOTPROTON_PATCHA=0 NOTPROTON_PATCHB=0 NOTPROTON_INJECTED=1 wine_unix="$work/aarch64-unix" \
  prefix_steam="$work/steam" STEAM_DYLD_INSERT_LIBRARIES="$work/a.dylib" SteamGameId=730 NOTPROTON_FEX_OVERLAY=1)
ok "FEX Steam game, the overlay is left to lsteamclient" "$(line "$out" 3)" \
   "NOTPROTON_PLUGIN_LIBS=$work/lib/feat.dylib"
out=$(run NOTPROTON_PATCHA=0 NOTPROTON_PATCHB=0 NOTPROTON_INJECTED=1 wine_unix="$work/aarch64-unix" \
  prefix_steam="$work/steam" STEAM_DYLD_INSERT_LIBRARIES="$work/a.dylib" SteamGameId=$shortcut)
ok "FEX shortcut, the overlay stays out unless it is turned on" "$(line "$out" 3)" \
   "NOTPROTON_PLUGIN_LIBS=$work/lib/feat.dylib"
out=$(run NOTPROTON_PATCHA=0 NOTPROTON_PATCHB=0 NOTPROTON_INJECTED=1 wine_unix="$work/aarch64-unix" \
  prefix_steam="$work/steam" STEAM_DYLD_INSERT_LIBRARIES="$work/a.dylib" SteamGameId=$shortcut NOTPROTON_FEX_OVERLAY=0)
ok "and a 0 keeps it out" "$(line "$out" 3)" "NOTPROTON_PLUGIN_LIBS=$work/lib/feat.dylib"
out=$(run NOTPROTON_PATCHA=0 NOTPROTON_PATCHB=0 NOTPROTON_INJECTED=0 wine_unix="$work/aarch64-unix" \
  prefix_steam="$work/steam" STEAM_DYLD_INSERT_LIBRARIES="$work/a.dylib" NOTPROTON_FEX_OVERLAY=1)
ok "FEX, no game ID, no overlay libraries" "$(printf '%s' "$out" | grep -c NOTPROTON_PLUGIN_LIBS)" "0"
: > "$work/log"
out=$(run NOTPROTON_PATCHA=0 NOTPROTON_PATCHB=0 NOTPROTON_INJECTED=0 wine_unix="$work/aarch64-unix" \
  STEAM_DYLD_INSERT_LIBRARIES="$work/a.dylib" SteamGameId=$shortcut NOTPROTON_FEX_OVERLAY=1)
ok "FEX shortcut without the loader says the overlay is off" \
   "$(printf '%s' "$out" | grep -c NOTPROTON_PLUGIN_LIBS)|$(grep -c "no overlay for this shortcut" "$work/log")" "0|1"
out=$(run NOTPROTON_PATCHA=0 NOTPROTON_PATCHB=0 NOTPROTON_INJECTED=0 prefix_steam="$work/steam" \
  STEAM_DYLD_INSERT_LIBRARIES="$work/a.dylib" SteamGameId=$shortcut NOTPROTON_FEX_OVERLAY=1)
ok "Rosetta, the overlay stays on the insert list" "$(printf '%s' "$out" | grep -c NOTPROTON_PLUGIN_LIBS)" "0"

reset
conf 10-variant.conf <<EOF
[NOTPROTON_VARFEAT]
label = Variant
stage = $work/stage
overrides = d3d11=n
variants = headset
EOF
: > "$work/log"
out=$(run NOTPROTON_VARFEAT=1)
ok "unusable variant stages nothing" "$(cat "$sys32/d3d11.dll")|$(line "$out" 1)" \
   "shipped|steamclient=n;lsteamclient=b"
ok "logged" \
   "$(grep -c "NOTPROTON_VARFEAT skipped, variant headset can't be used" "$work/log")" "1"
out=$(run NOTPROTON_VARFEAT=1 NP_TEST_VARIANTS=headset)
ok "usable variant stages" "$(cat "$sys32/d3d11.dll")|$(line "$out" 1)" \
   "ours|steamclient=n;lsteamclient=b;d3d11=n"

reset
rm -f "$work/hook-calls"
for h in a b; do
  # shellcheck disable=SC2016
  printf '#!/bin/sh\nprintf "%%s %%s\\n" "${0##*/}" "$*" >> "$HOME/hook-calls"\n' > "$work/hook-$h.sh"
  chmod +x "$work/hook-$h.sh"
done
early=$(sed -n '/^report_early_exit() {/,/^trap report_early_exit EXIT$/p' "$SRC")
[ -n "$early" ] || { echo "FAIL: report_early_exit not found in $SRC"; exit 1; }
printf '%s\n' "$early" > "$work/early.sh"
# Runs $1 after loading the plugin block.
hooks() {
  then=$1
  shift
  # shellcheck disable=SC2016 # expanded by the inner shell
  env -i PATH="$PATH" HOME="$work" np_support="$work/Library/Application Support/notproton" \
    log="$work/log" WINEPREFIX="$work/pfx" WINEDLLOVERRIDES="steamclient=n;lsteamclient=b" \
    wine_unix="$work/x86_64-unix" np_flavor=rosetta verb=waitforexitandrun "$@" \
    sh -c 'set -e; kill_wine_prefix() { echo killed >> "$HOME/hook-calls"; }
           . "$1/early.sh"; . "$1/block.sh"; eval "$2"' sh "$work" "$then" > /dev/null 2>&1 || true
}
calls() {
  [ ! -f "$work/hook-calls" ] || tr '\n' '|' < "$work/hook-calls"
  rm -f "$work/hook-calls"
}
conf 50-hook.conf <<EOF
[NOTPROTON_HOOK_A]
label = Hook A
on = 1
prelaunch = hook-a.sh
postexit = hook-a.sh

[NOTPROTON_HOOK_B]
label = Hook B
on = 1
prelaunch = hook-b.sh
postexit = hook-b.sh
EOF
hooks 'np_postexit_run 7' NOTPROTON_HOOK_A=1
ok "prelaunch and postexit get the game, postexit the status too" "$(calls)" \
   "hook-a.sh prelaunch $work|hook-a.sh postexit 7 $work|"
hooks 'np_postexit_run 0' NOTPROTON_HOOK_A=1 NOTPROTON_HOOK_B=1
ok "postexit runs in reverse order" "$(calls)" \
   "hook-a.sh prelaunch $work|hook-b.sh prelaunch $work|hook-b.sh postexit 0 $work|hook-a.sh postexit 0 $work|"
cp "$work/hook-a.sh" "$work/hook-a.orig"
printf 'cat > /dev/null\n' >> "$work/hook-a.sh"
hooks 'np_postexit_run 0' NOTPROTON_HOOK_A=1 NOTPROTON_HOOK_B=1
ok "a hook that reads its input leaves the next one" "$(calls)" \
   "hook-a.sh prelaunch $work|hook-b.sh prelaunch $work|hook-b.sh postexit 0 $work|hook-a.sh postexit 0 $work|"
mv "$work/hook-a.orig" "$work/hook-a.sh"
hooks 'np_postexit_run 0; np_postexit_run 0' NOTPROTON_HOOK_A=1
ok "postexit runs once" "$(calls)" "hook-a.sh prelaunch $work|hook-a.sh postexit 0 $work|"
hooks 'false' NOTPROTON_HOOK_A=1
ok "a failure after prelaunch kills the prefix, then runs postexit" "$(calls)" \
   "hook-a.sh prelaunch $work|killed|hook-a.sh postexit 1 $work|"
hooks 'exit 143' NOTPROTON_HOOK_A=1
ok "so does Stop before the game starts" "$(calls)" \
   "hook-a.sh prelaunch $work|killed|hook-a.sh postexit 143 $work|"
hooks 'np_postexit_run 0' NOTPROTON_HOOK_A=0
ok "a plugin switched off runs neither" "$(calls)" ""
chmod -x "$work/hook-b.sh"
hooks 'np_postexit_run 0' NOTPROTON_HOOK_B=1
ok "a script that can't run is skipped" "$(calls)" ""
ok "and logged" "$(grep -c "hook-b.sh isn't runnable" "$work/log")" "2"

tail=$(sed -n '/^open_pid=\$!$/,$p' "$SRC")
# shellcheck disable=SC2016
ok "after the game, postexit runs once the prefix is killed" \
   "$(printf '%s\n' "$tail" | grep -A1 '^kill_wine_prefix$' | head -2 | tr '\n' '|')" \
   'kill_wine_prefix|np_postexit_run "$status"|'
# shellcheck disable=SC2016
ok "and when the script exits after the launch starts" \
   "$(sed -n '/^np_hook_target=/,/^open_pid=\$!$/p' "$SRC" | grep -c '^trap .finish_game_session "\$?". EXIT$')" "1"
# shellcheck disable=SC2016
ok "session cleanup forwards the exit status to postexit" \
   "$(sed -n '/^finish_game_session() {$/,/^}$/p' "$SRC" | grep -c '^  np_postexit_run "\$1"$')" "1"

reset
conf 10-vk.conf <<EOF
[NOTPROTON_VK]
label = Vulkan driver
graphics_backends = auto dxvk
env = VK_DRIVER=kk
EOF
conf 20-vksub.conf <<EOF
[NOTPROTON_VK_SUB]
label = Vulkan sub
depends = NOTPROTON_VK
env = VK_SUB=1
EOF
: > "$work/log"
ok "a graphics_backends row runs with Automatic" "$(run NOTPROTON_VK=1 | grep -c '^VK_DRIVER=kk$')" "1"
ok "and with a backend it lists" \
   "$(run NOTPROTON_VK=1 CX_GRAPHICS_BACKEND=dxvk | grep -c '^VK_DRIVER=kk$')" "1"
out=$(run NOTPROTON_VK=1 NOTPROTON_VK_SUB=1 CX_GRAPHICS_BACKEND=d3dmetal)
ok "not with one it doesn't list, nor its sub-options" "$(printf '%s\n' "$out" | grep -c '^VK_')" "0"
ok "and the log says why" "$(grep -c 'NOTPROTON_VK is on but is skipped as it isn.t for the d3dmetal graphics backend' "$work/log")" "1"
ok "D3DMetal on an arm64 runner counts as Automatic" \
   "$(run NOTPROTON_VK=1 CX_GRAPHICS_BACKEND=d3dmetal wine_unix="$work/aarch64-unix" | grep -c '^VK_DRIVER=kk$')" "1"

reset
pe() {
  { printf 'MZ'; head -c 58 /dev/zero; printf '\100\000\000\000'; printf 'PE\000\000%b' "$2"
    head -c 18 /dev/zero; printf '%b' "$3"; head -c 64 /dev/zero; } > "$1"
}
pe "$work/lib/fix.dll" '\144\206' '\013\002'
pe "$work/lib/fix32.dll" '\114\001' '\013\001'
pe "$work/lib/arm.dll" '\144\252' '\013\002'
mkdir -p "$work/lib/a|b"
pe "$work/lib/a|b/fix.dll" '\144\206' '\013\002'
conf 10-dll.conf <<EOF
[NOTPROTON_DLL]
label = DLL
requires = $work/lib/fix.dll
inject = 1
processes = Real Game.exe
processes = other.exe
apps = 71230
[NOTPROTON_DLLGAME]
label = Game only
requires = $work/lib/fix.dll
inject = 1
processes = Real Game.exe
[NOTPROTON_DLLSPACE]
label = Space
requires = $work/lib/a b/fix.dll
inject = 1
[NOTPROTON_DLLUTF]
label = Utf
requires = $work/lib/é/fix.dll
inject = 1
[NOTPROTON_DLL32]
label = DLL32
requires = $work/lib/fix32.dll
inject = 1
[NOTPROTON_DLLBOTH]
label = Both
requires = $work/lib/fix.dll
requires = $work/lib/missing.dll
requires = $work/lib/fix32.dll
inject = 1
[NOTPROTON_DLLARM]
label = Arm
requires = $work/lib/arm.dll
inject = 1
[NOTPROTON_DLLPIPE]
label = Pipe
requires = $work/lib/a|b/fix.dll
inject = 1
EOF
fat_dylib "$work/Library/Application Support/notproton/plugin-host.dylib"
host="$work/Library/Application Support/notproton/plugin-host.dylib"
# shellcheck disable=SC2016 # expanded by the inner shell
run_game() {
  env -i PATH="$PATH" HOME="$work" np_support="$work/Library/Application Support/notproton" \
    log="$work/log" WINEPREFIX="$work/pfx" WINEDLLOVERRIDES="" \
    wine_unix="$work/x86_64-unix" np_flavor=rosetta "$@" \
    sh -c 'w=$1; shift; set -e; . "$w/block.sh"; printf "%s\n%s\n%s" "$WINEDLLOVERRIDES" "$np_feat_dylibs" "$np_feat_envs"' \
    sh "$work" "${game_exe:-/games/Game/Game_steam.exe}"
}
: > "$work/log"
out=$(run_game NOTPROTON_DLL=1)
tab=$(printf '\t')
ok "a Windows DLL goes to plugin-host, not into the dylibs" "$(line "$out" 2)" "$host"
ok "on a game it isn't for, the exe Steam starts gets it as well as the ones it names" \
   "$(printf '%s\n' "$out" | grep '^NOTPROTON_PLUGIN_DLLS=')" \
   "NOTPROTON_PLUGIN_DLLS=NOTPROTON_DLL${tab}Game_steam.exe,Real Game.exe,other.exe${tab}$work/lib/fix.dll"
ok "on its own game, only the processes it names, so a launcher is left out" \
   "$(run_game NOTPROTON_DLL=1 app_id=71230 | grep '^NOTPROTON_PLUGIN_DLLS=' | cut -f2)" "Real Game.exe,other.exe"
ok "and with no apps, its processes are all it loads into" \
   "$(run_game NOTPROTON_DLLGAME=1 | grep '^NOTPROTON_PLUGIN_DLLS=' | cut -f2)" "Real Game.exe"
out=$(run_game NOTPROTON_DLL=1 wine_unix="$work/aarch64-unix")
ok "FEX tools get it too" "$(printf '%s\n' "$out" | grep -c '^NOTPROTON_PLUGIN_DLLS=NOTPROTON_DLL')" "1"
out=$(run_game NOTPROTON_DLL32=1)
ok "a 32-bit DLL goes to plugin-host too" \
   "$(printf '%s\n' "$out" | grep '^NOTPROTON_PLUGIN_DLLS=')" \
   "NOTPROTON_PLUGIN_DLLS=NOTPROTON_DLL32${tab}Game_steam.exe${tab}$work/lib/fix32.dll"
out=$(run_game NOTPROTON_DLLBOTH=1)
ok "every DLL a row names that exists goes along, so each process can take its own" \
   "$(printf '%s\n' "$out" | grep '^NOTPROTON_PLUGIN_DLLS=')" \
   "NOTPROTON_PLUGIN_DLLS=NOTPROTON_DLLBOTH${tab}Game_steam.exe${tab}$work/lib/fix.dll|NOTPROTON_DLLBOTH${tab}Game_steam.exe${tab}$work/lib/fix32.dll"
: > "$work/log"
out=$(run_game NOTPROTON_DLLARM=1 NOTPROTON_DLLPIPE=1)
ok "an arm64 DLL or a path the list can't carry is skipped" "$(line "$out" 2)" ""
ok "with the reasons logged" \
   "$(grep -c 'DLLARM skips .* as it isn.t an x86_64 or i386 Windows DLL\|DLLPIPE skips .* as it has a character' "$work/log")" "2"
mkdir -p "$work/lib/a b" "$work/lib/é"
cp "$work/lib/fix.dll" "$work/lib/a b/fix.dll"
cp "$work/lib/fix.dll" "$work/lib/é/fix.dll"
: > "$work/log"
out=$(run_game NOTPROTON_DLLSPACE=1 NOTPROTON_DLLUTF=1 LANG=en_US.UTF-8 LC_ALL=en_US.UTF-8)
ok "paths with a space or non-ASCII load in a UTF-8 locale, as Steam starts it" \
   "$(printf '%s\n' "$out" | grep '^NOTPROTON_PLUGIN_DLLS=')" \
   "NOTPROTON_PLUGIN_DLLS=NOTPROTON_DLLSPACE${tab}Game_steam.exe${tab}$work/lib/a b/fix.dll|NOTPROTON_DLLUTF${tab}Game_steam.exe${tab}$work/lib/é/fix.dll"
out=$(game_exe="/games/Gâme/$(printf 'Ga\314\202me.exe')" run_game NOTPROTON_DLLSPACE=1 LANG=en_US.UTF-8)
ok "a decomposed exe name is passed composed, as Wine names the process" \
   "$(printf '%s\n' "$out" | grep '^NOTPROTON_PLUGIN_DLLS=' | cut -f2)" "$(printf 'G\303\242me.exe')"
: > "$work/log"
out=$(game_exe="/games/G/a,b.exe" run_game NOTPROTON_DLLSPACE=1)
ok "an exe name the list can't carry leaves nothing to load into" "$(printf '%s\n' "$out" | grep -c '^NOTPROTON_PLUGIN_DLLS=')" "0"
ok "and the log says so" "$(grep -c 'DLLSPACE is skipped as it has no process to load into' "$work/log")" "1"
out=$(game_exe="/games/G/a,b.exe" run_game NOTPROTON_DLL=1)
ok "but the processes the plugin names still get it" \
   "$(printf '%s\n' "$out" | grep '^NOTPROTON_PLUGIN_DLLS=' | cut -f2)" "Real Game.exe,other.exe"
rm -f "$host"

echo "== plugins on by default"
reset
pd="$work/Library/Application Support/notproton/plugin-defaults"
conf 10-dflt.conf <<EOF
[NOTPROTON_DFLT]
label = Default
requires = $work/lib/feat.dylib
inject = 1
env = DFLT_SET=1
EOF
conf 20-dflt-child.conf <<EOF
[NOTPROTON_DFLT_CHILD]
label = Child
depends = NOTPROTON_DFLT
overrides = dchild=n
EOF
conf 30-dflt-off.conf <<EOF
[NOTPROTON_DFLT_OFF]
label = Off value
off = no
overrides = doff=n
EOF
conf 40-dflt-app.conf <<EOF
[NOTPROTON_DFLT_APP]
label = For one game
apps = 220
overrides = dapp=n
EOF
printf 'windows NOTPROTON_DFLT\nwindows NOTPROTON_DFLT_CHILD\nwindows NOTPROTON_DFLT_APP\n' > "$pd"
: > "$work/log"
out=$(run app_id=10)
ok "a row on by default for Windows games is on without a launch option" "$(line "$out" 2)|$(line "$out" 3)" \
   "$work/lib/feat.dylib|DFLT_SET=1"
ok "which the log says" "$(grep -c 'NOTPROTON_DFLT is on by default' "$work/log")" "1"
ok "a sub-option on by default goes in with its parent" "$(line "$out" 1)" "steamclient=n;lsteamclient=b;dchild=n"
out=$(run app_id=220)
ok "a row for some games is on by default for those" "$(line "$out" 1)" "steamclient=n;lsteamclient=b;dchild=n;dapp=n"
out=$(run app_id=10 NOTPROTON_DFLT=0)
ok "a game turns it off with the row's key set to 0" "$(line "$out" 2)|$(line "$out" 3)" "|"
ok "which keeps its sub-option out as well" "$(line "$out" 1)" "steamclient=n;lsteamclient=b"
ok "which the log says" "$(grep -c 'NOTPROTON_DFLT is turned off for this game' "$work/log")" "1"
out=$(run app_id=10 NOTPROTON_DFLT_CHILD=0)
ok "a game can turn the sub-option off on its own" "$(line "$out" 1)|$(line "$out" 2)" \
   "steamclient=n;lsteamclient=b|$work/lib/feat.dylib"
printf 'windows NOTPROTON_DFLT_OFF\n' > "$pd"
out=$(run app_id=10)
ok "a row with an off value is on by default too" "$(line "$out" 1)" "steamclient=n;lsteamclient=b;doff=n"
out=$(run app_id=10 NOTPROTON_DFLT_OFF=no)
ok "and the off value turns it off" "$(line "$out" 1)" "steamclient=n;lsteamclient=b"
printf 'macos NOTPROTON_DFLT_OFF\n' > "$pd"
out=$(run app_id=10)
ok "a macOS line doesn't turn a row on for Windows games" "$(line "$out" 1)" "steamclient=n;lsteamclient=b"
conf 50-dflt-gone.conf <<EOF
[NOTPROTON_DFLT_GONE]
label = Missing for another tool
compatible_with = fex
requires = $work/lib/gone.dylib
inject = 1
EOF
conf 60-dflt-launch.conf <<EOF
[NOTPROTON_DFLT_LAUNCH]
label = Launch choices
launch = Launcher = launcher.exe =
overrides = dlaunch=n
EOF
printf 'windows NOTPROTON_DFLT_GONE\nwindows NOTPROTON_DFLT_LAUNCH\n' > "$pd"
: > "$work/log"
out=$(run app_id=10)
ok "a row with launch choices isn't on by default" "$(line "$out" 1)" "steamclient=n;lsteamclient=b"
ok "a row for another tool says nothing about its missing files" "$(grep -c 'NOTPROTON_DFLT_GONE' "$work/log")" "0"
rm -f "$pd"

echo "== plugins in the config folder"
cfg="$work/cfg/plugins"
mkdir -p "$cfg" "$work/stage-mine"
printf 'mine\n' > "$work/stage-mine/d3d11.dll"
reset
rm -rf "$keep"
cat > "$cfg/50-mine.conf" <<EOF
[NOTPROTON_MINE]
label = Mine
on = 1
stage = $work/stage-mine
overrides = d3d11=n
EOF
out=$(run np_config="$work/cfg" NOTPROTON_MINE=1 verb=waitforexitandrun)
ok "a plugin there stages like one in Application Support" "$(cat "$sys32/d3d11.dll")|$(line "$out" 1)" \
  "mine|steamclient=n;lsteamclient=b;d3d11=n"
restore
rm -rf "$keep"
conf 50-mine.conf <<EOF
[NOTPROTON_MINE]
label = Mine
on = 1
stage = $work/stage
EOF
: > "$work/log"
run np_config="$work/cfg" NOTPROTON_MINE=1 verb=waitforexitandrun > /dev/null
ok "and replaces the file of its name in Application Support" "$(cat "$sys32/d3d11.dll")" "mine"
ok "which the log says" "$(grep -c "plugin 50-mine.conf is read from $cfg, not $feats" "$work/log")" "1"
reset
rm -rf "$keep" "$work/cfg" "$work/stage-mine"

[ "$fail" -eq 0 ] || exit 1
echo "==> featstagecheck: plugins stage into the prefix and extend the overrides"
