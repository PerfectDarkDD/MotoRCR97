# 12 — Run 19: Name Entry, Race HUD Scaling & Performance/Replay Audit

Added gamepad Name Entry support and ported Race HUD scaling to `vitaGL`, while uncovering two
issues fixed in Run 20.

## Changes
- **Name Entry (Page `15` / `0x0f`, `f_00487bb0`)**: Mapped **Cross → `VK_SPACE`**, **Circle →
  `VK_BACK`**, and **Start → `VK_RETURN`** in `runtime/src/host/host_window.cpp` with per-button
  active-VK release tracking (`pad_btn_vk[]`). Verified working on hardware.
- **Race HUD Scaling (`runtime/src/vita/d3d_vita.cpp`)**: Ported `hud_record()` / `hud_apply()` from
  `d3d_gpu.cpp` with OpenGL ES NDC depth recovery and a `120×260` guest-px `game_sized` floor.

## Issues Exposed (`logs/run19/motoracer.log`)
1. **Per-frame HUD heap allocations**: `hud_record()` / `hud_apply()` triggered ~500 per-frame
   `malloc`/`free` calls (`q.verts.reserve` before early-out + `std::map` and temporary vectors),
   adding `~1.0–1.5 ms/frame` (`sub 3.2–4.3 ms`, dipping to `48–56 fps`).
2. **Replay regression (introduced in Run 15)**: `game::menu_page()` checked only
   `RD32(0x4dc0c4) != 0` without checking `RD32(pages)` (`menu_active`, `1` in menus, `0` in races).
   `frame_tick()` therefore called `restore_counter_after_finish("menu")` on the first frame after
   crossing the finish line and cleared `FINISH_CRUISE` (`[0x504ea0] = 0`). That caused
   `f_00412960` to repeatedly multiply `[0x5844d5]` (player max speed) by `0.8` on every
   victory-cruise frame and prevented `f_00411010` from restoring `[0x584429]` / `[0x5844d5]` when
   starting a Replay.

Both issues were resolved in
[13-run20-zero-alloc-hud-and-camera-hotkeys.md](13-run20-zero-alloc-hud-and-camera-hotkeys.md).
