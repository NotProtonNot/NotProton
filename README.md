# NotProton

NotProton enables the Steam Play experience from Linux Steam in the macOS Steam client.

This is done by forcibly enabling the Steam Play functionality in macOS Steam (which is
present and inert) as well as by porting some components of Valve's Proton to macOS.

This tool is intended to be used with the stable Steam Client as well as the beta Steam Client paired with **CrossOver 26.3 or CrossOver [Preview](https://www.codeweavers.com/preview)**.

Supporting CrossOver is a design goal of this project. Support for alternatives to CrossOver itself is not planned.

Both the ARM64 and the Intel versions of CrossOver are supported. I recommend installing the ARM64 version of CrossOver Preview, as it includes everything the Intel version comes with _and_ the ARM64 version of CrossOver in one app.

I also recommend going into Steam Settings - Compatibility and selecting the ARM64 variant of CrossOver Preview as your default compatibility tool. You can select Intel/Rosetta on a per game basis by right clicking a game in Steam, going into Properties - Compatibility and selecting Rosetta there.

**Launch Options**

Open **Properties → General → Launch Options** for a Steam game or a non-Steam shortcut. Steam saves the game arguments. For games running through NotProton’s CrossOver tools, the variables below them share a per-game `notproton.env` file with **Compatibility**. A value in that file takes priority over the same setting before `%command%`. Changing a setting in Compatibility removes its old inline assignment and leaves the other arguments alone.

Use **Add variable** or **Edit as text** to enter one `KEY=VALUE` per line. Values are literal, so spaces need no quotes. **Disable** temporarily skips the variables. **Clear** removes both arguments and variables, with a brief **Undo clear** option. The **Preset** menu saves and reapplies arguments and variables together across games on this Mac.

If a game has a native macOS version as well as a Windows one, Steam will download the macOS version. To override this behavior, right click on the game, select Properties, select Compatibility. Enable 'Force the use of a specific Steam Play compatibility tool'. Select whichever version of CrossOver you want to do use. That will make Steam download the Windows version. Unchecking the 'Force the use...' box or selecting 'No Compatibility Tool' in the drop down list will revert to the macOS version of the game, with the specifics there varying based on your Steam version.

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
