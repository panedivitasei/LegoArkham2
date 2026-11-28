# LegoArkham2

An Arkham-style gameplay mod for the Steam release of LEGO Batman 2: DC Super Heroes.

![Glide](docs/gliding.png)

![Grapple](docs/grappling.png)

## Compatibility
This mod is only compatible with the below Steam version of Lego Batman 2: DC Super Heroes 
| Executable | File version | Steam build |
|---|---|---|
| LEGOBatman2.exe | 1.0.0.412210 | 19482212 |

The mod should work with either an extracted or unextracted game.

## Features

- Third person camera
- Borderless windowed mode
- Arkham-style keyboard and mouse controls
- Mouse hook for batarang reticle
- Skippable cutscenes
- Arkham-style gliding for Batman, Robin and Batgirl
- Grapple onto the top edge of most structures
- Set characters can climb any wall or ceiling
- Flash can now run on most surfaces, including walls
- Sensitivity settings in options
- Green Lantern's grapple appears as a construct
- And much more
  
Most features can be configured via `plugins\LegoArkham2.ini`.

## Install

Copy the contents of the release into the game folder (`steamapps\common\LEGO Batman 2`).

`dinput8.dll` is [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader), which loads `plugins\LegoArkham2.asi` and any other `.asi` mods in that folder.

Updating from 0.1.4 or older: delete the old `LegoArkham2.ini`, `LegoArkham2_controls.ini` and `anim` folder next to the exe, or move them into `plugins` to keep your settings.

## Build

Requires 32-bit MSVC and CMake 3.20 or newer.

```
cmake -S . -B build -A Win32
cmake --build build --config Release
```
The build makes `LegoArkham2.asi`.

