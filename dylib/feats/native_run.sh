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

case ${1-} in
  getcompatpath|getnativepath) printf '%s\n' "${2-}"; exit 0 ;;
esac

# np-conf-reader

np_conf_feat_table=$(np_conf_normalise "$HOME/Library/Application Support/notproton/plugins" "" plugin "$np_config/plugins" 2>/dev/null) ||
  np_conf_feat_table=""

np_port_error() {
  np_say "$np_port: $*"
  printf '%s: %s\n' "$np_port" "$*" >&2
  exit 1
}

np_say "=== $(date): native launch of ${STEAM_COMPAT_APP_ID:-unknown} ==="

# The links under np-native carry the tool name. Recheck the plugin in case it changed.
np_dir=${0%/*}
np_dir=${np_dir%/.}
np_port=""
case $np_dir in
  */np-native/np-port-*) np_port=${np_dir##*/} ;;
esac
if [ -n "$np_port" ]; then
  case ${1-} in
    run|waitforexitandrun|waitforexit) shift ;;
    *) exit 0 ;;
  esac
  [ "$#" -gt 0 ] || exit 0
  np_key=${np_port#np-port-}
  np_scope=${np_key%%-*}
  np_key=NOTPROTON_${np_key#*-}

  # A mod keeps its 64-bit SteamGameId. Its low word is type 1 and the 24-bit base AppID.
  np_game_app=${SteamGameId:-0}
  if [ "${#np_game_app}" -gt 10 ]; then
    np_game_app=$(LC_ALL=C awk 'BEGIN {
      id = ENVIRON["SteamGameId"]
      if (id !~ /^[1-9][0-9]*$/ || length(id) < 19 || length(id) > 20 ||
          (length(id) == 19 && "x" id < "x9223372036854775808") ||
          (length(id) == 20 && "x" id > "x18446744073709551615")) exit 1
      for (i = 1; i <= length(id); i++) low = (low * 10 + substr(id, i, 1)) % 4294967296
      if (low <= 16777216 || low >= 33554432) exit 1
      print low - 16777216
    }') || np_port_error "Invalid Steam mod ID."
  fi
  np_appid=""
  for np_sid in "${STEAM_COMPAT_APP_ID-}" "${SteamAppId-}" "$np_game_app"; do
    case $np_sid in
      ""|0) continue ;;
      0*|*[!0-9]*) np_port_error "Invalid Steam AppID." ;;
    esac
    [ "${#np_sid}" -le 10 ] && [ "$np_sid" -le 4294967295 ] || np_port_error "Invalid Steam AppID."
    [ -n "$np_appid" ] || np_appid=$np_sid
    [ "$np_sid" = "$np_appid" ] || np_port_error "Expected Steam AppID $np_appid, got $np_sid."
  done
  [ -n "$np_appid" ] || np_port_error "Missing Steam AppID."
  [ "$np_scope" = any ] || [ "$np_scope" = "$np_appid" ] || np_port_error "Expected Steam AppID $np_scope, got $np_appid."
  np_target=$(np_conf_value "$np_conf_feat_table" "$np_key" native_port)
  np_apps=$(np_conf_values "$np_conf_feat_table" "$np_key" apps)
  np_patterns=$(np_conf_values "$np_conf_feat_table" "$np_key" present)
  if [ -z "$np_target" ] || { [ -n "$np_apps" ] && ! printf '%s\n' "$np_apps" | grep -Fxq -- "$np_appid"; }; then
    np_port_error "Check $np_key in the plugins folder and restart Steam."
  fi
  np_path=$(printf '%s' "$1" | tr '\134' '/')
  shift
  case /$np_path in
    */_CommonRedist/*|*/legacycompat/*) exit 0 ;;
    *.[Ee][Xx][Ee]) ;;
    *) exit 0 ;;
  esac

  np_real=$(np_conf_value "$np_conf_feat_table" "$np_key" pass_paths)
  np_game=${STEAM_COMPAT_INSTALL_PATH-}
  if [ -z "$np_game" ]; then
    np_game=$(dirname "$np_path")
    # Steam can start a launcher one folder below the game executable.
    if [ -n "$np_real" ] && [ ! -f "$np_game/$np_real" ] && [ -f "$np_game/../$np_real" ]; then
      np_game=$np_game/..
    fi
  fi
  CDPATH="" cd "$np_game" || np_port_error "Cannot open the game folder at $np_game."
  np_game=$PWD
  if [ -n "$np_patterns" ]; then
    np_found=""
    while IFS= read -r np_pattern; do
      # Expand the pattern only under the game directory, keeping spaces literal.
      np_ifs=$IFS
      IFS=""
      for np_file in "$np_game"/$np_pattern; do
        [ ! -f "$np_file" ] || np_found=1
      done
      IFS=$np_ifs
      [ -z "$np_found" ] || break
    done <<NP_PORT_FILES
$np_patterns
NP_PORT_FILES
    [ -n "$np_found" ] || np_port_error "No matching files for $np_key in $np_game."
  fi
  # shellcheck disable=SC2088,SC2016
  case $np_target in
    /*|"~/"*|'$HOME/'*) np_target=$(np_home_path "$np_target") ;;
    *) np_target=$np_game/$np_target ;;
  esac
  if [ ! -x "$np_target" ]; then
    np_port_error "Missing or non-executable target at $np_target. Check native_port in $np_key."
  fi

  if [ -n "$np_real" ]; then
    [ -f "$np_game/$np_real" ] || np_port_error "Cannot find $np_game/$np_real. Check the game installation."
    set -- "$np_game/$np_real" "$np_game" "$@"
  fi
  export SteamAppId="$np_appid"
  case ${SteamGameId-} in ""|0) export SteamGameId="$np_appid" ;; esac
  set -- "$np_target" "$@"
else
  case ${1-} in
    run|waitforexitandrun) shift ;;
  esac
fi

# Steam's Stop can't kill a game started through open.
np_open=""
case ${1-} in
  *.app | *.app/)
    if [ -d "$1" ]; then
      np_app=${1%/}
      np_exe=$(/usr/libexec/PlistBuddy -c "Print :CFBundleExecutable" "$np_app/Contents/Info.plist" 2>/dev/null) || np_exe=""
      np_id=$(/usr/libexec/PlistBuddy -c "Print :CFBundleIdentifier" "$np_app/Contents/Info.plist" 2>/dev/null) || np_id=""
      shift
      # macOS kills Apple's own apps unless launchd starts them.
      case "$np_app" in (/System/*) np_exe="" ;; esac
      if [ -n "$np_exe" ] && [ -x "$np_app/Contents/MacOS/$np_exe" ]; then
        set -- "$np_app/Contents/MacOS/$np_exe" "$@"
      elif [ -n "$np_port" ]; then
        np_port_error "Cannot find the bundle executable in $np_app."
      else
        np_open=$np_app
      fi
    fi
    ;;
esac

if [ -n "$np_port" ] && [ ! -f "$1" ]; then
  np_port_error "Expected an executable or .app at $1."
fi

# Steam spawns this script x86_64 first, so uname -m says x86_64 here even on Apple silicon.
np_native=x86_64
[ "$(sysctl -n hw.optional.arm64 2>/dev/null)" != 1 ] || np_native=arm64

# Steam opens an app through LaunchServices and spawns a bare binary x86_64 first; same order here.
np_order="x86_64 arm64"
if [ -n "${np_app-}" ] && [ -z "$np_open" ]; then
  np_plist="$np_app/Contents/Info.plist"
  np_order=""
  np_i=0
  while np_a=$(/usr/libexec/PlistBuddy -c "Print :LSArchitecturePriority:$np_i" "$np_plist" 2>/dev/null); do
    np_order="$np_order $np_a"
    np_i=$((np_i + 1))
  done
  np_order="$np_order $np_native x86_64"
  # Open using Rosetta in Finder's Get Info.
  if [ -n "$np_id" ] && [ "$np_native" = arm64 ]; then
    np_pick=$(/usr/libexec/PlistBuddy -c "Print :Architectures(arm64):$np_id:1" \
      "$HOME/Library/Preferences/com.apple.LaunchServices/com.apple.LaunchServices.plist" 2>/dev/null) || np_pick=""
    [ -z "$np_pick" ] || np_order="$np_pick $np_order"
  fi
fi

# Scripts don't have an arch to check.
np_arch=""
if [ -z "$np_open" ] && [ -f "${1-}" ]; then
  for np_a in $np_order; do
    [ "$np_a" = x86_64 ] || [ "$np_a" = "$np_native" ] || continue
    if np_macho_has_arch "$1" "$np_a"; then np_arch=$np_a; break; fi
  done
fi

np_owned=$(
  np_conf_ids "$np_conf_feat_table" | while IFS= read -r np_id; do
    [ "$(np_conf_value "$np_conf_feat_table" "$np_id" inject)" = 1 ] || continue
    np_conf_values "$np_conf_feat_table" "$np_id" requires | while IFS= read -r np_req; do
      np_home_path "$np_req"
      echo
    done
  done
)

# dyld kills the game over an inserted library it can't load, so those are left out.
np_plugins=""
np_rest=${NOTPROTON_PLUGIN_LIBS-}
while [ -n "$np_rest" ]; do
  np_lib=${np_rest%%:*}
  case "$np_rest" in (*:*) np_rest=${np_rest#*:} ;; (*) np_rest="" ;; esac
  [ -n "$np_lib" ] || continue
  if ! printf '%s\n' "$np_owned" | grep -qxF -- "$np_lib"; then
    np_say "skipped $np_lib, no installed plugin injects it"
  elif [ ! -f "$np_lib" ]; then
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

# dyld drops DYLD_INSERT_LIBRARIES for a hardened game that doesn't allow it.
if [ -n "$np_arch" ] && [ -n "$np_inserts" ]; then
  np_cs=$(codesign -dv --entitlements - --xml "$1" 2>&1) || np_cs=""
  if printf '%s\n' "$np_cs" | grep -q '^CodeDirectory.*flags=.*runtime' \
    && ! printf '%s' "$np_cs" | grep -q 'allow-dyld-environment-variables'; then
    np_say "hardened runtime without allow-dyld-environment-variables, so the overlay and plugins won't load"
  fi
fi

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

[ -z "$np_arch" ] || np_say "arch: $np_arch"
unset np_log np_open
# exec from a Rosetta shell keeps x86_64. arch is SIP-protected, so DYLD_* has to go in with -e.
if [ -n "$np_arch" ]; then
  if [ -n "$np_inserts" ]; then
    set -- -e "DYLD_INSERT_LIBRARIES=$np_inserts" "$@"
  fi
  set -- "$(command -v arch || echo /usr/bin/arch)" -"$np_arch" "$@"
fi
np_ownlaunch="$HOME/Library/Application Support/notproton/ownlaunch"
if [ -x "$np_ownlaunch" ] && [ "${1#/}" != "$1" ]; then
  # Hardening doesn't solve the issue if SIP is disabled.
  [ -z "$np_inserts" ] || [ -n "$np_arch" ] || set -- "DYLD_INSERT_LIBRARIES=$np_inserts" "$@"
  unset np_inserts DYLD_INSERT_LIBRARIES
  exec "$np_ownlaunch" "$@"
fi
unset np_inserts np_ownlaunch
exec "$@"
