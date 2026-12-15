# Launch a native port from Steam

1. Install the Windows game in Steam and set up its macOS port using the port author's instructions.
2. Copy [40-ultrakill.conf](40-ultrakill.conf) into `~/Library/Application Support/notproton/plugins/`. Edit `native_port` if your app or launcher lives elsewhere. Use a plain path, without quotes.
3. Quit Steam completely and restart it with NotProton. Open the game's **Properties > Compatibility**, enable the option to force a tool if Steam shows it, and select the port by its label. Click **Play**.

Steam keeps the Windows depot. You choose the port separately for each game. It never appears in Steam's global defaults. To switch back, choose your previous tool before deleting the plugin and restarting Steam.

The ULTRAKILL example starts `ULTRAKILL.app` in the game folder. Its launcher manages the profile and selects Metal. NotProton passes your Steam launch options through unchanged.

## Write a plugin

Give each section a unique `[NOTPROTON_...]` ID using uppercase letters, digits or underscores after the prefix. A suffix of 44 characters or fewer fits every AppID. Keep it stable so Steam remembers your selection.

| Field | What to put in it |
| --- | --- |
| `label` | The name in Steam's picker, up to 95 bytes. |
| `apps` | Optional. Limit the port to these Steam AppIDs, one per line. |
| `present` | Optional. Offer the port when a file in the install folder matches any listed pattern, such as `*/gameinfo.txt`. |
| `native_port` | A macOS app bundle or executable. Relative paths follow the Steam install folder when you move a game. Absolute paths and paths starting with `~/` also work. |
| `hide_launch` | Optional. Hide one Steam launch choice by its exact description. Repeat for each choice. |
| `pass_paths` | Optional. Give the filename of an existing file in the game folder. The port receives its full path and the game folder as two arguments before Steam's arguments. |

Omit `apps` and `present` to offer a shared launcher for every Windows game. If you specify both, the game must match both. NotProton checks installed files at Steam startup, so restart Steam after installing a new matching game. The port handles all Windows executable names for the selected game. NotProton skips Steam's `_CommonRedist` and `legacycompat` folders.

For mods that share a base game, select the port on the base game once. Steam's `-game` argument tells the launcher which mod to start. The launcher receives the base AppID and retains the mod's Steam game ID.

`hide_launch` affects Play and the preferred launch option in Properties while this port is selected. NotProton ignores names that Steam doesn't list. If filtering leaves one choice, Play starts it automatically. If it would hide every choice, Steam keeps the original list. NotProton forwards all arguments from the selected choice and your Steam launch options.

NotProton runs the target in the game folder. Use a port's own launcher for extra setup. Only install plugins you trust, since they choose which program Steam starts.

If Play returns immediately, check `~/Library/Application Support/notproton/notproton-native.log` for a missing target or a mismatched AppID. Update the path if you moved a separately installed app.
