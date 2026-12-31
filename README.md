# NotProton

NotProton enables the Steam Play experience from Linux Steam in the macOS Steam client.

This is done by forcibly enabling the Steam Play functionality in macOS Steam (which is
present and inert) as well as by porting some components of Valve's Proton to macOS.

This tool is intended to be used with the stable Steam Client as well as the beta Steam Client paired with **CrossOver 26.3 or CrossOver [Preview](https://www.codeweavers.com/preview)**.

Supporting CrossOver is a design goal of this project. Support for alternatives to CrossOver itself is not planned.

Both the ARM64 and the Intel versions of CrossOver are supported. I recommend installing the ARM64 version of CrossOver Preview, as it includes everything the Intel version comes with _and_ the ARM64 version of CrossOver in one app.

Each game gets one Dock icon. Its launcher can show the icon until the game window opens. Wine helpers stay out of the Dock and Command-Tab. To use Wine's usual behavior for one game, enter `NOTPROTON_SINGLE_GAME_ICON=0 %command%` in **Properties → General → Launch Options**.

I also recommend going into Steam Settings - Compatibility and selecting the ARM64 variant of CrossOver Preview as your default compatibility tool. You can select Intel/Rosetta on a per game basis by right clicking a game in Steam, going into Properties - Compatibility and selecting Rosetta there.

If a game has a native macOS version as well as a Windows one, Steam will download the macOS version. To override this behavior, right click on the game, select Properties, select Compatibility. Enable 'Force the use of a specific Steam Play compatibility tool'. Select whichever version of CrossOver you want to do use. That will make Steam download the Windows version. Unchecking the 'Force the use...' box or selecting 'No Compatibility Tool' in the drop down list will revert to the macOS version of the game, with the specifics there varying based on your Steam version.

**Full screen on macOS**

In Steam, open the game's **Properties → Compatibility → Display**. **Use macOS Full Screen** is on by default. Full-screen and borderless games open in their own Space. To set defaults for a CrossOver version, go to **Steam → Settings → Compatibility**.

**Invade Notch** is on by default when **Use macOS Full Screen** is enabled. On MacBooks with a notch, the game extends to both sides of the camera. If the camera covers an important part of the interface, turn **Invade Notch** off and relaunch the game to fit the picture below the camera. You can change this for an individual game or as a compatibility tool default.

**Full Screen Resolution** sets the Windows desktop size for the next launch without changing your Mac's display settings.

- **Automatic** uses the desktop resolution, or the largest size when **High Resolution** is on.
- **Maximum** follows the largest size on the main display.
- Pick a specific size to keep it across launches. Sizes appear once each, widest first and then tallest first. **(Default)** marks the macOS default. If a saved size is unavailable, the game uses the desktop resolution until that size returns. Wine may adjust a size slightly for scaling.

You can also enter `NOTPROTON_FULLSCREEN_RESOLUTION=max %command%` in **Launch Options**. Replace `max` with `auto` or a listed size such as `3456x2234`. Use `NOTPROTON_GAME_SPACE=0 %command%` to opt out for one game, or `1` to override a disabled default.

**Valve Anti-Cheat is not supported.** Proton itself does not support VAC in Valve titles; Valve ships native Linux ports instead. VAC titles will launch in Insecure Mode and will not allow matchmaking. 

**This project now has a brew cask.** For brew users, you can install via ``brew install --cask notprotonnot/notproton/notproton``

Please read NOTICE for license information.

Please open issue reports with any issues, but issue reports must be human written. You can include any AI-driven diagnostics you may have done, but the actual issue report itself **must** be human written. PRs are welcome and encouraged.

There are many people who worked on similar ideas, similar projects. I did not base NotProton on their work, but I still want to 
give thanks to the people who came before me:

[Nat Brown](https://github.com/natbro) made [Kaon](https://github.com/natbro/kaon), which is similar in goals to NotProton.

mont127's [Neutron](https://github.com/mont127/Neutron) is also a similar idea, but implemented differently. 

[Gio](https://github.com/giodotblue) was working enabling Steam Play inside of Steam on macOS prior to the release of NotProton itself. 
I would have done things differently had I been aware of that. 

Thanks to everyone who has positively contributed to macOS gaming. 

Developer Notes:

As far as the source structure goes, the macOS app itself is located in the ```app``` folder. The core logic is in ```dylib```.
```lsteamclient``` is a macOS port of Valve's lsteamclient. ```steam-shim```is a port of Valve's
steam-helper from Proton 9.0. ntdll-patch patches the copy of CrossOver that the app
makes/places in the ```~/Library/Application Support/notproton/runners/``` folder so that
lsteamclient is loaded.

Work-In-Progress documentation for the plugin system is over at the Wiki. Example plugins are in ```examples```.
