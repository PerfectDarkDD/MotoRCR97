# 01 — PS Vita Bring-Up & Core Hardware Quirks (Runs 1–6)

Initial native PS Vita (`arm-vita-eabi`, ARMv7-A Cortex-A9 + PowerVR SGX543MP4+) bring-up from
VitaSDK toolchain setup to booting Moto Racer with sound, music, and hardware-accelerated `vitaGL`.

## Memory, CPU & Runtime Model
- **Compact guest address space (`RECOMP_COMPACT_GUEST`)**: Vita is 32-bit ARM with no 4 GB `mmap`
  reservation. Guest memory lives in one 64-byte-aligned contiguous block allocated via
  `memalign(64, size)` (`RECOMP_GUEST_HEAP_KB = 32768`, `HOST_STACK_BYTES = 2 MB` via
  `sceKernelCreateThread("game", ...)`, `_newlib_heap_size_user = 96 MB`, plus unused `.text`
  donation via `donate_text_to_heap()`).
- **FPU & exceptions**: Cortex-A9 has hardware VFPv3-D32 (single + double precision), so
  `MOTORACER_FPU_FLOAT` stays `OFF` by default for bit-exact x87 double emulation. `RECOMP_SETJMP` /
  `RECOMP_LONGJMP` map to newlib `setjmp` / `longjmp` in `runtime/include/recomp.h`.
- **Startup clocks**: `runtime/src/core/main.cpp` boosts Vita clocks at startup (`444 MHz` ARM,
  `222 MHz` Bus, `222 MHz` GPU, `166 MHz` GPU Xbar).
- **Platform & SDL3 subset**: Implemented `runtime/src/platform/vita.cpp` (`VitaVirtualMemory`,
  `VitaExecution`, `VitaFileSystem`, `VitaPaths`, `VitaHostInfo`), `runtime/src/vita/sdl_vita.cpp`
  (`sceCtrl` + `sceAudioOut`), and `runtime/src/vita/gpu_vita.cpp` + `d3d_vita.cpp` (`vitaGL`).

## Core Vita Hardware Quirks Solved
1. **No OS-level `chdir` across `ux0:`**: `w32::host_path()` (`runtime/src/win32/support.cpp`) was
   anchored at `rt::image.game_dir`, and `VitaFileSystem` maintains a virtual `cwd_`. Fixed
   `DATA\DESIGN.BKF`, `tracks.cpp` (`LIST01.BPT`), and `winmm_cd.cpp` (`02.wav`..`13.wav`).
2. **Relative `textio.cpp` paths (`recomp_state.txt`, `registry.txt`)**: `rt::read_file()` /
   `rt::write_file()` (`runtime/src/core/textio.cpp`) were routed through `plat::host().fs.open()`
   so relative paths resolve against `VitaFileSystem`'s virtual CWD.
3. **Vita newlib `vfprintf` lacks C99 `%zu`**: `%zu` failed to consume its `size_t` argument,
   causing the following `%s` to dereference an integer inside `strlen()` (crash in `tracks.cpp`).
   Replaced `%zu` with `%u` + `static_cast<unsigned>(...)` across Vita-compiled runtime files.
4. **`sceAudioOut` port frequency rules**: `SCE_AUDIO_OUT_PORT_TYPE_MAIN` strictly requires
   `48000 Hz`, while `SCE_AUDIO_OUT_PORT_TYPE_BGM` accepts `44100 Hz`. `sdl_vita.cpp` exposes
   `48000 Hz` for DirectSound SFX and opens `PORT_TYPE_BGM` for `44100 Hz` CD audio WAV streams.
5. **Clean exit without `_free_r` crash**: `exit_process()` (`runtime/src/core/dispatch.cpp`)
   flushes stdio and calls `sceKernelExitProcess(code)` directly on `__vita__` instead of newlib's
   `_Exit()`.
6. **`vglInitExtended()` return value**: returns `GL_FALSE` (`0`) on normal native `960×544`
   success (only returning `GL_TRUE` when a requested resolution exceeded the display and had to be
   downscaled).
7. **Native Cg shaders in `vitaGL`**: `glCreateShader` must use `GL_CG_VERTEX_SHADER_EXT` /
   `GL_CG_FRAGMENT_SHADER_EXT` for raw Cg source (`GL_VERTEX_SHADER` / `GL_FRAGMENT_SHADER` invoke
   `vitaGL`'s GLSL→Cg translator).
8. **Vita-native screen modes**: `ddraw.cpp` and `game_hooks.cpp` expose Vita-tailored modes
   (`320×240`, `512×384`, `640×480` in 4:3, plus `640×360` and native `960×540` in 16:9), with
   first-run defaulting to `640×360` (16/9 mode on) instead of `1280×720`.
