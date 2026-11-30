#!/bin/sh
# notproton native compatibility tool shim
# macOS to macOS: no Wine, no prefix, no bridge. The panel resolves a plugin's dylib when its
# row is switched on, so the whole job here is applying what the launch options carry.
#
# A launch option cannot set DYLD_INSERT_LIBRARIES for a native game: Steam hands the game its
# own overlay insert and the option would replace that list rather than extend it. So the
# plugin dylibs arrive under NOTPROTON_PLUGIN_LIBS, the overlay under
# STEAM_DYLD_INSERT_LIBRARIES, and this is the one place both are in hand at once.
#
# SIP scrubs DYLD_* on exec of a protected interpreter, which is why an inherited insert never
# survives a tool's run script. One this script sets itself and hands to the game does.
np_log="$HOME/Library/Application Support/notproton/notproton-native.log"
# The shell reports a failed redirect itself, so a missing support directory would put an error
# in Steam's log on every launch.
[ -d "${np_log%/*}" ] || np_log=/dev/null

np_inserts=${STEAM_DYLD_INSERT_LIBRARIES-}
if [ -n "${NOTPROTON_PLUGIN_LIBS-}" ]; then
  np_inserts="${np_inserts:+$np_inserts:}$NOTPROTON_PLUGIN_LIBS"
fi

{
  echo "=== $(date): native launch of ${STEAM_COMPAT_APP_ID:-unknown} ==="
  echo "overlay: ${STEAM_DYLD_INSERT_LIBRARIES:-none}"
  echo "plugins: ${NOTPROTON_PLUGIN_LIBS:-none}"
} >> "$np_log" 2>&1 || true

# Steam passes the verb from the manifest's commandline ahead of the game's own command.
case ${1-} in
  run|waitforexitandrun) shift ;;
esac

# Both names, because the game's command may be a script. A Valve launch script restores the
# insert itself -- "if STEAM_DYLD_INSERT_LIBRARIES is set and DYLD_INSERT_LIBRARIES is not" --
# and bash scrubs DYLD_* on the way in, so it would restore the overlay alone and drop the
# plugins. STEAM_ is not DYLD_ and survives that exec, so the list goes under both and whichever
# one the game reaches is the joined one.
if [ -n "$np_inserts" ]; then
  export DYLD_INSERT_LIBRARIES="$np_inserts"
  export STEAM_DYLD_INSERT_LIBRARIES="$np_inserts"
fi
# A developer may point Steam at the bundle instead of the executable inside it. A bundle cannot
# be exec'd, so it has to go through open(1), and LaunchServices drops DYLD_* however it arrives
# -- from this environment or from --env -- for everything except the app's own Mach-O. Measured:
# an ordinary variable reaches the app without --env, DYLD_INSERT_LIBRARIES reaches it only with
# one, and --args has to come last because open hands the app everything after it.
case ${1-} in
  *.app | *.app/)
    if [ -d "$1" ]; then
      np_app=$1
      shift
      if [ -n "$np_inserts" ]; then
        set -- -n -W --env "DYLD_INSERT_LIBRARIES=$np_inserts" -a "$np_app" --args "$@"
      else
        set -- -n -W -a "$np_app" --args "$@"
      fi
      unset np_log np_inserts np_app
      exec open "$@"
    fi
    ;;
esac

unset np_log np_inserts
exec "$@"
