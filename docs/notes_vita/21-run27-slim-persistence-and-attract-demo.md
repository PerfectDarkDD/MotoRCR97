# Run 27 — PS Vita Slim Report: Settings Persistence Across PS Home Exits, Vita Defaults & Attract-Mode Demo UX

## Hardware Context (PS Vita Slim PCH-2000 vs. Fat PCH-1000)

The PS Vita Slim (PCH-2000) and Fat (PCH-1000) share the exact same quad-core ARM Cortex-A9 CPU, PowerVR SGX543MP4+ GPU, 512 MB main RAM, 128 MB VRAM, and 960×544 screen resolution. There are no functional or performance differences between the two models for **MotoRCR97** — every issue observed in Run 27 affects both Fat and Slim identically.

---

## Findings from Run 27 Logs

### 1. Sound Muted & Resolution Resetting on Relaunch
- Moto Racer only writes `data/CONFIG.BPT` during its normal `WM_DESTROY` shutdown path (`0x433027 -> f_0042c4c0`), which only runs when exiting via the in-game **Quit** menu.
- Closing the LiveArea card via the **PS Home button** terminates the Vita process immediately, leaving `data/CONFIG.BPT` identical to the untouched GOG file (`MasterVolume = 0`, `Mode_169 = 0`, `InputDevice = 1`, `ScreenMode = 2`).
- Because `apply_first_run_defaults()` immediately wrote `Defaults=1` to `recomp_state.txt` on Run 1, Run 2+ saw `game::first_run() == false`:
  - `winmm_mixer.cpp` obeyed `CONFIG.BPT`'s `MasterVolume = 0` → completely silent opening credits and menus.
  - `recomp_state.txt` stored `ScreenMode169=960x720` but not `Mode_169`, so `CONFIG.BPT`'s `Mode_169 = 0` reverted the screen mode list to `4:3` (`640×480`) on every launch.

### 2. Title Screen Idle → Developer Logo Appears Stuck (`pagdem.lez`)
- Leaving **Page 14 (Title Screen)** idle for 30 seconds (`0x409d9e: cmp elapsed, 0x7530`) launches Attract-Mode Demo #1 from `data/demo/EA.dem` (`WEST_WAY` with `Data\menu\bitmap\pagdem.lez`).
- In demo mode (`[0x4e9830] == 1`), Moto Racer displays the static `pagdem.lez` splash logo and explicitly skips both the `"LOADING..."` text banner (`0x40b526`, `0x40b6a0`) and the animated loading wheel (`0x4471ad`) while synchronously loading `WEST_WAY` (~15–20 seconds on Vita across 50 track textures, 68 WAV buffers, `SetDisplayMode`, and texture reloads). With zero visual feedback or input response during the load, the game appeared frozen on the developer logo.
- Once an attract demo began playing, only `Start` sent `VK_ESCAPE`; `Cross` sent `VK_RETURN` (ignored by `0x431250` in demo mode) and `Circle` could be gated by `game_reads_pad()`.

---

## Changes Implemented

1. **Immediate `recomp_state.txt` Persistence (`runtime/src/game/game_hooks.cpp`, `runtime/src/win32/winmm_mixer.cpp`)**:
   - Persists `Mode169=0|1`, `MasterVolume`, `SfxVolume`, `CdVolume` (250 ms debounced write on slider changes), `WaveOutput=<bits>,<rate>,<stereo>`, and custom `JoyBindings` directly to `recomp_state.txt` so PS Home exits never lose Options changes.
   - Restores saved volumes on startup and ignores an untouched GOG `MasterVolume = 0` whenever no `MasterVolume=` has been saved in `recomp_state.txt` (fixing both fresh installs and existing installs immediately, while still honoring an explicit user-saved `0`).
   - One-time Vita migration: existing installs with `Defaults=1` and `ScreenMode169=...` (no `Mode169=` yet) automatically restore `Mode169=1`.
2. **PS Vita Native Defaults & Controller Options (`runtime/src/game/game_hooks.cpp`, `runtime/src/game/recomp_menu.cpp`)**:
   - First-run 16:9 default bumped from `640×360` (`{640, 480}`) to native **`960×540`** (`{960, 720}`).
   - Wave Output defaults to **`16-bit / 22 kHz / Stereo`** (`Wave16Bits=1`, `ReplayRate=22050`, `Stereo=1`) before `DirectSoundCreate` (`f_00408720`).
   - Default controller mode set to **`JOYPAD` (`4`)** with the PSP/Vita handheld racing preset (`Cross` Accelerate, `Square` Brake, Left Stick / D-pad Steer, `R` / `L` Gears, `Circle` Turbo/Stunts) and `InputDevice=<4|2>` persisted to `recomp_state.txt`.
   - Hid **`KEYBOARD`** (`CONFIG_MODE = 0`) from **Options › CONTROLLER** (`item 1` toggles directly between `JOYPAD` and `JOYSTICK`) and blocked Keyboard Config (`item 2` when `CONFIG_MODE == 0`) with zero recompiler changes.
3. **Attract-Mode Demo UX (`recompiler/recomp/translate.py`, `runtime/src/game/game_hooks.cpp`, `runtime/src/host/host_window.cpp`, `runtime/src/game/settings.h/.cpp`)**:
   - Added `AttractDemo=1|0` in `motoracer.ini` `[Recomp]` (default `1`).
   - Added jump hooks (`0x40B526`, `0x40B6A0`, `0x4471AD` → `game_hook_demo_loading_ui`) so PS Vita keeps `"LOADING..."` and the animated loading wheel visible over `pagdem.lez` during demo loads.
   - Added `game::demo_active()` (`[0x4e9830] != 0`) so **Cross**, **Circle**, and **Start** all immediately exit a running attract-mode demo via `VK_ESCAPE`.
