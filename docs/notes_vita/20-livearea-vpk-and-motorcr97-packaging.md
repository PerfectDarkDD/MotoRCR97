# 20 — LiveArea, 4-Page Digital Manual, `MotoRCR97.vpk` & `ux0:data/MotoRCR97/`

Added full PS Vita LiveArea artwork, a built-in 4-page Digital Manual, a default `livearea/` asset
directory, `MotoRCR97` VPK/bubble naming, and migrated the Vita storage folder to
`ux0:data/MotoRCR97/`.

## LiveArea, Splash & Digital Manual
- Added open-source `a1` LiveArea layout [packaging/vita/template.xml](../../packaging/vita/template.xml)
  and guide [packaging/vita/README.md](../../packaging/vita/README.md).
- Added [scripts/vita/livearea_assets.py](../../scripts/vita/livearea_assets.py), which builds strict
  PS Vita 8-bit indexed PNGs (`bit_depth=8`, `color_type=3`, IHDR-verified) into `livearea/` from
  explicit `--icon` / `--card` files or drop-ins in `assets/` (with GOG `.ico` / repo fallbacks) and
  writes `livearea/manifest.txt`:
  - `icon0.png` (`128×128` Home-screen circular bubble icon, full-bleed for opaque square sources)
  - `livearea/contents/bg.png` (`840×500` LiveArea card background)
  - `livearea/contents/startup.png` (`280×158` Start gate pill with alpha)
  - `pic0.png` (`960×544` boot/loading splash)
  - `manual/001.png`..`004.png` (`960×544` 4-page built-in Vita Digital Manual covering menu
    controls, driving/Right Stick, Options › Recomp, and sleep/resume + `ux0:data/MotoRCR97/` layout)
- Regenerated `livearea/` from `assets/icon2.jpeg` and `assets/card2.jpg` (backing up the previous
  game-derived artwork locally into gitignored `livearea-bk/`).

## Default VPK Packaging, Naming & Storage Path
- `CMakeLists.txt` & `scripts/vita/build_vita.sh`:
  - Defaulted `VITA_LIVEAREA_DIR` to `${CMAKE_SOURCE_DIR}/livearea` (used as-is by default unless
    `livearea/icon0.png` is missing or `REGEN_LIVEAREA=1` is set).
  - Renamed the packaged VPK and Home-screen bubble to **`MotoRCR97.vpk`** / `NAME="MotoRCR97"`
    while keeping `TITLE_ID="MRCR00001"` so reinstalling updates the bubble and LiveArea in-place
    without touching user data.
- `runtime/src/platform/vita.cpp`: updated `VitaPaths::dir()` from `ux0:data/MotoRacerRecomp` to
  **`ux0:data/MotoRCR97`** (moving `game/`, `motoracer.log`, `motoracer.log.1`, and `vita_env.txt`),
  and regenerated `livearea/manual/003.png` and `004.png` to match.
