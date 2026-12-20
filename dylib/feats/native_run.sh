#!/bin/sh
# Native tool: adds the plugin dylibs to Steam's overlay insert and runs the game.
np_log="$HOME/Library/Application Support/notproton/notproton-native.log"
# Keeps a redirect error out of Steam's log when the support folder is missing.
[ -d "${np_log%/*}" ] || np_log=/dev/null

np_say() {
  echo "$*" >> "$np_log" 2>&1 || true
}

# np-plugin-rules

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
      np_id=$(/usr/libexec/PlistBuddy -c "Print :CFBundleIdentifier" "$np_app/Contents/Info.plist" 2>/dev/null) || np_id=""
      shift
      # macOS kills Apple's own apps unless launchd starts them.
      case "$np_app" in (/System/*) np_exe="" ;; esac
      if [ -n "$np_exe" ] && [ -x "$np_app/Contents/MacOS/$np_exe" ]; then
        set -- "$np_app/Contents/MacOS/$np_exe" "$@"
      else
        np_open=$np_app
      fi
    fi
    ;;
esac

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

# np-conf-reader

np_conf_feat_table=$(np_conf_normalise "$HOME/Library/Application Support/notproton/plugins" "" plugin "$np_config/plugins" 2>/dev/null) ||
  np_conf_feat_table=""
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

np_tool_name=np-native
np_flavor=native
np_feat_os=macos
np_support="$HOME/Library/Application Support/notproton"
np_saved_libs=$np_plugins
app_id=${STEAM_COMPAT_APP_ID-}
np_feat_defaults=$(np_feat_defaults_read)

np_native_on() {
  [ "$2" -le 32 ] || return 1
  np_conf_has "$np_conf_feat_table" "$1" || return 1
  case " $np_skipped " in (*" $1 "*) return 1 ;; esac
  np_feat_for_tool "$1" || return 1
  if [ "$2" -eq 0 ] || [ "$(np_feat_first "$1" type)" != button ]; then
    np_feat_switched "$1" || return 1
  fi
  np_feat_adep=$(np_feat_first "$1" depends)
  [ -z "$np_feat_adep" ] || np_native_on "$np_feat_adep" $(($2 + 1))
}

np_default_load() {
  np_lib=""
  if [ "$(np_feat_first "$1" inject)" = 1 ]; then
    np_lib=$(np_feat_requires "$1")
    if [ -z "$np_lib" ]; then
      np_why="a file it requires is missing"
    elif [ "${np_lib#*:}" != "$np_lib" ]; then
      np_why="$np_lib has a colon in its path"
    elif ! np_macho_has_arch "$np_lib" x86_64 && ! np_macho_has_arch "$np_lib" arm64; then
      np_why="$np_lib isn't a macOS library"
    elif [ -n "$np_arch" ] && ! np_macho_has_arch "$np_lib" "$np_arch"; then
      np_why="$np_lib has no $np_arch code"
    else
      np_why=""
    fi
    if [ -n "$np_why" ]; then
      [ -n "${np_quiet-}" ] || np_say "skipped $1 because $np_why"
      return 1
    fi
  fi
  np_envs=""
  while IFS= read -r np_e; do
    [ -z "$np_e" ] || np_default_env "$np_e"
  done <<NP_ENV
$(np_conf_values "$np_conf_feat_table" "$1" env)
NP_ENV
}

np_default_env() {
  np_n=${1%%=*}
  np_o=$(np_feat_env_expand "$1")
  np_o=${np_o#*=}
  eval "np_c=\${$np_n-}"
  # shellcheck disable=SC2154 # eval assigns np_c above
  case "$np_n" in
    (*_PATH) case ":$np_c:" in (*":$np_o:"*) ;; (*) np_o="${np_c:+$np_c:}$np_o" ;; esac ;;
  esac
  np_envs="$np_envs$np_n=$np_o
"
}

np_skipped=""
for np_id in $np_feat_defaults; do
  np_feat_defaulted "$np_id" || continue
  if ! np_native_on "$np_id" 0; then
    eval "np_v=\${$np_id-}"
    # shellcheck disable=SC2154 # eval assigns np_v above
    [ -z "$np_v" ] || np_feat_switched "$np_id" || np_say "$np_id is turned off for this game"
    continue
  fi
  np_default_load "$np_id" || np_skipped="$np_skipped $np_id"
done
np_quiet=1
for np_id in $np_feat_defaults; do
  np_feat_defaulted "$np_id" || continue
  np_native_on "$np_id" 0 || continue
  np_default_load "$np_id" || continue
  case ":$np_plugins:" in
    (*":$np_lib:"*) ;;
    (*) [ -z "$np_lib" ] || np_plugins="${np_plugins:+$np_plugins:}$np_lib" ;;
  esac
  while IFS= read -r np_e; do
    [ -z "$np_e" ] || export "${np_e%%=*}=${np_e#*=}"
  done <<NP_ENV
$np_envs
NP_ENV
  np_say "$np_id is on by default"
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

# open only passes the environment given with --env.
if [ -n "$np_open" ]; then
  set -- -a "$np_open" --args "$@"
  for np_n in $(np_conf_ids "$np_conf_feat_table" | while IFS= read -r np_id; do
      np_conf_values "$np_conf_feat_table" "$np_id" env | sed 's/=.*//'
    done | LC_ALL=C sort -ru); do
    ! np_env_reserved "$np_n" || continue
    eval "np_v=\${$np_n+1}"
    [ -z "$np_v" ] || eval "set -- --env \"$np_n=\${$np_n}\" \"\$@\""
  done
  [ -z "$np_inserts" ] || set -- --env "DYLD_INSERT_LIBRARIES=$np_inserts" "$@"
  set -- -n -W "$@"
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
