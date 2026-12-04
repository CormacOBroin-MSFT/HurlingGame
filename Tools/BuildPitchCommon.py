"""Shared constants, image IO and helpers for the Ashfield PitchKit build.

Everything is authored in centimetres in the pitch frame used by the briefs:

* The pitch is 14,500 x 8,500 cm, centred on the origin, surface z = 0.
* **+X toward the right goal** (goal line x = +7,250). The near (broadcast camera) touchline is **Blender -Y**
  (y = -4,250); the far touchline is +Y. Unreal imports Blender (x, y, z) as (x, -y, z).
* The constants mirror ``Source/HurlingGame/HurlingPractice.h``; keep them in sync.

This module is plain Python plus numpy. ``bpy`` is imported lazily, so the stdlib-only driver (``BuildPitch.py``)
can import it too.
"""

import hashlib
import json
import math
import struct
import zlib
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
KIT = REPO / "Saved" / "PitchKit"
DOWNLOADS = KIT / "downloads"
BUILD = KIT / "build"
LATEST = KIT / "LATEST"
SOURCES_DOC = REPO / "Docs" / "Sources" / "Pitch.md"

BLENDER_DEFAULT = Path(
    r"C:\Users\corma\.copilot\session-state\4fa988a8-4206-4425-b887-631f9d5220bd\files"
    r"\ashfield-blender\blender-4.5.17-windows-x64\blender.exe")

# --- Pitch constants (cm), from HurlingPractice.h -------------------------------------------------------------
GOAL_LINE = 7250.0
TOUCHLINE = 4250.0
GOAL_HALF_WIDTH = 325.0
POST_HALF_THICKNESS = 7.0
POST_OFFSET = GOAL_HALF_WIDTH + POST_HALF_THICKNESS          # post axis, 332
POST_HEIGHT = 1300.0
CROSSBAR_HEIGHT = 250.0                                      # underside of the bar
CROSSBAR_THICKNESS = 14.0
TWENTY_METRE_LINE = 2000.0
PENALTY_ARC_RADIUS = 1300.0
LINE_WIDTH = 10.0
GOAL_NET_DEPTH = 200.0
GOAL_NET_FRONT = GOAL_LINE + 2 * POST_HALF_THICKNESS          # 7264
BACKSTOP_X = GOAL_LINE + 625.0                                # 7875
BACKSTOP_HALF_WIDTH = 1230.0
BACKSTOP_HEIGHT = 905.0
SLIOTAR_RADIUS = 3.5

# Textured area of the pitch surface (playing area plus run-off to the stand fronts).
SURFACE_HALF_X = 8100.0
SURFACE_HALF_Y = 5100.0
SURFACE_SIZE = (2 * SURFACE_HALF_X, 2 * SURFACE_HALF_Y)


ARC_CENTRE_X = GOAL_LINE - TWENTY_METRE_LINE


def pitch_lines():
    """Straight paint lines of the first quadrant as (axis, c, a0, a1) in cm.

    ``axis`` 0 is a line of constant x = c running along y between a0 and a1; ``axis`` 1 is a line of constant
    y = c running along x. The full pitch is the four-fold mirror. Every line matches a ``Box``/``Span`` in
    ``HurlingPitch.cpp``, whose spans are extended by half a line width at each end; the extents here include
    that extension. The 13 m penalty arc is separate (``ARC_CENTRE_X``, ``PENALTY_ARC_RADIUS``).
    """
    hw = LINE_WIDTH * 0.5
    full_y = TOUCHLINE + hw
    lines = [(1, TOUCHLINE, 0.0, GOAL_LINE + hw)]                                 # sideline
    for x in (0.0, GOAL_LINE - 6500.0, GOAL_LINE - 4500.0, GOAL_LINE - TWENTY_METRE_LINE, GOAL_LINE - 1300.0,
              GOAL_LINE):                                                          # halfway, 65, 45, 20, 13 m, goal
        lines.append((0, x, 0.0, full_y))
    small_front = GOAL_LINE - 450.0
    lines.append((1, 700.0, small_front - hw, GOAL_LINE + hw))                    # small rectangle sides
    lines.append((0, small_front, 0.0, 700.0 + hw))                               # small rectangle front
    lines.append((1, 950.0, GOAL_LINE - 1300.0 - hw, GOAL_LINE + hw))             # large rectangle sides
    return lines


def pitch_paint_mask(x, y, footprint=1.0):
    """Anti-aliased marking coverage (0..1) at world positions (cm); mirrors the shader's box-filter formula.

    ``footprint`` is the pixel size in cm. For each line the coverage is the exact overlap of a pixel-wide box with
    the 10 cm stripe, times a one-pixel anti-aliased fade at the squared ends.
    """
    import numpy as np
    px, py = np.abs(x).astype(np.float32), np.abs(y).astype(np.float32)
    hw = LINE_WIDTH * 0.5
    fp = np.float32(footprint)

    def stripe(t):
        upper = np.minimum(t + fp * 0.5, hw)
        lower = np.maximum(t - fp * 0.5, -hw)
        return np.clip(upper - lower, 0.0, fp) / fp

    cover = np.zeros_like(px, dtype=np.float32)
    for axis, c, a0, a1 in pitch_lines():
        across, along = (px, py) if axis == 0 else (py, px)
        beyond = np.maximum(a0 - along, along - a1)
        end = np.clip(0.5 - beyond / fp, 0.0, 1.0)
        cover = np.maximum(cover, stripe(np.abs(across - c)) * end)
    qx = px - ARC_CENTRE_X
    arc_t = np.abs(np.sqrt(qx * qx + py * py) - PENALTY_ARC_RADIUS)
    cover = np.maximum(cover, stripe(arc_t) * np.clip(0.5 - qx / fp, 0.0, 1.0))
    return cover


# --- Hashing / IO --------------------------------------------------------------------------------------------
def sha256(path, chunk=1 << 20):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(chunk), b""):
            digest.update(block)
    return digest.hexdigest()


def md5(path, chunk=1 << 20):
    digest = hashlib.md5()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(chunk), b""):
            digest.update(block)
    return digest.hexdigest()


def write_json(path, data):
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_text(json.dumps(data, indent=2, sort_keys=False) + "\n", encoding="utf-8")


def _png_chunk(kind, payload):
    body = kind + payload
    return struct.pack(">I", len(payload)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)


def write_png(path, array, level=5):
    """Write a lossless PNG from a uint8 or uint16 array shaped (h, w) or (h, w, c<=4); row 0 is the top."""
    import numpy as np
    array = np.ascontiguousarray(array)
    if array.dtype not in (np.uint8, np.uint16):
        raise TypeError("write_png expects uint8 or uint16 data")
    height, width = array.shape[:2]
    channels = 1 if array.ndim == 2 else array.shape[2]
    color_type = {1: 0, 2: 4, 3: 2, 4: 6}[channels]
    depth = 16 if array.dtype == np.uint16 else 8
    if depth == 16:
        raw = array.astype(">u2").view(np.uint8).reshape(height, width * channels * 2)
    else:
        raw = array.reshape(height, width * channels)
    filtered = np.empty((height, raw.shape[1] + 1), dtype=np.uint8)
    filtered[:, 0] = 2                                   # "Up" filter: smooth images compress far better
    filtered[0, 0] = 0
    filtered[0, 1:] = raw[0]
    filtered[1:, 1:] = raw[1:] - raw[:-1]                # uint8 arithmetic wraps, which is what PNG requires
    header = struct.pack(">IIBBBBB", width, height, depth, color_type, 0, 0, 0)
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    with open(path, "wb") as handle:
        handle.write(b"\x89PNG\r\n\x1a\n")
        handle.write(_png_chunk(b"IHDR", header))
        handle.write(_png_chunk(b"IDAT", zlib.compress(filtered.tobytes(), level)))
        handle.write(_png_chunk(b"IEND", b""))


def read_image(path):
    """Read an image through Blender with no colour conversion: float32 (h, w, 4) in 0..1, row 0 = top."""
    import bpy
    import numpy as np
    image = bpy.data.images.load(str(path), check_existing=False)
    image.colorspace_settings.name = "Non-Color"
    width, height = image.size
    buffer = np.empty(width * height * 4, dtype=np.float32)
    image.pixels.foreach_get(buffer)
    bpy.data.images.remove(image)
    return buffer.reshape(height, width, 4)[::-1]


def srgb_to_linear(x):
    import numpy as np
    x = np.asarray(x, dtype=np.float32)
    return np.where(x <= 0.04045, x / 12.92, ((x + 0.055) / 1.055) ** 2.4).astype(np.float32)


def linear_to_srgb(x):
    import numpy as np
    x = np.clip(np.asarray(x, dtype=np.float32), 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * np.power(x, 1 / 2.4) - 0.055).astype(np.float32)


def to_u8(x):
    import numpy as np
    return (np.clip(x, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)


def to_u16(x):
    import numpy as np
    return (np.clip(x, 0.0, 1.0) * 65535.0 + 0.5).astype(np.uint16)


def downscale2(x):
    """Box-filter a (h, w, c) or (h, w) float array to half size."""
    h, w = x.shape[:2]
    return 0.25 * (x[0:h:2, 0:w:2] + x[1:h:2, 0:w:2] + x[0:h:2, 1:w:2] + x[1:h:2, 1:w:2])


def resize_box(x, out_h, out_w):
    """Resample by an integer factor (down) with a box filter, or nearest/bilinear when growing."""
    import numpy as np
    h, w = x.shape[:2]
    if out_h == h and out_w == w:
        return x
    if h % out_h == 0 and w % out_w == 0:
        fh, fw = h // out_h, w // out_w
        return x.reshape(out_h, fh, out_w, fw, *x.shape[2:]).mean(axis=(1, 3))
    ys = (np.arange(out_h) + 0.5) * h / out_h - 0.5
    xs = (np.arange(out_w) + 0.5) * w / out_w - 0.5
    y0 = np.clip(np.floor(ys).astype(int), 0, h - 1)
    x0 = np.clip(np.floor(xs).astype(int), 0, w - 1)
    y1, x1 = np.clip(y0 + 1, 0, h - 1), np.clip(x0 + 1, 0, w - 1)
    fy = (ys - y0).astype(np.float32).reshape(-1, *([1] * (x.ndim - 1)))
    fx = (xs - x0).astype(np.float32).reshape(1, -1, *([1] * (x.ndim - 2)))
    top = x[y0][:, x0] * (1 - fx) + x[y0][:, x1] * fx
    bottom = x[y1][:, x0] * (1 - fx) + x[y1][:, x1] * fx
    return top * (1 - fy) + bottom * fy


# --- Deterministic noise (FFT filtered, tileable) -------------------------------------------------------------
def fractal_noise(shape, seed, beta=2.0, cutoff_low=0.0, cutoff_high=None):
    """Tileable 1/f**beta noise, zero mean and unit variance, float32 of the given (h, w) shape.

    ``cutoff_low``/``cutoff_high`` are frequencies in cycles per image (low suppresses large features).
    """
    import numpy as np
    rng = np.random.default_rng(seed)
    h, w = shape
    white = rng.standard_normal((h, w)).astype(np.float32)
    spectrum = np.fft.rfft2(white)
    fy = np.fft.fftfreq(h)[:, None] * h
    fx = np.fft.rfftfreq(w)[None, :] * w
    radius = np.sqrt(fx * fx + fy * fy)
    radius[0, 0] = 1.0
    gain = radius ** (-beta * 0.5)
    gain[0, 0] = 0.0
    if cutoff_low:
        gain = gain * np.clip((radius - cutoff_low * 0.5) / max(cutoff_low * 0.5, 1e-6), 0.0, 1.0)
    if cutoff_high:
        gain = gain * np.exp(-((radius / cutoff_high) ** 2))
    result = np.fft.irfft2(spectrum * gain, s=(h, w)).astype(np.float32)
    result -= result.mean()
    result /= max(float(result.std()), 1e-8)
    return result


def smoothstep(edge0, edge1, x):
    import numpy as np
    t = np.clip((x - edge0) / (edge1 - edge0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def gaussian_blur_fft(x, sigma_px):
    """Periodic Gaussian blur of a 2D float array using the FFT."""
    import numpy as np
    h, w = x.shape
    spectrum = np.fft.rfft2(x)
    fy = np.fft.fftfreq(h)[:, None]
    fx = np.fft.rfftfreq(w)[None, :]
    kernel = np.exp(-2.0 * (math.pi ** 2) * (sigma_px ** 2) * (fx * fx + fy * fy))
    return np.fft.irfft2(spectrum * kernel, s=(h, w)).astype(np.float32)


def log(message):
    print(f"[pitchkit] {message}", flush=True)


# --- Physical-scale helpers (tileable, any pixel pitch) -------------------------------------------------------------
def physical_noise(shape, extent_cm, seed, beta=2.0, min_cm=None, max_cm=None):
    """Tileable 1/f**beta band-limited noise (zero mean, unit variance) on an image covering ``extent_cm`` = (w, h).

    ``min_cm`` removes features smaller than that size, ``max_cm`` features larger than it (both in centimetres), so
    textures keep their physical scale whatever the pixel pitch of each axis.
    """
    import numpy as np
    rng = np.random.default_rng(seed)
    h, w = shape
    spectrum = np.fft.rfft2(rng.standard_normal((h, w)).astype(np.float32))
    fy = np.fft.fftfreq(h)[:, None] * h / extent_cm[1]
    fx = np.fft.rfftfreq(w)[None, :] * w / extent_cm[0]
    radius = np.sqrt(fx * fx + fy * fy)
    radius[0, 0] = 1.0
    gain = radius ** (-beta * 0.5)
    gain[0, 0] = 0.0
    if min_cm:
        gain = gain * np.exp(-((radius * min_cm) ** 2) * 0.5)
    if max_cm:
        gain = gain * (1.0 - np.exp(-((radius * max_cm) ** 2) * 0.5))
    out = np.fft.irfft2(spectrum * gain, s=(h, w)).astype(np.float32)
    out -= out.mean()
    out /= max(float(out.std()), 1e-8)
    return out


def anisotropic_noise(shape, extent_cm, seed, sigma_x_cm, sigma_y_cm):
    """Tileable noise stretched along y (``sigma_y_cm`` >> ``sigma_x_cm``) for streaks; unit variance."""
    import numpy as np
    rng = np.random.default_rng(seed)
    h, w = shape
    spectrum = np.fft.rfft2(rng.standard_normal((h, w)).astype(np.float32))
    fy = np.fft.fftfreq(h)[:, None] * h / extent_cm[1]
    fx = np.fft.rfftfreq(w)[None, :] * w / extent_cm[0]
    gain = np.exp(-2.0 * (math.pi ** 2) * ((sigma_x_cm * fx) ** 2 + (sigma_y_cm * fy) ** 2))
    out = np.fft.irfft2(spectrum * gain, s=(h, w)).astype(np.float32)
    out -= out.mean()
    out /= max(float(out.std()), 1e-8)
    return out


def normal_from_height(height, pitch_cm, strength=1.0):
    """OpenGL tangent-space normal map (0..1, RGB) from a tileable height field in cm; pitch is (x, y) cm/pixel."""
    import numpy as np
    dx = (np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1)) / (2.0 * pitch_cm[0])
    dy = (np.roll(height, 1, axis=0) - np.roll(height, -1, axis=0)) / (2.0 * pitch_cm[1])   # +y is up the image
    nx, ny, nz = -dx * strength, -dy * strength, np.ones_like(height)
    length = np.sqrt(nx * nx + ny * ny + nz * nz)
    return np.stack([nx / length * 0.5 + 0.5, ny / length * 0.5 + 0.5, nz / length * 0.5 + 0.5], axis=-1).astype(np.float32)


def draw_strokes(canvas, strokes, radius_px, strength):
    """Add soft round-brush polylines to a float canvas, wrapping at the borders (tileable).

    ``strokes`` is a list of (N, 2) float arrays of (x, y) pixel positions; ``strength`` one value per stroke.
    """
    import numpy as np
    h, w = canvas.shape
    reach = int(math.ceil(radius_px * 2.0))
    offsets = np.arange(-reach, reach + 1)
    oy, ox = np.meshgrid(offsets, offsets, indexing="ij")
    kernel = np.exp(-0.5 * (ox * ox + oy * oy) / (radius_px ** 2)).astype(np.float32)
    for points, amount in zip(strokes, strength):
        px = np.round(points[:, 0]).astype(int)
        py = np.round(points[:, 1]).astype(int)
        ys = (py[:, None, None] + oy[None]) % h
        xs = (px[:, None, None] + ox[None]) % w
        np.add.at(canvas, (ys.ravel(), xs.ravel()), np.broadcast_to(kernel * amount, ys.shape).ravel())
    return canvas

# --- Review camera presets (Blender coordinates, cm). Shared by the Blender renders and the Unreal captures --------
def _lens_for_fov(fov_degrees):
    return 36.0 / (2.0 * math.tan(math.radians(fov_degrees) * 0.5))


BROADCAST_FOV = 64.0
BROADCAST_CAMERA = (0.0, -2200.0, 850.0)
BROADCAST_TARGET = (0.0, -2200.0 + 1000.0 * math.cos(math.radians(21.0)), 850.0 - 1000.0 * math.sin(math.radians(21.0)))
# name: (camera, target, horizontal field of view in degrees, description)
REVIEW_SHOTS = {
    "broadcast": (BROADCAST_CAMERA, BROADCAST_TARGET, BROADCAST_FOV, "near-side broadcast camera, 21 degrees down"),
    "broadcast_goal": ((3800.0, -2200.0, 850.0), (7300.0, 0.0, 220.0), BROADCAST_FOV,
                       "broadcast camera panned to the +X goal end"),
    "close1m": ((620.0, -90.0, 105.0), (620.0, 250.0, 0.0), 64.0, "turf at 1 m with a player-height marker"),
    "mid5m": ((620.0, -560.0, 165.0), (640.0, 330.0, 60.0), 64.0, "turf at 5 m with player-height markers"),
    "goalmouth_turf": ((6500.0, -360.0, 120.0), (7250.0, 0.0, 40.0), 64.0, "goalmouth wear and paint from the 13 m line"),
    "lines_arc": ((5200.0, -900.0, 90.0), (4000.0, -300.0, 0.0), 64.0, "paint lines and the 13 m arc at ground level"),
    "overhead": ((0.0, 0.0, 9000.0), (0.0, 1.0, 0.0), 70.0, "plan view from above"),
    "goalmouth_behind": ((7640.0, -560.0, 150.0), (7300.0, 20.0, 135.0), 64.0, "behind the +X goal: net sag, posts, stop net"),
    "goal_front": ((6900.0, -520.0, 175.0), (7300.0, 0.0, 150.0), 64.0, "from the pitch: posts, padding, net inside"),
    "goal_three_quarter": ((6850.0, -1000.0, 260.0), (7330.0, 30.0, 170.0), 64.0, "three-quarter view of the goal and net"),
    "goal_and_stop": ((5900.0, -2300.0, 520.0), (7500.0, 100.0, 380.0), 64.0, "goal with the ball-stop net behind"),
    "post_base": ((7160.0, -420.0, 70.0), (7257.0, -332.0, 60.0), 50.0, "post base, padding, sleeve and flange"),
    "post_top": ((7080.0, -430.0, 480.0), (7257.0, -332.0, 255.0), 40.0, "crossbar junction, welds, clamps"),
    "net_macro": ((7330.0, 150.0, 230.0), (7464.0, 250.0, 190.0), 40.0, "net cords and knots up close"),
    "backstop_wide": ((7050.0, -1900.0, 420.0), (7875.0, -200.0, 430.0), 64.0, "ball-stop net with poles and folds"),
    "backstop_pole": ((7650.0, -1000.0, 120.0), (7875.0, -1230.0, 260.0), 50.0, "ball-stop pole base and straps"),
    "ball_macro": ((0.0, -14.0, 7.5), (0.0, 0.0, 3.5), 24.0, "sliotar macro on the turf"),
    "ball_ground": ((0.0, -60.0, 30.0), (0.0, 0.0, 3.5), 40.0, "sliotar at one metre on the turf"),
}