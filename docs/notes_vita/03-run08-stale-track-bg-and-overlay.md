# 03 — Run 8: Stale Track Selection Background & Post-3D Overlays

Follow-up hardware run after caching `bg_tex` across mixed 2D/3D frames in `runtime/src/vita/d3d_vita.cpp`.

## Observations
1. **Stale Track Selection backdrop**: Keeping `bg_tex` cached across screens without invalidating
   on surface/version changes caused the previous Track Selection background to persist behind the
   3D bike on Bike Selection.
2. **Missing post-3D UI**: Moto Racer draws the Bike Selection comparison graphs, menu buttons, and
   Manual/Automatic selector onto the guest DirectDraw back buffer **after** 3D draws (`Lock`/`Blt`
   before `Flip`). Because those CPU writes happen after the 3D execute buffers finish, they must
   be diffed and composited on top of the 3D frame (`ov_tex`).

## Next Step
Snapshot `target` before 3D draws, upload `bg_tex`, and diff post-3D CPU writes into `ov_tex` (see
[04-run09-menu-fix-race-slowdown.md](04-run09-menu-fix-race-slowdown.md)).
