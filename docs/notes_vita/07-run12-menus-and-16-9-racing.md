# 07 — Run 12: Verified Menus & Smooth `640×360` 16:9 Racing

Real PS Vita hardware run verifying the fixed CPU-dirty tracking and backdrop/overlay separation in
`runtime/src/vita/d3d_vita.cpp`.

## Hardware Results
- **Menus**: Name Entry, Bike Selection (3D bike + 2D backdrop + post-3D graphs/buttons), and menu
  transitions all rendered cleanly.
- **3D races (`640×360` 16:9)**: Confirmed `bg_up 0 ov_up 0 pre_sync 0 post_w 0` during racing,
  reaching **`31–40.8 fps`** on open road.

## Remaining Bottlenecks Identified
1. **Heavy 3D scenery dips (`16–24 fps`)**: Dense geometry sections (boats, buildings, gas stations,
   start grid) stalled due to client-side `glDrawElements` array scanning in `vitaGL` and
   alpha-test `discard` disabling PowerVR SGX543MP4+ hardware Hidden Surface Removal (HSR) on opaque
   world geometry.
2. **Stale `bg_tex` blit**: `present_blt()` was still blitting a stale frame-0 `bg_tex`
   (`bg_blit == gpu_frames`) on every 16:9 race frame.

## Next Step
Switch to triple-buffered persistent VBOs/IBOs, split opaque draws into discard-free Cg shaders for
PowerVR HSR, and disable stale `bg_tex` blits during races (see
[08-run13-vbo-ring-and-powervr-hsr.md](08-run13-vbo-ring-and-powervr-hsr.md)).
