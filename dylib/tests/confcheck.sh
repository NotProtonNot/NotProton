#!/bin/sh
# The run script's descriptor reader, against the corpus in conf-fixtures. The same
# corpus judges webpatch.c's reader through confdump, so the two cannot drift: what
# the panel offers and what a launch does come from one grammar.
set -e
SRC="${1:-$(dirname "$0")/../feats/compat_run.sh}"
FIX="${2:-$(dirname "$0")/conf-fixtures}"
[ -f "$SRC" ] || { echo "confcheck: $SRC not present, skipped"; exit 0; }
[ -d "$FIX" ] || { echo "confcheck: $FIX not present, skipped"; exit 0; }

# Taken from the shipped script rather than copied, so this checks what actually runs.
fn=$(sed -n '/^np_conf_normalise() (/,/^)$/p' "$SRC")
[ -n "$fn" ] || { echo "FAIL: np_conf_normalise not found in $SRC"; exit 1; }
eval "$fn"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# Check new entries even before the fixture corpus includes them.
awk -F'"' '/^static const char \*const kSuppressedPlugins\[\]/,/^};/ { if (NF > 1) print $2 }' \
  "$(dirname "$SRC")/conf.c" | sort > "$work/suppressed-c"
printf '%s\n' "$fn" | awk -F'"' '/suppressed\["/ { print $2 }' | sort > "$work/suppressed-sh"
diff -u "$work/suppressed-c" "$work/suppressed-sh"

{
  np_conf_normalise "$FIX/plugins" plugins plugin
  np_conf_normalise "$FIX/variants" variants variant
} > "$work/got"
grep -v '^#' "$FIX/EXPECTED" | grep -v '^$' > "$work/want"

lookups=$(awk '/^np_conf_value\(\) \{/ { on = 1 } on { print } on && /^np_conf_has\(\) \{/ { last = 1 } last && /^\}/ { exit }' "$SRC")
eval "$lookups"
table=$(printf '2.1\tsrc\told\n2.10\tsrc\tnew\n10\tsrc\tten\n')
if [ "$(np_conf_value "$table" 2.10 src)" != new ] || [ -n "$(np_conf_values "$table" 010 src)" ] \
  || np_conf_has "$table" 1e1; then
  echo "FAIL: numeric-looking ids match each other"; exit 1
fi

if ! diff -u "$work/want" "$work/got" > "$work/diff"; then
  echo "FAIL: the run script does not read the corpus as EXPECTED says"
  head -40 "$work/diff"
  exit 1
fi
lines=$(grep -c . "$work/got")

x="$FIX/xdg"
{
  log="$work/log" np_conf_normalise "$x/base/plugins" "" plugin "$x/over/plugins"
  log="$work/log" np_conf_normalise "$x/base/variants" "" variant "$x/over/variants"
} > "$work/got"
grep -v '^#' "$x/EXPECTED" | grep -v '^$' > "$work/want"
if ! diff -u "$work/want" "$work/got" > "$work/diff"; then
  echo "FAIL: the run script does not merge the config folder as xdg/EXPECTED says"
  head -40 "$work/diff"
  exit 1
fi
if ! grep -qxF "=== plugin 10-shared.conf is read from $x/over/plugins, not $x/base/plugins ===" "$work/log"; then
  echo "FAIL: a config file replacing one in Application Support is not logged"
  exit 1
fi
if [ "$(np_conf_normalise "$x/base/plugins" "" plugin "$x/base/plugins")" != "$(np_conf_normalise "$x/base/plugins" "" plugin)" ]; then
  echo "FAIL: a config folder that is Application Support itself is read twice"
  exit 1
fi

lookup() {
  sed -n '/^np_config="[$]{XDG_CONFIG_HOME-}"$/,/^case "[$]np_config" in/p' "$1"
}
confdump=${3-}
[ -n "$(lookup "$SRC")" ] || { echo "FAIL: the config folder lookup not found in $SRC"; exit 1; }
for xdg in unset "" relative/dir /abs/dir; do
  case $xdg in
    (unset) want=/h/.config/notproton; set -- env -u XDG_CONFIG_HOME HOME=/h ;;
    (/*) want=$xdg/notproton; set -- env HOME=/h XDG_CONFIG_HOME="$xdg" ;;
    (*) want=/h/.config/notproton; set -- env HOME=/h XDG_CONFIG_HOME="$xdg" ;;
  esac
  # shellcheck disable=SC2016 # expanded by the inner shell
  got=$("$@" sh -c "$(lookup "$SRC")"'
printf "%s/notproton" "$np_config"')
  [ "$got" = "$want" ] || { echo "FAIL: ${SRC##*/} puts the config folder at $got for XDG_CONFIG_HOME=$xdg, not $want"; exit 1; }
  if [ -n "$confdump" ]; then
    got=$("$@" "$confdump" --config /h)
    [ "$got" = "$want" ] || { echo "FAIL: np_config_path gives $got for XDG_CONFIG_HOME=$xdg, not $want"; exit 1; }
  fi
done

echo "==> confcheck: $lines normalised lines match EXPECTED, the config folder merges"
