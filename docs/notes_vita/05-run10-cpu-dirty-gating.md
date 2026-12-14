# 05 — Run 10: Gating on `cpu_dirty` Restores Race Speed, Reverts Menus

Attempted to avoid per-frame backdrop uploads during 3D races by gating `bg_tex` uploads strictly
on `cpu_dirty` in `runtime/src/vita/d3d_vita.cpp`.

## Result
- **Fixed**: 3D races became smooth again with zero unnecessary `bg_tex` uploads.
- **Regression**: Name Entry and Bike Selection reverted to black backgrounds.

## Root Cause
Name Entry and Bike Selection draw their 2D background onto the DirectDraw back buffer *before*
`set_target(back)` is called — and `set_target()` was unconditionally resetting `cpu_dirty = false`,
discarding the dirty flag before the 3D execute buffer ran.

## Next Step
Investigate how `ddraw.cpp` (`S_Flip`, `back->version`) and `game.EXE` lock/unlock/flip the back
buffer across menu and race frames (see
[06-run11-flip-version-and-lock-analysis.md](06-run11-flip-version-and-lock-analysis.md)).
