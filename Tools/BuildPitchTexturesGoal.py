"""Textures for the goal paint, post padding and the two nets (Blender Python + numpy, deterministic)."""

import math
from pathlib import Path

import numpy as np

import BuildPitchCommon as C


def smooth(a, b, x):
    return C.smoothstep(a, b, x)


def blur(x, sigma_px):
    return C.gaussian_blur_fft(x, sigma_px)


def disc_noise_mask(shape, rng, count, radius_range_px):
    """Sum of soft round blobs at random positions (wrapped); used for chips and stains."""
    h, w = shape
    canvas = np.zeros(shape, dtype=np.float32)
    strokes, strengths = [], []
    for _ in range(count):
        strokes.append(np.array([[rng.uniform(0, w), rng.uniform(0, h)]]))
        strengths.append(1.0)
    radius = float(np.mean(radius_range_px))
    C.draw_strokes(canvas, strokes, radius, strengths)
    return canvas


def random_strokes(rng, count, size_px, length_px, vertical_bias=0.0, step=1.0, bend=0.02):
    """Random polylines in pixel space; vertical_bias 1 makes them follow the vertical (y) axis."""
    h, w = size_px
    strokes = []
    for _ in range(count):
        n = max(int(rng.uniform(*length_px) / step), 3)
        x, y = rng.uniform(0, w), rng.uniform(0, h)
        if rng.uniform() < vertical_bias:
            heading = math.pi / 2 + rng.normal(0.0, 0.25)
        else:
            heading = rng.uniform(0.0, math.tau)
        pts = []
        for _ in range(n):
            pts.append((x, y))
            heading += rng.normal(0.0, bend)
            x += math.cos(heading) * step
            y += math.sin(heading) * step
        strokes.append(np.array(pts))
    return strokes


# --- goal paint --------------------------------------------------------------------------------------------------
def bake_goal_paint(out):
    """White powder-coated steel: 44 x 88 cm tile at 4096 high. BC (RGB albedo, A rust), N (OpenGL), ORM (AO, rough,
    chip mask in B so the material can expose bare steel)."""
    w, h = 2048, 4096
    ext = (44.0, 88.0)
    pitch = (ext[0] / w, ext[1] / h)
    shape = (h, w)
    rng = np.random.default_rng(1001)
    peel = C.physical_noise(shape, ext, 11, beta=1.2, min_cm=0.04, max_cm=0.45)
    grain = C.physical_noise(shape, ext, 12, beta=0.4, min_cm=0.015, max_cm=0.07)
    height = peel * 0.0055 + grain * 0.0010

    # chips: sparse irregular flakes plus scratches, both biased to run along the post
    chip_seed = disc_noise_mask(shape, rng, 130, (9, 24))
    chip_noise = C.physical_noise(shape, ext, 13, beta=1.0, min_cm=0.03, max_cm=0.9)
    chips = ((chip_seed * (0.65 + 0.35 * np.clip(chip_noise, -1, 1)) > 0.70)).astype(np.float32)
    scratches = np.zeros(shape, dtype=np.float32)
    C.draw_strokes(scratches, random_strokes(rng, 90, shape, (45, 300), vertical_bias=0.7, bend=0.012), 0.7,
                   [rng.uniform(0.5, 1.0) for _ in range(90)])
    scratch_mask = (scratches > 0.55).astype(np.float32)
    chip_all = np.clip(chips + scratch_mask * (chip_noise > -0.2), 0, 1)
    chip_soft = blur(chip_all, 0.9)
    height = height - 0.010 * chip_soft - 0.004 * blur(chip_all, 0.4)

    # grime: rain streaks, soft dirt, ball scuffs
    streaks = C.anisotropic_noise(shape, ext, 21, 0.30, 16.0)
    soft = C.physical_noise(shape, ext, 22, beta=2.4, min_cm=1.2, max_cm=26.0)
    grime = np.clip(0.42 + 0.20 * streaks + 0.17 * soft, 0.0, 1.0)
    dark = smooth(0.52, 0.98, grime)
    scuff = np.zeros(shape, dtype=np.float32)
    C.draw_strokes(scuff, random_strokes(rng, 70, shape, (140, 560), vertical_bias=0.15, bend=0.05), 9.0,
                   [rng.uniform(0.12, 0.34) for _ in range(70)])
    scuff = np.clip(scuff, 0, 1)
    scuff *= 0.55 + 0.45 * np.clip(C.physical_noise(shape, ext, 23, beta=0.8, min_cm=0.04, max_cm=0.6) * 0.5 + 0.5, 0, 1)
    algae = smooth(0.2, 1.1, streaks) * smooth(-0.2, 0.9, soft)

    albedo = np.full(shape + (3,), 0.80, dtype=np.float32) * np.array([1.0, 0.99, 0.96], dtype=np.float32)
    albedo *= (1.0 - 0.40 * dark)[..., None]
    albedo *= (1.0 - 0.80 * np.clip(scuff * 1.6, 0, 1))[..., None]
    albedo *= (1.0 - 0.18 * algae[..., None] * np.array([0.9, 0.2, 0.9], dtype=np.float32))
    albedo *= (1.0 + 0.025 * peel)[..., None]
    albedo = np.clip(albedo, 0.01, 0.9)

    rust = np.clip(2.6 * C.gaussian_blur_fft(chips, 0.6) + 0.0, 0, 1)
    down = np.roll(C.gaussian_blur_fft(chips, 3.0), 24, axis=0)
    rust = np.clip(rust * 0.7 + 1.8 * down * np.clip(streaks * 0.5 + 0.35, 0, 1), 0, 1)
    rust *= (C.physical_noise(shape, ext, 24, beta=1.6, min_cm=0.1, max_cm=3.0) > -0.2)

    rough = 0.38 + 0.035 * peel + 0.22 * dark + 0.20 * scuff - 0.05 * chip_soft + 0.04 * grain
    ao = np.clip(1.0 - 0.55 * blur(chip_all, 0.5) - 0.12 * scratch_mask, 0.0, 1.0)
    chip_mask = np.clip(chip_soft * 3.0, 0, 1) * (chip_all > 0.2)

    bc = np.concatenate([C.linear_to_srgb(albedo), np.clip(rust, 0, 1)[..., None]], axis=-1)
    C.write_png(out / "T_GoalPaint_BC.png", C.to_u8(bc))
    C.write_png(out / "T_GoalPaint_N.png", C.to_u8(C.normal_from_height(height, pitch, strength=1.0)))
    orm = np.stack([ao, np.clip(rough, 0.05, 1.0), chip_mask], axis=-1)
    C.write_png(out / "T_GoalPaint_ORM.png", C.to_u8(orm))
    C.log(f"goal paint: chip coverage {float(chip_mask.mean()):.4f}, rust {float(rust.mean()):.4f}")


# --- post padding ------------------------------------------------------------------------------------------------
def bake_goal_pad(out):
    """Yellow vinyl post padding wrapped once round the 66 cm circumference and 191 cm tall: hazard bands at the base,
    black top band, stitched seams, hook-and-loop overlap strip at u = 0 (the back of the post)."""
    w, h = 2048, 4096
    ext = (66.0, 191.0)
    pitch = (ext[0] / w, ext[1] / h)
    shape = (h, w)
    rng = np.random.default_rng(1002)
    x = ((np.arange(w, dtype=np.float32) + 0.5) * pitch[0])[None, :]
    z = ((h - 0.5 - np.arange(h, dtype=np.float32)) * pitch[1])[:, None]       # cm above the pad bottom

    yellow = np.array([0.80, 0.47, 0.010], dtype=np.float32)
    black = np.array([0.028, 0.028, 0.030], dtype=np.float32)
    band_top = 191.0 - 17.0
    period = 66.0 / 6.0
    hazard = ((((x + z) / period) % 1.0) < 0.5).astype(np.float32)
    hazard_zone = (z < 30.0).astype(np.float32)
    top_zone = (z > band_top).astype(np.float32)
    black_mask = np.clip(hazard_zone * hazard + top_zone, 0, 1)
    black_mask = blur(black_mask, 1.3)
    albedo = yellow[None, None, :] * (1.0 - black_mask[..., None]) + black[None, None, :] * black_mask[..., None]

    wrinkles_v = C.anisotropic_noise(shape, ext, 31, 1.6, 30.0)
    wrinkles_h = C.anisotropic_noise(shape, ext, 32, 18.0, 1.4)
    grain = C.physical_noise(shape, ext, 33, beta=0.6, min_cm=0.05, max_cm=0.3)
    height = 0.05 * wrinkles_v + 0.035 * wrinkles_h + 0.003 * grain
    # stitched seams along the band boundaries: dashes 0.9 cm long every 1.3 cm
    stitch = np.zeros(shape, dtype=np.float32)
    for zc in (30.0, band_top, 14.0, 177.0):
        line = np.abs(z - zc) < 0.07
        dashes = ((x % 1.3) < 0.9)
        stitch = np.maximum(stitch, (line & dashes).astype(np.float32))
    stitch = blur(stitch, 0.9)
    albedo *= (1.0 - 0.55 * np.clip(stitch * 2.0, 0, 1))[..., None]
    height -= 0.015 * np.clip(stitch * 2.0, 0, 1)
    # hook-and-loop overlap strip, 2.2 cm wide centred on u = 0 (wraps), with a stepped edge
    xs = np.minimum(x, 66.0 - x)
    strip = (xs < 1.1).astype(np.float32)
    strip = blur(strip, 1.0)
    albedo *= (1.0 - 0.08 * strip)[..., None]
    height += 0.06 * strip
    height -= 0.05 * np.exp(-((xs - 1.12) / 0.07) ** 2)
    # soft wear: dirt at the base, grey ball scuffs, sun fade patches
    low = C.physical_noise(shape, ext, 34, beta=2.4, min_cm=2.0, max_cm=45.0)
    ground = np.clip(1.0 - z / 70.0, 0, 1) ** 1.4
    dirt = np.clip(ground * (0.55 + 0.45 * low) + 0.12 * np.clip(low, 0, 1), 0, 1)
    scuff = np.zeros(shape, dtype=np.float32)
    C.draw_strokes(scuff, random_strokes(rng, 90, shape, (70, 360), vertical_bias=0.1, bend=0.06), 11.0,
                   [rng.uniform(0.10, 0.30) for _ in range(90)])
    scuff = np.clip(scuff * (0.5 + 0.5 * np.clip(grain * 0.5 + 0.7, 0, 1)), 0, 1)
    fade = smooth(0.1, 1.2, C.physical_noise(shape, ext, 35, beta=2.8, min_cm=8.0, max_cm=90.0))
    albedo[..., 1] *= 1.0 + 0.18 * fade
    albedo[..., 2] += 0.02 * fade
    albedo *= (1.0 - 0.52 * dirt)[..., None] * np.array([1.0, 0.96, 0.90], dtype=np.float32)
    albedo = albedo * (1.0 - 0.7 * scuff[..., None]) + 0.35 * scuff[..., None] * 0.6
    albedo *= (1.0 + 0.045 * wrinkles_v - 0.03 * wrinkles_h)[..., None]
    albedo = np.clip(albedo, 0.008, 0.9)

    rough = np.clip(0.46 + 0.10 * dirt + 0.18 * scuff + 0.03 * grain - 0.03 * (1 - black_mask), 0.2, 0.95)
    ao = np.clip(1.0 - 0.35 * np.clip(-wrinkles_v * 0.3, 0, 1) - 0.25 * np.clip(-wrinkles_h * 0.3, 0, 1)
                 - 0.5 * np.clip(stitch * 2.0, 0, 1) * 0.4, 0.3, 1.0)
    C.write_png(out / "T_GoalPad_BC.png", C.to_u8(C.linear_to_srgb(albedo)))
    C.write_png(out / "T_GoalPad_N.png", C.to_u8(C.normal_from_height(height, pitch, strength=1.0)))
    C.write_png(out / "T_GoalPad_ORM.png", C.to_u8(np.stack([ao, rough, np.zeros_like(ao)], axis=-1)))
    C.log("goal pad baked")


# --- netting -------------------------------------------------------------------------------------------------------
def bake_net(out, name, cell_cm, cord_cm, cells, size, color_linear, knot_scale=1.7, twist_cm=0.9, seed=1):
    """Square-mesh knotted netting: BC (RGB, A = cord coverage) and N (OpenGL), tiling ``cells`` x ``cells``."""
    extent = cell_cm * cells
    pitch = extent / size
    coords = (np.arange(size, dtype=np.float32) + 0.5) * pitch
    x = coords[None, :]
    y = coords[:, None]
    radius = cord_cm * 0.5
    px = np.abs((x % cell_cm) - cell_cm * 0.5)                   # distance to the nearest vertical cord
    py = np.abs((y % cell_cm) - cell_cm * 0.5)                   # distance to the nearest horizontal cord
    rng = np.random.default_rng(seed)
    cord_index_x = np.floor(x / cell_cm)
    cord_index_y = np.floor(y / cell_cm)
    # per-cord brightness so no two strands are identical, and a fine fibre fuzz
    tone_v = 0.93 + 0.07 * np.sin(cord_index_x * 12.9898 + 4.1) * np.cos(cord_index_x * 4.37)
    tone_h = 0.93 + 0.07 * np.sin(cord_index_y * 9.1337 + 1.7) * np.cos(cord_index_y * 5.81)
    height_v = np.sqrt(np.clip(radius * radius - px * px, 0, None))
    height_h = np.sqrt(np.clip(radius * radius - py * py, 0, None))
    alpha_v = np.clip((radius - px) / pitch + 0.5, 0, 1)
    alpha_h = np.clip((radius - py) / pitch + 0.5, 0, 1)
    knot_radius = radius * knot_scale
    d = np.sqrt(px * px + py * py)
    height_k = np.sqrt(np.clip(knot_radius * knot_radius - d * d, 0, None)) * 1.1
    alpha_k = np.clip((knot_radius - d) / pitch + 0.5, 0, 1)
    height = np.maximum(np.maximum(height_v, height_h), height_k)
    alpha = np.maximum(np.maximum(alpha_v, alpha_h), alpha_k)
    # braided twist: slanted bands along each cord plus the knot's own wrap
    phase_v = y / twist_cm + (np.where((x % cell_cm) > cell_cm * 0.5, 1.0, -1.0) * px / radius) * 0.35
    phase_h = x / twist_cm + (np.where((y % cell_cm) > cell_cm * 0.5, 1.0, -1.0) * py / radius) * 0.35
    twist_v = 0.5 + 0.5 * np.sin(math.tau * phase_v)
    twist_h = 0.5 + 0.5 * np.sin(math.tau * phase_h)
    knot_twist = 0.5 + 0.5 * np.sin(math.tau * (np.arctan2(py, px) * 1.9 + d / (radius * 0.9)))
    pick_k = alpha_k > np.maximum(alpha_v, alpha_h) - 0.001
    shade = np.where(pick_k, 0.82 + 0.18 * knot_twist, np.where(alpha_v >= alpha_h, 0.86 + 0.14 * twist_v, 0.86 + 0.14 * twist_h))
    tone = np.where(alpha_v >= alpha_h, tone_v, tone_h)
    fuzz = C.physical_noise((size, size), (extent, extent), seed + 5, beta=0.8, min_cm=pitch * 1.5, max_cm=cord_cm * 0.9)
    occlusion = 1.0 - 0.28 * np.clip(1.0 - d / (radius * 3.0), 0, 1) * (1.0 - alpha_k * 0.5)
    albedo = color_linear[None, None, :] * (shade * tone * occlusion * (1.0 + 0.06 * fuzz))[..., None]
    bc = np.concatenate([C.linear_to_srgb(np.clip(albedo, 0.004, 1.0)), alpha[..., None]], axis=-1)
    C.write_png(out / f"{name}_BC.png", C.to_u8(bc))
    C.write_png(out / f"{name}_N.png", C.to_u8(C.normal_from_height(height.astype(np.float32), (pitch, pitch), 0.6)))
    C.log(f"{name}: {cell_cm} cm cells, {cord_cm} cm cord, mean coverage {float(alpha.mean()):.3f}")


def bake_nets(out):
    bake_net(out, "T_NetGoal", 10.0, 0.46, 8, 4096, np.array([0.70, 0.70, 0.66], dtype=np.float32), 1.75, 0.95, seed=41)
    bake_net(out, "T_NetBackstop", 5.0, 0.34, 8, 4096, np.array([0.060, 0.078, 0.062], dtype=np.float32), 1.8, 0.7, seed=42)
