#!/usr/bin/env python3
"""Generate PS Vita LiveArea, boot splash, and built-in Digital Manual assets.

Writes strict PS Vita-compliant 8-bit indexed PNGs (color type 3, bit depth 8)
into `livearea/` (used by default when packaging `MotoRCR97.vpk`):

  icon0.png                       128x128  Home-screen circular bubble icon
  livearea/contents/bg.png        840x500  LiveArea card background
  livearea/contents/startup.png   280x158  LiveArea Start gate (with alpha)
  pic0.png                        960x544  Boot/loading splash screen
  manual/001.png .. 004.png       960x544  4-page built-in Vita Digital Manual
  manifest.txt                             Audit log of exact sources & formats

Optional user drop-ins in `--assets` (default: `assets/`), or explicit `--icon` / `--card`:
  icon0.* / icon.*      -> icon0.png (and default emblem for startup.png)
  bg.* / card.*         -> bg.png (and default backdrop for pic0.png)
  startup.*             -> overrides auto-composed startup.png
  pic0.*                -> overrides auto-composed pic0.png
  bgm.at9               -> copied verbatim to livearea/contents/bgm.at9

Usage:
  python3 scripts/vita/livearea_assets.py [--out livearea] \
      [--assets assets] [--icon assets/icon2.jpeg] [--card assets/card2.jpg] \
      [--game-dir extracted/app]
"""

from __future__ import annotations

import argparse
import glob
import os
import shutil
import struct
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageFont

REPO_ROOT = Path(__file__).resolve().parents[2]

FONT_SANS_REG = [
    "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Regular.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
]
FONT_SANS_BOLD = [
    "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Bold.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
]
FONT_SANS_BOLD_ITALIC = [
    "/usr/share/fonts/liberation-sans-fonts/LiberationSans-BoldItalic.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-BoldItalic.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-BoldOblique.ttf",
]
FONT_MONO = [
    "/usr/share/fonts/liberation-mono-fonts/LiberationMono-Regular.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
]


def load_font(candidates: list[str], size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    for p in candidates:
        if os.path.isfile(p):
            return ImageFont.truetype(p, size)
    return ImageFont.load_default()


def find_first(directory: Path, stems: list[str], exts: list[str]) -> Path | None:
    if not directory.is_dir():
        return None
    for stem in stems:
        for ext in exts:
            candidate = directory / f"{stem}.{ext}"
            if candidate.is_file():
                return candidate
    return None


def find_game_ico(game_dir: Path) -> Path | None:
    if not game_dir.is_dir():
        return None
    for pattern in ("goggame-*.ico", "Motoracer.ico", "*.ico"):
        matches = sorted(glob.glob(str(game_dir / pattern)))
        if matches:
            return Path(matches[0])
    return None


def open_best_image(path: Path) -> Image.Image:
    im = Image.open(path)
    if path.suffix.lower() == ".ico" and "sizes" in im.info:
        sizes = sorted(im.info["sizes"])
        im.size = sizes[-1]
    return im


def trim_alpha(im: Image.Image) -> Image.Image:
    rgba = im.convert("RGBA")
    bbox = rgba.getbbox()
    return rgba.crop(bbox) if bbox else rgba


def cover_resize(im: Image.Image, target_w: int, target_h: int, anchor_y: float = 0.5) -> Image.Image:
    """Scale image to cover (target_w, target_h) cleanly without distortion."""
    rgb = im.convert("RGB")
    sw, sh = rgb.size
    scale = max(target_w / sw, target_h / sh)
    nw = max(target_w, int(round(sw * scale)))
    nh = max(target_h, int(round(sh * scale)))
    resized = rgb.resize((nw, nh), Image.Resampling.LANCZOS)
    x0 = (nw - target_w) // 2
    y0 = int(round((nh - target_h) * anchor_y))
    y0 = max(0, min(nh - target_h, y0))
    return resized.crop((x0, y0, x0 + target_w, y0 + target_h))


def save_vita_png8(im: Image.Image, dest: Path, alpha: bool = False) -> tuple[int, int, int, int]:
    """Quantize to 8-bit indexed PNG (color type 3, bit depth 8) and validate IHDR."""
    dest.parent.mkdir(parents=True, exist_ok=True)
    if alpha:
        rgba = im.convert("RGBA")
        q = rgba.quantize(colors=256, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.FLOYDSTEINBERG)
    else:
        rgb = im.convert("RGB")
        q = rgb.quantize(colors=256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.FLOYDSTEINBERG)
    # PS Vita prefers 8-bit indexed PNGs (not 4-bit). Pillow writes 8-bit when optimize=False.
    q.save(dest, format="PNG", optimize=False)

    # Validate PNG IHDR directly (width, height, bit_depth, color_type)
    with dest.open("rb") as f:
        hdr = f.read(33)
    if hdr[:8] != b"\x89PNG\r\n\x1a\n" or hdr[12:16] != b"IHDR":
        raise RuntimeError(f"invalid PNG header in {dest}")
    w, h, bit_depth, color_type = struct.unpack(">IIBB", hdr[16:26])
    if (w, h) != im.size or bit_depth != 8 or color_type != 3:
        raise RuntimeError(
            f"{dest}: expected {im.size[0]}x{im.size[1]} 8-bit indexed PNG (type 3), "
            f"got {w}x{h} {bit_depth}-bit type {color_type}"
        )
    return w, h, bit_depth, color_type


def build_icon0(
    assets_dir: Path, game_dir: Path, out_dir: Path, icon_override: Path | None = None
) -> tuple[Path, str]:
    src = icon_override
    if src is None:
        src = find_first(assets_dir, ["icon0", "icon"], ["png", "jpg", "jpeg", "webp", "ico"])
    if src is None:
        src = find_game_ico(game_dir)
    dest = out_dir / "icon0.png"
    if src is None:
        canvas = Image.new("RGBA", (128, 128), (255, 255, 255, 255))
        draw = ImageDraw.Draw(canvas)
        f_big = load_font(FONT_SANS_BOLD_ITALIC, 26)
        f_sub = load_font(FONT_SANS_BOLD, 16)
        draw.text((64, 50), "MOTO", font=f_big, fill=(235, 130, 0, 255), anchor="mm")
        draw.text((64, 78), "RACER", font=f_sub, fill=(24, 32, 48, 255), anchor="mm")
        save_vita_png8(canvas, dest, alpha=False)
        return dest, "generated fallback"

    raw = open_best_image(src)
    # If already square & opaque (e.g. full-bleed JPEG or pre-rendered icon), scale cleanly
    w, h = raw.size
    has_alpha = raw.mode in ("RGBA", "LA") or "transparency" in raw.info
    if abs(w - h) <= 2 and not has_alpha:
        canvas = cover_resize(raw, 128, 128)
    else:
        trimmed = trim_alpha(raw)
        canvas = Image.new("RGBA", (128, 128), (255, 255, 255, 255))
        # Keep key art comfortably inside the Vita's ~116 px circular crop
        max_w, max_h = 112, 92
        tw, th = trimmed.size
        scale = min(max_w / tw, max_h / th)
        logo = trimmed.resize((max(1, int(round(tw * scale))), max(1, int(round(th * scale)))), Image.Resampling.LANCZOS)
        ox = (128 - logo.width) // 2
        oy = (128 - logo.height) // 2
        canvas.alpha_composite(logo, (ox, oy))
    save_vita_png8(canvas, dest, alpha=False)
    return dest, str(src.relative_to(REPO_ROOT) if src.is_relative_to(REPO_ROOT) else src)


def build_bg(assets_dir: Path, out_dir: Path, card_override: Path | None = None) -> tuple[Path, str]:
    src = card_override
    if src is None:
        src = find_first(assets_dir, ["bg", "card"], ["png", "jpg", "jpeg", "webp"])
    if src is None:
        fallback = REPO_ROOT / "site/img/race.jpg"
        src = fallback if fallback.is_file() else None
    dest = out_dir / "livearea/contents/bg.png"
    if src is None:
        canvas = Image.new("RGB", (840, 500), (14, 22, 42))
        save_vita_png8(canvas, dest, alpha=False)
        return dest, "generated fallback"

    # Keep subject centered prominently above the bottom-center Start gate
    canvas = cover_resize(open_best_image(src), 840, 500, anchor_y=0.45).convert("RGBA")
    # Soft bottom vignette so the Start gate pops cleanly without darkening the artwork
    vignette = Image.new("RGBA", (840, 500), (0, 0, 0, 0))
    vd = ImageDraw.Draw(vignette)
    for y in range(340, 500):
        t = (y - 340) / 160.0
        a = int(round(115 * (t ** 1.6)))
        vd.line([(0, y), (840, y)], fill=(6, 10, 20, a))
    canvas = Image.alpha_composite(canvas, vignette)
    save_vita_png8(canvas, dest, alpha=False)
    return dest, str(src.relative_to(REPO_ROOT) if src.is_relative_to(REPO_ROOT) else src)


def build_startup(
    assets_dir: Path, game_dir: Path, out_dir: Path, icon_override: Path | None = None
) -> tuple[Path, str]:
    custom = None if icon_override is not None else find_first(assets_dir, ["startup"], ["png", "webp"])
    dest = out_dir / "livearea/contents/startup.png"
    if custom is not None:
        im = open_best_image(custom).convert("RGBA").resize((280, 158), Image.Resampling.LANCZOS)
        save_vita_png8(im, dest, alpha=True)
        return dest, str(custom.relative_to(REPO_ROOT) if custom.is_relative_to(REPO_ROOT) else custom)

    logo_src = (
        icon_override
        or find_first(assets_dir, ["icon", "icon0"], ["png", "jpg", "jpeg", "webp", "ico"])
        or find_game_ico(game_dir)
    )
    canvas = Image.new("RGBA", (280, 158), (0, 0, 0, 0))

    # Drop shadow behind the Start gate pill
    shadow = Image.new("RGBA", (280, 158), (0, 0, 0, 0))
    sd = ImageDraw.Draw(shadow)
    sd.rounded_rectangle((10, 12, 270, 150), radius=24, fill=(0, 0, 0, 165))
    shadow = shadow.filter(ImageFilter.GaussianBlur(5))
    canvas = Image.alpha_composite(canvas, shadow)

    logo_raw = open_best_image(logo_src) if logo_src is not None else None
    logo_is_opaque = logo_raw is not None and logo_raw.mode not in ("RGBA", "LA") and "transparency" not in logo_raw.info

    if logo_raw is not None and logo_is_opaque:
        # Full-bleed opaque artwork clipped cleanly inside the rounded pill
        fill_art = cover_resize(logo_raw, 260, 138, anchor_y=0.5).convert("RGBA")
        mask = Image.new("L", (260, 138), 0)
        ImageDraw.Draw(mask).rounded_rectangle((0, 0, 259, 137), radius=22, fill=255)
        art_layer = Image.new("RGBA", (280, 158), (0, 0, 0, 0))
        art_layer.paste(fill_art, (10, 8), mask)
        canvas = Image.alpha_composite(canvas, art_layer)

        pill = Image.new("RGBA", (280, 158), (0, 0, 0, 0))
        pd = ImageDraw.Draw(pill)
        pd.rounded_rectangle((10, 8, 270, 146), radius=22, outline=(255, 188, 36, 245), width=3)
        pd.rounded_rectangle((14, 12, 266, 142), radius=18, outline=(12, 18, 32, 160), width=1)
        canvas = Image.alpha_composite(canvas, pill)
        src_desc = f"composed from {logo_src.relative_to(REPO_ROOT) if logo_src.is_relative_to(REPO_ROOT) else logo_src}"
    else:
        pill = Image.new("RGBA", (280, 158), (0, 0, 0, 0))
        pd = ImageDraw.Draw(pill)
        pd.rounded_rectangle((10, 8, 270, 146), radius=22, fill=(10, 16, 30, 228), outline=(255, 188, 36, 240), width=3)
        pd.rounded_rectangle((14, 12, 266, 142), radius=18, outline=(120, 195, 255, 110), width=1)
        canvas = Image.alpha_composite(canvas, pill)

        if logo_raw is not None:
            trimmed = trim_alpha(logo_raw)
            tw, th = trimmed.size
            scale = min(220 / tw, 108 / th)
            logo = trimmed.resize((max(1, int(round(tw * scale))), max(1, int(round(th * scale)))), Image.Resampling.LANCZOS)
            canvas.alpha_composite(logo, ((280 - logo.width) // 2, 8 + (138 - logo.height) // 2))
            src_desc = f"composed from {logo_src.relative_to(REPO_ROOT) if logo_src.is_relative_to(REPO_ROOT) else logo_src}"
        else:
            f_title = load_font(FONT_SANS_BOLD_ITALIC, 30)
            ImageDraw.Draw(canvas).text((140, 77), "MOTO RACER", font=f_title, fill=(255, 210, 60, 255), anchor="mm")
            src_desc = "composed fallback"

    save_vita_png8(canvas, dest, alpha=True)
    return dest, src_desc


def build_pic0(assets_dir: Path, out_dir: Path, card_override: Path | None = None) -> tuple[Path, str]:
    src = card_override
    if src is None:
        src = find_first(assets_dir, ["pic0", "splash"], ["png", "jpg", "jpeg", "webp"])
    if src is None:
        src = find_first(assets_dir, ["card", "bg"], ["png", "jpg", "jpeg", "webp"])
    if src is None:
        fallback = REPO_ROOT / "site/img/race.jpg"
        src = fallback if fallback.is_file() else None
    dest = out_dir / "pic0.png"
    if src is None:
        canvas = Image.new("RGB", (960, 544), (10, 16, 30))
        save_vita_png8(canvas, dest, alpha=False)
        return dest, "generated fallback"

    canvas = cover_resize(open_best_image(src), 960, 544, anchor_y=0.5)
    save_vita_png8(canvas, dest, alpha=False)
    return dest, str(src.relative_to(REPO_ROOT) if src.is_relative_to(REPO_ROOT) else src)


# ---------- 4-Page Built-In PS Vita Digital Manual (960x544) ----------

MANUAL_PAGES: list[dict] = [
    {
        "title": "MENU & SCREEN CONTROLS",
        "subtitle": "Full gamepad navigation across all Moto Racer menus",
        "left": [
            (
                "GENERAL NAVIGATION",
                [
                    ("D-Pad / L-Stick", "Move cursor, switch tracks or bikes"),
                    ("Cross (X)", "Confirm / Select / Start race"),
                    ("Circle (O)", "Go back (ignored on Main Menu)"),
                    ("Start", "Pause in race / Back in submenus"),
                ],
            ),
            (
                "PRACTICE & TRACK SELECT",
                [
                    ("L / R", "Decrease / Increase laps (1 to 8)"),
                    ("Triangle", "Toggle Time Attack (<= default laps)"),
                    ("Left / Right", "Cycle unlocked tracks"),
                ],
            ),
        ],
        "right": [
            (
                "BIKE SELECT",
                [
                    ("L or R", "Toggle Auto (A-T) / Manual (M-T)"),
                    ("Left / Right", "Switch bike model"),
                    ("Cross (X)", "Start race"),
                ],
            ),
            (
                "NAME ENTRY, TOP 5 & PODIUM",
                [
                    ("Name Entry", "Cross picks, Circle deletes, Start OK"),
                    ("TOP 5 Initials", "Up/Down letter, Right next, Cross OK"),
                    ("Podium/Trophy", "Circle skips cruise & trophy screens"),
                ],
            ),
        ],
        "footer": "Tip: Open this Manual anytime from LiveArea while Moto Racer is suspended.",
    },
    {
        "title": "DRIVING, CONFIG & RIGHT STICK",
        "subtitle": "Custom bindings, true analog throttle/brake, and HUD hotkeys",
        "left": [
            (
                "DEFAULT VITA DRIVING",
                [
                    ("L-Stick / D-Pad", "Steer left / right & rider lean"),
                    ("Cross (X)", "Accelerate"),
                    ("Square", "Brake / Reverse"),
                    ("R / L", "Shift up / down (Manual gearbox)"),
                    ("Circle (O)", "Turbo / Wheelie"),
                    ("Select", "Cycle Camera (5 views) / Speedometer"),
                ],
            ),
            (
                "CONTROLLER CONFIG (AUTO-ADVANCE)",
                [
                    ("Options>Ctrl", "Select JOYSTICK or JOYPAD, then Config"),
                    ("Auto-Advance", "Each press binds row & steps forward"),
                    ("Start / U-D", "Start saves/exits; Up/Down restarts"),
                ],
            ),
        ],
        "right": [
            (
                "RIGHT STICK DRIVING & ANALOG",
                [
                    ("Bindable R-Stick", "Map R-Stick Up/Down/Left/Right in Config"),
                    ("Analog Gas/Brk", "In JOYSTICK mode, R-Stick Up/Down give progressive throttle & braking"),
                    ("No Conflicts", "Mapped directions disable Recomp hotkeys"),
                ],
            ),
            (
                "DEFAULT RIGHT STICK HUD HOTKEYS",
                [
                    ("R-Stick Up", "FPS & resolution info (Shift+F1)"),
                    ("R-Stick Down", "Hold Rear View mirror (Tab)"),
                    ("R-Stick Left", "Toggle turn warning signs (F8)"),
                    ("R-Stick Right", "Toggle track map / arrow trail (F9)"),
                ],
            ),
        ],
        "footer": "Customize Right Stick hotkeys in Options > Recomp (shows JOYPAD MAPPED if bound to driving).",
    },
    {
        "title": "OPTIONS > RECOMP MENU",
        "subtitle": "PS Vita graphics, performance, and control settings (saved to motoracer.ini)",
        "left": [
            (
                "DISPLAY & PERFORMANCE",
                [
                    ("WIDESCREEN", "Native 960x540 (16:9) full-screen"),
                    ("DRAW DISTANCE", "1x original up to 2x+ view distance"),
                    ("HUD SCALE", "Scales race HUD (1.0x to 2.0x)"),
                    ("AI LOD", "Keeps 24-rival races smooth at 60 FPS"),
                    ("ALL TRACKS", "Unlocks all circuits & bonus modes"),
                ],
            ),
            (
                "SPEEDOMETER",
                [
                    ("DIALS / DIGITAL", "Analog dials, digital bar, or hidden"),
                    ("Auto-Restore", "Preserved after finish celebrations"),
                ],
            ),
        ],
        "right": [
            (
                "VITA CONTROL OPTIONS",
                [
                    ("SELECT BUTTON", "CAMERA (4 chase + cockpit) or SPEEDO"),
                    ("R-STICK UP", "FPS / REAR VIEW / SIGNS / MAP / OFF"),
                    ("R-STICK DOWN", "Cycles the same 4 HUD tools or OFF"),
                    ("R-STICK LEFT", "Cycles the same 4 HUD tools or OFF"),
                    ("R-STICK RIGHT", "Cycles the same 4 HUD tools or OFF"),
                ],
            ),
            (
                "CONFLICT PROTECTION",
                [
                    ("JOYPAD MAPPED", "Any R-Stick direction assigned in Controller Config locks to JOYPAD MAPPED so inputs never fire twice."),
                ],
            ),
        ],
        "footer": "Settings save immediately to ux0:data/MotoRCR97/game/motoracer.ini.",
    },
    {
        "title": "SLEEP/RESUME, FILES & TIPS",
        "subtitle": "PS Vita storage paths, automatic sleep recovery, and troubleshooting",
        "left": [
            (
                "SLEEP & RESUME RECOVERY",
                [
                    ("Music Resume", "CD audio reopens at the exact time"),
                    ("File Recovery", "Open .BKP sprite & track handles heal"),
                    ("Mid-Race Pause", "Waking mid-race pauses automatically"),
                    ("Safe Reinstall", "Updating VPK keeps all saves intact"),
                ],
            ),
            (
                "PERFORMANCE & REPLAYS",
                [
                    ("Locked 60 FPS", "Menus, Bike Select, 960x540 races"),
                    ("Deterministic", "Fixed 30 Hz physics keeps replays synced"),
                    ("24 Rivals + 2x", "65,536-vertex pool handles 2x view"),
                ],
            ),
        ],
        "right": [
            (
                "UX0 STORAGE LAYOUT",
                [
                    ("Game Data", "ux0:data/MotoRCR97/game/"),
                    ("Required Files", "game.EXE, data/, 02..13.wav, .ini"),
                    ("Runtime Log", "ux0:data/MotoRCR97/motoracer.log"),
                    ("Log Backup", "ux0:data/MotoRCR97/motoracer.log.1"),
                ],
            ),
            (
                "OPTIONAL VITA_ENV.TXT",
                [
                    ("Location", "ux0:data/MotoRCR97/vita_env.txt"),
                    ("Format", "One KEY=VALUE override per line:"),
                    ("MOTORACER_PROF", "=1 enables sampling profiler logs"),
                    ("MOTORACER_MUTE", "=1 starts with audio muted"),
                ],
            ),
        ],
        "footer": "Moto Racer Recomp (MIT open-source runtime)  •  Requires your own GOG copy of Moto Racer (1997).",
    },
]


def wrap_text(draw: ImageDraw.ImageDraw, text: str, font: ImageFont.ImageFont, max_w: float) -> list[str]:
    words = text.split()
    if not words:
        return [""]
    lines: list[str] = []
    cur = words[0]
    for w in words[1:]:
        trial = f"{cur} {w}"
        if draw.textlength(trial, font=font) <= max_w:
            cur = trial
        else:
            lines.append(cur)
            cur = w
    lines.append(cur)
    return lines


def render_manual_page(page_num: int, total_pages: int, spec: dict, dest: Path) -> None:
    w, h = 960, 544
    im = Image.new("RGB", (w, h), (10, 15, 28))
    draw = ImageDraw.Draw(im)

    # Subtle vertical gradient background
    for y in range(h):
        t = y / (h - 1)
        r = int(round(12 * (1 - t) + 7 * t))
        g = int(round(20 * (1 - t) + 10 * t))
        b = int(round(40 * (1 - t) + 20 * t))
        draw.line([(0, y), (w, y)], fill=(r, g, b))

    # Top header banner
    draw.rectangle((0, 0, w, 78), fill=(16, 28, 56))
    draw.rectangle((0, 76, w, 80), fill=(242, 168, 24))

    f_hdr = load_font(FONT_SANS_BOLD_ITALIC, 26)
    f_sub = load_font(FONT_SANS_REG, 15)
    f_pg = load_font(FONT_SANS_BOLD, 16)
    f_sec = load_font(FONT_SANS_BOLD, 15)
    f_key = load_font(FONT_SANS_BOLD, 13)
    f_val = load_font(FONT_SANS_REG, 13)
    f_foot = load_font(FONT_MONO, 13)

    draw.text((24, 16), spec["title"], font=f_hdr, fill=(255, 212, 74))
    draw.text((24, 49), spec["subtitle"], font=f_sub, fill=(192, 212, 242))

    # Page pill top-right
    draw.rounded_rectangle((824, 22, 938, 56), radius=10, fill=(24, 44, 84), outline=(110, 175, 255), width=2)
    draw.text((881, 39), f"PAGE {page_num} / {total_pages}", font=f_pg, fill=(240, 246, 255), anchor="mm")

    pill_w = 136
    desc_x_off = 10 + pill_w + 10
    line_h = 20

    def draw_column(x0: int, col_w: int, sections: list[tuple[str, list[tuple[str, str]]]]) -> None:
        y = 94
        max_desc_w = col_w - desc_x_off - 12
        for sec_title, rows in sections:
            wrapped = [(k, wrap_text(draw, d, f_val, max_desc_w)) for k, d in rows]
            body_h = sum(max(26, len(lines) * line_h + 6) for _, lines in wrapped)
            card_h = 38 + body_h + 8
            draw.rounded_rectangle(
                (x0, y, x0 + col_w, y + card_h),
                radius=12,
                fill=(16, 24, 44),
                outline=(48, 76, 128),
                width=2,
            )
            # Section title bar
            draw.rounded_rectangle((x0 + 1, y + 1, x0 + col_w - 1, y + 32), radius=10, fill=(24, 42, 78))
            draw.rectangle((x0 + 1, y + 20, x0 + col_w - 1, y + 32), fill=(24, 42, 78))
            draw.rectangle((x0 + 12, y + 8, x0 + 16, y + 24), fill=(242, 168, 24))
            draw.text((x0 + 24, y + 8), sec_title, font=f_sec, fill=(248, 212, 96))

            ry = y + 40
            for key, lines in wrapped:
                row_h = max(26, len(lines) * line_h + 6)
                if key.strip():
                    draw.rounded_rectangle((x0 + 10, ry, x0 + 10 + pill_w, ry + 21), radius=5, fill=(28, 48, 86))
                    draw.text((x0 + 10 + pill_w // 2, ry + 11), key, font=f_key, fill=(236, 244, 255), anchor="mm")
                for li, line in enumerate(lines):
                    draw.text((x0 + desc_x_off, ry + 3 + li * line_h), line, font=f_val, fill=(216, 226, 242))
                ry += row_h
            y += card_h + 14

    draw_column(18, 456, spec["left"])
    draw_column(486, 456, spec["right"])

    # Footer bar
    draw.rectangle((0, h - 38, w, h), fill=(12, 20, 38))
    draw.line([(0, h - 38), (w, h - 38)], fill=(48, 76, 128), width=1)
    draw.text((24, h - 19), spec["footer"], font=f_foot, fill=(168, 194, 232), anchor="lm")

    save_vita_png8(im, dest, alpha=False)


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate PS Vita LiveArea, splash, and Digital Manual assets.")
    ap.add_argument("--out", default=str(REPO_ROOT / "livearea"), help="Output directory")
    ap.add_argument("--assets", default=str(REPO_ROOT / "assets"), help="User custom assets directory")
    ap.add_argument("--icon", default=None, help="Explicit icon source file (overrides icon* in --assets)")
    ap.add_argument("--card", default=None, help="Explicit card/background source file (overrides bg*/card* in --assets)")
    ap.add_argument("--game-dir", default=str(REPO_ROOT / "extracted/app"), help="User GOG game directory (fallback icon)")
    args = ap.parse_args()

    out_dir = Path(args.out).resolve()
    assets_dir = Path(args.assets).resolve()
    game_dir = Path(args.game_dir).resolve()
    icon_override = Path(args.icon).resolve() if args.icon else None
    card_override = Path(args.card).resolve() if args.card else None
    if icon_override is not None and not icon_override.is_file():
        ap.error(f"--icon file not found: {icon_override}")
    if card_override is not None and not card_override.is_file():
        ap.error(f"--card file not found: {card_override}")
    out_dir.mkdir(parents=True, exist_ok=True)

    records: list[tuple[Path, str]] = []
    records.append(build_icon0(assets_dir, game_dir, out_dir, icon_override=icon_override))
    records.append(build_bg(assets_dir, out_dir, card_override=card_override))
    records.append(build_startup(assets_dir, game_dir, out_dir, icon_override=icon_override))
    records.append(build_pic0(assets_dir, out_dir, card_override=card_override))

    manual_dir = out_dir / "manual"
    manual_dir.mkdir(parents=True, exist_ok=True)
    for idx, page in enumerate(MANUAL_PAGES, start=1):
        p = manual_dir / f"{idx:03d}.png"
        render_manual_page(idx, len(MANUAL_PAGES), page, p)
        records.append((p, f"generated manual page {idx}/{len(MANUAL_PAGES)} ({page['title']})"))

    # Optional LiveArea BGM (.at9) if user supplied one
    bgm_src = assets_dir / "bgm.at9"
    bgm_dst = out_dir / "livearea/contents/bgm.at9"
    if bgm_src.is_file():
        bgm_dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(bgm_src, bgm_dst)
        records.append((bgm_dst, str(bgm_src.relative_to(REPO_ROOT) if bgm_src.is_relative_to(REPO_ROOT) else bgm_src)))
    elif bgm_dst.exists():
        bgm_dst.unlink()

    lines = [
        "# Generated PS Vita LiveArea / Splash / Manual Manifest",
        f"# Output: {out_dir}",
        f"# Custom assets dir: {assets_dir}",
        "",
    ]
    for path, src_desc in records:
        rel = path.relative_to(out_dir)
        size_b = path.stat().st_size
        if path.suffix.lower() == ".png":
            with path.open("rb") as f:
                hdr = f.read(26)
            w, h, bd, ct = struct.unpack(">IIBB", hdr[16:26])
            info = f"{w}x{h} {bd}-bit type={ct} ({size_b} B)"
        else:
            info = f"raw ({size_b} B)"
        lines.append(f"{str(rel):32s}  {info:30s}  <- {src_desc}")

    manifest_path = out_dir / "manifest.txt"
    manifest_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("\n".join(lines))
    return 0


if __name__ == "__main__":
    sys.exit(main())
