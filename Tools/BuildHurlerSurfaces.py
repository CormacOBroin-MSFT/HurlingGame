"""Bake original tileable hurler micro-surface maps at 4096 pixels (numpy and Pillow)."""

import argparse
from pathlib import Path

import numpy as np
from PIL import Image


SIZE = 4096


def warp_noise(rng, columns, rows):
    lattice = rng.random((rows, columns), dtype=np.float32)
    padded = np.pad(lattice, ((0, 1), (0, 1)), mode="wrap")
    image = Image.fromarray(padded).resize(
        (SIZE + SIZE // columns, SIZE + SIZE // rows), Image.Resampling.BICUBIC,
    )
    x, y = SIZE // (2 * columns), SIZE // (2 * rows)
    return np.asarray(image.crop((x, y, x + SIZE, y + SIZE)), dtype=np.float32)


def bake(out, surface, seed):
    rng = np.random.default_rng(seed)
    phase = np.arange(SIZE, dtype=np.float32) * np.float32(2 * np.pi / SIZE)
    x, y = phase[None, :], phase[:, None]
    if surface == "Cloth":
        warp = np.sin(64 * x + .24 * np.sin(64 * y))
        weft = np.sin(64 * y + .24 * np.sin(64 * x))
        height = .40 * np.maximum(warp, weft) + .17 * warp * weft
    elif surface == "Leather":
        height = .7 * warp_noise(rng, 128, 128) + .16 * warp_noise(rng, 512, 512)
    elif surface == "Skin":
        pores = warp_noise(rng, 768, 768)
        height = -.32 * np.maximum(.44 - pores, 0) + .07 * warp_noise(rng, 220, 190)
    else:
        bend = np.sin(2 * y + .3 * np.sin(x)) + .35 * np.sin(5 * y)
        height = .31 * np.sin(73 * x + bend) + .15 * np.sin(137 * x + 1.7 * bend)
        height += .26 * warp_noise(rng, 64, 16)
    height += .12 * warp_noise(rng, 16, 16)

    # The base-color map carries only detail modulation so club colors stay material parameters.
    albedo = np.uint8(np.clip(228 + 34 * height, 0, 255))
    if surface == "Skin":
        tone = (warp_noise(rng, 15, 16) - .5) * 16
        rgb = np.clip(np.stack((albedo + tone * .35, albedo - tone * .42, albedo - tone * .65), axis=2), 0, 255)
        Image.fromarray(rgb.astype(np.uint8)).save(out / f"T_Hurler{surface}_BC.png")
    else:
        Image.fromarray(albedo).convert("RGB").save(out / f"T_Hurler{surface}_BC.png")
    dx = (np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1)) * -1.6
    dy = (np.roll(height, -1, axis=0) - np.roll(height, 1, axis=0)) * -1.6
    length = np.sqrt(1 + dx * dx + dy * dy)
    normal = np.empty((SIZE, SIZE, 3), dtype=np.uint8)
    normal[..., 0] = np.uint8((dx / length + 1) * 127.5)
    normal[..., 1] = np.uint8((dy / length + 1) * 127.5)
    normal[..., 2] = np.uint8((1 / length + 1) * 127.5)
    Image.fromarray(normal).save(out / f"T_Hurler{surface}_N.png")
    print(f"{surface}: {SIZE} x {SIZE} albedo and normal")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    for seed, family in enumerate(("Cloth", "Leather", "Ash", "Skin"), 238):
        bake(args.out, family, seed)
