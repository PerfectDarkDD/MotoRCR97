# 11 — Run 18: Controller Config Gamepad Auto-Advance, Vita Labels & `JOYPAD` Persistence

Made **Options › CONTROLLER › config** (Page `12`) fully usable with the PS Vita gamepad without a
mouse or keyboard, added native PlayStation button labels, and fixed `JOYPAD` mode persistence.

## Root Cause
- On Page `12` (`0x0c`, `f_00444f30`), all 7 control rows have `nav = 0xFFFFFFFF` (mouse-only) and
  `[0x53f790]` never advances after a joystick input is bound.
- Continuous `joyGetPosEx` polling sets `game_reads_pad() = true` and blocks gamepad menu
  navigation, while `f_00409eb0` enters the page in mouse mode (`[menu + 4] = 1`).
- Additionally, `game_hook_input_loaded()` previously forced `CONTROLLER = 4` (`JOYPAD`) back to
  `2` (`JOYSTICK`) on startup.

## Fix
- **`ConfigBind` state machine (`runtime/src/game/game_hooks.cpp`, `winmm_joy.cpp`, `host_window.cpp`)**:
  - Hooked `joy_config_filter` and `controller_event` for Page `12`.
  - Ignores held buttons on entry and between rows (`wait_release`), masks `Start` out of
    `joyGetPosEx`, validates inputs against `f_00444f30`'s native rules, clears mouse mode
    (`[menu + 4] = 0`), and auto-advances `[0x53f790]` + `[menu + 0x10]` through rows `0..6`.
  - Highlights **Accept** (`item 0`, `row 7`) once all 7 controls are filled (**Cross** / **Circle**
    / **Start** saves and returns to Options; **D-pad Up/Down** restarts at Row 0).
- **Native Vita button labels (`runtime/src/win32/winmm_joy.cpp`)**: Updated `pad_input_label()` on
  `__vita__` to show `L` / `R` / `Select` / `Start` and arrows for `-4`/`-5`.
- **`JOYPAD` persistence**: Relaxed `game_hook_input_loaded()` to preserve both `JOYSTICK (2)` and
  `JOYPAD (4)` across restarts.

## Hardware Verification (`logs/run18/motoracer.log`)
Remapping all controls, saving, racing, closing, reopening, and racing again preserved custom
bindings and controller mode cleanly.
