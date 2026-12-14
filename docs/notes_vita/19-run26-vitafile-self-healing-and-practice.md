# 19 — Run 26: Post-Sleep `.BKP` Crash Fix (`VitaFile` Self-Healing) & Practice Controls

Fixed a post-sleep menu crash caused by invalidated `ux0:` file descriptors on Moto Racer's open
`.BKP` sprite archive handles, and added native gamepad controls for Practice Laps and Time Attack.

## Post-Sleep Menu Crash (`logs/run26/motoracer.log.1`)
- **Root cause**: After PS Vita sleep/resume, `WavTrack` and `motoracer.log` recovered cleanly, but
  Moto Racer's already-open `.BKP` sprite archive handles (wrapped in `BufferedReadFile` over
  `VitaFile`) held invalidated `ux0:` fds. Entering Practice mode called `SetFilePointer`/`ReadFile`
  on handle `0x4a8`, `VitaFile::seek`/`read` returned `-1`, and `f_0043eb00` (sprite unpacker, which
  does not check `ReadFile`'s return value) read uninitialized heap garbage (`0x18010000` bytes) and
  aborted with `FATAL: guest heap exhausted (request 402718720)`.
- **Fix (`runtime/src/platform/vita.cpp`)**: Made `VitaFile` store its resolved path, masked open
  flags (`~(O_CREAT | O_TRUNC | O_EXCL)`), and logical offset `pos_`, and transparently reopen +
  re-seek (retrying up to `25 × 100 ms` while `ux0:` remounts) whenever `read()`, `write()`,
  `seek()`, `truncate_at_position()`, or `info()` encounters a dead fd. `VitaFileSystem::open()`
  also retries transient `ENODEV`/`EIO` during remount (never `ENOENT`).

## Practice Menu Controls (`game_hooks.h/.cpp`, `host_window.cpp`)
On Track Select in Practice mode (`Page 6`, `f_00448110`, `[0x4dc094] == 0`):
- **`L` / `R`** (`LEFT_SHOULDER` / `RIGHT_SHOULDER`): trigger native `-` / `+` lap buttons
  (`5` / `6`, clamping `[0x4dc074]` in `1..8`).
- **`Triangle`** (`NORTH`, unmapped in menus): triggers mouse-only Time Attack button `7`
  (`[0x4dc148] ^= 1` whenever current laps `<=` track default laps `[track + 0x12c]`).
