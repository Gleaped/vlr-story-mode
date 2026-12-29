# VLR Story Mode

Tools for playing *Zero Escape: Virtue's Last Reward* (Steam, The Nonary Games) without distractions.

**Status:** the launcher, latest-save option, text speed slider, guide panel and one-button puzzle solve have been tried in the Steam version with keyboard and mouse. So have the character shading and scene light, sharper textures, larger backgrounds, the lip fix, map skipping, automatic fast-forward and HDR through Special K. Controllers, streaming, most puzzles and restoring a save have only been tested in a stand-in game.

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
- **Guide panel.** Hold **Ctrl+G** or **L3+R3** for 5 seconds. In an escape room it explains how to solve the room, one step at a time or all at once, with diagrams and the safe codes for your save. It covers all 16 rooms and leaves the story out of it.
- **One-button solve.** With a puzzle open on screen, the panel offers **Solve this puzzle**. Puzzles with two answers let you pick the exit or the file. It solves only the open puzzle: you still find and use items yourself, and votes and story choices are never touched.
- **Text speed.** A slider in the panel, from 10% to 1000% of the game's speed, or instant.
- **Better picture.** Lights the characters per pixel from their real shape, with warm shadows on skin, and keeps textures and painted backgrounds crisp. The light comes from the brighter side of the scene behind them and shadows take on a little of its colour (`SceneLight`). **Rounder characters** curves the corners of hands, heads, hair and clothes; edges meant to be sharp stay sharp. Robots, pipes, bottles and other round things in rooms get the same. Walls and floors get fine grain (`SurfaceDetail`) and soft shade where surfaces meet (`ContactShadows`). The game's files, outfits and artwork are not changed. **F9** or the panel switches it on and off so you can compare. Needs OpenGL in the original launcher's video settings. Shading, sharpness and HDR highlights can be adjusted in the panel.
- **Larger textures, made by you.** If a `Textures` folder with packs sits next to the plugin, the game shows those instead: painted backgrounds at twice the size (`tools/upscale.py`), and everything on rooms, characters and puzzle screens at four times (`tools/upscale_models.py`). Both make them from your own game and explain how. Shrunk back, each matches the original, so colours and lettering stay put. None are included here, because they are the game's artwork.
- **HDR and ReShade.** Set `SpecialK=` to the path of Special K's `SKIF.exe` and the launcher starts it with the game, which gives HDR. In HDR, lamps, screens and glowing eyes then keep the full brightness while plain white such as text steps back a little (`Highlights`). Without Special K it can load ReShade itself (`ReShadeDll=`). **F11** switches ReShade's effects.
- **Save backups.** Copies your VLR saves to `%LOCALAPPDATA%\VLRLauncher\save-backups` at launch and when you quit, if they have changed. Backups are never deleted. Pick one under **Restore a save backup** in the panel and it is put back at the next launch, after backing up the current saves.
- **Less waiting.** Map walks are cut to a glimpse of where you are going (`SkipMapWalks`). **Fast-forward seen scenes** starts the game's own fast-forward by itself wherever the game allows it; it stops at choices and at the first line you haven't seen. It is off until you turn it on.
- **Lip fix.** In the Steam version, everybody's mouth goes back to a neutral shape after a line, so Clover smiles through bad news. The fix returns it to the expression of the scene. The panel's **Mouths between lines** switches between the two while you play (`FixLips`).

### Using the panel

| | Controller | Keyboard |
|---|---|---|
| Choose an item | D-pad or left stick | Ctrl + Up/Down |
| Change a value | D-pad left/right | Ctrl + Left/Right |
| Select | A (Cross) | Ctrl + Enter |
| Scroll | Right stick | Mouse wheel |
| Close | B (Circle), or tap L3+R3 | Tap Ctrl+G |

While the panel is open, controllers work only the panel; once it closes and you let go of the buttons, they work only the game. With keyboard and mouse you can keep playing with the guide showing. The mouse works too. Keys, hold time and everything else can be changed in `VLRLauncher.ini`.

### Streaming to another device

The panel is an ordinary window over a borderless game, so hosts that capture the whole display (Sunshine, Apollo, Vibepollo) should include it. The game window is sized to the display at launch, so start the game from the stream if the host changes the resolution. Virtual Xbox and DualShock 4 controllers are both supported, and the panel reads controllers directly because Steam's official layout for this game leaves out L3 and R3. Steam also hides controllers from programs it starts, so a second copy of the launcher, started by the desktop, does the reading. **Guide size** makes the text larger on small screens. This hasn't been confirmed on a real stream yet.

Logs are in `%LOCALAPPDATA%\VLRLauncher`. If something goes wrong in the game, `UsePlugin=0` turns off everything except the launcher and backups.

To uninstall, clear the launch options and delete the folder.

## Building

Needs `gcc-mingw-w64-i686` and `make`. Run `make`; the result is in `build/`. The guide's text is in `launcher/guide.txt`.

## Credits

- [VLR.Fixes](https://github.com/Murugo/VLR.Fixes) by Murugo (MIT, [license](third_party/VLR.Fixes-LICENSE.md)), for how to reach the game's Lua functions and for the lip fix.
- [MinHook](https://github.com/TsudaKageyu/minhook) by Tsuda Kageyu, included under its own license.

This project contains no game files.
