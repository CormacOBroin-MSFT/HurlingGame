"""Texture painting engine for the shared crowd atlas (pure numpy, deterministic, tile-friendly).

Each island is painted at its *inner* size into a ``Layers`` object, then written into the atlas with automatic padding
(columns wrap for islands that wrap in u, rows and other edges are extruded), so bilinear filtering and mip-mapping never leak
a neighbouring island. Four atlas textures come out (all 4096 x 4096):

* ``T_Spectator_BC``  RGB albedo (sRGB), alpha = tint mask A (primary garment colour)
* ``T_Spectator_N``   tangent-space normal (OpenGL, green up)
* ``T_Spectator_ORM`` occlusion / roughness / metallic
* ``T_Spectator_M``   tint masks: R = secondary colour, G = skin, B = hair, A = bottoms colour

Tinted zones store a neutral grey (``NEUTRAL`` linear) carrying the fabric luminance detail; the material multiplies the
chosen palette colour by ``albedo / NEUTRAL``, so the same texels serve every colour variant.
"""

import math
import struct
import zlib
from pathlib import Path

import numpy as np

import BuildCrowdAtlas as atlas

NEUTRAL = 0.55  # linear grey that stands for "1.0 x tint colour"


# --- colour helpers ----------------------------------------------------------------------------------------------------
def to_srgb(linear):
    linear = np.clip(linear, 0.0, 1.0)
    return np.where(linear <= 0.0031308, linear * 12.92, 1.055 * np.power(linear, 1 / 2.4) - 0.055)


def hex_rgb(value):
    """Linear RGB triple from an sRGB hex string such as '#c8a27a'."""
    value = value.lstrip("#")
    srgb = np.array([int(value[i:i + 2], 16) / 255.0 for i in (0, 2, 4)])
    return np.where(srgb <= 0.04045, srgb / 12.92, ((srgb + 0.055) / 1.055) ** 2.4).astype(np.float32)


# --- noise ----------------------------------------------------------------------------------------------------------------
def band_noise(h, w, sigma_x, sigma_y, rng):
    """Periodic Gaussian-filtered white noise with unit variance; sigma_* are feature sizes in pixels."""
    n = rng.standard_normal((h, w)).astype(np.float32)
    spectrum = np.fft.rfft2(n)
    fy = np.fft.fftfreq(h)[:, None].astype(np.float32)
    fx = np.fft.rfftfreq(w)[None, :].astype(np.float32)
    response = np.exp(-2.0 * math.pi ** 2 * ((fx * sigma_x) ** 2 + (fy * sigma_y) ** 2))
    out = np.fft.irfft2(spectrum * response, s=(h, w)).astype(np.float32)
    return out / (out.std() + 1e-9)


def fbm(h, w, scale, octaves=4, seed=0, aniso=1.0):
    """Fractal noise in roughly [-1, 1]; ``scale`` is the largest feature size in pixels, ``aniso`` stretches along v."""
    rng = np.random.default_rng(seed)
    total, amp, norm = np.zeros((h, w), np.float32), 1.0, 0.0
    for o in range(octaves):
        s = max(0.6, scale / (2 ** o))
        total += amp * band_noise(h, w, s, s * aniso, rng)
        norm += amp
        amp *= 0.55
    return total / norm / 2.2


def smoothstep(a, b, x):
    t = np.clip((np.asarray(x, dtype=np.float32) - a) / (b - a), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def soft_box(U, V, u0, u1, v0, v1, soft=0.004):
    return (smoothstep(u0 - soft, u0 + soft, U) * smoothstep(u1 + soft, u1 - soft, U)
            * smoothstep(v0 - soft, v0 + soft, V) * smoothstep(v1 + soft, v1 - soft, V))


def band(x, centre, width, soft=0.003):
    return smoothstep(centre - width / 2 - soft, centre - width / 2 + soft, x) * smoothstep(centre + width / 2 + soft, centre + width / 2 - soft, x)


def height_to_normal(height, strength=1.0):
    """OpenGL tangent-space normal from a height field (pixel units); rows run top to bottom (= decreasing v)."""
    dx = (np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1)) * 0.5
    dy = (np.roll(height, -1, axis=0) - np.roll(height, 1, axis=0)) * 0.5
    n = np.stack([-dx * strength, dy * strength, np.ones_like(height)], axis=-1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    return n


class Layers:
    """Everything one island contributes, at inner size."""

    def __init__(self, h, w):
        self.h, self.w = h, w
        self.albedo = np.full((h, w, 3), NEUTRAL, np.float32)
        self.ma = np.zeros((h, w), np.float32)
        self.mb = np.zeros((h, w), np.float32)
        self.skin = np.zeros((h, w), np.float32)
        self.hair = np.zeros((h, w), np.float32)
        self.bottom = np.zeros((h, w), np.float32)
        self.height = np.zeros((h, w), np.float32)
        self.rough = np.full((h, w), 0.8, np.float32)
        self.metal = np.zeros((h, w), np.float32)
        self.ao = np.ones((h, w), np.float32)
        self.normal_strength = 1.0

    def grid(self):
        U = (np.arange(self.w, dtype=np.float32) + 0.5) / self.w
        V = 1.0 - (np.arange(self.h, dtype=np.float32) + 0.5) / self.h
        return np.meshgrid(U, V)

    def _set_masks(self, mask, which):
        for name in ("ma", "mb", "skin", "hair", "bottom"):
            current = getattr(self, name)
            setattr(self, name, current * (1 - mask) + (mask if name == which else 0.0))

    def tinted(self, mask, luma, which="ma"):
        """Paint ``luma`` (about 1.0 = average) as a tintable neutral where ``mask`` is set."""
        base = (NEUTRAL * luma)[..., None] * np.ones(3, np.float32)
        self.albedo = self.albedo * (1 - mask[..., None]) + base * mask[..., None]
        self._set_masks(mask, which)

    def fixed(self, mask, colour, luma=1.0):
        """Paint a fixed (untinted) colour where ``mask`` is set."""
        colour = np.asarray(colour, np.float32)
        base = colour[None, None, :] * (luma if np.isscalar(luma) else luma[..., None])
        self.albedo = self.albedo * (1 - mask[..., None]) + base * mask[..., None]
        self._set_masks(mask, None)


class Atlas:
    def __init__(self):
        n = atlas.SIZE
        self.bc = np.zeros((n, n, 4), np.uint8)
        self.mask = np.zeros((n, n, 4), np.uint8)
        self.nm = np.zeros((n, n, 3), np.uint8)
        self.orm = np.zeros((n, n, 3), np.uint8)
        self.nm[..., 0], self.nm[..., 1], self.nm[..., 2] = 128, 128, 255
        self.orm[..., 0], self.orm[..., 1] = 255, 204
        self.bc[..., :3] = int(to_srgb(np.float32(NEUTRAL)) * 255)

    def write(self, name, layers):
        isl = atlas.island(name)
        px, py, pw, ph = isl.pixel_rect()
        pad = isl.pad
        h, w = layers.h, layers.w
        ys = np.clip(np.arange(ph) - pad, 0, h - 1)
        xs = (np.arange(pw) - pad) % w if isl.wrap_u else np.clip(np.arange(pw) - pad, 0, w - 1)
        take = lambda a: a[np.ix_(ys, xs)]
        self.bc[py:py + ph, px:px + pw, :3] = (to_srgb(take(layers.albedo)) * 255 + 0.5).astype(np.uint8)
        self.bc[py:py + ph, px:px + pw, 3] = (take(layers.ma) * 255 + 0.5).astype(np.uint8)
        stack = np.stack([take(layers.mb), take(layers.skin), take(layers.hair), take(layers.bottom)], axis=-1)
        self.mask[py:py + ph, px:px + pw] = (stack * 255 + 0.5).astype(np.uint8)
        normal = height_to_normal(layers.height, layers.normal_strength)
        self.nm[py:py + ph, px:px + pw] = ((take(normal) * 0.5 + 0.5) * 255 + 0.5).astype(np.uint8)
        orm = np.stack([take(layers.ao), take(layers.rough), take(layers.metal)], axis=-1)
        self.orm[py:py + ph, px:px + pw] = (np.clip(orm, 0, 1) * 255 + 0.5).astype(np.uint8)


# --- PNG output (no dependencies) --------------------------------------------------------------------------------------
def write_png(path, array):
    array = np.ascontiguousarray(array, dtype=np.uint8)
    h, w = array.shape[:2]
    channels = array.shape[2] if array.ndim == 3 else 1
    colour = {1: 0, 3: 2, 4: 6}[channels]
    raw = b"".join(b"\x00" + array[y].tobytes() for y in range(h))

    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, colour, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))
    Path(path).write_bytes(png)
