# VLR Story Mode

Tools for playing *Zero Escape: Virtue's Last Reward* (Steam, The Nonary Games) without distractions.

**Status:** the launcher is built and passes a stand-in test under Wine. It has not been confirmed with the real game yet. The puzzle guide and visual upgrades are planned.

## Launcher

Starts Virtue's Last Reward straight from Steam's Play button, with no 999/VLR selection window. No game files are replaced.

1. Put `VLRLauncher.exe` and `VLRLauncher.ini` in any folder.
2. In Steam, open the game's **Properties > General > Launch Options** and enter:

   ```
   "C:\path\to\VLRLauncher.exe" %command%
   ```

3. Press Play. Hold **Shift** while pressing Play to get the original selector, for example to play 999 or change video settings.

It uses the video settings saved by the original launcher. When your VLR saves have changed, it first copies them to `%LOCALAPPDATA%\VLRLauncher\save-backups`. Backups are never deleted. A log is kept in `%LOCALAPPDATA%\VLRLauncher\launcher.log`.

To uninstall, clear the launch options and delete the folder.

## Building

Needs `gcc-mingw-w64-i686` and `make`. Run `make`; the result is in `build/`.

This project contains no game files.
