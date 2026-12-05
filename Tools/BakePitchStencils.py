"""Bake crisp athletic stenciled 13m / 20m / 45m / 65m pitch markings using Inter.ttf (Pillow).

Run with Saved\\Stadium\\venv\\Scripts\\python.exe Tools\\BakePitchStencils.py --out Saved\\PitchKit\\TurfUpdate\\Textures
Writes T_PitchStencils_M.png (2048 x 512, 4 equal 512x512 cells for 13m, 20m, 45m, 65m).
"""

import argparse
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

REPO = Path(__file__).resolve().parents[1]
FONT_TTF = REPO / "Saved" / "Stadium" / "downloads" / "Inter.ttf"
LABELS = ("13m", "20m", "45m", "65m")


def bake(out_dir: Path):
    out_dir.mkdir(parents=True, exist_ok=True)
    cell_w, cell_h = 512, 512
    img = Image.new("L", (cell_w * len(LABELS), cell_h), 0)
    draw = ImageDraw.Draw(img)

    font_num = ImageFont.truetype(str(FONT_TTF), 250)
    try:
        font_num.set_variation_by_axes([32, 850])
    except Exception:
        pass
    font_m = ImageFont.truetype(str(FONT_TTF), 185)
    try:
        font_m.set_variation_by_axes([32, 750])
    except Exception:
        pass

    for idx, label in enumerate(LABELS):
        digits, suffix = label[:-1], label[-1:]
        w_d = draw.textlength(digits, font=font_num)
        w_m = draw.textlength(suffix, font=font_m)
        gap = 8
        total_w = w_d + gap + w_m
        x0 = idx * cell_w + (cell_w - total_w) * 0.5
        box_d = font_num.getbbox("20")
        h_d = box_d[3] - box_d[1]
        y_base = (cell_h + h_d) * 0.5
        y_d = y_base - box_d[3]
        box_m = font_m.getbbox("m")
        y_m = y_base - box_m[3]
        draw.text((x0, y_d), digits, fill=255, font=font_num)
        draw.text((x0 + w_d + gap, y_m), suffix, fill=255, font=font_m)

    # Slight 1.2 px softness so texture filtering stays smooth without harsh aliasing
    img = img.filter(ImageFilter.GaussianBlur(radius=1.2))
    out_path = out_dir / "T_PitchStencils_M.png"
    img.save(out_path, compress_level=3)
    arr = np.asarray(img, dtype=np.float32) / 255.0
    print(f"Baked {out_path} ({img.size[0]}x{img.size[1]}, mean coverage {arr.mean():.3f})")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    bake(args.out)


if __name__ == "__main__":
    main()
