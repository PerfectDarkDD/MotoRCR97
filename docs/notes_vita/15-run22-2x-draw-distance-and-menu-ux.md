# 15 — Run 22: Verified `2×` Draw Distance + 24 Rivals & Gamepad Menu/Podium UX Fixes

Verified the relocated 65,536-vertex pool under a full 24-rival race + replay at `960×540` with
`DrawDistance = 2 x`, and fixed 4 remaining gamepad menu/podium blind spots.

## Hardware Verification (`logs/run22/motoracer.log`)
- Confirmed `memory: 1496 KB ... added to the guest heap` with the relocated vertex pool intact.
- Full 24-rival race + Replay at `960×540` with `DrawDistance = 2 x` (`9,001` logic steps, `7,247`
  draw-only frames): **`50–59.9 fps`** open/mid racing & replay, `32–34 fps` on the 690–710 draw
  start grid, zero `vertex pool:` warnings, zero errors, clean `code 0` exit.

## Gamepad UX Fixes (`game_hooks.h/.cpp`, `host_window.cpp`)
1. **Bike Select (`Page 10`) `AU`/`MT` toggle**: `R1` and `L1` invoke
   `game::bike_select_toggle_gearbox()`, triggering mouse-only buttons `4`/`5` natively via
   `[menu + 0x18]` to toggle `[0x4dc0a0]`, redraw sprites, and keep cursor focus on Start.
2. **Podium / Trophy skip with `Circle`**: `Circle` (`EAST`) skips the in-race post-finish cruise &
   trophy celebration (`[0x504ea0]` / `[0x4f15f4]`, bypassing `game_reads_pad()`), the 3D Podium
   (`Page 24`, bypassing `game_reads_pad()`), and Championship trophy/unlock banners (`Pages 16–18`,
   mapping `Circle` → `VK_RETURN`).
3. **TOP 5 Initials (`Page 9`) 3rd character**: Removed the premature `RD32(0x540070) < 3` cutoff
   from `initials_entry_active()` (also covering best-lap flag `[0x540cb8]`), added zero-lag
   in-place queue updates + Left Stick initials support, and kept the 3rd character editable on
   Up/Down until **Cross** confirms and saves (`0x0D`).
4. **Best Times list (`Page 9`) instant focus**: Added `top5_frame_tick()` to clear
   `MENU_MOUSE_MODE` (`[menu + 4] = 0`) immediately on entry (so `f_0044d540` accepts `WM_CHAR` on
   the very first D-pad press) and auto-focus **Continue** (`[menu + 0x10] = 0`) whenever initials
   aren't active (plus `Circle` → Continue in Single Race / Time Attack).
