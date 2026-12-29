# Run 30 — Replay Determinism with AI LOD

Run 30 verified on real PS Vita hardware that both Run 28 attract-mode demo fixes work cleanly (`WEST_WAY` and `SNOW_RIDE` run with zero opponent teleporting, and the Demo Pause/Exit Menu confirms cleanly with Cross/Circle/Start), and surfaced a subtle Lap 4 replay divergence during a 4-lap race replay.

## Root Cause
In Run 28's `game_hook_ai_lod()` update (`runtime/src/game/game_hooks.cpp`), two changes made user race replays simulate distant AI bikes differently from the live race that recorded them:
1. Bypassing AI LOD when `RD32(0x4e9834) == 1` (`REPLAY_MODE`) ran distant AI opponents at 30 Hz during the replay even though they ran at 10 Hz / 5 Hz during the live race (`DEMO_ACTIVE == 0`).
2. Measuring `d2` against the active camera (`0x5161c0[0x4dc0f8] + 0x98`) depended on camera placement, which differs between the player's live camera and replay TV/trackside cameras.

Over 4 laps, that tiny difference shifted an opponent bike slightly at a Lap 4 collision point, causing the replay bike to glance off instead of falling and diverging the end of the replay.

## Fix
- `runtime/src/game/game_hooks.cpp` (`game_hook_ai_lod`):
  - Bypass AI LOD **only** for pre-recorded attract-mode demos (`RD32(DEMO_ACTIVE) != 0`), never for user race replays (`REPLAY_MODE == 1 && DEMO_ACTIVE == 0`).
  - Measure distance solely from `l.player` (removing active-camera distance) and keep the original `r1 = 40,000` / `r2 = 80,000` thresholds in live races/replays to preserve maximum live-race FPS (~1.5 fps gain on Speed Bay vs. `r1 = 60,000` in Run 31).
  - Live races and their replays now execute the exact same AI LOD update schedule on every logic step, while attract demos remain full-rate and teleport-free.
