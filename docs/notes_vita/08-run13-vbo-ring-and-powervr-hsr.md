# 08 — Run 13: Triple-Buffered VBO/IBO Ring & PowerVR HSR (Locked 60 fps)

Major GPU submission and shader optimization pass in `runtime/src/vita/d3d_vita.cpp`, bringing full
`640×360` 16:9 races to a locked 60 fps on real PS Vita hardware.

## Changes
- **Triple-buffered persistent GPU VBO/IBO ring**: Replaced client-side `glDrawElements` arrays with
  triple-buffered VBOs + IBOs (`glGenBuffers(3, ...)` + `glBufferSubData`), eliminating `vitaGL`'s
  per-draw vertex array scanning and re-copying across hundreds of draws per frame.
- **Discard-free opaque PowerVR HSR Cg shaders**: Split opaque world draws into two discard-free Cg
  shaders (`OpaqueTex` and `OpaqueFlat`, with contiguous attributes `in_pos=0, in_color=1, in_uv=2,
  in_spec=3`) so PowerVR SGX543MP4+ keeps hardware Hidden Surface Removal (HSR) active instead of
  punch-through mode on occluded scenery (boats, buildings, gas stations), and skips fragment
  uniform uploads.
- **Removed stale `bg_tex` blit**: Disabled stale `bg_tex` blitting in `present_blt()`
  (`allow_cached_bg = false`) so 16:9 races report `bg_blit 0`.

## Hardware Verification (`logs/run13/motoracer.log`)
- Locked **`58.5–60.0 fps`** across full races including heavy 3D scenery (`sub 1.9–3.5 ms`,
  `swap 0.2 ms`, `bg_up 0 bg_blit 0 ov_up 0`).
- Exposed a replay desynchronization bug when watching a Replay after finishing a race (addressed in
  [09-run14-deterministic-replays.md](09-run14-deterministic-replays.md)).
