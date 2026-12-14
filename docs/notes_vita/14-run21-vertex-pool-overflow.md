# 14 — Run 21: Fixing Replay Crash (`0xfffffd6b`) from Vertex Pool Overflow

Resolved a crash during dense `DrawDistance = 2 x` 16:9 replays caused by the original 8,000-vertex
pool overflowing into the PE Import Address Table (IAT).

## Root Cause (`logs/run21/motoracer.log.1`)
- Because PS Vita defines `RECOMP_COMPACT_GUEST`, `runtime/include/recomp.h` had kept the PSP's
  un-relocated 8,000-vertex pool at `0x006d20d8..0x00708bd8`.
- With `DrawDistance = 2 x` at `960×540` (16:9), a dense replay frame transformed >8,714 vertices
  (earlier peaking at `6117 / 8000`) and overran past `0x00708bd8` into the PE IAT.
- Vertex `#8714`'s `screen_y` (`+0x14`, `-661 = 0xfffffd6b`) landed directly on the
  `WINMM!timeGetTime` IAT slot (`0x0070da04`), causing `f_00459fd0` to jump to `0xfffffd6b` and
  abort via `rt::fatal()`.

## Fix
- `runtime/include/recomp.h`: enabled the relocated 65,536-vertex pool
  (`RECOMP_VERTEX_POOL = 0x00800000`, `1.75 MB`, matching Desktop) on `__vita__`.
- `runtime/include/runtime.h`: expanded `EXT_HI` / `HEAP_LO` to `0x009C0000` on `__vita__`.
- `runtime/src/core/memory.cpp`: guarded `donate_text_to_heap()` with compile-time `static_assert`
  checks so `RECOMP_VERTEX_POOL` is never donated to the guest heap.
- `runtime/src/core/dispatch.cpp`: aligned `rt::fatal()` on `__vita__` with `exit_process()`
  (`fflush(nullptr); sceKernelExitProcess(1)`).

Verified on hardware in [15-run22-2x-draw-distance-and-menu-ux.md](15-run22-2x-draw-distance-and-menu-ux.md).
