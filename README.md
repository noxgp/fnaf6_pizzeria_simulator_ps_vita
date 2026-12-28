# FNaF 6: Pizzeria Simulator for PS Vita

An unofficial PS Vita port of **Freddy Fazbear's Pizzeria Simulator** (Android version 1.0.6).

It is not an emulator or a transpiler. It is a Clickteam Fusion runtime written from scratch in C++ (the same engine as the FNaF 2, FNaF 3 and Sister Location Vita ports). It loads the original game data from the Android APK and runs the game's events, animations, movements and collisions the way the official runtime does. Rendering uses SDL2 on the Vita GPU, and audio goes through a custom mixer.

**This repository contains no game files.** You need your own legally obtained copy of the Pizzeria Simulator Android APK.

## Features

- The whole game is there: the 8-bit intro, the management days (catalog and blueprint mode), the night shifts, salvage, the arcade minigames, the endings and the extras
- The original 16:9 picture at the Vita's resolution, with the panorama effect in the office
- Touch controls, plus full button controls on every screen
- Saves to `ux0:data/fnafps/`

## Controls

The game is played on the touch screen, like on Android. On top of that:

| Button | Action |
|---|---|
| D-pad (left stick in menus) | Choose a button; the chosen one has a yellow frame |
| ✕ | Press the chosen button, continue, or the arcade action button |
| ○ | Back / close the window |
| Left stick | Arcade joystick; look around the pizzeria; turn left / right in the office |
| □ / △ | Office: computer / fan on and off |
| Salvage room | Down: pick up the checklist (D-pad + ✕ tick a box, ○ puts it away); △ plays the next audio prompt; ✕ fires the taser |
| Select | Office: mute the voice |
| R1 + right stick | Move a cursor, R1 or ✕ taps where it points |
| Start | Skip / leave, where the game allows it |

## Installation

You need a Vita with HENkaku/Ensō and VitaShell. You also need a PC with Python 3.8+ and ffmpeg.

1. **Get the APK.** Use the Pizzeria Simulator Android APK version 1.0.6 from your own purchase.
2. **Build the game data on your PC.**
   ```
   pip install numpy pillow lz4
   python tools/build_data.py fnafps.apk
   ```
   This creates `fnafps_data/game/` (about 100 MB) and takes a minute or two. `ffmpeg` must be on your PATH.
3. **Copy the data to the Vita.** Copy the `game` folder to `ux0:data/fnafps/`, so you end up with `ux0:data/fnafps/game/game.ccn`.
4. **Install the VPK.** Install `FNaFPS_Vita.vpk` from the [Releases](../../releases) page with VitaShell.

If the game says *"Game data not found"*, check the folder path from step 3.

**Optional: a single VPK.** If you'd rather install one file instead of copying a folder, run:
```
python tools/build_data.py fnafps.apk --vpk FNaFPS_Vita.vpk
```
This also writes `fnafps_data/FNaFPS_Vita_full.vpk` with the data inside. Keep it for yourself. Don't share it, because it contains the game's files.

## Known limitations

- **No in-app purchases.** The Mogul Kit can't be bought, so the Unlocks screen says the network is unavailable. Everything else works without it.
- **No vibration**, because the Vita has no rumble motor.
- **Fonts are substituted.** The game's own fonts aren't in the APK, so text uses DejaVu Sans.
- **Early build.** Not every day, night and minigame has been played through yet. Please report what breaks.

## Building from source

There are two targets. The **Vita build** needs [VitaSDK](https://vitasdk.org) and SDL2 for Vita with `patches/sdl2-vita-rgba4444.patch` applied (adds RGBA4444 textures, which halve texture memory). The **PC build** is a Linux SDL2 build used for testing and debugging.

```
make -f Makefile.vita        # build/fnafps.vpk: engine + fonts, no game data
make                         # ./fnafps: Linux test build (FNAF_DATA=fnafps_data/game/)
```

`make -f Makefile.vita DATA=fnafps_data/game` builds an all-in-one VPK for personal use.

The Linux build also runs headless for automated tests: `FNAF_HEADLESS=1 FNAF_SCRIPT=script.txt FNAF_RUNMS=30000 ./fnafps`. `FNAF_FRAME=n` starts at frame `n`.

### Source layout

| Path | Contents |
|---|---|
| `src/ccn.cpp` | .ccn loader: frames, objects, events, image pack, sounds |
| `src/run.cpp` | Frames, objects, animations, movements, drawing, global objects |
| `src/run_ev.cpp` | Event engine: conditions, actions, expressions, object selection, fastloops |
| `src/ext.cpp` | Extensions: Kyso, Perspective, Ini, MultipleTouch, Layer, Move Safely 2 and others |
| `src/plat_sdl.cpp` | SDL2 backend: rendering, input mapping, audio mixer, fonts (Vita and Linux) |
| `patches/` | SDL2 Vita renderer patch for RGBA4444 textures |
| `tools/build_data.py` | APK → Vita data: scaled, LZ4-compressed RGBA4444/RGB565 texture pack, OGG audio |
| `tools/dev/` | Analysis scripts: `evdump.py` dumps a frame's events in readable form |

### Third-party code

| Library | Used for | License |
|---|---|---|
| SDL2 | Rendering, input, audio output | zlib |
| stb_truetype, stb_vorbis, stb_image_write | Fonts, OGG audio, screenshots | Public domain / MIT |
| LZ4 | Texture pack compression | BSD 2-Clause, see `third/lz4/LICENSE` |
| DejaVu Sans | Font | Free license, see `third/dejavu/LICENSE` |

## Credits

- Port by **Nox**.
- *Freddy Fazbear's Pizzeria Simulator* © Scott Cawthon. This is a non-commercial fan project, not affiliated with or endorsed by Scott Cawthon or Clickteam. Please buy the game.
