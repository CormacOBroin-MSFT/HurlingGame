"""Original artwork for the Ashfield stadium: hoarding design atlas and signage atlas (Pillow; deterministic).

All sponsors, names and marks are invented for this game; no real brand, crest or logo is imitated.  Lettering uses the
Inter typeface (SIL Open Font License) that ships with Blender, rasterised here into the textures; the font file itself is
not redistributed.
"""

import math
import os
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

import BuildStadiumAtlasData as AD
import BuildStadiumConfig as C

REPO = Path(__file__).resolve().parents[1]
FONT_TTF = REPO / "Saved" / "Stadium" / "downloads" / "Inter.ttf"
BLENDER_FONT = Path(os.environ.get("ASHFIELD_BLENDER_FONT", r"C:\Users\corma\.copilot\session-state\4fa988a8-4206-4425-b887-631f9d5220bd\files\ashfield-blender\blender-4.5.17-windows-x64\4.5\datafiles\fonts\Inter.woff2"))

_FONTS = {}


def ensure_font():
    if FONT_TTF.exists():
        return
    from fontTools.ttLib import TTFont
    font = TTFont(str(BLENDER_FONT))
    font.flavor = None
    FONT_TTF.parent.mkdir(parents=True, exist_ok=True)
    font.save(str(FONT_TTF))


def font(size, weight=900):
    key = (int(size), int(weight))
    if key not in _FONTS:
        ensure_font()
        f = ImageFont.truetype(str(FONT_TTF), int(size))
        f.set_variation_by_axes([32 if size > 40 else 14, weight])
        _FONTS[key] = f
    return _FONTS[key]


def text_size(text, f, tracking=0):
    w = sum(f.getlength(ch) for ch in text) + tracking * (len(text) - 1)
    bbox = f.getbbox("H")
    return w, bbox[3] - bbox[1]


def draw_text(draw, xy, text, f, fill, tracking=0, anchor="lm"):
    """Draw text with optional tracking; xy anchors the left-middle (lm), middle (mm) or right-middle (rm) of the line."""
    w, h = text_size(text, f, tracking)
    x, y = xy
    if anchor[0] == "m":
        x -= w / 2
    elif anchor[0] == "r":
        x -= w
    cap = f.getbbox("H")
    top = y - (cap[1] + cap[3]) / 2.0
    if tracking == 0:
        draw.text((x, top), text, font=f, fill=fill)
    else:
        for ch in text:
            draw.text((x, top), ch, font=f, fill=fill)
            x += f.getlength(ch) + tracking


def fit(text, max_w, max_h, weight=900, tracking_em=0.0):
    """Largest font whose cap height <= max_h and width <= max_w."""
    lo, hi = 10, 1200
    best = font(lo, weight), 0.0
    while lo <= hi:
        mid = (lo + hi) // 2
        f = font(mid, weight)
        tr = tracking_em * mid
        w, h = text_size(text, f, tr)
        if w <= max_w and h <= max_h:
            best = (f, tr)
            lo = mid + 1
        else:
            hi = mid - 1
    return best


# ---- logo marks (drawn in a square of side s at (x, y)) -------------------------------------------------------------------

def mark_ring(d, x, y, s, fg, accent):
    d.ellipse((x, y, x + s, y + s), fill=fg)
    d.ellipse((x + s * 0.18, y + s * 0.18, x + s * 0.82, y + s * 0.82), fill=accent)
    d.ellipse((x + s * 0.34, y + s * 0.34, x + s * 0.66, y + s * 0.66), fill=fg)


def mark_chevrons(d, x, y, s, fg, accent):
    for i, col in enumerate((fg, accent, fg)):
        oy = y + i * s * 0.30
        d.polygon([(x, oy + s * 0.05), (x + s / 2, oy + s * 0.35), (x + s, oy + s * 0.05), (x + s, oy + s * 0.22), (x + s / 2, oy + s * 0.52),
                   (x, oy + s * 0.22)], fill=col)


def mark_hex(d, x, y, s, fg, accent):
    cx, cy, r = x + s / 2, y + s / 2, s / 2
    pts = [(cx + r * math.cos(math.radians(60 * k + 30)), cy + r * math.sin(math.radians(60 * k + 30))) for k in range(6)]
    d.polygon(pts, fill=fg)
    r2 = r * 0.62
    d.polygon([(cx + r2 * math.cos(math.radians(60 * k + 30)), cy + r2 * math.sin(math.radians(60 * k + 30))) for k in range(6)], fill=accent)


def mark_leaf(d, x, y, s, fg, accent):
    d.polygon([(x, y + s), (x + s * 0.1, y + s * 0.35), (x + s * 0.55, y), (x + s, y + s * 0.1), (x + s * 0.9, y + s * 0.6), (x + s * 0.45, y + s)], fill=fg)
    d.line([(x + s * 0.12, y + s * 0.95), (x + s * 0.78, y + s * 0.25)], fill=accent, width=max(2, int(s * 0.07)))


def mark_waves(d, x, y, s, fg, accent):
    for i in range(3):
        pts = [(x + k, y + s * (0.22 + 0.3 * i) + s * 0.07 * math.sin(k / s * 2 * math.pi * 1.5)) for k in range(0, int(s) + 1, 4)]
        d.line(pts, fill=fg if i != 1 else accent, width=max(2, int(s * 0.12)))


def mark_shield(d, x, y, s, fg, accent):
    d.polygon([(x + s * 0.08, y), (x + s * 0.92, y), (x + s * 0.92, y + s * 0.55), (x + s / 2, y + s), (x + s * 0.08, y + s * 0.55)], fill=fg)
    d.rectangle((x + s * 0.43, y + s * 0.15, x + s * 0.57, y + s * 0.7), fill=accent)
    d.rectangle((x + s * 0.25, y + s * 0.34, x + s * 0.75, y + s * 0.48), fill=accent)


def mark_sun(d, x, y, s, fg, accent):
    cx, cy = x + s / 2, y + s / 2
    for k in range(12):
        a0, a1 = math.radians(k * 30 - 7), math.radians(k * 30 + 7)
        d.polygon([(cx + s * 0.28 * math.cos(a0), cy + s * 0.28 * math.sin(a0)), (cx + s * 0.5 * math.cos((a0 + a1) / 2), cy + s * 0.5 * math.sin((a0 + a1) / 2)),
                   (cx + s * 0.28 * math.cos(a1), cy + s * 0.28 * math.sin(a1))], fill=accent)
    d.ellipse((cx - s * 0.25, cy - s * 0.25, cx + s * 0.25, cy + s * 0.25), fill=fg)


def mark_bars(d, x, y, s, fg, accent):
    for i in range(4):
        h = s * (0.35 + 0.2 * i)
        d.rectangle((x + i * s * 0.26, y + s - h, x + i * s * 0.26 + s * 0.2, y + s), fill=fg if i < 3 else accent)


def mark_drop(d, x, y, s, fg, accent):
    cx = x + s / 2
    d.polygon([(cx, y), (x + s * 0.9, y + s * 0.62), (cx, y + s), (x + s * 0.1, y + s * 0.62)], fill=fg)
    d.ellipse((x + s * 0.2, y + s * 0.4, x + s * 0.8, y + s), fill=fg)
    d.ellipse((x + s * 0.35, y + s * 0.55, x + s * 0.55, y + s * 0.75), fill=accent)


def mark_roof(d, x, y, s, fg, accent):
    d.polygon([(x, y + s * 0.5), (x + s / 2, y), (x + s, y + s * 0.5), (x + s * 0.86, y + s * 0.5), (x + s * 0.86, y + s), (x + s * 0.14, y + s),
               (x + s * 0.14, y + s * 0.5)], fill=fg)
    d.rectangle((x + s * 0.4, y + s * 0.55, x + s * 0.6, y + s), fill=accent)


def mark_cross(d, x, y, s, fg, accent):
    d.rectangle((x + s * 0.35, y, x + s * 0.65, y + s), fill=fg)
    d.rectangle((x, y + s * 0.35, x + s, y + s * 0.65), fill=fg)
    d.ellipse((x + s * 0.4, y + s * 0.4, x + s * 0.6, y + s * 0.6), fill=accent)


def mark_hurley(d, x, y, s, fg, accent):  # original club crest: ring with goalposts and a sliotar
    d.ellipse((x, y, x + s, y + s), fill=fg)
    d.ellipse((x + s * 0.06, y + s * 0.06, x + s * 0.94, y + s * 0.94), fill=accent)
    d.rectangle((x + s * 0.3, y + s * 0.2, x + s * 0.36, y + s * 0.8), fill=fg)
    d.rectangle((x + s * 0.64, y + s * 0.2, x + s * 0.70, y + s * 0.8), fill=fg)
    d.rectangle((x + s * 0.3, y + s * 0.46, x + s * 0.7, y + s * 0.52), fill=fg)
    d.ellipse((x + s * 0.43, y + s * 0.26, x + s * 0.57, y + s * 0.40), fill=fg)


def mark_dots(d, x, y, s, fg, accent):
    for i in range(3):
        for j in range(3):
            d.ellipse((x + i * s * 0.36, y + j * s * 0.36, x + i * s * 0.36 + s * 0.26, y + j * s * 0.36 + s * 0.26), fill=fg if (i + j) % 2 == 0 else accent)


MARKS = [mark_ring, mark_chevrons, mark_hex, mark_leaf, mark_waves, mark_shield, mark_sun, mark_bars, mark_drop, mark_roof, mark_cross, mark_dots]

# (line 1, line 2, tagline, background, foreground, accent, style, mark index)
def rgb(h):
    h = h.lstrip("#")
    return tuple(int(h[i:i + 2], 16) for i in (0, 2, 4))


DESIGNS = [
    ("ASHFIELD", "HURLING CLUB", "Pride of the parish", "#00505a", "#f4ede0", "#f2a900", 0, 12),
    ("KILDARRA", "CREAMERY", "Fresh from the farm", "#f4f7fb", "#0a4aa0", "#7cc4f0", 0, 8),
    ("O'HARRAGHAN", "BUILDERS", "Building Ashfield since 1974", "#f26a14", "#141414", "#ffffff", 1, 9),
    ("GLENCARRIG", "CREDIT UNION", "Your community, your savings", "#0b6b3a", "#ffffff", "#9fe070", 4, 3),
    ("RATHBEG", "ANIMAL FEEDS", "Feeding the herd", "#ffd400", "#161616", "#161616", 2, 7),
    ("COOLNAMUCK", "PLUMBING & HEATING", "Warm homes, every time", "#d71f26", "#ffffff", "#ffd1d1", 0, 8),
    ("BALLYDEEN", "TYRES", "Grip the road", "#101010", "#ffd400", "#ffffff", 3, 4),
    ("MULLINARD", "ELECTRICAL", "Wired for tomorrow", "#12308f", "#ffd400", "#ffffff", 4, 11),
    ("TOWERHILL", "HOTEL & LEISURE", "Stay. Play. Celebrate.", "#6e1230", "#f5d88a", "#ffffff", 1, 2),
    ("NORTHFIELD", "INSURANCE", "Cover you can count on", "#0a1f44", "#ffffff", "#37c6e8", 0, 5),
    ("COUNTY BOARD", "SUPPORTING HURLING", "Dream big, play fair", "#00505a", "#ffffff", "#f2a900", 4, 12),
    ("SLIEVEBAWN", "ENERGY", "Power from the hills", "#1a7a2e", "#e9ff7a", "#ffffff", 2, 6),
    ("LOUGHMORE", "MOTORS", "Drive the difference", "#c9ccd1", "#c01820", "#141414", 0, 1),
    ("DUNBRIDGE", "PHARMACY", "Caring for the community", "#ffffff", "#0b8a4a", "#0b8a4a", 0, 10),
    ("FERNHILL", "DAIRY CO-OP", "Naturally good", "#8fd0f2", "#08306b", "#ffffff", 1, 8),
    ("CARRICKMORE", "AGRI SUPPLIES", "Everything for the land", "#4b2e17", "#f2e4c0", "#d9a441", 4, 3),
    ("SHANNONSIDE", "FOODS", "Taste of the river", "#e3262b", "#ffe14d", "#ffffff", 2, 4),
    ("BRIDEWELL", "SOLICITORS", "Advice you can trust", "#2b2f36", "#d8b45a", "#ffffff", 1, 5),
    ("KNOCKAVOE", "QUARRIES", "Stone, sand & gravel", "#8a8d91", "#161616", "#f28a1b", 4, 9),
    ("DROMORE", "FUELS", "Always on the move", "#0f5db8", "#ffffff", "#ffd400", 0, 8),
    ("ARDMORE", "ROOFING", "Over your head, covered", "#2a2a2c", "#f58220", "#ffffff", 3, 9),
    ("WESTGATE", "MEDICAL CENTRE", "Your health, our focus", "#0f8f8f", "#ffffff", "#bdf2f0", 0, 10),
    ("CLONLEIGH", "ARMS", "Pints & good company", "#0c4a2c", "#e6c46a", "#ffffff", 1, 2),
    ("HURLING", "FOR ALL", "Every child, every county", "#5b2a86", "#ffffff", "#ffcf40", 4, 12),
    ("PEAK", "PHYSIO", "Back on the pitch", "#f26a14", "#161616", "#ffffff", 2, 7),
    ("GREENWAY", "SOLAR", "Harvest the sun", "#ffe000", "#0b5a26", "#0b5a26", 0, 6),
    ("AVONDALE", "BAKERY", "Baked fresh daily", "#f6e3c2", "#7a3b12", "#d97b29", 1, 3),
    ("LAKEVIEW", "HOMES", "Find your place", "#2c8ab8", "#ffffff", "#f6f0a0", 4, 9),
    ("FIBRELINK", "BROADBAND", "Fast. Local. Reliable.", "#0b0b1a", "#34e0ff", "#ff3dcb", 3, 4),
    ("ASHFIELD", "SPORTS & LEISURE", "Get involved", "#f2a900", "#00424b", "#ffffff", 2, 11),
    ("MURRAGH", "LOGISTICS", "Delivered on time", "#e4e7eb", "#1c2a4a", "#e0222a", 0, 1),
    ("TOWN & COUNTRY", "VETERINARY", "Care for every creature", "#1c6b4a", "#ffffff", "#ffd1d1", 1, 7),
    ("ROSSMORE", "PRINT & SIGNS", "Make your mark", "#ffffff", "#e0222a", "#141414", 0, 4),
    ("CARRIG", "BEVERAGES", "Refresh your day", "#0d2d5e", "#ffffff", "#ff8a1d", 2, 8),
    ("ARCHWAY", "PAINTERS", "Colour your world", "#7a1f9a", "#ffe44d", "#ffffff", 1, 6),
    ("STONEYBROOK", "GARDEN CENTRE", "Grow something great", "#2f8f3a", "#ffffff", "#f6f0a0", 0, 3),
    ("REDWOOD", "JOINERY", "Crafted to last", "#3b2414", "#f0c48a", "#d9772b", 3, 9),
    ("BAYVIEW", "AUTO REPAIRS", "Back on the road", "#e8eaee", "#0f2b6b", "#e0222a", 4, 1),
    ("CLARAGH", "FURNITURE", "Home is where it begins", "#f2dcc0", "#5a2d12", "#b8561d", 1, 9),
    ("HOLLYBROOK", "NURSERY", "Growing little minds", "#ffd1e0", "#c01560", "#1d7a8c", 0, 6),
    ("DEERPARK", "DENTAL CARE", "Smile with confidence", "#ffffff", "#0b6fa8", "#86d3f5", 4, 2),
    ("SILVERSTREAM", "FISHERIES", "Wild, local, sustainable", "#0a3d62", "#cfe8f5", "#ffb703", 2, 4),
    ("KESTREL", "COURIERS", "Next day, every day", "#ff7a00", "#ffffff", "#141414", 0, 1),
    ("ORCHARD", "FRUIT JUICES", "Pure pressed goodness", "#e2f4d0", "#b5121b", "#2f7d32", 1, 8),
    ("HAWTHORN", "CATERING", "Feeding the town", "#1f3a2b", "#f6e7b0", "#e07a5f", 4, 3),
    ("BLUEBELL", "CLEANERS", "Spotless every time", "#2a5bd7", "#ffffff", "#a6d4ff", 4, 11),
    ("DAWN FM", "98.4 LOCAL RADIO", "Your voice. Your music.", "#111827", "#ffd166", "#ef476f", 3, 4),
    ("ASHFIELD", "CLUB LOTTO", "Support your club", "#00505a", "#f2a900", "#ffffff", 2, 12),
]
assert len(DESIGNS) == C.HOARD_DESIGNS


def design_image(index):
    """Render one hoarding design at 2x (2048 x 640) and return it as an RGB image."""
    name1, name2, tag, bg, fg, acc, style, mark = DESIGNS[index]
    W, H = C.ATLAS_CELL[0] * 2, C.ATLAS_CELL[1] * 2
    bg, fg, acc = rgb(bg), rgb(fg), rgb(acc)
    img = Image.new("RGB", (W, H), bg)
    d = ImageDraw.Draw(img)
    pad = 44
    if style == 0:  # logo left, two-line wordmark right
        size = H - 2 * pad - 70
        MARKS[mark % len(MARKS)](d, pad + 20, pad + 20, size, fg, acc)
        x0 = pad + size + 110
        f1, t1 = fit(name1, W - x0 - pad, 190, 900, 0.01)
        draw_text(d, (x0, pad + 120), name1, f1, fg, t1)
        f2, t2 = fit(name2, W - x0 - pad, 92, 700, 0.06)
        draw_text(d, (x0, pad + 120 + 150), name2, f2, acc, t2)
        f3, t3 = fit(tag.upper(), W - x0 - pad, 40, 600, 0.12)
        draw_text(d, (x0, H - pad - 28), tag.upper(), f3, fg, t3)
        d.rectangle((0, H - 22, W, H), fill=acc)
    elif style == 1:  # centred wordmark with striped bands
        d.rectangle((0, 0, W, 30), fill=acc)
        d.rectangle((0, H - 30, W, H), fill=acc)
        f1, t1 = fit(name1, W - 2 * pad - 640, 210, 900, 0.02)
        draw_text(d, (W / 2, H * 0.36), name1, f1, fg, t1, "mm")
        f2, t2 = fit(name2, W - 2 * pad - 700, 100, 700, 0.08)
        draw_text(d, (W / 2, H * 0.66), name2, f2, acc, t2, "mm")
        f3, t3 = fit(tag.upper(), W * 0.6, 34, 600, 0.16)
        draw_text(d, (W / 2, H * 0.86), tag.upper(), f3, fg, t3, "mm")
        MARKS[mark % len(MARKS)](d, pad + 30, H / 2 - 90, 180, fg, acc)
        MARKS[mark % len(MARKS)](d, W - pad - 210, H / 2 - 90, 180, fg, acc)
    elif style == 2:  # diagonal split, text on one side and a big mark on the other
        d.polygon([(W * 0.64, 0), (W, 0), (W, H), (W * 0.54, H)], fill=acc)
        f1, t1 = fit(name1, W * 0.50, 215, 900, 0.01)
        draw_text(d, (pad + 20, H * 0.34), name1, f1, fg, t1)
        f2, t2 = fit(name2, W * 0.46, 100, 800, 0.05)
        draw_text(d, (pad + 20, H * 0.62), name2, f2, fg, t2)
        f3, t3 = fit(tag.upper(), W * 0.42, 36, 600, 0.14)
        draw_text(d, (pad + 20, H * 0.86), tag.upper(), f3, fg, t3)
        MARKS[mark % len(MARKS)](d, W * 0.74, H * 0.12, H * 0.76, bg, fg)
    elif style == 3:  # dark LED look: bright wordmark with a glow
        glow = Image.new("RGB", (W, H), (0, 0, 0))
        gd = ImageDraw.Draw(glow)
        f1, t1 = fit(name1, W - 2 * pad - 320, 230, 900, 0.02)
        draw_text(gd, (W * 0.58, H * 0.38), name1, f1, fg, t1, "mm")
        f2, t2 = fit(name2, W - 2 * pad - 600, 100, 700, 0.10)
        draw_text(gd, (W * 0.58, H * 0.7), name2, f2, acc, t2, "mm")
        MARKS[mark % len(MARKS)](gd, pad + 30, H / 2 - 130, 260, fg, acc)
        blurred = glow.filter(ImageFilter.GaussianBlur(22))
        img = Image.blend(img, Image.new("RGB", (W, H), bg), 0.0)
        arr = np.clip(np.asarray(img, np.float32) + np.asarray(blurred, np.float32) * 0.8 + np.asarray(glow, np.float32), 0, 255).astype(np.uint8)
        img = Image.fromarray(arr)
        d = ImageDraw.Draw(img)
        f3, t3 = fit(tag.upper(), W * 0.5, 32, 500, 0.18)
        draw_text(d, (W * 0.58, H - 46), tag.upper(), f3, rgb("#c8c8d0"), t3, "mm")
        d.rectangle((0, H - 10, W, H), fill=acc)
    else:  # band: big name above a coloured tagline band
        band = int(H * 0.26)
        d.rectangle((0, H - band, W, H), fill=acc)
        f1, t1 = fit(name1 + " " + name2, W - 2 * pad - 260, 190, 900, 0.015)
        draw_text(d, (W / 2 + 120, (H - band) / 2 + 8), name1 + " " + name2, f1, fg, t1, "mm")
        MARKS[mark % len(MARKS)](d, pad + 10, (H - band) / 2 - 90, 180, fg, acc)
        f3, t3 = fit(tag.upper(), W * 0.8, band * 0.42, 700, 0.14)
        draw_text(d, (W / 2, H - band / 2), tag.upper(), f3, bg if sum(acc) > 380 else (255, 255, 255), t3, "mm")
    return img.resize((C.ATLAS_CELL[0], C.ATLAS_CELL[1]), Image.LANCZOS)


def build_hoardings(out):
    atlas = Image.new("RGB", (C.ATLAS_SIZE, C.ATLAS_SIZE), (10, 10, 12))
    for i in range(C.HOARD_DESIGNS):
        cell = design_image(i)
        col, row = i % C.ATLAS_COLS, i // C.ATLAS_COLS
        atlas.paste(cell, (col * C.ATLAS_CELL[0], row * C.ATLAS_CELL[1]))
    atlas.save(out / "T_Stadium_Hoardings_BC.png", compress_level=3)
    print("hoardings ->", out / "T_Stadium_Hoardings_BC.png")


# ---- signage atlas -------------------------------------------------------------------------------------------------------
SIGN_CELL, SIGN_COLS, SIGNS, sign_uv = AD.SIGN_CELL, AD.SIGN_COLS, AD.SIGNS, AD.sign_uv


def sign_cell(name):
    img = Image.new("RGB", (SIGN_CELL * 2, SIGN_CELL * 2), rgb("#12303a"))
    d = ImageDraw.Draw(img)
    S = SIGN_CELL * 2
    teal, gold, white, green, red = rgb("#00505a"), rgb("#f2a900"), rgb("#f4f4ee"), rgb("#0c7a44"), rgb("#c8202a")
    d.rectangle((0, 0, S, S), fill=teal)
    d.rectangle((10, 10, S - 10, S - 10), outline=white, width=8)
    if name.startswith("BLOCK_"):
        f, t = fit(name[-1], S * 0.5, S * 0.5, 900)
        draw_text(d, (S / 2, S * 0.58), name[-1], f, gold, t, "mm")
        f2, t2 = fit("BLOCK", S * 0.62, 50, 700, 0.1)
        draw_text(d, (S / 2, S * 0.17), "BLOCK", f2, white, t2, "mm")
    elif name.startswith("NUM_"):
        f, t = fit(name[4:], S * 0.6, S * 0.5, 900)
        draw_text(d, (S / 2, S * 0.5), name[4:], f, white, t, "mm")
    else:
        pal = {"EXIT": (green, white), "FIRST AID": (green, white), "STEWARD": (gold, rgb("#141414")), "NO SMOKING": (white, red),
               "CAUTION": (gold, rgb("#141414")), "ASHFIELD PARK": (teal, gold)}
        bgc, fgc = pal.get(name, (teal, white))
        d.rectangle((0, 0, S, S), fill=bgc)
        d.rectangle((10, 10, S - 10, S - 10), outline=fgc, width=8)
        words = name.split()
        if len(words) == 1:
            f, t = fit(name, S - 80, S * 0.3, 900, 0.04)
            draw_text(d, (S / 2, S / 2), name, f, fgc, t, "mm")
        else:
            f, t = fit(max(words, key=len), S - 80, S * 0.22, 900, 0.04)
            for i, wd in enumerate(words):
                draw_text(d, (S / 2, S * (0.5 + (i - (len(words) - 1) / 2) * 0.26)), wd, f, fgc, t, "mm")
    return img.resize((SIGN_CELL, SIGN_CELL), Image.LANCZOS)


def build_signage(out):
    rows = (len(SIGNS) + SIGN_COLS - 1) // SIGN_COLS
    atlas = Image.new("RGB", (SIGN_COLS * SIGN_CELL, SIGN_COLS * SIGN_CELL), (20, 30, 34))
    for i, name in enumerate(SIGNS):
        atlas.paste(sign_cell(name), ((i % SIGN_COLS) * SIGN_CELL, (i // SIGN_COLS) * SIGN_CELL))
    atlas.save(out / "T_Stadium_Signage_BC.png", compress_level=3)
    print("signage ->", out / "T_Stadium_Signage_BC.png")


def sign_uv_local(name):
    return AD.sign_uv(name)


def build_flags(out):
    """Eight original flag designs side by side in a 4096 x 512 strip (512 square cells): three Ashfield club designs, three
    plain two-colour supporter flags (white and maroon, saffron, white and teal) and two plain colours, with no crests or marks."""
    W, H = 512, 512
    cells = AD.FLAG_CELLS
    atlas = Image.new("RGB", (W * cells, H), (60, 60, 60))
    teal, gold, white, dark = rgb("#00505a"), rgb("#f2a900"), rgb("#f4f1e6"), rgb("#0b2a30")
    maroon, saffron = rgb("#7a1230"), rgb("#f4b81c")
    # 0: club flag: teal field, gold chevron, ring crest, name
    f = Image.new("RGB", (W, H), teal)
    d = ImageDraw.Draw(f)
    d.polygon([(0, H * 0.62), (W * 0.5, H * 0.30), (W, H * 0.62), (W, H * 0.78), (W * 0.5, H * 0.46), (0, H * 0.78)], fill=gold)
    mark_hurley(d, W * 0.5 - 70, H * 0.10 - 0, 140, white, teal)
    ft, tt = fit("ASHFIELD", W - 90, 70, 900, 0.03)
    draw_text(d, (W / 2, H * 0.86), "ASHFIELD", ft, white, tt, "mm")
    atlas.paste(f, (0, 0))
    # 1: gold and teal quarters with a central ring
    f = Image.new("RGB", (W, H), gold)
    d = ImageDraw.Draw(f)
    d.rectangle((0, 0, W // 2, H // 2), fill=teal)
    d.rectangle((W // 2, H // 2, W, H), fill=teal)
    d.ellipse((W / 2 - 110, H / 2 - 110, W / 2 + 110, H / 2 + 110), fill=white)
    d.ellipse((W / 2 - 78, H / 2 - 78, W / 2 + 78, H / 2 + 78), fill=teal)
    d.ellipse((W / 2 - 34, H / 2 - 34, W / 2 + 34, H / 2 + 34), fill=gold)
    atlas.paste(f, (W, 0))
    # 2: horizontal stripes with a gold hoop
    f = Image.new("RGB", (W, H), white)
    d = ImageDraw.Draw(f)
    for i in range(5):
        d.rectangle((0, i * H / 5, W, (i + 1) * H / 5 - 1), fill=teal if i % 2 == 0 else white)
    d.rectangle((0, H * 0.4, W, H * 0.6), fill=gold)
    ft, tt = fit("ASHFIELD", W - 120, 50, 900, 0.06)
    draw_text(d, (W / 2, H / 2), "ASHFIELD", ft, dark, tt, "mm")
    atlas.paste(f, (W * 2, 0))
    # 3: plain white over maroon, split along the long edge
    f = Image.new("RGB", (W, H), white)
    ImageDraw.Draw(f).rectangle((0, H // 2, W, H), fill=maroon)
    atlas.paste(f, (W * 3, 0))
    # 4: plain saffron with a thin white border band
    f = Image.new("RGB", (W, H), saffron)
    d = ImageDraw.Draw(f)
    d.rectangle((0, 0, W, 26), fill=white)
    d.rectangle((0, H - 26, W, H), fill=white)
    atlas.paste(f, (W * 4, 0))
    # 5: white and teal vertical halves
    f = Image.new("RGB", (W, H), white)
    ImageDraw.Draw(f).rectangle((W // 2, 0, W, H), fill=teal)
    atlas.paste(f, (W * 5, 0))
    # 6: plain teal, 7: plain gold
    atlas.paste(Image.new("RGB", (W, H), teal), (W * 6, 0))
    atlas.paste(Image.new("RGB", (W, H), gold), (W * 7, 0))
    atlas.save(out / "T_Stadium_Flags_BC.png", compress_level=3)
    print("flags ->", out / "T_Stadium_Flags_BC.png")


def build_all(out):
    build_hoardings(out)
    build_signage(out)
    build_flags(out)
