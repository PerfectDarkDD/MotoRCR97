# 04 — Run 9: Menus Fixed, 3D Races Slowed Down

Implemented pre-3D `target` snapshotting + `bg_tex` upload and post-3D changed-pixel diffing into
`ov_tex` in `runtime/src/vita/d3d_vita.cpp`.

## Result
- **Fixed**: Name Entry, menu transitions, and Bike Selection (including comparison graphs, buttons,
  and Manual/Automatic selector) all rendered properly.
- **Regression**: Unconditionally snapshotting and uploading `target` whenever
  `!frame_clears_color_first()` hit every 3D race frame as well, because Moto Racer's 3D races also
  omit `D3DCLEAR_TARGET` (they overwrite the whole screen with skybox + track geometry).
- Every race frame paid a `600 KB` `memcpy` + `307,200`-pixel RGBA conversion + `1.2 MB`
  `glTexSubImage2D` upload, severely slowing down racing.

## Next Step
Gate backdrop uploads on actual CPU writes (`cpu_dirty`) so 3D races skip `bg_tex` uploads (see
[05-run10-cpu-dirty-gating.md](05-run10-cpu-dirty-gating.md)).
