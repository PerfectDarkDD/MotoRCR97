# 17 — PS Vita Sleep/Resume Handling (Music, Logging & Mid-Race Auto-Pause)

Implemented clean PS Vita sleep/resume recovery for streaming CD audio, runtime logging, and
in-progress races.

## Root Cause
Vita OS unmounts `ux0:` and invalidates open file descriptors during Sleep:
- `WavTrack` (`runtime/src/win32/winmm_cd.cpp`) kept a single `FILE *` per track until track change,
  so `fread()` returned `0` after wakeup and filled the audio buffer with silence until switching
  menu ↔ race.
- `motoracer.log` (`runtime/src/core/dispatch.cpp`) suffered the same stale-fd failure on wakeup.

## Fix
- **Self-healing `WavTrack` (`runtime/src/win32/winmm_cd.cpp`)**: Detects broken/invalidated fds
  (`ferror(f)` or `got == 0` before `data_len`), keeps playback position `pos`/`frame_carry` frozen
  (no advancing through silence), closes the stale handle, and retries `fopen()` + `fseek()` every
  `150 ms` until `ux0:` finishes remounting, resuming seamlessly from the exact timestamp (0 MB
  extra RAM).
- **Vita power callback & `sceAudioOut` guard (`runtime/src/vita/sdl_vita.cpp`)**: Registers a
  lock-free `scePowerRegisterCallback` thread (`SCE_POWER_CB_*_SUSPEND` / `RESUME` /
  `AFTER_SYSTEM_RESUME`), proactively releases the track handle on suspend, and on resume (debounced
  1 s) reopens `motoracer.log` in append mode (`rt::reopen_log_file()`), schedules track reopen
  (`w32::cd_audio_on_resume()`), and triggers mid-race auto-pause (`w32::request_race_pause()`).
  `audio_thread()` also handles negative `sceAudioOutOutput()` returns and reopens
  `SCE_AUDIO_OUT_ERROR_INVALID_PORT` if needed.
- **Mid-race auto-pause (`runtime/src/host/host_window.cpp`)**: On wakeup during an active unpaused
  race (`menu_page() < 0 && !finish_celebration_active()`), taps `VK_ESCAPE` for 80 ms on the first
  live race frame to open the Pause menu cleanly (no-op in menus, already-paused races, or finish
  celebrations).

*(Follow-up post-sleep `.BKP` sprite archive handle recovery is documented in
[19-run26-vitafile-self-healing-and-practice.md](19-run26-vitafile-self-healing-and-practice.md).)*
