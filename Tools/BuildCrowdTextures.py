"""Paint the shared crowd atlas and its small companion textures.

    python Tools/BuildCrowdTextures.py --out Saved/CrowdKit/build/textures [--only puffer.torso,head_man_a] [--preview]

Writes T_Spectator_BC / _N / _ORM / _M (4096 x 4096, see BuildCrowdPaint), T_Spectator_Palette (colour sets sampled
per instance), T_Spectator_DetailN_Woven / _Knit (tileable micro normals) and an optional 1024 preview of the atlas.
Runs under Blender's Python (numpy included) or any Python with numpy; deterministic for a given seed.
"""

import argparse
import math
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import BuildCrowdAtlas as atlas  # noqa: E402
import BuildCrowdPaint as paint  # noqa: E402
import BuildCrowdPaintGarments  # noqa: E402,F401
import BuildCrowdPaintSkin  # noqa: E402,F401
from BuildCrowdPaint import Atlas, hex_rgb, to_srgb, write_png  # noqa: E402
from BuildCrowdPaintGarments import PAINTERS  # noqa: E402

# --- palettes (rows of the 128 x 16 palette texture; every entry is a linear albedo stored as sRGB) ------------------------
PALETTE_WIDTH = 128
ROWS = {"skin": 0, "hair": 1, "casual_a": 2, "casual_b": 3, "county_a": 4, "county_b": 5, "bottoms": 6, "accent": 7, "hat": 8}

SKIN_STOPS = ["#e9bfa6", "#e3b49b", "#d9a58b", "#caa180", "#c68e6d", "#b57a58", "#9a6342", "#7d4c33", "#5e3925", "#432719"]
# (colour, share of the hair row): black .. brown .. blond .. ginger .. grey .. white; ranges used per body type in the palette JSON
HAIR_STOPS = [("#0e0a08", 8), ("#1b130e", 8), ("#2c1d14", 10), ("#4a3020", 10), ("#6d4a2c", 8), ("#9a7447", 6), ("#c9a56a", 6),
              ("#d9c38a", 4), ("#8e3b1d", 6), ("#a8481f", 3), ("#5c554f", 6), ("#7a7670", 8), ("#a9a6a0", 8), ("#d5d2cc", 7),
              ("#efede8", 4), ("#2c1d14", 4), ("#4a3020", 5), ("#0e0a08", 5)]
CASUAL_A = ["#1c2a44", "#14171c", "#3a3f46", "#4b5230", "#7c6f4f", "#6a1f2b", "#1f4a34", "#c79a2e", "#b4262f", "#2b5aa6", "#1f6f78",
            "#a58660", "#7d8289", "#e8e3d6", "#8fb4d6", "#5a2f6e", "#d36a22", "#5b3a26", "#2f3f5c", "#8c2a2a", "#33463a", "#d8cdb4",
            "#444b57", "#a83c3c"]
CASUAL_B = ["#1a1d22", "#2c3036", "#cfc9bd", "#e9e5da", "#3d4350", "#6b6a64", "#15181c", "#b8b0a0"]
COUNTY_PAIRS = [("#1f4fa8", "#e8b923"), ("#6e1a2a", "#f1efe8"), ("#1f7a3a", "#f0cf3a"), ("#c8202a", "#f3f1ea"), ("#15171a", "#e0a21f"),
                ("#6fb2e0", "#14264f"), ("#f2f0ea", "#15171a"), ("#e8832a", "#f2f0ea"), ("#5c2a7a", "#e8b923"), ("#14264f", "#f2f0ea"),
                ("#1f7a3a", "#f2f0ea"), ("#c8202a", "#1f7a3a"), ("#e6c52b", "#1f4fa8"), ("#7a1f3d", "#7fb6df"), ("#15171a", "#f2f0ea"),
                ("#f2f0ea", "#1f7a3a")]
BOTTOMS = ["#5d7da0", "#46628a", "#2a3d5e", "#161c28", "#6f747b", "#a39270", "#283148", "#b8aa8c", "#59603f", "#383c42", "#7b8da6", "#1d2230"]
ACCENT = ["#e8e3d6", "#c8202a", "#1f4fa8", "#e8b923", "#1f7a3a", "#14171c", "#e8832a", "#8fb4d6"]


def smooth_ramp(stops, width):
    colours = np.array([hex_rgb(s) for s in stops], np.float32)
    x = np.linspace(0, len(stops) - 1, width)
    out = np.empty((width, 3), np.float32)
    for c in range(3):
        out[:, c] = np.interp(x, np.arange(len(stops)), colours[:, c])
    return out


def discrete_row(colours, width, jitter=0.06, seed=0):
    """Hold each colour for width/len entries with small luminance jitter so repeated colours differ slightly."""
    rng = np.random.default_rng(seed)
    cols = np.array([hex_rgb(c) for c in colours], np.float32)
    idx = (np.arange(width) * len(cols)) // width
    return np.clip(cols[idx] * (1 + jitter * (rng.random((width, 1)) - 0.5) * 2), 0, 1).astype(np.float32)


def build_palette():
    pal = np.zeros((16, PALETTE_WIDTH, 3), np.float32)
    pal[ROWS["skin"]] = smooth_ramp(SKIN_STOPS, PALETTE_WIDTH)
    hair = []
    for stop, count in HAIR_STOPS:
        hair += [stop] * count
    # hair palette: 0.00-0.30 black to brown, 0.30-0.55 brown to blond, 0.55-0.65 ginger, 0.65-1.0 grey to white
    pal[ROWS["hair"]] = discrete_row(hair, PALETTE_WIDTH, 0.10, 1)
    pal[ROWS["casual_a"]] = discrete_row(CASUAL_A, PALETTE_WIDTH, 0.08, 2)
    pal[ROWS["casual_b"]] = discrete_row(CASUAL_B, PALETTE_WIDTH, 0.05, 3)
    pal[ROWS["county_a"]] = discrete_row([a for a, _ in COUNTY_PAIRS], PALETTE_WIDTH, 0.0, 4)
    pal[ROWS["county_b"]] = discrete_row([b for _, b in COUNTY_PAIRS], PALETTE_WIDTH, 0.0, 4)
    pal[ROWS["bottoms"]] = discrete_row(BOTTOMS, PALETTE_WIDTH, 0.10, 5)
    pal[ROWS["accent"]] = discrete_row(ACCENT, PALETTE_WIDTH, 0.0, 6)
    pal[ROWS["hat"]] = discrete_row(CASUAL_A[8:] + CASUAL_A[:8], PALETTE_WIDTH, 0.08, 7)
    return (to_srgb(pal) * 255 + 0.5).astype(np.uint8)


def tileable_detail(kind, size=512, seed=0):
    """OpenGL normal map of a fabric micro-structure, tileable: woven twill or chunky knit."""
    y, x = np.mgrid[0:size, 0:size].astype(np.float32)
    rng = np.random.default_rng(seed)
    if kind == "woven":
        period = size / 64.0
        warp = 0.5 + 0.5 * np.sin(2 * math.pi * x / period)
        weft = 0.5 + 0.5 * np.sin(2 * math.pi * y / period)
        over = (((x // (period / 2)).astype(int) + (y // (period / 2)).astype(int)) % 2).astype(np.float32)
        height = over * warp + (1 - over) * weft
        height += 0.5 * (0.5 + 0.5 * np.sin(2 * math.pi * (x + y) / (period * 4.0)))
    else:
        px, py = size / 32.0, size / 32.0
        stitch = np.abs(np.sin(math.pi * x / px)) * np.abs(np.sin(math.pi * (y / py + 0.5 * (np.floor(x / px) % 2))))
        height = stitch ** 0.7 + 0.2 * np.sin(2 * math.pi * y / py * 2.0 + np.floor(x / px) * 1.7)
    fibre = paint.band_noise(size, size, 1.2, 1.2, rng) * 0.08
    height = (height + fibre).astype(np.float32) * 2.2
    return ((paint.height_to_normal(height, 0.9) * 0.5 + 0.5) * 255 + 0.5).astype(np.uint8)


def build(out_dir, only=None, seed=0, preview=False):
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    bad = atlas.overlaps()
    if bad:
        raise RuntimeError(f"atlas layout overlaps: {bad}")
    textures = Atlas()
    painted = []
    for name in atlas.ISLANDS:
        if only and name not in only:
            continue
        fn = PAINTERS.get(name)
        if fn is None:
            continue
        textures.write(name, fn(name, seed))
        painted.append(name)
    if not only:
        write_png(out / "T_Spectator_BC.png", textures.bc)
        write_png(out / "T_Spectator_N.png", textures.nm)
        write_png(out / "T_Spectator_ORM.png", textures.orm)
        write_png(out / "T_Spectator_M.png", textures.mask)
    write_png(out / "T_Spectator_Palette.png", build_palette())
    write_png(out / "T_Spectator_DetailN_Woven.png", tileable_detail("woven", 512, seed))
    write_png(out / "T_Spectator_DetailN_Knit.png", tileable_detail("knit", 512, seed + 1))
    if preview or only:
        small = lambda a: a.reshape(1024, 4, 1024, 4, a.shape[2]).mean(axis=(1, 3)).astype(np.uint8)
        write_png(out / "preview_BC.png", small(textures.bc)[..., :3])
        write_png(out / "preview_N.png", small(textures.nm))
        write_png(out / "preview_M.png", small(textures.mask)[..., :3])
        write_png(out / "preview_ORM.png", small(textures.orm))
    return painted, textures


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", required=True)
    parser.add_argument("--only", default="")
    parser.add_argument("--seed", type=int, default=0)
    parser.add_argument("--preview", action="store_true")
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else None)
    painted, _ = build(args.out, {n for n in args.only.split(",") if n} or None, args.seed, args.preview)
    print(f"painted {len(painted)} islands -> {args.out}")
