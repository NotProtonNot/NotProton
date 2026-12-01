#!/bin/sh
# A launch option named NOTPROTON_ENV_FOO reaches the game as FOO, except where that
# would replace something the launch sets for itself.
set -e
SRC="${1:-$(dirname "$0")/../feats/compat_run.sh}"
[ -f "$SRC" ] || { echo "envpasscheck: $SRC not present, skipped"; exit 0; }

# The reserved names are shared with the plugin loop, so that comes along with it.
block=$(sed -n '/^np_conf_has() {/,/^}$/p; /^np_conf_value() {/,/^}$/p; /^np_conf_values() {/,/^}$/p; /^np_feat_first() {/,/^}$/p; /^np_feat_for_tool() {/,/^}$/p; /^np_env_reserved() {/,/^}$/p; /^np_env_passed=/,/^done$/p' "$SRC")
case "$block" in
  *np_env_reserved*NOTPROTON_ENV_*) ;;
  *) echo "FAIL: the passthrough loop was not found in $SRC"; exit 1 ;;
esac

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
printf '%s\n' "$block" > "$work/block.sh"

forwarded() {
  # shellcheck disable=SC2016 # the block expands inside the child shell, not here
  env -i PATH="$PATH" log=/dev/null "$@" \
    sh -c 'w=$1; . "$w/block.sh"; for n in $np_env_names; do eval "v=\$NOTPROTON_ENV_$n"
      printf "%s\n" "$n=$v"; done' sh "$work" |
    sed -e '/^--env$/d' -e '/^$/d' | LC_ALL=C sort | tr '\n' ' '
}

fail=0
ok() { if [ "$2" = "$3" ]; then echo "  ok    $1"; else
  echo "  FAIL  $1 (want [$3], got [$2])"; fail=1; fi; }

ok "nothing set forwards nothing" "$(forwarded)" ""
ok "one option reaches the game under its own name" \
  "$(forwarded NOTPROTON_ENV_FRAMESCOPE_HZ=60)" "FRAMESCOPE_HZ=60 "
ok "several are each forwarded" \
  "$(forwarded NOTPROTON_ENV_A_ONE=1 NOTPROTON_ENV_B_TWO=2)" "A_ONE=1 B_TWO=2 "
ok "a value with spaces survives" \
  "$(forwarded NOTPROTON_ENV_MSG='two words')" "MSG=two words "
ok "an empty value is still passed" "$(forwarded NOTPROTON_ENV_EMPTY=)" "EMPTY= "

# The launch sets these itself; letting a game replace them breaks it in ways that look
# like NotProton is at fault.
for reserved in CX_ROOT WINEPREFIX PATH HOME STEAM_DYLD_INSERT_LIBRARIES STEAM_COMPAT_APP_ID \
  WINEDLLOVERRIDES WINEMSYNC DYLD_INSERT_LIBRARIES DYLD_LIBRARY_PATH NOTPROTON_FEATURE_DYLIBS \
  NOTPROTON_GAME_CWD CX_APPLEGPTK_LIBD3DSHARED_PATH UID EUID PPID SHELLOPTS BASHOPTS; do
  ok "$reserved is refused" "$(forwarded "NOTPROTON_ENV_$reserved=x")" ""
done
ok "Wine's own settings still pass" \
  "$(forwarded NOTPROTON_ENV_WINEDEBUG=+loaddll NOTPROTON_ENV_WINEESYNC=1)" "WINEDEBUG=+loaddll WINEESYNC=1 "
ok "a name the script uses itself reaches the game as given" \
  "$(forwarded NOTPROTON_ENV_name=HELLO NOTPROTON_ENV_log=x)" "log=x name=HELLO "
ok "a refusal does not stop the rest" \
  "$(forwarded NOTPROTON_ENV_CX_ROOT=x NOTPROTON_ENV_KEEP=yes)" "KEEP=yes "

scoped="$(printf 'NOTPROTON_ENV_SCOPED\tlabel\tS\nNOTPROTON_ENV_SCOPED\tcompatible_with\tnotproton-fex*')"
ok "a row for another tool stays out" \
  "$(forwarded np_conf_feat_table="$scoped" np_tool_name=notproton-26.3 np_flavor=rosetta NOTPROTON_ENV_SCOPED=1 NOTPROTON_ENV_KEEP=yes)" "KEEP=yes "
ok "a row for this tool goes through" \
  "$(forwarded np_conf_feat_table="$scoped" np_tool_name=notproton-fex np_flavor=fex NOTPROTON_ENV_SCOPED=1)" "SCOPED=1 "

# A row's value is as scoped as the row, and a row that says nothing is read as rosetta.
flav="$(printf 'NOTPROTON_ENV_FEXONLY\tlabel\tF\nNOTPROTON_ENV_FEXONLY\tcompatible_with\tfex\nNOTPROTON_ENV_QUIET\tlabel\tQ')"
ok "a flavor matches the layer, not one install of it" \
  "$(forwarded np_conf_feat_table="$flav" np_tool_name=notproton-fex-rosetta np_flavor=fex NOTPROTON_ENV_FEXONLY=1 NOTPROTON_ENV_QUIET=1)" "FEXONLY=1 "
ok "and a row that said nothing goes through on rosetta instead" \
  "$(forwarded np_conf_feat_table="$flav" np_tool_name=notproton-26.3 np_flavor=rosetta NOTPROTON_ENV_FEXONLY=1 NOTPROTON_ENV_QUIET=1)" "QUIET=1 "

# A value row under a toggle takes the toggle's answer rather than falling back on its own.
chain="$(printf 'NOTPROTON_ROOT\tlabel\tR\nNOTPROTON_ROOT\tcompatible_with\tfex\nNOTPROTON_ENV_KID\tlabel\tK\nNOTPROTON_ENV_KID\tdepends\tNOTPROTON_ROOT')"
ok "a value row inherits its parent's answer" \
  "$(forwarded np_conf_feat_table="$chain" np_tool_name=notproton-fex np_flavor=fex NOTPROTON_ENV_KID=1)" "KID=1 "
ok "and loses it where the parent has none" \
  "$(forwarded np_conf_feat_table="$chain" np_tool_name=notproton-26.3 np_flavor=rosetta NOTPROTON_ENV_KID=1)" ""

# The name comes out of a sed capture, so anything that is not a C identifier never
# reaches the eval below it.
ok "a name with a dash is not matched" "$(forwarded 'NOTPROTON_ENV_BAD-NAME=x')" ""
ok "the bare prefix is not matched" "$(forwarded 'NOTPROTON_ENV_=x')" ""

[ "$fail" -eq 0 ] || exit 1
echo "==> envpasscheck: launch options reach the game, reserved names do not"
