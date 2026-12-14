# Super Mario Sunshine

This private GameCube title uses [gcnllr](https://github.com/mstan/gcnllr)
and the shared recomp-ui launcher. It targets the original USA disc
(`GMSE01`, revision 0). Select the matching disc image and GameCube IPL
in the launcher.

## Playing

The game runs at its original 30 fps on a 60 Hz display with the
original 4:3 framing and stock controller behavior.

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
generates native code from the original executable. The pinned
[sms](https://github.com/doldecomp/sms) decompilation project by the
doldecomp contributors supplies structural annotations for the USA revision
under [CC0 1.0](https://github.com/doldecomp/sms/blob/1ba4e45fbad1a20461c6fd151057f09267f2d5ab/LICENSE).
Symbol names and source ranges describe the original program. They do
not establish a matching implementation. Generated code, extracted data,
firmware, recordings and memory cards stay outside this repository.
