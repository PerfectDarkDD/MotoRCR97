# Run 28 — Attract-Mode Demo Exit Controls & Desert Track AI LOD Fix

Run 28 verified all Run 27 persistence, audio (`16-bit / 22050 Hz / Stereo`), native `960×540`, `JOYPAD` default, and hidden `KEYBOARD` changes on real PS Vita hardware, and surfaced two attract-mode demo bugs.

## 1. Demo Pause / Exit Menu Broken on Gamepad

### Symptoms
- Pressing **Cross (`X`)** during an attract-mode demo automatically skipped to the next demo (`WEST_WAY` → `SNOW_RIDE`).
- Pressing **Circle** or **Start** opened the Demo Pause Dialog (`NEXT DEMO` / `EXIT DEMO` / `RESUME`), but pressing **Cross** could not confirm `EXIT DEMO` (it closed the menu instead).

### Root Cause (`game.EXE` disassembly + `host_window.cpp`)
1. `f_0043151d` (`VK_ESCAPE` during a demo) calls `f_00436420(1)` to open the Demo Pause Dialog at `[0x4e8904]` with three buttons:
   - Button 1 (focused by default at `0x437234`): **`NEXT DEMO`** (`0x437680` → `0x4e8918 |= 0x120000`)
   - Button 2: **`EXIT DEMO`** (`0x4376d0` → `0x4e8918 |= 0xA004` → returns to Main Menu)
   - Button 3 (hotkey `0x1b` = `VK_ESCAPE` at `0x436f6e`): **`RESUME DEMO`** (`0x437ae0`)
2. `game::demo_active()` only checked `menu_page() < 0 && RD32(0x4e9830) != 0` without checking `RD32(0x4e8904) == 0`. While the Demo Pause Dialog was open, pressing **Cross** was still intercepted by `host_window.cpp` and turned into `VK_ESCAPE`, matching Button 3 (`RESUME DEMO`) instead of confirming `EXIT DEMO`.
3. While paused with `INPUT_DEVICE` = `4` (`JOYPAD`, Vita default) or `2` (`JOYSTICK`), the race loop (`0x47da5f..0x47da7e`) calls `0x411a10()` every frame, which polls `joyGetPosEx` and posts `WM_KEYDOWN(VK_RETURN)` on any `0 -> 1` edge of `JOY_BUTTON1` (`Cross`, tracked in `[0x4dbe34]`). Opening the Demo Pause Dialog with **Cross** left `Cross` held into the next frame while `[0x4dbe34]` was still `0`, causing `0x411a10()` to immediately post `VK_RETURN` and activate focused Button 1 (`NEXT DEMO`).
4. Because `0x411a10()` polls `joyGetPosEx` every frame while `[0x4e8904] != 0`, `game_reads_pad()` remained `true`, suppressing `Circle`'s `back_button(down, false)` inside pause dialogs.

### Fix
- `runtime/src/game/game_hooks.h` / `game_hooks.cpp`:
  - Gated `game::demo_active()` on `RD32(0x4e8904) == 0`.
  - Added `game::pause_dialog_active()` (`menu_page() < 0 && RD32(0x4e8904) != 0`).
  - Added `game::demo_suppress_confirm_edge()` to seed bit 0 in `[0x4dbe34]` when `Cross` opens the Demo Pause Dialog so holding `Cross` does not fire a spurious `VK_RETURN` on `NEXT DEMO`.
- `runtime/src/host/host_window.cpp`:
  - `Cross`, `Circle`, and `Start` cleanly open the Demo Pause Dialog while `game::demo_active()` is true (calling `demo_suppress_confirm_edge()` for `Cross`).
  - Inside the dialog (`game::pause_dialog_active()`), `Cross` confirms the selected button (`EXIT DEMO`, `NEXT DEMO`, `RESUME`), and `Circle` sends `VK_ESCAPE` with `always = true` to close/resume.

## 2. Desert Track (`WEST_WAY`) Opponents Teleporting in Attract Mode

### Root Cause (`logs/run28/motoracer.log` + `game_hook_ai_lod()`)
- At Vita's default `DrawDistance = 1.5`, `WEST_WAY` (`ile02`, wide-open desert) has `LenBPlane = 27000`, so opponents remain drawn out to `2 × LenBPlane = 54,000` (vs. `21,000` on `SNOW_RIDE`).
- `game_hook_ai_lod()` used a hardcoded `r1 = 40000` measured only from `l.player` and ran during pre-recorded attract demos/replays (`[0x4e9830] != 0` / `[0x4e9834] == 1`).
- During the `WEST_WAY` demo, Moto Racer cuts to distant trackside/opponent cameras far from `l.player`. Opponents right in front of the camera were throttled to 5–10 Hz (`100–200 ms` steps), freezing between updates and jumping past `fixed_step.cpp`'s `1500`-unit teleport threshold while desyncing from the track.

### Fix
- `runtime/src/game/game_hooks.cpp` (`game_hook_ai_lod`):
  - Bypass AI LOD throttling completely during attract-mode demos and replays (`RD32(0x4e9830) != 0 || RD32(0x4e9834) == 1`).
  - For live races, scale `r1` by `std::max(1.f, settings::get().draw_distance)` (`r2 = std::max(l.r2, r1 * 2.f)`) and use the minimum distance to both `l.player` and the active camera (`0x5161c0 + RD32(0x4dc0f8) * 0x238 + 0x98`) so no visible opponent is ever throttled.
