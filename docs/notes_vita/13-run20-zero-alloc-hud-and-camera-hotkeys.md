# 13 — Run 20: Zero-Allocation HUD Scaler, Replay Fix & In-Race Camera/Right-Stick Hotkeys

Fixed the Run 19 replay regression and HUD allocation overhead, and added PS Vita in-race camera and
Right Stick utility hotkeys.

## Changes
- **Replay sync fix (`runtime/src/game/game_hooks.cpp`)**:
  - Updated `menu_page()`, `initials_entry_active()`, and `on_joy_config_page()` to check
    `RD32(pages) != 0` (`menu_active`).
  - Stopped `restore_counter_after_finish()` from clearing `FINISH_CRUISE` (`0x504ea0`) so Moto
    Racer's `f_00411010` always restores player physics and full bike speed on Replay start.
- **Zero-allocation HUD scaler (`runtime/src/vita/d3d_vita.cpp`)**:
  - Added fast vertex-0 `sz` early-out in `hud_record()` before touching containers.
  - Replaced per-quad `std::vector` with a persistent flat `hud_vert_pool`, and replaced `std::map`
    and temporary vectors in `hud_apply()` with persistent flat vectors (0 heap allocations/frame).
- **In-race camera & utility controls (`game_hooks.h/.cpp`, `host_window.cpp`, `settings.h/.cpp`, `recomp_menu.cpp`)**:
  - **`Select` (`SDL_GAMEPAD_BUTTON_BACK`)**: Defaults to **`CAMERA`** on PS Vita (configurable via
    **Options › Recomp › SELECT BUTTON**: `CAMERA` / `SPEEDOMETER`, saved as `SelectButton` in
    `motoracer.ini`). Cycles all 5 views in live races (4 external/chase views via `F5` +
    First-Person Cockpit via `F6`) and 4 views (`F5`) in replays, while respecting manual driving
    bindings on `Select`.
  - **Right Stick in-race hotkeys** (active during races/replays only): **Down** = hold Rear View
    (`Tab`), **Up** = FPS & resolution info (`Shift+F1`), **Left** = Turn warning signs (`F8`),
    **Right** = Track map / arrow trail (`F9`).

## Hardware Verification (`logs/run20/motoracer.log`)
~15-minute multi-race + replay session (`27,001` logic steps, `26,452` draw-only frames) at native
`960×540` with both `1.50x` and `2.00x` HUD scale ran locked at **`58.9–60.0 fps`**
(`sub 2.3–3.4 ms`, `swap 0.2 ms`, `bg_up 0 bg_blit 0 ov_up 0`; 427–452 draw start grid improved from
`48.3–49.7 fps` to `53.9–55.7 fps`), with faithful replays, working camera & Right Stick controls,
zero errors, and clean exit (`code 0`).
