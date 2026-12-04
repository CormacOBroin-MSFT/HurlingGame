"""Bake the PitchKit textures (runs inside Blender's Python: numpy + bpy image IO, no other dependencies).

    blender --background --factory-startup --python Tools/BuildPitchTextures.py -- --what turf --out <dir>

Everything is deterministic (fixed seeds). Source scans are read from ``Saved/PitchKit/downloads`` (fetched and
verified by ``BuildPitch.py fetch``); outputs are 8-bit PNGs named after the Unreal assets (``T_*.png``).
"""

import argparse
import math
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np  # noqa: E402

import BuildPitchCommon as C  # noqa: E402

GRASS_DIR = C.DOWNLOADS / "ambientcg" / "Grass008_4K-JPG"
SOIL_DIR = C.DOWNLOADS / "polyhaven" / "baseball_playground"

# Linear-light target mean for the mown turf, so the average pitch matches the exposure of the existing 4K turf
# (linear albedo roughly 0.05, 0.12, 0.02) while keeping the scan's own blade-level variation.
GRASS_TARGET_LINEAR = np.array([0.062, 0.126, 0.019], dtype=np.float32)
SOIL_TARGET_LINEAR = np.array([0.108, 0.082, 0.060], dtype=np.float32)


def timer(label):
    class _T:
        def __enter__(self):
            self.t = time.time()

        def __exit__(self, *exc):
            C.log(f"{label}: {time.time() - self.t:.1f}s")
    return _T()


def normalise_01(x, low=0.5, high=99.5):
    lo, hi = np.percentile(x[::7, ::7], [low, high])
    return np.clip((x - lo) / max(hi - lo, 1e-6), 0.0, 1.0)


def luminance(rgb):
    return rgb[..., 0] * 0.2126 + rgb[..., 1] * 0.7152 + rgb[..., 2] * 0.0722


def bake_scan_layer(prefix, folder, names, target_linear, out, saturation=1.0, contrast=1.0, rough_range=None):
    """Grade one 4K scan into BC (sRGB), N (OpenGL normal) and ORH (AO, roughness, height) maps."""
    color = C.read_image(folder / names["color"])[..., :3]
    linear = C.srgb_to_linear(color)
    del color
    lum = luminance(linear)[..., None]
    linear = lum + (linear - lum) * saturation                       # desaturate/saturate around luminance
    mean = linear.reshape(-1, 3).mean(axis=0)
    linear *= target_linear / np.maximum(mean, 1e-6)                 # match the target mean per channel
    if contrast != 1.0:
        pivot = linear.reshape(-1, 3).mean(axis=0)
        linear = np.maximum(pivot + (linear - pivot) * contrast, 0.002)
    C.write_png(out / f"{prefix}_BC.png", C.to_u8(C.linear_to_srgb(linear)))
    stats = linear.reshape(-1, 3).mean(axis=0)
    C.log(f"{prefix}_BC mean linear {stats.round(4)}")
    del linear, lum

    normal = C.read_image(folder / names["normal"])[..., :3]
    C.write_png(out / f"{prefix}_N.png", C.to_u8(normal))
    del normal

    ao = C.read_image(folder / names["ao"])[..., 0]
    rough = C.read_image(folder / names["rough"])[..., 0]
    disp = C.read_image(folder / names["disp"])[..., 0]
    if rough_range:
        rough = rough_range[0] + normalise_01(rough) * (rough_range[1] - rough_range[0])
    height = normalise_01(disp)
    orh = np.stack([ao, rough, height], axis=-1)
    C.write_png(out / f"{prefix}_ORH.png", C.to_u8(orh))
    C.log(f"{prefix}_ORH means AO {ao.mean():.3f} rough {rough.mean():.3f} height {height.mean():.3f}")
    return {"mean_bc_linear": [round(float(v), 5) for v in stats],
            "mean_orh": [round(float(ao.mean()), 4), round(float(rough.mean()), 4), round(float(height.mean()), 4)]}


def bake_turf_layers(out):
    stats = {}
    with timer("grass layer"):
        stats["grass"] = bake_scan_layer("T_PitchGrass", GRASS_DIR, {
            "color": "Grass008_4K-JPG_Color.jpg", "normal": "Grass008_4K-JPG_NormalGL.jpg",
            "ao": "Grass008_4K-JPG_AmbientOcclusion.jpg", "rough": "Grass008_4K-JPG_Roughness.jpg",
            "disp": "Grass008_4K-JPG_Displacement.jpg"}, GRASS_TARGET_LINEAR, out, saturation=0.92, contrast=1.05)
    with timer("soil layer"):
        stats["soil"] = bake_scan_layer("T_PitchSoil", SOIL_DIR, {
            "color": "baseball_playground_diff_4k.jpg", "normal": "baseball_playground_nor_gl_4k.jpg",
            "ao": "baseball_playground_ao_4k.jpg", "rough": "baseball_playground_rough_4k.jpg",
            "disp": "baseball_playground_disp_4k.jpg"}, SOIL_TARGET_LINEAR, out, saturation=0.75)
    return stats


def bake_variation(out):
    """Tileable 2048 noise used by the shader at two incommensurate scales to break up repetition."""
    with timer("variation map"):
        size = 2048
        low = C.fractal_noise((size, size), 201, beta=2.4, cutoff_high=48)
        mid = C.fractal_noise((size, size), 202, beta=2.0, cutoff_high=110)
        high = C.fractal_noise((size, size), 203, beta=1.3, cutoff_high=420)
        blotch = C.fractal_noise((size, size), 204, beta=3.0, cutoff_high=14)
        maps = np.stack([low, mid, high, blotch], axis=-1)
        maps = np.clip(0.5 + 0.165 * maps, 0.0, 1.0)
        C.write_png(out / "T_PitchVariation_M.png", C.to_u8(maps))


# --- Macro control map ---------------------------------------------------------------------------------------
MACRO_W, MACRO_H = 4096, 2560


def macro_coordinates():
    """World coordinates (cm) of every macro texel centre: X to the right goal, Y toward the far touchline."""
    dx = C.SURFACE_SIZE[0] / MACRO_W
    dy = C.SURFACE_SIZE[1] / MACRO_H
    x = (-C.SURFACE_HALF_X + (np.arange(MACRO_W, dtype=np.float32) + 0.5) * dx)[None, :]
    y = (C.SURFACE_HALF_Y - (np.arange(MACRO_H, dtype=np.float32) + 0.5) * dy)[:, None]
    return x, y, dx, dy


def blob(dx, dy, sx, sy):
    return np.exp(-0.5 * ((dx / sx) ** 2 + (dy / sy) ** 2))


def draw_splats(canvas, points, radius_px, strength):
    """Accumulate soft round splats (float strength) at integer pixel points on a canvas, in place."""
    r = int(math.ceil(radius_px * 2))
    ys, xs = np.mgrid[-r:r + 1, -r:r + 1]
    kernel = np.exp(-0.5 * (xs * xs + ys * ys) / (radius_px ** 2)).astype(np.float32)
    h, w = canvas.shape
    for (px, py), s in zip(points, strength):
        x0, y0 = int(round(px)) - r, int(round(py)) - r
        x1, y1 = x0 + 2 * r + 1, y0 + 2 * r + 1
        kx0, ky0 = max(0, -x0), max(0, -y0)
        cx0, cy0 = max(0, x0), max(0, y0)
        cx1, cy1 = min(w, x1), min(h, y1)
        if cx1 <= cx0 or cy1 <= cy0:
            continue
        canvas[cy0:cy1, cx0:cx1] += kernel[ky0:ky0 + (cy1 - cy0), kx0:kx0 + (cx1 - cx0)] * s


def bake_macro(out):
    """RGBA linear control map covering the textured area: R wear, G patch variation, B scuffs, A dryness."""
    with timer("macro map"):
        x, y, dx, dy = macro_coordinates()
        ax, ay = np.abs(x), np.abs(y)
        in_front = C.GOAL_LINE - ax                          # distance in front of the nearest goal line (cm)
        side_gap = C.TOUCHLINE - ay                          # distance inside the nearest touchline (cm)
        on_pitch = C.smoothstep(-80.0, 80.0, np.minimum(side_gap, in_front)).astype(np.float32)

        wear = 0.88 * blob(in_front - 260.0, ay, 340.0, 380.0)                      # keeper's patch
        wear += 0.48 * blob(in_front - 120.0, ay, 150.0, 600.0)                     # goal-line scuffing between posts
        wear += 0.40 * blob(in_front - 1300.0, ay, 520.0, 520.0)                    # 13 m line / puck-out spot
        wear += 0.28 * blob(in_front - 550.0, ay, 700.0, 1100.0)                    # approach to goal
        wear += 0.40 * blob(ax, ay, 420.0, 420.0)                                   # throw-in at the centre
        wear += 0.20 * blob(ax, ay, 240.0, 2300.0)                                  # halfway line crossings
        wear += 0.20 * blob(ax - 2750.0, ay, 260.0, 1900.0)                         # 45 m lines
        wear += 0.30 * blob(side_gap - 140.0, ax * 0.0, 190.0, 1.0) * C.smoothstep(7000.0, 5200.0, ax)  # touchline running
        wear *= on_pitch
        n_fine = C.fractal_noise((MACRO_H, MACRO_W), 101, beta=2.6, cutoff_high=900)
        n_mid = C.fractal_noise((MACRO_H, MACRO_W), 102, beta=3.0, cutoff_high=140)
        wear = np.clip(wear * (0.80 + 0.28 * n_fine) + 0.05 * n_mid * (wear > 0.04), 0.0, 1.0)
        wear = np.clip((wear - 0.05) * 1.10, 0.0, 1.0)

        patch = C.fractal_noise((MACRO_H, MACRO_W), 103, beta=3.2, cutoff_high=70)
        patch2 = C.fractal_noise((MACRO_H, MACRO_W), 104, beta=2.2, cutoff_high=420)
        patch_map = np.clip(0.5 + 0.20 * patch + 0.09 * patch2, 0.0, 1.0)

        dry_n = C.fractal_noise((MACRO_H, MACRO_W), 105, beta=3.0, cutoff_high=60)
        dryness = 0.30 + 0.20 * dry_n + 0.55 * C.gaussian_blur_fft(wear, 14.0) + 0.14 * (1.0 - on_pitch)
        dryness = np.clip(dryness, 0.0, 1.0)

        scuff = np.zeros((MACRO_H, MACRO_W), dtype=np.float32)
        rng = np.random.default_rng(777)
        weight = C.gaussian_blur_fft(wear, 8.0) + 0.10
        weight *= on_pitch
        flat = weight.ravel() / weight.sum()
        count = 2600
        picks = rng.choice(flat.size, size=count, p=flat)
        py0, px0 = np.divmod(picks, MACRO_W)
        for i in range(count):
            length = rng.uniform(5.0, 15.0)                                         # texels (~20-60 cm)
            heading = rng.uniform(0.0, math.tau)
            bend = rng.normal(0.0, 0.08)
            steps = max(int(length), 3)
            pts, strengths = [], []
            h, p = heading, np.array([px0[i], py0[i]], dtype=np.float64)
            for _ in range(steps):
                pts.append((p[0], p[1]))
                strengths.append(rng.uniform(0.25, 0.55))
                h += bend
                p = p + np.array([math.cos(h), math.sin(h)])
            draw_splats(scuff, pts, 0.9, strengths)
        divots = rng.choice(flat.size, size=700, p=flat)
        dpy, dpx = np.divmod(divots, MACRO_W)
        draw_splats(scuff, list(zip(dpx.astype(float), dpy.astype(float))), 1.6, rng.uniform(0.5, 1.0, 700))
        scuff = np.clip(scuff, 0.0, 1.0)

        macro = np.stack([wear, patch_map, scuff, dryness], axis=-1)
        C.write_png(out / "T_PitchMacro_M.png", C.to_u8(macro))
        preview = macro.copy()
        preview[..., 3] = 1.0
        C.write_png(out / "preview_macro.png", C.to_u8(C.resize_box(preview, MACRO_H // 4, MACRO_W // 4)))
        C.log(f"macro wear mean {wear.mean():.3f} max {wear.max():.3f}; scuff mean {scuff.mean():.4f}")
        return macro


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--what", default="turf")
    parser.add_argument("--out", default=str(C.BUILD / "textures"))
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    wanted = set(args.what.split(","))
    import BuildPitchTexturesGoal as TG
    if "goal" in wanted or "all" in wanted:
        TG.bake_goal_paint(out)
        TG.bake_goal_pad(out)
    if "net" in wanted or "all" in wanted:
        TG.bake_nets(out)
    if "sliotar" in wanted or "all" in wanted:
        import BuildPitchTexturesBall as TB
        TB.bake_sliotar(out, C.BUILD / "data" / "sliotar_layout.json")
    if "turf" in wanted or "all" in wanted:
        stats = bake_turf_layers(out)
        bake_variation(out)
        bake_macro(out)
        C.write_json(out / "texture_stats.json", stats)
    C.log("textures done")


main()
