"""Painters for skin islands: heads (canonical face layout), hands, forearms and eyes.

Heads share one canonical layout (BuildCrowdGarments.V_KNOTS / U_KNOTS_DEG warp each body's own landmarks onto it), so eyes,
brows, lips and nostrils are painted at fixed (u, v) positions for every head. About 0.034 u/v units correspond to 1 cm on
the face. Skin colour is stored as a mid skin tone; the palette tints it per instance (mask G), brows, lashes and stubble
use the hair mask (B).
"""

import math

import numpy as np

import BuildCrowdAtlas as atlas
from BuildCrowdPaint import Layers, band, fbm, hex_rgb, smoothstep
from BuildCrowdPaintGarments import PAINTERS, inner, painter

SKIN = hex_rgb("#c58f78")        # mid skin tone the tints are relative to
UV_PER_CM = 0.034

HEADS = {  # island -> (gender 0..1, age 0..1, stubble, freckles, lip tone, seed)
    "head_man_a": (1.0, 0.25, 0.35, 0.10, 0.55, 101), "head_man_b": (1.0, 0.45, 0.65, 0.25, 0.50, 102),
    "head_man_old": (1.0, 0.95, 0.40, 0.45, 0.35, 103), "head_woman_a": (0.0, 0.25, 0.0, 0.18, 0.95, 104),
    "head_woman_b": (0.0, 0.45, 0.0, 0.30, 0.85, 105), "head_woman_old": (0.0, 0.95, 0.0, 0.35, 0.55, 106),
    "head_teen": (0.8, 0.05, 0.05, 0.12, 0.70, 107), "head_child": (0.4, 0.0, 0.0, 0.22, 0.85, 108),
}


def ellipse(U, V, cu, cv, ru, rv, soft=0.35):
    d = np.sqrt(((U - cu) / ru) ** 2 + ((V - cv) / rv) ** 2)
    return smoothstep(1.0, 1.0 - soft, d)


def blend_hair(L, mask, luma):
    """Partially replace skin by tintable hair (brows, lashes, stubble): mask in 0..1."""
    grey = (NEUTRAL_HAIR * luma)[..., None] * np.ones(3, np.float32)
    L.albedo = L.albedo * (1 - mask[..., None]) + grey * mask[..., None]
    L.hair = np.maximum(L.hair, mask)
    L.skin = np.clip(L.skin - mask, 0, 1)


NEUTRAL_HAIR = 0.55


@painter(*HEADS)
def paint_head(name, seed=0):
    gender, age, stubble, freckles, lips_tone, base_seed = HEADS[name]
    h, w = inner(name)
    rng_seed = base_seed + seed
    L = Layers(h, w)
    U, V = L.grid()
    L.albedo[...] = SKIN
    L.skin[...] = 1.0
    broad = fbm(h, w, 70, 4, rng_seed)
    fine = fbm(h, w, 2.4, 2, rng_seed + 1)
    pores = fbm(h, w, 1.4, 1, rng_seed + 2)
    face = np.clip(1.0 - np.abs(U - 0.5) * 2.4, 0, 1)
    red = np.zeros_like(U)
    # cheeks, nose tip and ears carry blood colour
    for sx in (-1, 1):
        red += 0.55 * ellipse(U, V, 0.5 + sx * 0.17, 0.40, 0.11, 0.075)
        red += 0.45 * ellipse(U, V, 0.5 + sx * 0.385, 0.50, 0.045, 0.07)
    red += 0.6 * ellipse(U, V, 0.5, 0.40, 0.05, 0.04) + 0.25 * ellipse(U, V, 0.5, 0.60, 0.18, 0.05)
    red = np.clip(red + 0.18 * broad, 0, 1.2)
    albedo = SKIN[None, None, :] * (1.0 + 0.07 * broad[..., None] + 0.012 * fine[..., None])
    albedo[..., 1] *= 1.0 - 0.10 * red
    albedo[..., 2] *= 1.0 - 0.08 * red
    albedo[..., 0] *= 1.0 + 0.05 * red
    # shading hints: eye sockets, under chin and neck are darker, forehead lighter
    socket = sum(ellipse(U, V, 0.5 + sx * 0.12, 0.50, 0.075, 0.05) for sx in (-1, 1))
    albedo *= (1.0 - 0.16 * socket - 0.22 * smoothstep(0.17, 0.05, V) * 0.6)[..., None]
    albedo[..., 2] *= 1.0 + 0.05 * socket
    # freckles / age spots
    spots = fbm(h, w, 3.0, 1, rng_seed + 3)
    freck = np.clip((spots - (1.15 - 2.4 * freckles)) * 4.0, 0, 1) * face * smoothstep(0.30, 0.45, V)
    albedo *= (1.0 - 0.22 * freck[..., None] * np.array([0.5, 0.9, 1.1], np.float32)[None, None, :])
    # lips
    mouth_v = 0.287
    lip_u = np.abs(U - 0.5)
    upper = ellipse(U, V, 0.5, mouth_v + 0.010, 0.082, 0.013, 0.4)
    lower = ellipse(U, V, 0.5, mouth_v - 0.016, 0.070, 0.017, 0.4)
    lips = np.clip(upper + lower, 0, 1)
    lip_col = np.array([1.05, 0.62 + 0.25 * (1 - lips_tone), 0.66 + 0.2 * (1 - lips_tone)], np.float32)
    albedo = albedo * (1 - lips[..., None]) + albedo * lip_col[None, None, :] * lips[..., None] * (0.75 + 0.2 * lips_tone)
    mouth_line = band(V, mouth_v - 0.0005, 0.0042, 0.0015) * smoothstep(0.085, 0.07, lip_u)
    albedo *= (1.0 - 0.55 * mouth_line)[..., None]
    # nostrils and eye lines
    for sx in (-1, 1):
        nostril = ellipse(U, V, 0.5 + sx * 0.030, 0.385, 0.014, 0.010)
        albedo *= (1.0 - 0.7 * nostril)[..., None]
        lid = band(V - 0.04 * (1 - ((U - (0.5 + sx * 0.12)) / 0.06) ** 2), 0.515, 0.003, 0.001) * ellipse(U, V, 0.5 + sx * 0.12, 0.515, 0.062, 0.03, 0.2)
        albedo *= (1.0 - 0.35 * lid)[..., None]
    L.albedo = albedo.astype(np.float32)
    # brows, lashes, stubble use the hair mask
    brow = np.zeros_like(U)
    density = 0.55 + 0.35 * (1 - gender * 0.3) + 0.4 * age * gender
    for sx in (-1, 1):
        cu = 0.5 + sx * 0.128
        arch = 0.585 + 0.012 * (1 - ((U - cu) / 0.075) ** 2)
        thick = (0.011 + 0.006 * gender + 0.005 * age) * (1 - 0.5 * smoothstep(0.35, 1.0, np.abs((U - cu) / 0.075)))
        brow += (np.abs(U - cu) < 0.078) * smoothstep(thick, thick * 0.35, np.abs(V - arch))
    hairy = np.clip(brow, 0, 1) * (0.55 + 0.45 * np.clip(0.5 + fine, 0, 1)) * min(1.0, density)
    for sx in (-1, 1):
        lash = band(V, 0.508, 0.006, 0.002) * ellipse(U, V, 0.5 + sx * 0.12, 0.508, 0.056, 0.016, 0.3)
        hairy = np.maximum(hairy, 0.8 * lash)
    if stubble > 0:
        beard = smoothstep(0.37, 0.30, V) * smoothstep(0.135, 0.19, V) * smoothstep(0.62, 0.50, np.abs(U - 0.5) * 2.2 + (V - 0.3))
        beard *= 1.0 - ellipse(U, V, 0.5, mouth_v, 0.10, 0.04, 0.5) * 0.6
        beard = np.clip(beard, 0, 1) * stubble * np.clip(0.35 + 0.65 * (fine * 0.8 + 0.4), 0, 1) * 0.55
        hairy = np.maximum(hairy, beard * 0.9)
    blend_hair(L, np.clip(hairy, 0, 1).astype(np.float32), (0.65 + 0.15 * fine).astype(np.float32))
    # age: forehead lines, crow's feet, nasolabial folds, eye bags
    height = 0.10 * fine + 0.06 * pores
    if age > 0.3:
        for k in range(5):
            line = band(V + 0.004 * fbm(h, w, 30, 2, rng_seed + 10 + k), 0.625 + 0.014 * k, 0.0055, 0.0025) * smoothstep(0.40, 0.25, np.abs(U - 0.5))
            height -= 0.8 * age * line
            L.albedo *= (1.0 - 0.10 * age * line)[..., None]
        for sx in (-1, 1):
            fold = band(((U - 0.5) * sx) - 0.075 - 0.22 * (V - 0.30), 0.0, 0.007, 0.003) * smoothstep(0.25, 0.30, V) * smoothstep(0.42, 0.36, V)
            height -= 0.9 * age * fold
            L.albedo *= (1.0 - 0.14 * age * fold)[..., None]
            for r in range(3):
                foot = band(np.arctan2(V - 0.505 - 0.012 * (r - 1), (U - (0.5 + sx * 0.215)) * sx), 0.2 + 0.25 * (r - 1), 0.035, 0.02)
                foot *= ellipse(U, V, 0.5 + sx * 0.215, 0.505, 0.045, 0.04, 0.3)
                height -= 0.6 * age * foot
            bag = ellipse(U, V, 0.5 + sx * 0.12, 0.455, 0.07, 0.016, 0.5)
            L.albedo[..., 2] *= 1.0 + 0.06 * age * bag
            L.albedo *= (1.0 - 0.07 * age * bag)[..., None]
    L.height = height.astype(np.float32)
    L.rough = (0.60 - 0.10 * smoothstep(0.30, 0.46, V) * smoothstep(0.5, 0.4, np.abs(U - 0.5) * 2) + 0.05 * fine - 0.18 * lips).astype(np.float32)
    L.rough = np.where(L.hair > 0.3, 0.65, L.rough)
    L.ao = (1.0 - 0.55 * ellipse(U, V, 0.5, 0.385, 0.04, 0.02) - 0.3 * socket - 0.25 * smoothstep(0.17, 0.06, V)).astype(np.float32)
    L.normal_strength = 1.0
    return L


@painter("hand", "forearm", "calf_skin")
def paint_hand(name, seed=0):
    h, w = inner(name)
    L = Layers(h, w)
    U, V = L.grid()
    broad = fbm(h, w, 50, 3, seed + 201)
    fine = fbm(h, w, 2.2, 2, seed + 202)
    L.albedo = (SKIN[None, None, :] * (1.0 + 0.06 * broad[..., None] + 0.015 * fine[..., None])).astype(np.float32)
    L.skin[...] = 1.0
    if name == "hand":
        # fingers run along +v: darker creases at the knuckles, redder finger tips
        for k, vv in enumerate((0.80, 0.70, 0.60, 0.50)):
            crease = band(V, vv, 0.006, 0.003)
            L.albedo *= (1.0 - 0.12 * crease)[..., None]
            L.height -= 0.5 * crease
        L.albedo[..., 1:] *= (1.0 - 0.06 * smoothstep(0.78, 0.95, V))[..., None]
    else:
        hair = np.clip(fine * 0.9 + 0.25, 0, 1) * 0.28
        L.hair = hair.astype(np.float32)
        L.skin = 1.0 - L.hair
        L.albedo = L.albedo * (1 - hair[..., None]) + (0.35 * hair)[..., None] * np.ones(3, np.float32)
    L.height += 0.12 * fine
    L.rough[...] = 0.58 + 0.05 * fine
    L.normal_strength = 1.0
    return L


EYE_COLOURS = ("#5b3a24", "#4d7aa6", "#5c7a45", "#7a5a2c", "#6e8088", "#3a2417", "#4f8b8a", "#8a6c3a")


@painter(*[f"eye_{i}" for i in range(8)])
def paint_eye(name, seed=0):
    index = int(name.split("_")[1])
    h, w = inner(name)
    L = Layers(h, w)
    U, V = L.grid()
    r = np.sqrt((U - 0.5) ** 2 + (V - 0.5) ** 2)
    theta = np.arctan2(V - 0.5, U - 0.5)
    iris = hex_rgb(EYE_COLOURS[index])
    rays = 0.55 + 0.45 * np.sin(theta * 38 + 3 * fbm(h, w, 8, 2, seed + 301))
    iris_mask = smoothstep(0.235, 0.225, r)
    pupil = smoothstep(0.085, 0.075, r)
    limbal = smoothstep(0.17, 0.235, r) * iris_mask
    sclera = hex_rgb("#d9d2c8") * (1.0 - 0.18 * smoothstep(0.30, 0.50, r))[..., None]
    veins = np.clip(fbm(h, w, 5, 2, seed + 302) - 0.6, 0, 1)
    sclera[..., 1:] *= (1.0 - 0.25 * veins)[..., None]
    albedo = sclera
    colour = iris[None, None, :] * (0.55 + 0.7 * rays[..., None]) * (1.0 - 0.6 * limbal[..., None])
    albedo = albedo * (1 - iris_mask[..., None]) + colour * iris_mask[..., None]
    albedo = albedo * (1 - pupil[..., None]) + 0.012 * pupil[..., None]
    L.albedo = albedo.astype(np.float32)
    L.rough[...] = 0.12
    L.rough = np.where(iris_mask > 0.5, 0.18, 0.3).astype(np.float32)
    L.normal_strength = 0.2
    return L
