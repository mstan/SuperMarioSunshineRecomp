# Super Mario Sunshine

> [!WARNING]
> **Early preview — playtesters wanted**
>
> This game boots and appears to run well, but hasn’t been tested from start to finish.
>
> We’re sharing the source to show what [gcnllr](https://github.com/mstan/gcnllr) can do and find early playtesters. Build from source or [join RAID](https://discord.gg/Ad9BwSzctP) to request a playtest build.

![Super Mario Sunshine gameplay](docs/preview/01-jumping-at-delfino-airstrip.jpg)

<a href="docs/preview/02-peach-and-toad.jpg"><img src="docs/preview/02-peach-and-toad.jpg" width="49%" alt="Super Mario Sunshine — peach and toad"></a> <a href="docs/preview/03-at-the-waterline.jpg"><img src="docs/preview/03-at-the-waterline.jpg" width="49%" alt="Super Mario Sunshine — at the waterline"></a>

This GameCube title uses [gcnllr](https://github.com/mstan/gcnllr)
and the shared recomp-ui launcher. It targets the original USA disc
(`GMSE01`, revision 0). Select the matching disc image and GameCube IPL
in the launcher. Open Mods to change the presentation.

## Playing

You supply your own Super Mario Sunshine (USA) disc image. The launcher
verifies it and builds nothing from any other copy of the game.

Fresh profiles use Fit to screen, 60 fps presentation and 2x internal
resolution. The game still updates at 30 fps.

| Setting | Choices | Notes |
| --- | --- | --- |
| Widescreen | Fit to screen, 16:9, 21:9, 32:9, Off | Fit to screen follows the window shape as you resize it. The fixed ratios keep that shape inside the window. Off restores the original framing exactly. |
| Frame interpolation | Native, 60 fps, 120 fps, Display refresh | Generated frames are added between the game's own frames. Native turns this off. Display refresh uses the primary monitor's rate, up to 360 Hz. |
| Internal resolution | 1x to 4x | Renders the game at a multiple of its original 640x448 picture. |

With widescreen on, the camera sees more of the world at the sides instead
of stretching the picture. Objects at the new edges stay drawn rather than
popping out. The HUD moves to the window edges: the Shine, coin, red coin
and blue coin counters, the life meter, timers and the FLUDD gauge each keep
their own corner. The message ticker stays centered. Plain fades cover the
whole window. Shaped wipes (the iris, spiral, door and tile transitions)
keep their original round shapes in the center while their black reaches
the window edges. The title card's bars and opening curtains also reach the
window edges.

The pause menu, map, dialogue, save screens, file select and options keep
their original 4:3 proportions in the center of the window. The pause
dimming and the episode select's bands still cover the whole window; the
scene stays visible beside the map. Movies play at their original shape
with bars at the sides. The blue screen shown when the
camera is inside a wall fills the window.

Interpolation and internal resolution change only how the game is shown.
Generated frames are estimated from the picture, so fast camera turns can
show faint ghosting at 60 fps and above.
Widescreen never changes the game's speed or saves, but the game treats the
wider view as on screen: characters at the new edges are animated as if in
view, and the few behaviours the game reserves for off-screen enemies (such
as recycling one to spawn another) wait until they leave the wider view.
Off plays exactly as the original.

Turn on Gameplay Diagnostics in the launcher to record a session while you
play. The recording keeps your controller input and the window shape for
each frame, so the same play can be replayed later for a bug report.
Recording only observes; the game runs the same with it on or off. Saves
stay in your profile; the recording contains no disc data.

## Developer build

Initialize the submodules recursively. Use the engine's Windows build
environment and keep the work and cache directories outside this checkout.
The firmware directory contains the original `ipl.bin`, `dsp_rom.bin` and
`dsp_coef.bin`. Set the paths below to your own inputs and output directories.

```powershell
git submodule update --init --recursive
python gcnllr/tools/title.py --title title.json build --quality release --disc "$disc" --bios "$firmware" --work-root "$work" --cache "$cache" --jobs $jobs
python gcnllr/tools/title.py --title title.json package --work-root "$work" --output "$output"
```

The engine verifies the disc and boot regions against `title.json` and
generates native code from the original executable. `runtime/hooks.py`
wraps the original functions listed in `runtime/HOOKMAP.md` with the
presentation code in `runtime/presentation.c`. Its guest writes (the main
camera's aspect and the wipe renderer's size) are guarded by object
identity and expected value and restored at the end of every frame. With
widescreen off it does nothing.

`tests/presentation_harness.c` pins the presentation rules on the host
against a synthetic memory image, with no game data:

```powershell
clang -std=c11 -Wall -Wextra -Igcnllr/third_party/lle/recompiler/src -Igcnllr/include tests/presentation_harness.c -o "$work/presentation-harness.exe"
& "$work/presentation-harness.exe"
```

The shared renderer prepares known effects before gameplay using
`shaders/pipelines.json`. See the engine's
[graphics preparation guide](gcnllr/docs/SHADER_PREPARATION.md) for the
portable recipe format and update procedure.

## Credits

- [doldecomp/sms](https://github.com/doldecomp/sms), the Super Mario Sunshine
  decompilation by its contributors, supplies symbol names and structure
  annotations for the USA revision under
  [CC0 1.0](https://github.com/doldecomp/sms/blob/1ba4e45fbad1a20461c6fd151057f09267f2d5ab/LICENSE).
  Symbol names and source ranges describe the original program. They do
  not establish a matching implementation.
- [sms-pc-port](https://github.com/chasem-dev/sms-pc-port) by chasem-dev
  (MIT) was the technique reference for the widescreen camera, HUD edge
  anchoring, full-window fades and the title card. No code was copied; the
  hooks here are original and target the unmodified retail executable.

Generated code, extracted data, firmware, recordings and memory cards stay
outside this repository.

---

<p align="center">
  <sub><b>R.A.I.D. — Retro AI Development</b> · a Discord for AI-assisted retro reverse-engineering, decomp &amp; recomp</sub>
</p>

<p align="center">
  <a href="https://discord.gg/Ad9BwSzctP"><img src=".github/raid-discord.png" alt="Join the Retro AI Development (R.A.I.D.) Discord" width="200"></a>
</p>
