# PS Vita development

The PS Vita version (`arm-vita-eabi`, ARMv7-A Cortex-A9 + PowerVR SGX543MP4+) is the same recompiler
and runtime as the desktop and PSP versions, built with VitaSDK and a native `vitaGL` / `sceCtrl` /
`sceAudioOut` backend. This page is for working on the port. LiveArea / manual asset packaging:
[packaging/vita/README.md](../../packaging/vita/README.md). Chronological run-by-run history,
measurements, and engineering notes: [docs/notes_vita/](../notes_vita/01-bringup-and-hardware-quirks.md)
(indexed below and in [docs/README.md](../README.md)).

## What differs from the desktop build

| Area | PS Vita | Where |
|---|---|---|
| Rendering | `vitaGL` (`SGX543MP4+`) instead of SDL_GPU: Direct3D 5 execute buffers use triple-buffered VBO/IBO rings, discard-free opaque PowerVR HSR + full native Cg shaders (`GL_CG_*_SHADER_EXT`), 16-bit indices, zero-allocation race HUD scaling, and triple-buffered native `RGB565` direct GPU uploads for 2D menus and Bike Select backdrops | `runtime/src/vita/d3d_vita.cpp`, `gpu_vita.cpp`, `vita_gl.h` |
| Memory | Compact guest address space (`RECOMP_COMPACT_GUEST`): one 64-byte-aligned block via `memalign(64, size)` with `32 MB` guest heap (`MOTORACER_VITA_HEAP_KB`), relocated 65,536-vertex pool (`RECOMP_VERTEX_POOL = 0x00800000`, `EXT_HI = 0x009C0000`), `2 MB` kernel thread host stack, `96 MB` newlib heap (`_newlib_heap_size_user`), and unused `.text` donation (`~1.5 MB`) | `runtime/include/runtime.h`, `runtime/include/recomp.h`, `runtime/src/core/memory.cpp`, `runtime/src/platform/vita.cpp` |
| FPU | Cortex-A9 has hardware VFPv3-D32 (single + double precision), so `MOTORACER_FPU_FLOAT` stays `OFF` by default for bit-exact x87 double emulation | `runtime/include/recomp.h`, `CMakeLists.txt` |
| Platform | VitaSDK / newlib adapters: `sceKernelCreateThread` for the guest thread, `VitaFileSystem` with virtual CWD and transparent post-sleep fd self-healing, `VitaPaths` → `ux0:data/MotoRCR97`, `pad_only = true`, startup clock boost (`444/222/222/166 MHz`), `scePowerRegisterCallback` sleep/resume handling | `runtime/src/platform/vita.cpp`, `runtime/src/core/main.cpp`, `runtime/src/vita/sdl_vita.cpp` |
| Input & Audio | Lightweight SDL3 subset over `sceCtrl` (dual analog sticks, native PlayStation button labels, bindable Right Stick `10..13`, continuous analog throttle/brake) and `sceAudioOut` (`48 kHz` `PORT_TYPE_MAIN` for DirectSound SFX, `44.1 kHz` `PORT_TYPE_BGM` for CD WAV tracks with self-healing `WavTrack`) | `runtime/src/vita/sdl_vita.cpp`, `runtime/src/win32/winmm_cd.cpp`, `runtime/src/win32/winmm_joy.cpp` |
| Controls & UI | Full gamepad UX across Name Entry, auto-advancing Controller Config, Practice Laps (`L`/`R`) & Time Attack (`Triangle`), Bike Select gearbox toggle (`L`/`R`), TOP 5 initials, Podium skip (`Circle`), `Select` camera/speedometer toggle, and configurable Right Stick hotkeys in **Options › Recomp** | `runtime/src/game/game_hooks.cpp`, `recomp_menu.cpp`, `runtime/src/host/host_window.cpp` |
| Packaging | `vita_create_self` → `eboot.bin` and `vita_create_vpk` → `MotoRCR97.vpk` (`TITLE_ID="MRCR00001"`, `NAME="MotoRCR97"`), packaging `livearea/` (8-bit indexed PNG icon, LiveArea card, Start gate, boot splash, and 4-page built-in Digital Manual) by default | `CMakeLists.txt`, `scripts/vita/build_vita.sh`, `scripts/vita/livearea_assets.py`, `livearea/` |

The CMake switch is the VitaSDK toolchain file: `if(VITA)` blocks in `CMakeLists.txt` select all of the above.

## Architecture overview

```mermaid
flowchart TB
    GOG["game.EXE (x86 PE)"] --> Recomp["recompiler/recomp_main.py\n(4,106 functions -> 64 C shards)"]
    Recomp --> GameCode["gamecode (C11, -O2, ARMv7)"]
    GameCode --> Core["runtime/src/core/\n(loader, compact memory, dispatch, eh)"]
    Core --> Win32["runtime/src/win32/ + dx/\n(KERNEL32, USER32, WINMM, DDraw, D3D, DSound)"]
    Win32 --> Plat["runtime/src/platform/vita.cpp\n(memalign, sceKernelCreateThread, virtual CWD)"]
    Win32 --> SDL["runtime/src/vita/sdl_vita.cpp\n(sceCtrl, sceAudioOut MAIN 48kHz + BGM 44.1kHz)"]
    Win32 --> GPU["runtime/src/vita/gpu_vita.cpp + d3d_vita.cpp\n(vitaGL 960x544, native Cg shaders)"]
    GameCode --> ELF["motoracer (ARMv7 ELF)"]
    Plat --> ELF
    SDL --> ELF
    GPU --> ELF
    ELF --> SELF["vita_create_self -> eboot.bin"]
    SELF --> VPK["vita_create_vpk -> MotoRCR97.vpk"]
```

## Building by hand

### Host toolchain & dependencies
- **VitaSDK** installed at `/usr/local/vitasdk` (`export VITASDK=/usr/local/vitasdk`):
  - `arm-vita-eabi-gcc` / `arm-vita-eabi-g++` (`ELF32`, `ARM`, `Version5 EABI`, hard-float ABI)
  - Packaging tools: `vita-elf-create`, `vita-make-fself`, `vita-mksfoex`, `vita-pack-vpk` via `$VITASDK/share/vita.toolchain.cmake` and `$VITASDK/share/vita.cmake`
  - `vdpm` packages in `$VITASDK/arm-vita-eabi/`: `vitaGL`, `vitaShaRK`, `SceShaccCgExt`, `libmathneon`, `taihen`
- **Python venv**: `.venv/` with `recompiler/requirements.txt` (`pefile`, `capstone`; Pillow optional for regenerating `livearea/`).
- **SDL3 headers (headers-only)**: CMake automatically fetches `SDL3-3.4.16` headers into `build/vita/_deps/sdl3-headers/` (or pass `-DSDL3_INCLUDE_DIR=...`) without compiling SDL3.
- **User's GOG `game.EXE`**: extracted locally into `extracted/app/game.EXE` (never committed).

### Commands
```sh
# One-command configure + build (packages livearea/ by default):
scripts/vita/build_vita.sh [path/to/game.EXE]

# Manual CMake configure + build:
cmake -S . -B build/vita \
      -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DGAME_EXE="$PWD/extracted/app/game.EXE" \
      -DRECOMP_PYTHON="$PWD/.venv/bin/python"
cmake --build build/vita -j "$(nproc)"   # -> build/vita/motoracer, eboot.bin, MotoRCR97.vpk
```

Regenerating LiveArea, splash, and Digital Manual PNGs into `livearea/`:
```sh
python3 scripts/vita/livearea_assets.py --icon assets/icon2.jpeg --card assets/card2.jpg
```
See [packaging/vita/README.md](../../packaging/vita/README.md) for drop-in artwork specs and `REGEN_LIVEAREA=1`.

## Target console setup & runtime options: `vita_env.txt`

### Target console requirements
- **Title ID**: `MRCR00001` (`NAME="MotoRCR97"`)
- **Runtime shader compiler**: `libshacccg.suprx` installed on the Vita (e.g. via ShaRKBR33D / PSM Runtime), required by `vitaGL` / `vitaShaRK` to compile native Cg shaders on-device.
- **Data directory**: `ux0:data/MotoRCR97/`
  - `ux0:data/MotoRCR97/game/` — user's GOG game files (`game.EXE`, `data/`, `*.wav`, `motoracer.ini`)
  - `ux0:data/MotoRCR97/motoracer.log` (previous run rotated to `motoracer.log.1`)
  - `ux0:data/MotoRCR97/vita_env.txt` — optional `KEY=VALUE` runtime overrides

### `vita_env.txt` options
Environment variables do not exist on the PS Vita: `load_vita_env()` (`runtime/src/core/main.cpp`)
reads `KEY=VALUE` lines from `ux0:data/MotoRCR97/vita_env.txt`:

| Option | Effect |
|---|---|
| `MOTORACER_PROF=1` | sampling profiler: periodic frame-time breakdown in `motoracer.log` |
| `MOTORACER_MEM_STATS=1` | guest heap / host memory statistics in the log |
| `MOTORACER_VSYNC=0` | disable vsync (benchmarking / tearing test) |
| `MOTORACER_MUTE=1` | audio at volume 0 |
| `MOTORACER_AI_LOD=0` | update every opponent every frame |
| `MOTORACER_NATIVE=0` | run translated code instead of native C++ rewrites |
| `MOTORACER_LOG_SYNC=1` | flush the log at every line (crash hunting; slow) |
| `MOTORACER_LOGS=0\|1` | override **Options › Recomp › Enable Logs** (`EnableLogs=1\|0` in `motoracer.ini`, default `1`) |
| `MOTORACER_GAME_DIR=<path>` | override game files directory (default `ux0:data/MotoRCR97/game`) |

## Important Vita hardware quirks

Summarized here and detailed in [notes_vita/01-bringup-and-hardware-quirks.md](../notes_vita/01-bringup-and-hardware-quirks.md):
1. **No OS-level `chdir` across `ux0:`**: `w32::host_path()` is anchored at `rt::image.game_dir`, `textio.cpp` routes through `plat::host().fs.open()`, and `VitaFileSystem` maintains a virtual `cwd_`.
2. **Newlib `vfprintf` lacks C99 `%zu`**: Vita-compiled runtime files use `%u` + `static_cast<unsigned>(...)`.
3. **`sceAudioOut` port frequency rules**: `PORT_TYPE_MAIN` requires `48000 Hz` (DirectSound SFX); `PORT_TYPE_BGM` accepts `44100 Hz` (CD WAV tracks).
4. **Clean exit without `_free_r` crash**: `exit_process()` and `rt::fatal()` flush stdio and call `sceKernelExitProcess()` directly.
5. **`vglInitExtended()` return value**: returns `GL_FALSE` (`0`) on normal native `960×544` success.
6. **Native Cg shaders in `vitaGL`**: `glCreateShader` uses `GL_CG_VERTEX_SHADER_EXT` / `GL_CG_FRAGMENT_SHADER_EXT` for raw Cg source.
7. **Post-sleep `ux0:` fd invalidation**: `WavTrack`, `motoracer.log`, and `VitaFile` transparently reopen and re-seek after Vita sleep/resume ([notes_vita/17-sleep-resume-handling.md](../notes_vita/17-sleep-resume-handling.md), [notes_vita/19-run26-vitafile-self-healing-and-practice.md](../notes_vita/19-run26-vitafile-self-healing-and-practice.md)).
8. **Vita-native screen modes**: `320×240`, `512×384`, `640×480` (4:3), plus `640×360` and native `960×540` (16:9), defaulting to `640×360` (16/9 on) on first run.

## Testing & deploying on hardware

1. **First install (or after `param.sfo` / LiveArea / Manual changes)**: install `build/vita/MotoRCR97.vpk` via VitaShell. Because `TITLE_ID` stays `MRCR00001`, reinstalling updates the bubble and LiveArea in-place without touching `ux0:data/MotoRCR97/`.
2. **Code-only iterations**: copy `build/vita/eboot.bin` directly over `ux0:app/MRCR00001/eboot.bin` via FTP/USB in VitaShell.
3. **Logs & crash dumps**: pull `ux0:data/MotoRCR97/motoracer.log` (and `.log.1`, or `ux0:data/psp2core-*.psp2dmp` on crash).

### Current status & next steps
- **Working on real PS Vita hardware**: full boot, 5 s VitaGL splash, `8 + 2` tracks, `48 kHz` SFX + `44.1 kHz` CD music, locked **58.9–60.0 fps** 3D racing at native `960×540` (16:9) with race HUD scaling (`1.5×`/`2.0×`) and `2×` draw distance / 24 rivals, locked **59.9 fps** 2D menus & Bike Select, deterministic 60 fps replays, complete gamepad UX, seamless sleep/resume recovery, and clean LiveArea/Digital Manual packaging.
- **Next steps**: extended gameplay soak testing across Championship / GP / Motocross / Time Attack / Data Disk tracks, and gating the periodic 5-second `d3d vitaGL` frame-stats log line behind `MOTORACER_PROF=1` for release builds.

## Progress & technical notes (`docs/notes_vita/`)

- [01-bringup-and-hardware-quirks.md](../notes_vita/01-bringup-and-hardware-quirks.md) — VitaSDK bring-up, compact memory model, `vitaGL` + Cg shaders, and 8 core Vita hardware quirks (Runs 1–6)
- [02-run07-bike-select-background.md](../notes_vita/02-run07-bike-select-background.md) — Run 7: missing Bike Selection 2D background over 3D color clear
- [03-run08-stale-track-bg-and-overlay.md](../notes_vita/03-run08-stale-track-bg-and-overlay.md) — Run 8: stale Track Selection backdrop and post-3D UI overlays
- [04-run09-menu-fix-race-slowdown.md](../notes_vita/04-run09-menu-fix-race-slowdown.md) — Run 9: unconditional backdrop upload fixes menus but slows 3D races
- [05-run10-cpu-dirty-gating.md](../notes_vita/05-run10-cpu-dirty-gating.md) — Run 10: `cpu_dirty` gating restores race speed, reverts menus to black
- [06-run11-flip-version-and-lock-analysis.md](../notes_vita/06-run11-flip-version-and-lock-analysis.md) — Run 11: `game.EXE` lock/flip disassembly (`0x49a160`/`0x49a5a0`/`0x49b0e0`) and alternating black buffer root cause
- [07-run12-menus-and-16-9-racing.md](../notes_vita/07-run12-menus-and-16-9-racing.md) — Run 12: verified menus + smooth `640×360` 16:9 racing (`31–40.8 fps`) and scenery bottleneck analysis
- [08-run13-vbo-ring-and-powervr-hsr.md](../notes_vita/08-run13-vbo-ring-and-powervr-hsr.md) — Run 13: triple-buffered VBO/IBO ring, discard-free PowerVR HSR shaders, locked `58.5–60.0 fps`
- [09-run14-deterministic-replays.md](../notes_vita/09-run14-deterministic-replays.md) — Run 14: deterministic 60 fps replays (`game_hook_step_gate` at `0x47d781`, `game_hook_race_start`)
- [10-run15-16-native-960x540-and-speedometer.md](../notes_vita/10-run15-16-native-960x540-and-speedometer.md) — Runs 15–16: native `960×540` locked at 60 fps + Speedometer victory-cruise restore & Recomp option
- [11-run18-controller-config-and-joypad.md](../notes_vita/11-run18-controller-config-and-joypad.md) — Run 18: Controller Config gamepad auto-advance (`ConfigBind`), native Vita labels, `JOYPAD` persistence
- [12-run19-name-entry-hud-scaling-audit.md](../notes_vita/12-run19-name-entry-hud-scaling-audit.md) — Run 19: Name Entry mapping, Race HUD scaling port, heap allocation overhead & replay regression analysis
- [13-run20-zero-alloc-hud-and-camera-hotkeys.md](../notes_vita/13-run20-zero-alloc-hud-and-camera-hotkeys.md) — Run 20: replay sync fix, zero-allocation HUD scaler, `Select` camera cycle & Right Stick hotkeys (`58.9–60.0 fps`)
- [14-run21-vertex-pool-overflow.md](../notes_vita/14-run21-vertex-pool-overflow.md) — Run 21: fixing Replay crash (`0xfffffd6b` IAT corruption) by relocating `RECOMP_VERTEX_POOL` to `0x00800000`
- [15-run22-2x-draw-distance-and-menu-ux.md](../notes_vita/15-run22-2x-draw-distance-and-menu-ux.md) — Run 22: verified `2×` Draw Distance + 24 rivals & 4 gamepad menu/podium/TOP 5 UX fixes
- [16-right-stick-analog-and-recomp-options.md](../notes_vita/16-right-stick-analog-and-recomp-options.md) — Bindable Right Stick (`NUM_BUTTONS=14`), true analog Accelerate/Brake (`0x411E63`), Recomp menu conflict protection
- [17-sleep-resume-handling.md](../notes_vita/17-sleep-resume-handling.md) — PS Vita Sleep/Resume handling (self-healing `WavTrack`, power callback, log reopen, mid-race auto-pause)
- [18-run23-26-menu-60fps-rgb565.md](../notes_vita/18-run23-26-menu-60fps-rgb565.md) — Run 23 → 26: triple-buffered native PowerVR `RGB565` direct GPU uploads (menus & Bike Select locked at `59.9 fps`)
- [19-run26-vitafile-self-healing-and-practice.md](../notes_vita/19-run26-vitafile-self-healing-and-practice.md) — Run 26: post-sleep `.BKP` crash fix (`VitaFile` self-healing fd recovery) & Practice Laps / Time Attack controls
- [20-livearea-vpk-and-motorcr97-packaging.md](../notes_vita/20-livearea-vpk-and-motorcr97-packaging.md) — LiveArea, 4-page Digital Manual, default `livearea/` folder, `MotoRCR97.vpk` / bubble naming & `ux0:data/MotoRCR97/` migration
- [21-run27-slim-persistence-and-attract-demo.md](../notes_vita/21-run27-slim-persistence-and-attract-demo.md) — Run 27 (PS Vita Slim): persistent 16:9/volume/Wave Output/controller settings across PS Home exits, native `960×540`, `16-bit / 22 kHz / Stereo` & `JOYPAD` (PSP layout) defaults, hidden `KEYBOARD` option, and attract-mode demo loading UI & Cross/Circle/Start exit
- [22-run28-demo-exit-and-ai-lod.md](../notes_vita/22-run28-demo-exit-and-ai-lod.md) — Run 28: fix Demo Pause Menu gamepad confirm (`Cross` / `Circle` / `Start`, `[0x4dbe34]` edge suppression) and desert track (`WEST_WAY`) opponent teleporting in `game_hook_ai_lod`
- [23-run30-replay-ai-lod-determinism.md](../notes_vita/23-run30-replay-ai-lod-determinism.md) — Run 30: restrict AI LOD bypass to attract demos (`DEMO_ACTIVE != 0`) and keep player-only distance so live races and user replays stay bit-identical
