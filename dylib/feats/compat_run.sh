#!/bin/sh
# notproton CrossOver compatibility tool shim
set -e

verb="$1"
shift || true

# hook_launch.c passes the launch options through a shell before this script runs, matching
# Linux Steam. A NAME=value option placed ahead of %command% is an environment variable,
# and anything after %command% is a launch argument passed to the game.
launch_args="$*"

case "$verb" in
  getcompatpath)
    printf '%s\n' "$STEAM_COMPAT_DATA_PATH"
    exit 0
    ;;
esac

np_support="$HOME/Library/Application Support/notproton"
# Kept in sync with np_config_path in file.c.
np_config="${XDG_CONFIG_HOME-}"
case "$np_config" in (/*) ;; (*) np_config="$HOME/.config" ;; esac
np_config="$np_config/notproton"
iconmaker="$np_support/iconmaker"
ownlaunch="$np_support/ownlaunch"

find_client_root() {
  client_root="$1"
  while [ -n "$client_root" ] && [ "$client_root" != "/" ] && [ ! -d "$client_root/appcache" ]; do
    client_root=$(dirname "$client_root")
  done
}

read_app_meta() {
  appinfo_tool="$np_support/appinfo"
  appinfo_vdf="$client_root/appcache/appinfo.vdf"
  [ -f "$appinfo_vdf" ] || appinfo_vdf="$client_root/appcache/appinfo"
  meta_name=""
  meta_icon=""
  meta_clienticon=""
  if [ -x "$appinfo_tool" ] && [ -e "$appinfo_vdf" ]; then
    meta=$("$appinfo_tool" "$appinfo_vdf" "$app_id" 2>> "$log") || meta=""
    meta_name=$(printf '%s\n' "$meta" | sed -n 's/^name=//p')
    meta_icon=$(printf '%s\n' "$meta" | sed -n 's/^icon=//p')
    meta_clienticon=$(printf '%s\n' "$meta" | sed -n 's/^clienticon=//p')
    case "$meta_icon" in *[!0-9a-f]*) meta_icon="" ;; esac
    case "$meta_clienticon" in *[!0-9a-f]*) meta_clienticon="" ;; esac
  fi
  # appinfo has no entry for a non-Steam shortcut
  if [ -z "$meta_name" ] && [ -x "$appinfo_tool" ] && [ "$app_id" -gt 2147483647 ] 2>/dev/null; then
    meta_name=$("$appinfo_tool" --shortcut "$client_root/userdata" "$app_id" ${SteamUser:+"$SteamUser"} 2>> "$log" | sed -n 's/^name=//p') || meta_name=""
  fi
}

resolve_icon() {
  set +e
  art_dir="$client_root/appcache/librarycache/$app_id"
  art=""
  ico=""
  if [ -n "$meta_clienticon" ]; then
    ico="$icon_root/clienticon-$meta_clienticon.ico"
    absent="$icon_root/clienticon-$meta_clienticon.absent"
    failed="$icon_root/clienticon-$meta_clienticon.failed"
    find "$icon_root" -maxdepth 1 -name 'clienticon-*'   ! -name "clienticon-$meta_clienticon.*" -delete 2>/dev/null || true
    [ ! -f "$absent" ] || find "$absent" -mtime +14 -delete 2>/dev/null || true
    [ ! -f "$failed" ] || find "$failed" -mmin +60 -delete 2>/dev/null || true
    if [ ! -s "$ico" ] && [ ! -f "$absent" ] && [ ! -f "$failed" ]; then
      url="https://shared.fastly.steamstatic.com/community_assets/images/apps/$app_id/$meta_clienticon.ico"
      code=$(curl -fsL --connect-timeout 5 --max-time 20 -w '%{http_code}' -o "$ico.new" "$url" 2>>"$log")
      magic=$(od -An -tx1 -N4 "$ico.new" 2>/dev/null | tr -d ' \n')
      if [ "$magic" = "00000100" ]; then
        mv -f "$ico.new" "$ico"
        echo "fetched client icon $meta_clienticon" >> "$log" 2>&1 || true
      else
        rm -f "$ico.new"
        if [ "$code" = "404" ]; then
          : > "$absent"
          echo "no client icon published for $meta_clienticon" >> "$log" 2>&1 || true
        else
          : > "$failed"
          echo "client icon fetch for $meta_clienticon failed (http ${code:-none}), will retry in an hour" >> "$log" 2>&1 || true
        fi
      fi
    fi
    [ -s "$ico" ] && art="$ico"
  fi
  if [ -z "$art" ] && [ -n "$meta_icon" ] && [ -f "$art_dir/$meta_icon.jpg" ]; then
    art="$art_dir/$meta_icon.jpg"
  fi
  if [ -z "$art" ]; then
    art=$(find "$art_dir" -maxdepth 1 -type f -name '*.jpg' 2>/dev/null |   grep -E '/[0-9a-f]{40}\.jpg$' | head -1)
  fi
  # Capsule art (horrible) fallback if no icon at all exists...
  if [ -z "$art" ]; then
    for name in library_600x900.jpg library_capsule.jpg library_header.jpg header.jpg; do
      found=$(find "$art_dir" -name "$name" 2>/dev/null | head -1)
      [ -n "$found" ] && { art="$found"; break; }
    done
  fi
  # non-Steam shortcuts have no art, so (as a temporary measure while I think of
  # better ways to solve for this) let's use the icon in the EXE itself instead.
  if [ -z "$art" ] && [ -f "$target" ]; then
    case "$(printf '%s' "$target" | tr '[:upper:]' '[:lower:]')" in
      *.exe) art="$target" ;;
    esac
  fi
  icon_source=""
  if [ -n "$art" ]; then
    icon_source="margin $art $(stat -f %m "$art" 2>/dev/null || echo 0)"
  fi
  icon_cache="$icon_root/game.icns"
  icon_status=1
  if [ -n "$art" ] && [ -s "$icon_cache" ] &&   [ "$(cat "$icon_root/notproton-icon.source" 2>/dev/null)" =   "$icon_source" ]; then
    icon_status=0
    echo "icon reused from $art" >> "$log" 2>&1 || true
  elif [ -n "$art" ] && [ -x "$iconmaker" ]; then
    if "$iconmaker" "$art" "$icon_cache" >> "$log" 2>&1; then
      icon_status=0
      printf '%s\n' "$icon_source" > "$icon_root/notproton-icon.source"
      echo "icon built from $art" >> "$log" 2>&1 || true
    elif [ "$art" = "$ico" ]; then
      # A cached .ico that iconmaker rejects is corrupt and passes the size
      # guard on every launch, so drop it to force a clean fetch next time.
      rm -f "$ico"
      echo "discarded unreadable client icon $meta_clienticon" >> "$log" 2>&1 || true
      clienticon=$meta_clienticon
      meta_clienticon=""
      resolve_icon
      icon_status=$?
      meta_clienticon=$clienticon
    fi
  fi
  set -e
  return $icon_status
}

lsregister="/System/Library/Frameworks/CoreServices.framework/Versions/A"
lsregister="$lsregister/Frameworks/LaunchServices.framework/Support/lsregister"
plistbuddy=/usr/libexec/PlistBuddy
lsappinfo=/usr/bin/lsappinfo
osascript=/usr/bin/osascript
games_arg="  <key>LSApplicationCategoryType</key><string>public.app-category.games</string>"
# display name, bundle ID, executable, extra keys
# UIDesignRequiresCompatibility: Wine's title bar is transparent when built with the macOS 26 SDK
bundle_plist() {
  cat <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleName</key><string>$game_name_xml</string>
  <key>CFBundleDisplayName</key><string>$1</string>
  <key>CFBundleIdentifier</key><string>$2</string>
  <key>CFBundleExecutable</key><string>$3</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>UIDesignRequiresCompatibility</key><true/>
  <key>NSPrincipalClass</key><string>NSApplication</string>
  <key>NSMicrophoneUsageDescription</key><string>This game would like to access your microphone.</string>
  <key>NSCameraUsageDescription</key><string>This game would like to access your camera.</string>
  <key>NSLocalNetworkUsageDescription</key><string>This game would like to access devices on your local network.</string>
$4
$icon_arg
</dict>
</plist>
PLIST
}
np_game_names() {
  # shellcheck disable=SC1003 # the pair deletes a literal backslash, not a quote
  bundle_name=$(printf '%s' "$game_name" | tr -d '/:"`$\\')
  bundle_name=${bundle_name#"${bundle_name%%[!.]*}"}
  if np_short=$(printf '%s' "$bundle_name" | LC_ALL=en_US.UTF-8 cut -c1-60 2>/dev/null); then
    bundle_name=$np_short
  fi
  [ -n "$bundle_name" ] || bundle_name="Steam Game"
  game_name_xml=$(printf '%s' "$game_name" | sed -e 's/&/\&amp;/g' -e 's/</\&lt;/g' -e 's/>/\&gt;/g')
}
np_game_running() {
  [ -n "$("$lsappinfo" find bundleid="com.notproton.launcher.$1" 2>/dev/null)" ]
}
np_game_mode() {
  # shellcheck disable=SC2016 # $ is JavaScript here
  "$osascript" -l JavaScript -e 'ObjC.import("Foundation");function run(a){if(!$.NSURL.fileURLWithPath(a[0]).setResourceValueForKeyError(a[1]==="off","_NSURLApplicationPrefersGameModeDisabledKey",$()))throw "not set"}' "$1" "$2"
}
np_game_mode_by_key() {
  np_macos=$(sw_vers -productVersion 2>/dev/null | cut -d. -f1)
  [ "${np_macos:-0}" -ge 26 ] 2>/dev/null
}
np_handoff() {
  # shellcheck disable=SC2016 # $1 is for the launcher
  printf 'case "$1" in\n  ""|-psn_*) exec /usr/bin/open "%s" ;;\nesac\n' "$1"
}
np_tile() {
  mkdir -p "$1/MacOS" &&
    bundle_plist "$game_name_xml" "com.notproton.game.$2" launcher "$games_arg" > "$1/Info.plist" &&
    printf '#!/bin/sh\nexec /usr/bin/open "%s"\n' "$3" > "$1/MacOS/launcher" &&
    chmod +x "$1/MacOS/launcher"
}

case "$verb" in
  shortcut-icons)
    app_id="$1"
    case "$app_id" in ''|0|*[!0-9]*) exit 1 ;; esac
    case "$2" in /*) ;; *) exit 1 ;; esac
    find_client_root "$2"
    icon_root="$np_support/shortcut-icons/$app_id"
    mkdir -p "$icon_root"
    log="$icon_root/icon.log"
    : > "$log"
    target=""
    read_app_meta
    resolve_icon && "$iconmaker" --shortcuts "$app_id" "$icon_cache" "$2/steam.icns" >> "$log" 2>&1 || true
    exit 0
    ;;
  shortcut-fix)
    app_id="$1"
    game_id="$2"
    case "$app_id" in ''|*[!0-9]*) exit 1 ;; esac
    [ "${#app_id}" -le 10 ] && [ "$app_id" -gt 2147483647 ] && [ "$app_id" -le 4294967295 ] || exit 1
    case "$game_id" in ''|*[!0-9]*) exit 1 ;; esac
    [ "${#game_id}" -le 20 ] || exit 1
    case "$3" in /*) ;; *) exit 1 ;; esac
    icon_root="$np_support/shortcut-icons/$app_id"
    mkdir -p "$icon_root"
    log="$icon_root/icon.log"
    : > "$log"
    stock=$(printf '#!/bin/bash\n# autogenerated file - do not edit\n\nopen steam://run/%s\n\n.' "$((app_id - 4294967296))")
    for b in "$HOME/Applications"/*.app "$HOME/Desktop"/*.app; do
      run="$b/Contents/MacOS/run.sh"
      icon="$b/Contents/Resources/shortcut.icns"
      icon_new="$b/Contents/Resources/shortcut.notproton.icns"
      [ ! -L "$b" ] && [ -f "$run" ] && [ ! -L "$run" ] || continue
      [ "$(cat "$run"; printf .)" = "$stock" ] || continue
      if [ -f "$icon" ] && [ ! -L "$icon" ] && [ "$(od -An -c -N2 "$icon" | tr -d ' ')" = MZ ]; then
        if "$iconmaker" "$icon" "$icon_new" >> "$log" 2>&1 || cp "$3/steam.icns" "$icon_new" 2>> "$log"; then
          mv -f "$icon_new" "$icon"
        else
          rm -f "$icon_new"
        fi
      fi
      printf '#!/bin/bash\n# autogenerated file - do not edit\n\nopen steam://rungameid/%s\n\n' "$game_id" > "$run.notproton" &&
        chmod 755 "$run.notproton" && mv -f "$run.notproton" "$run" && touch "$b" &&
        echo "shortcut $b opens steam://rungameid/$game_id" >> "$log" 2>&1 || true
    done
    exit 0
    ;;
  game-tile)
    app_id="$1"
    case "$app_id" in ''|0|*[!0-9]*) exit 1 ;; esac
    case "$2" in ''|0|*[!0-9]*) exit 1 ;; esac
    case "$3" in /*) ;; *) exit 1 ;; esac
    loader_root="$3"
    [ -d "$loader_root" ] || exit 1
    exec 7>> "$loader_root/.lock"
    /usr/bin/lockf -s -t 0 7 || exit 0
    ! np_game_running "$app_id" || exit 0
    steam_url="steam://rungameid/$2"
    runner_app=""
    for b in "$loader_root"/runner/lib/wine/*-unix/wine.app; do
      if [ "$("$plistbuddy" -c 'Print :CFBundleIdentifier' "$b/Contents/Info.plist" 2>/dev/null)" = "com.notproton.launcher.$app_id" ]; then
        runner_app=$b
      fi
    done
    if [ -n "$runner_app" ]; then
      info="$runner_app/Contents/Info.plist"
      if np_game_mode_by_key; then
        changed=""
        if "$plistbuddy" -c 'Print :LSApplicationCategoryType' "$info" > /dev/null 2>&1; then
          "$plistbuddy" -c 'Delete :LSApplicationCategoryType' "$info" && changed=1
        fi
        if [ "$("$plistbuddy" -c 'Print :LSSupportsGameMode' "$info" 2>/dev/null)" != true ]; then
          { "$plistbuddy" -c 'Add :LSSupportsGameMode bool true' "$info" 2> /dev/null ||
            "$plistbuddy" -c 'Set :LSSupportsGameMode true' "$info"; } && changed=1
        fi
        [ -z "$changed" ] || "$lsregister" -f "$runner_app" || true
      fi
      game_name=$("$plistbuddy" -c 'Print :CFBundleName' "$info" 2> /dev/null) || game_name=""
      np_game_names
      tile="$loader_root/$bundle_name.app"
      if [ "$("$plistbuddy" -c 'Print :CFBundleIdentifier' "$tile/Contents/Info.plist" 2>/dev/null)" != "com.notproton.game.$app_id" ] ||
         [ "$("$plistbuddy" -c 'Print :LSApplicationCategoryType' "$tile/Contents/Info.plist" 2>/dev/null)" != public.app-category.games ] ||
         [ ! -x "$tile/Contents/MacOS/launcher" ]; then
        stage=$(mktemp -d "$loader_root/.build.XXXXXX")
        mkdir -p "$stage/Tile.app/Contents/Resources"
        icon_arg=""
        if cp "$runner_app/Contents/Resources/game.icns" "$stage/Tile.app/Contents/Resources/game.icns" 2> /dev/null; then
          icon_arg="  <key>CFBundleIconFile</key><string>game</string>"
        fi
        if np_tile "$stage/Tile.app/Contents" "$app_id" "$steam_url" && rm -rf "$tile" && mv "$stage/Tile.app" "$tile"; then
          "$lsregister" -f "$tile" || true
        fi
        rm -rf "$stage"
      fi
      for b in "$loader_root"/*.app "$loader_root"/.[!.]*.app; do
        if [ "$b" != "$tile" ] && { [ -e "$b" ] || [ -L "$b" ]; }; then rm -rf "$b"; fi
      done
    else
      for b in "$loader_root"/*.app; do
        info="$b/Contents/Info.plist"
        script="$b/Contents/MacOS/launcher"
        if [ "$("$plistbuddy" -c 'Print :CFBundleIdentifier' "$info" 2>/dev/null)" != "com.notproton.launcher.$app_id" ] ||
           [ "$("$plistbuddy" -c 'Print :CFBundleExecutable' "$info" 2>/dev/null)" != launcher ]; then
          continue
        fi
        changed=""
        if [ "$(head -n 1 "$script" 2> /dev/null)" = "#!/bin/sh" ] && ! grep -q 'steam://rungameid/' "$script"; then
          { echo '#!/bin/sh'; np_handoff "$steam_url"; sed 1d "$script"; } > "$script.new" &&
            chmod 755 "$script.new" && mv -f "$script.new" "$script" && changed=1
        fi
        if ! "$plistbuddy" -c 'Print :LSApplicationCategoryType' "$info" > /dev/null 2>&1; then
          "$plistbuddy" -c 'Add :LSApplicationCategoryType string public.app-category.games' "$info" && changed=1
        fi
        [ -z "$changed" ] || "$lsregister" -f "$b" || true
      done
    fi
    exit 0
    ;;
  game-untile)
    app_id="$1"
    case "$app_id" in ''|0|*[!0-9]*) exit 1 ;; esac
    case "$2" in /*) ;; *) exit 1 ;; esac
    loader_root="$2"
    [ -d "$loader_root" ] || exit 1
    np_game_mode_by_key || exit 0
    exec 7>> "$loader_root/.lock"
    /usr/bin/lockf -s -t 0 7 || exit 0
    ! np_game_running "$app_id" || exit 0
    for b in "$loader_root"/runner/lib/wine/*-unix/wine.app "$loader_root"/*.app "$loader_root"/.[!.]*.app; do
      info="$b/Contents/Info.plist"
      case "$("$plistbuddy" -c 'Print :CFBundleIdentifier' "$info" 2>/dev/null)" in
        "com.notproton.launcher.$app_id"|"com.notproton.game.$app_id") ;;
        *) continue ;;
      esac
      if "$plistbuddy" -c 'Print :LSApplicationCategoryType' "$info" > /dev/null 2>&1; then
        "$plistbuddy" -c 'Delete :LSApplicationCategoryType' "$info" && { "$lsregister" -f "$b" || true; }
      fi
    done
    exit 0
    ;;
esac

# cxcompatdb resolves its database through CX_HOME and logs an error for
# every module loaded without it :(
export CX_HOME="$HOME/Library/Application Support/CrossOver"
np_flavor=""
np_build=""
CDPATH=''
np_tool_dir=$(cd -- "$(dirname -- "$0")" 2>/dev/null && pwd) || np_tool_dir=""
np_tool_name=$(basename -- "${np_tool_dir:-.}")
if [ -n "$np_tool_dir" ] && [ -r "$np_tool_dir/flavor" ]; then
  read -r np_flavor < "$np_tool_dir/flavor" || np_flavor=""
fi
if [ -n "$np_tool_dir" ] && [ -r "$np_tool_dir/build" ]; then
  read -r np_build < "$np_tool_dir/build" || np_build=""
fi
case "$np_build" in *[!A-Za-z0-9.-]*) np_build="" ;; esac
np_display=$(sed -n 's/.*"display_name"[[:space:]]*"\(.*\)".*/\1/p' \
  "$np_tool_dir/compatibilitytool.vdf" 2>/dev/null | head -1) || np_display=""
[ -n "$np_display" ] || np_display="CrossOver build ${np_build:-unknown}"
if [ -n "$STEAM_COMPAT_DATA_PATH" ]; then
  log="$STEAM_COMPAT_DATA_PATH/notproton-run.log"
else
  log=/dev/null
fi
[ "$(stat -f %z "$log" 2>/dev/null || echo 0)" -gt 262144 ] \
  && : > "$log" || true
# Plugin and variant descriptors, normalised exactly as dylib/feats/conf.c does, so the
# panel and the launch agree on every file: one "id<TAB>field<TAB>value" line per field
# in the order read, "!<TAB>scope<TAB>code[:detail]" where one was refused, and a
# "== <path>" line as each file is opened.
np_conf_normalise() (
  np_conf_dir=$1
  np_conf_shown=$2
  np_conf_kind=$3
  np_conf_over=${4-}
  [ -z "$np_conf_over" ] || [ "$(stat -f %d:%i "$np_conf_dir" 2>/dev/null)" != "$(stat -f %d:%i "$np_conf_over" 2>/dev/null)" ] ||
    np_conf_over=""
  # Byte order, which is the order webpatch.c reads them in. A name carrying a tab or a
  # newline is skipped rather than normalised: either would break the lines below.
  np_conf_names=$(
    for np_conf_file in "$np_conf_dir"/*.conf ${np_conf_over:+"$np_conf_over"/*.conf}; do
      np_conf_name=${np_conf_file##*/}
      case $np_conf_name in
        (*'	'*) continue ;;
      esac
      np_conf_from=b
      if [ -n "$np_conf_over" ] && [ "$np_conf_file" = "$np_conf_over/$np_conf_name" ]; then
        np_conf_from=o
      elif [ -n "$np_conf_over" ] && [ -f "$np_conf_over/$np_conf_name" ]; then
        echo "=== $np_conf_kind $np_conf_name is read from $np_conf_over, not $np_conf_dir ===" >> "${log:-/dev/null}" 2>&1 || true
        continue
      fi
      if [ -f "$np_conf_file" ] && [ ! -r "$np_conf_file" ]; then
        printf '!\t%s\tunreadable\n' "$np_conf_name" >&2
      fi
      [ -f "$np_conf_file" ] && [ -r "$np_conf_file" ] || continue
      printf '%s\t%s\n' "$np_conf_name" "$np_conf_from"
    done | LC_ALL=C sort -t '	' -k1,1
  )
  [ -n "$np_conf_names" ] || return 0
  set --
  while IFS='	' read -r np_conf_name np_conf_from; do
    np_conf_file="$np_conf_dir/$np_conf_name"
    [ "$np_conf_from" = b ] || np_conf_file="$np_conf_over/$np_conf_name"
    [ -f "$np_conf_file" ] || continue
    set -- "$@" "$np_conf_file"
  done <<NP_CONF_NAMES
$np_conf_names
NP_CONF_NAMES
  [ "$#" -gt 0 ] || return 0
  LC_ALL=C awk -v kind="$np_conf_kind" -v shown="$np_conf_shown" '
  function trim(s) { gsub(/^[ \t\r\n\v\f]+|[ \t\r\n\v\f]+$/, "", s); return s }
  function isnum(s) {
    return s ~ /^[+-]?([0-9]+(\.[0-9]*)?|\.[0-9]+)([eE][+-]?[0-9]+)?$/ \
      && s + 0 <= 1.7976931348623157e308 && s + 0 >= -1.7976931348623157e308
  }
  function idok(s,   i, c) {
    if (length(s) >= 192 || s == "") return 0
    if (kind == "plugin") {
      if (substr(s, 1, 10) != "NOTPROTON_" || length(s) == 10) return 0
      return substr(s, 11) ~ /^[A-Z0-9_]+$/
    }
    return varidok(s)
  }
  function groupok(s,   a, n, j) {
    if (s == "" || length(s) > 64 || s ~ /[\001-\037\177]/) return 0
    n = split(s, a, "/")
    for (j = 1; j <= n; j++) if (a[j] !~ /[^ ]/) return 0
    return 1
  }
  function backendsok(s,   a, n, j, seen) {
    n = split(s, a, " ")
    if (!n) return 0
    for (j = 1; j <= n; j++) {
      if (a[j] !~ /^(auto|d3dmetal|dxmt|dxvk|wined3d)$/ || (a[j] in seen)) return 0
      seen[a[j]] = 1
    }
    return 1
  }
  function varidok(s) { return length(s) <= 64 && s ~ /^[A-Za-z0-9][A-Za-z0-9._-]*$/ }
  function choiceval(s,   eq) {
    eq = index(s, "=")
    return eq ? trim(substr(s, 1, eq - 1)) : s
  }
  function toolok(s) { if (s == "*") return 1; sub(/\*$/, "", s); return s ~ /^[A-Za-z0-9._-]+$/ }
  function appok(s) { return s ~ /^[1-9][0-9]*$/ && length(s) <= 10 && s + 0 <= 4294967295 }
  function forapp(s,   sp) { sp = index(s, " "); return sp ? substr(s, 1, sp - 1) : s }
  function forok(s,   t) {
    if (!appok(forapp(s))) return 0
    t = substr(s, length(forapp(s)) + 1)
    sub(/^ +/, "", t)
    return length(t) <= 200 && t !~ /[\001-\037\177]/
  }
  # The open field takes an https page or a local path. The run and missing fields take only a local path.
  function openok(s, pages,   web) {
    web = substr(s, 1, 8) == "https://"
    if (web && !pages) return 0
    if (length(s) > (web ? 2047 : 1023) || (web ? length(s) == 8 : s == "")) return 0
    if (!web && (index(s, "..") || index(s, "://"))) return 0
    return s !~ /[\001-\037\177]/ && !(web && index(s, " "))
  }
  function presentok(s) { return s != "" && length(s) <= 255 && substr(s, 1, 1) != "/" && !index(s, "..") && s !~ /[\001-\037\177]/ }
  function launchok(s,   eq, f) {
    eq = index(s, "=")
    if (!eq || trim(substr(s, 1, eq - 1)) == "") return 0
    f = substr(s, eq + 1)
    if (index(f, "=")) f = substr(f, 1, index(f, "=") - 1)
    f = trim(f)
    return f != "" && substr(f, 1, 1) != "/" && !index(f, "..")
  }
  function envok(s,   eq) {
    eq = index(s, "=")
    return eq > 1 && substr(s, 1, eq - 1) ~ /^[A-Z_][A-Z0-9_]*$/
  }
  function patchok(s,   c, mod, n, alts, i, m, toks, j, t, fixed, writes) {
    c = index(s, ":")
    if (!c) return 0
    mod = trim(substr(s, 1, c - 1))
    if (mod ~ /\/(x86_64|arm64|i386)$/) sub(/\/[a-z0-9_]+$/, "", mod)
    if (mod !~ /^[A-Za-z0-9_.+-]+$/ || length(mod) > 63) return 0
    n = split(substr(s, c + 1), alts, "|")
    if (n < 1 || n > 4) return 0
    for (i = 1; i <= n; i++) {
      m = split(alts[i], toks, " ")
      if (m > 128) return 0
      fixed = 0; writes = 0
      for (j = 1; j <= m; j++) {
        t = toks[j]
        if (t ~ /^[0-9A-Fa-f][0-9A-Fa-f]=[0-9A-Fa-f][0-9A-Fa-f]$/) { fixed++; writes++ }
        else if (t ~ /^[0-9A-Fa-f][0-9A-Fa-f]$/) fixed++
        else if (t != "??") return 0
      }
      if (!writes || fixed < 4) return 0
    }
    return 1
  }
  function relok(s, top) {
    if (substr(s, 1, 1) == "/" || index(s, "..")) return 0
    return top || s ~ /[^.\/]/
  }
  function refuse(scope, c, d) { printf "!\t%s\t%s%s%s\n", scope, c, (d == "" ? "" : ":"), d }
  function schema(   i, f, t, values, mn, mx, st, df, rcs, actions, labels) {
    for (i = 1; i <= nreq; i++)
      if (!(req[i] in cnt)) { detail = req[i]; return "missing-required" }
    if (kind == "variant") {
      if (!relok(first["dst"], 1)) { detail = "dst"; return "bad-value" }
      for (i = 1; i <= nkv; i++) {
        if (names[i] == "remove" && !relok(vals[i], 0)) { detail = "remove"; return "bad-value" }
        if (names[i] == "build" && vals[i] !~ /^[A-Za-z0-9.-]+$/) { detail = "build"; return "bad-value" }
        if (names[i] == "apps" && !appok(vals[i])) { detail = "apps"; return "bad-value" }
      }
      return ""
    }
    for (i = 1; i <= nkv; i++) {
      if (names[i] == "env" && !envok(vals[i])) { detail = "env"; return "bad-value" }
      if (names[i] == "choice" && choiceval(vals[i]) == "") { detail = "choice"; return "bad-value" }
      if (names[i] == "compatible_with" && !toolok(vals[i])) { detail = "compatible_with"; return "bad-value" }
      if (names[i] == "tools" && !toolok(vals[i])) { detail = "tools"; return "bad-value" }
      if (names[i] == "apps" && !appok(vals[i])) { detail = "apps"; return "bad-value" }
      if (names[i] == "improves" && (!forok(vals[i]) || ("type" in cnt))) { detail = "improves"; return "bad-value" }
      if (names[i] == "needed_for" && (!forok(vals[i]) || ("type" in cnt))) { detail = "needed_for"; return "bad-value" }
      if (names[i] == "improves") rcs[forapp(vals[i])] = 1
      if (names[i] == "present" && !presentok(vals[i])) { detail = "present"; return "bad-value" }
      if (names[i] == "launch" && !launchok(vals[i])) { detail = "launch"; return "bad-value" }
      if (names[i] == "hide_crossover" && vals[i] != "1") { detail = "hide_crossover"; return "bad-value" }
      if (names[i] == "patch" && !patchok(vals[i])) { detail = "patch"; return "bad-value" }
      if (names[i] == "variants" && !varidok(vals[i])) { detail = "variants"; return "bad-value" }
      if (names[i] == "group" && !groupok(vals[i])) { detail = "group"; return "bad-value" }
      if (names[i] == "name" && (vals[i] == "" || length(vals[i]) > 64 || vals[i] ~ /[\001-\037\177]/)) { detail = "name"; return "bad-value" }
      if (names[i] == "graphics_backends" && !backendsok(vals[i])) { detail = "graphics_backends"; return "bad-value" }
      if (names[i] == "open" && !openok(vals[i], 1)) { detail = "open"; return "bad-value" }
      if ((names[i] == "run" || names[i] == "missing") && !openok(vals[i], 0)) { detail = names[i]; return "bad-value" }
      if (names[i] == "button" && (length(vals[i]) > 64 || vals[i] ~ /[\001-\037\177]/)) { detail = "button"; return "bad-value" }
      if (names[i] == "processes" && (vals[i] == "" || length(vals[i]) > 64 || vals[i] ~ /[\001-\037\177]/ || vals[i] ~ /[\/\\,|:]/)) { detail = "processes"; return "bad-value" }
    }
    for (i = 1; i <= nkv; i++)
      if (names[i] == "needed_for" && (forapp(vals[i]) in rcs)) { detail = "needed_for"; return "bad-value" }
    if (("hide_crossover" in cnt) && !("tools" in cnt) && !("compatible_with" in cnt)) { detail = "compatible_with"; return "missing-required" }
    if (("patch" in cnt) && length(id) >= 64) { detail = ""; return "bad-id" }
    if (("depends" in cnt) && !idok(first["depends"])) { detail = "depends"; return "bad-value" }
    if (("section" in cnt) && first["section"] != "dev") { detail = "section"; return "bad-value" }
    if (!("type" in cnt) || first["type"] != "button")
      if (("open" in cnt) || ("run" in cnt) || ("button" in cnt) || ("missing" in cnt)) { detail = (("open" in cnt) ? "open" : ("run" in cnt) ? "run" : ("button" in cnt) ? "button" : "missing"); return "not-for-type" }
    if (!("type" in cnt)) return ""
    t = first["type"]
    # nothing on a button row turns on, so no env, inject and so on
    if (t == "button") {
      for (i = 1; i <= nkv; i++)
        if (!(names[i] in buttonok)) { detail = names[i]; return "not-for-type" }
      actions = cnt["open"] + cnt["run"]; labels = cnt["button"]
      if (!actions) { detail = "open"; return "missing-required" }
      # Each button needs text if there'\''s more than one.
      if (actions > 4 || (labels != actions && !(actions == 1 && !labels))) return "button-shape"
      return ""
    }
    values = ("choice" in cnt) ? cnt["choice"] : 0
    mn = ("min" in cnt); mx = ("max" in cnt); st = ("step" in cnt); df = ("default" in cnt)
    if (t == "choice") {
      if (!values) { detail = "choice"; return "missing-required" }
      return ""
    }
    if (t != "slider") { detail = t; return "bad-type" }
    if ((values && (mn || mx)) || (!values && !(mn && mx)) || values == 1) return "slider-shape"
    if (values) {
      if (df) { for (i = 1; i <= nkv; i++)
                  if (names[i] == "choice" && choiceval(vals[i]) == first["default"]) return ""
                return "bad-default" }
      return ""
    }
    if (!isnum(first["min"])) { detail = "min"; return "bad-value" }
    if (!isnum(first["max"]) || first["max"] + 0 <= first["min"] + 0) { detail = "max"; return "bad-value" }
    if (st && (!isnum(first["step"]) || first["step"] + 0 <= 0)) { detail = "step"; return "bad-value" }
    if (df && (!isnum(first["default"]) || first["default"] + 0 < first["min"] + 0 || first["default"] + 0 > first["max"] + 0))
      return "bad-default"
    return ""
  }
  # Clears a record, refused or not, so nothing it held reaches the next one.
  function reset() {
    id = ""; code = ""; detail = ""; nkv = 0; bytes = 0
    split("", cnt); split("", first)
  }
  function flush(   i, c) {
    if (id == "") { reset(); return }
    c = code
    if (c == "") { detail = ""; c = schema() }
    if (c == "") {
      if (id in seen) { c = "duplicate-id"; detail = "" }
      else if (records >= 512) { c = "limit"; detail = "" }
      else { seen[id] = 1; records++ }
    }
    # conf.c holds 191 bytes of an id and 63 of a field name, and names them that way.
    if (c != "") refuse(substr(id, 1, 191), c, substr(detail, 1, 63))
    else for (i = 1; i <= nkv; i++) printf "%s\t%s\t%s\n", id, names[i], vals[i]
    reset()
  }
  function startfile(   base) {
    base = FILENAME
    sub(/^.*\//, "", base)
    printf "== %s%s%s\n", shown, (shown == "" ? "" : "/"), base
    path = shown (shown == "" ? "" : "/") base
    header = 0; dropped = 0
  }
  BEGIN {
    nkv = 0; records = 0; id = ""; code = ""; detail = ""
    if (kind == "plugin") {
      split("label description description_on section on off depends requires inject env overrides stage stage32 tools type choice min max step default suffix hide_crossover apps patch variants group improves needed_for launcher launch present prelaunch postexit compatible_with name graphics_backends processes open run button missing", f, " ")
      split("1 1 16 1 1 1 1 4 1 16 1 1 1 8 1 16 1 1 1 1 1 1 128 16 8 1 128 128 1 16 16 1 1 8 1 1 8 4 4 4 4", m, " ")
      split("label description type open run button missing depends group section compatible_with tools apps present graphics_backends hide_crossover name", b, " ")
      for (i in b) buttonok[b[i]] = 1
      split("label", req, " "); nreq = 1
    } else {
      split("label variant src dst build remove apps", f, " ")
      split("1 1 1 1 8 32 16", m, " ")
      split("src dst", req, " "); nreq = 2
    }
    for (i in f) most[f[i]] = m[i] + 0
  }
  FNR == 1 { flush(); startfile() }
  dropped { next }
  {
    if (length($0) >= 2048) { reset(); refuse(path, "line-too-long", ""); dropped = 1; next }
    k = $0
    sub(/^[ \t\r\n\v\f]+/, "", k)
    if (k == "" || substr(k, 1, 1) == "#") next
    if (substr(k, 1, 1) == "[") {
      cl = 0
      for (i = length(k); i > 1; i--) if (substr(k, i, 1) == "]") { cl = i; break }
      if (!cl) next
      flush()
      header = 1
      id = trim(substr(k, 2, cl - 2))
      if (id == "") refuse(path, "bad-id", "")
      else if (!idok(id)) { code = "bad-id"; detail = "" }
      next
    }
    eq = index(k, "=")
    if (!eq) next
    if (!header) { reset(); refuse(path, "no-header", ""); dropped = 1; next }
    if (code != "") next
    name = trim(substr(k, 1, eq - 1))
    val = trim(substr(k, eq + 1))
    if (!(name in most)) { code = "unknown-field"; detail = name; next }
    if (val == "") { code = "empty-value"; detail = name; next }
    if (index(val, "\t")) { code = "tab-in-value"; detail = name; next }
    if ((name in cnt ? cnt[name] : 0) >= most[name]) {
      code = (most[name] == 1 ? "duplicate-field" : "limit"); detail = name; next
    }
    if (bytes + length(name) + length(val) + 2 > 65536) { code = "row-too-long"; detail = name; next }
    nkv++; names[nkv] = name; vals[nkv] = val
    bytes += length(name) + length(val) + 2
    if (!(name in cnt)) { cnt[name] = 0; first[name] = val }
    cnt[name]++
  }
  END { flush() }
  ' "$@"
)

# The normalised table is built once per directory and read with these, so nothing below
# parses a descriptor itself.
np_conf_value() {
  printf '%s\n' "$1" | awk -F'\t' -v i="$2" -v f="$3" '$1 "" == i "" && $2 == f { print $3; exit }'
}
np_conf_values() {
  printf '%s\n' "$1" | awk -F'\t' -v i="$2" -v f="$3" '$1 "" == i "" && $2 == f { print $3 }'
}
np_conf_ids() {
  printf '%s\n' "$1" | awk -F'\t' '$1 != "!" && $1 !~ /^== / && !seen[$1]++ { print $1 }'
}
np_conf_has() {
  printf '%s\n' "$1" | awk -F'\t' -v i="$2" '$1 "" == i "" { found = 1 } END { exit !found }'
}
# Steam gives every non-Steam shortcut a game ID ending in 0x02000000.
shortcut_game_id() {
  case "$1" in ''|*[!0-9]*) return 1 ;; esac
  [ "${#1}" -le 20 ] || return 1
  high=0
  low="$1"
  if [ "${#1}" -gt 10 ]; then
    high="${1%??????????}"
    low="${1#"$high"}"
  fi
  high="${high#"${high%%[!0]*}"}"
  low="${low#"${low%%[!0]*}"}"
  [ $(( (${high:-0} % 4294967296 * 1410065408 + ${low:-0}) % 4294967296 )) = 33554432 ]
}

# Keep in sync with np_conf_home_path in conf.c.
np_home_path() {
  # shellcheck disable=SC2088,SC2016
  case "$1" in
    (/*) printf '%s' "$1" ;;
    ("~/"*) printf '%s/%s' "$HOME" "${1#"~/"}" ;;
    ('$HOME/'*) printf '%s/%s' "$HOME" "${1#'$HOME/'}" ;;
    (*) printf '%s/%s' "$HOME" "$1" ;;
  esac
}
# Every refusal the reader found, logged the way the panel logs its own.
np_conf_log() {
  printf '%s\n' "$1" | awk -F'\t' -v k="$2" '$1 == "!" {
    printf "=== %s: %s refused, %s ===\n", k, $2, $3
  }' >> "${log:-/dev/null}" 2>&1 || true
}

# A runner variant carries a different build of something that has to be builtin, which is
# the only reason to replace a whole runner rather than drop a DLL in the prefix. Each one
# is a descriptor naming a tree and where that tree lands in the runner, so nothing here
# knows what any particular variant contains. Variants are clones, so resolving per game
# means two games can use different ones at once.
np_variant_conf_dir="$np_support/variants"
np_variant_used=""
np_v_quiet=""
np_conf_var_table=$(np_conf_normalise "$np_variant_conf_dir" "" variant "${np_config:+$np_config/variants}") || np_conf_var_table=""
np_conf_log "$np_conf_var_table" variants
np_variant_say() {
  [ -n "$np_v_quiet" ] || echo "=== variants: $* ===" >> "${log:-/dev/null}" 2>&1 || true
}

# Mirrors np_compat_tool_builds in compat.c: the panel and the launch path have to agree
# on which architecture a tool runs, or one offers a variant the other refuses.
np_variant_arch() {
  case "$np_flavor" in
    (fex) printf 'aarch64' ;;
    (*)   printf 'x86_64' ;;
  esac
}

# ./lib/ and lib are the same place, as var_norm in webpatch.c reads them.
np_variant_norm() {
  printf '%s\n' "$1" | awk -F/ '{
    o = ""
    for (i = 1; i <= NF; i++) if ($i != "" && $i != ".") o = (o == "" ? $i : o "/" $i)
    printf "%s", o
  }'
}

# Whether a tree has anything this runner can use, read from the top of the tree the way
# var_fits in webpatch.c reads it: files there land in dst, and each folder lands where dst
# has one of the same name. A folder named for an architecture only counts for the runner
# that runs it, or for FEX if it is i386 and dst has no arm64 folder, and a tree naming any
# architecture has to land one that counts, or arm64 Wine would never read its files.
np_variant_fits() {
  np_v_lands=0
  np_v_named=0
  np_v_fits=0
  np_v_want_arch=$(np_variant_arch)
  np_v_into="$np_support/runners/crossover-$np_build/CrossOver/$2"
  # CrossOver's lib/dxvk has no arm64 folder, FEX only loads its i386 DLLs
  np_v_native=0
  for np_v_e in "$np_v_into"/*; do
    [ -d "$np_v_e" ] || continue
    [ "$(np_variant_dir_arch "${np_v_e##*/}")" != "$np_v_want_arch" ] || np_v_native=1
  done
  for np_v_e in "$1"/*; do
    # The overlay copies regular files only, so a link never lands.
    [ ! -L "$np_v_e" ] || continue
    if [ -f "$np_v_e" ]; then
      [ ! -d "$np_v_into" ] || np_v_lands=1
      continue
    fi
    [ -d "$np_v_e" ] || continue
    [ -n "$(find "$np_v_e" -name '.?*' -prune -o -type f -print -quit 2>/dev/null)" ] || continue
    np_v_here=0
    if [ -d "$np_v_into/${np_v_e##*/}" ]; then
      np_v_here=1
      np_v_lands=1
    fi
    np_v_d_arch=$(np_variant_dir_arch "${np_v_e##*/}")
    [ -n "$np_v_d_arch" ] || continue
    np_v_named=1
    case "$np_v_d_arch,$np_v_want_arch,$np_v_native" in
      ("$np_v_want_arch",*|i386,aarch64,0) np_v_runs=1 ;;
      (*) np_v_runs=0 ;;
    esac
    if [ "$np_v_here" = 1 ] && [ "$np_v_runs" = 1 ]; then
      np_v_fits=1
    fi
  done
  # A remove lands when the runner has what it names.
  while IFS= read -r np_v_r; do
    [ -n "$np_v_r" ] || continue
    if [ -e "$np_v_into/$np_v_r" ] || [ -L "$np_v_into/$np_v_r" ]; then
      np_v_lands=1
    fi
  done <<NP_V_REMOVES
$3
NP_V_REMOVES
  [ "$np_v_lands" = 1 ] && { [ "$np_v_named" = 0 ] || [ "$np_v_fits" = 1 ]; }
}

# Overwriting a file Wine ships ties a variant to its build. New files and DXMT or D3DMetal folders don't.
np_variant_wine_hit() {
  np_v_wbase="$np_support/runners/crossover-$np_build/CrossOver"
  ( cd "$1" && find . -name '.?*' -prune -o -type f -print ) |
    awk -v d="$(np_variant_norm "$2")" '{
      sub(/^\.\//, ""); p = (d == "" ? $0 : d "/" $0)
      if (tolower(p) ~ /^(bin|share\/wine|lib\/wine|lib64\/wine)\//) print p
    }' |
    while IFS= read -r np_v_w; do
      if [ -f "$np_v_wbase/$np_v_w" ]; then
        printf '%s' "$np_v_w"
        break
      fi
    done
}

# The architecture a directory in a tree is for, empty when it names none. A runner can
# hold more than one slot, so landing somewhere is not the same as being usable.
np_variant_dir_arch() {
  case "$1" in
    (x86_64|x86_64-*)   printf 'x86_64' ;;
    (aarch64|aarch64-*) printf 'aarch64' ;;
    (i386|i386-*)       printf 'i386' ;;
  esac
}

# ntdll.dll carries the Steam bridge patch and ntdll.so has to match it, so variants keep off both and off lsteamclient.
np_variant_bridge_hit() {
  # APFS ignores case, so NTDLL.DLL is ntdll.dll.
  np_v_nd=$(np_variant_norm "$2" | tr '[:upper:]' '[:lower:]')
  np_v_nr=""
  while IFS= read -r np_v_x; do
    [ -n "$np_v_x" ] || continue
    np_v_nr="$np_v_nr$(np_variant_norm "$np_v_nd/$np_v_x" | tr '[:upper:]' '[:lower:]')
"
  done <<NP_V_REMOVES
$3
NP_V_REMOVES
  for np_v_slot in x86_64 i386 aarch64; do
    for np_v_p in "lib/wine/$np_v_slot-windows/ntdll.dll" "lib/wine/$np_v_slot-windows/lsteamclient.dll" \
                  "lib/wine/$np_v_slot-unix/ntdll.so" "lib/wine/$np_v_slot-unix/lsteamclient.so"; do
      case "
$np_v_nr" in
        (*"
$np_v_p
"*) printf '%s' "$np_v_p"; return 0 ;;
      esac
    done
  done
  # A tree on a case-sensitive volume can't be probed by name, so every file gets read.
  np_v_p=$( ( cd "$1" && find . -name '.?*' -prune -o -type f -print ) |
    awk -v d="$np_v_nd" '{
      sub(/^\.\//, ""); p = tolower(d == "" ? $0 : d "/" $0)
      if (p ~ /^lib\/wine\/(x86_64|i386|aarch64)-(windows\/(ntdll|lsteamclient)\.dll|unix\/(ntdll|lsteamclient)\.so)$/) { print p; exit }
    }')
  [ -n "$np_v_p" ] || return 1
  printf '%s' "$np_v_p"
}

# Requested names, split on +, sorted so a combination is named and overlaid the same way
# whichever order it was asked for in.
np_variant_names() {
  printf '%s' "$1" | tr '+' '\n' | grep -v '^$' | LC_ALL=C sort -u | tr '\n' ' '
}
# "+" joins them because no build id or variant id can hold one, so no two requests and
# no base runner share a directory.
np_variant_dir_name() {
  np_v_joined="crossover-$np_build"
  for np_v_n in $1; do
    np_v_joined="$np_v_joined+$np_v_n"
  done
  printf '%s' "$np_v_joined"
}

# Reads one descriptor into np_v_src and np_v_dst. Unknown keys are refused so a typo
# cannot quietly mean something else, and a descriptor that cannot be used drops the
# variant rather than stopping the game.
np_variant_read() {
  np_v_src=$(np_conf_value "$np_conf_var_table" "$1" src)
  np_v_dst=$(np_conf_value "$np_conf_var_table" "$1" dst)
  np_v_removes=$(np_conf_values "$np_conf_var_table" "$1" remove)
  np_v_builds=$(np_conf_values "$np_conf_var_table" "$1" build)
  if [ -z "$np_v_src" ] || [ -z "$np_v_dst" ]; then
    np_variant_say "$1 has no usable descriptor"
    return 1
  fi
  if [ -n "$np_v_builds" ] && ! printf '%s\n' "$np_v_builds" | grep -qxF "$np_build"; then
    np_variant_say "$1 is for $(printf '%s' "$np_v_builds" | tr '\n' ' ') and this runner is $np_build, so it is left out"
    return 1
  fi
  np_v_src=$(np_home_path "$np_v_src")
  if [ ! -d "$np_v_src" ]; then
    np_variant_say "$1 builds from $np_v_src, which is not there"
    return 1
  fi
  if ! np_variant_fits "$np_v_src" "$np_v_dst" "$np_v_removes"; then
    np_variant_say "$1 has nothing for $np_v_want_arch that lands in this runner, so it is refused"
    return 1
  fi
  if np_v_hit=$(np_variant_bridge_hit "$np_v_src" "$np_v_dst" "$np_v_removes"); then
    np_variant_say "$1 would change $np_v_hit, which carries NotProton's Steam bridge, so it is refused"
    return 1
  fi
  if [ -z "$np_v_builds" ] && np_v_hit=$(np_variant_wine_hit "$np_v_src" "$np_v_dst") \
     && [ -n "$np_v_hit" ]; then
    np_variant_say "$1 replaces $np_v_hit, which is Wine's own, so it has to name the build it was made for: build = $np_build"
    return 1
  fi
  return 0
}

np_variant_for_tool() {
  np_v_fb=$(np_conf_values "$np_conf_var_table" "$1" build)
  if [ -n "$np_v_fb" ] && ! printf '%s\n' "$np_v_fb" | grep -qxF "$np_build"; then return 1; fi
  np_v_fs=$(np_home_path "$(np_conf_value "$np_conf_var_table" "$1" src)")
  np_v_fd=$(np_conf_value "$np_conf_var_table" "$1" dst)
  [ ! -d "$np_v_fs" ] || [ -z "$np_v_fd" ] ||
    np_variant_fits "$np_v_fs" "$np_v_fd" "$(np_conf_values "$np_conf_var_table" "$1" remove)"
}

# What the variant should be made of. Rebuilding is decided by comparing this against the
# copy recorded in the built runner, which is a handful of stat calls. The base runner's
# patched files are in it too, or re-patching the runner would leave variants on the old ntdll.
np_variant_manifest() {
  for np_v_name in $1; do
    np_variant_read "$np_v_name" || return 1
    printf '%s %s\n' "$np_v_name" "$np_v_dst"
    ( cd "$np_v_src" && find . -name '.?*' -prune -o -type f -exec stat -f '%N %z %m' {} + ) | LC_ALL=C sort
    printf '%s\n' "$np_v_removes" | awk 'NF { print "remove " $0 }'
  done
  np_v_mbase="$np_support/runners/crossover-$np_build/CrossOver"
  for np_v_bf in "$np_v_mbase/share/wine/wine.inf" \
    "$np_v_mbase"/lib/wine/*-windows/ntdll.dll \
    "$np_v_mbase"/lib/wine/*-windows/lsteamclient.dll \
    "$np_v_mbase"/lib/wine/*-unix/lsteamclient.so; do
    [ -f "$np_v_bf" ] || continue
    stat -f 'base %N %d %i %z %m' "$np_v_bf" 2>/dev/null || true
  done
  return 0
}

# Sizes and times are left out, so rebuilding the same files doesn't rerun wine.inf in every prefix.
np_variant_layout_of() {
  awk '$1 == "base" { next } /^\.\// { sub(/ [0-9]+ [0-9]+$/, "") } { print }' | /sbin/md5 -q
}

# Wine keeps a wineserver running inside the runner, so a process running from there is a
# live session and the tree under it must not move.
np_variant_busy() {
  # shellcheck disable=SC2009 # pgrep matches arguments; the executable path is the signal
  np_v_ps=$(ps -axww -o comm= 2>/dev/null) || return 0
  printf '%s\n' "$np_v_ps" | grep -qF "$1/"
}

# winebuild --builtin writes this over the DOS stub, and it is the whole reason a tree can
# be shared as a zip: the mark travels in the file, so nobody downstream needs a toolchain.
np_variant_builtin() {
  [ "$(dd if="$1" bs=1 skip=64 count=16 2>/dev/null)" = "Wine builtin DLL" ]
}

np_variant_macho() {
  case "$(od -An -tx1 -N4 "$1" 2>/dev/null | tr -d ' \n')" in
    (cffaedfe | cefaedfe | feedfacf | feedface | cafebabe | bebafeca) return 0 ;;
  esac
  return 1
}

# arm64 won't load an edited Mach-O, and a replaced loader or wineserver needs the old file's entitlements back.
np_variant_sign() {
  if [ -n "$2" ]; then
    printf '%s' "$2" > "$np_v_root/.np-entitlements.plist" || return 1
    /usr/bin/codesign -f -s - --options runtime \
      --entitlements "$np_v_root/.np-entitlements.plist" "$1" >> "${log:-/dev/null}" 2>&1 || return 1
    rm -f "$np_v_root/.np-entitlements.plist"
    return 0
  fi
  /usr/bin/codesign -v "$1" 2>/dev/null && return 0
  /usr/bin/codesign -f -s - "$1" >> "${log:-/dev/null}" 2>&1
}

# A tree can hold more architectures than a runner has slots for -- DXMT builds one arch
# per build directory but installs them into one prefix, so a shared tree may carry both.
# A directory the runner does not have is skipped rather than fatal, and a variant that
# lands nothing is refused, which is what catches a tree meant for the other machine.
np_variant_overlay() {
  np_v_root="$1"
  true > "$np_v_root/.np-laid" || return 1
  for np_v_name in $2; do
    np_variant_read "$np_v_name" || return 1
    np_v_nd=$(np_variant_norm "$np_v_dst")
    ( cd "$np_v_src" && find . -name '.?*' -prune -o -type f -print ) > "$np_v_root/.np-files" || return 1

    # Two variants touching one file is allowed (the later wins) but rarely meant.
    {
      awk -v d="$np_v_nd" '{ sub(/^\.\//, ""); print (d == "" ? $0 : d "/" $0) }' "$np_v_root/.np-files"
      while IFS= read -r np_v_x; do
        [ -z "$np_v_x" ] || { np_variant_norm "$np_v_nd/$np_v_x"; echo; }
      done <<NP_V_REMOVES
$np_v_removes
NP_V_REMOVES
    } > "$np_v_root/.np-mine"
    np_v_clash=$(awk 'FILENAME == ARGV[1] { a[$0]; next } ($0 in a)' \
      "$np_v_root/.np-laid" "$np_v_root/.np-mine" | head -3 | tr '\n' ' ')
    [ -z "$np_v_clash" ] ||
      np_variant_say "$np_v_name changes ${np_v_clash% } after an earlier variant did, and $np_v_name's copy is the one that runs"
    cat "$np_v_root/.np-mine" >> "$np_v_root/.np-laid"

    while IFS= read -r np_v_x; do
      [ -n "$np_v_x" ] || continue
      np_v_at="$np_v_root/CrossOver/$np_v_dst/$np_v_x"
      if [ -L "$np_v_at" ] || [ -f "$np_v_at" ]; then
        rm -f "$np_v_at" || return 1
      elif [ -e "$np_v_at" ]; then
        np_variant_say "$np_v_name: $np_v_x is a folder, and only files are removed, so it stays"
      else
        np_variant_say "$np_v_name: $np_v_x is not in this runner, so there is nothing to remove"
      fi
    done <<NP_V_REMOVES
$np_v_removes
NP_V_REMOVES

    # Forks are what a Wine-sized tree costs, so the unlinks and quarantine strips go in batches.
    : > "$np_v_root/.np-at"
    : > "$np_v_root/.np-take"
    np_v_skipped=""
    while IFS= read -r np_v_rel; do
      np_v_rel=${np_v_rel#./}
      np_v_at="$np_v_root/CrossOver/$np_v_dst/$np_v_rel"
      if [ ! -d "${np_v_at%/*}" ]; then
        case "$np_v_rel" in */*) np_v_dir=${np_v_rel%/*} ;; *) np_v_dir=. ;; esac
        case " $np_v_skipped " in
          *" $np_v_dir "*) ;;
          *) np_v_skipped="$np_v_skipped $np_v_dir" ;;
        esac
        continue
      fi
      printf '%s\n' "$np_v_rel" >> "$np_v_root/.np-take"
      printf '%s\0' "$np_v_at" >> "$np_v_root/.np-at"
    done < "$np_v_root/.np-files"
    xargs -0 rm -f < "$np_v_root/.np-at" || return 1

    np_v_laid=0
    while IFS= read -r np_v_rel; do
      np_v_at="$np_v_root/CrossOver/$np_v_dst/$np_v_rel"
      # A DLL is never Mach-O, and everything else gets opened to check.
      np_v_ent=""
      np_v_lc=$(printf '%s' "${np_v_rel##*/}" | tr '[:upper:]' '[:lower:]')
      np_v_signable=1
      case "$np_v_lc" in (*.dll) np_v_signable=0 ;; esac
      np_v_was="$np_support/runners/crossover-$np_build/CrossOver/$np_v_dst/$np_v_rel"
      if [ "$np_v_signable" = 1 ] && [ -f "$np_v_was" ] && np_variant_macho "$np_v_was"; then
        np_v_ent=$(/usr/bin/codesign -d --entitlements - --xml "$np_v_was" 2>/dev/null) || np_v_ent=""
        case "$np_v_ent" in
          # Ad-hoc signing can't carry Apple-granted entitlements like the FEX loader's cross-architecture-support.
          (*'<key>com.apple.developer.'*)
            np_variant_say "$np_v_name/$np_v_rel would replace a file holding an entitlement only Apple can sign for, so $np_v_name is refused"
            return 1 ;;
          (*'<key>'*) ;;
          (*) np_v_ent="" ;;
        esac
      fi
      cp -c "$np_v_src/$np_v_rel" "$np_v_at" 2>/dev/null \
        || cp "$np_v_src/$np_v_rel" "$np_v_at" || return 1
      case "$np_v_lc" in
        *.dll)
          if ! np_variant_builtin "$np_v_at"; then
            np_variant_say "$np_v_name/$np_v_rel is not marked as a Wine builtin, so it would load as native and fail; $np_v_name is refused"
            return 1
          fi ;;
      esac
      if [ "$np_v_signable" = 1 ] && np_variant_macho "$np_v_at" \
         && ! np_variant_sign "$np_v_at" "$np_v_ent"; then
        np_variant_say "$np_v_name/$np_v_rel could not be signed and macOS would not load it, so $np_v_name is refused"
        return 1
      fi
      np_v_laid=$(( np_v_laid + 1 ))
    done < "$np_v_root/.np-take"
    # A downloaded tree arrives quarantined and Gatekeeper can refuse to dlopen it.
    xargs -0 xattr -d com.apple.quarantine < "$np_v_root/.np-at" 2>/dev/null || true
    rm -f "$np_v_root/.np-files" "$np_v_root/.np-mine" "$np_v_root/.np-take" "$np_v_root/.np-at"
    [ -z "$np_v_skipped" ] ||
      np_variant_say "$np_v_name:$np_v_skipped has no counterpart in this runner, skipped"
    if [ "$np_v_laid" -eq 0 ] && [ -z "$np_v_removes" ]; then
      np_variant_say "nothing in $np_v_name belongs in this runner, so it is refused"
      return 1
    fi
  done
  rm -f "$np_v_root/.np-laid"
  return 0
}

# Found before the clone, or a variant that can never build costs a whole runner copy every launch.
np_variant_apple_hit() {
  np_v_abase="$np_support/runners/crossover-$np_build/CrossOver"
  for np_v_name in $1; do
    np_variant_read "$np_v_name" || continue
    np_v_ah=$( ( cd "$np_v_src" && find . -name '.?*' -prune -o -type f -print ) |
      while IFS= read -r np_v_rel; do
        np_v_rel=${np_v_rel#./}
        np_v_was="$np_v_abase/$np_v_dst/$np_v_rel"
        [ -f "$np_v_was" ] || continue
        np_variant_macho "$np_v_was" || continue
        case "$(/usr/bin/codesign -d --entitlements - --xml "$np_v_was" 2>/dev/null || true)" in
          (*'<key>com.apple.developer.'*) printf '%s/%s' "$np_v_name" "$np_v_rel"; break ;;
        esac
      done)
    [ -z "$np_v_ah" ] || { printf '%s' "$np_v_ah"; return 0; }
  done
}

# Builds into a scratch directory and moves it in, so a failure leaves the previous build
# standing and the game runs last-known-good rather than a half-written tree.
# The lock is lockf's, held by a subshell, so it goes when the launch does however it ends
# and nothing ever has to decide that a lock was left behind.
np_variant_build() (
  np_v_target="$1"
  np_v_names="$2"
  np_v_want="$3"
  np_v_stem="$4"
  np_v_base="$np_support/runners/crossover-$np_build"
  # Hidden, as the app's own scratch is, so nothing that lists runners takes these for one.
  np_v_scratch="${np_v_target%/*}/.${np_v_target##*/}"
  np_v_lock="${np_v_stem%/*}/.${np_v_stem##*/}.lock"
  np_v_new="$np_v_scratch.new"
  np_v_old="$np_v_scratch.old"

  if [ ! -d "$np_v_base/CrossOver/lib/wine" ]; then
    np_variant_say "no base runner at $np_v_base yet, so nothing can be built from it"
    exit 1
  fi
  [ ! -L "$np_v_lock" ] || exit 1
  exec 7>> "$np_v_lock" || exit 1
  if ! /usr/bin/lockf -s -t 120 7; then
    np_variant_say "another launch is still building ${np_v_stem##*/}"
    exit 1
  fi
  trap 'rm -rf "$np_v_new"; exit 143' TERM
  trap 'rm -rf "$np_v_new"; exit 130' INT
  trap 'rm -rf "$np_v_new"; exit 129' HUP

  # Another launch may have built it, or started a game from it, while this one waited.
  if [ -d "$np_v_target/CrossOver/lib/wine" ]; then
    if [ "$(cat "$np_v_target/CrossOver/.notproton-variant" 2>/dev/null || true)" = "$np_v_want" ] \
       && [ "${NOTPROTON_VARIANT_REBUILD:-}" != 1 ]; then
      exit 0
    fi
    if np_variant_busy "$np_v_target"; then
      np_variant_say "a game is running from ${np_v_target##*/}, leaving it as it is"
      exit 0
    fi
  fi

  rm -rf "$np_v_new" "$np_v_old"
  np_v_hit=$(np_variant_apple_hit "$np_v_names")
  if [ -n "$np_v_hit" ]; then
    np_variant_say "$np_v_hit would replace a file holding an entitlement only Apple can sign for, so it is refused"
    exit 1
  fi
  np_variant_say "building ${np_v_target##*/} from $np_v_names"
  if ! { cp -c -R "$np_v_base" "$np_v_new" 2>/dev/null \
         || { rm -rf "$np_v_new" && cp -R "$np_v_base" "$np_v_new"; }; } \
     || ! np_variant_overlay "$np_v_new" "$np_v_names" \
     || ! printf '%s\n' "$np_v_want" > "$np_v_new/CrossOver/.notproton-variant" \
     || ! true > "$np_v_new/.notproton-used"; then
    rm -rf "$np_v_new"
    np_variant_say "could not build ${np_v_target##*/}"
    exit 1
  fi
  if [ -d "$np_v_target" ] && ! mv "$np_v_target" "$np_v_old"; then
    rm -rf "$np_v_new"
    np_variant_say "could not move the old ${np_v_target##*/} aside"
    exit 1
  fi
  if ! mv "$np_v_new" "$np_v_target"; then
    [ ! -d "$np_v_old" ] || mv "$np_v_old" "$np_v_target" || true
    rm -rf "$np_v_new"
    np_variant_say "could not move the new ${np_v_target##*/} in"
    exit 1
  fi
  rm -rf "$np_v_old"
  np_variant_say "built ${np_v_target##*/}"
)

# Newest build that worked, skipping any made before a re-patch since those carry the old Steam bridge.
np_variant_last_good() {
  np_v_base_now=$(printf '%s\n' "$2" | grep '^base ' || true)
  # shellcheck disable=SC2012 # the names are ours, and ls is what sorts by time
  ls -dt "$1"@*/.notproton-used 2>/dev/null | while IFS= read -r np_v_lg; do
    np_v_lg=${np_v_lg%/.notproton-used}
    [ -d "$np_v_lg/CrossOver/lib/wine" ] || continue
    [ "$(grep '^base ' "$np_v_lg/CrossOver/.notproton-variant" 2>/dev/null || true)" = "$np_v_base_now" ] || continue
    true > "$np_v_lg/.notproton-used" 2>/dev/null || continue
    printf '%s' "$np_v_lg"
    break
  done
}

# Ten minutes covers a launch that resolved an old build but hasn't started Wine from it yet.
np_variant_gc() {
  np_variant_sweep "$1"
  for np_v_old in "$1"@*; do
    [ -d "$np_v_old" ] && [ "$np_v_old" != "$2" ] || continue
    [ -z "$(find "$np_v_old/.notproton-used" -mmin -10 2>/dev/null)" ] || continue
    np_variant_busy "$np_v_old" && continue
    # Renamed first, so a kill partway can't leave half a runner under a name that gets reused.
    np_v_trash="${np_v_old%/*}/.${np_v_old##*/}.removing"
    mv "$np_v_old" "$np_v_trash" 2>/dev/null || continue
    rm -rf "$np_v_trash" && np_variant_say "removed ${np_v_old##*/}, which nothing uses any more"
  done
}

# What a killed build or cleanup left behind. Only touched with the build lock held, or it could be a live build's.
np_variant_sweep() (
  np_v_sw="${1%/*}/.${1##*/}"
  for np_v_s in "$np_v_sw"@*.new "$np_v_sw"@*.old "$np_v_sw"@*.removing; do
    [ -e "$np_v_s" ] || continue
    [ ! -L "$np_v_sw.lock" ] || exit 0
    exec 7>> "$np_v_sw.lock" || exit 0
    /usr/bin/lockf -s -t 0 7 || exit 0
    rm -rf "$np_v_sw"@*.new "$np_v_sw"@*.old "$np_v_sw"@*.removing
    exit 0
  done
)

# One name in a request that has lost its descriptor must not take the rest with it: the
# panel keeps a launch option a game already carries, and a game outlives a descriptor.
np_variant_usable() {
  np_v_keep=""
  np_v_drop=""
  for np_v_name in $1; do
    if np_variant_read "$np_v_name"; then
      np_v_keep="$np_v_keep$np_v_name "
    else
      np_v_drop="$np_v_drop$np_v_name "
    fi
  done
}

# Sets np_variant_root to a runner carrying the requested variants, building it when the
# trees behind it have moved on. Returns 1 to leave the game on the base runner, so a
# stale launch option never stops it starting.
np_variant_resolve() {
  np_v_asked=$(np_variant_names "$1")
  [ -n "$np_v_asked" ] || return 1
  np_variant_usable "$np_v_asked"
  [ -z "$np_v_drop" ] || np_variant_say "ignoring ${np_v_drop% }, which cannot be used"
  [ -n "$np_v_keep" ] || return 1

  np_v_sel=${np_v_keep% }
  np_variant_used="$np_v_sel"
  np_v_want=$(np_variant_manifest "$np_v_sel") || np_v_want=""
  [ -n "$np_v_want" ] || return 1
  np_v_stem="$np_support/runners/$(np_variant_dir_name "$np_v_sel")"
  np_variant_key=${np_v_stem##*/crossover-"$np_build"}
  # Named for its contents, so a rebuild never moves a runner out from under a running game.
  np_variant_root="$np_v_stem@$(printf '%s\n' "$np_v_want" | /sbin/md5 -q | cut -c1-12)"
  np_variant_layout=$(printf '%s\n' "$np_v_want" | np_variant_layout_of)

  if [ ! -d "$np_variant_root/CrossOver/lib/wine" ] || [ "${NOTPROTON_VARIANT_REBUILD:-}" = 1 ] \
     || [ "$(cat "$np_variant_root/CrossOver/.notproton-variant" 2>/dev/null || true)" != "$np_v_want" ]; then
    if ! np_variant_build "$np_variant_root" "$np_v_sel" "$np_v_want" "$np_v_stem" \
       && [ ! -d "$np_variant_root/CrossOver/lib/wine" ]; then
      np_variant_root=$(np_variant_last_good "$np_v_stem" "$np_v_want")
      [ -n "$np_variant_root" ] || return 1
      np_variant_say "running ${np_variant_root##*/}, the last build of it that worked"
      np_variant_layout=$(np_variant_layout_of < "$np_variant_root/CrossOver/.notproton-variant")
    fi
  fi
  true > "$np_variant_root/.notproton-used" 2>/dev/null || true
  np_variant_gc "$np_v_stem" "$np_variant_root"
  np_variant_root="$np_variant_root/CrossOver"
  return 0
}

np_clone() {
  rm -f "$2.np-stage.$$"
  if { cp -c "$1" "$2.np-stage.$$" 2>/dev/null || cp "$1" "$2.np-stage.$$"; } && mv -f "$2.np-stage.$$" "$2"; then
    return 0
  fi
  rm -f "$2.np-stage.$$"
  return 1
}

np_cache_dir=""
[ -z "${STEAM_COMPAT_DATA_PATH-}" ] || np_cache_dir="${STEAM_COMPAT_DATA_PATH%/*}/notproton-template"
np_cache_clones=""
np_cache_at() {
  [ -n "$np_cache_dir" ] || return 1
  case "/$1/" in (*/../*|*/./*|*//*) return 1 ;; esac
  np_cached="$np_cache_dir/$1"
  np_cache_p=$np_cache_dir
  np_cache_rest=$1
  while :; do
    [ ! -L "$np_cache_p" ] || return 1
    [ -n "$np_cache_rest" ] || return 0
    np_cache_p="$np_cache_p/${np_cache_rest%%/*}"
    case "$np_cache_rest" in (*/*) np_cache_rest=${np_cache_rest#*/} ;; (*) np_cache_rest="" ;; esac
  done
}
np_cache_origin() {
  np_origin=$1
  [ -n "$np_cache_dir" ] || return 0
  same_volume "$1" "$STEAM_COMPAT_DATA_PATH" && return 0
  if [ -z "$np_cache_clones" ]; then
    np_cache_clones=0
    ! volume_clones "$STEAM_COMPAT_DATA_PATH" || np_cache_clones=1
  fi
  [ "$np_cache_clones" = 1 ] || return 0
  np_cache_at "$2" || return 0
  mkdir -p "${np_cached%/*}" 2>/dev/null || return 0
  cmp -s "$1" "$np_cached" || np_clone "$1" "$np_cached" || return 0
  touch -c "$np_cached" 2>/dev/null || true
  np_origin=$np_cached
}
np_cache_used() {
  if np_cache_at "$1"; then touch -c "$np_cached" 2>/dev/null || true; fi
}
np_cache_sweep() {
  for np_cache_d in "$np_cache_dir"/plugins/NOTPROTON_*/system32 "$np_cache_dir"/plugins/NOTPROTON_*/syswow64 \
                    "$np_cache_dir"/variants/crossover-*; do
    [ -d "$np_cache_d" ] || continue
    np_cache_at "${np_cache_d#"$np_cache_dir"/}" || continue
    case "$np_cache_d" in
      (*/plugins/*) np_cache_k=${np_cache_d%/*}
        case "${np_cache_k##*/}" in (NOTPROTON_|*[!A-Z0-9_]*) continue ;; esac ;;
    esac
    np_cache_gone=$(find "$np_cache_d" -type f -mtime +30 -print -delete 2>/dev/null | grep -c .) || true
    [ "${np_cache_gone:-0}" -eq 0 ] ||
      echo "=== removed unused cached DLLs from ${np_cache_d#"$np_cache_dir"/} ($np_cache_gone) ===" >> "$log" 2>&1 || true
    find "$np_cache_d" -depth -type d -empty -delete 2>/dev/null || true
    case "$np_cache_d" in (*/plugins/*) rmdir "${np_cache_d%/*}" 2>/dev/null || true ;; esac
  done
}

# A variant can bring a module name the base runner never had. Prefixes are copied from a
# template built before the variant existed, so that name has no entry in system32 and the
# loader will not reach the runner's copy: a forward into it fails with "module not found"
# and the first real call aborts the game. Putting the file in the prefix registers the
# name. A name the prefix already has resolves on its own and is left as it is, which is
# every DLL a variant merely replaces.
np_variant_stage_prefix() {
  [ -n "$np_variant_used" ] || return 0
  np_v_want=$(np_variant_arch)
  np_v_cstem=${CX_ROOT%/CrossOver}
  np_v_cstem=${np_v_cstem##*/}
  np_v_cstem=${np_v_cstem%@*}
  for np_v_name in $np_variant_used; do
    np_variant_read "$np_v_name" || continue
    np_v_nd=$(np_variant_norm "$np_v_dst")
    for np_v_from in "$np_v_src"/*-windows/*.dll; do
      [ -f "$np_v_from" ] || continue
      np_v_rel=${np_v_from#"$np_v_src"/}
      # The runner holds every architecture, the prefix only takes the one this tool runs.
      np_v_d_arch=$(np_variant_dir_arch "${np_v_rel%%/*}")
      case "$np_v_d_arch" in
        (i386) ;;
        (*) [ "$np_v_d_arch" = "$np_v_want" ] || continue ;;
      esac
      case "$np_v_rel" in
        (i386-windows/*) np_v_into="$WINEPREFIX/drive_c/windows/syswow64" ;;
        (*) np_v_into="$WINEPREFIX/drive_c/windows/system32" ;;
      esac
      # Copy what the runner ended up with, not the tree it was built from, and skip an
      # architecture this runner has no slot for -- the same rule the overlay applies.
      np_v_live="$CX_ROOT/$np_v_dst/$np_v_rel"
      [ -f "$np_v_live" ] && [ -d "$np_v_into" ] || continue
      np_v_reg="$np_v_into/${np_v_rel##*/}"
      np_v_mark="${np_v_into##*/}/${np_v_rel##*/}"
      np_v_cached="variants/$np_v_cstem/${np_v_nd:+$np_v_nd/}$np_v_rel"
      # Only a file registered here is ours to refresh after a rebuild.
      if [ -e "$np_v_reg" ]; then
        grep -qxF "$np_v_mark" "$WINEPREFIX/.notproton-variant-modules" 2>/dev/null || continue
        if cmp -s "$np_v_live" "$np_v_reg"; then
          np_cache_used "$np_v_cached"
          continue
        fi
      fi
      np_cache_origin "$np_v_live" "$np_v_cached"
      if np_clone "$np_origin" "$np_v_reg"; then
        grep -qxF "$np_v_mark" "$WINEPREFIX/.notproton-variant-modules" 2>/dev/null ||
          echo "$np_v_mark" >> "$WINEPREFIX/.notproton-variant-modules" || true
        np_variant_say "$np_v_name: registered ${np_v_rel##*/} in ${np_v_into##*/}"
      else
        np_variant_say "$np_v_name: could not register ${np_v_rel##*/} in ${np_v_into##*/}"
      fi
    done
  done
}

# What this launch sets itself, which neither a plugin's env nor a NOTPROTON_ENV_ option
# may replace. One list for both, so the two ways of setting a variable cannot differ.
np_env_reserved() {
  case "$1" in
    (DYLD_* | PATH | HOME | CX_ROOT | CX_HOME | CX_APPLEGPTK_LIBD3DSHARED_PATH | STEAM_COMPAT_* | \
     STEAM_DYLD_INSERT_LIBRARIES | WINEPREFIX | WINELOADER | WINESERVER | WINEDLLPATH | \
     WINEDLLOVERRIDES | WINEMSYNC | NOTPROTON_* | UID | EUID | PPID | SHELLOPTS | BASHOPTS)
      return 0 ;;
  esac
  return 1
}
np_feat_first() {
  np_conf_value "$np_conf_feat_table" "$1" "$2"
}
np_feat_requires() {
  np_conf_values "$np_conf_feat_table" "$1" requires | while IFS= read -r np_feat_req; do
    np_feat_req=$(np_home_path "$np_feat_req")
    [ -f "$np_feat_req" ] && { printf '%s' "$np_feat_req"; break; }
  done
}
np_feat_env_expand() {
  np_feat_xr=${1#*=}
  # shellcheck disable=SC2088 # a literal tilde is what is being matched
  case "$np_feat_xr" in
    ("~/"*) np_feat_xr="\$HOME/${np_feat_xr#"~/"}" ;;
  esac
  np_feat_xo="${1%%=*}="
  # shellcheck disable=SC2016 # the literal text $HOME is what is being replaced
  while :; do
    case "$np_feat_xr" in
      (*'$HOME'*)
        np_feat_xo="$np_feat_xo${np_feat_xr%%'$HOME'*}$HOME"
        np_feat_xr=${np_feat_xr#*'$HOME'} ;;
      (*) np_feat_xo="$np_feat_xo$np_feat_xr"; break ;;
    esac
  done
  printf '%s' "$np_feat_xo"
}
np_feat_portable() {
  for np_feat_pf in stage stage32 overrides patch variants launcher prelaunch postexit; do
    [ -z "$(np_feat_first "$1" "$np_feat_pf")" ] || return 1
  done
}
np_feat_shared_on() {
  np_feat_portable "$1" || return 1
  np_feat_sh=""
  if [ "$(np_feat_first "$1" inject)" = 1 ]; then
    np_feat_shl=$(np_feat_requires "$1")
    case ":$np_saved_libs:" in
      (*":${np_feat_shl:-/}:"*) np_feat_sh=1 ;;
      (*) return 1 ;;
    esac
  fi
  np_feat_shv=$(np_conf_values "$np_conf_feat_table" "$1" env)
  while IFS= read -r np_feat_she; do
    [ -n "$np_feat_she" ] || continue
    np_feat_shn=${np_feat_she%%=*}
    case "$np_feat_shn" in
      ("" | [0-9]* | *[!A-Z0-9_]*) return 1 ;;
    esac
    ! np_env_reserved "$np_feat_shn" || return 1
    np_feat_she=$(np_feat_env_expand "$np_feat_she")
    eval "np_feat_shc=\${$np_feat_shn-}"
    case "$np_feat_shn" in
      (*_PATH)
        # shellcheck disable=SC2154 # eval assigns np_feat_shc above
        case ":$np_feat_shc:" in
          (*":${np_feat_she#*=}:"*) ;;
          (*) return 1 ;;
        esac ;;
      (*) [ "$np_feat_shc" = "${np_feat_she#*=}" ] || return 1 ;;
    esac
    np_feat_sh=1
  done <<NP_FEAT_SHARED
$np_feat_shv
NP_FEAT_SHARED
  [ -n "$np_feat_sh" ]
}
np_feat_defaults_read() {
  printf ' %s ' "$(LC_ALL=C sed -n "s/^$np_feat_os \\(NOTPROTON_[A-Z0-9_]*\\)\$/\\1/p" \
    "$np_support/plugin-defaults" 2>/dev/null | tr '\n' ' ')"
}
np_feat_default_ok() {
  [ -z "$(np_feat_first "$1" type)" ] && [ -z "$(np_feat_first "$1" launch)" ] || return 1
  np_feat_don=$(np_feat_first "$1" on)
  np_feat_doff=$(np_feat_first "$1" off)
  [ "${np_feat_don:-1}" != "${np_feat_doff:-0}" ] || return 1
  [ "$2" = macos ] || return 0
  np_feat_portable "$1" && [ -z "$(np_feat_first "$1" present)" ] || return 1
  np_feat_denv=$(np_conf_values "$np_conf_feat_table" "$1" env)
  if [ "$(np_feat_first "$1" inject)" = 1 ] && [ -n "$(np_feat_first "$1" requires)" ]; then
    np_feat_dlib=$(np_feat_requires "$1")
    [ -z "$np_feat_dlib" ] || ! np_pe_file "$np_feat_dlib" || return 1
  else
    [ -n "$np_feat_denv" ] || return 1
  fi
  while IFS= read -r np_feat_de; do
    [ -z "$np_feat_de" ] || ! np_env_reserved "${np_feat_de%%=*}" || return 1
  done <<NP_FEAT_DENV
$np_feat_denv
NP_FEAT_DENV
}
np_feat_defaulted() {
  case "$np_feat_defaults" in (*" $1 "*) ;; (*) return 1 ;; esac
  np_feat_default_ok "$1" "$np_feat_os" || return 1
  np_feat_dapps=$(np_conf_values "$np_conf_feat_table" "$1" apps)
  [ -z "$np_feat_dapps" ] || printf '%s\n' "$np_feat_dapps" | grep -qxF -- "${app_id:-}"
}
np_feat_switched() {
  eval "np_feat_sv=\${$1-}"
  np_feat_sty=$(np_feat_first "$1" type)
  [ "$np_feat_sty" != button ] || return 1
  if [ -n "$np_feat_sty" ]; then
    # shellcheck disable=SC2154 # eval assigns np_feat_sv above
    [ -z "$np_feat_sv" ] || return 0
    case "$1" in
      (NOTPROTON_ENV_?*) ;;
      (*) return 1 ;;
    esac
    ! np_env_reserved "${1#NOTPROTON_ENV_}" || return 1
    eval "np_feat_sv=\${${1#NOTPROTON_ENV_}-}"
    [ -n "$np_feat_sv" ]
    return
  fi
  np_feat_son=$(np_feat_first "$1" on)
  [ -n "$np_feat_sv" ] || ! np_feat_defaulted "$1" || return 0
  [ "$np_feat_sv" = "${np_feat_son:-1}" ] || np_feat_shared_on "$1"
}
np_pe_file() {
  [ "$(od -An -v -tx1 -N2 "$1" 2>/dev/null | tr -d ' \n')" = 4d5a ]
}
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
np_feat_cw_of() {
  np_conf_values "$np_conf_feat_table" "$1" compatible_with
  np_conf_values "$np_conf_feat_table" "$1" tools
}
np_feat_for_tool() {
  np_feat_cw=$(np_feat_cw_of "$1")
  np_feat_cwid=$1
  np_feat_cwn=0
  while [ -z "$np_feat_cw" ] && [ "$np_feat_cwn" -lt 32 ]; do
    np_feat_cwid=$(np_feat_first "$np_feat_cwid" depends)
    [ -n "$np_feat_cwid" ] || break
    np_feat_cw=$(np_feat_cw_of "$np_feat_cwid")
    np_feat_cwn=$((np_feat_cwn + 1))
  done
  [ -n "$np_feat_cw" ] || np_feat_cw="rosetta
fex"
  while IFS= read -r np_feat_pat; do
    [ -n "$np_feat_pat" ] || continue
    # shellcheck disable=SC2254 # the pattern is a glob on purpose, and conf.c keeps it to one *
    case "$np_tool_name" in
      ($np_feat_pat) return 0 ;;
    esac
    # shellcheck disable=SC2254
    case "$np_flavor" in
      ($np_feat_pat) return 0 ;;
    esac
  done <<NP_FEAT_TOOLS
$np_feat_cw
NP_FEAT_TOOLS
  return 1
}

np_feat_dir="$np_support/plugins"
np_saved_libs=${NOTPROTON_PLUGIN_LIBS-}
np_feat_log() {
  echo "=== $* ===" >> "$log" 2>&1 || true
}
np_conf_feat_table=$(np_conf_normalise "$np_feat_dir" "" plugin "${np_config:+$np_config/plugins}") || np_conf_feat_table=""
np_conf_log "$np_conf_feat_table" plugins

np_feat_vgood=" "
np_feat_vbad=" "
np_feat_bad_variant() {
  for np_feat_bv in $(np_conf_values "$np_conf_feat_table" "$1" variants); do
    case "$np_feat_vgood" in (*" $np_feat_bv "*) continue ;; esac
    case "$np_feat_vbad" in (*" $np_feat_bv "*) return 0 ;; esac
    np_v_quiet=1
    if ! np_variant_for_tool "$np_feat_bv"; then
      np_v_quiet=""
      continue
    fi
    if np_variant_read "$np_feat_bv"; then
      np_feat_vgood="$np_feat_vgood$np_feat_bv "
    else
      np_feat_vbad="$np_feat_vbad$np_feat_bv "
      np_v_quiet=""
      return 0
    fi
    np_v_quiet=""
  done
  return 1
}
np_feat_installed() {
  { [ -z "$(np_feat_first "$1" requires)" ] || [ -n "$(np_feat_requires "$1")" ]; } &&
    ! np_feat_bad_variant "$1"
}
np_feat_os=windows
np_feat_defaults=$(np_feat_defaults_read)
np_tab=$(printf '\t')
# PE32+ x86_64 (64 86, then 0b 02) or PE32 i386 (4c 01, then 0b 01), after the "PE\0\0" at e_lfanew.
np_pe_loadable() {
  np_pe_at=$(od -An -v -tu4 -j60 -N4 "$1" 2>/dev/null | tr -d ' \n')
  case "$np_pe_at" in ("" | *[!0-9]*) return 1 ;; esac
  [ "$np_pe_at" -le 4096 ] || return 1
  np_pe_m=$(od -An -v -tx1 -j"$np_pe_at" -N6 "$1" 2>/dev/null | tr -d ' \n')
  np_pe_o=$(od -An -v -tx1 -j$((np_pe_at + 24)) -N2 "$1" 2>/dev/null | tr -d ' \n')
  [ "$np_pe_m$np_pe_o" = 5045000064860b02 ] || [ "$np_pe_m$np_pe_o" = 504500004c010b01 ]
}

np_d3dmetal_ok() {
  [ "${wine_unix##*/}" != aarch64-unix ] ||
    [ -f "${wine_unix%/lib/wine/*}/lib/apple_gptk/wine/aarch64-windows/d3d11.dll" ]
}
np_feat_backend() {
  np_feat_be=${CX_GRAPHICS_BACKEND:-auto}
  [ "$np_feat_be" != d3dmetal ] || np_d3dmetal_ok || np_feat_be=auto
  printf '%s' "$np_feat_be"
}
np_feat_for_backend() {
  np_feat_gb=$(np_feat_first "$1" graphics_backends)
  [ -n "$np_feat_gb" ] || return 0
  case " $np_feat_gb " in (*" $(np_feat_backend) "*) return 0 ;; esac
  return 1
}

np_feat_active() {
  [ "$2" -le 32 ] || return 1
  np_conf_has "$np_conf_feat_table" "$1" || return 1
  case " $np_feat_skipped " in (*" $1 "*) return 1 ;; esac
  np_feat_for_tool "$1" || return 1
  np_feat_for_backend "$1" || return 1
  if [ "$2" -eq 0 ] || [ "$(np_feat_first "$1" type)" != button ]; then
    np_feat_switched "$1" || return 1
  fi
  np_feat_installed "$1" || return 1
  np_feat_present "$1" || return 1
  np_feat_adep=$(np_feat_first "$1" depends)
  [ -z "$np_feat_adep" ] || np_feat_active "$np_feat_adep" $(($2 + 1))
}

np_feat_game_dir=$(dirname "${1:-.}")
np_feat_present() {
  np_feat_pl=$(np_conf_values "$np_conf_feat_table" "$1" present)
  [ -n "$np_feat_pl" ] || return 0
  shortcut_game_id "${SteamGameId-}" || return 1
  np_feat_ifs=$IFS
  IFS='
'
  for np_feat_pp in $np_feat_pl; do
    for np_feat_pf in "$np_feat_game_dir"/$np_feat_pp; do
      [ -f "$np_feat_pf" ] && { IFS=$np_feat_ifs; return 0; }
    done
  done
  IFS=$np_feat_ifs
  return 1
}

np_feat_skipped=""
np_feat_list=$(np_conf_ids "$np_conf_feat_table")

np_variant_group() {
  np_v_grp=$(np_conf_value "$np_conf_var_table" "$1" variant)
  printf '%s' "${np_v_grp:-$1}"
}
np_feat_depth() {
  np_feat_d=0
  np_feat_dk=$1
  while [ "$np_feat_d" -lt 32 ]; do
    np_feat_dk=$(np_feat_first "$np_feat_dk" depends)
    [ -n "$np_feat_dk" ] || break
    np_feat_d=$((np_feat_d + 1))
  done
  printf '%s' "$np_feat_d"
}
np_feat_pick_variants() {
  np_feat_variants=""
  np_feat_variant_keys=""
  np_feat_vkeys=$(for np_feat_vk in $np_feat_list; do
    [ -z "$(np_feat_first "$np_feat_vk" variants)" ] || printf '%s %s\n' "$(np_feat_depth "$np_feat_vk")" "$np_feat_vk"
  done | LC_ALL=C sort -s -n -k1,1 | cut -d' ' -f2)
  [ -n "$np_feat_vkeys" ] || return 0
  np_feat_taken=""
  for np_feat_v in $(np_variant_names "$np_variant"); do
    np_v_quiet=1
    ! np_variant_read "$np_feat_v" || np_feat_taken="$np_feat_taken$np_feat_v -
"
    np_v_quiet=""
  done
  for np_feat_vk in $np_feat_vkeys; do
    np_feat_active "$np_feat_vk" 0 || continue
    np_feat_vwant=$(for np_feat_v in $(np_conf_values "$np_conf_feat_table" "$np_feat_vk" variants); do
      if np_variant_for_tool "$np_feat_v"; then printf '%s\n' "$np_feat_v"; fi
    done)
    if [ -z "$np_feat_vwant" ]; then
      np_feat_log "$np_feat_vk has no variant for this tool, runs without one"
      continue
    fi
    np_feat_vmine=""
    np_feat_vwhy=""
    for np_feat_v in $np_feat_vwant; do
      np_feat_vg=$(np_variant_group "$np_feat_v")
      while read -r np_feat_tn np_feat_to; do
        [ -n "$np_feat_tn" ] && [ "$np_feat_tn" != "$np_feat_v" ] || continue
        [ "$(np_variant_group "$np_feat_tn")" = "$np_feat_vg" ] || continue
        if [ "$np_feat_to" = - ]; then
          np_feat_vwhy="launch options picked $np_feat_tn for $np_feat_vg"
        else
          np_feat_vwhy="$np_feat_to picked $np_feat_tn for $np_feat_vg"
        fi
        break
      done <<NP_FEAT_TAKEN
$np_feat_taken$np_feat_vmine
NP_FEAT_TAKEN
      [ -z "$np_feat_vwhy" ] || break
      np_feat_vmine="$np_feat_vmine$np_feat_v $np_feat_vk
"
    done
    if [ -n "$np_feat_vwhy" ]; then
      np_feat_skipped="$np_feat_skipped $np_feat_vk"
      np_feat_log "$np_feat_vk skipped, $np_feat_vwhy"
      continue
    fi
    np_feat_taken="$np_feat_taken$np_feat_vmine"
    np_feat_variant_keys="$np_feat_variant_keys $np_feat_vk"
    np_feat_log "$np_feat_vk adds variant $(printf '%s' "$np_feat_vwant" | tr '\n' '+')"
  done
  np_feat_variants=$(printf '%s' "$np_feat_taken" | awk '$2 == "-" { asked[$1] = 1; next } !asked[$1] { print $1 }' | LC_ALL=C sort -u | tr '\n' '+')
  np_feat_variants=${np_feat_variants%+}
}

np_variant=${NOTPROTON_RUNNER_VARIANT:-}
[ "$verb" != prepare-template ] || np_variant=""
np_variant_asked=$np_variant
case "$np_variant" in *[!A-Za-z0-9._+-]*) np_variant="" ;; esac
# Wine's arch
wine_unix="$np_support/runners/crossover-$np_build/CrossOver/lib/wine/aarch64-unix"
if [ "$np_flavor" = rosetta ] || [ ! -x "$wine_unix/wine.app/Contents/MacOS/wine" ] ||
  [ ! -x "${wine_unix%/lib/wine/*}/bin/wineserver-arm64" ]; then
  wine_unix="${wine_unix%/*}/x86_64-unix"
fi

np_from_defaults() {
  case " $np_defaulted " in *" $1="*) return 0 ;; esac
  return 1
}
np_defaulted=""
case "${np_flavor-}" in
  fex) np_defaults_runner=fex ;;
  rosetta) np_defaults_runner=rosetta ;;
  *) np_defaults_runner=rosetta; [ "${wine_unix##*/}" != aarch64-unix ] || np_defaults_runner=fex ;;
esac
np_defaults_file="$np_support/defaults-$np_defaults_runner"
if [ -n "${np_build-}" ] && [ -f "$np_support/defaults-override-$np_build-$np_defaults_runner" ]; then
  np_defaults_file="$np_support/defaults-override-$np_build-$np_defaults_runner"
fi
if [ "$verb" = waitforexitandrun ] && [ -f "$np_defaults_file" ] && [ -r "$np_defaults_file" ]; then
  while IFS= read -r line || [ -n "$line" ]; do
    key=${line%%=*}
    value=${line#*=}
    case "$line" in
      CX_GRAPHICS_BACKEND=dxmt | CX_GRAPHICS_BACKEND=dxvk | CX_GRAPHICS_BACKEND=wined3d) ;;
      CX_GRAPHICS_BACKEND=d3dmetal | D3DM_ENABLE_METALFX=[01])
        np_d3dmetal_ok || continue ;;
      ROSETTA_ADVERTISE_AVX=[01])
        [ "${wine_unix##*/}" != aarch64-unix ] || continue ;;
      FEX_X87REDUCEDPRECISION=[01])
        [ "${wine_unix##*/}" = aarch64-unix ] || continue ;;
      CX_X86_EMULATOR=fex | CX_X86_EMULATOR=crossarch)
        [ "${wine_unix##*/}" = aarch64-unix ] || continue ;;
      MTL_HUD_ENABLED=[01] | DXMT_ENABLE_NVEXT=[01] | DXMT_METALFX_SPATIAL_SWAPCHAIN=[01] | \
      WINEMSYNC=[01] | NOTPROTON_RETINA=[01] | NOTPROTON_RETINA_DPI=[01] | NOTPROTON_RAW_CONTROLLERS=[01] | NOTPROTON_DISABLE_HIDRAW=[01] | \
      NOTPROTON_GAME_MODE=[01]) ;;
      DXMT_CONFIG=*\;*)
        dxmt_added=""
        old_ifs=$IFS; IFS=";"
        set -f
        for clause in $value; do
          case "$clause" in d3d11.metalSpatialUpscaleFactor=*)
            case "${clause#*=}" in 1.5 | 1.72 | 2.0 | 3.0) ;; *) continue ;; esac
            if ! printf '%s' "${DXMT_CONFIG-}" | tr ';' '\n' \
              | grep -q '^[[:space:]]*d3d11\.metalSpatialUpscaleFactor[[:space:]]*='; then
              export DXMT_CONFIG="${DXMT_CONFIG:+$DXMT_CONFIG;}$clause"
              dxmt_added="${dxmt_added:+$dxmt_added;}$clause"
            fi ;;
          d3d11.preferredMaxFrameRate=*)
            case "${clause#*=}" in 30 | 40 | 60 | 120 | 144) ;; *) continue ;; esac
            if ! printf '%s' "${DXMT_CONFIG-}" | tr ';' '\n' \
              | grep -q '^[[:space:]]*d3d11\.preferredMaxFrameRate[[:space:]]*='; then
              export DXMT_CONFIG="${DXMT_CONFIG:+$DXMT_CONFIG;}$clause"
              dxmt_added="${dxmt_added:+$dxmt_added;}$clause"
            fi ;; esac
        done
        set +f; IFS=$old_ifs
        if [ -n "$dxmt_added" ]; then
          np_defaulted="$np_defaulted${np_defaulted:+ }DXMT_CONFIG=$dxmt_added"
        fi
        continue ;;
      DXMT_CONFIG=d3d11.metalSpatialUpscaleFactor=*)
        case "${value#*=}" in 1.5 | 1.72 | 2.0 | 3.0) ;; *) continue ;; esac
        if printf '%s' "${DXMT_CONFIG-}" | tr ';' '\n' \
          | grep -q '^[[:space:]]*d3d11\.metalSpatialUpscaleFactor[[:space:]]*='; then
          continue
        fi
        export DXMT_CONFIG="${DXMT_CONFIG:+$DXMT_CONFIG;}$value"
        np_defaulted="$np_defaulted${np_defaulted:+ }$line"
        continue ;;
      DXMT_CONFIG=d3d11.preferredMaxFrameRate=*)
        case "${value#*d3d11.preferredMaxFrameRate=}" in 30 | 40 | 60 | 120 | 144) ;; *) continue ;; esac
        if printf '%s' "${DXMT_CONFIG-}" | tr ';' '\n' \
          | grep -q '^[[:space:]]*d3d11\.preferredMaxFrameRate[[:space:]]*='; then
          continue
        fi
        export DXMT_CONFIG="${DXMT_CONFIG:+$DXMT_CONFIG;}$value"
        np_defaulted="$np_defaulted${np_defaulted:+ }$line"
        continue ;;
      *) continue ;;
    esac
    eval "[ -z \"\${$key+x}\" ]" || continue
    export "${line?}"
    np_defaulted="$np_defaulted${np_defaulted:+ }$line"
  done < "$np_defaults_file"
fi
[ "${CX_GRAPHICS_BACKEND-}" != auto ] || unset -v CX_GRAPHICS_BACKEND
[ "${CX_X86_EMULATOR-}" != auto ] || unset -v CX_X86_EMULATOR
unset -v NOTPROTON_PLUGIN_LIBS NOTPROTON_PLUGIN_PATCHES NOTPROTON_PLUGIN_DLLS

np_dropped=""
if [ "${wine_unix##*/}" = aarch64-unix ]; then
  np_drop_re='ROSETTA_ADVERTISE_AVX'
  if ! np_d3dmetal_ok; then
    np_drop_re='D3DM_[A-Z0-9_]*|ROSETTA_ADVERTISE_AVX'
    if [ "${CX_GRAPHICS_BACKEND:-}" = d3dmetal ]; then
      unset -v CX_GRAPHICS_BACKEND
      np_dropped="CX_GRAPHICS_BACKEND=d3dmetal"
    fi
  fi
  for name in $(env | LC_ALL=C sed -nE "s/^($np_drop_re)=.*/\\1/p" | LC_ALL=C sort); do
    unset -v "$name"
    np_dropped="$np_dropped${np_dropped:+ }$name"
  done
  fex_from=environment
  [ -n "${FEX_X87REDUCEDPRECISION+x}" ] || fex_from=default
  if np_from_defaults FEX_X87REDUCEDPRECISION; then fex_from=${np_defaults_file##*/}; fi
  export FEX_X87REDUCEDPRECISION="${FEX_X87REDUCEDPRECISION-1}"
else
  avx_from=environment
  [ -n "$ROSETTA_ADVERTISE_AVX" ] || avx_from=default
  if np_from_defaults ROSETTA_ADVERTISE_AVX; then avx_from=${np_defaults_file##*/}; fi
  export ROSETTA_ADVERTISE_AVX="${ROSETTA_ADVERTISE_AVX:-1}"
fi


np_feat_variants=""
[ "$verb" = prepare-template ] || np_feat_pick_variants
if [ -n "$np_feat_variants" ]; then
  np_variant="${np_variant:+$np_variant+}$np_feat_variants"
  np_variant_asked="${np_variant_asked:+$np_variant_asked+}$np_feat_variants"
fi
CX_ROOT="$np_support/runners/crossover-$np_build/CrossOver"
np_variant_key=""
np_variant_layout=""
if [ -n "$np_variant" ]; then
  if np_variant_resolve "$np_variant"; then
    CX_ROOT="$np_variant_root"
  else
    np_variant=""
    np_variant_key=""
    np_variant_layout=""
    np_variant_used=""
    for np_feat_vk in $np_feat_variant_keys; do
      np_feat_skipped="$np_feat_skipped $np_feat_vk"
      np_feat_log "$np_feat_vk skipped, its runner variant couldn't be set up"
    done
  fi
fi
export CX_ROOT
# CrossOver initializes Rosetta's Windows thread-state support even without D3DMetal.
if [ -f "$CX_ROOT/lib64/apple_gptk/external/libd3dshared.dylib" ]; then
  export CX_APPLEGPTK_LIBD3DSHARED_PATH="$CX_ROOT/lib64/apple_gptk/external/libd3dshared.dylib"
fi

wine_unix="$CX_ROOT/lib/wine/${wine_unix##*/}"
if [ "${wine_unix##*/}" = aarch64-unix ]; then
  WINELOADER="$wine_unix/wine.app/Contents/MacOS/wine"
  WINESERVER="$CX_ROOT/bin/wineserver-arm64"
else
  WINELOADER="$wine_unix/wine"
  WINESERVER="$CX_ROOT/bin/wineserver"
  [ -x "$WINESERVER" ] || WINESERVER="$CX_ROOT/bin/wineserver-x86"
fi
export WINELOADER WINESERVER

# CrossArch hangs with 16K pages and CrossOver can pick it based on the compat db.
np_4k=""
if [ "${wine_unix##*/}" = aarch64-unix ] && [ -d "$CX_ROOT/lib/apple_crossarchitecture" ] &&
   [ "$(sw_vers -productVersion 2>/dev/null | cut -d. -f1)" -ge 27 ] 2>/dev/null; then
  np_4k=1
fi
np_loader() {
  if [ -n "$np_4k" ] && [ -x "$ownlaunch" ]; then
    set -- NOTPROTON_4K_PAGES=1 NOTPROTON_NO_DISCLAIM=1 \
      ${DYLD_INSERT_LIBRARIES:+"DYLD_INSERT_LIBRARIES=$DYLD_INSERT_LIBRARIES"} "$@"
    (unset DYLD_INSERT_LIBRARIES; exec "$ownlaunch" "$@")
  else
    "$@"
  fi
}

# Keeps Wine from inheriting the prefix and template locks (fd 8 and 9).
without_lock_fds() {
  "$@" 8>&- 9>&-
}

user_dllpath="${WINEDLLPATH:-}"
# If two WINEDLLPATH directories have the same DLL, Wine uses the one listed first.
export WINEDLLPATH="$CX_ROOT/lib/wine/x86_64-windows:$wine_unix${WINEDLLPATH:+:$WINEDLLPATH}"
export PATH="$CX_ROOT/bin:$PATH"

{
  echo "=== notproton run $(date) ==="
  echo "verb=$verb"
  echo "args:"; for a in "$@"; do printf '  [%s]\n' "$a"; done
  echo "cwd=$(pwd)"
  echo "STEAM_COMPAT_DATA_PATH=$STEAM_COMPAT_DATA_PATH"
  echo "STEAM_COMPAT_INSTALL_PATH=$STEAM_COMPAT_INSTALL_PATH"
  echo "STEAM_COMPAT_APP_ID=$STEAM_COMPAT_APP_ID"
  echo "-- steam env passed through --"
  env | grep -iE '^(Steam|SDL_)' | sort
  [ -z "$np_defaulted" ] || echo "from ${np_defaults_file##*/}: $np_defaulted"
  [ -z "$np_dropped" ] || echo "ignored on arm64 Wine: $np_dropped"
} >> "$log" 2>&1 || true

stage_step="startup"
# shellcheck disable=SC2329 # the trap below invokes this
report_early_exit() {
  status=$?
  if [ "${np_postexit_due-}" = 1 ]; then
    kill_wine_prefix
    np_postexit_run "$status"
  fi
  [ "$status" = 0 ] && return 0
  echo "=== aborted during $stage_step (exit $status) before launch ===" \
    >> "$log" 2>&1 || true
}
trap report_early_exit EXIT

while :; do
  case "$STEAM_COMPAT_INSTALL_PATH" in
    ?*/) STEAM_COMPAT_INSTALL_PATH="${STEAM_COMPAT_INSTALL_PATH%/}" ;;
    *) break ;;
  esac
done
export STEAM_COMPAT_INSTALL_PATH

app_id="$STEAM_COMPAT_APP_ID"
case "$app_id" in ''|0) app_id="$SteamAppId" ;; esac
case "$app_id" in ''|0) app_id=$(basename "$STEAM_COMPAT_DATA_PATH" 2>/dev/null) ;; esac
case "$app_id" in ''|*[!0-9]*) app_id=0 ;; esac
echo "app_id=$app_id (STEAM_COMPAT_APP_ID=$STEAM_COMPAT_APP_ID)" >> "$log" 2>&1 || true

# Steam does not set SteamAppId or SteamGameId for helpers like the install-script
# evaluator. If they are set, SteamAPI_Init registers the helper as the running game so the
# real launch fails with AppError_16. Not applicable to non-Steam shortcuts, which come in
# as waitforexitandrun.
case "$verb" in
  waitforexitandrun)
    # Some games are poorly engineered and treat a shortcut's SteamAppID as if it were a real
    # Steam appid. Those games immediately fail Steam ownership checks rather than looking
    # inward and realizing that the actual game build that is running is a version that was
    # sold outside of Steam and that the applicable ownership checks should be performed (not
    # the Steam ones). Rockstar: do better?
    if shortcut_game_id "$SteamGameId"; then
      unset SteamAppId
    else
      [ -n "$SteamAppId" ] || export SteamAppId="$app_id"
    fi
    [ -n "$SteamGameId" ] || export SteamGameId="$app_id"
    ;;
esac

prefix_machine() {
  dll="$WINEPREFIX/drive_c/windows/system32/ntdll.dll"
  [ -f "$dll" ] || return 1
  off=$(od -A n -t u4 -j 60 -N 4 "$dll" 2>/dev/null | tr -d ' ')
  case "$off" in ''|*[!0-9]*) return 1 ;; esac
  sig=$(od -A n -t x1 -j "$off" -N 4 "$dll" 2>/dev/null | tr -d ' \n')
  [ "$sig" = 50450000 ] || return 1
  od -A n -t x2 -j "$((off + 4))" -N 2 "$dll" 2>/dev/null | tr -d ' \n'
}

tool_name() {
  case "$1" in
    aa64) printf 'ARM64' ;;
    8664) printf 'Rosetta' ;;
    *) printf '32-bit' ;;
  esac
}

# CrossOver's previews are versioned by date, which reads as a release without the word.
preview_name() {
  case "$1" in
    # Prevents dialog wrapping in the middle of a version of a compatibility tool
    "CrossOver 20"[0-9][0-9]" "*)
      printf 'CrossOver Preview %s' "$(printf '%s' "${1#CrossOver }" \
        | sed "s/ /$(printf '\302\240')/g; s/-/$(printf '\342\200\221')/g")" ;;
    *) printf '%s' "$1" ;;
  esac
}

running_name() {
  run_name=$1
  case "$run_name" in *" - Rosetta" | *" - FEX") run_name=${run_name% - *} ;; esac
  if [ "$2" = ARM64 ]; then
    preview_name "$run_name"
  else
    printf '%s, running through %s' "$(preview_name "$run_name")" "$2"
  fi
}

# Steam passes "run" for helpers such as install scripts, which get no dialog.
show_alert() {
  [ "$verb" != run ] && [ "$verb" != prepare-template ] || return 0
  exec 8>&- 9>&-
  osascript >/dev/null 2>&1 <<APPLESCRIPT || true
display alert "$1" message "$2" as critical
APPLESCRIPT
}

# A quote or backslash in the text would end the AppleScript string early.
alert_safe() {
  # shellcheck disable=SC1003 # the pair deletes a literal backslash, not a quote
  printf '%s' "$1" | tr -d '"\\'
}

# The log path reaches AppleScript as an argument, so a quote in it cannot end a string.
show_rebuild_failure() {
  [ "$verb" != run ] || return 0
  exec 8>&- 9>&-
  answer=$(osascript - "$log" <<'APPLESCRIPT'
on run argv
  set answer to display alert "Prefix rebuild failed!" message ("Check notproton-run.log at " & (item 1 of argv) & ".") as critical buttons {"Open Log", "OK"} default button "OK"
  return button returned of answer
end run
APPLESCRIPT
  ) || answer=""
  [ "$answer" != "Open Log" ] || { [ -f "$log" ] && [ ! -L "$log" ] && open -t "$log" >/dev/null 2>&1; } || true
}

# Steam shows the game as running while this waits, and Stop kills the script's process
# group and children. A rebuild killed between its two renames leaves no pfx at all, so the
# app runs outside both: the inner subshell is reparented to launchd and the app calls
# setsid. The script only waits for the exit status the subshell leaves behind.
run_rebuild() {
  rebuild_exit="$STEAM_COMPAT_DATA_PATH/notproton-rebuild-exit"
  rebuild_lock="$STEAM_COMPAT_DATA_PATH/.notproton-rebuild.lock"
  rm -f "$rebuild_exit"
  (
    (
      env -i HOME="$HOME" TMPDIR="${TMPDIR:-/tmp}" PATH=/usr/bin:/bin:/usr/sbin:/sbin \
        NOTPROTON_REBUILD_WINDOW=1 \
        "$1" --rebuild-prefix "$STEAM_COMPAT_DATA_PATH" "${np_tool_dir##*/}" \
        "$np_build" "$np_flavor" "$2" >> "$log" 2>&1 < /dev/null
      echo "$?" > "$rebuild_exit.$$" && mv -f "$rebuild_exit.$$" "$rebuild_exit"
    ) &
  )
  waited=0
  while [ ! -f "$rebuild_exit" ]; do
    sleep 1
    waited=$((waited + 1))
    # Nothing holds the lock once the app is gone. The grace covers its startup.
    if [ "$waited" -gt 30 ] && /usr/bin/lockf -s -t 0 "$rebuild_lock" true 2>/dev/null; then
      sleep 2
      [ -f "$rebuild_exit" ] || return 1
    fi
  done
  read -r rebuild_status_code < "$rebuild_exit" || rebuild_status_code=1
  rm -f "$rebuild_exit"
  [ "$rebuild_status_code" = 0 ]
}

# $1 is the title, $2 the message. With $3, that button skips the rebuild and the launch goes on.
rebuild_prefix() {
  # Install-script helpers must never prompt or rebuild behind the player's back.
  [ "$verb" != run ] || { [ -n "$3" ] && return 0; exit 1; }
  [ "${np_rebuilt:-0}" != 1 ] || {
    show_rebuild_failure
    exit 1
  }
  exec 8>&- 9>&-
  # AppleScript run from a shell has no icon of its own, so caution comes badged with a folder.
  icon=$(cat "$np_support/app-executable" 2>/dev/null) || icon=""
  icon="${icon%/Contents/MacOS/*}/Contents/Resources/NotProton.icns"
  [ -f "$icon" ] || icon=""
  choice=$(osascript - "$1" "$2" "${3:-Cancel}" "$icon" <<'APPLESCRIPT'
on run argv
  set choices to {item 3 of argv, "Rebuild Prefix", "Backup & Rebuild Prefix"}
  if item 4 of argv is "" then
    set answer to display dialog (item 2 of argv) with title (item 1 of argv) buttons choices default button "Backup & Rebuild Prefix" cancel button (item 3 of argv) with icon caution
  else
    set answer to display dialog (item 2 of argv) with title (item 1 of argv) buttons choices default button "Backup & Rebuild Prefix" cancel button (item 3 of argv) with icon ((POSIX file (item 4 of argv)) as alias)
  end if
  return button returned of answer
end run
APPLESCRIPT
  ) || choice=""
  case "$choice" in
    'Backup & Rebuild Prefix') backup=keep-backup ;;
    'Rebuild Prefix') backup=discard-backup ;;
    *)
      [ -n "$3" ] || exit 1
      prepare_prefix_directory || exit 1
      return 0
      ;;
  esac
  executable=$(cat "$np_support/app-executable" 2>/dev/null) || executable=""
  if [ ! -x "$executable" ]; then
    show_alert "Couldn't find the NotProton app" "The prefix wasn't rebuilt and the game wasn't launched, because the NotProton app was moved or deleted since it was installed, or was installed from a disk image or Downloads. Move NotProton to Applications, open it and click Install again, then launch the game."
    exit 1
  fi
  if ! run_rebuild "$executable" "$backup"; then
    # This dialog says it failed, so the page should not say it again later. A refusal
    # because another rebuild runs left that rebuild's progress, which stays.
    rebuild_status="$STEAM_COMPAT_DATA_PATH/notproton-rebuild"
    [ "$(head -n 1 "$rebuild_status" 2>/dev/null)" != failed ] || rm -f "$rebuild_status"
    show_rebuild_failure
    exit 1
  fi
  rm -f "$STEAM_COMPAT_DATA_PATH/notproton-switch" "$STEAM_COMPAT_DATA_PATH/notproton-rebuild"
  # A competing launch or rebuild may have run while the dialog was open.
  # Retake the normal launch lock and check both mismatches before touching Wine.
  if ! prepare_prefix_directory; then
    show_alert "Prefix rebuilt" "Another launch is using this prefix. Wait for it to finish, then launch the game again."
    exit 1
  fi
  np_rebuilt=1
  note_other_build
  refuse_foreign_prefix
}

# Seeding in 1.1.0 through 1.2.8 left this behind on exFAT.
refuse_unseeded_prefix() {
  [ -d "$WINEPREFIX/dosdevices" ] && [ ! -L "$WINEPREFIX/dosdevices" ] || return 0
  [ ! -e "$WINEPREFIX/dosdevices/c:" ] && [ ! -L "$WINEPREFIX/dosdevices/c:" ] || return 0
  [ ! -f "$WINEPREFIX/drive_c/windows/system32/ntdll.dll" ] || return 0
  echo "=== an earlier seed left this prefix without drive C:, rebuild the prefix in NotProton ===" >> "$log" 2>&1 || true
  case "${wine_unix##*/}" in
    aarch64-unix) now_arch=aa64 ;;
    *) now_arch=8664 ;;
  esac
  rebuild_prefix "This game needs its prefix rebuilt" "An earlier version of NotProton couldn't finish setting up this game's prefix, so the game can't start.

Do you want to rebuild the prefix for $(running_name "$np_display" "$(tool_name "$now_arch")")? Your save games will be preserved and not lost."
}

refuse_foreign_prefix() {
  case "${wine_unix##*/}" in
    aarch64-unix) want=aa64 ;;
    *) want=8664 ;;
  esac
  have=$(prefix_machine) || return 0
  [ "$have" = "$want" ] && return 0
  echo "=== prefix ntdll is $have and this compatibility tool wants $want, rebuild the prefix in NotProton ===" >> "$log" 2>&1 || true
  had_tool=$(tool_name "$have")
  want_tool=$(tool_name "$want")
  explanation="$had_tool prefixes cannot be used with $want_tool versions of CrossOver unless they are rebuilt."
  # note_other_build read the build that set up the prefix.
  case "$have:$had_display" in
    aa64:?* | 8664:?*)
      explanation="This game's prefix was last used by $(running_name "$had_display" "$had_tool"). $explanation"
      ;;
  esac
  rebuild_prefix "This game needs its prefix rebuilt" "$explanation

Do you want to rebuild the prefix for $(running_name "$np_display" "$want_tool")? Your save games will be preserved and not lost."
}

last_wine_build() {
  updated_file="$STEAM_COMPAT_DATA_PATH/pfx/.update-timestamp"
  [ -r "$updated_file" ] || return 0
  read -r updated _ < "$updated_file" || true
  # Wine ends the line with CRLF.
  updated=${updated%"$(printf '\r')"}
  case "$updated" in '' | *[!0-9]*) return 0 ;; esac
  [ "$updated" = "$(stat -f %m "$CX_ROOT/share/wine/wine.inf" 2>/dev/null)" ] && return 0
  had_build=other
  had_display="another version of CrossOver"
  for inf in "$np_support"/runners/crossover-*/CrossOver/share/wine/wine.inf; do
    [ ! -e "${inf%/share/wine/wine.inf}/.notproton-variant" ] || continue
    [ "$(stat -f %m "$inf" 2>/dev/null)" = "$updated" ] || continue
    if [ "$had_build" != other ]; then
      had_build=other
      had_display="another version of CrossOver"
      break
    fi
    had_build=${inf#"$np_support/runners/crossover-"}
    had_build=${had_build%%/*}
    had_display=$(awk -F '\t' -v b="$had_build" '$2 == b { print $4; exit }' \
      "$np_support/tools" 2>/dev/null) || had_display=""
  done
}

# A prefix from another build of the same arch runs as is, in either direction. Its
# .update-timestamp no longer matches wine.inf, and Wine reruns wine.inf on first start,
# which replaces builtin DLLs and keeps native ones.
note_other_build() {
  record="$STEAM_COMPAT_DATA_PATH/notproton-build"
  had_build=""
  had_display=""
  if [ -r "$record" ]; then
    {
      read -r had_build || true
      read -r had_display || true
    } < "$record"
  else
    last_wine_build
  fi
  if [ -n "$had_build" ] && [ "$had_build" != "$np_build" ]; then
    echo "=== prefix was last run by build $had_build (${had_display:-unknown}), Wine updates it for $np_build ===" >> "$log" 2>&1 || true
    case "${wine_unix##*/}:$(prefix_machine)" in
      aarch64-unix:8664 | aarch64-unix:014c | x86_64-unix:aa64 | x86_64-unix:014c) return 0 ;;
    esac
    switch="$STEAM_COMPAT_DATA_PATH/notproton-switch"
    rm -f "$switch"
    # Only a build the game is known to have run on can be blamed for a crash after the switch.
    if [ "$(head -1 "$STEAM_COMPAT_DATA_PATH/notproton-healthy" 2>/dev/null)" = "$had_build" ]; then
      printf '%s\n%s\n0\n' "$had_build" "${had_display:-CrossOver build $had_build}" > "$switch" 2>/dev/null || true
    fi
  fi
}

# Healthy is a session Steam did not cut short or that lasted, with no Wine crash. Failed is a
# crash within the first minute. Anything else says nothing about the build.
session_health() {
  crashed=0
  grep -q -E 'Unhandled (page fault|exception)|err:module:import_dll' "$1" 2>/dev/null && crashed=1
  if [ "$crashed" = 1 ] && [ "$2" -lt 60 ] && [ "$3" != 1 ]; then
    echo failed
  elif [ "$crashed" = 0 ] && { [ "$3" != 1 ] || [ "$2" -ge 60 ]; }; then
    echo healthy
  else
    echo unknown
  fi
}

set_switch_state() {
  if ! { sed -n 1,2p "$switch" && printf '%s\n' "$1"; } > "$switch.$$" \
    || ! mv -f "$switch.$$" "$switch"; then
    rm -f "$switch.$$"
  fi
}

# The switch record is old build, its name, then the healthy sessions since or "failed".
# Two healthy sessions clear it.
record_session() {
  switch="$STEAM_COMPAT_DATA_PATH/notproton-switch"
  health=$(session_health "$1" "$2" "$3")
  echo "=== session health: $health after $2s ===" >> "$log" 2>&1 || true
  case "$health" in
    healthy)
      printf '%s\n' "$np_build" > "$STEAM_COMPAT_DATA_PATH/notproton-healthy" 2>/dev/null || true
      [ -f "$switch" ] || return 0
      count=$(sed -n 3p "$switch")
      case "$count" in
        0) set_switch_state 1 ;;
        *) rm -f "$switch" ;;
      esac
      ;;
    failed)
      [ -f "$switch" ] || return 0
      set_switch_state failed
      ;;
  esac
}

# Asked once per switch, at the next launch after the crash.
offer_switch_rebuild() {
  switch="$STEAM_COMPAT_DATA_PATH/notproton-switch"
  [ "$(sed -n 3p "$switch" 2>/dev/null)" = failed ] || return 0
  [ "$verb" != run ] || return 0
  old_display=$(sed -n 2p "$switch")
  case "${wine_unix##*/}" in
    aarch64-unix) now_arch=aa64 ;;
    *) now_arch=8664 ;;
  esac
  rm -f "$switch"
  echo "=== last session crashed after switching from $old_display, offering a rebuild ===" >> "$log" 2>&1 || true
  rebuild_prefix "This game may need its prefix rebuilt" \
    "Something appears to have gone wrong the last time you ran this game! Rebuilding the prefix may fix it.

Rebuild your prefix for $(running_name "$np_display" "$(tool_name "$now_arch")")? Your save games will be preserved and not lost." \
    "Launch Without Rebuilding"
}

# Wine reruns wine.inf only when its mtime changes, which swapping a variant's files doesn't do.
note_variant_switch() {
  record="$STEAM_COMPAT_DATA_PATH/notproton-variant"
  had=$(cat "$record" 2>/dev/null || true)
  if [ "$had" != "$np_variant_layout" ] && [ -f "$WINEPREFIX/system.reg" ]; then
    printf '0\n' > "$WINEPREFIX/.update-timestamp" 2>/dev/null || true
    echo "=== runner variant files changed (${had:-none} to ${np_variant_layout:-none}), wine.inf reruns ===" >> "$log" 2>&1 || true
  fi
  if [ -n "$np_variant_layout" ]; then
    printf '%s\n' "$np_variant_layout" > "$record" 2>/dev/null || true
  else
    rm -f "$record"
  fi
}

claim_prefix() {
  [ -r "$STEAM_COMPAT_DATA_PATH/notproton-build" ] \
    || echo "=== prefix claimed by build $np_build ===" >> "$log" 2>&1 || true
  printf '%s\n%s\n' "$np_build" "$np_display" > "$STEAM_COMPAT_DATA_PATH/notproton-build" 2>/dev/null \
    || echo "=== could not record build $np_build in the prefix ===" >> "$log" 2>&1 || true
}
# Steam cloud related
merge_user_dir() {
  src=$1
  dst=$2
  failed=
  set -- ""
  while [ "$#" -gt 0 ]; do
    rest=$1
    shift
    src_dir="$src$rest"
    dst_dir="$dst$rest"
    if [ ! -r "$src_dir" ] || [ ! -x "$src_dir" ]; then failed=1; continue; fi
    if [ -L "$dst_dir" ]; then failed=1; continue; fi
    probe=$dst_dir
    through=
    while [ -n "$probe" ] && [ "$probe" != "$dst" ]; do
      if [ -L "$probe" ]; then through=1; break; fi
      probe=${probe%/*}
    done
    if [ -n "$through" ]; then
      echo "=== $rest is held by a link, merge refused ===" >> "$log" 2>&1 || true
      failed=1
      continue
    fi
    if [ -e "$dst_dir" ] && [ ! -d "$dst_dir" ]; then
      failed=1
      continue
    fi
    if ! mkdir -p "$dst_dir" 2>/dev/null; then failed=1; continue; fi
    for entry in "$src_dir"/* "$src_dir"/.[!.]* "$src_dir"/..?*; do
      [ -e "$entry" ] || [ -L "$entry" ] || continue
      name=${entry##*/}
      if [ -d "$entry" ] && [ ! -L "$entry" ]; then
        set -- "$@" "$rest/$name"
        continue
      fi
      landing="$dst_dir/$name"
      if [ -e "$landing" ] || [ -L "$landing" ]; then
        if [ -L "$entry" ] && [ -L "$landing" ] \
          && [ "$(readlink "$entry")" = "$(readlink "$landing")" ]; then continue; fi
        if [ -f "$entry" ] && [ ! -L "$entry" ] && [ -f "$landing" ] \
          && [ ! -L "$landing" ] && cmp -s "$entry" "$landing"; then continue; fi
        echo "=== conflicting profile file: $landing ===" >> "$log" 2>&1 || true
        failed=1
        continue
      fi
      if [ -L "$entry" ]; then
        if ! cp -Ppn "$entry" "$landing" 2>/dev/null; then
          failed=1
        fi
      else
        if ! cp -pn "$entry" "$landing" 2>/dev/null || ! cmp -s "$entry" "$landing"; then
          failed=1
        fi
        chmod u+w "$landing" 2>/dev/null || true
      fi
    done
  done
  [ -z "$failed" ]
}

# Steam Cloud stuff
migrate_user_paths() {
  profile=$1
  migration_failed=0
  for pair in \
    "Local Settings/Application Data|AppData/Local|../AppData/Local" \
    "Application Data|AppData/Roaming|./AppData/Roaming" \
    "My Documents|Documents|./Documents"; do
    old_rel=${pair%%|*}
    rest=${pair#*|}
    new_rel=${rest%%|*}
    link=${rest#*|}
    old="$profile/$old_rel"
    new="$profile/$new_rel"
    case "$(readlink "$new" 2>/dev/null || true)" in
      *"drive_c/users/steamuser/$old_rel") rm -f "$new" 2>/dev/null || true ;;
    esac
    if [ -L "$new" ]; then
      echo "=== $new_rel is a link, rebuild the prefix for cloud saves ===" \
        >> "$log" 2>&1 || true
      migration_failed=1
      continue
    fi
    held=
    for rel in "$old_rel" "$new_rel"; do
      probe=$rel
      while [ "$probe" != "${probe%/*}" ]; do
        probe=${probe%/*}
        if [ -L "$profile/$probe" ]; then held=$probe; break; fi
      done
      if [ -n "$held" ]; then break; fi
    done
    if [ -n "$held" ]; then
      echo "=== $held is a link, rebuild the prefix for cloud saves ===" \
        >> "$log" 2>&1 || true
      migration_failed=1
      continue
    fi
    if [ -e "$old" ] && [ ! -L "$old" ]; then
      if ! merge_user_dir "$old" "$new"; then
        echo "=== $old_rel did not merge into $new_rel, left in place ===" \
          >> "$log" 2>&1 || true
        migration_failed=1
        continue
      fi
      backup="$old BACKUP"
      backup_number=2
      while [ -e "$backup" ] || [ -L "$backup" ]; do
        backup="$old BACKUP $backup_number"
        backup_number=$((backup_number + 1))
      done
      if ! mv "$old" "$backup" 2>> "$log"; then
        echo "=== $old_rel could not be moved aside, cloud saves stay split ===" \
          >> "$log" 2>&1 || true
        migration_failed=1
        continue
      fi
    fi
    if [ ! -e "$old" ] && [ ! -L "$old" ]; then
      mkdir -p "${old%/*}" 2>/dev/null || true
      ln -s "$link" "$old" 2>/dev/null \
        || echo "=== $old_rel could not be aliased onto $new_rel ===" >> "$log" 2>&1 \
        || true
    elif [ -L "$old" ] && [ "$(readlink "$old")" != "$link" ]; then
      rm -f "$old" 2>/dev/null || true
      ln -s "$link" "$old" 2>/dev/null \
        || echo "=== $old_rel could not be aliased onto $new_rel ===" >> "$log" 2>&1 \
        || true
    fi
  done
  [ "$migration_failed" -eq 0 ]
}

lay_out_proton_profile() {
  users="${1:-$WINEPREFIX}/drive_c/users"
  if [ -d "$users/crossover" ] && [ ! -L "$users/crossover" ]; then
    echo "=== prefix predates the steamuser layout, rebuild it for cloud saves ===" \
      >> "$log" 2>&1 || true
    return 0
  fi
  profile="$users/steamuser"
  if [ -L "$profile" ]; then
    echo "=== the profile is a link, rebuild the prefix for cloud saves ===" \
      >> "$log" 2>&1 || true
    return 0
  fi
  mkdir -p "$profile" 2>/dev/null || return 0
  for folder in Documents Desktop Downloads Music Pictures Videos Templates \
      AppData/Local AppData/Roaming; do
    mkdir -p "$profile/$folder" 2>/dev/null || true
  done
  migrate_user_paths "$profile" || return 1
  if [ -L "$users/crossover" ] && [ ! -e "$users/crossover" ]; then
    rm -f "$users/crossover" 2>/dev/null || true
  fi
  if [ ! -e "$users/crossover" ] \
    && ln -s steamuser "$users/crossover" 2>/dev/null; then
    echo "=== pointed crossover at steamuser ===" >> "$log" 2>&1 || true
  fi
}

hidraw_lines() {
  printf '%s\n' "$2" | while read -r id; do
    [ -n "$id" ] || continue
    if [ "$1" = add ]; then
      printf '%s\r\n' "[HKEY_LOCAL_MACHINE\\System\\CurrentControlSet\\Services\\WineBus\\Devices\\$id]" \
        '"Hidraw"=dword:00000000' ''
    else
      printf '%s\r\n' "[-HKEY_LOCAL_MACHINE\\System\\CurrentControlSet\\Services\\WineBus\\Devices\\$id]" ''
    fi
  done
}

write_owned_controllers() {
  if printf '%s\n' "$1" | sed '/^$/d' | sort -u > "$controllers_file.new" \
    && mv -f "$controllers_file.new" "$controllers_file"; then
    return 0
  fi
  rm -f "$controllers_file.new"
  return 1
}

# Proton hides the controllers that Steam Input handles from the Wine process. CrossOver
# still reads a few directly (DualSense, DualShock 4, Switch 1 Pro Controller and Joy-Cons),
# so Hidraw=0 hides those too. The Switch controllers get Hidraw=0 even when Steam Input
# is off, to avoid silently breaking controller support in most games.
plan_hidden_controllers() {
  controllers_file="$STEAM_COMPAT_DATA_PATH/notproton-hidden-controllers"
  controllers_add=""
  controllers_remove=""
  controllers_wanted=""
  [ -n "$STEAM_COMPAT_DATA_PATH" ] && [ ! -L "$controllers_file" ] || return 1
  owned=""
  [ ! -f "$controllers_file" ] || owned=$(sed -n '/^[0-9a-f]\{4\}\/[0-9a-f]\{4\}$/p' "$controllers_file")
  if [ "${reg_scanned-}" = 1 ]; then
    in_registry="$reg_in_registry"
  else
    in_registry=""
    [ ! -f "$WINEPREFIX/system.reg" ] || in_registry=$(LC_ALL=C awk '
      /^\[/ {
        line = tolower($0)
        prefix = "[system\\\\controlset001\\\\services\\\\winebus\\\\devices\\\\"
        if (index(line, prefix) != 1) next
        id = substr(line, length(prefix) + 1, 9)
        if (id ~ /^[0-9a-f]{4}\/[0-9a-f]{4}$/ && substr(line, length(prefix) + 10, 1) == "]") print id
      }' "$WINEPREFIX/system.reg" \
      | sort -u)
  fi
  ctrl_plan=$(printf 'OWN\n%s\nREG\n%s\n' "$owned" "$in_registry" | LC_ALL=C awk \
    -v raw="$NOTPROTON_RAW_CONTROLLERS" \
    -v verb="$verb" \
    -v ign="$SDL_GAMECONTROLLER_IGNORE_DEVICES" \
    -v exc="$SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT" '
    function parse_sdl(s, dst,   a, n, i, t) {
      n = split(s, a, ",")
      for (i = 1; i <= n; i++) {
        t = tolower(a[i])
        gsub(/^[ \t]+|[ \t]+$/, "", t)
        if (t ~ /^0x[0-9a-f]{4}\/0x[0-9a-f]{4}$/) {
          dst[substr(t, 3, 4) "/" substr(t, 10, 4)] = 1
        }
      }
    }
    $0 == "OWN" { sec = 1; next }
    $0 == "REG" { sec = 2; next }
    $0 == "" { next }
    sec == 1 { own[$0] = 1; next }
    sec == 2 { reg[$0] = 1; next }
    END {
      if (raw != "1") {
        parse_sdl(ign, want)
        parse_sdl(exc, excl)
        for (id in excl) delete want[id]
        want["057e/2006"] = 1
        want["057e/2007"] = 1
        want["057e/2009"] = 1
        if (verb == "run") {
          for (id in own) want[id] = 1
        }
        for (id in reg) {
          if (!(id in own)) delete want[id]
        }
      }
      for (id in want) {
        print "W\t" id
        if (!(id in reg)) print "A\t" id
      }
      for (id in own) {
        if (!(id in want)) print "R\t" id
      }
    }' | LC_ALL=C sort)
  nl='
'
  controllers_wanted=""
  controllers_add=""
  controllers_remove=""
  while IFS='	' read -r ck cid; do
    case "$ck" in
      W) controllers_wanted="${controllers_wanted:+$controllers_wanted$nl}$cid" ;;
      A) controllers_add="${controllers_add:+$controllers_add$nl}$cid" ;;
      R) controllers_remove="${controllers_remove:+$controllers_remove$nl}$cid" ;;
    esac
  done <<NP_CTRL_PLAN
$ctrl_plan
NP_CTRL_PLAN
  if [ -f "$controllers_file" ] && [ -z "$controllers_add" ]; then
    return 0
  fi
  write_owned_controllers "$owned
$controllers_wanted"
}

# Sets Wine's DisableHidraw for games with "Disable hidraw" checked. When it's
# unchecked, the value is removed only if NotProton set it.
plan_disable_hidraw() {
  hidraw_file="$STEAM_COMPAT_DATA_PATH/notproton-disable-hidraw"
  hidraw_value=""
  [ -n "$STEAM_COMPAT_DATA_PATH" ] && [ ! -L "$hidraw_file" ] || return 1
  if [ "${reg_scanned-}" = 1 ]; then
    hidraw_set="$reg_hidraw_set"
  else
    hidraw_set=""
    [ ! -f "$WINEPREFIX/system.reg" ] || hidraw_set=$(LC_ALL=C awk '
        /^\[/ { s = index(tolower($0), "[system\\\\controlset001\\\\services\\\\winebus]") == 1; next }
        s && tolower($0) == "\"disablehidraw\"=dword:00000001" { print 1; exit }' "$WINEPREFIX/system.reg")
  fi
  if [ "$NOTPROTON_DISABLE_HIDRAW" = "1" ]; then
    [ -n "$hidraw_set" ] || hidraw_value='"DisableHidraw"=dword:00000001'
  elif [ -f "$hidraw_file" ] && [ -n "$hidraw_set" ]; then
    hidraw_value='"DisableHidraw"=-'
  fi
}

winebus_lines() {
  [ -n "$hidraw_value" ] || return 0
  printf '%s\r\n' '[HKEY_LOCAL_MACHINE\System\CurrentControlSet\Services\WineBus]' "$hidraw_value" ''
}

# High Resolution doubles LogPixels and turning it off halves it.
# NOTPROTON_RETINA_DPI=0 never doubles it (Wine shrinks non-DPI-aware games) and undoes a doubling left at 192 or more.
plan_logpixels() {
  dpi_value=""
  new_dpi=""
  if [ "${reg_scanned-}" = 1 ]; then
    retina_was="$reg_retina_was"
    dpi="${reg_user_dpi:-$reg_sys_dpi}"
  else
    dpi_registry=/dev/null
    [ ! -f "$WINEPREFIX/user.reg" ] || dpi_registry="$WINEPREFIX/user.reg"
    read -r retina_was dpi <<EOF
$(LC_ALL=C awk '
  /^\[/ { s = 0
    line = tolower($0)
    if (index(line, "[software\\\\wine\\\\mac driver]") == 1) s = 1
    else if (index(line, "[control panel\\\\desktop]") == 1) s = 2
    next }
  s { $0 = tolower($0) }
  s == 1 && $0 ~ /^"retinamode"="[yt1]/ { r = 1 }
  s == 2 && $0 ~ /^"logpixels"=dword:[0-9a-f]+$/ && length($0) <= 26 { d = substr($0, 19) }
  END { print r + 0, d }' "$dpi_registry")
EOF
    [ -n "$dpi" ] || [ ! -f "$WINEPREFIX/system.reg" ] || dpi=$(LC_ALL=C awk '
        /^\[/ { s = index(tolower($0), "[system\\\\controlset001\\\\hardware profiles\\\\current\\\\software\\\\fonts]") == 1; next }
        s { $0 = tolower($0) }
        s && $0 ~ /^"logpixels"=dword:[0-9a-f]+$/ && length($0) <= 26 { print substr($0, 19); exit }' "$WINEPREFIX/system.reg")
  fi
  dpi=$((0x${dpi:-0}))
  [ "$dpi" -gt 0 ] || dpi=96
  if [ "$NOTPROTON_RETINA" = "1" ] && [ "${NOTPROTON_RETINA_DPI-}" != 0 ]; then
    [ "$retina_was" = 1 ] && [ "$dpi" -ge 110 ] || [ "$dpi" -gt 2147483647 ] || new_dpi=$((dpi * 2))
  elif [ "$retina_was" = 1 ] && { [ "${NOTPROTON_RETINA_DPI-}" != 0 ] || [ "$dpi" -ge 192 ]; }; then
    new_dpi=$((dpi / 2))
    [ "$new_dpi" -ge 96 ] || new_dpi=96
  fi
  [ -z "$new_dpi" ] || [ "$new_dpi" -eq "$dpi" ] || dpi_value=$(printf '"LogPixels"=dword:%08x' "$new_dpi")
}

video_lines() {
  [ "$verb" = waitforexitandrun ] || return 0
  printf '%s\r\n' '[HKEY_CURRENT_USER\Software\Wine\Mac Driver]' "$retina_line" ''
  [ -z "$highdpi_value" ] \
    || printf '%s\r\n' '[HKEY_CURRENT_USER\Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers]' "$highdpi_value" ''
  [ -n "$dpi_value" ] || return 0
  printf '%s\r\n' '[HKEY_CURRENT_USER\Control Panel\Desktop]' "$dpi_value" ''
}

# From CrossOver 27 build 41428, Wine shrinks games that aren't DPI aware once LogPixels is doubled.
highdpi_wanted() {
  [ "$NOTPROTON_RETINA" = "1" ] && [ "${NOTPROTON_RETINA_DPI-}" != 0 ] || return 1
  highdpi_build=${np_build%%-*}
  case "$highdpi_build" in ''|*[!0-9.]*|*.*.*.*.*) return 1 ;; *.*.*.*) ;; *) return 1 ;; esac
  [ "${highdpi_build%%.*}" -ge 27 ] && [ "${highdpi_build##*.}" -ge 41428 ]
}

plan_highdpi() {
  highdpi_file="$STEAM_COMPAT_DATA_PATH/notproton-highdpi-aware"
  highdpi_value=""
  highdpi_want=0
  [ -n "$STEAM_COMPAT_DATA_PATH" ] && [ ! -L "$highdpi_file" ] || return 1
  if [ "${reg_scanned-}" = 1 ]; then
    highdpi_now="$reg_highdpi_now"
  else
    highdpi_now=""
    [ ! -f "$WINEPREFIX/user.reg" ] || highdpi_now=$(LC_ALL=C awk '
        /^\[/ { s = index(tolower($0), "[software\\\\microsoft\\\\windows nt\\\\currentversion\\\\appcompatflags\\\\layers]") == 1; next }
        s { sub(/\r$/, "") }
        s && /^@=/ { print ($0 == "@=\"~ HIGHDPIAWARE\"") ? "set" : "other"; exit }' "$WINEPREFIX/user.reg")
  fi
  if highdpi_wanted; then
    highdpi_want=1
    [ -n "$highdpi_now" ] || highdpi_value='@="~ HIGHDPIAWARE"'
  elif [ -f "$highdpi_file" ] && [ "$highdpi_now" = set ]; then
    highdpi_value='@=-'
  fi
}

prefix_up_to_date() {
  [ -r "$WINEPREFIX/.update-timestamp" ] || return 1
  read -r stamp _ < "$WINEPREFIX/.update-timestamp" || return 1
  stamp=${stamp%"$(printf '\r')"}
  case "$stamp" in '' | *[!0-9]*) return 1 ;; esac
  [ "$stamp" = "$(stat -f %m "$CX_ROOT/share/wine/wine.inf" 2>/dev/null)" ]
}

# Proton only writes the registry when its prefix version changes.
settings_already_applied() {
  prefix_up_to_date || return 1
  [ -f "$WINEPREFIX/system.reg" ] && [ -f "$WINEPREFIX/user.reg" ] || return 1
  LC_ALL=C awk '
    function double(s,   out, i) {
      out = ""
      while ((i = index(s, "\\")) > 0) { out = out substr(s, 1, i) "\\"; s = substr(s, i + 1) }
      return out s
    }
    FNR == 1 {
      file++
      root = file == 2 ? "hkey_local_machine\\" : "hkey_current_user\\"
      key = ""
    }
    { sub(/\r$/, "") }
    /^\[/ {
      key = ""
      end = index($0, "]")
      if (!end) { if (file == 1) bad = 1; next }
      name = tolower(substr($0, 2, end - 2))
      if (file == 1) {
        deleted = sub(/^-/, "", name)
        ccs = "hkey_local_machine\\system\\currentcontrolset\\"
        if (index(name, ccs) == 1)
          name = "hkey_local_machine\\system\\controlset001\\" substr(name, length(ccs) + 1)
        split(name, part, "\\")
        name = substr(name, 1, length(part[1]) + 1) double(substr(name, length(part[1]) + 2))
        if (deleted) gone[name] = 1
        else { key = name; wanted[name] = 1 }
        next
      }
      name = root name
      for (g in gone) if (name == g || index(name, g "\\\\") == 1) bad = 1
      if (name in wanted) key = name
      next
    }
    key == "" || !match($0, /^("([^"\\]|\\.)*"|@)=/) { next }
    {
      name = tolower(substr($0, 1, RLENGTH - 1))
      value = substr($0, RLENGTH + 1)
      if (file == 1) want[key, name] = value
      else have[key, name] = value
    }
    END {
      if (file != 3) exit 1
      for (kv in want) {
        if (want[kv] == "-") { if (kv in have) bad = 1 }
        else if (!(kv in have) || have[kv] != want[kv]) bad = 1
      }
      exit bad
    }
  ' "$settings_file" "$WINEPREFIX/system.reg" "$WINEPREFIX/user.reg"
}

import_prefix_settings() {
  reg_scanned=0
  reg_in_registry=""
  reg_hidraw_set=""
  reg_sys_dpi=""
  reg_retina_was=0
  reg_retina_present=0
  reg_retina_is_y=0
  reg_user_dpi=""
  reg_highdpi_now=""
  reg_base_ok=0
  if [ -f "$WINEPREFIX/system.reg" ]; then
    reg_user_file=/dev/null
    reg_has_user=0
    if [ -f "$WINEPREFIX/user.reg" ]; then
      reg_user_file="$WINEPREFIX/user.reg"
      reg_has_user=1
    fi
    reg_scan=$(LC_ALL=C awk -v has_user="$reg_has_user" '
      FNR == 1 { file++; s = 0 }
      /^\[/ {
        s = 0
        line = tolower($0)
        if (file == 1) {
          pfx = "[system\\\\controlset001\\\\services\\\\winebus\\\\devices\\\\"
          if (index(line, pfx) == 1) {
            id = substr(line, length(pfx) + 1, 9)
            if (id ~ /^[0-9a-f]{4}\/[0-9a-f]{4}$/ && substr(line, length(pfx) + 10, 1) == "]") dev[id] = 1
          } else if (index(line, "[system\\\\controlset001\\\\services\\\\winebus]") == 1) s = 1
          else if (index(line, "[system\\\\controlset001\\\\hardware profiles\\\\current\\\\software\\\\fonts]") == 1) s = 2
          else if (index(line, "[software\\\\microsoft\\\\windows nt\\\\currentversion\\\\aedebug]") == 1) s = 3
          else if (index(line, "[software\\\\wow6432node\\\\microsoft\\\\windows nt\\\\currentversion\\\\aedebug]") == 1) s = 4
          else if (index(line, "[software\\\\classes\\\\steam]") == 1) s = 5
          else if (index(line, "[software\\\\classes\\\\steam\\\\shell\\\\open\\\\command]") == 1) s = 6
        } else {
          if (index(line, "[software\\\\wine\\\\winedbg]") == 1) s = 11
          else if (index(line, "[software\\\\wine\\\\mac driver]") == 1) s = 12
          else if (index(line, "[control panel\\\\desktop]") == 1) s = 13
          else if (index(line, "[software\\\\microsoft\\\\windows nt\\\\currentversion\\\\appcompatflags\\\\layers]") == 1) s = 14
        }
        next
      }
      !s { next }
      {
        sub(/\r$/, "")
        eq = index($0, "=")
        if (!eq) next
        lhs = tolower(substr($0, 1, eq - 1))
        val = substr($0, eq + 1)
      }
      s == 1 && lhs == "\"disablehidraw\"" && tolower(val) == "dword:00000001" { hidraw = 1 }
      s == 2 && lhs == "\"logpixels\"" && tolower(val) ~ /^dword:[0-9a-f]+$/ && length($0) <= 26 { sys_dpi = tolower(substr(val, 7)) }
      s == 3 && lhs == "\"auto\"" { auto64 = val }
      s == 4 && lhs == "\"auto\"" { auto32 = val }
      s == 5 && lhs == "\"url protocol\"" { urlp = val }
      s == 6 && lhs == "@" { cmd = val }
      s == 11 && lhs == "\"showcrashdialog\"" { wdbg = val }
      s == 12 && lhs == "\"retinamode\"" {
        ret_pres = 1
        ret_is_y = (val == "\"y\"")
        if (tolower(val) ~ /^"[yt1]/) ret_was = 1
      }
      s == 13 && lhs == "\"logpixels\"" && tolower(val) ~ /^dword:[0-9a-f]+$/ && length($0) <= 26 { user_dpi = tolower(substr(val, 7)) }
      s == 14 && lhs == "@" && highdpi == "" { highdpi = (val == "\"~ HIGHDPIAWARE\"") ? "set" : "other" }
      END {
        want_cmd = "\"\\\"C:\\\\Program Files (x86)\\\\Steam\\\\steam.exe\\\" \\\"%1\\\"\""
        base_ok = (has_user && auto64 == "\"0\"" && auto32 == "\"0\"" && urlp == "\"\"" && cmd == want_cmd && wdbg == "dword:00000000") ? 1 : 0
        printf "S\t%s\t%d\t%d\t%d\t%s\t%s\t%s\t%d\n",
          (hidraw ? "1" : "-"), ret_was + 0, ret_pres + 0, ret_is_y + 0,
          (user_dpi != "" ? user_dpi : "-"), (sys_dpi != "" ? sys_dpi : "-"),
          (highdpi != "" ? highdpi : "-"), base_ok
        for (id in dev) printf "D\t%s\n", id
      }
    ' "$WINEPREFIX/system.reg" "$reg_user_file") || reg_scan=""
    if [ -n "$reg_scan" ]; then
      reg_scanned=1
      nl='
'
      while IFS='	' read -r rk ra rb rc rd re rf rg rh; do
        case "$rk" in
          S)
            [ "$ra" = - ] || reg_hidraw_set="$ra"
            reg_retina_was="$rb"
            reg_retina_present="$rc"
            reg_retina_is_y="$rd"
            [ "$re" = - ] || reg_user_dpi="$re"
            [ "$rf" = - ] || reg_sys_dpi="$rf"
            [ "$rg" = - ] || reg_highdpi_now="$rg"
            reg_base_ok="$rh"
            ;;
          D)
            reg_in_registry="${reg_in_registry:+$reg_in_registry$nl}$ra"
            ;;
        esac
      done <<NP_REG_SCAN
$reg_scan
NP_REG_SCAN
    fi
  fi
  if [ "$NOTPROTON_RETINA" = "1" ]; then
    retina_line='"RetinaMode"="y"'
  else
    retina_line='"RetinaMode"=-'
  fi
  dpi_value=""
  controllers_planned=0
  if plan_hidden_controllers 2>/dev/null; then
    controllers_planned=1
  else
    controllers_add=""
    controllers_remove=""
    echo "=== could not track the hidden controllers, leaving them as they are ===" >> "$log" 2>&1 || true
  fi
  hidraw_planned=0
  if [ "$verb" = run ]; then
    hidraw_value=""
  elif plan_disable_hidraw 2>/dev/null; then
    hidraw_planned=1
    if [ "$NOTPROTON_DISABLE_HIDRAW" = "1" ] && [ -n "$hidraw_value" ]; then
      true > "$hidraw_file" 2>/dev/null || hidraw_value=""
    fi
  else
    hidraw_value=""
    echo "=== could not track DisableHidraw, leaving it as it is ===" >> "$log" 2>&1 || true
  fi
  # Steam sends install scripts no launch options, so they keep the game's video settings.
  highdpi_value=""
  highdpi_planned=0
  if [ "$verb" = waitforexitandrun ]; then
    plan_logpixels 2>/dev/null || dpi_value=""
    if plan_highdpi 2>/dev/null; then
      highdpi_planned=1
      if [ "$highdpi_want" = 1 ] && [ -n "$highdpi_value" ]; then
        : > "$highdpi_file" 2>/dev/null || highdpi_value=""
      fi
    else
      highdpi_value=""
      echo "=== could not track the HIGHDPIAWARE layer, leaving it as it is ===" >> "$log" 2>&1 || true
    fi
  fi
  fast_ok=0
  if [ "$reg_scanned" = 1 ] && [ "$reg_base_ok" = 1 ] \
    && [ -z "$controllers_add$controllers_remove$hidraw_value$dpi_value$highdpi_value" ] \
    && prefix_up_to_date; then
    if [ "$verb" != waitforexitandrun ]; then
      fast_ok=1
    elif [ "$NOTPROTON_RETINA" = "1" ] && [ "$reg_retina_is_y" = 1 ]; then
      fast_ok=1
    elif [ "$NOTPROTON_RETINA" != "1" ] && [ "$reg_retina_present" = 0 ]; then
      fast_ok=1
    fi
  fi
  if [ "$fast_ok" = 1 ]; then
    import_status=0
    echo "=== prefix settings already applied, skipped the import ===" >> "$log" 2>&1 || true
  else
    settings_file=$(mktemp "$WINEPREFIX/drive_c/notproton-settings.XXXXXX" 2>/dev/null) \
      || settings_file=""
    if [ -z "$settings_file" ] || ! { printf '%s\r\n' \
        'Windows Registry Editor Version 5.00' '' \
        '[HKEY_LOCAL_MACHINE\Software\Microsoft\Windows NT\CurrentVersion\AeDebug]' '"Auto"="0"' '' \
        '[HKEY_LOCAL_MACHINE\Software\Wow6432Node\Microsoft\Windows NT\CurrentVersion\AeDebug]' '"Auto"="0"' '' \
        '[HKEY_CURRENT_USER\Software\Wine\WineDbg]' '"ShowCrashDialog"=dword:00000000' '' \
        && video_lines && printf '%s\r\n' \
        '[HKEY_LOCAL_MACHINE\Software\Classes\steam]' '"URL Protocol"=""' '' \
        '[HKEY_LOCAL_MACHINE\Software\Classes\steam\shell\open\command]' \
        '@="\"C:\\Program Files (x86)\\Steam\\steam.exe\" \"%1\""' '' \
        && hidraw_lines add "$controllers_add" && hidraw_lines remove "$controllers_remove" \
        && winebus_lines; } \
        > "$settings_file" 2>/dev/null; then
      [ -z "$settings_file" ] || rm -f "$settings_file"
      echo "=== could not write the prefix settings, launching without them ===" >> "$log" 2>&1 || true
      # the bridge staging still needs a built prefix
      without_lock_fds "$WINELOADER" wineboot --init >> "$log" 2>&1 || true
      return 0
    fi
    if settings_already_applied; then
      import_status=0
      echo "=== prefix settings already applied, skipped the import ===" >> "$log" 2>&1 || true
    else
      without_lock_fds "$WINELOADER" reg import "C:\\${settings_file##*/}" >> "$log" 2>&1 \
        && import_status=0 || import_status=$?
    fi
    rm -f "$settings_file"
  fi
  if [ "$import_status" -eq 0 ] && [ "$hidraw_planned" -eq 1 ] && [ "$NOTPROTON_DISABLE_HIDRAW" != "1" ]; then
    rm -f "$hidraw_file"
  fi
  if [ "$import_status" -eq 0 ] && [ -n "$controllers_add$controllers_remove$hidraw_value$dpi_value" ]; then
    # Wine only reads these keys when it starts, so restart Wine to apply them.
    without_lock_fds "$WINESERVER" -k >> "$log" 2>&1 || true
    without_lock_fds "$WINESERVER" -w >> "$log" 2>&1 || true
  fi
  if [ "$import_status" -eq 0 ] && [ "$hidraw_planned" -eq 1 ] && [ "$NOTPROTON_DISABLE_HIDRAW" = "1" ]; then
    echo "controllers: hidraw disabled (NOTPROTON_DISABLE_HIDRAW=1)" >> "$log" 2>&1 || true
  fi
  if [ "$import_status" -eq 0 ] && [ -n "$dpi_value" ]; then
    echo "video: LogPixels=$new_dpi" >> "$log" 2>&1 || true
  fi
  if [ "$import_status" -eq 0 ] && [ "$highdpi_planned" -eq 1 ] \
    && { [ "$highdpi_want" = 0 ] || [ "$highdpi_now" = other ]; }; then
    rm -f "$highdpi_file"
  fi
  if [ "$import_status" -eq 0 ] && [ -n "$highdpi_value" ]; then
    echo "video: HIGHDPIAWARE layer $([ "$highdpi_want" = 1 ] && echo set || echo removed)" >> "$log" 2>&1 || true
  elif [ "$highdpi_planned" -eq 1 ] && [ "$highdpi_want" = 1 ] && [ "$highdpi_now" = other ]; then
    echo "=== AppCompatFlags\\Layers already has a default, leaving it as it is ===" >> "$log" 2>&1 || true
  fi
  if [ "$import_status" -eq 0 ] && [ "$controllers_planned" -eq 1 ]; then
    if [ ! -f "$controllers_file" ] || [ -n "$controllers_add$controllers_remove" ]; then
      write_owned_controllers "$controllers_wanted" 2>/dev/null || true
    fi
    if [ "$NOTPROTON_RAW_CONTROLLERS" = "1" ]; then
      echo "controllers: games read them directly (NOTPROTON_RAW_CONTROLLERS=1)" >> "$log" 2>&1 || true
    elif [ -n "$controllers_wanted" ]; then
      echo "controllers: $(printf '%s\n' "$controllers_wanted" | grep -c .) kept off hidraw" \
        >> "$log" 2>&1 || true
    fi
  fi
  [ "$import_status" -eq 0 ] \
    || echo "=== prefix settings import exited status=$import_status ===" >> "$log" 2>&1 || true
}

stage_step="runner check"
if [ -z "$np_build" ] || [ ! -d "$CX_ROOT/lib/wine" ]; then
  echo "=== build ${np_build:-(none recorded)} behind this compatibility tool is not set up, set it up in NotProton ===" >> "$log" 2>&1 || true
  show_alert "CrossOver is not set up" "The CrossOver build behind $(alert_safe "$np_display") is not set up. Set it up in NotProton, or pick another compatibility tool for this game."
  exit 1
fi
echo "runner: build $np_build ($np_display) at $CX_ROOT" >> "$log" 2>&1 || true
if [ -n "$np_variant_asked" ]; then
  if [ -n "$np_variant_used" ]; then
    echo "runner: variant asked for $np_variant_asked, using $np_variant_used" \
      >> "$log" 2>&1 || true
  else
    echo "=== runner variant $np_variant_asked not installed, using the base runner ===" \
      >> "$log" 2>&1 || true
  fi
fi

# Each CrossOver build needs its own template.
# FEX builds need two, one for FEX/arm64 Wine and one for Rosetta/AMD64 Wine
runner_id=""
[ -z "$np_build" ] || runner_id="crossover-$np_build-${wine_unix##*/}"

in_template_env() {
  prefix="$1"
  shift
  without_lock_fds \
    env -i HOME="$HOME" USER="${USER:-}" LOGNAME="${LOGNAME:-}" TMPDIR="${TMPDIR:-/tmp}" \
    LANG="${LANG:-}" LC_ALL="${LC_ALL:-}" \
    PATH="$CX_ROOT/bin:/usr/bin:/bin:/usr/sbin:/sbin" CX_ROOT="$CX_ROOT" CX_HOME="$CX_HOME" \
    WINEDLLPATH="$CX_ROOT/lib/wine/x86_64-windows:$wine_unix" \
    WINELOADER="$WINELOADER" WINESERVER="$WINESERVER" WINEPREFIX="$prefix" "$@"
}

seed_scratch=""
seed_building=0
# shellcheck disable=SC2329 # the traps in seed_prefix_from_template invoke this
abandon_seed() {
  if [ -n "$seed_scratch" ]; then
    if [ "$seed_building" -eq 1 ]; then
      in_template_env "$seed_scratch" "$WINESERVER" -k >/dev/null 2>&1 || true
      in_template_env "$seed_scratch" "$WINESERVER" -w >/dev/null 2>&1 || exit "$1"
    else
      unseed_prefix "$seed_scratch"
    fi
    rm -rf "$seed_scratch" 2>/dev/null || true
  fi
  exit "$1"
}

prefix_server_dir() {
  [ -n "${1:-$WINEPREFIX}" ] || return 1
  ids=$(stat -f '%d-%i' "${1:-$WINEPREFIX}" 2>/dev/null) || return 1
  [ -n "$ids" ] || return 1
  printf '/tmp/.wine-%s/server-%s' "$(id -u)" \
    "$(printf '%s' "$ids" | awk -F- '{printf "%x-%x", $1, $2}')"
}

sweep_dead_seeds() {
  for leftover in "$@"; do
    [ -d "$leftover" ] && [ ! -L "$leftover" ] || continue
    case "${leftover##*.}" in ''|0|*[!0-9]*) continue ;; esac
    [ "$(stat -f %u "$leftover" 2>/dev/null)" = "$(id -u)" ] || continue
    kill -0 "${leftover##*.}" 2>/dev/null && continue
    stale_server=$(prefix_server_dir "$leftover") || continue
    if [ -d "$stale_server" ]; then
      stale_users=$(lsof -t +D "$stale_server" 2>&1 || true)
      [ -z "$stale_users" ] || continue
    fi
    case "$leftover" in */pfx.seeding.*) unseed_prefix "$leftover" ;; esac
    rm -rf "$leftover" 2>/dev/null || true
  done
}

same_volume() {
  one=$(stat -f %d "$1" 2>/dev/null) || return 1
  two=$(stat -f %d "$2" 2>/dev/null) || return 1
  [ "$one" = "$two" ]
}

# On non-APFS file systems, a full copy is made rather than a clone.
volume_clones() {
  device=$(stat -f %Sd "$1" 2>/dev/null) || return 1
  mount | grep -q "^/dev/$device on .* (apfs[,)]"
}

# Built in a temporary folder and renamed when the build finishes, so a broken template is never used
build_prefix_template() {
  sweep_dead_seeds "$template_dir"/pfx.building.*
  seed_scratch="$template_dir/pfx.building.$$"
  mkdir "$seed_scratch" || return 1
  echo "=== building the prefix template for $runner_id ===" >> "$log" 2>&1 || true
  # The Steam user folders have to exist before wineboot runs, or wineboot will make its own
  # and cloud saves end up in the wrong place.
  lay_out_proton_profile "$seed_scratch" || return 1
  seed_building=1
  in_template_env "$seed_scratch" "$WINELOADER" wineboot --init >> "$log" 2>&1 &
  initialized=0
  wait $! || initialized=$?
  in_template_env "$seed_scratch" "$WINESERVER" -w >> "$log" 2>&1 &
  if ! wait $!; then
    echo "=== template server did not finish, leaving its staging folder intact ===" >> "$log" 2>&1 || true
    seed_scratch=""
    seed_building=0
    return 1
  fi
  seed_building=0
  if [ "$initialized" -ne 0 ] || [ ! -s "$seed_scratch/system.reg" ] \
    || [ ! -s "$seed_scratch/user.reg" ] || [ ! -s "$seed_scratch/userdef.reg" ]; then
    echo "=== wineboot produced no template, this game gets its own prefix ===" \
      >> "$log" 2>&1 || true
    rm -rf "$seed_scratch" 2>/dev/null || true
    seed_scratch=""
    return 1
  fi
  if [ ! -e "$template_dir/pfx" ] && [ ! -L "$template_dir/pfx" ]; then
    mv "$seed_scratch" "$template_dir/pfx" 2>/dev/null || true
  fi
  rm -rf "$seed_scratch" 2>/dev/null || true
  seed_scratch=""
  [ -f "$template_dir/pfx/system.reg" ]
}

# macOS keeps xattrs in a ._name file beside each item on exFAT.
is_sidecar() {
  case "${1##*/}" in ._*) [ -f "$1" ] && [ ! -L "$1" ] ;; *) return 1 ;; esac
}

# exFAT has no hard links.
place_seed_file() {
  if ln -h "$1" "$2" 2>/dev/null; then
    [ ! -L "$2" ] && [ "$1" -ef "$2" ]
  else
    mv -n "$1" "$2" && [ ! -e "$1" ] && [ -f "$2" ] && [ ! -L "$2" ]
  fi
}

# Undo list for unseed_prefix.
seed_made_list=.notproton-seeded

install_seed_tree() (
  made="$seed_scratch/$seed_made_list"
  : > "$made" || return 1
  set -- ""
  while [ "$#" -gt 0 ]; do
    relative=$1
    shift
    source_dir="$seed_scratch$relative"
    target_dir="$WINEPREFIX$relative"
    [ -d "$target_dir" ] && [ ! -L "$target_dir" ] || return 1
    [ -r "$source_dir" ] && [ -x "$source_dir" ] || return 1
    for source in "$source_dir"/* "$source_dir"/.[!.]* "$source_dir"/..?*; do
      [ -e "$source" ] || [ -L "$source" ] || continue
      ! is_sidecar "$source" || continue
      name=${source##*/}
      if [ -z "$relative" ]; then
        case "$name" in system.reg|.update-timestamp|"$seed_made_list") continue ;; esac
      fi
      target="$target_dir/$name"
      if [ -d "$source" ] && [ ! -L "$source" ]; then
        if [ ! -e "$target" ] && [ ! -L "$target" ]; then
          printf '%s\n' "$relative/$name" >> "$made" || return 1
          mkdir "$target" || return 1
        fi
        [ -d "$target" ] && [ ! -L "$target" ] || return 1
        set -- "$@" "$relative/$name"
      elif [ -e "$target" ] || [ -L "$target" ]; then
        case "$relative/$name" in
          /drive_c/users/steamuser/*) continue ;;
        esac
        [ -L "$source" ] && [ -L "$target" ] \
          && [ "$(readlink "$source")" = "$(readlink "$target")" ] || return 1
      elif [ -L "$source" ]; then
        printf '%s\n' "$relative/$name" >> "$made" || return 1
        ln -sh "$(readlink "$source")" "$target" || return 1
        [ -L "$target" ] && [ "$(readlink "$source")" = "$(readlink "$target")" ] || return 1
      elif [ -f "$source" ]; then
        printf '%s\n' "$relative/$name" >> "$made" || return 1
        place_seed_file "$source" "$target" || return 1
      else
        return 1
      fi
    done
  done
  printf '%s\n' /system.reg /.update-timestamp >> "$made" || return 1
  place_seed_file "$seed_scratch/system.reg" "$WINEPREFIX/system.reg" || return 1
  rm -f "$made"
  if [ -f "$seed_scratch/.update-timestamp" ]; then
    place_seed_file "$seed_scratch/.update-timestamp" "$WINEPREFIX/.update-timestamp" || return 1
  fi
)

unseed_prefix() {
  made="$1/$seed_made_list"
  [ -f "$made" ] && [ ! -L "$made" ] || return 0
  if [ -f "$WINEPREFIX/system.reg" ]; then
    rm -f "$made"
    return 0
  fi
  tail -r "$made" | while IFS= read -r path; do
    case "$path" in /*) ;; *) continue ;; esac
    target="$WINEPREFIX$path"
    if [ -d "$target" ] && [ ! -L "$target" ]; then
      for sidecar in "$target"/._*; do ! is_sidecar "$sidecar" || rm -f "$sidecar"; done
      rmdir "$target" 2>/dev/null || true
    else
      rm -f "$target" 2>/dev/null || true
    fi
  done
  rm -f "$made"
  echo "=== took the unfinished template seed back out of the prefix ===" >> "$log" 2>&1 || true
}

copy_template_into_prefix() {
  seed_scratch="$STEAM_COMPAT_DATA_PATH/pfx.seeding.$$"
  if ! mkdir "$seed_scratch" 2>/dev/null; then
    echo "=== prefix staging folder is occupied, skipping the template ===" >> "$log" 2>&1 || true
    seed_scratch=""
    return 0
  fi
  if same_volume "$template_dir" "$STEAM_COMPAT_DATA_PATH" && volume_clones "$template_dir"; then
    how="cloned this prefix from the $runner_id template"
    cp -c -R "$template_dir/pfx/." "$seed_scratch" 2>/dev/null && copied=0 || copied=$?
  else
    how="copied this prefix from the $runner_id template, not a clone"
    cp -R "$template_dir/pfx/." "$seed_scratch" 2>/dev/null && copied=0 || copied=$?
  fi
  if [ "$copied" -eq 0 ] && prefix_is_bare && install_seed_tree; then
    echo "=== $how ===" >> "$log" 2>&1 || true
  else
    unseed_prefix "$seed_scratch"
    echo "=== could not seed from the template, wine builds this prefix itself ===" \
      >> "$log" 2>&1 || true
  fi
  rm -rf "$seed_scratch" 2>/dev/null || true
  seed_scratch=""
}

prefix_is_bare() (
  set -- ""
  while [ "$#" -gt 0 ]; do
    relative=$1
    shift
    directory="$WINEPREFIX$relative"
    [ -d "$directory" ] && [ ! -L "$directory" ] \
      && [ -r "$directory" ] && [ -x "$directory" ] || return 1
    for node in "$directory"/* "$directory"/.[!.]* "$directory"/..?*; do
      [ -e "$node" ] || [ -L "$node" ] || continue
      ! is_sidecar "$node" || continue
      part="$relative/${node##*/}"
      if [ -L "$node" ]; then
        if [ "$part" = /dosdevices/s: ] && [ "$(readlink "$node")" = "$(game_drive_record)" ]; then
          continue
        fi
        case "$part:$(readlink "$node")" in
          /dosdevices/c::../drive_c|/dosdevices/z::/|/drive_c/users/crossover:steamuser|\
          '/drive_c/users/steamuser/My Documents:./Documents'|\
          '/drive_c/users/steamuser/Application Data:./AppData/Roaming'|\
          '/drive_c/users/steamuser/Local Settings/Application Data:../AppData/Local') continue ;;
          *) return 1 ;;
        esac
      fi
      case "$part" in
        /drive_c|/drive_c/users|/drive_c/users/steamuser|/dosdevices)
          [ -d "$node" ] || return 1 ;;
        /drive_c/users/steamuser/*)
          [ -d "$node" ] || [ -f "$node" ] || return 1 ;;
        *) return 1 ;;
      esac
      if [ -d "$node" ]; then set -- "$@" "$part"; fi
    done
  done
)

template_identity() (
  stat -f '%d:%i:%c' "$CX_ROOT" || return 1
  /usr/bin/shasum -a 256 < "$np_tool_dir/run" || return 1
  cd "$CX_ROOT" || return 1
  set -- "$WINELOADER" "$WINESERVER" share/wine/wine.inf
  for file in lib/wine/*-windows/ntdll.dll lib/wine/*-windows/lsteamclient.dll \
    lib/wine/*-unix/lsteamclient.so; do
    [ ! -f "$file" ] || set -- "$@" "$file"
  done
  /usr/bin/shasum -a 256 "$@"
)

# Each game's prefix is copied from one template (per runner) instead of running wineboot.
# On APFS the copy is a clone, so it takes almost no space.
seed_prefix_from_template() {
  sweep_dead_seeds "$STEAM_COMPAT_DATA_PATH"/pfx.seeding.*
  [ -n "$runner_id" ] || return 0
  if ! prefix_is_bare; then
    [ -f "$WINEPREFIX/system.reg" ] \
      || echo "=== prefix is not empty or a standalone Steam profile, skipping the template ===" \
        >> "$log" 2>&1 || true
    return 0
  fi
  if ready_prefix_template; then
    copy_template_into_prefix
  fi
  release_prefix_template
}

# Callers must call release_prefix_template.
ready_prefix_template() {
  [ -n "$runner_id" ] || return 1
  # Since a user can have more than one Steam library and libraries can be on different drives,
  # the template is stored alongside the Steam library to support APFS cloning.
  template_cache="$(dirname "$STEAM_COMPAT_DATA_PATH")/notproton-template"
  template_lock="$(dirname "$STEAM_COMPAT_DATA_PATH")/.notproton-template.lock"
  [ ! -L "$template_cache" ] && [ ! -L "$template_lock" ] || return 1
  [ ! -e "$template_lock" ] || [ -f "$template_lock" ] || return 1
  if ! { : >> "$template_lock"; } 2>/dev/null; then
    echo "=== prefix template cache is not writable, skipping the template ===" >> "$log" 2>&1 || true
    return 1
  fi
  exec 9>> "$template_lock"
  if ! /usr/bin/lockf -s -t 0 9; then
    exec 9>&-
    echo "=== prefix templates are busy, wine builds this prefix itself ===" >> "$log" 2>&1 || true
    return 1
  fi
  # Variants get their own template slot or they'd keep evicting the stock runner's.
  template_dir="$template_cache/$runner_id$np_variant_key"
  if [ -L "$template_cache" ] || [ -L "$template_dir" ] \
    || ! mkdir -p "$template_dir"; then return 1; fi
  identity=$(template_identity) || return 1
  trap 'abandon_seed 143' TERM
  trap 'abandon_seed 130' INT
  trap 'abandon_seed 129' HUP
  if [ -L "$template_dir/pfx" ] || [ -L "$template_dir/ready" ] \
    || { [ -e "$template_dir/pfx" ] && [ ! -d "$template_dir/pfx" ]; } \
    || { [ -e "$template_dir/ready" ] && [ ! -f "$template_dir/ready" ]; }; then
    return 1
  fi
  if [ ! -s "$template_dir/pfx/system.reg" ] \
    || [ "$(cat "$template_dir/ready" 2>/dev/null)" != "$identity" ]; then
    if ! rm -f "$template_dir/ready" || ! rm -rf "$template_dir/pfx"; then
      echo "=== could not invalidate the old prefix template, skipping it ===" >> "$log" 2>&1 || true
      return 1
    fi
    if build_prefix_template; then
      if ! printf '%s\n' "$identity" > "$template_dir/ready"; then
        rm -f "$template_dir/ready" 2>/dev/null || true
      fi
    fi
  fi
  [ "$(cat "$template_dir/ready" 2>/dev/null)" = "$identity" ] \
    && [ -s "$template_dir/pfx/system.reg" ]
}

release_prefix_template() {
  exec 9>&-
  trap - TERM INT HUP
}

prepare_prefix_directory() {
  mkdir -p "$STEAM_COMPAT_DATA_PATH" || return 1
  prefix_lock="$STEAM_COMPAT_DATA_PATH/.notproton-prefix.lock"
  [ ! -L "$prefix_lock" ] && { [ ! -e "$prefix_lock" ] || [ -f "$prefix_lock" ]; } || return 1
  exec 8>> "$prefix_lock"
  if ! /usr/bin/lockf -s -t 0 8; then
    echo "=== another launch is preparing this prefix ===" >> "$log" 2>&1 || true
    /usr/sbin/lsof -- "$prefix_lock" >> "$log" 2>&1 || true
    return 1
  fi
  for interrupted in "$STEAM_COMPAT_DATA_PATH"/pfx.replaced.*; do
    [ -e "$interrupted" ] || [ -L "$interrupted" ] || continue
    if [ -d "$interrupted" ] && [ ! -L "$interrupted" ] && [ ! -L "$WINEPREFIX" ]; then
      rmdir "$WINEPREFIX" 2>/dev/null || true
      if [ ! -e "$WINEPREFIX" ] && mv "$interrupted" "$WINEPREFIX"; then
        echo "=== restored the prefix an interrupted rebuild left at $interrupted ===" >> "$log" 2>&1 || true
        continue
      fi
      if [ -f "$WINEPREFIX/user.reg" ]; then
        kept_base="$STEAM_COMPAT_DATA_PATH/pfx.previous-$(date +%Y%m%d-%H%M%S)"
        kept=$kept_base
        n=2
        while [ -e "$kept" ] || [ -L "$kept" ]; do kept="$kept_base-$n"; n=$((n + 1)); done
        if mv "$interrupted" "$kept"; then
          echo "=== kept the prefix an interrupted rebuild left at $interrupted as $kept ===" >> "$log" 2>&1 || true
          continue
        fi
      fi
    fi
    echo "=== interrupted prefix replacement needs recovery: $interrupted ===" >> "$log" 2>&1 || true
    show_alert "Prefix recovery required" "An interrupted prefix replacement may hold saved games. Do not delete this prefix. Check its notproton-run.log for the recovery folder."
    exit 1
  done
  mkdir -p "$WINEPREFIX"
}

game_drive_record() {
  record="$STEAM_COMPAT_DATA_PATH/notproton-game-drive"
  [ -f "$record" ] && [ ! -L "$record" ] && cat "$record" 2>/dev/null
}

record_game_drive() {
  record="$STEAM_COMPAT_DATA_PATH/notproton-game-drive"
  [ "$(game_drive_record)" != "$1" ] && [ ! -L "$record" ] || return 0
  { printf '%s\n' "$1" > "$record.new" && mv -f "$record.new" "$record"; } 2>/dev/null \
    || rm -f "$record.new" 2>/dev/null || true
}

restart_for_drive() {
  # Wine only picks up a new drive when it starts.
  without_lock_fds "$WINESERVER" -k >> "$log" 2>&1 || true
  without_lock_fds "$WINESERVER" -w >> "$log" 2>&1 || true
}

unmap_game_drive() {
  [ -L "$drive" ] && [ "$(readlink "$drive")" = "$(game_drive_record)" ] || return 0
  rm -f "$drive" || return 0
  rm -f "$STEAM_COMPAT_DATA_PATH/notproton-game-drive" 2>/dev/null || true
  echo "=== removed drive S:, the game is not in a Steam library ===" >> "$log" 2>&1 || true
  restart_for_drive
}

np_disk_info() {
  /usr/sbin/diskutil info -plist "$1" 2>/dev/null
}

np_disk_value() {
  printf '%s' "$1" | /usr/bin/plutil -extract "$2" raw -o - - 2>/dev/null
}

np_disks() {
  if np_disk_lines=$("$np_support/appinfo" --disks "$@" 2>/dev/null); then
    [ -z "$np_disk_lines" ] || printf '%s\n' "$np_disk_lines"
    return 0
  fi
  for np_dev; do
    np_disk=$(np_disk_info "$np_dev") || continue
    np_image=false
    [ "$(np_disk_value "$np_disk" BusProtocol)" != "Disk Image" ] || np_image=true
    np_uuid=$(np_disk_value "$np_disk" VolumeUUID)
    np_internal=$(np_disk_value "$np_disk" Internal)
    np_removable=$(np_disk_value "$np_disk" RemovableMedia)
    np_vol=$(np_disk_value "$np_disk" MountPoint)
    printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$np_dev" "${np_uuid:--}" "${np_internal:--}" \
      "${np_removable:--}" "$np_image" "${np_vol:--}"
  done
}

np_mounts() {
  /sbin/mount 2>/dev/null
}

np_volumes() {
  np_table=$(np_mounts) || return 1
  printf '%s\n' "$np_table" | awk -v vols=/Volumes '
    $1 !~ /^\/dev\/disk[0-9]+(s[0-9]+)*$/ || $2 != "on" { next }
    {
      rest = substr($0, length($1) + 5); cut = 0
      for (i = length(rest); i > 1; i--) if (substr(rest, i, 2) == " (") { cut = i; break }
      if (!cut || substr(rest, cut) ~ /[ (]nobrowse[,)]/) next
      path = substr(rest, 1, cut - 1); name = substr(path, length(vols) + 2)
      if (index(path, vols "/") != 1 || name == "" || index(name, "/")) next
      print substr($1, 6) "\t" path
    }'
}

# Assigns drive letters to external hdds/ssds to make picky game launchers happy
map_external_drives() {
  case "$app_id" in (''|*[!0-9]*) return 0 ;; esac
  [ "${#app_id}" -le 10 ] && [ "$app_id" -ge 2147483648 ] || return 0
  dosdev="$WINEPREFIX/dosdevices"
  [ -d "$dosdev" ] && [ ! -L "$dosdev" ] || return 0
  record="$STEAM_COMPAT_DATA_PATH/notproton-drive-letters"
  [ ! -L "$record" ] || return 0
  tab=$(printf '\t')
  kept=$(grep -E "^[0-9A-Fa-f-]+${tab}[e-y]${tab}/" "$record" 2>/dev/null || true)
  present=""
  if [ "${NOTPROTON_EXTERNAL_DRIVES:-1}" != 0 ]; then
    np_vols=$(np_volumes) || return 0
    set --
    while IFS="$tab" read -r np_dev np_vol; do
      [ -z "$np_dev" ] || set -- "$@" "$np_dev"
    done <<NP_VOLUMES
$np_vols
NP_VOLUMES
    np_found=""
    [ "$#" -eq 0 ] || np_found=$(np_disks "$@")
    while IFS="$tab" read -r np_dev np_uuid np_internal np_removable np_image np_vol; do
      [ "$np_internal$np_removable$np_image" = falsefalsefalse ] || continue
      case "$np_uuid" in (''|-|*[!0-9A-Fa-f-]*) continue ;; esac
      printf '%s\n' "$np_vols" | grep -qxF "$np_dev$tab$np_vol" || continue
      present="$present$np_uuid$tab$np_vol
"
    done <<NP_DISKS
$np_found
NP_DISKS
  fi

  changed=0
  fresh=""
  while IFS="$tab" read -r np_uuid np_letter np_path; do
    [ -n "$np_uuid" ] || continue
    np_link="$dosdev/$np_letter:"
    np_now=$(printf '%s' "$present" | awk -F'\t' -v u="$np_uuid" '$1 == u { print $2; exit }')
    np_ours=0
    [ -L "$np_link" ] && [ "$(readlink "$np_link")" = "$np_path" ] && np_ours=1
    if [ -z "$np_now" ]; then
      if [ "$np_ours" = 1 ] && rm -f "$np_link"; then
        changed=1
        echo "=== removed drive $np_letter:, $np_path is not connected ===" >> "$log" 2>&1 || true
      fi
    elif [ "$np_ours" = 1 ] && [ "$np_now" = "$np_path" ]; then
      :
    elif [ "$np_ours" = 0 ] && { [ -L "$np_link" ] || [ -e "$np_link" ]; }; then
      echo "=== drive $np_letter: is not ours, left in place for $np_now ===" >> "$log" 2>&1 || true
    else
      rm -f "$np_link"
      if ln -s "$np_now" "$np_link" 2>> "$log"; then
        np_path=$np_now
        changed=1
        echo "=== mapped drive $np_letter: to $np_now ===" >> "$log" 2>&1 || true
      fi
    fi
    fresh="$fresh$np_uuid$tab$np_letter$tab$np_path
"
  done <<NP_KEPT
$kept
NP_KEPT

  while IFS="$tab" read -r np_uuid np_vol; do
    [ -n "$np_uuid" ] || continue
    printf '%s' "$fresh" | grep -q "^$np_uuid$tab" && continue
    np_letter=""
    for np_try in e f g h i j k l m n o p q r t u v w x y; do
      printf '%s' "$fresh" | grep -q "^[^$tab]*$tab$np_try$tab" && continue
      if [ -L "$dosdev/$np_try:" ] || [ -e "$dosdev/$np_try:" ]; then continue; fi
      np_letter=$np_try
      break
    done
    if [ -z "$np_letter" ]; then
      echo "=== no drive letter left for $np_vol ===" >> "$log" 2>&1 || true
      continue
    fi
    ln -s "$np_vol" "$dosdev/$np_letter:" 2>> "$log" || continue
    changed=1
    echo "=== mapped drive $np_letter: to $np_vol ===" >> "$log" 2>&1 || true
    fresh="$fresh$np_uuid$tab$np_letter$tab$np_vol
"
  done <<NP_PRESENT
$present
NP_PRESENT

  np_was=$kept
  [ -z "$kept" ] || np_was="$kept
"
  if [ "$fresh" != "$np_was" ]; then
    { printf '%s' "$fresh" > "$record.new" && mv -f "$record.new" "$record"; } 2>/dev/null \
      || rm -f "$record.new" 2>/dev/null || true
  fi
  [ "$changed" = 0 ] || restart_for_drive
}

# Like Proton, the game's Steam library gets drive S: so the game does not run from Z:.
map_game_drive() {
  drive="$WINEPREFIX/dosdevices/s:"
  [ -d "$WINEPREFIX/dosdevices" ] && [ ! -L "$WINEPREFIX/dosdevices" ] || return 0
  library=""
  set -f
  old_ifs=$IFS
  IFS=:
  for path in $STEAM_COMPAT_LIBRARY_PATHS; do
    path=${path%/}
    [ -n "$path" ] || continue
    case "$STEAM_COMPAT_INSTALL_PATH/" in
      "$path"/*) if [ "${#path}" -gt "${#library}" ]; then library=$path; fi ;;
    esac
  done
  IFS=$old_ifs
  set +f
  if [ -z "$library" ]; then
    unmap_game_drive
    return 0
  fi
  target=$library
  if real=$(cd -P -- "$library" 2>/dev/null && pwd) && [ "${real##*/}" = steamapps ]; then
    parent=${real%/*}
    if [ -n "$parent" ] && [ -w "$parent" ] \
      && [ "$(stat -f %d "$real")" = "$(stat -f %d "$parent")" ]; then
      target=$parent
    fi
  fi
  if [ -L "$drive" ]; then
    current=$(readlink "$drive") || return 0
    if [ "$current" = "$target" ]; then
      record_game_drive "$target"
      return 0
    fi
    if [ "$current" != "$(game_drive_record)" ]; then
      echo "=== drive S: already points to $current, left in place ===" >> "$log" 2>&1 || true
      return 0
    fi
    rm -f "$drive" || return 0
  elif [ -e "$drive" ]; then
    echo "=== drive S: is not a link, left in place ===" >> "$log" 2>&1 || true
    return 0
  fi
  if ln -s "$target" "$drive" 2>> "$log"; then
    record_game_drive "$target"
    echo "=== mapped drive S: to $target ===" >> "$log" 2>&1 || true
    restart_for_drive
  else
    echo "=== could not map drive S: to $target ===" >> "$log" 2>&1 || true
  fi
}

# Implementation of Proton's create_fonts_symlinks().
link_fonts() {
  [ -f "$WINEPREFIX/system.reg" ] || return 0
  fonts_dir="$WINEPREFIX/drive_c/windows/Fonts"
  mkdir -p "$fonts_dir" 2>> "$log" || return 0
  for dir in "$np_support/fonts" "$CX_ROOT/share/wine/fonts"; do
    for src in "$dir"/*.ttf "$dir"/*.ttc; do
      [ -f "$src" ] || continue
      name=${src##*/}
      case "$app_id:$name" in
        1313860:arial.ttf|1506830:arial.ttf) src="$dir/alt/$name" ;;
      esac
      dst="$fonts_dir/$name"
      if [ -L "$dst" ] && [ "$dst" -ef "$src" ]; then
        :
      elif [ -L "$dst" ]; then
        rm -f "$dst" && ln -s "$src" "$dst" 2>> "$log" || true
      elif [ ! -e "$dst" ]; then
        ln -s "$src" "$dst" 2>> "$log" || true
      fi
    done
  done
}

# Wine loads its own VC++ runtime over Microsoft's, which breaks some games
native_vc_runtime() {
  for name in concrt140 msvcp140 msvcp140_1 msvcp140_2 msvcp140_atomic_wait msvcp140_codecvt_ids \
    vcamp140 vccorlib140 vcomp140 vcruntime140 vcruntime140_1; do
    dll="$WINEPREFIX/drive_c/windows/system32/$name.dll"
    [ -f "$dll" ] || continue
    if [ "$(dd if="$dll" bs=1 skip=64 count=16 2>/dev/null)" != "Wine builtin DLL" ]; then
      printf '%s=n,b;' "$name"
    fi
  done
}

if [ "$verb" = prepare-template ]; then
  trap - EXIT
  if [ -n "$STEAM_COMPAT_DATA_PATH" ] && ready_prefix_template \
    && template_sum=$(/usr/bin/shasum -a 256 < "$template_dir/ready"); then
    release_prefix_template
    printf 'template %s %s\n' "${template_dir##*/}" "${template_sum%% *}"
    exit 0
  fi
  release_prefix_template
  echo "=== no prefix template for the rebuild ===" >> "$log" 2>&1 || true
  exit 1
fi

if [ -n "$STEAM_COMPAT_DATA_PATH" ]; then
  export WINEPREFIX="$STEAM_COMPAT_DATA_PATH/pfx"
  stage_step="prefix lock"
  prepare_prefix_directory
  msync_from=environment
  if np_from_defaults WINEMSYNC; then msync_from=${np_defaults_file##*/}; fi
  if [ -z "$WINEMSYNC" ] && [ "$verb" != waitforexitandrun ] \
    && [ -r "$STEAM_COMPAT_DATA_PATH/notproton-msync" ]; then
    WINEMSYNC=$(tr -d ' \t\n' \
      < "$STEAM_COMPAT_DATA_PATH/notproton-msync" 2>/dev/null || true)
    msync_from=carried-over
  fi
  [ -n "$WINEMSYNC" ] || msync_from=default
  export WINEMSYNC="${WINEMSYNC:-0}"
  printf '%s' "$WINEMSYNC" \
    > "$STEAM_COMPAT_DATA_PATH/notproton-msync" 2>/dev/null || true
  stage_step="prefix build check"
  note_other_build
  stage_step="prefix arch check"
  refuse_foreign_prefix
  refuse_unseeded_prefix
  claim_prefix
  [ "$verb" = run ] || note_variant_switch
  stage_step="prefix switch check"
  offer_switch_rebuild
  echo "sync: WINEMSYNC=$WINEMSYNC from $msync_from" >> "$log" 2>&1 || true
  if [ "${wine_unix##*/}" = aarch64-unix ]; then
    echo "fex: FEX_X87REDUCEDPRECISION=$FEX_X87REDUCEDPRECISION from $fex_from" >> "$log" 2>&1 || true
  else
    echo "avx: ROSETTA_ADVERTISE_AVX=$ROSETTA_ADVERTISE_AVX from $avx_from" >> "$log" 2>&1 || true
  fi
  without_lock_fds "$WINESERVER" -k >> "$log" 2>&1 || true
  without_lock_fds "$WINESERVER" -w >> "$log" 2>&1 || true
  stage_step="prefix seed"
  seed_prefix_from_template
  stage_step="profile layout"
  if ! lay_out_proton_profile; then
    show_alert "Saved-game folders need attention" "NotProton left the conflicting files in place. Open this prefix's notproton-run.log for details before trying again."
    exit 1
  fi
  [ "$verb" != waitforexitandrun ] || echo "video: RetinaMode=${NOTPROTON_RETINA:-0}" >> "$log" 2>&1 || true
  stage_step="game drive"
  map_game_drive
  map_external_drives
  stage_step="prefix settings"
  import_prefix_settings
  stage_step="fonts"
  link_fonts
  stage_step="variant modules"
  np_variant_stage_prefix
  # A prefix that Wine built just now only has dosdevices from this point on.
  stage_step="game drive"
  map_game_drive
  map_external_drives
fi

bridge_src="$np_support/bridge"
prefix_steam="$WINEPREFIX/drive_c/Program Files (x86)/Steam"
verify_runner() {
  if [ ! -d "$bridge_src/wine/$np_build" ]; then
    echo "=== no patched ntdll for build $np_build in the bridge, set it up in NotProton ===" >> "$log" 2>&1 || true
    return
  fi
  for arch in x86_64-windows i386-windows aarch64-windows; do
    staged="$bridge_src/wine/$np_build/$arch/ntdll.dll"
    live="$CX_ROOT/lib/wine/$arch/ntdll.dll"
    [ -f "$staged" ] || continue
    if [ ! -f "$live" ]; then
      echo "=== runner has no $arch ntdll, set up the runner in NotProton ===" >> "$log" 2>&1 || true
    elif ! diff -q "$staged" "$live" >/dev/null 2>&1; then
      echo "=== runner $arch ntdll is not the patched copy, set up the runner in NotProton ===" >> "$log" 2>&1 || true
    fi
  done
  for arch in i386-windows x86_64-windows "${wine_unix##*/}"; do
    case "$arch" in
      *-unix) name="lsteamclient.so" ;;
      *) name="lsteamclient.dll" ;;
    esac
    [ -f "$CX_ROOT/lib/wine/$arch/$name" ] && continue
    echo "=== runner is missing $arch/$name, set up the runner in NotProton ===" >> "$log" 2>&1 || true
  done
  if [ -d "$CX_ROOT/lib/wine/aarch64-unix" ] && [ ! -f "$CX_ROOT/lib/wine/aarch64-windows/lsteamclient.dll" ]; then
    echo "=== runner is missing aarch64-windows/lsteamclient.dll, set up the runner in NotProton ===" >> "$log" 2>&1 || true
  fi
}
install_lsteamclient_trigger() {
  src="$bridge_src/i386-windows/lsteamclient.dll"
  dst="$WINEPREFIX/drive_c/windows/syswow64/lsteamclient.dll"
  [ -f "$src" ] && [ -d "$WINEPREFIX/drive_c/windows/syswow64" ] || return 0
  diff -q "$src" "$dst" >/dev/null 2>&1 && return 0
  if place_bridge_file i386-windows/lsteamclient.dll "$dst"; then
    echo "=== installed syswow64 lsteamclient trigger ===" >> "$log" 2>&1 || true
  else
    echo "=== could not copy i386-windows/lsteamclient.dll to $dst ===" >> "$log" 2>&1 || true
    return 1
  fi
}

# A fix to match Proton
install_legacy_steam_dll() {
  src="$bridge_src/legacycompat/Steam.dll"
  dst="$WINEPREFIX/drive_c/windows/syswow64/Steam.dll"
  [ -f "$src" ] && [ -d "$WINEPREFIX/drive_c/windows/syswow64" ] || return 0
  diff -q "$src" "$dst" >/dev/null 2>&1 && return 0
  if place_bridge_file legacycompat/Steam.dll "$dst"; then
    echo "=== installed legacy Steam.dll ===" >> "$log" 2>&1 || true
  else
    echo "=== could not copy legacycompat/Steam.dll to $dst ===" >> "$log" 2>&1 || true
  fi
}

# Steam runs a Windows game's installscript.vdf by invoking the standalone
# evaluator through the compat tool, the same way the linux client does, but
# the binaries are missing on macOS, so...
install_legacycompat() {
  src="$bridge_src/legacycompat"
  dst="$STEAM_COMPAT_CLIENT_INSTALL_PATH/legacycompat"
  [ -d "$src" ] && [ -n "$STEAM_COMPAT_CLIENT_INSTALL_PATH" ] || return 0
  mkdir -p "$dst" || return 0
  for f in "$src"/*; do
    [ -f "$f" ] || continue
    b=${f##*/}
    diff -q "$f" "$dst/$b" >/dev/null 2>&1 && continue
    if cp -c -f "$f" "$dst/$b" 2>> "$log"; then
      echo "=== installed legacycompat/$b ===" >> "$log" 2>&1 || true
    else
      echo "=== could not copy legacycompat/$b to $dst/$b ===" >> "$log" 2>&1 || true
    fi
  done
}

# Steam on Linux symlinks this for every compat tool launch. Is needed for some legacy games.
link_legacy_steam_dll() {
  src="$STEAM_COMPAT_CLIENT_INSTALL_PATH/legacycompat/Steam.dll"
  [ -n "$STEAM_COMPAT_INSTALL_PATH" ] && [ -f "$src" ] || return 0
  dst="$(dirname "$STEAM_COMPAT_INSTALL_PATH")/Steam.dll"
  [ -L "$dst" ] || [ ! -e "$dst" ] || return 0
  [ "$(readlink "$dst" 2>/dev/null)" = "$src" ] && return 0
  if ln -sfn "$src" "$dst" 2>> "$log"; then
    chflags -h hidden "$dst" 2>/dev/null || true
    echo "=== linked legacy Steam.dll at $dst ===" >> "$log" 2>&1 || true
  else
    echo "=== could not link legacy Steam.dll at $dst ===" >> "$log" 2>&1 || true
  fi
}

bridge_files="steamclient64.dll steamclient.dll tier0_s64.dll vstdlib_s64.dll"
bridge_files="$bridge_files lsteamclient.dll lsteamclient.so steam.exe npload.so"
# A clone cannot cross drives, so a prefix on another drive clones from a copy of the
# bridge kept beside that drive's templates.
bridge_origin() {
  origin="$bridge_src/$1"
  [ -n "$bridge_cache" ] || return 0
  cached="$bridge_cache/$1"
  for d in "${bridge_cache%/*}" "$bridge_cache" "${cached%/*}"; do
    [ ! -L "$d" ] || return 0
  done
  mkdir -p "${cached%/*}" 2>/dev/null || return 0
  if ! diff -q "$origin" "$cached" >/dev/null 2>&1; then
    if ! { cp -p "$origin" "$cached.$$" && mv -f "$cached.$$" "$cached"; } 2>/dev/null; then
      rm -f "$cached.$$"
      return 0
    fi
  fi
  origin="$cached"
}
place_bridge_file() {
  bridge_origin "$1"
  cp -c -fp "$origin" "$2" 2>/dev/null || cp -fp "$bridge_src/$1" "$2" 2>> "$log"
}
if [ -d "$bridge_src" ] && [ -n "$WINEPREFIX" ]; then
  stage_step="bridge staging"
  mkdir -p "$prefix_steam"
  bridge_cache=""
  if [ -n "$STEAM_COMPAT_DATA_PATH" ] && ! same_volume "$bridge_src" "$STEAM_COMPAT_DATA_PATH" \
    && volume_clones "$STEAM_COMPAT_DATA_PATH"; then
    bridge_cache="$(dirname "$STEAM_COMPAT_DATA_PATH")/notproton-template/bridge"
  fi
  bridge_matches=1
  for f in $bridge_files; do
    src="$bridge_src/$f"
    if [ "$f" = lsteamclient.so ]; then
      src="$bridge_src/${wine_unix##*/}/$f"
    fi
    if ! diff -q "$src" "$prefix_steam/$f" >/dev/null 2>&1; then
      bridge_matches=0
      break
    fi
  done
  if [ "$bridge_matches" -eq 1 ]; then
    echo "=== bridge already staged ===" >> "$log" 2>&1 || true
  else
    unstaged=0
    for f in $bridge_files; do
      rel="$f"
      if [ "$f" = lsteamclient.so ]; then
        rel="${wine_unix##*/}/$f"
      fi
      src="$bridge_src/$rel"
      if [ ! -f "$src" ]; then
        echo "=== bridge missing $f ===" >> "$log" 2>&1 || true
        continue
      fi
      diff -q "$src" "$prefix_steam/$f" >/dev/null 2>&1 && continue
      if ! place_bridge_file "$rel" "$prefix_steam/$f"; then
        echo "=== could not copy $rel to $prefix_steam/$f ===" >> "$log" 2>&1 || true
        unstaged=1
      fi
    done
    if [ "$unstaged" -eq 1 ]; then
      show_alert "Steam files could not be copied" "NotProton could not copy a file into this game's prefix. Open this prefix's notproton-run.log for details."
      exit 1
    fi
  fi
  for f in "$prefix_steam"/*.dll "$prefix_steam"/*.so "$prefix_steam"/*.exe; do
    [ -f "$f" ] || continue
    base=${f##*/}
    case " $bridge_files " in
      *" $base "*) ;;
      *) rm -f "$f" && echo "=== pruned stale $base ===" >> "$log" 2>&1 ;;
    esac
  done
  # Needed for CEG 'platform survey'.
  mkdir -p "$WINEPREFIX/drive_c/windows/system32/config" 2>/dev/null || true
  sys32_steam="$WINEPREFIX/drive_c/windows/system32/steam.exe"
  if [ -f "$bridge_src/steam.exe" ] && ! diff -q "$bridge_src/steam.exe" "$sys32_steam" >/dev/null 2>&1 \
    && ! place_bridge_file steam.exe "$sys32_steam"; then
    echo "=== could not copy steam.exe to $sys32_steam ===" >> "$log" 2>&1 || true
    show_alert "Steam files could not be copied" "NotProton could not copy a file into this game's prefix. Open this prefix's notproton-run.log for details."
    exit 1
  fi
  verify_runner
  if ! install_lsteamclient_trigger; then
    show_alert "Steam files could not be copied" "NotProton could not copy a file into this game's prefix. Open this prefix's notproton-run.log for details."
    exit 1
  fi
  install_legacy_steam_dll
  export WINEDLLPATH="$prefix_steam:$WINEDLLPATH"
  # If the same DLL appears twice in WINEDLLOVERRIDES, the last entry wins.
  vc_overrides=$(native_vc_runtime)
  export WINEDLLOVERRIDES="${vc_overrides}${WINEDLLOVERRIDES:+$WINEDLLOVERRIDES;}steamclient=n;steamclient64=n;lsteamclient=b"
  native_client="$STEAM_COMPAT_CLIENT_INSTALL_PATH"
  if [ -z "$native_client" ]; then
    native_client="$HOME/Library/Application Support/Steam/Steam.AppBundle/Steam/Contents/MacOS"
    export STEAM_COMPAT_CLIENT_INSTALL_PATH="$native_client"
  fi
  install_legacycompat
  link_legacy_steam_dll
  echo "=== bridge staged into $prefix_steam ===" >> "$log" 2>&1 || true
  echo "WINEDLLPATH=$WINEDLLPATH" >> "$log" 2>&1 || true
  echo "WINEDLLOVERRIDES=$WINEDLLOVERRIDES" >> "$log" 2>&1 || true
  echo "STEAM_COMPAT_CLIENT_INSTALL_PATH=$STEAM_COMPAT_CLIENT_INSTALL_PATH" >> "$log" 2>&1 || true
fi

export WINEDEBUG="${WINEDEBUG:-err+all,fixme-all}"
exec 8>&-
printf 'launch_args=%s\n' "$launch_args" >> "$log" 2>&1 || true
printf '=== launching (%s): %s %s ===\n' "$verb" "$WINELOADER" "$*" >> "$log" 2>&1 || true

target="$1"
# A game can arrive as a URL with no install path to match, so the verb has to decide the route.
case "$verb" in
  waitforexitandrun) foreground=1 ;;
  *) foreground=0 ;;
esac

# Proton starts games from system32 except for these.
case "${SteamGameId-}" in
  311210|1985810|1549250) shim_exe="c:\\Program Files (x86)\\Steam\\steam.exe" ;;
  *) shim_exe="c:\\windows\\system32\\steam.exe" ;;
esac

if [ "$foreground" = 0 ]; then
  trap - EXIT
  status=0  # set -e would exit before the status is read
  case "$verb" in
    # runinprefix is the one verb the Linux client keeps on the raw loader.
    runinprefix)
      echo "=== running helper on raw loader: $* ===" >> "$log" 2>&1 || true
      np_loader "$WINELOADER" "$@" >> "$log" 2>&1 || status=$?
      ;;
    *)
      # A helper target can be a URL, which steam.exe resolves.
      echo "=== running helper through the shim: $* ===" >> "$log" 2>&1 || true
      np_loader "$WINELOADER" "$shim_exe" "$@" >> "$log" 2>&1 || status=$?
      ;;
  esac
  echo "=== helper exited status=$status ===" >> "$log" 2>&1 || true
  exit $status
fi

stage_step="launcher bundle"
# Fixes CrossOver window focus issues
steam_root="$(dirname "$(dirname "$(dirname "$STEAM_COMPAT_DATA_PATH")")")"
manifest="$steam_root/steamapps/appmanifest_$app_id.acf"
find_client_root "$STEAM_COMPAT_CLIENT_INSTALL_PATH"
# Icon stuff
read_app_meta
game_name="$meta_name"
if [ -z "$game_name" ] && [ -f "$manifest" ]; then
  game_name=$(sed -n 's/.*"name"[[:space:]]*"\(.*\)".*/\1/p' "$manifest" | head -1)
fi
[ -z "$game_name" ] && game_name=$(basename "$STEAM_COMPAT_INSTALL_PATH")
[ -z "$game_name" ] && game_name="Steam Game"
np_game_names
loader_root="$HOME/Library/Application Support/notproton/launchers/$app_id"
mkdir -p "$loader_root"
loader_app="$loader_root/$bundle_name.app"
find "$loader_root" -maxdepth 1 -name '.build.*' -mmin +60 -exec rm -rf {} + 2>/dev/null || true
loader_work=$(mktemp -d "$loader_root/.build.XXXXXX")
loader_stage="$loader_work/new/$bundle_name.app"
loader_contents="$loader_stage/Contents"
loader_macos="$loader_contents/MacOS"
loader_res="$loader_contents/Resources"
mkdir -p "$loader_macos" "$loader_res"

icon_arg=""
icon_root="$loader_root"
if resolve_icon && cp -f "$icon_cache" "$loader_res/game.icns"; then
  icon_arg="  <key>CFBundleIconFile</key><string>game</string>"
fi
[ -n "$icon_arg" ] || echo "no icon resolved, launching without one" >> "$log" 2>&1 || true

game_runner=""
display_name_xml=$game_name_xml
localized_arg=""
uielement_arg=""
if [ -z "$user_dllpath" ] || [ "${wine_unix##*/}" = aarch64-unix ]; then
  game_runner="$loader_root/runner"
  game_app="$game_runner/lib/wine/${wine_unix##*/}/wine.app"
  # Begone, unwanted Wine processes! Stay out of my dock!
  uielement_arg="  <key>LSUIElement</key><true/>"
  # Trickery so that the running application (as shown in the dock) is shown with the game's name
  display_name_xml=wine
  localized_arg="  <key>LSHasLocalizedDisplayName</key><true/>
  <key>CFBundleDevelopmentRegion</key><string>en</string>"
elif [ "${NOTPROTON_HIDE_LAUNCHER_TILE:-0}" = "1" ]; then
  uielement_arg="  <key>LSUIElement</key><true/>"
  echo "launcher tile hidden by NOTPROTON_HIDE_LAUNCHER_TILE" >> "$log" 2>&1 || true
fi
if [ -n "$localized_arg" ]; then
  game_name_strings=$(printf '%s' "$game_name" | sed -e 's/\\/\\\\/g' -e 's/"/\\"/g')
  for lproj in en Base; do
    mkdir -p "$loader_res/$lproj.lproj"
    printf '"CFBundleDisplayName" = "%s";\n' "$game_name_strings" > "$loader_res/$lproj.lproj/InfoPlist.strings"
  done
fi
steam_url="steam://rungameid/$app_id"
if shortcut_game_id "$SteamGameId"; then steam_url="steam://rungameid/$SteamGameId"; fi
if [ -n "$game_runner" ]; then
  runner_games_arg=$games_arg
  if np_game_mode_by_key; then runner_games_arg="  <key>LSSupportsGameMode</key><true/>"; fi
  runner_plist="$loader_work/runner.plist"
  bundle_plist "$display_name_xml" "com.notproton.launcher.$app_id" wine \
    "$runner_games_arg
$uielement_arg
$localized_arg" > "$runner_plist"
  np_tile "$loader_contents" "$app_id" "$steam_url"
else
  bundle_plist "$display_name_xml" "com.notproton.launcher.$app_id" launcher \
    "$games_arg
$uielement_arg" > "$loader_contents/Info.plist"
fi

# Invokes macOS Game Mode
if [ -z "$game_runner" ]; then
  (
    set --
    for f in "$wine_unix"/*; do
      [ -e "$f" ] || continue
      base=${f##*/}
      case "$base" in
        wine|wine.app) continue ;;
      esac
      set -- "$@" "$f"
    done
    [ "$#" -eq 0 ] || ln -sfn "$@" "$loader_macos/"
  )
  ln "$WINELOADER" "$loader_macos/wine" 2>/dev/null || cp "$WINELOADER" "$loader_macos/wine"
  if [ -x "$loader_macos/wine" ]; then
    WINELOADER="$loader_app/Contents/MacOS/wine"
    echo "loader staged in bundle for game mode" >> "$log" 2>&1 || true
  else
    echo "loader staging failed, game mode unavailable" >> "$log" 2>&1 || true
  fi

  cat > "$loader_macos/launcher" <<LAUNCHER
#!/bin/sh
$(np_handoff "$steam_url")
export WINELOADER="$WINELOADER"
wine_log="$loader_root/notproton-wine.log"
exec > "\$wine_log" 2>&1
shim="$HOME/Library/Application Support/notproton/overlay-shim.dylib"
if [ -n "\$STEAM_DYLD_INSERT_LIBRARIES" ]; then
  if [ -f "\$shim" ]; then
    export DYLD_INSERT_LIBRARIES="\$shim:\$STEAM_DYLD_INSERT_LIBRARIES"
    export NOTPROTON_OVERLAY_SHIM="\$shim"
  else
    export DYLD_INSERT_LIBRARIES="\$STEAM_DYLD_INSERT_LIBRARIES"
  fi
fi
if [ -n "\$NOTPROTON_FEATURE_DYLIBS" ]; then
  export DYLD_INSERT_LIBRARIES="\${DYLD_INSERT_LIBRARIES:+\$DYLD_INSERT_LIBRARIES:}\$NOTPROTON_FEATURE_DYLIBS"
fi
[ -n "\$NOTPROTON_GAME_CWD" ] && cd "\$NOTPROTON_GAME_CWD"
$(if [ -n "$np_4k" ] && [ -x "$ownlaunch" ]; then
  # shellcheck disable=SC2016 # $ is for the launcher
  printf '%s\n' 'set -- NOTPROTON_4K_PAGES=1 NOTPROTON_NO_DISCLAIM=1 ${DYLD_INSERT_LIBRARIES:+"DYLD_INSERT_LIBRARIES=$DYLD_INSERT_LIBRARIES"} "$WINELOADER" "$@"'
  printf '%s\n' 'unset DYLD_INSERT_LIBRARIES'
  printf 'exec "%s" "$@"\n' "$ownlaunch"
else
  printf 'exec "%s" "$@"\n' "$WINELOADER"
fi)
LAUNCHER
  chmod +x "$loader_macos/launcher"
fi

bundle_listing() {
  (cd "$1" && find . | LC_ALL=C sort | while IFS= read -r p; do
    if [ -L "$p" ]; then
      printf 'l %s %s\n' "$p" "$(readlink "$p")"
    elif [ -d "$p" ]; then
      printf 'd %s\n' "$p"
    else
      printf 'f %s %s %s\n' "$p" "$(stat -f %Lp "$p")" "$(cksum < "$p")"
    fi
  done)
}
bundle_matches() {
  if [ -x "$np_support/appinfo" ]; then
    if "$np_support/appinfo" --same-bundle "$1" "$2" 2>/dev/null; then
      return 0
    else
      case "$?" in 1) return 1 ;; esac
    fi
  fi
  [ "$(bundle_listing "$1")" = "$(bundle_listing "$2")" ]
}
install_bundle() (
  exec 7>> "$loader_root/.lock"
  /usr/bin/lockf -s -t 30 7 || exit 1
  same=""
  for b in "$loader_root"/*.app; do
    if [ "$b" = "$loader_app" ] && [ -d "$b" ] && [ ! -L "$b" ] &&
       bundle_matches "$b" "$loader_stage"; then
      same=1
    fi
  done
  if [ -n "$same" ]; then
    for b in "$loader_root"/*.app "$loader_root"/.[!.]*.app; do
      if [ "$b" != "$loader_app" ]; then rm -rf "$b" || true; fi
    done
    echo "launcher bundle unchanged" >> "$log" 2>&1 || true
  else
    stage_identity=$(stat -f '%d:%i' "$loader_stage") || exit 1
    loader_backup=$(mktemp -d "$loader_root/.backup.XXXXXX") || exit 1
    finish_bundle() {
      result=$?
      trap - EXIT
      trap '' HUP INT TERM
      installed_identity=$(stat -f '%d:%i' "$loader_app" 2>/dev/null) || installed_identity=""
      if [ "$installed_identity" != "$stage_identity" ]; then
        for saved in "$loader_backup"/* "$loader_backup"/.[!.]*; do
          [ -e "$saved" ] || [ -L "$saved" ] || continue
          mv "$saved" "$loader_root/${saved##*/}" || result=1
        done
        rmdir "$loader_backup" 2>/dev/null || result=1
      else
        rm -rf "$loader_backup" || true
      fi
      rm -rf "$loader_work" || true
      exit "$result"
    }
    trap 'finish_bundle' EXIT
    trap 'exit 129' HUP
    trap 'exit 130' INT
    trap 'exit 143' TERM
    for b in "$loader_root"/*.app "$loader_root"/.[!.]*.app "$loader_app"; do
      if [ -e "$b" ] || [ -L "$b" ]; then
        mv "$b" "$loader_backup/${b##*/}" || exit 1
      fi
    done
    mv "$loader_stage" "$loader_app" || exit 1
    echo "launcher bundle updated" >> "$log" 2>&1 || true
    finish_bundle
  fi
  rm -rf "$loader_work" || true
)
runner_stamp() {
  echo "layout 2"
  if [ -d "$wine_unix/wine.app" ]; then
    set -- "$wine_unix/wine.app/Contents" "$wine_unix/wine.app/Contents/MacOS" \
      "$wine_unix/wine.app/Contents/MacOS/wine"
  else
    set -- "$wine_unix/wine" "$wine_unix/ntdll.so"
  fi
  stat -f '%N %i %Fm' "$CX_ROOT/lib/wine" "$CX_ROOT/lib/wine"/* "$@"
}
install_game_runner() (
  exec 7>> "$loader_root/.lock"
  /usr/bin/lockf -s -t 30 7 || exit 1
  stamp=$(runner_stamp) || exit 1
  runner_changed=""
  if [ "$(cat "$game_runner/.stamp" 2>/dev/null)" != "$stamp" ]; then
    runner_changed=1
    clone="$loader_work/runner"
    mkdir -p "$clone/lib" || exit 1
    for f in "$CX_ROOT"/*; do
      [ "${f##*/}" = lib ] || ln -s "$f" "$clone/${f##*/}" || exit 1
    done
    for f in "$CX_ROOT/lib"/*; do
      [ "${f##*/}" = wine ] || ln -s "$f" "$clone/lib/${f##*/}" || exit 1
    done
    mkdir -p "$clone/lib/wine" || exit 1
    for f in "$CX_ROOT/lib/wine"/*; do
      [ "${f##*/}" = "${wine_unix##*/}" ] || ln -s "$f" "$clone/lib/wine/${f##*/}" || exit 1
    done
    cp -cR "$wine_unix" "$clone/lib/wine/${wine_unix##*/}" || exit 1
    clone_app="$clone/lib/wine/${wine_unix##*/}/wine.app"
    if [ ! -d "$clone_app" ]; then
      mkdir -p "$clone_app/Contents/MacOS" || exit 1
      cp -c "$wine_unix/wine" "$clone_app/Contents/MacOS/wine" || exit 1
      # CrossOver 26's wine only looks for ntdll.so right next to itself
      for f in "${clone_app%/*}"/*; do
        case "${f##*/}" in wine|wine.app) continue ;; esac
        ln -s "../../../${f##*/}" "$clone_app/Contents/MacOS/${f##*/}" || exit 1
      done
      rm -f "${clone_app%/*}/wine" && ln -s wine.app/Contents/MacOS/wine "${clone_app%/*}/wine" || exit 1
    fi
    rm -rf "$clone_app/Contents/_CodeSignature" || exit 1
    printf '%s\n' "$stamp" > "$clone/.stamp" || exit 1
    rm -rf "$game_runner" && mv "$clone" "$game_runner" || exit 1
    /usr/bin/tmutil addexclusion "$game_runner" >> "$log" 2>&1 || true
    echo "cloned $CX_ROOT for this game" >> "$log" 2>&1 || true
  fi
  contents="$game_app/Contents"
  if diff -q "$runner_plist" "$contents/Info.plist" >/dev/null 2>&1 &&
     bundle_matches "$loader_res" "$contents/Resources"; then
    echo "game's wine.app already up to date" >> "$log" 2>&1 || true
  else
    runner_changed=1
    rm -rf "$contents/Resources" || exit 1
    cp -R "$loader_res" "$contents/Resources" || exit 1
    cp "$runner_plist" "$contents/Info.plist" || exit 1
    echo "game's wine.app updated" >> "$log" 2>&1 || true
  fi
  # Editing Info.plist breaks an ad-hoc signature and macOS "helpfully" denies permissions without ever asking.
  if [ -n "$runner_changed" ] || [ ! -f "$game_runner/.signed" ]; then
    signed_ok=1
    if /usr/bin/codesign -dv "$game_app" 2>&1 | grep -qx 'Signature=adhoc' \
      && ! /usr/bin/codesign -v "$game_app" 2>/dev/null; then
      if /usr/bin/codesign -f -s - --preserve-metadata=entitlements,flags,runtime "$game_app" >> "$log" 2>&1; then
        echo "game's wine.app re-signed" >> "$log" 2>&1 || true
      else
        signed_ok=""
        echo "game's wine.app could not be re-signed" >> "$log" 2>&1 || true
      fi
    fi
    [ -z "$signed_ok" ] || touch "$game_runner/.signed" 2>/dev/null || true
  fi
  for b in "$loader_root"/*.app "$loader_root"/.[!.]*.app; do
    if [ "$b" != "$loader_app" ] && { [ -e "$b" ] || [ -L "$b" ]; }; then rm -rf "$b" || true; fi
  done
)
if [ -z "$game_runner" ]; then
  install_bundle
  rm -rf "$loader_root/runner" 2>> "$log" || true
elif install_game_runner; then
  install_bundle || { echo "game tile not installed" >> "$log" 2>&1 || true; rm -rf "$loader_work"; }
else
  rm -rf "$loader_work"
  show_alert "Couldn't start the game" "NotProton ran into an error. Please check the notproton-run.log in this game's prefix for details."
  exit 1
fi

kill_wine_prefix() {
  "$WINESERVER" -k >> "$log" 2>&1 || true
  "$WINESERVER" -w >> "$log" 2>&1 || true
  if command -v lsof >/dev/null 2>&1 && server_dir=$(prefix_server_dir); then
    if [ -d "$server_dir" ]; then
      survivors=$(lsof -t +D "$server_dir" 2>/dev/null | sort -u)
      if [ -n "$survivors" ]; then
        echo "=== sweeping prefix stragglers: $survivors ===" >> "$log" 2>&1 || true
        # shellcheck disable=SC2086 # survivors is a list of pids and has to split
        kill -9 $survivors 2>/dev/null || true
      fi
    fi
  fi
}

# Steam's "Exit Game" and the client shutting the game down both send a
# termination signal to this run script, this handles it
# shellcheck disable=SC2329 # the trap below invokes this
terminate() {
  np_terminated=1
  echo "=== termination signal received, killing wine prefix ===" >> "$log" 2>&1 || true
  kill_wine_prefix
  [ -n "$open_pid" ] && kill "$open_pid" 2>/dev/null || true
  [ -n "$open_pid" ] || exit 143
}
open_pid=""
trap terminate TERM INT HUP

stage_step="plugins"
np_feat_arch=arm64
[ "${wine_unix##*/}" != x86_64-unix ] || np_feat_arch=x86_64
np_feat_builtin() {
  [ "$(dd if="$1" bs=1 skip=64 count=16 2>/dev/null)" = "Wine builtin DLL" ]
}
np_feat_keep="${WINEPREFIX-}/.notproton-staged"
np_feat_claimed="
"
# APFS and exFAT are case-insensitive
np_feat_lower() {
  printf '%s' "$1" | LC_ALL=C tr '[:upper:]' '[:lower:]'
}
np_feat_claimed32="
"
# Shared names would restore a 32-bit DLL into system32.
np_feat_target() {
  np_feat_into="$WINEPREFIX/drive_c/windows/$1"
  if [ "$1" = syswow64 ]; then
    np_feat_rec="$np_feat_keep/syswow64"
    np_feat_base="${wine_unix%/*}/i386-windows"
  else
    np_feat_rec="$np_feat_keep"
    np_feat_base="${wine_unix%-unix}-windows"
  fi
}
np_feat_stage_into() {
  np_feat_target "$1"
  if [ ! -d "$2" ]; then
    np_feat_log "$np_feat_key copies no DLLs as $2 doesn't exist"
    return 0
  fi
  if [ ! -d "$np_feat_into" ]; then
    np_feat_log "$np_feat_key copies no DLLs as the prefix has no $1"
    return 0
  fi
  for np_feat_src in "$2"/*; do
    [ -f "$np_feat_src" ] || continue
    np_feat_name=${np_feat_src##*/}
    np_feat_dst="$np_feat_into/$np_feat_name"
    if [ -d "$np_feat_dst" ]; then
      np_feat_log "$np_feat_key skips $np_feat_name as $1 has a folder by that name"
      continue
    fi
    case "$np_feat_name" in (*"
"*) continue ;; esac
    if [ "$1" = syswow64 ]; then
      np_feat_claimed32="$np_feat_claimed32$(np_feat_lower "$np_feat_name")
"
    else
      np_feat_claimed="$np_feat_claimed$(np_feat_lower "$np_feat_name")
"
    fi
    mkdir -p "$np_feat_rec/from-plugins" "$np_feat_rec/original" 2>/dev/null || true
    if cmp -s "$np_feat_src" "$np_feat_dst"; then
      np_cache_used "plugins/$np_feat_key/$1/$np_feat_name"
      continue
    fi
    if ! cmp -s "$np_feat_rec/from-plugins/$np_feat_name" "$np_feat_dst"; then
      rm -f "$np_feat_rec/original/$np_feat_name" || true
      if [ -f "$np_feat_dst" ] && ! np_clone "$np_feat_dst" "$np_feat_rec/original/$np_feat_name"; then
        np_feat_log "$np_feat_key leaves $np_feat_name alone as the one in $1 could not be kept"
        continue
      fi
    fi
    np_cache_origin "$np_feat_src" "plugins/$np_feat_key/$1/$np_feat_name"
    if ! np_clone "$np_origin" "$np_feat_rec/from-plugins/$np_feat_name"; then
      rm -f "$np_feat_rec/from-plugins/$np_feat_name" 2>/dev/null || true
      np_feat_log "$np_feat_key failed to record $np_feat_name, not copied"
    elif np_clone "$np_feat_rec/from-plugins/$np_feat_name" "$np_feat_dst"; then
      np_feat_log "$np_feat_key copied $np_feat_name into $1"
    else
      np_feat_log "$np_feat_key failed to copy $np_feat_name into $1"
    fi
  done
}
np_feat_unstage() {
  np_feat_target "$1"
  [ -d "$np_feat_rec/from-plugins" ] || return 0
  np_feat_held=$np_feat_claimed
  [ "$1" != syswow64 ] || np_feat_held=$np_feat_claimed32
  for np_feat_ours in "$np_feat_rec/from-plugins"/*; do
    [ -f "$np_feat_ours" ] || continue
    np_feat_name=${np_feat_ours##*/}
    case "$np_feat_held" in (*"
$(np_feat_lower "$np_feat_name")
"*) continue ;; esac
    np_feat_dst="$np_feat_into/$np_feat_name"
    np_feat_orig="$np_feat_rec/original/$np_feat_name"
    np_feat_runner="$np_feat_base/$np_feat_name"
    if cmp -s "$np_feat_ours" "$np_feat_dst" || { [ ! -e "$np_feat_dst" ] && { [ -f "$np_feat_orig" ] || [ -f "$np_feat_runner" ]; }; }; then
      # A builtin saved under another runner build is stale, the runner's own is right.
      if [ -f "$np_feat_runner" ] && { [ ! -f "$np_feat_orig" ] || np_feat_builtin "$np_feat_orig"; }; then
        np_feat_did="in $1 is the runner's again"
        np_clone "$np_feat_runner" "$np_feat_dst" || np_feat_did=""
      elif [ -f "$np_feat_orig" ]; then
        np_feat_did="in $1 is put back"
        np_clone "$np_feat_orig" "$np_feat_dst" || np_feat_did=""
      else
        np_feat_did="is removed from $1"
        rm -f "$np_feat_dst" 2>/dev/null || np_feat_did=""
      fi
      if [ -z "$np_feat_did" ]; then
        np_feat_log "failed to restore $np_feat_name in $1"
        continue
      fi
      np_feat_log "$np_feat_name $np_feat_did"
    fi
    rm -f "$np_feat_ours" "$np_feat_orig" || true
  done
}
np_feat_dylibs=""
np_feat_envs=""
np_feat_patches=""
np_feat_windlls=""
np_feat_launcher=""
np_feat_windll() {
  np_feat_procs=""
  while IFS= read -r np_feat_proc; do
    [ -z "$np_feat_proc" ] || np_feat_procs="${np_feat_procs:+$np_feat_procs,}$np_feat_proc"
  done <<NP_FEAT_PROCS
$(np_conf_values "$np_conf_feat_table" "$1" processes)
NP_FEAT_PROCS
  np_feat_apps=$(np_conf_values "$np_conf_feat_table" "$1" apps)
  if [ -z "$np_feat_procs" ] || { [ -n "$np_feat_apps" ] && ! printf '%s\n' "$np_feat_apps" | grep -qx "${app_id:-}"; }; then
    np_feat_exe=$(basename "$2")
    case "$np_feat_exe" in
      (*[,"|"]* | *"$np_tab"*) np_feat_log "$1 can't name $np_feat_exe for the loader" ;;
      (*) np_feat_procs="$np_feat_exe${np_feat_procs:+,$np_feat_procs}" ;;
    esac
  fi
  # Wine names processes in NFC and a name from the disk can be NFD.
  np_feat_procs=$(printf '%s' "$np_feat_procs" | /usr/bin/iconv -f UTF-8-MAC -t UTF-8 2>/dev/null) || np_feat_procs=""
  if [ -z "$np_feat_procs" ]; then
    np_feat_log "$1 is skipped as it has no process to load into"
    return
  fi
  while IFS= read -r np_feat_dll; do
    [ -n "$np_feat_dll" ] || continue
    np_feat_dll=$(np_home_path "$np_feat_dll")
    { [ -f "$np_feat_dll" ] && np_pe_file "$np_feat_dll"; } || continue
    if ! np_pe_loadable "$np_feat_dll"; then
      np_feat_log "$1 skips $np_feat_dll as it isn't an x86_64 or i386 Windows DLL"
      continue
    fi
    case "$np_feat_dll" in
      (*"|"* | *"$np_tab"*)
        np_feat_log "$1 skips $np_feat_dll as it has a character the loader can't pass"
        continue ;;
    esac
    if ! printf '%s' "$np_feat_dll" | /usr/bin/iconv -f UTF-8 -t UTF-8 >/dev/null 2>&1; then
      np_feat_log "$1 skips $np_feat_dll as it isn't valid UTF-8"
      continue
    fi
    np_feat_windlls="${np_feat_windlls:+$np_feat_windlls|}$1$np_tab$np_feat_procs$np_tab$np_feat_dll"
    np_feat_log "$1 loads $np_feat_dll into $np_feat_procs"
  done <<NP_FEAT_DLLS
$(np_conf_values "$np_conf_feat_table" "$1" requires)
NP_FEAT_DLLS
}
np_prelaunch=""
np_postexit=""
np_postexit_due=0
np_postexit_run() {
  [ "$np_postexit_due" = 1 ] || return 0
  np_postexit_due=0
  printf '%s\n' "$np_postexit" | while IFS= read -r np_hook; do
    [ -n "$np_hook" ] || continue
    if "$np_hook" postexit "$1" "$np_hook_target" < /dev/null >> "$log" 2>&1; then
      echo "=== postexit $np_hook done ===" >> "$log" 2>&1 || true
    else
      echo "=== postexit $np_hook failed (status $?) ===" >> "$log" 2>&1 || true
    fi
  done
}
while IFS= read -r np_feat_key; do
  [ -n "$np_feat_key" ] || continue
  if ! np_feat_installed "$np_feat_key"; then
    if np_feat_for_tool "$np_feat_key" && np_feat_switched "$np_feat_key"; then
      if np_feat_bad_variant "$np_feat_key"; then
        np_variant_read "$np_feat_bv" || true
        np_feat_log "$np_feat_key skipped, variant $np_feat_bv can't be used"
      else
        np_feat_log "$np_feat_key is on but is skipped as $np_feat_key's required files are missing"
      fi
    fi
    continue
  fi
  if np_feat_for_tool "$np_feat_key" && np_feat_switched "$np_feat_key" && ! np_feat_for_backend "$np_feat_key"; then
    np_feat_log "$np_feat_key is on but is skipped as it isn't for the $(np_feat_backend) graphics backend"
    continue
  fi
  eval "np_feat_dv=\${$np_feat_key-}"
  if [ -n "$np_feat_dv" ] && np_feat_defaulted "$np_feat_key" && np_feat_for_tool "$np_feat_key" \
    && ! np_feat_switched "$np_feat_key"; then
    np_feat_log "$np_feat_key is turned off for this game"
  fi
  np_feat_active "$np_feat_key" 0 || continue
  [ -n "$np_feat_dv" ] || ! np_feat_defaulted "$np_feat_key" || np_feat_log "$np_feat_key is on by default"

  if [ "$(np_feat_first "$np_feat_key" inject)" = 1 ]; then
    np_feat_lib=$(np_feat_requires "$np_feat_key")
    if [ ! -f "$np_feat_lib" ]; then
      np_feat_log "$np_feat_key is skipped as it asks to load a dylib but doesn't name one"
    elif np_pe_file "$np_feat_lib"; then
      np_feat_windll "$np_feat_key" "${1:-}"
    elif [ "${np_feat_lib#*:}" != "$np_feat_lib" ]; then
      np_feat_log "$np_feat_key is skipped as $np_feat_lib has a colon in it"
    elif ! np_macho_has_arch "$np_feat_lib" "$np_feat_arch"; then
      np_feat_log "$np_feat_key is skipped as $np_feat_lib has no $np_feat_arch code"
    else
      case ":$np_feat_dylibs:" in
        (*":$np_feat_lib:"*) ;;
        (*) np_feat_dylibs="${np_feat_dylibs:+$np_feat_dylibs:}$np_feat_lib"
            np_feat_log "$np_feat_key will be loaded from $np_feat_lib" ;;
      esac
    fi
  fi

  np_feat_stage=$(np_feat_first "$np_feat_key" stage)
  [ -z "$np_feat_stage" ] || np_feat_stage_into system32 "$(np_home_path "$np_feat_stage")"
  np_feat_stage=$(np_feat_first "$np_feat_key" stage32)
  [ -z "$np_feat_stage" ] || np_feat_stage_into syswow64 "$(np_home_path "$np_feat_stage")"

  np_feat_exe=$(np_feat_first "$np_feat_key" launcher)
  if [ -n "$np_feat_exe" ] && [ "$verb" = waitforexitandrun ]; then
    np_feat_exe=$(np_home_path "$np_feat_exe")
    if [ -n "$np_feat_launcher" ]; then
      np_feat_log "$np_feat_key's launcher is skipped as the game already starts through $np_feat_launcher"
    elif [ ! -f "$np_feat_exe" ]; then
      np_feat_log "$np_feat_key's launcher is skipped as $np_feat_exe doesn't exist"
    else
      np_feat_launcher=$np_feat_exe
      np_feat_log "$np_feat_key starts the game through $np_feat_exe"
    fi
  fi

  np_feat_pre=$(np_feat_first "$np_feat_key" prelaunch)
  if [ -n "$np_feat_pre" ] && [ "$verb" = waitforexitandrun ]; then
    np_feat_pre=$(np_home_path "$np_feat_pre")
    if [ ! -x "$np_feat_pre" ]; then
      np_feat_log "$np_feat_key's prelaunch is skipped as $np_feat_pre isn't runnable"
    else
      np_prelaunch="$np_prelaunch$np_feat_pre
"
      np_feat_log "$np_feat_key runs $np_feat_pre before the game"
    fi
  fi
  np_feat_post=$(np_feat_first "$np_feat_key" postexit)
  if [ -n "$np_feat_post" ] && [ "$verb" = waitforexitandrun ]; then
    np_feat_post=$(np_home_path "$np_feat_post")
    if [ ! -x "$np_feat_post" ]; then
      np_feat_log "$np_feat_key's postexit is skipped as $np_feat_post isn't runnable"
    else
      np_postexit="$np_feat_post
$np_postexit"
      np_feat_log "$np_feat_key runs $np_feat_post after the game"
    fi
  fi

  np_feat_over=$(np_feat_first "$np_feat_key" overrides)
  if [ -n "$np_feat_over" ]; then
    export WINEDLLOVERRIDES="${WINEDLLOVERRIDES:+$WINEDLLOVERRIDES;}$np_feat_over"
    np_feat_log "$np_feat_key adds overrides $np_feat_over"
  fi

  while IFS= read -r np_feat_env; do
    [ -n "$np_feat_env" ] || continue
    case "$np_feat_env" in
      (*=*) ;;
      (*) np_feat_log "$np_feat_key skips env line $np_feat_env as it has no ="; continue ;;
    esac
    if ! printf '%s\n' "${np_feat_env%%=*}" | LC_ALL=C grep -qx '[A-Z_][A-Z0-9_]*'; then
      np_feat_log "$np_feat_key skips env ${np_feat_env%%=*} as it isn't a valid variable name"
      continue
    fi
    if np_env_reserved "${np_feat_env%%=*}"; then
      np_feat_log "$np_feat_key skips env ${np_feat_env%%=*} as the compat_run script sets it"
      continue
    fi
    np_feat_env=$(np_feat_env_expand "$np_feat_env")
    np_feat_joined=""
    case "${np_feat_env%%=*}" in
      (*_PATH)
        np_feat_kept=""
        while IFS= read -r np_feat_pair; do
          [ -n "$np_feat_pair" ] || continue
          if [ -z "$np_feat_joined" ] && [ "${np_feat_pair%%=*}" = "${np_feat_env%%=*}" ]; then
            np_feat_old=${np_feat_pair#*=}
            np_feat_joined="${np_feat_env%%=*}=${np_feat_old:+$np_feat_old:}${np_feat_env#*=}"
            np_feat_pair=$np_feat_joined
          fi
          np_feat_kept="$np_feat_kept$np_feat_pair
"
        done <<NP_FEAT_PAIRS
$np_feat_envs
NP_FEAT_PAIRS
        ;;
    esac
    if [ -n "$np_feat_joined" ]; then
      np_feat_envs=$np_feat_kept
      np_feat_log "$np_feat_key adds to ${np_feat_env%%=*}, now $np_feat_joined"
      continue
    fi
    # Kept in reverse since they get prepended to open args (which flips the order)
    np_feat_envs="$np_feat_env
$np_feat_envs"
    np_feat_log "$np_feat_key sets $np_feat_env"
  done <<NP_FEAT_ENV
$(np_conf_values "$np_conf_feat_table" "$np_feat_key" env)
NP_FEAT_ENV

  np_feat_pl=$(np_conf_values "$np_conf_feat_table" "$np_feat_key" patch)
  if [ -n "$np_feat_pl" ]; then
    while IFS= read -r np_feat_p; do
      [ -n "$np_feat_p" ] && np_feat_patches="${np_feat_patches:+$np_feat_patches;}$np_feat_key:$np_feat_p"
    done <<NP_FEAT_PATCH
$np_feat_pl
NP_FEAT_PATCH
    np_feat_log "$np_feat_key asks for $(printf '%s\n' "$np_feat_pl" | grep -c .) patch(es)"
  fi
done <<NP_FEAT_LIST
$np_feat_list
NP_FEAT_LIST

# Only a game launch carries the game's plugin switches.
if [ "${verb-}" = waitforexitandrun ]; then
  np_feat_unstage system32
  np_feat_unstage syswow64
  [ -z "$np_cache_dir" ] || np_cache_sweep
fi

np_plugin_host="$np_support/plugin-host.dylib"
if [ -n "$np_feat_patches" ] || [ -n "$np_feat_windlls" ]; then
  if [ -f "$np_plugin_host" ]; then
    np_feat_dylibs="$np_plugin_host${np_feat_dylibs:+:$np_feat_dylibs}"
    [ -z "$np_feat_patches" ] || np_feat_envs="NOTPROTON_PLUGIN_PATCHES=$np_feat_patches
$np_feat_envs"
    [ -z "$np_feat_windlls" ] || np_feat_envs="NOTPROTON_PLUGIN_DLLS=$np_feat_windlls
$np_feat_envs"
  else
    np_feat_log "plugin patches and Windows DLLs are skipped as $np_plugin_host is missing"
  fi
fi
# FEX's wine drops DYLD_INSERT_LIBRARIES, so the patched ntdll loads the plugin dylibs instead
if [ "${wine_unix##*/}" != x86_64-unix ]; then
  np_fex_libs="$np_feat_dylibs"
  np_fex_overlay=""
  # Non-Steam games don't load lsteamclient
  if [ "${NOTPROTON_FEX_OVERLAY-}" = 1 ] && [ -n "${STEAM_DYLD_INSERT_LIBRARIES-}" ] && shortcut_game_id "${SteamGameId-}"; then
    np_fex_overlay="$STEAM_DYLD_INSERT_LIBRARIES"
    np_fex_libs="$np_fex_overlay${np_fex_libs:+:$np_fex_libs}"
    [ ! -f "$np_support/overlay-shim.dylib" ] || np_fex_libs="$np_support/overlay-shim.dylib:$np_fex_libs"
  fi
  if [ -n "$np_fex_libs" ] && [ -f "${prefix_steam-}/npload.so" ]; then
    np_feat_envs="NOTPROTON_PLUGIN_LIBS=$np_fex_libs
$np_feat_envs"
  else
    [ -z "$np_feat_dylibs" ] || np_feat_log "plugin dylibs, patches and Windows DLLs are not loaded, the plugin loader isn't staged"
    [ -z "$np_fex_overlay" ] || np_feat_log "no overlay for this shortcut, the plugin loader isn't staged"
  fi
  np_feat_dylibs=""
fi

np_hook_target="$1"
[ -z "$np_postexit" ] || np_postexit_due=1
if [ -n "$np_prelaunch" ]; then
  printf '%s\n' "$np_prelaunch" | while IFS= read -r np_hook; do
    [ -n "$np_hook" ] || continue
    if "$np_hook" prelaunch "$np_hook_target" < /dev/null >> "$log" 2>&1; then
      echo "=== prelaunch $np_hook done ===" >> "$log" 2>&1 || true
    else
      echo "=== prelaunch $np_hook failed (status $?) ===" >> "$log" 2>&1 || true
    fi
  done
fi

# If the launcher exits before the game, Steam thinks the game quit and kills it.
if [ -n "$np_feat_launcher" ]; then
  set -- "$np_feat_launcher" "$@"
  printf '=== launching through a plugin launcher: %s ===\n' "$*" >> "$log" 2>&1 || true
fi

game_cwd="$(pwd)"
if [ -n "$STEAM_DYLD_INSERT_LIBRARIES" ]; then
  echo "=== overlay injected from $STEAM_DYLD_INSERT_LIBRARIES ===" >> "$log" 2>&1 || true
else
  echo "=== client staged no overlay renderer, overlay disabled ===" >> "$log" 2>&1 || true
fi
# Anything this script does not know by name. A launch option NOTPROTON_ENV_FOO=bar gives
# the game FOO=bar, which is the only per-game way to set one, and Wine and the graphics
# layers take far more than the prefixes above.
np_env_passed=$(env | LC_ALL=C sed -nE 's/^NOTPROTON_ENV_([A-Za-z_][A-Za-z0-9_]*)=.*/\1/p' \
  | LC_ALL=C sort)
np_env_names=""
for name in $np_env_passed; do
  # A row hidden under this tool can't be switched off, so its value stays out too.
  if np_conf_has "$np_conf_feat_table" "NOTPROTON_ENV_$name" && ! np_feat_for_tool "NOTPROTON_ENV_$name"; then
    echo "=== NOTPROTON_ENV_$name is not for $np_tool_name, ignored ===" >> "$log" 2>&1 || true
    continue
  fi
  if np_env_reserved "$name"; then
    echo "=== NOTPROTON_ENV_$name would replace a setting this launch sets itself, ignored ===" \
      >> "$log" 2>&1 || true
    continue
  fi
  np_env_names="$np_env_names $name"
  echo "=== NOTPROTON_ENV_$name sets $name ===" >> "$log" 2>&1 || true
done
for launched_app in "$loader_app" ${game_runner:+"$game_app"}; do
  registered="$loader_root/.launchservices-registered"
  [ "$launched_app" = "$loader_app" ] || registered="$game_runner/.launchservices-registered"
  if [ ! -f "$registered" ] || [ "$launched_app/Contents/Info.plist" -nt "$registered" ]; then
    if [ -x "$lsregister" ] && "$lsregister" -f "$launched_app" >> "$log" 2>&1; then
      touch "$registered" 2>/dev/null || true
    fi
  fi
done
game_mode_app=${game_runner:+$game_app}
game_mode_app=${game_mode_app:-$loader_app}
game_mode_off="$loader_root/.game-mode-off"
if [ "${NOTPROTON_GAME_MODE-}" = 0 ]; then
  if np_game_mode "$game_mode_app" off >> "$log" 2>&1; then
    grep -qxF "$game_mode_app" "$game_mode_off" 2> /dev/null || printf '%s\n' "$game_mode_app" >> "$game_mode_off"
    echo "game mode turned off by NOTPROTON_GAME_MODE" >> "$log" 2>&1 || true
  else
    echo "game mode could not be turned off" >> "$log" 2>&1 || true
  fi
elif [ -s "$game_mode_off" ]; then
  game_mode_kept=""
  while IFS= read -r b; do
    [ -n "$b" ] || continue
    if [ ! -d "$b" ]; then
      game_mode_kept="$game_mode_kept$b
"
    elif np_game_mode "$b" on >> "$log" 2>&1; then
      echo "game mode turned back on" >> "$log" 2>&1 || true
    else
      echo "game mode could not be turned back on" >> "$log" 2>&1 || true
      game_mode_kept="$game_mode_kept$b
"
    fi
  done < "$game_mode_off"
  if [ -n "$game_mode_kept" ]; then
    printf '%s' "$game_mode_kept" > "$game_mode_off"
  else
    rm -f "$game_mode_off"
  fi
fi
trap 'np_postexit_run "$?"' EXIT
if [ -n "$game_runner" ]; then
  shim="$HOME/Library/Application Support/notproton/overlay-shim.dylib"
  inserts="$STEAM_DYLD_INSERT_LIBRARIES"
  if [ -n "$STEAM_DYLD_INSERT_LIBRARIES" ] && [ -f "$shim" ]; then
    export NOTPROTON_OVERLAY_SHIM="$shim"
    inserts="$shim:$inserts"
  fi
  # FEX's wine ignores DYLD_INSERT_LIBRARIES, lsteamclient loads the overlay there
  if [ "${wine_unix##*/}" = x86_64-unix ]; then
    [ -z "$np_feat_dylibs" ] || inserts="${inserts:+$inserts:}$np_feat_dylibs"
  else
    inserts=""
  fi
  np_started=$(date +%s)
  np_terminated=0
  (unset WINEDLLPATH WINELOADER
   set -- "$game_app/Contents/MacOS/wine" "$shim_exe" "$@"
   [ -z "$user_dllpath" ] || set -- "WINEDLLPATH=$user_dllpath" "$@"
   while IFS= read -r np_feat_pair; do
     [ -z "$np_feat_pair" ] || set -- "$np_feat_pair" "$@"
   done <<NP_FEAT_PAIRS
$np_feat_envs
NP_FEAT_PAIRS
   for name in $np_env_names; do
     eval "value=\$NOTPROTON_ENV_$name"
     set -- "$name=$value" "$@"
   done
   [ -z "$inserts" ] || set -- "DYLD_INSERT_LIBRARIES=$inserts" "$@"
   [ -z "$np_4k" ] || set -- NOTPROTON_4K_PAGES=1 "$@"
   if [ -x "$ownlaunch" ]; then unset DYLD_INSERT_LIBRARIES; exec "$ownlaunch" "$@"; fi
   # Can't use env here, it drops DYLD_INSERT_LIBRARIES
   while [ "${1#/}" = "$1" ]; do export "${1?}"; shift; done
   exec "$@") \
    > "$loader_root/notproton-wine.log" 2>&1 &
else
  set -- --args "$shim_exe" "$@"
  # Prepended first so they end up last among the --env args since open keeps the last of a repeated name.
  while IFS= read -r np_feat_env; do
    [ -n "$np_feat_env" ] && set -- --env "$np_feat_env" "$@"
  done <<NP_FEAT_ENVS
$np_feat_envs
NP_FEAT_ENVS
  for name in $np_env_names; do
    eval "value=\$NOTPROTON_ENV_$name"
    set -- --env "$name=$value" "$@"
  done
  for name in $(env | LC_ALL=C sed -nE 's/^(CX_APPLEGPTK_LIBD3DSHARED_PATH|Steam[A-Za-z0-9]*|(CX_GRAPHICS|CX_X86_EMULATOR|D3DM_|DXMT_|DXVK_|FEX_|MTL_|ROSETTA_)[A-Z0-9_]*)=.*/\1/p'); do
    eval "value=\$$name"
    # shellcheck disable=SC2154 # eval assigns value on the line above
    set -- --env "$name=$value" "$@"
  done
  set -- \
    --env CX_ROOT="$CX_ROOT" \
    --env CX_HOME="$CX_HOME" \
    --env WINESERVER="$WINESERVER" \
    --env WINEDLLPATH="$WINEDLLPATH" \
    --env WINEDLLOVERRIDES="$WINEDLLOVERRIDES" \
    --env WINEMSYNC="$WINEMSYNC" \
    --env WINEPREFIX="$WINEPREFIX" \
    --env WINEDEBUG="$WINEDEBUG" \
    --env PATH="$PATH" \
    --env STEAM_COMPAT_DATA_PATH="$STEAM_COMPAT_DATA_PATH" \
    --env STEAM_COMPAT_INSTALL_PATH="$STEAM_COMPAT_INSTALL_PATH" \
    --env STEAM_COMPAT_CLIENT_INSTALL_PATH="$STEAM_COMPAT_CLIENT_INSTALL_PATH" \
    --env STEAM_COMPAT_APP_ID="$STEAM_COMPAT_APP_ID" \
    --env STEAM_DYLD_INSERT_LIBRARIES="$STEAM_DYLD_INSERT_LIBRARIES" \
    --env NOTPROTON_FEATURE_DYLIBS="$np_feat_dylibs" \
    --env NOTPROTON_GAME_CWD="$game_cwd" "$@"
  np_started=$(date +%s)
  np_terminated=0
  open -n -W -a "$loader_app" "$@" >> "$log" 2>&1 &
fi
open_pid=$!
/usr/bin/caffeinate -d -i -w "$open_pid" >> "$log" 2>&1 &
status=0
wait "$open_pid" || status=$?
echo "=== game exited status=$status, killing wine prefix ===" >> "$log" 2>&1 || true
kill_wine_prefix
np_postexit_run "$status"
[ -z "$STEAM_COMPAT_DATA_PATH" ] \
  || record_session "$loader_root/notproton-wine.log" "$(($(date +%s) - np_started))" "$np_terminated"
echo "=== wine prefix killed, session ending ===" >> "$log" 2>&1 || true
exit $status
