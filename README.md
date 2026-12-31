# Mario Kart 64 for the AGSP console

A native ARM version of *Mario Kart 64* (N64, 1996) for the AGSP, an RK3036 retro console (two Cortex-A7 cores at 1.2 GHz, Mali-400 graphics, 32-bit ARM Linux). It is the game's own code compiled for the console, with its own drawing and sound. It is not an emulator.

**Status:** being tested on the console. It goes into the AGSP Game Tool when the tests are done; the tool has no Mario Kart 64 until then.

The console port is on the [`agsp-arm-port`](https://github.com/jjjwelch/Mario-Kart-64-X-AGSP/tree/agsp-arm-port) branch. The default branch is the project it was made from.

## You need your own ROM

The **US v1.0** release, `.z64`, MD5 `3a67d9986f54eb282924fca4cd5f6dff`. No game data is in this repository.

## What it does

* The whole game: Grand Prix, time trials, versus and battle, for one to four players
* 1280x720 in 16:9, with more of the course to see at the sides
* 60 pictures a second with one player (the original has 30), 30 in split screen
* In split screen each player's lap, place and item sit in the middle of their own part of the wide picture
* Cups, records, options and time trial ghosts are saved
* Each course's own echo, as on the N64

## Getting it onto the console

The [AGSP Game Tool](https://github.com/jjjwelch/AGSPGameTool) (Windows) makes the finished game folder from your ROM. Copy it to `Games/Native/` on the SD card and start it from the Native Launcher.

## Controls

| Game | Standard / PlayStation pad | The console's own joystick |
| --- | --- | --- |
| A: accelerate, select | A / Cross | A |
| B: brake, reverse, back | X / Square | B |
| Z: use the item | L2 or R2 | Menu (left bumper) |
| R: hop, drift | R1 | Trigger (right bumper) |
| L: music volume, Option | L1 | |
| C buttons: camera, map | right stick, Y / Triangle, B / Circle | Select + stick |
| Steer | left stick or D-pad | stick |

Player 1 is the first pad that is plugged in or paired; the console's own joystick comes after those. Any button can be moved on the
[AGSP Game Tool](https://github.com/jjjwelch/AGSPGameTool)'s Controls tab, which writes a `buttons.txt` next to the game. Hold **Home** (the PS button) for about a second to leave.

## Settings

`mk64.ini` next to the game: `renderheight` (720), `renderwidth`, `widescreen`, `fps60`, `audioahead`. They are explained in the [README that comes with the game](https://github.com/jjjwelch/Mario-Kart-64-X-AGSP/blob/agsp-arm-port/tools/arm/package/README.txt).

## How it is put together

Nothing of the N64's chips is imitated. The code is in [`Platform/arm`](https://github.com/jjjwelch/Mario-Kart-64-X-AGSP/tree/agsp-arm-port/Platform/arm):

* `gfx_arm.c` turns the game's display lists into one compact description of the picture
* `gpu_draw_arm.c` draws it with OpenGL ES 2 on the second processor core, with small shaders built at the start
* `mk_audio.c` is the N64's sound mixer written for the ARM's NEON unit
* `arm_*.c` is what the console ports share: pads, sound output, saves, settings, logs and the way back to RetroArch

[`tools/arm/test`](https://github.com/jjjwelch/Mario-Kart-64-X-AGSP/tree/agsp-arm-port/tools/arm/test) runs the game on a PC under qemu, with made-up pads and pictures saved to files.

## Building

```
python3 tools/arm/data.py            # once: the game's data, from baserom.us.z64
python3 tools/arm/build.py           # build/arm/mk64.arm
python3 tools/arm/pack.py OUT.zip    # the folder for the console
python3 tools/arm/make_recipe.py ROM OUT    # for the Game Tool: the same without the ROM's data, and where that is in the ROM
```

The compiler is `pip install ziglang`; the static SDL2 all these ports use is built by [`build_sdl.sh`](https://github.com/jjjwelch/Diddy-Kong-Racing-X-AGSP/blob/agsp-arm-port/tools/arm/build_sdl.sh). `dc_data/`, `build/` and the zip hold data from your ROM: they are git-ignored, and not to be shared.

## Where it comes from

[Mario-Kart-64-X](https://github.com/Team-Resurgent/Mario-Kart-64-X) by Team Resurgent, made from jnmartin84's Dreamcast port of the [Mario Kart 64 decompilation](https://github.com/n64decomp/mk64).

The original README, about the Xbox version, is kept as [README.xbox.md](README.xbox.md), and the Dreamcast one as [README.dreamcast.md](README.dreamcast.md).
