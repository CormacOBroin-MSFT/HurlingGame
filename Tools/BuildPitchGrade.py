"""Tone-map HDR scene captures from the stage project into PNGs for review (runs inside Blender's Python).

    blender --background --factory-startup --python Tools/BuildPitchGrade.py -- --in a.hdr [b.hdr ...] --out <dir>
        [--exposure 1.6] [--crop x0,y0,x1,y1] [--scale 1.0]

The Unreal default tone curve is an ACES-style filmic curve; the captures are linear scene colour before it, so the
same curve (Narkowicz fit) is applied here after a fixed, documented exposure multiplier.
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np  # noqa: E402

import BuildPitchCommon as C  # noqa: E402


def aces(x):
    return np.clip((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0)


def grade(path, out_dir, exposure, crop, scale):
    import bpy
    image = bpy.data.images.load(str(path), check_existing=False)
    image.colorspace_settings.name = "Non-Color"
    width, height = image.size
    buffer = np.empty(width * height * 4, dtype=np.float32)
    image.pixels.foreach_get(buffer)
    bpy.data.images.remove(image)
    pixels = buffer.reshape(height, width, 4)[::-1, :, :3]
    if crop:
        x0, y0, x1, y1 = crop
        pixels = pixels[y0:y1, x0:x1]
    if scale != 1.0:
        pixels = C.resize_box(pixels, int(pixels.shape[0] * scale), int(pixels.shape[1] * scale))
    mapped = aces(pixels * exposure)
    name = Path(path).stem + ("_crop" if crop else "") + ".png"
    C.write_png(Path(out_dir) / name, C.to_u8(C.linear_to_srgb(mapped)))
    C.log(f"graded {name}: raw mean {pixels.reshape(-1, 3).mean(axis=0).round(4)} max {pixels.max():.3f}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--in", dest="inputs", nargs="+", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--exposure", type=float, default=1.6)
    parser.add_argument("--crop", default="")
    parser.add_argument("--scale", type=float, default=1.0)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    crop = tuple(int(v) for v in args.crop.split(",")) if args.crop else None
    Path(args.out).mkdir(parents=True, exist_ok=True)
    for path in args.inputs:
        grade(path, args.out, args.exposure, crop, args.scale)


main()
