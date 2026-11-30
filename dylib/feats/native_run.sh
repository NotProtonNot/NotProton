#!/bin/sh
# Native tool: adds the plugin dylibs to Steam's overlay insert and runs the game.
np_log="$HOME/Library/Application Support/notproton/notproton-native.log"
# Keeps a redirect error out of Steam's log when the support folder is missing.
[ -d "${np_log%/*}" ] || np_log=/dev/null

np_say() {
  echo "$*" >> "$np_log" 2>&1 || true
}

# Same check as np_macho_has_arch in compat_run.sh.
np_macho_has_arch() {
  case "$2" in
    (x86_64) np_mh_le=07000001 np_mh_be=01000007 ;;
    (*) np_mh_le=0c000001 np_mh_be=0100000c ;;
  esac
  np_mh=$(od -An -v -tx1 -N8 "$1" 2>/dev/null | tr -d ' \n')
  case "$np_mh" in
    (cffaedfe"$np_mh_le") return 0 ;;
    (cafebabe*) np_mh_size=20 ;;
    (cafebabf*) np_mh_size=32 ;;
    (*) return 1 ;;
  esac
  np_mh_n=$((0x${np_mh#cafebab?}))
  [ "$np_mh_n" -le 16 ] || np_mh_n=16
  np_mh_i=0
  while [ "$np_mh_i" -lt "$np_mh_n" ]; do
    [ "$(od -An -v -tx1 -j $((8 + np_mh_i * np_mh_size)) -N4 "$1" 2>/dev/null | tr -d ' \n')" \
      != "$np_mh_be" ] || return 0
    np_mh_i=$((np_mh_i + 1))
  done
  return 1
}

[ "${1-}" != getcompatpath ] || { printf '%s\n' "${2-}"; exit 0; }

np_say "=== $(date): native launch of ${STEAM_COMPAT_APP_ID:-unknown} ==="

# Steam passes the manifest's verb before the game's command.
case ${1-} in
  run|waitforexitandrun) shift ;;
esac

# Steam's Stop can't kill a game started through open.
np_open=""
case ${1-} in
  *.app | *.app/)
    if [ -d "$1" ]; then
      np_app=${1%/}
      np_exe=$(/usr/libexec/PlistBuddy -c "Print :CFBundleExecutable" "$np_app/Contents/Info.plist" 2>/dev/null) || np_exe=""
      shift
      if [ -n "$np_exe" ] && [ -x "$np_app/Contents/MacOS/$np_exe" ]; then
        set -- "$np_app/Contents/MacOS/$np_exe" "$@"
      else
        np_open=$np_app
      fi
    fi
    ;;
esac

# Scripts don't have an arch to check.
np_arch=""
if [ -z "$np_open" ] && [ -f "${1-}" ]; then
  np_host=$(uname -m)
  if np_macho_has_arch "$1" "$np_host"; then np_arch=$np_host
  elif np_macho_has_arch "$1" x86_64; then np_arch=x86_64
  fi
fi

# dyld kills the game over an inserted library it can't load, so those are left out.
np_plugins=""
np_rest=${NOTPROTON_PLUGIN_LIBS-}
while [ -n "$np_rest" ]; do
  np_lib=${np_rest%%:*}
  case "$np_rest" in (*:*) np_rest=${np_rest#*:} ;; (*) np_rest="" ;; esac
  [ -n "$np_lib" ] || continue
  if [ ! -f "$np_lib" ]; then
    np_say "skipped $np_lib, it is not there"
  elif [ -n "$np_arch" ] && ! np_macho_has_arch "$np_lib" "$np_arch"; then
    np_say "skipped $np_lib, it has no $np_arch code"
  else
    np_plugins="${np_plugins:+$np_plugins:}$np_lib"
  fi
done

np_inserts=${STEAM_DYLD_INSERT_LIBRARIES-}
[ -z "$np_plugins" ] || np_inserts="${np_inserts:+$np_inserts:}$np_plugins"
np_say "overlay: ${STEAM_DYLD_INSERT_LIBRARIES:-none}"
np_say "plugins: ${np_plugins:-none}"

# Valve launch scripts restore DYLD_INSERT_LIBRARIES from STEAM_DYLD_INSERT_LIBRARIES after bash scrubs it.
if [ -n "$np_inserts" ]; then
  export DYLD_INSERT_LIBRARIES="$np_inserts"
  export STEAM_DYLD_INSERT_LIBRARIES="$np_inserts"
fi

# A bundle with no executable to find still goes through open, which only passes DYLD_* given with --env.
if [ -n "$np_open" ]; then
  if [ -n "$np_inserts" ]; then
    set -- -n -W --env "DYLD_INSERT_LIBRARIES=$np_inserts" -a "$np_open" --args "$@"
  else
    set -- -n -W -a "$np_open" --args "$@"
  fi
  unset np_log np_inserts np_open
  exec open "$@"
fi

unset np_log np_inserts
exec "$@"
