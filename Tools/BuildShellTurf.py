"""Build EA Sports FC-style 6-Layer Volumetric Shell-Fur Photoreal Turf assets:

1. ``SM_TurfShells.fbx`` — 6-layer stacked planar shell mesh covering 162 m x 102 m (exact pitch + runoff)
   at heights Z = 0.55, 1.15, 1.80, 2.50, 3.25, 4.10 cm with VertexColor.R = normalized shell height [0.14..1.0]
   and UV0 matching SM_PitchSurface bit-for-bit.
2. ``T_TurfBladeShell_M.png`` — Seamless 1024x1024 RGBA procedural high-density tapered curved grass-blade
   heightfield/density map (R = blade height, G = per-blade warm/cool hash, B = blade directional lean,
   A = root tuft cluster) calibrated for thick velvety coverage across all 6 shells.
3. ``T_TurfSkidDecal_BC/N/M.png`` — 512x512 torn Irish loam boot-skid / divot decal PBR textures.

Usage:
  Inside Blender 4.5 headless (generates both textures and FBX):
      blender.exe --background --factory-startup --python-exit-code 1 --python Tools\\BuildShellTurf.py -- --out Saved\\Fleet\\R1B\\Build
  Standalone Python (generates textures, and optionally invokes Blender for the FBX):
      python Tools\\BuildShellTurf.py --textures-only --out Saved\\Fleet\\R1B\\Build
"""

import argparse
import json
import math
import sys
import time
from pathlib import Path

import numpy as np

TOOLS_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_DIR))
import BuildPitchCommon as C  # noqa: E402

REPO = TOOLS_DIR.parent
DEFAULT_OUT = REPO / "Saved" / "Fleet" / "R1B" / "Build"

SHELL_Z_CM = (0.55, 1.15, 1.80, 2.50, 3.25, 4.10)
SHELL_NORM_R = (0.14, 0.28, 0.44, 0.61, 0.79, 1.00)
SHELL_LAYER_G = (0.00, 0.20, 0.40, 0.60, 0.80, 1.00)
SHELL_STAGGER_B = (0.00, 0.17, 0.33, 0.50, 0.67, 0.83)

# Must match M_TurfShells shader threshold formula: shellThresh = shellH * 0.86
SHELL_THRESH_SCALE = 0.86
TARGET_DUAL_FILL = (0.85, 0.68, 0.50, 0.34, 0.20, 0.10)


def _parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    parser = argparse.ArgumentParser(description="Build 6-layer volumetric shell-fur turf mesh and textures.")
    parser.add_argument("--out", default=str(DEFAULT_OUT), help="Output directory for FBX and PNG files.")
    parser.add_argument("--textures-only", action="store_true", help="Generate PNG textures only (no Blender needed).")
    parser.add_argument("--mesh-only", action="store_true", help="Generate SM_TurfShells.fbx only (requires Blender).")
    return parser.parse_args(argv)


def _calibrate_height_cdf(raw_height, secondary_scale=0.90):
    """Apply a smooth piecewise-linear monotonic tone curve to raw_height so dual-scale rotated max(h1, h2*s)
    matches TARGET_DUAL_FILL across all 6 shell thresholds without flat quantization or clipping."""
    thresholds = [r * SHELL_THRESH_SCALE for r in SHELL_NORM_R]
    # For independent h1 ~ F and h2 ~ F, P(max(h1, h2*s) > t) = 1 - F(t) * F(min(t/s, 1.0)).
    # Solve iteratively for F(t) (equivalently single-tap survival p(t) = 1 - F(t)) at each threshold.
    # Start with exact approximation assuming F(t/s) >= F(t):
    # At each threshold t_k, desired dual survival D_k = 1 - (1 - p_k)*(1 - p_hi)
    # Solve directly by monotonic interpolation on sorted quantiles of raw_height.
    flat = np.sort(raw_height.ravel())
    n = flat.size

    # Initial estimate of single-tap survival p_k from D_k assuming p(t/s) ~ 0.65 * p(t)
    single_surv = []
    for dk in TARGET_DUAL_FILL:
        # 1 - (1-p)*(1-0.62*p) = dk -> quadratic for p
        # 1.62*p - 0.62*p^2 = dk
        disc = max(1.62 * 1.62 - 4.0 * 0.62 * dk, 0.0)
        p = (1.62 - math.sqrt(disc)) / (2.0 * 0.62)
        single_surv.append(float(np.clip(p, 0.02, 0.96)))

    # Refine single_surv directly against actual rotated dual-scale simulation (6 iterations converge to <0.3%)
    h, w = raw_height.shape
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    cs, sn = math.cos(math.radians(37.0)), math.sin(math.radians(37.0))
    scale2 = 1.0 / 1.37
    u2 = np.mod((xx * cs - yy * sn) * scale2 + 0.31 * w, w).astype(np.int32)
    v2 = np.mod((xx * sn + yy * cs) * scale2 + 0.67 * h, h).astype(np.int32)

    def apply_curve(arr, survs):
        # Source quantile knots corresponding to single-tap survival probabilities
        q_probs = [0.0] + [1.0 - p for p in survs] + [1.0]
        src_knots = [float(flat[min(max(int(qp * (n - 1)), 0), n - 1)]) for qp in q_probs]
        # Ensure strictly increasing source knots
        for idx in range(1, len(src_knots)):
            if src_knots[idx] <= src_knots[idx - 1] + 1e-5:
                src_knots[idx] = src_knots[idx - 1] + 1e-4
        dst_knots = [0.0] + list(thresholds) + [1.0]
        return np.interp(arr, src_knots, dst_knots).astype(np.float32)

    calibrated = apply_curve(raw_height, single_surv)
    for _ in range(14):
        dual = np.maximum(calibrated, calibrated[v2, u2] * secondary_scale)
        updated = list(single_surv)
        for k, (th, target_d) in enumerate(zip(thresholds, TARGET_DUAL_FILL)):
            actual_d = float((dual > th).mean())
            err = target_d - actual_d
            updated[k] = float(np.clip(updated[k] + err * 0.72, 0.015, 0.96))
        # Enforce strictly decreasing survival with shell height
        for k in range(1, len(updated)):
            updated[k] = min(updated[k], updated[k - 1] - 0.012)
        single_surv = updated
        calibrated = apply_curve(raw_height, single_surv)

    dual = np.maximum(calibrated, calibrated[v2, u2] * secondary_scale)
    single_stats = [round(float((calibrated > th).mean()) * 100.0, 2) for th in thresholds]
    dual_stats = [round(float((dual > th).mean()) * 100.0, 2) for th in thresholds]
    return calibrated, single_stats, dual_stats


def build_blade_shell_texture(out_dir):
    """Generate seamless 1024x1024 T_TurfBladeShell_M.png:
      R = tapered curved blade height [0..1]
      G = per-blade warm/cool chlorophyll hash [0..1]
      B = blade directional lean azimuth [0..1]
      A = root tuft cluster density [0..1]
    """
    t0 = time.time()
    size = 1024
    rng = np.random.default_rng(4217)

    # Periodic tuft-cluster density map (real perennial ryegrass grows in tight overlapping tufts)
    tuft_macro = C.fractal_noise((size, size), seed=5101, beta=1.8, cutoff_low=6.0, cutoff_high=36.0)
    tuft_micro = C.fractal_noise((size, size), seed=5102, beta=1.4, cutoff_low=24.0, cutoff_high=120.0)
    tuft_field = C.smoothstep(-1.55, 1.45, tuft_macro * 0.68 + tuft_micro * 0.32)

    # Periodic swirl orientation field so neighbouring blades in a tuft bend with subtle organic flow
    swirl_x = C.fractal_noise((size, size), seed=5103, beta=2.2, cutoff_low=4.0, cutoff_high=24.0)
    swirl_y = C.fractal_noise((size, size), seed=5104, beta=2.2, cutoff_low=4.0, cutoff_high=24.0)
    swirl_ang = np.arctan2(swirl_y, swirl_x)

    # Zero blurry cloud blobs in height_map — every shell slice must be 100% crisp individual ryegrass blades!
    height_map = np.zeros((size, size), dtype=np.float32)
    hash_map = np.clip(0.45 + 0.10 * tuft_micro, 0.15, 0.85).astype(np.float32)
    lean_map = np.mod(swirl_ang / (2.0 * math.pi), 1.0).astype(np.float32)
    root_accum = (tuft_field * 0.45).astype(np.float32)

    # Real stadium hybrid perennial ryegrass density: 128 x 128 = 16,384 curved tapering blades per 42x42 cm tile
    # (~9.3 blades/cm^2 -> ~930,000 crisp blades per 100 m^2 with lush overlapping tiller crowns and razor-sharp tips!)
    grid_n = 128
    cell = size / float(grid_n)
    gx, gy = np.meshgrid(np.arange(grid_n), np.arange(grid_n), indexing="xy")
    rx = np.mod((gx.ravel() + rng.uniform(0.05, 0.95, grid_n * grid_n)) * cell, size).astype(np.float32)
    ry = np.mod((gy.ravel() + rng.uniform(0.05, 0.95, grid_n * grid_n)) * cell, size).astype(np.float32)
    n_blades = rx.size

    rix = np.mod(np.round(rx).astype(np.int32), size)
    riy = np.mod(np.round(ry).astype(np.int32), size)
    local_tuft = tuft_field[riy, rix]

    # Diverse multi-canopy height distribution: lush dense base + mid canopy + crisp hero sunlit tips
    u_h = rng.random(n_blades).astype(np.float32)
    blade_h = np.clip(0.18 + 0.82 * (u_h ** 0.85) * (0.90 + 0.14 * local_tuft), 0.15, 1.00).astype(np.float32)

    # Per-blade physical dimensions in texels (1 texel = 0.41 mm at 42 cm tile)
    base_w = rng.uniform(8.8, 14.0, n_blades).astype(np.float32)       # lush overlapping tiller crown at root
    base_t = base_w * rng.uniform(0.62, 0.84, n_blades).astype(np.float32)
    lean_px = rng.uniform(3.2, 11.0, n_blades).astype(np.float32) * (0.45 + 0.65 * blade_h)
    theta = (swirl_ang[riy, rix] * 0.42 + rng.uniform(-math.pi, math.pi, n_blades) * 0.78).astype(np.float32)
    cos_t = np.cos(theta)
    sin_t = np.sin(theta)

    # Per-blade chlorophyll hash (G) and lean direction encoding (B)
    col_hash = np.clip(0.50 + rng.normal(0.0, 0.21, n_blades) + (blade_h - 0.55) * 0.16, 0.06, 0.95).astype(np.float32)
    lean_code = np.mod(theta / (2.0 * math.pi), 1.0).astype(np.float32)

    # Rasterize each curved blade across 8 stacked elliptical arc cross-sections from root (t=0) to tip (t=1)
    half_k = 8  # 17x17 kernel (7.0 mm radius)
    offs = np.arange(-half_k, half_k + 1, dtype=np.float32)
    oy, ox = np.meshgrid(offs, offs, indexing="ij")

    n_slices = 8
    chunk_size = 512
    for s_idx in range(n_slices):
        t = s_idx / float(n_slices - 1)
        arch = (t ** 1.40)
        # Steep natural tiller-to-tip taper: overlapping blade crowns at L0 -> slender delicate blades at L4/L5
        taper_w = 1.0 - 0.85 * (t ** 0.76)
        taper_t = 1.0 - 0.82 * (t ** 0.76)
        slice_h_scale = 0.10 + 0.90 * (t ** 0.88)

        cx_all = rx + cos_t * lean_px * arch
        cy_all = ry + sin_t * lean_px * arch
        rw_all = np.maximum(0.5 * base_w * taper_w, 0.92)
        rt_all = np.maximum(0.5 * base_t * taper_t, 0.75)
        sh_all = blade_h * slice_h_scale

        for start in range(0, n_blades, chunk_size):
            end = min(start + chunk_size, n_blades)
            cx = cx_all[start:end]
            cy = cy_all[start:end]
            icx = np.floor(cx).astype(np.int32)
            icy = np.floor(cy).astype(np.int32)
            fx = (cx - icx)[:, None, None]
            fy = (cy - icy)[:, None, None]

            dx = ox[None, :, :] - fx
            dy = oy[None, :, :] - fy

            ct = cos_t[start:end, None, None]
            st = sin_t[start:end, None, None]
            bu = dx * ct + dy * st
            bv = -dx * st + dy * ct

            inv_u = 1.0 / rt_all[start:end, None, None]
            inv_v = 1.0 / rw_all[start:end, None, None]
            dist2 = (bu * inv_u) ** 2 + (bv * inv_v) ** 2

            inside = dist2 < 1.0
            # Conical taper profile across blade cross-section so each higher shell slices a thinner blade tip
            dome = np.where(inside, np.maximum(0.0, 1.0 - dist2) ** 0.65, 0.0)
            h_stamp = sh_all[start:end, None, None] * (0.62 + 0.38 * dome) * inside

            px = (icx[:, None, None] + ox[None, :, :].astype(np.int32)) & (size - 1)
            py = (icy[:, None, None] + oy[None, :, :].astype(np.int32)) & (size - 1)

            cur_h = height_map[py, px]
            win = h_stamp > cur_h
            if np.any(win):
                b_ids, ky, kx = np.nonzero(win)
                vals = h_stamp[b_ids, ky, kx]
                order = np.argsort(vals)
                b_ids = b_ids[order]
                ky = ky[order]
                kx = kx[order]
                wy = py[b_ids, ky, kx]
                wx = px[b_ids, ky, kx]
                height_map[wy, wx] = vals[order]
                hash_map[wy, wx] = col_hash[start + b_ids]
                lean_map[wy, wx] = lean_code[start + b_ids]
                if s_idx <= 1:
                    np.add.at(root_accum, (wy, wx), 0.14)

    # Calibrate R height CDF so dual-scale rotated sampling hits exact lush coverage across all 6 shells
    cal_height, single_cov, dual_cov = _calibrate_height_cdf(height_map, secondary_scale=0.90)

    # Root tuft cluster (A): combines macro tuft density + local root clustering
    root_cluster = np.clip(0.28 + 0.44 * tuft_field + 0.28 * np.tanh(root_accum * 0.9), 0.12, 1.0).astype(np.float32)

    rgba = np.stack([cal_height, hash_map, lean_map, root_cluster], axis=-1)
    out_path = Path(out_dir) / "T_TurfBladeShell_M.png"
    C.write_png(out_path, C.to_u8(rgba))
    elapsed = time.time() - t0
    C.log(f"Built {out_path.name} (1024x1024 RGBA, {n_blades} curved blades) in {elapsed:.1f}s")
    C.log(f"  Single-tap shell coverage % (L0..L5): {single_cov}")
    C.log(f"  Dual-scale shell coverage % (L0..L5): {dual_cov}  (target: {[int(t * 100) for t in TARGET_DUAL_FILL]})")
    return {
        "file": str(out_path),
        "size": [size, size],
        "blades_per_tile": int(n_blades),
        "single_coverage_pct": single_cov,
        "dual_coverage_pct": dual_cov,
    }


def build_skid_decal_textures(out_dir):
    """Generate 512x512 torn-loam boot skid / divot decal PBR textures:
      T_TurfSkidDecal_BC.png (sRGB RGB)
      T_TurfSkidDecal_N.png  (OpenGL tangent-space Normal RGB)
      T_TurfSkidDecal_M.png  (Linear RGBA: R=Opacity, G=Roughness, B=CavityAO, A=SoilCore)
    Skid runs along +U (left=entry, right=exit lip + flicked loam crumbs).
    """
    t0 = time.time()
    size = 512
    rng = np.random.default_rng(7731)

    # Normalized coordinates [-1..1] across the 512x512 decal quad (112 cm long x 52 cm wide)
    u = np.linspace(-1.0, 1.0, size, dtype=np.float32)[None, :]
    v = np.linspace(-1.0, 1.0, size, dtype=np.float32)[:, None]

    # Multi-scale organic noise (streaked along U + granular clods)
    streak = C.anisotropic_noise((size, size), (112.0, 52.0), seed=7101, sigma_x_cm=7.5, sigma_y_cm=1.1)
    shred = C.anisotropic_noise((size, size), (112.0, 52.0), seed=7102, sigma_x_cm=3.2, sigma_y_cm=0.42)
    clods = C.physical_noise((size, size), (112.0, 52.0), seed=7103, beta=1.7, min_cm=0.45, max_cm=6.5)
    grit = C.physical_noise((size, size), (112.0, 52.0), seed=7104, beta=1.0, min_cm=0.18, max_cm=1.4)
    macro = C.fractal_noise((size, size), seed=7105, beta=2.2, cutoff_low=1.0, cutoff_high=10.0)

    # Slight organic S-bend to the boot slide path
    v_bent = v - 0.055 * np.sin(u * 2.6 + 0.4) + 0.035 * macro

    # Main torn-turf capsule (deeper & slightly wider toward exit u=+0.38, tapered entry tail at u=-0.72)
    u_center = 0.02
    half_len = 0.64
    du = np.maximum(np.abs(u - u_center) - half_len * 0.58, 0.0) / (half_len * 0.42)
    width_profile = 0.24 + 0.08 * C.smoothstep(-0.75, 0.42, u) - 0.07 * C.smoothstep(0.45, 0.80, u)
    dv = np.abs(v_bent) / np.maximum(width_profile, 0.05)

    # Radial tear distance perturbed by grass-fibre shredding noise
    tear_d = np.sqrt(du * du + dv * dv) + 0.14 * streak + 0.11 * shred + 0.07 * clods
    core_mask = C.smoothstep(1.06, 0.52, tear_d).astype(np.float32)
    fringe_mask = C.smoothstep(1.34, 0.78, tear_d).astype(np.float32)

    # 3 distinct boot stud/cleat scrape grooves along the skid path
    stud_v = (-0.115, 0.008, 0.125)
    stud_w = (0.042, 0.048, 0.040)
    stud_u0 = (-0.64, -0.72, -0.58)
    stud_u1 = (0.58, 0.64, 0.52)
    grooves = np.zeros((size, size), dtype=np.float32)
    ridges = np.zeros((size, size), dtype=np.float32)
    for sv, sw, su0, su1 in zip(stud_v, stud_w, stud_u0, stud_u1):
        u_env = C.smoothstep(su0 - 0.10, su0 + 0.14, u) * C.smoothstep(su1 + 0.08, su1 - 0.10, u)
        d_rut = (v_bent - sv + 0.015 * streak) / sw
        rut = np.exp(-0.5 * d_rut * d_rut) * u_env
        # Displaced mud rim right beside each stud channel
        rim = (np.exp(-0.5 * ((np.abs(d_rut) - 1.45) / 0.52) ** 2)) * u_env
        grooves = np.maximum(grooves, rut.astype(np.float32))
        ridges = np.maximum(ridges, rim.astype(np.float32))

    # Displaced pile-up mud/turf lip right at the exit end of the skid (u ~ +0.58 .. +0.76)
    exit_lip = (np.exp(-0.5 * ((u - 0.62) / 0.095) ** 2) * np.exp(-0.5 * (v_bent / 0.25) ** 2)).astype(np.float32)

    # Scattered flicked mud crumbs ahead of the exit lip & along edges (for organic realism)
    crumbs = np.zeros((size, size), dtype=np.float32)
    crumb_h = np.zeros((size, size), dtype=np.float32)
    n_crumbs = 34
    for _ in range(n_crumbs):
        cu = rng.uniform(-0.35, 0.88)
        cv = rng.normal(0.0, 0.22 if cu > 0.45 else 0.34)
        if abs(cv) < 0.22 and -0.45 < cu < 0.55:
            cv += math.copysign(0.24, cv if cv != 0.0 else 1.0)
        cu = float(np.clip(cu, -0.84, 0.88))
        cv = float(np.clip(cv, -0.78, 0.78))
        ru = rng.uniform(0.016, 0.044)
        rv = rng.uniform(0.018, 0.052)
        d2 = ((u - cu) / ru) ** 2 + ((v - cv) / rv) ** 2
        blob = np.clip(1.0 - d2 * (0.8 + 0.35 * clods), 0.0, 1.0) ** 1.4
        crumbs = np.maximum(crumbs, blob.astype(np.float32))
        crumb_h = np.maximum(crumb_h, (blob * rng.uniform(0.25, 0.55)).astype(np.float32))

    # Strict smooth border fade so decal edges NEVER show rectangular seams
    edge_fade = (
        C.smoothstep(0.96, 0.84, np.abs(u)) *
        C.smoothstep(0.96, 0.82, np.abs(v))
    ).astype(np.float32)

    # Opacity mask (R): torn grass fringe + dark mud core + flicked crumbs
    shred_cut = C.smoothstep(-0.35, 0.55, shred + 0.35 * clods)
    opacity = np.maximum(core_mask * 0.94, fringe_mask * (0.28 + 0.64 * shred_cut))
    opacity = np.maximum(opacity, crumbs * 0.86)
    opacity = np.clip(opacity * edge_fade, 0.0, 1.0).astype(np.float32)

    # Soil core mask (A): deep bare Irish loam vs bruised sheared grass fringe
    soil_core = np.clip(np.maximum(C.smoothstep(0.28, 0.72, core_mask + 0.22 * grooves - 0.12 * shred), crumbs * 0.92), 0.0, 1.0)

    # Physical heightfield in cm for crisp lighting normal map
    height_cm = (
        -0.55 * core_mask
        - 1.25 * grooves * core_mask
        + 0.42 * ridges * fringe_mask
        + 0.68 * exit_lip * (0.65 + 0.35 * np.clip(clods * 0.5 + 0.5, 0.0, 1.0))
        + 0.26 * clods * (core_mask + 0.4 * fringe_mask)
        + 0.09 * grit * opacity
        + crumb_h
    ) * edge_fade
    normal_rgb = C.normal_from_height(height_cm.astype(np.float32), pitch_cm=(112.0 / size, 52.0 / size), strength=1.15)
    # Blend normals back to flat (0.5, 0.5, 1.0) outside decal silhouette
    flat_n = np.array([0.5, 0.5, 1.0], dtype=np.float32)
    normal_rgb = flat_n * (1.0 - opacity[..., None]) + normal_rgb * opacity[..., None]

    # Cavity AO (B): darkened inside cleat ruts & torn core crevices
    cavity_ao = np.clip(1.0 - 0.46 * grooves * core_mask - 0.18 * core_mask + 0.10 * np.clip(clods, -1.0, 1.0) * core_mask, 0.38, 1.0).astype(np.float32)

    # Roughness (G): damp compressed mud inside cleat grooves (0.50-0.62), looser clods & torn grass (0.76-0.90)
    roughness = (
        0.84 * (1.0 - soil_core)
        + (0.72 - 0.20 * grooves + 0.08 * np.clip(clods * 0.4 + 0.5, 0.0, 1.0)) * soil_core
    )
    roughness = np.clip(roughness, 0.46, 0.92).astype(np.float32)

    # BaseColor (linear -> sRGB): deep damp Irish peat-loam + bruised olive grass fringe + mineral grit flecks
    clod_var = np.clip(0.5 + 0.26 * clods + 0.14 * grit, 0.0, 1.0)
    loam_dark = np.array([0.022, 0.015, 0.009], dtype=np.float32)
    loam_mid = np.array([0.044, 0.031, 0.019], dtype=np.float32)
    loam_lin = loam_dark * (1.0 - clod_var[..., None]) + loam_mid * clod_var[..., None]
    # Wet darkened cleat ruts
    loam_lin = loam_lin * (1.0 - 0.30 * grooves[..., None])
    # Tiny sand/mineral specks in the soil
    mineral = C.smoothstep(1.9, 2.7, grit)[..., None] * soil_core[..., None]
    loam_lin = loam_lin + mineral * np.array([0.045, 0.040, 0.030], dtype=np.float32)

    # Bruised/sheared grass-blade rim blending into Ashfield turf emerald
    bruised_grass = np.array([0.024, 0.052, 0.009], dtype=np.float32) * (0.78 + 0.38 * clod_var[..., None])

    bc_lin = bruised_grass * (1.0 - soil_core[..., None]) + loam_lin * soil_core[..., None]
    # Bake subtle cavity occlusion directly into BaseColor for DBM_Translucent crispness
    bc_lin = np.clip(bc_lin * (0.70 + 0.30 * cavity_ao[..., None]), 0.003, 1.0)

    out_dir = Path(out_dir)
    bc_path = out_dir / "T_TurfSkidDecal_BC.png"
    n_path = out_dir / "T_TurfSkidDecal_N.png"
    m_path = out_dir / "T_TurfSkidDecal_M.png"

    C.write_png(bc_path, C.to_u8(C.linear_to_srgb(bc_lin)))
    C.write_png(n_path, C.to_u8(normal_rgb))
    C.write_png(m_path, C.to_u8(np.stack([opacity, roughness, cavity_ao, soil_core], axis=-1)))

    elapsed = time.time() - t0
    C.log(f"Built T_TurfSkidDecal_BC/N/M.png (512x512) in {elapsed:.1f}s "
          f"(opacity mean={opacity.mean():.3f}, max={opacity.max():.3f}, edge_max={opacity[0, :].max():.4f})")
    return {
        "bc": str(bc_path),
        "n": str(n_path),
        "m": str(m_path),
        "size": [size, size],
        "opacity_mean": round(float(opacity.mean()), 4),
        "opacity_max": round(float(opacity.max()), 4),
    }


def build_shell_mesh(out_dir):
    """Build 6-layer stacked planar shell mesh SM_TurfShells.fbx in Blender 4.5 (centimetres).
    Covers exact 162 m x 102 m pitch + runoff, matching SM_PitchSurface's UV0 and world bounds.
    """
    import bpy
    import HurlerCommon as H

    bpy.ops.wm.read_factory_settings(use_empty=True)
    H.use_centimetres()

    # 300 cm grid -> 54 x 34 quads per layer = 3,672 tris/layer x 6 layers = 22,032 tris total
    cell_cm = 300.0
    nx = int(round(C.SURFACE_SIZE[0] / cell_cm))
    ny = int(round(C.SURFACE_SIZE[1] / cell_cm))
    xs = [-C.SURFACE_HALF_X + i * (C.SURFACE_SIZE[0] / nx) for i in range(nx + 1)]
    ys = [-C.SURFACE_HALF_Y + j * (C.SURFACE_SIZE[1] / ny) for j in range(ny + 1)]

    verts = []
    faces = []
    loop_uvs = []
    loop_cols = []

    verts_per_layer = (nx + 1) * (ny + 1)
    for layer_idx, (z_cm, col_r, col_g, col_b) in enumerate(
        zip(SHELL_Z_CM, SHELL_NORM_R, SHELL_LAYER_G, SHELL_STAGGER_B)
    ):
        base_v = layer_idx * verts_per_layer
        for y in ys:
            for x in xs:
                verts.append((x, y, z_cm))

        rgba = (col_r, col_g, col_b, 1.0)
        for j in range(ny):
            row0 = base_v + j * (nx + 1)
            row1 = row0 + (nx + 1)
            v0 = (ys[j] + C.SURFACE_HALF_Y) / C.SURFACE_SIZE[1]
            v1 = (ys[j + 1] + C.SURFACE_HALF_Y) / C.SURFACE_SIZE[1]
            for i in range(nx):
                u0 = (xs[i] + C.SURFACE_HALF_X) / C.SURFACE_SIZE[0]
                u1 = (xs[i + 1] + C.SURFACE_HALF_X) / C.SURFACE_SIZE[0]
                p00 = row0 + i
                p10 = row0 + i + 1
                p11 = row1 + i + 1
                p01 = row1 + i

                # Explicit triangles with +Z upward winding
                faces.append((p00, p10, p11))
                loop_uvs.extend([(u0, v0), (u1, v0), (u1, v1)])
                loop_cols.extend([rgba, rgba, rgba])

                faces.append((p00, p11, p01))
                loop_uvs.extend([(u0, v0), (u1, v1), (u0, v1)])
                loop_cols.extend([rgba, rgba, rgba])

    mesh = bpy.data.meshes.new("SM_TurfShells")
    mesh.from_pydata(verts, [], faces)
    mesh.update()

    # Smooth skyward normals (+Z)
    mesh.polygons.foreach_set("use_smooth", [True] * len(mesh.polygons))
    mesh.normals_split_custom_set_from_vertices([(0.0, 0.0, 1.0)] * len(verts))

    # Exact UV0 matching SM_PitchSurface
    uv_layer = mesh.uv_layers.new(name="UVMap")
    for li, uv in enumerate(loop_uvs):
        uv_layer.data[li].uv = uv

    # VertexColor attribute: R = normalized shell height [0.14..1.0]
    col_attr = mesh.color_attributes.new(name="Col", type="FLOAT_COLOR", domain="CORNER")
    mesh.color_attributes.active_color = col_attr
    mesh.color_attributes.render_color_index = list(mesh.color_attributes).index(col_attr)
    for li, rgba in enumerate(loop_cols):
        col_attr.data[li].color = rgba

    mat = bpy.data.materials.new("M_TurfShells")
    mat.use_nodes = True
    mesh.materials.append(mat)

    obj = bpy.data.objects.new("SM_TurfShells", mesh)
    bpy.context.collection.objects.link(obj)

    out_path = Path(out_dir) / "SM_TurfShells.fbx"
    out_path.parent.mkdir(parents=True, exist_ok=True)
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.export_scene.fbx(
        filepath=str(out_path),
        use_selection=True,
        object_types={"MESH"},
        axis_forward="-Y",
        axis_up="Z",
        apply_unit_scale=True,
        apply_scale_options="FBX_SCALE_NONE",
        mesh_smooth_type="FACE",
        colors_type="LINEAR",
        add_leaf_bones=False,
        bake_anim=False,
    )
    C.log(f"Exported {out_path.name}: {len(verts)} verts, {len(faces)} tris, "
          f"6 shells Z={SHELL_Z_CM} cm, VCol.R={SHELL_NORM_R}")
    return {
        "file": str(out_path),
        "vertices": len(verts),
        "triangles": len(faces),
        "layers": len(SHELL_Z_CM),
        "z_cm": list(SHELL_Z_CM),
        "vcol_r": list(SHELL_NORM_R),
        "size_cm": [C.SURFACE_SIZE[0], C.SURFACE_SIZE[1], round(SHELL_Z_CM[-1] - SHELL_Z_CM[0], 2)],
    }


def main():
    args = _parse_args()
    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    report = {}
    if not args.mesh_only:
        report["blade_shell_texture"] = build_blade_shell_texture(out_dir)
        report["skid_decal_textures"] = build_skid_decal_textures(out_dir)

    if not args.textures_only:
        try:
            import bpy  # noqa: F401
        except ImportError:
            raise RuntimeError("SM_TurfShells.fbx export requires running inside Blender 4.5 "
                               "(or pass --textures-only outside Blender).")
        report["shell_mesh"] = build_shell_mesh(out_dir)

    C.write_json(out_dir / "shell_turf_build.json", report)
    C.log(f"BuildShellTurf complete -> {out_dir}")


if __name__ == "__main__":
    main()
