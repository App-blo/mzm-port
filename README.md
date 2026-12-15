# Metroid - Zero Mission: PC and 3DS ports

Native ports of [the Metroid - Zero Mission decompilation](https://github.com/metroidret/mzm)
(by YohannDR and the metroidret contributors): the game's own C code, built for PC (Windows /
Linux, SDL2) and for the Nintendo 3DS (it runs at full speed on an Old 3DS / 2DS). The GBA
hardware the game talks to (video, sound, DMA, BIOS) is emulated by a platform layer.

**No game data is included.** The graphics, sound and text are extracted from your own ROM of
the game at build time.

## Features

- Widescreen gameplay (the room shows past the GBA screen's edges, the HUD stays in place)
- European version with its five languages, chosen in the options
- Options menu: screen size, display filters, remappable controls, volume
- Suspend point on exit, battery saves in a `.sav` file
- Item randomizer, with the item logic of [MZMR](https://github.com/biosp4rk/mzmr)
- 3DS: the GBA layers composed by the GPU, the audio mixed on the second core

## Layout

- `platform/pc/`: the platform layer both ports share (PPU, sound, DMA, BIOS, main loop,
  options, randomizer) and the SDL2 host of the PC port
- `platform/3ds/`: the 3DS host (ctrulib, citro3d): GPU compositor, input, sound, log

## Building

Inside WSL or Linux, from the repository root. First extract the European ROM's data:

```
cp <your eu rom> mzm_eu_baserom.gba
python3 tools/extractor.py -r eu --root build/eu
```

PC (Linux build needs SDL2 development files; `TARGET=win32` needs mingw and the SDL2 mingw
development package in `platform/pc/sdl2/`):

```
make -f platform/pc/Makefile -j
make -f platform/pc/Makefile TARGET=win32 -j
```

Widescreen on PC is automatic by default: the game keeps its 160 lines and the view widens to
fill the shape of the window or screen (3440x1440 shows 382 pixels, 1920x1080 shows 284),
following it when the window is resized or goes fullscreen. In `mzm.ini`, `widescreen = -1`
is automatic and `widescreen = N` fixes N extra pixels on each side (0 = GBA, 22 = 16:9, at
most 80). The options menu (Esc) offers AUTO and the fixed sizes. `MZM_WIDE=N` fixes the margin
from the environment. `tests/widescreen_auto.sh` checks it with the headless runner, which
simulates a screen with `MZM_OUTPUT=WxH`.

3DS (devkitARM with libctru and citro3d; `makerom` and `bannertool` for the CIA):

```
make -f platform/3ds/Makefile -j    # mzm.3dsx
make -f platform/3ds/Makefile cia   # mzm.cia
```

See the top of each Makefile for the details.

## Credits

- The decompilation: [metroidret/mzm](https://github.com/metroidret/mzm), MIT license
  (`LICENSE`).
- The randomizer's item logic and graphics: [MZMR](https://github.com/biosp4rk/mzmr) by
  biospark, item placement logic by Dragonfangs, MIT license
  (`platform/pc/MZMR_LICENSE.txt`).
- Ideas for the 3DS port from [emerald-3ds](https://github.com/ZallaxDev/emerald-3ds) and
  [sh23ds](https://github.com/ankushKun/sh23ds).

Metroid is a trademark of Nintendo. This project is not affiliated with Nintendo.

---

## The decompilation (original README)

This is a work in progress decompilation of Metroid - Zero Mission.

2718/2721 functions decompiled (99.89%, [3 left](docs/non_matching_functions.md))

0x76b014/0x76b014 bytes of data not in blobs (100%, 0 left)

This repository can be used to build multiple ROMs. The ROMs are named like this: `mzm_{region}.gba` (or `mzm_{region}_debug.gba`)

Region indicates which region the ROM targets:
- us: USA, North America `sha1: 5de8536afe1f0078ee6fe1089f890e8c7aa0a6e8`
- eu: Europe `sha1: 0fd107445a42e6f3a3e5ce8c865f412583179903`
- jp: Japan `sha1: 096f07685a3dc9286e71aa0b761f233b5efa2fcd`
- cn: China **(Not yet supported)**
- us_beta: USA beta version `sha1: 58986c4d6f2e5ccdc04936cc8b7c9d378570710c`
- eu_beta: Europe beta version `sha1: 3c0b7ccd303c30ac5c4ffc9fb0aa7137a533ad69`

Debug simply indicates whether the ROM contains the debug features, it is optional.

The default built ROM is mzm_us.gba

**Discords**: 
- https://discord.gg/2MGB9Xbr9y Metroidret
- https://discord.gg/WtekHKb MAGConst

## Dependencies

- [agbcc](https://github.com/jiangzhengwenjz/agbcc)
- `binutils-arm-none-eabi`
- A baserom for each ROM desired to be built (i.e.`mzm_us_baserom.gba` if you wish to build `mzm_us.gba`).
- `python3`
- `g++`

## Setup

- **WINDOWS ONLY**: Install and setup [WSL](https://docs.microsoft.com/en-us/windows/wsl/install)
- Run `sudo apt update` just in case
- Install `binutils-arm-none-eabi` by running this command: `sudo apt install binutils-arm-none-eabi` or `sudo dnf install arm-none-eabi-binutils-cs`
- Install `git` by running this command: `sudo apt install git` or `sudo dnf install git`
- Install `make` by running this command: `sudo apt install make` or `sudo dnf install make`
- Clone [agbcc](https://github.com/jiangzhengwenjz/agbcc) by running this command: `git clone https://github.com/jiangzhengwenjz/agbcc.git`
- Enter the agbcc folder (run `cd agbcc`) and build it (run `./build.sh`)
- Either:
  - Install agbcc into this project (by using its `./install.sh <path>` script, where `<path>` is the path to the root of this repository), or
  - Add agbcc to your path (`export PATH="<agbcc_path>:$PATH"`, where `<agbcc_path>` is the full path to the agbcc directory)

## Build

- Run `make tidy` if necessary
  - Use `make tidy DATA=1` to remove data as well
- Run the data extractor if necessary: `make extract`
  - For regions other than `us`, specify it using `REGION` (ex: `REGION=jp`)
  - Also run `python3 tools/extractor.py -d` if you want to build a ROM with debug features
- Run `make` (using the `-j` option is recommended to speed up the process)
- To build another version of the ROM you can do either of the following:
  - Specify it directly (ex: `make us_debug` for the US ROM with debug features)
  - Specify the flags, `REGION` (takes the region name, defaults to `us`) and `DEBUG` (takes 0 or 1, defaults to 0)
- Optionally, you can combine the commands to make it easier: `make extract && make -j`

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md)
