# 02 — Run 7: Missing Bike Selection Background

First hardware observation of Moto Racer's mixed CPU 2D + Direct3D 3D rendering on PS Vita.

## Context
Moto Racer mixes CPU 2D drawing into the guest DirectDraw back buffer (`target`) with Direct3D 3D
draws on the **Name Entry** and **Bike Selection** screens, while **3D races** draw everything
(skybox, track, bikes, HUD) via Direct3D without calling `D3DCLEAR_TARGET` (only
`D3DCLEAR_ZBUFFER`).

## Observation (`d3d_vita.cpp`)
- On Bike Selection, the game draws its 2D background on the CPU once and then only clears the
  Z-buffer on subsequent frames while rotating the 3D bike/rider.
- Clearing `GL_COLOR_BUFFER_BIT` every frame without re-blitting the uploaded 2D backdrop texture
  (`bg_tex`) left the 3D bike and rider rendering over solid black.

## Next Step
Preserve and re-blit `bg_tex` behind 3D draws on mixed 2D/3D screens (see
[03-run08-stale-track-bg-and-overlay.md](03-run08-stale-track-bg-and-overlay.md)).
