# 09 — Run 14: Deterministic 60 fps Replays

Fixed replay desynchronization on 60 fps / 30 Hz fixed-step races without affecting live race
performance.

## Root Cause
- `game_hook_step_gate` previously ran at `0x47d790` — *after* `0x47d785: call [esi + 0x10]`
  (`0x4116f0`).
- In 60 fps races with 30 Hz fixed-step logic, `0x4116f0` recorded real `~16 ms` entries on every
  frame (including draw-only frames) *before* `fixed_step` overwrote `[0x4e980c]` with `33/34 ms`.
- During Replay playback, `0x4116f0` popped and discarded recorded entries on draw-only frames.
- Secondary drift also came from unreset `ai_lod` / `ai_speed` / `[0x4dc150]` smoothed-time state
  between live race end and replay start.

## Fix
- Moved `game_hook_step_gate` in `recompiler/recomp/translate.py` to `0x47d781` (right *before*
  `call [esi + 0x10]`, preserving 60 fps pause/replay UI at `0x4126a0`/`0x4121e0`).
- Updated `runtime/src/game/fixed_step.cpp` to set `33/34 ms` before recording and peek each replay
  frame's recorded `dt` from `0x558aa8` (`RD32(0x558aa8 + idx * 8) >> 24`).
- Added `game_hook_race_start` at `0x411309` to reset `ai_lod`, `ai_speed` carry/seen tables, and
  `fixed_step` smoothed time `[0x4dc150]` identically for live races and replays — keeping 30 Hz
  logic, 60 fps interpolated rendering, and `AiLod=1` unchanged.

## Hardware Verification (`logs/run14/motoracer.log`)
- Faithful, smooth replays locked at **`59.9–60.0 fps`** with exact ~1:1 fixed-step pacing
  (`5401 -> 7201` logic steps, `5375 -> 7182` draw-only frames).
