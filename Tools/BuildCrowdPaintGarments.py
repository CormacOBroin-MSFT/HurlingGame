"""Painters for every atlas island of the crowd kit (BuildCrowdPaint.Layers in, textures out).

All designs are original: county-style jerseys use two tint colours (A, B) with hoops, halves or sashes and an abstract
crest, garments carry no real club, sponsor or brand marks. Skin, hair and clothing colours are chosen at render time from
palettes, so these textures only hold luminance, patterns and the tint masks.
"""

import math

import numpy as np

import BuildCrowdAtlas as atlas
import BuildCrowdGarments as G
from BuildCrowdPaint import (NEUTRAL, Layers, band, fbm, hex_rgb, smoothstep, soft_box)

PAINTERS = {}


def painter(*names):
    def register(fn):
        for name in names:
            PAINTERS[name] = fn
        return fn
    return register


def inner(name):
    x, y, w, h = atlas.island(name).inner
    return h, w


def luma_fabric(h, w, seed, mottle=0.07, slub=0.05):
    """Average-1.0 luminance variation: broad mottling, slubs/fibre streaks."""
    return (1.0 + mottle * fbm(h, w, 60, 4, seed) + slub * fbm(h, w, 4, 2, seed + 1, 0.6)).astype(np.float32)


def dash(x, period, duty=0.55):
    return smoothstep(0.0, 0.1, (x / period) % 1.0) * smoothstep(duty + 0.1, duty, (x / period) % 1.0)


# --- upper garments ----------------------------------------------------------------------------------------------------
def torso_frame(style):
    """v of the torso island measured from the garment hem (0) to the shoulder line (1) and its real height in cm per H."""
    st = G.UPPER_STYLES[style]
    return st, 0.841 - st["hem"]


@painter("puffer.torso", "puffer.sleeve", "puffer.collar")
def paint_puffer(name, seed=0):
    part = name.split(".")[1]
    h, w = inner(name)
    L = Layers(h, w)
    U, V = L.grid()
    luma = luma_fabric(h, w, seed + 3, 0.05, 0.03)
    st, span = torso_frame("puffer")
    period = 0.0694
    if part == "torso":
        ridge = 0.5 + 0.5 * np.cos(2 * math.pi * (V * span - 0.0) / period)
        groove = (1 - ridge) ** 3
        luma = luma * (0.86 + 0.26 * ridge) - 0.22 * groove
        L.height = (3.4 * ridge ** 0.8).astype(np.float32)
        L.ao = (1.0 - 0.5 * groove).astype(np.float32)
        L.tinted(np.ones_like(V), luma)
        hem = smoothstep(0.075, 0.05, V)
        L.tinted(hem, luma * 0.92, "mb")
        zip_ = band(U, 0.5, 0.008, 0.0015) * smoothstep(0.02, 0.05, V)
        L.fixed(zip_, hex_rgb("#9aa0a4"), 0.8 + 0.4 * np.sin(V * 900))
        L.metal = np.maximum(L.metal, zip_ * 0.9)
        L.rough[...] = 0.40 - 0.1 * ridge
        L.rough = np.where(zip_ > 0.5, 0.35, L.rough)
        crest = soft_box(U, V, 0.62, 0.66, 0.66, 0.69, 0.002)
        L.fixed(crest, hex_rgb("#e8e8e4"), 1.0)
        L.normal_strength = 0.55
    elif part == "sleeve":
        ridge = 0.5 + 0.5 * np.cos(2 * math.pi * ((1 - V) * 0.985 * 0.293) / (period * 0.85))
        groove = (1 - ridge) ** 3
        luma = luma * (0.86 + 0.26 * ridge) - 0.22 * groove
        L.height = (3.0 * ridge ** 0.8).astype(np.float32)
        L.ao = (1.0 - 0.45 * groove).astype(np.float32)
        L.tinted(np.ones_like(V), luma)
        L.tinted(smoothstep(0.10, 0.07, V), luma * 0.9, "mb")
        L.rough[...] = 0.42 - 0.1 * ridge
        L.normal_strength = 0.5
    else:
        L.tinted(np.ones_like(V), luma * 0.9, "mb")
        L.rough[...] = 0.7
    return L


@painter("parka.torso", "parka.sleeve", "parka.collar", "coat.torso", "coat.sleeve", "coat.collar")
def paint_parka(name, seed=0):
    style, part = name.split(".")
    h, w = inner(name)
    L = Layers(h, w)
    U, V = L.grid()
    is_coat = style == "coat"
    luma = luma_fabric(h, w, seed + 5, 0.09, 0.07 if is_coat else 0.04)
    if is_coat:  # wool: fine herringbone-ish streak luminance
        twill = 0.5 + 0.5 * np.sin((U * w + V * h * 1.0) * 0.55) * np.sin((U * w - V * h * 1.0) * 0.55)
        luma = luma * (0.93 + 0.12 * twill)
    L.tinted(np.ones_like(V), luma)
    if part == "torso":
        placket = band(U, 0.5, 0.04 if not is_coat else 0.006, 0.002)
        L.height += 0.9 * placket
        L.fixed(band(U, 0.5, 0.006, 0.0012) * smoothstep(0.03, 0.05, V), hex_rgb("#7d8288"), 0.9)
        for centre in (0.405, 0.595):  # patch pockets
            pocket = soft_box(U, V, centre - 0.055, centre + 0.055, 0.08, 0.26, 0.003)
            edge = pocket - soft_box(U, V, centre - 0.052, centre + 0.052, 0.083, 0.257, 0.003)
            L.height += 1.2 * pocket
            L.ao *= 1.0 - 0.35 * np.clip(edge, 0, 1)
            luma = luma
        if is_coat:
            for k, vv in enumerate((0.45, 0.65, 0.85)):
                button = (((U - 0.47) * w) ** 2 + ((V - vv) * h) ** 2) < 11
                L.fixed(button.astype(np.float32), hex_rgb("#2a2420"), 1.0)
                L.rough = np.where(button, 0.35, L.rough)
        L.ao *= 1.0 - 0.25 * smoothstep(0.05, 0.0, V)
        L.rough[...] = 0.90 if is_coat else 0.68
        L.tinted(smoothstep(0.06, 0.03, V), luma * 0.95, "mb")
    elif part == "sleeve":
        L.tinted(smoothstep(0.09, 0.06, V), luma * 0.9, "mb")
        L.height += 0.7 * band(V, 0.12, 0.012, 0.004)
        L.rough[...] = 0.90 if is_coat else 0.68
    else:
        L.tinted(np.ones_like(V), luma * 0.85, "mb")
        L.rough[...] = 0.85
    L.normal_strength = 0.5
    return L


@painter("hoodie.torso", "hoodie.sleeve", "hoodie.collar", "hoodie.hood")
def paint_hoodie(name, seed=0):
    part = name.split(".")[1]
    h, w = inner(name)
    L = Layers(h, w)
    U, V = L.grid()
    luma = luma_fabric(h, w, seed + 7, 0.08, 0.09)
    knit = 0.5 + 0.5 * np.sin(U * w * 2.2) * np.sin(V * h * 2.2)
    luma = luma * (0.94 + 0.10 * knit)
    L.tinted(np.ones_like(V), luma)
    if part == "torso":
        pocket = soft_box(U, V, 0.34, 0.66, 0.06, 0.30, 0.004)
        L.height += 1.4 * pocket
        L.ao *= 1.0 - 0.3 * (pocket - soft_box(U, V, 0.345, 0.655, 0.065, 0.295, 0.004))
        L.tinted(smoothstep(0.07, 0.04, V), luma * 0.92, "mb")  # ribbed hem
        L.height += 0.6 * np.sin(U * w * 1.4) * smoothstep(0.07, 0.04, V)
        for centre in (0.465, 0.535):
            cord = band(U, centre, 0.007, 0.002) * smoothstep(0.35, 0.40, V) * smoothstep(0.78, 0.72, V)
            L.fixed(cord, hex_rgb("#d8d4c8"), 1.0)
        logo = soft_box(U, V, 0.60, 0.65, 0.78, 0.81, 0.002)
        L.fixed(logo, hex_rgb("#dcdcd6"), 1.0)
    elif part == "sleeve":
        L.tinted(smoothstep(0.09, 0.05, V), luma * 0.92, "mb")
        L.height += 0.6 * np.sin(U * w * 1.4) * smoothstep(0.09, 0.05, V)
    else:
        L.tinted(np.ones_like(V), luma * 0.9, "mb")
    L.rough[...] = 0.92
    L.normal_strength = 0.6
    return L


def jersey_pattern(design, U, V, st_span):
    """Returns (mask of colour B over the body, mask of trim) for a design on the torso island."""
    if design == "hoops":
        hoop = 0.5 + 0.5 * np.sign(np.sin(V * 2 * math.pi * 3.2 + 0.4))
        return hoop.astype(np.float32)
    if design == "halves":
        return smoothstep(0.495, 0.505, (U % 1.0)).astype(np.float32) * (U > 0.5)
    if design == "sash":
        d = (U - 0.5) * 1.2 + (V - 0.5) * 0.9
        return band(d, 0.0, 0.2, 0.01).astype(np.float32)
    return np.zeros_like(U)


@painter("jersey.torso", "jersey.sleeve", "jersey.collar", "jersey2.torso", "jersey2.sleeve", "jersey2.collar")
def paint_jersey(name, seed=0):
    style, part = name.split(".")
    design = "hoops" if style == "jersey" else "sash"
    h, w = inner(name)
    L = Layers(h, w)
    U, V = L.grid()
    luma = luma_fabric(h, w, seed + 11, 0.05, 0.05)
    mesh = 0.5 + 0.5 * np.sin(U * w * 1.9) * np.sin(V * h * 1.9)
    luma = luma * (0.95 + 0.07 * mesh)
    L.tinted(np.ones_like(V), luma)
    if part == "torso":
        b = jersey_pattern(design, U, V, 1.0)
        L.tinted(b, luma, "mb")
        trim = smoothstep(0.045, 0.03, V)
        L.tinted(trim, luma * 0.95, "mb")
        L.height += 0.5 * mesh
        crest_d = ((U - 0.585) * w) ** 2 / 360 + ((V - 0.72) * h) ** 2 / 560
        ring = (np.abs(crest_d - 0.7) < 0.2).astype(np.float32)
        L.fixed(ring, hex_rgb("#efe9dc"), 1.0)
    elif part == "sleeve":
        L.tinted(band(V, 0.12, 0.10, 0.01), luma, "mb")
    else:
        L.tinted(np.ones_like(V), luma * 0.95, "mb")
    L.rough[...] = 0.80
    L.normal_strength = 0.6
    return L


# --- lower garments ------------------------------------------------------------------------------------------------------
@painter("jeans.hips", "jeans.leg", "chinos.hips", "chinos.leg")
def paint_trousers(name, seed=0):
    style, part = name.split(".")
    h, w = inner(name)
    L = Layers(h, w)
    U, V = L.grid()
    denim = style == "jeans"
    luma = luma_fabric(h, w, seed + 13, 0.10 if denim else 0.05, 0.07)
    if denim:
        twill = 0.5 + 0.5 * np.sin((U * w * 0.9 + V * h * 0.9))
        wear = fbm(h, w, 70, 3, seed + 14)
        luma = luma * (0.93 + 0.10 * twill) + 0.16 * np.clip(wear, 0, 1) * smoothstep(0.1, 0.9, V if part == "leg" else 0.5)
    L.tinted(np.ones_like(V), luma, "bottom")
    thread = hex_rgb("#c9953f") if denim else hex_rgb("#5a4b3a")
    if part == "hips":
        L.tinted(smoothstep(0.80, 0.85, V), luma * 0.9, "bottom")
        L.height += 0.8 * smoothstep(0.80, 0.85, V)
        fly = band(U, 0.5, 0.004, 0.001) * smoothstep(0.35, 0.40, V) * smoothstep(0.82, 0.75, V)
        stitch = dash(V * 40, 1.0) * band(U, 0.535, 0.003, 0.001) * smoothstep(0.30, 0.36, V)
        L.fixed(np.clip(stitch, 0, 1) * 0.9, thread, 1.0)
        L.height += 0.7 * fly
    else:
        seam = band(U, 0.0, 0.01, 0.002) + band(U, 1.0, 0.01, 0.002)
        L.height += 0.8 * np.clip(seam, 0, 1)
        L.fixed(np.clip(dash(V * 60, 1.0) * band(U, 0.5, 0.004, 0.001), 0, 1) * 0.9, thread, 1.0)
        L.tinted(smoothstep(0.04, 0.02, V), luma * 0.9, "bottom")
        L.height += 0.5 * smoothstep(0.04, 0.02, V)
    L.ao *= 1.0 - 0.18 * np.clip(fbm(h, w, 40, 3, seed + 15), 0, 1)
    L.rough[...] = 0.88
    L.normal_strength = 0.6
    return L


# --- footwear -------------------------------------------------------------------------------------------------------------
@painter("shoe_trainer", "shoe_boot", "shoe_brogue")
def paint_shoe(name, seed=0):
    h, w = inner(name)
    L = Layers(h, w)
    U, V = L.grid()  # u = angle around the section (0 = sole bottom), v = along the length (0 heel .. 1 toe)
    sole = (smoothstep(0.07, 0.05, np.minimum(U, 1 - U)) + 0.0)
    sole = np.clip(smoothstep(0.17, 0.13, np.minimum(U, 1 - U)), 0, 1)
    top = np.clip(1 - sole, 0, 1)
    wear = 0.5 + 0.5 * fbm(h, w, 30, 3, seed + 21)
    if name == "shoe_trainer":
        upper = hex_rgb("#e6e4de")
        L.fixed(top, upper, 0.9 + 0.1 * wear)
        accent = band(V, 0.5, 0.10, 0.01) * band(np.minimum(U, 1 - U), 0.3, 0.12, 0.01)
        L.tinted(accent, np.ones_like(V) * 0.9, "mb")
        laces = band(np.minimum(U, 1 - U), 0.5, 0.18, 0.01) * band(V, 0.52, 0.28, 0.01)
        L.fixed(laces * 0.7, hex_rgb("#f2f0ea"), 1.0)
        L.height += 0.9 * laces * (0.5 + 0.5 * np.sin(V * h * 0.55))
        L.fixed(sole, hex_rgb("#efede6"), 0.95)
        L.rough = np.where(sole > 0.5, 0.65, 0.55 + 0.2 * wear)
    elif name == "shoe_boot":
        L.fixed(top, hex_rgb("#4a3020"), 0.8 + 0.4 * wear)
        L.fixed(sole, hex_rgb("#1d1c1a"), 1.0)
        L.rough = np.where(sole > 0.5, 0.8, 0.55)
        L.height += 0.7 * band(np.minimum(U, 1 - U), 0.5, 0.15, 0.01) * (0.5 + 0.5 * np.sin(V * h * 0.45))
    else:
        L.fixed(top, hex_rgb("#1f1812"), 0.8 + 0.4 * wear)
        L.fixed(sole, hex_rgb("#171310"), 1.0)
        L.rough = np.where(sole > 0.5, 0.7, 0.32)
        punch = np.clip(0.5 - np.abs(((V * h * 0.5) % 1.0) - 0.5) * 8, 0, 1) * band(V, 0.78, 0.04, 0.005)
        L.ao *= 1.0 - 0.3 * punch
    L.ao *= 1.0 - 0.4 * smoothstep(0.17, 0.0, np.minimum(U, 1 - U)) * 0.5
    L.normal_strength = 0.6
    return L


# --- hair and headwear ---------------------------------------------------------------------------------------------------
@painter("hair_cap", "hair_long", "hair_misc")
def paint_hair(name, seed=0):
    h, w = inner(name)
    L = Layers(h, w)
    U, V = L.grid()
    strands = fbm(h, w, 5, 3, seed + 31, aniso=14.0)
    clumps = fbm(h, w, 26, 3, seed + 32, aniso=7.0)
    luma = 1.0 + 0.30 * strands + 0.22 * clumps
    L.tinted(np.ones_like(V), np.clip(luma, 0.35, 1.7), "hair")
    L.hair = np.ones_like(V)
    L.height = (0.45 * strands + 0.35 * clumps).astype(np.float32)
    L.rough[...] = 0.42 + 0.12 * np.clip(strands, -1, 1)
    L.ao = np.clip(0.75 + 0.25 * (1 - smoothstep(0.0, 0.5, np.abs(clumps))), 0, 1)
    L.normal_strength = 0.7
    return L


@painter("beanie", "pompom")
def paint_beanie(name, seed=0):
    h, w = inner(name)
    L = Layers(h, w)
    U, V = L.grid()
    rib = 0.5 + 0.5 * np.sin(U * w * 1.5)
    knit = 0.5 + 0.5 * np.sin(V * h * 1.0)
    luma = luma_fabric(h, w, seed + 41, 0.06, 0.1) * (0.82 + 0.18 * rib * (0.6 + 0.4 * knit))
    L.tinted(np.ones_like(V), luma)
    cuff = smoothstep(0.30, 0.27, V)
    L.tinted(cuff, luma * 1.0, "mb")
    L.height = (0.9 * rib * (0.5 + 0.5 * knit) + 0.6 * cuff * rib).astype(np.float32)
    L.rough[...] = 0.95
    L.normal_strength = 0.8
    return L


@painter("flatcap")
def paint_flatcap(name, seed=0):
    h, w = inner(name)
    L = Layers(h, w)
    U, V = L.grid()
    twill = 0.5 + 0.5 * np.sin((U * w + V * h) * 0.5) * np.sin((U * w - V * h) * 0.5)
    luma = luma_fabric(h, w, seed + 43, 0.12, 0.1) * (0.9 + 0.2 * twill)
    L.tinted(np.ones_like(V), luma)
    L.height = (0.9 * twill).astype(np.float32)
    panel = band(U % 0.125, 0.0, 0.006, 0.002) + band(U % 0.125, 0.125, 0.006, 0.002)
    L.ao *= 1.0 - 0.3 * np.clip(panel, 0, 1)
    L.rough[...] = 0.93
    L.normal_strength = 0.6
    return L


@painter("basecap", "hat_misc", "peak")
def paint_basecap(name, seed=0):
    h, w = inner(name)
    L = Layers(h, w)
    U, V = L.grid()
    luma = luma_fabric(h, w, seed + 45, 0.05, 0.06)
    L.tinted(np.ones_like(V), luma)
    seam = band((U * 6) % 1.0, 0.0, 0.015, 0.004) + band((U * 6) % 1.0, 1.0, 0.015, 0.004)
    L.height = (0.8 * np.clip(seam, 0, 1)).astype(np.float32)
    L.ao *= 1.0 - 0.25 * np.clip(seam, 0, 1)
    L.tinted(smoothstep(0.10, 0.06, V), luma * 0.95, "mb")
    L.rough[...] = 0.85
    L.normal_strength = 0.6
    return L


@painter("glasses")
def paint_glasses(name, seed=0):
    h, w = inner(name)
    L = Layers(h, w)
    L.fixed(np.ones((h, w), np.float32), hex_rgb("#17181a"), 1.0)
    L.rough[...] = 0.32
    L.metal[...] = 0.25
    return L


@painter("scarf", "scarf_end")
def paint_scarf(name, seed=0):
    h, w = inner(name)
    L = Layers(h, w)
    U, V = L.grid()
    knit = 0.5 + 0.5 * np.sin(U * w * 1.4) * np.sin(V * h * 2.4)
    luma = luma_fabric(h, w, seed + 47, 0.06, 0.1) * (0.8 + 0.25 * knit)
    L.tinted(np.ones_like(V), luma)
    stripe = np.sign(np.sin(U * (14 if name == "scarf" else 9) * 2 * math.pi)) * 0.5 + 0.5
    L.tinted(stripe.astype(np.float32), luma, "mb")
    L.height = (0.8 * knit).astype(np.float32)
    L.rough[...] = 0.95
    L.normal_strength = 0.8
    return L
