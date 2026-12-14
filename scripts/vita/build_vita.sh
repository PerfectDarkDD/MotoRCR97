#!/usr/bin/env bash
# Configure and build the native PS Vita executable (eboot.bin) and package (MotoRCR97.vpk).
#
# usage: scripts/vita/build_vita.sh [path/to/game.EXE]
#
# Requires VitaSDK ($VITASDK) and the Python .venv with recompiler/requirements.txt installed.
set -euo pipefail

HERE=$(cd "$(dirname "$0")/../.." && pwd)
VITASDK=${VITASDK:-/usr/local/vitasdk}
GAME_EXE=${1:-"$HERE/extracted/app/game.EXE"}
BUILD="$HERE/build/vita"

if [ ! -f "$VITASDK/share/vita.toolchain.cmake" ]; then
    echo "error: VitaSDK toolchain not found at $VITASDK/share/vita.toolchain.cmake" >&2
    exit 1
fi
if [ ! -f "$GAME_EXE" ]; then
    echo "error: game.EXE not found at $GAME_EXE" >&2
    exit 1
fi
if [ ! -x "$HERE/.venv/bin/python" ]; then
    echo "error: Python venv not found at $HERE/.venv/bin/python (run: python3 -m venv .venv && .venv/bin/python -m pip install -r recompiler/requirements.txt)" >&2
    exit 1
fi

# Package LiveArea icon, card background, Start gate, boot splash, and 4-page Digital Manual
# from livearea/ by default. Only auto-generate when livearea/icon0.png is missing or when
# REGEN_LIVEAREA=1 is explicitly set.
LIVEAREA_DIR=${VITA_LIVEAREA_DIR:-"$HERE/livearea"}
GAME_DIR=$(dirname "$GAME_EXE")
if [ ! -f "$LIVEAREA_DIR/icon0.png" ] || [ "${REGEN_LIVEAREA:-0}" = "1" ]; then
    PIL_PY=""
    for c in "$HERE/.venv/bin/python" python3; do
        if "$c" -c "import PIL" 2>/dev/null; then PIL_PY="$c"; break; fi
    done
    if [ -n "$PIL_PY" ]; then
        "$PIL_PY" "$HERE/scripts/vita/livearea_assets.py" \
            --out "$LIVEAREA_DIR" \
            --assets "$HERE/assets" \
            --game-dir "$GAME_DIR"
    else
        echo "note: Pillow not installed and $LIVEAREA_DIR/icon0.png missing; building MotoRCR97.vpk without LiveArea artwork"
    fi
fi

cmake -S "$HERE" -B "$BUILD" \
    -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DGAME_EXE="$GAME_EXE" \
    -DRECOMP_PYTHON="$HERE/.venv/bin/python" \
    -DVITA_LIVEAREA_DIR="$LIVEAREA_DIR"

cmake --build "$BUILD" -j "$(nproc 2>/dev/null || echo 4)"

echo ""
echo "Built PS Vita artifacts:"
echo "  ELF:  $BUILD/motoracer"
echo "  SELF: $BUILD/eboot.bin"
echo "  VPK:  $BUILD/MotoRCR97.vpk"
echo ""
echo "Copy your GOG game files (game.EXE, data/, *.wav, motoracer.ini) to:"
echo "  ux0:data/MotoRCR97/game/"
