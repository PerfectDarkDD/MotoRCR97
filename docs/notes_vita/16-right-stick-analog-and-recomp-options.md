# 16 — Bindable Right Stick, Continuous Analog Throttle/Brake & Recomp Menu Options

Extended the PS Vita Right Stick from fixed utility hotkeys to a fully bindable driving control with
true continuous analog Accelerate/Brake and automatic conflict protection in **Options › Recomp**.

## Changes
- **Bindable Right Stick (`runtime/src/win32/winmm_joy.cpp`, `user32.h`, `game_hooks.cpp`)**:
  - Raised Vita `NUM_BUTTONS` to `14` (`10 = R-Stick Up`, `11 = R-Stick Down`, `12 = R-Stick Left`,
    `13 = R-Stick Right`), using dominant-axis selection (`20000` threshold) during Controller
    Config and `16384` in races.
  - Added native labels via `pad_input_label()` and updated `decode_joy_input()` to scan all 14
    buttons. Persists cleanly in `CONFIG.BPT` and remains distinct from Left Stick (`-2..-5`).
- **True Analog Accelerate & Brake (`recompiler/recomp/translate.py`, `recomp.h`, `game_hooks.cpp`)**:
  - Added `GAME_HOOK` `game_hook_joy_analog_y` at `0x411E63` (end of `f_00411b30`, before bike copy
    and replay recording).
  - When `CONTROLLER == JOYSTICK (2)` and Accelerate or Brake is bound to `10..13`, injects linearly
    rescaled continuous analog deflection (past `DEADZONE = 4000`) into `[0x51bcf8]` (`0x8000 - s`
    throttle / `0x8000 + s` brake, respecting start-grid gate `[0x5429b0]` and brake priority over
    throttle).
- **Configurable Recomp Menu + Conflict Protection (`settings.h/.cpp`, `recomp_menu.cpp`, `host_window.cpp`)**:
  - Added `R-STICK UP`, `R-STICK DOWN`, `R-STICK LEFT`, `R-STICK RIGHT` rows to **Options › Recomp**
    (cycling `FPS INFO` / `REAR VIEW` / `TURN SIGNS` / `TRACK MAP` / `OFF`, saved in `motoracer.ini`
    as `RightStickUp/Down/Left/Right`).
  - Any direction assigned in Controller Config (`BINDINGS` at `0x53eae0`) is automatically cleared
    to `OFF` in `motoracer.ini`, shown as disabled **`JOYPAD MAPPED`** (skipped by Up/Down cursor
    navigation) in the Recomp menu, and suppressed in `host_window.cpp` so a Right Stick direction
    never fires two actions at once.
