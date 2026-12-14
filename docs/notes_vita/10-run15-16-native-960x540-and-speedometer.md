# 10 — Runs 15–16: Native `960×540` at 60 fps & Speedometer Restore

Verified native PS Vita `960×540` (16:9) racing at 60 fps and fixed an original 1997 Moto Racer bug
that permanently hid the speedometer after exiting a victory cruise early.

## Speedometer Root Cause (Original 1997 Bug)
- Crossing the finish line (`f_00412960` at `0x4129c9`) saves `ShowCounter` (`[0x4f0dc8]`) into
  `[0x4dbe38]`, sets `[0x504ea0] = 1` (post-race victory cruise), and temporarily sets
  `ShowCounter = 0`.
- Exiting back to the menus before the podium finishes leaves `ShowCounter = 0`:
  - Quitting writes `ShowCounter = 0` permanently into `data/CONFIG.BPT` (`0x42dd86`).
  - Starting a new race clears `[0x504ea0] = 0` in `f_00410120` (`0x410258`) without restoring
    `ShowCounter` (observed starting at `logs/run7/motoracer.log:1688`).

## Fix
- `runtime/src/game/game_hooks.cpp`: tracked the temporary victory-cruise hide and restored
  `ShowCounter` from `[0x4dbe38]` on returning to menus (`game::frame_tick()` when
  `menu_page() >= 0`) or starting a new race (`game_hook_race_start()`).
- `runtime/src/game/recomp_menu.cpp`: added a **`SPEEDOMETER`** (`DIALS` / `DIGITAL` / `HIDDEN`)
  row to **Options › Recomp**, alongside the existing in-race **Select** (`F7`) toggle.

## Hardware Verification
- `logs/run15/motoracer.log`: native **`960×540`** locked at **`59.7–60.0 fps`** (`sub 2.0–3.3 ms`).
- `logs/run16/motoracer.log`: speedometer restore and Recomp menu option verified working.
