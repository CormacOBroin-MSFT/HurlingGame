"""Build the Ashfield stadium textures into Saved\\Stadium\\build\\Textures (run with the Saved\\Stadium\\venv python).

    Saved\\Stadium\\venv\\Scripts\\python.exe Tools\\BuildStadiumTextures.py [--only tiles,grime,pattern,marking,atlas]

* ambientCG CC0 sets (see BuildStadiumSources.py) are repacked: colour and GL normal maps are copied untouched, and a
  linear ORM map is packed per set (R = occlusion, G = roughness, B = metalness).
* Original textures (seat pattern, grime/stain masks, paint wear, hoarding atlas) are generated deterministically here.
"""

import argparse
import json
import shutil
import sys
from pathlib import Path

import numpy as np
from PIL import Image

TOOLS = Path(__file__).resolve().parent
REPO = TOOLS.parent
sys.path.insert(0, str(TOOLS))
import BuildStadiumConfig as C  # noqa: E402

MAPS = REPO / "Saved" / "Stadium" / "downloads" / "maps"
OUT = REPO / "Saved" / "Stadium" / "build" / "Textures"

# output name -> (ambientCG asset, resolution tag used in its file names, real-world tile size in cm)
TILED = {
    "ConcreteWall": ("Concrete034", "4K-JPG", 110.0),
    "ConcreteTread": ("Concrete037", "4K-JPG", 200.0),
    "Tarmac": ("Asphalt031", "4K-JPG", 250.0),
    "RoofSheet": ("CorrugatedSteel005", "4K-JPG", 110.0),
    "SteelGalv": ("Metal052A", "4K-JPG", 100.0),
    "SteelPainted": ("Metal049A", "4K-JPG", 100.0),
    "SteelDark": ("Metal038", "4K-JPG", 100.0),
    "Render": ("PaintedPlaster017", "2K-JPG", 200.0),
    "Brick": ("Bricks097", "2K-JPG", 120.0),
    "Timber": ("Wood049", "2K-JPG", 80.0),
    "Plastic": ("Plastic011", "2K-JPG", 60.0),
}


def load_gray(path, size=None):
    im = Image.open(path).convert("L")
    if size and im.size != (size, size):
        im = im.resize((size, size), Image.LANCZOS)
    return np.asarray(im, dtype=np.uint8)


def build_tiles(only=None):
    OUT.mkdir(parents=True, exist_ok=True)
    meta = {}
    for name, (asset, tag, tile_cm) in TILED.items():
        if only and name not in only:
            continue
        base = MAPS / asset / f"{asset}_{tag}_"
        colour, normal = Path(str(base) + "Color.jpg"), Path(str(base) + "NormalGL.jpg")
        shutil.copyfile(colour, OUT / f"T_Stadium_{name}_BC.jpg")
        shutil.copyfile(normal, OUT / f"T_Stadium_{name}_N.jpg")
        rough = load_gray(str(base) + "Roughness.jpg")
        ao_path, metal_path = Path(str(base) + "AmbientOcclusion.jpg"), Path(str(base) + "Metalness.jpg")
        ao = load_gray(ao_path) if ao_path.exists() else np.full_like(rough, 255)
        metal = load_gray(metal_path) if metal_path.exists() else np.zeros_like(rough)
        orm = np.stack([ao, rough, metal], axis=-1)
        Image.fromarray(orm, "RGB").save(OUT / f"T_Stadium_{name}_ORM.png", compress_level=3)
        size = Image.open(colour).size
        meta[name] = dict(asset=asset, size=size[0], tile_cm=tile_cm, has_ao=ao_path.exists(), has_metal=metal_path.exists())
        print(f"tiles {name}: {asset} {size} -> BC/N/ORM")
    (OUT / "tiles.json").write_text(json.dumps(meta, indent=1))


# ---- procedural masks ------------------------------------------------------------------------------------------------

def fft_noise(shape, rng, beta=2.0, sigma_x=None, sigma_y=None):
    """Tileable noise: random phases, power-law spectrum, optional anisotropic Gaussian low-pass.  Returns 0..1 float32."""
    h, w = shape
    white = rng.standard_normal((h, w)).astype(np.float32)
    spec = np.fft.rfft2(white)
    fy = np.fft.fftfreq(h)[:, None].astype(np.float32)
    fx = np.fft.rfftfreq(w)[None, :].astype(np.float32)
    radius = np.sqrt(fx * fx + fy * fy)
    radius[0, 0] = 1.0
    spec *= radius ** (-beta / 2.0)
    spec[0, 0] = 0
    if sigma_x is not None:
        spec *= np.exp(-0.5 * (2 * np.pi * fx * sigma_x) ** 2)
    if sigma_y is not None:
        spec *= np.exp(-0.5 * (2 * np.pi * fy * sigma_y) ** 2)
    out = np.fft.irfft2(spec, s=(h, w)).astype(np.float32)
    out -= out.min()
    out /= max(out.max(), 1e-6)
    return out


def smooth_step(x, a, b):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def build_grime(size=2048, seed=4):
    rng = np.random.default_rng(seed)
    # R: vertical rain streaks (stretched along v), spiky so a few run long
    streak = fft_noise((size, size), rng, beta=1.4, sigma_x=1.5, sigma_y=60.0)
    streak = smooth_step(streak, 0.52, 0.78) * (0.55 + 0.45 * fft_noise((size, size), rng, beta=2.5, sigma_y=300.0))
    # G: soft blotchy stains (mean about 0.5)
    blotch = fft_noise((size, size), rng, beta=3.2)
    blotch = np.clip((blotch - blotch.mean()) * 2.2 + 0.5, 0, 1)
    # B: moss / algae patches in damp spots
    moss = smooth_step(fft_noise((size, size), rng, beta=3.0), 0.62, 0.8) * (0.6 + 0.4 * fft_noise((size, size), rng, beta=1.0))
    # A: fine grit / speckle
    grit = fft_noise((size, size), rng, beta=0.4)
    out = np.stack([streak, blotch, moss, grit], axis=-1)
    Image.fromarray((np.clip(out, 0, 1) * 255).astype(np.uint8), "RGBA").save(OUT / "T_Stadium_Grime.png", compress_level=3)
    print("grime ->", OUT / "T_Stadium_Grime.png")


def build_marking(size=1024, seed=9):
    rng = np.random.default_rng(seed)
    coarse = fft_noise((size, size), rng, beta=2.6)
    fine = fft_noise((size, size), rng, beta=1.0)
    cover = 0.95 - 0.55 * smooth_step(coarse, 0.58, 0.85) - 0.25 * smooth_step(fine, 0.6, 0.9)
    cover = np.clip(cover, 0, 1)
    Image.fromarray((cover * 255).astype(np.uint8), "L").save(OUT / "T_Stadium_MarkingWear.png", compress_level=3)
    print("marking wear ->", OUT / "T_Stadium_MarkingWear.png")


def build_pattern():
    import BuildStadiumMainStand as MS
    pattern = MS.seat_pattern()
    img = np.zeros((C.PATTERN_H, C.PATTERN_W, 3), dtype=np.uint8)
    img[..., 0] = 255  # primary everywhere by default
    for r in range(pattern.shape[0]):
        for c in range(pattern.shape[1]):
            img[C.PATTERN_H - 1 - r, c] = (0, 0, 0)
            img[C.PATTERN_H - 1 - r, c, int(pattern[r, c])] = 255
    for i in range(3):
        img[:, C.PATTERN_SWATCH_COL + i] = (0, 0, 0)
        img[:, C.PATTERN_SWATCH_COL + i, i] = 255
    Image.fromarray(img, "RGB").save(OUT / "T_Stadium_SeatPattern.png", compress_level=1)
    print("seat pattern ->", OUT / "T_Stadium_SeatPattern.png")


def build_chainlink(size=1024):
    """Chain-link mask: a diamond mesh of 2.6 mm wire over a 50 cm tile (10 diamonds each way); RGB shading, alpha = mask."""
    ys, xs = np.mgrid[0:size, 0:size].astype(np.float32)
    u, v = xs / size * 10.0, ys / size * 10.0
    wire = 2.6 / 35.4                      # wire width in diagonal-family units (spacing between parallel wires = 1)
    aa = 1.3 / size * 10.0 * 1.414
    mask = np.zeros((size, size), dtype=np.float32)
    for f in (u + v, u - v):
        dist = 0.5 - np.abs((f % 1.0) - 0.5)   # 0 on a wire centre line
        mask = np.maximum(mask, 1.0 - smooth_step(dist, wire * 0.5, wire * 0.5 + aa))
    shade = 0.80 + 0.20 * np.cos((u + v) * 2 * np.pi) * np.cos((u - v) * 2 * np.pi)
    rgb = np.stack([shade, shade, shade, mask], axis=-1)
    Image.fromarray((np.clip(rgb, 0, 1) * 255).astype(np.uint8), "RGBA").save(OUT / "T_Stadium_ChainLink_M.png", compress_level=3)
    print("chain-link ->", OUT / "T_Stadium_ChainLink_M.png")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--only", default="")
    args = parser.parse_args()
    only = {s for s in args.only.split(",") if s}
    OUT.mkdir(parents=True, exist_ok=True)
    if not only or "tiles" in only:
        build_tiles()
    if not only or "grime" in only:
        build_grime()
    if not only or "marking" in only:
        build_marking()
    if not only or "pattern" in only:
        build_pattern()
    if not only or "chainlink" in only:
        build_chainlink()
    if not only or "atlas" in only:
        import BuildStadiumAtlas as AT
        AT.build_all(OUT)


if __name__ == "__main__":
    main()
