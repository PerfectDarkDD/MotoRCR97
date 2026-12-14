# MotoRCR97 - Vita Port

[![Download](https://img.shields.io/badge/download-v00.26-brightgreen)](https://github.com/PerfectDarkDD/MotoRCR97/releases/tag/v0.26)
![Platform](https://img.shields.io/badge/platform-PSP--Vita-blue)
[![License: MIT](https://img.shields.io/badge/license-MIT-green)](LICENSE)

**MotoRCR97** is a PlayStation Vita (`arm-vita-eabi` + `vitaGL`) fork of [MotoRacerRecomp](https://github.com/segovia-no/MotoRacerRecomp), bringing *Moto Racer* (Delphine Software, 1997) natively to the PS Vita through static recompilation — no emulator or Wine. Like the upstream project, this repository contains no copyrighted game code or game assets; you need your own GOG copy of *Moto Racer*.

## Performance
- **Native `960×540` (16:9) & `640×360` at locked 60 fps**: Hardware-accelerated 3D racing via `vitaGL` (`SGX543MP4+`) using triple-buffered VBO/IBO rings, discard-free PowerVR HSR Cg shaders, and zero-allocation race HUD scaling (`1.5×` / `2.0×`) running at **58.9–60.0 fps**.
- **60 fps menus & Bike Select**: Pure-2D menus and Bike Select backdrops run at a locked **59.9 fps** via triple-buffered native PowerVR `RGB565` direct GPU uploads.
- **2× draw distance, 24 rivals & deterministic replays**: Relocated 65,536-vertex pool prevents geometry overflow at high draw distances, with deterministic 60 fps replays, `48 kHz` SFX + `44.1 kHz` CD WAV music, and seamless PS Vita sleep/resume recovery (mid-race auto-pause plus automatic music, log, and `.BKP` file-handle recovery).

## Controls
- **Full gamepad UX (no keyboard/mouse required)**: Complete navigation across all menus, Name Entry (`Cross` select, `Circle` backspace, `Start` confirm), TOP 5 initials, Practice Laps (`L` / `R`) & Time Attack (`Triangle`), Bike Select gearbox toggle (`L` / `R`), and Podium / trophy skip (`Circle`).
- **Controller Config & Right Stick**: Auto-advancing Controller Config with native Vita button labels (`L`, `R`, `Select`, `Start`), persistent `JOYSTICK` / `JOYPAD` bindings, and bindable Right Stick (`10..13`) supporting continuous analog Accelerate/Brake in `JOYSTICK` mode.
- **In-race shortcuts & Digital Manual**: `Select` cycles all 5 camera views (or toggles Speedometer via **Options › Recomp**), and Right Stick directions can be assigned to utility hotkeys (**Up** FPS/res, **Down** hold Rear View, **Left** Turn signs, **Right** Track map — automatically disabled as `JOYPAD MAPPED` if bound to driving). A built-in 4-page Digital Manual is accessible anytime from LiveArea.

## Installation
1. **Requirements**: A PS Vita with `libshacccg.suprx` installed (e.g., via ShaRKBR33D / PSM Runtime) and your own GOG copy of *Moto Racer* (`setup_moto_racer_2.1.0.11.exe`).
2. **Build & install the VPK**: Build `MotoRCR97.vpk` locally with VitaSDK (`scripts/vita/build_vita.sh [path/to/game.EXE]`) and install `build/vita/MotoRCR97.vpk` via VitaShell (`TITLE_ID=MRCR00001`, `APP_VER=00.26`).
3. **Copy your game files**: Copy your extracted GOG game files (`game.EXE`, `data/`, `02.wav`..`13.wav`, `motoracer.ini`) to:
   - **`ux0:data/MotoRCR97/game/`**
   - Runtime logs (`motoracer.log`, `motoracer.log.1`) and optional `vita_env.txt` overrides live in **`ux0:data/MotoRCR97/`**.

For full build instructions, `vita_env.txt` options, and LiveArea customization, see **[PS Vita development](docs/dev/psp_vita.md)** and **[LiveArea & Manual packaging](packaging/vita/README.md)**.

---

# Moto Racer Recomp (Original)

[![Download](https://img.shields.io/github/v/release/segovia-no/MotoRacerRecomp?include_prereleases&label=download)](https://github.com/segovia-no/MotoRacerRecomp/releases)
![Platforms](https://img.shields.io/badge/platforms-macOS%20%7C%20Windows%20%7C%20Linux%20%7C%20Steam%20Deck%20%7C%20PSP-blue)
[![License: MIT](https://img.shields.io/badge/license-MIT-green)](LICENSE)
[![Website](https://img.shields.io/badge/website-segovia--no.github.io-orange)](https://segovia-no.github.io/MotoRacerRecomp/)

![Moto Racer Recomp: a race on Speed Bay in widescreen at 2560x1600](site/img/race.jpg)

Play **Moto Racer** (Delphine Software, 1997) natively on modern Macs, Windows and Linux PCs, the **Steam Deck** and the **PSP**: in widescreen, at up to 4K, with a gamepad.

This is a *static recompilation*: the original Windows game executable from your GOG copy is translated to C and compiled into a native program on your own computer, linked against a small runtime that re-implements the Windows, DirectDraw/Direct3D, DirectSound and CD-audio parts the game needs. No emulator, no Wine.

> **You need your own copy of the game.** Buy *Moto Racer* on [GOG](https://www.gog.com/game/moto_racer) and download the offline installer (`setup_moto_racer_2.1.0.11.exe`). This repository and its downloads contain no game code or assets; everything is made from your installer on your own computer.

## Quick start
| Platform | How |
|---|---|
| **Mac** (Apple Silicon), **Windows** 10/11, **Steam Deck / Linux** (x86-64) | Download the package for your system from the [Releases page](https://github.com/segovia-no/MotoRacerRecomp/releases), put the GOG installer in your Downloads folder, unpack the download and start Moto Racer. The first start unpacks the game and builds it on your computer (a minute or two, once). |
| **PSP** (every model, custom firmware) | Build the PSP package on a Mac, Linux or Windows PC from your installer — `./setup.sh --psp` (macOS / Linux) or `setup.cmd --psp` (Windows) in the source folder — then copy `build/psp-hw/PSP` to the memory stick. Races run at about 25–30 fps. |

Where things go: on **Windows, Linux and the Steam Deck** everything stays inside the MotoRacer folder you unpacked — the game files (`game/`), the compiled game code (`gamecode/`), saves, settings and logs — so you can keep it anywhere, and updating means unpacking the new version over it. On the **Mac** the app keeps them in `~/Library/Application Support/MotoRacerRecomp`.

Details for each platform, updating and uninstalling: **[Install guide](docs/guides/install.md)** · PSP: **[PSP guide](docs/guides/psp-build.md)**.

## Documentation
| | |
|---|---|
| [Install](docs/guides/install.md) | download, first start, Mac / Windows / Steam Deck / Linux / PSP, updating, uninstall |
| [Playing](docs/guides/playing.md) | features, controls (keyboard, gamepad, PSP), settings |
| [Troubleshooting](docs/guides/troubleshooting.md) | logs, reinstalling game files, resetting settings |
| [PSP](docs/guides/psp-build.md) | building and installing the PSP version, PSP controls |
| [Building from source](docs/dev/building.md) | setup scripts, building by hand, developer aids |
| [Architecture](docs/dev/architecture.md) | how the recompiler and runtime work, repository layout |
| [PSP development](docs/dev/psp.md) | the PSP port: building by hand, testing in PPSSPP and on hardware, profiling |
| [PS Vita development](docs/dev/psp_vita.md) | the PS Vita port: VitaSDK + `vitaGL`, building `MotoRCR97.vpk`, `vita_env.txt`, hardware notes |
| [Technical notes](docs/README.md) | reverse engineering, translator, runtime and port notes |

## Contributing
Found a bug or have an idea? [Open an issue](https://github.com/segovia-no/MotoRacerRecomp/issues/new/choose): say which version and platform, and what happened. Pull requests are welcome from forks: see **[CONTRIBUTING.md](CONTRIBUTING.md)** for building, testing and the few rules (above all: no game files in the repository).

## Distribution and legal
The downloads on the Releases page contain only the runtime and the build tools — no game code, no game assets and nothing translated from `game.EXE`. The game code is made on each player's computer from their own GOG copy. What that produces — the game files and the compiled game code in the data folder (`gamecode`), and for source builds the generated C in `build/cmake/gen/`, the `motoracer` binary, `MotoRacer.app` and the PSP package — contains code translated from your `game.EXE` and must **not** be redistributed.

The recompiler, runtime and documentation are released under the [MIT License](LICENSE); the license does not cover Moto Racer itself or anything generated from it.

This is an unofficial fan project for preservation and interoperability. It is not affiliated with or endorsed by Delphine Software, the current rights holders of Moto Racer, or GOG. "Moto Racer" and related names are trademarks of their respective owners.
