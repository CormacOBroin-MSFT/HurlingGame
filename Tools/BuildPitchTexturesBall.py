"""Sliotar textures: pebbled white leather, original ink print, and the wear masks (numpy, deterministic).

Layout comes from ``build/data/sliotar_layout.json`` (written by the mesh build): two leather islands in one 0-1
square at ``cm_per_uv`` centimetres per UV unit. Textures are generated directly in that UV space.
"""

import json
import math

import numpy as np

import BuildPitchCommon as C


def voronoi(shape, cell_px, seed, chunk=256):
    """F1 and F2 distances (pixels) of a jittered-grid Voronoi field, chunked to keep memory low."""
    h, w = shape
    rng = np.random.default_rng(seed)
    gh, gw = int(math.ceil(h / cell_px)) + 2, int(math.ceil(w / cell_px)) + 2
    px = (np.arange(gw)[None, :] + rng.random((gh, gw))) * cell_px
    py = (np.arange(gh)[:, None] + rng.random((gh, gw))) * cell_px
    f1 = np.empty(shape, dtype=np.float32)
    f2 = np.empty(shape, dtype=np.float32)
    xs = (np.arange(w, dtype=np.float32) + 0.5)[None, :]
    cx = np.floor(xs / cell_px).astype(int)
    for y0 in range(0, h, chunk):
        y1 = min(h, y0 + chunk)
        ys = (np.arange(y0, y1, dtype=np.float32) + 0.5)[:, None]
        cy = np.floor(ys / cell_px).astype(int)
        best1 = np.full((y1 - y0, w), 1e9, dtype=np.float32)
        best2 = np.full((y1 - y0, w), 1e9, dtype=np.float32)
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                gx = np.clip(cx + dx, 0, gw - 1)
                gy = np.clip(cy + dy, 0, gh - 1)
                nx = px[gy, gx].astype(np.float32)
                ny = py[gy, gx].astype(np.float32)
                d = np.sqrt((xs - nx) ** 2 + (ys - ny) ** 2)
                swap = d < best1
                best2 = np.where(swap, best1, np.minimum(best2, d))
                best1 = np.where(swap, d, best1)
        f1[y0:y1], f2[y0:y1] = best1, best2
    return f1, f2


def sdf_ring(x, y, cx, cy, radius, width):
    return np.abs(np.sqrt((x - cx) ** 2 + (y - cy) ** 2) - radius) - width * 0.5


def sdf_segment(x, y, ax, ay, bx, by, width):
    pax, pay = x - ax, y - ay
    bax, bay = bx - ax, by - ay
    h = np.clip((pax * bax + pay * bay) / (bax * bax + bay * bay), 0.0, 1.0)
    return np.sqrt((pax - bax * h) ** 2 + (pay - bay * h) ** 2) - width * 0.5


def print_mark(x, y, cx, cy, angle, scale_cm):
    """Original ink mark: a ring around a bold chevron-and-bar monogram (no letters, no real branding). 0..1 coverage."""
    ca, sa = math.cos(angle), math.sin(angle)
    u = ((x - cx) * ca + (y - cy) * sa) / scale_cm
    v = (-(x - cx) * sa + (y - cy) * ca) / scale_cm
    d = sdf_ring(u, v, 0.0, 0.0, 1.0, 0.095)
    d = np.minimum(d, sdf_ring(u, v, 0.0, 0.0, 0.80, 0.035))
    d = np.minimum(d, sdf_segment(u, v, -0.42, -0.36, 0.0, 0.46, 0.17))
    d = np.minimum(d, sdf_segment(u, v, 0.42, -0.36, 0.0, 0.46, 0.17))
    d = np.minimum(d, sdf_segment(u, v, -0.24, -0.08, 0.24, -0.08, 0.10))
    d = np.minimum(d, sdf_segment(u, v, -0.70, -0.62, 0.70, -0.62, 0.05))
    pixel = 1.0 / (scale_cm / 0.006)
    return np.clip(0.5 - d / pixel, 0.0, 1.0)


def bake_sliotar(out, layout_path):
    layout = json.loads(open(layout_path).read())
    size = 4096
    cm = layout["cm_per_uv"]
    pitch = cm / size
    shape = (size, size)
    extent = (cm, cm)
    # pixel centres in cm; v is up in UV space, rows run downward
    xs = ((np.arange(size, dtype=np.float32) + 0.5) * pitch)[None, :]
    ys = ((size - 0.5 - np.arange(size, dtype=np.float32)) * pitch)[:, None]

    cell = 0.048 / pitch                         # about 0.5 mm grain cells
    f1, f2 = voronoi(shape, cell, 301)
    edge = f2 - f1
    dome = 1.0 - np.clip(f1 / (0.62 * cell), 0.0, 1.0) ** 2
    crease = 1.0 - C.smoothstep(0.0, 0.34 * cell * 0.5, edge)
    big1, big2 = voronoi(shape, cell * 3.6, 302)
    big_crease = 1.0 - C.smoothstep(0.0, 0.20 * cell * 3.6 * 0.5, big2 - big1)
    wrinkle = C.physical_noise(shape, extent, 311, beta=2.6, min_cm=0.05, max_cm=0.6)
    ridged = 1.0 - np.abs(C.physical_noise(shape, extent, 312, beta=1.8, min_cm=0.07, max_cm=0.9)) * 1.4
    ridged = np.clip(ridged, 0.0, 1.0) ** 3
    fine = C.physical_noise(shape, extent, 313, beta=0.4, min_cm=0.012, max_cm=0.05)
    height = (0.050 * dome - 0.085 * crease - 0.035 * big_crease + 0.040 * wrinkle - 0.030 * ridged + 0.006 * fine)
    del f1, f2, big1, big2

    leather = np.array([0.745, 0.725, 0.655], dtype=np.float32)
    tone = 1.0 + 0.035 * C.physical_noise(shape, extent, 314, beta=2.4, min_cm=0.4, max_cm=6.0)
    tone *= 1.0 - 0.07 * crease - 0.03 * big_crease
    tone *= 1.0 + 0.012 * fine
    albedo = leather[None, None, :] * tone[..., None]
    albedo[..., 2] *= 1.0 - 0.07 * (crease + big_crease)[...]               # creases collect a little warm dirt

    # original ink print, one mark on each panel centred on the pole
    ink = np.zeros(shape, dtype=np.float32)
    for index, key in enumerate(("panel0", "panel1")):
        pole = layout[key].get("pole") or layout[key]["centre"]
        cx, cy = pole[0] * cm, pole[1] * cm
        ink = np.maximum(ink, print_mark(xs, ys, cx, cy, math.radians(90.0 + 90.0 * index), 1.55))
    ink_rough = 0.48
    albedo = albedo * (1.0 - ink[..., None]) + ink[..., None] * np.array([0.030, 0.032, 0.050], dtype=np.float32)
    albedo = np.clip(albedo, 0.01, 0.9)
    C.write_png(out / "T_Sliotar_BC.png", C.to_u8(C.linear_to_srgb(albedo)))
    del albedo, tone

    rough = 0.40 + 0.14 * crease + 0.05 * big_crease + 0.03 * fine - 0.04 * dome
    rough = np.where(ink > 0.5, ink_rough, rough)
    ao = np.clip(1.0 - 0.60 * crease - 0.25 * big_crease - 0.10 * ridged, 0.0, 1.0)
    C.write_png(out / "T_Sliotar_N.png", C.to_u8(C.normal_from_height(height.astype(np.float32), (pitch, pitch), 1.15)))
    C.write_png(out / "T_Sliotar_ORM.png", C.to_u8(np.stack([ao, np.clip(rough, 0.1, 1.0), np.zeros_like(ao)], axis=-1)))
    C.log(f"sliotar leather baked at {pitch * 10:.4f} mm/px; ink coverage {float(ink.mean()):.4f}")
    del height, rough, ao, crease, dome

    # wear masks at 2048: R grass stain, G scuffs, B dust and mud, A edge wear near the rib
    wsize = 2048
    wshape = (wsize, wsize)
    wpitch = cm / wsize
    rng = np.random.default_rng(321)
    low = C.physical_noise(wshape, extent, 331, beta=2.6, min_cm=0.1, max_cm=9.0)
    mid = C.physical_noise(wshape, extent, 332, beta=1.6, min_cm=0.04, max_cm=1.2)
    strokes = []
    for _ in range(46):
        n = int(rng.uniform(14, 60))
        x, y = rng.uniform(0, wsize), rng.uniform(0, wsize)
        heading = rng.uniform(0, math.tau)
        pts = []
        for _ in range(n):
            pts.append((x, y))
            heading += rng.normal(0, 0.12)
            x += math.cos(heading) * 2.0
            y += math.sin(heading) * 2.0
        strokes.append(np.array(pts))
    smear = np.zeros(wshape, dtype=np.float32)
    C.draw_strokes(smear, strokes, 5.5, [rng.uniform(0.2, 0.6) for _ in strokes])
    stain = np.clip(smear * (0.55 + 0.45 * C.smoothstep(-0.4, 0.9, low)) * 1.6, 0, 1)
    stain *= 0.7 + 0.3 * C.smoothstep(-0.8, 0.6, mid)
    scuff_strokes = []
    for _ in range(260):
        n = int(rng.uniform(3, 12))
        x, y = rng.uniform(0, wsize), rng.uniform(0, wsize)
        heading = rng.uniform(0, math.tau)
        pts = []
        for _ in range(n):
            pts.append((x, y))
            heading += rng.normal(0, 0.2)
            x += math.cos(heading) * 1.6
            y += math.sin(heading) * 1.6
        scuff_strokes.append(np.array(pts))
    scuff = np.zeros(wshape, dtype=np.float32)
    C.draw_strokes(scuff, scuff_strokes, 1.3, [rng.uniform(0.3, 0.9) for _ in scuff_strokes])
    scuff = np.clip(scuff * 1.4 + 0.35 * C.smoothstep(0.2, 1.2, low) * C.smoothstep(-0.2, 1.0, mid), 0, 1)
    dirt = np.clip(0.25 + 0.55 * C.smoothstep(-0.9, 0.9, low) + 0.25 * C.smoothstep(-0.2, 1.4, mid), 0.0, 1.0)
    edge = C.gaussian_blur_fft(np.clip(C.smoothstep(-1.0, 1.2, low), 0, 1), 6.0)
    masks = np.stack([stain, scuff, dirt, np.clip(edge, 0, 1)], axis=-1)
    C.write_png(out / "T_Sliotar_Wear_M.png", C.to_u8(masks))
    C.log("sliotar wear masks baked")
