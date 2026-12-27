# VLR Story Mode

Tools for playing *Zero Escape: Virtue's Last Reward* (Steam, The Nonary Games) without distractions.

**Status:** the launcher works with the Steam version. The guide panel, latest-save option and text speed slider work in a stand-in game but still need confirming in the real one. Written puzzle steps and visual upgrades are planned.

## Setup

1. Put `VLRLauncher.exe`, `VLRLauncher.ini` and `VLRStoryMode.dll` together in any folder.
2. In Steam, open the game's **Properties > General > Launch Options** and enter:

   ```
   "C:\path\to\VLRLauncher.exe" %command%
   ```

3. Press Play. Hold **Shift** while pressing Play to get the original selector, for example to play 999 or change video settings.

No game files are replaced. The launcher loads the plugin into the running game.

## Features

- **Straight into the game.** Skips the 999/VLR selection window and uses the video settings saved by the original launcher.
- **Latest save.** Opens the save you wrote last (English version only). Turn it off in the panel or with `LoadLatestSave=0`.
- **Guide panel.** Hold **Ctrl+G** or **L3+R3** for 5 seconds. In an escape room it shows the safe codes for your save, one step at a time or all at once. Tap the same keys to close it.
- **Text speed.** A slider in the panel, from 10% to 1000% of the game's speed, or instant.
- **Save backups.** Copies your VLR saves to `%LOCALAPPDATA%\VLRLauncher\save-backups` when they have changed. Backups are never deleted.

With the panel open, Ctrl+Left/Right or L3/R3 changes the step, and Ctrl+Up/Down or the right stick changes the text speed. The mouse works too. Keys, hold time and everything else can be changed in `VLRLauncher.ini`.

Logs are in `%LOCALAPPDATA%\VLRLauncher`. If something goes wrong in the game, `UsePlugin=0` turns off everything except the launcher and backups.

To uninstall, clear the launch options and delete the folder.

## Building

Needs `gcc-mingw-w64-i686` and `make`. Run `make`; the result is in `build/`.

## Credits

- [VLR.Fixes](https://github.com/Murugo/VLR.Fixes) by Murugo (MIT), for how to reach the game's Lua functions.
- [MinHook](https://github.com/TsudaKageyu/minhook) by Tsuda Kageyu, included under its own license.

This project contains no game files.
