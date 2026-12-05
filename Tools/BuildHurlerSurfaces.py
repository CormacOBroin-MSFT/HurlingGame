"""Bake real CC0 photogrammetry 2K hurler surface maps + Inter.ttf athletic jersey numerals (Pillow + numpy)."""

import argparse
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

REPO = Path(__file__).resolve().parents[1]
SIZE = 2048
FONT_TTF = REPO / "Saved" / "Stadium" / "downloads" / "Inter.ttf"
DL_HURLER = REPO / "Saved" / "HurlerKit" / "downloads"
DL_STADIUM = REPO / "Saved" / "Stadium" / "downloads" / "maps"


def normalize_bc(path: Path, gain=0.45, target=228.0) -> Image.Image:
    im = Image.open(path).convert("RGB").resize((SIZE, SIZE), Image.Resampling.LANCZOS)
    arr = np.asarray(im, dtype=np.float32)
    lum = arr[..., 0] * 0.299 + arr[..., 1] * 0.587 + arr[..., 2] * 0.114
    mean = max(float(lum.mean()), 1.0)
    mod = np.clip(target + (lum - mean) * gain, 150.0, 255.0).astype(np.uint8)
    return Image.fromarray(np.stack([mod, mod, mod], axis=-1), mode="RGB")


def copy_normal(path: Path, strength=1.0) -> Image.Image:
    im = Image.open(path).convert("RGB").resize((SIZE, SIZE), Image.Resampling.LANCZOS)
    if abs(strength - 1.0) < 1e-3:
        return im
    arr = np.asarray(im, dtype=np.float32) / 127.5 - 1.0
    arr[..., 0] *= strength
    arr[..., 1] *= strength
    length = np.sqrt(np.maximum(arr[..., 0] ** 2 + arr[..., 1] ** 2 + arr[..., 2] ** 2, 1e-6))
    arr /= length[..., None]
    return Image.fromarray(np.clip((arr + 1.0) * 127.5, 0, 255).astype(np.uint8), mode="RGB")


def warp_noise(rng, columns, rows):
    lattice = rng.random((rows, columns), dtype=np.float32)
    padded = np.pad(lattice, ((0, 1), (0, 1)), mode="wrap")
    image = Image.fromarray(padded).resize(
        (SIZE + SIZE // columns, SIZE + SIZE // rows), Image.Resampling.BICUBIC,
    )
    x, y = SIZE // (2 * columns), SIZE // (2 * rows)
    return np.asarray(image.crop((x, y, x + SIZE, y + SIZE)), dtype=np.float32)


def bake_skin(out: Path):
    rng = np.random.default_rng(241)
    pores = warp_noise(rng, 512, 512)
    fine = warp_noise(rng, 180, 160)
    height = -0.24 * np.maximum(0.46 - pores, 0.0) + 0.06 * fine + 0.08 * warp_noise(rng, 24, 24)
    albedo = np.clip(234.0 + 20.0 * height, 0, 255)
    tone = (warp_noise(rng, 18, 18) - 0.5) * 12.0
    rgb = np.clip(np.stack((albedo + tone * 0.4, albedo - tone * 0.35, albedo - tone * 0.55), axis=2), 0, 255)
    Image.fromarray(rgb.astype(np.uint8)).save(out / "T_HurlerSkin_BC.png")
    dx = (np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1)) * -1.1
    dy = (np.roll(height, -1, axis=0) - np.roll(height, 1, axis=0)) * -1.1
    length = np.sqrt(1.0 + dx * dx + dy * dy)
    normal = np.empty((SIZE, SIZE, 3), dtype=np.uint8)
    normal[..., 0] = np.uint8((dx / length + 1.0) * 127.5)
    normal[..., 1] = np.uint8((dy / length + 1.0) * 127.5)
    normal[..., 2] = np.uint8((1.0 / length + 1.0) * 127.5)
    Image.fromarray(normal).save(out / "T_HurlerSkin_N.png")
    print(f"Skin: {SIZE}x{SIZE} micro-pore BC + N")


def bake_numbers_atlas(out: Path):
    cell_w, cell_h = 204, 256
    img = Image.new("L", (cell_w * 10, cell_h), 0)
    draw = ImageDraw.Draw(img)
    font = ImageFont.truetype(str(FONT_TTF), 210)
    try:
        font.set_variation_by_axes([32, 850])
    except Exception:
        pass
    for digit in range(10):
        ch = str(digit)
        bbox = font.getbbox(ch)
        w = bbox[2] - bbox[0]
        h = bbox[3] - bbox[1]
        x = digit * cell_w + (cell_w - w) * 0.5 - bbox[0]
        y = (cell_h - h) * 0.5 - bbox[1]
        draw.text((x, y), ch, fill=255, font=font)
    img = img.resize((2048, 256), Image.Resampling.LANCZOS).filter(ImageFilter.GaussianBlur(radius=0.8))
    img.save(out / "T_HurlerNumbers_M.png", compress_level=3)
    print("Numbers: 2048x256 Inter.ttf athletic numeral atlas")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    sources = {
        "Cloth": (DL_HURLER / "Fabric030" / "Fabric030_2K-JPG_Color.jpg",
                  DL_HURLER / "Fabric030" / "Fabric030_2K-JPG_NormalGL.jpg", 0.38, 0.72),
        "Leather": (DL_HURLER / "Leather026" / "Leather026_2K-JPG_Color.jpg",
                    DL_HURLER / "Leather026" / "Leather026_2K-JPG_NormalGL.jpg", 0.42, 0.90),
        "Ash": (DL_STADIUM / "Wood049" / "Wood049_2K-JPG_Color.jpg",
                DL_STADIUM / "Wood049" / "Wood049_2K-JPG_NormalGL.jpg", 0.65, 0.85),
    }
    for family, (bc_path, n_path, gain, n_str) in sources.items():
        if not bc_path.exists() or not n_path.exists():
            raise RuntimeError(f"Missing CC0 source for {family}: {bc_path}")
        normalize_bc(bc_path, gain=gain).save(args.out / f"T_Hurler{family}_BC.png", compress_level=3)
        copy_normal(n_path, strength=n_str).save(args.out / f"T_Hurler{family}_N.png", compress_level=3)
        print(f"{family}: {SIZE}x{SIZE} CC0 scan BC + N ({bc_path.parent.name})")
    bake_skin(args.out)
    bake_numbers_atlas(args.out)
