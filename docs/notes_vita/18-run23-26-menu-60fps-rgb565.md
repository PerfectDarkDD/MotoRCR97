# 18 — Runs 23–26: Triple-Buffered Native `RGB565` Direct GPU Uploads (60 fps Menus)

Eliminated CPU RGB565→RGBA8888 expansion and single-texture `glTexSubImage2D` stalls in `vitaGL`,
bringing pure-2D menus and Bike Select from ~21–27 fps up to a locked 59.9 fps.

## Root Cause (`logs/run23/motoracer.log`)
- Pure-2D menus ran at `~26.6 fps` (`133 cpu / 5s`) and Bike Select at `~20.8 fps`
  (`sub 30.6 ms`, `bg_up 105`).
- Every menu frame expanded `640×480` RGB565 → `1.23 MB` RGBA8888 on the CPU and called
  `glTexSubImage2D` on a **single** in-flight `GLuint` texture (`bg_tex` / `sw_tex`), triggering
  `vitaGL`'s per-frame `gpu_alloc_mapped_aligned_for_gpu` + old-texture copy + new-texture copy +
  deferred `vgl_free` (~5.5 MB/frame total memory traffic).

## Fix (`host_gpu.h`, `host_video.cpp`, `gpu_vita.cpp`, `d3d_vita.cpp`)
- Enabled `host::gpu::present_rgb16()` on `__vita__` with triple-buffered native PowerVR `RGB565`
  (`GL_RGB` / `GL_UNSIGNED_SHORT_5_6_5` → `SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB`) textures updated via
  direct `memcpy` into `vglGetTexDataPointer(GL_TEXTURE_2D)`, plus triple-buffered `present_rgba()`
  fallback and a 5-second `gpu vitaGL 2D` timing log line (`fps`, `up+draw ms`, `swap ms`).
- Upgraded `d3d_vita.cpp` `bg_tex[3]` to triple-buffered native `RGB565` (`vglGetTexDataPointer`
  direct copy serving as both GPU backdrop and pre-3D snapshot for post-3D UI diffing, eliminating
  `pre3d_snap` + `rgba_scratch` + `glTexSubImage2D` stalls) and `ov_tex[3]` to triple-buffered
  direct `RGBA8`, preserving all backdrop/overlay correctness with zero screen bleed.

## Hardware Verification (`logs/run26/motoracer.log`)
- Pure-2D menus jumped from `26.6 fps` to **locked `59.8–59.9 fps`** (`up+draw 2.6 ms`,
  `swap 0.1–0.2 ms`).
- Bike Select jumped from `20.8 fps` (`sub 30.6 ms`) to **locked `59.9 fps`** (`sub 4.8–4.9 ms`).
