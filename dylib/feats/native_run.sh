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

# Same list as np_env_reserved in compat_run.sh.
np_env_reserved() {
  case "$1" in
    (DYLD_* | PATH | HOME | CX_ROOT | CX_HOME | CX_APPLEGPTK_LIBD3DSHARED_PATH | STEAM_COMPAT_* | \
     STEAM_DYLD_INSERT_LIBRARIES | WINEPREFIX | WINELOADER | WINESERVER | WINEDLLPATH | \
     WINEDLLOVERRIDES | WINEMSYNC | NOTPROTON_* | UID | EUID | PPID | SHELLOPTS | BASHOPTS)
      return 0 ;;
  esac
  return 1
}

np_default_ok() {
  np_conf_has "$np_conf_feat_table" "$1" || return 1
  for np_f in type present stage stage32 overrides patch variants launcher prelaunch postexit; do
    [ -z "$(np_conf_value "$np_conf_feat_table" "$1" "$np_f")" ] || return 1
  done
  np_cwid=$1
  np_cwn=0
  np_cw=""
  while [ -z "$np_cw" ] && [ -n "$np_cwid" ] && [ "$np_cwn" -lt 32 ]; do
    np_cw=$(np_conf_values "$np_conf_feat_table" "$np_cwid" compatible_with
            np_conf_values "$np_conf_feat_table" "$np_cwid" tools)
    np_cwid=$(np_conf_value "$np_conf_feat_table" "$np_cwid" depends)
    np_cwn=$((np_cwn + 1))
  done
  np_for=""
  while IFS= read -r np_pat; do
    [ -n "$np_pat" ] || continue
    for np_t in np-native native; do
      # shellcheck disable=SC2254 # the pattern is a glob, as in compat_run.sh
      case "$np_t" in ($np_pat) np_for=1 ;; esac
    done
  done <<NP_CW
$np_cw
NP_CW
  [ -n "$np_for" ] || return 1
  np_apps=$(np_conf_values "$np_conf_feat_table" "$1" apps)
  [ -z "$np_apps" ] || printf '%s\n' "$np_apps" | grep -qxF -- "${STEAM_COMPAT_APP_ID:-}"
}

np_expand() {
  np_x=$1
  # shellcheck disable=SC2088 # a literal tilde is what is being matched
  case "$np_x" in ("~/"*) np_x="$HOME/${np_x#"~/"}" ;; esac
  np_o=""
  # shellcheck disable=SC2016 # the literal text $HOME is what is being replaced
  while :; do
    case "$np_x" in
      (*'$HOME'*) np_o="$np_o${np_x%%'$HOME'*}$HOME"; np_x=${np_x#*'$HOME'} ;;
      (*) np_o="$np_o$np_x"; break ;;
    esac
  done
}

np_default_env() {
  np_n=${1%%=*}
  case "$np_n" in ("" | [0-9]* | *[!A-Za-z0-9_]*) return 1 ;; esac
  ! np_env_reserved "$np_n" || return 1
  np_expand "${1#*=}"
  eval "np_c=\${$np_n-}"
  # shellcheck disable=SC2154 # eval assigns np_c above
  case "$np_n" in
    (*_PATH) case ":$np_c:" in (*":$np_o:"*) ;; (*) np_o="${np_c:+$np_c:}$np_o" ;; esac ;;
  esac
  np_envs="$np_envs$np_n=$np_o
"
}

np_parent_on() {
  [ "${2:-0}" -lt 32 ] || return 1
  case " $np_applied " in (*" $1 "*) return 0 ;; esac
  np_conf_has "$np_conf_feat_table" "$1" || return 1
  np_pt=$(np_conf_value "$np_conf_feat_table" "$1" type)
  case "$np_pt" in
    (button) ;;
    (?*)
      case "$1" in (NOTPROTON_ENV_?*) ;; (*) return 1 ;; esac
      eval "np_c=\${${1#NOTPROTON_ENV_}-}"
      [ -n "$np_c" ] || return 1 ;;
    (*)
      np_pr=""
      [ "$(np_conf_value "$np_conf_feat_table" "$1" inject)" != 1 ] ||
        np_pr=$(np_conf_values "$np_conf_feat_table" "$1" requires | while IFS= read -r np_req; do
          np_req=$(np_home_path "$np_req")
          [ -f "$np_req" ] && { printf '%s' "$np_req"; break; }
        done)
      if [ -n "$np_pr" ]; then
        case ":$np_plugins:" in (*":$np_pr:"*) ;; (*) return 1 ;; esac
      fi
      np_pe=$(np_conf_values "$np_conf_feat_table" "$1" env)
      [ -n "$np_pe$np_pr" ] || return 1
      while IFS= read -r np_e; do
        [ -n "$np_e" ] || continue
        np_expand "${np_e#*=}"
        eval "np_c=\${${np_e%%=*}-}"
        case "${np_e%%=*}" in
          (*_PATH) case ":$np_c:" in (*":$np_o:"*) ;; (*) return 1 ;; esac ;;
          (*) [ "$np_c" = "$np_o" ] || return 1 ;;
        esac
      done <<NP_ENV
$np_pe
NP_ENV
      ;;
  esac
  np_pd=$(np_conf_value "$np_conf_feat_table" "$1" depends)
  [ -z "$np_pd" ] || np_parent_on "$np_pd" $((${2:-0} + 1))
}

np_applied=""
np_defaults=$(LC_ALL=C sed -n 's/^macos \(NOTPROTON_[A-Z0-9_]*\)$/\1/p' \
  "$HOME/Library/Application Support/notproton/plugin-defaults" 2>/dev/null) || np_defaults=""
np_pass=0
while [ -n "$np_defaults" ] && [ "$np_pass" -lt 32 ]; do
np_pass=$((np_pass + 1))
np_waiting=""
for np_id in $np_defaults; do
  np_default_ok "$np_id" || continue
  np_dep=$(np_conf_value "$np_conf_feat_table" "$np_id" depends)
  if [ -n "$np_dep" ] && ! np_parent_on "$np_dep"; then
    np_waiting="$np_waiting $np_id"
    continue
  fi
  eval "np_v=\${$np_id-}"
  np_on=$(np_conf_value "$np_conf_feat_table" "$np_id" on)
  # shellcheck disable=SC2154 # eval assigns np_v above
  if [ -n "$np_v" ] && [ "$np_v" != "${np_on:-1}" ]; then
    np_say "$np_id is turned off for this game"
    continue
  fi
  np_lib=""
  if [ "$(np_conf_value "$np_conf_feat_table" "$np_id" inject)" = 1 ]; then
    np_lib=$(np_conf_values "$np_conf_feat_table" "$np_id" requires | while IFS= read -r np_req; do
      np_req=$(np_home_path "$np_req")
      [ -f "$np_req" ] && { printf '%s' "$np_req"; break; }
    done)
    if [ -z "$np_lib" ]; then
      np_say "skipped $np_id because a file it requires is missing"
      continue
    elif [ "${np_lib#*:}" != "$np_lib" ]; then
      np_say "skipped $np_id because $np_lib has a colon in its path"
      continue
    elif ! np_macho_has_arch "$np_lib" x86_64 && ! np_macho_has_arch "$np_lib" arm64; then
      np_say "skipped $np_id because $np_lib isn't a macOS library"
      continue
    elif [ -n "$np_arch" ] && ! np_macho_has_arch "$np_lib" "$np_arch"; then
      np_say "skipped $np_id because $np_lib has no $np_arch code"
      continue
    fi
  fi
  np_envs=""
  np_bad=""
  while IFS= read -r np_e; do
    [ -z "$np_e" ] || np_default_env "$np_e" || np_bad=${np_bad:-${np_e%%=*}}
  done <<NP_ENV
$(np_conf_values "$np_conf_feat_table" "$np_id" env)
NP_ENV
  if [ -n "$np_bad" ]; then
    np_say "skipped $np_id because plugins can't set $np_bad"
    continue
  fi
  [ -n "$np_lib$np_envs" ] || continue
  case ":$np_plugins:" in
    (*":$np_lib:"*) ;;
    (*) [ -z "$np_lib" ] || np_plugins="${np_plugins:+$np_plugins:}$np_lib" ;;
  esac
  while IFS= read -r np_e; do
    [ -z "$np_e" ] || export "${np_e%%=*}=${np_e#*=}"
  done <<NP_ENV
$np_envs
NP_ENV
  np_applied="$np_applied $np_id"
  np_say "$np_id is on by default"
done
# shellcheck disable=SC2086 # counting the words
[ "$(printf '%s ' $np_waiting | wc -w)" -lt "$(printf '%s ' $np_defaults | wc -w)" ] || break
np_defaults=$np_waiting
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
