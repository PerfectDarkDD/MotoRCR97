# 06 — Run 11: `S_Flip` Version Bump & `game.EXE` Lock/Flip Analysis

Attempting to infer CPU dirtiness from `back->version != 0` inside `set_target()` regressed both
menus (black backgrounds) and 3D races (slow). Disassembly of `game.EXE` revealed the exact
lifecycle of the back buffer.

## Root Cause Analysis
1. **Why races slowed down**:
   - `ddraw.cpp`'s `S_Flip()` increments `back->version++` on every flip.
   - `d3d.cpp`'s `parse_execute()` calls `set_target(back)` on every execute buffer.
   - Because `set_target()` did not early-return when `target == s` and unconditionally set
     `cpu_dirty = (s->version != 0)`, **every single race frame** ran the full `600 KB` snapshot +
     `307,200`-pixel RGBA conversion + `1.2 MB` `bg_tex` upload.
2. **Why menus went black**:
   - Disassembly of `game.EXE` (`0x49a160` / `0x49a5a0` / `0x49b0e0` with `-DoRealLock`) showed
     that Moto Racer locks `back` before 2D drawing and unlocks *after* 3D draws.
   - On static 3D screens like Bike Selection, `S_Flip()` swaps `back->mem` to the untouched/black
     flip buffer on alternating frames while bumping `back->version++`, causing Run 11's
     `version`-triggered upload to overwrite `bg_tex` with the black flip buffer.

## Fix Direction
Track actual CPU writes separately from `S_Flip` buffer swaps, early-return in `set_target()` when
the target surface is unchanged, and only upload `bg_tex` / diff `ov_tex` when real CPU 2D writes
occurred (verified in [07-run12-menus-and-16-9-racing.md](07-run12-menus-and-16-9-racing.md)).
