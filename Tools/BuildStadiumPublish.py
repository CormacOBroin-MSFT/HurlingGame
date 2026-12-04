"""Publish a validated stadium build to Saved\\Stadium\\LATEST atomically (python venv or system python, no extra packages).

    python Tools\\BuildStadiumPublish.py --phase 1 --notes "far stand, perimeter, floodlights" [--renders a.png,b.png]

Copies Saved\\Stadium\\build\\{Meshes,Textures,layout.json,crowd_rows.json,stats.json} (plus chosen QA renders) into a
temporary folder next to LATEST, writes MANIFEST.md, verifies that every mesh/texture the layout references exists, then
swaps the folder in with a rename so a reader never sees a half-written set.
"""

import argparse
import json
import shutil
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
STAGE = REPO / "Saved" / "Stadium"
BUILD = STAGE / "build"
LATEST = STAGE / "LATEST"


def table(rows, header):
    out = ["| " + " | ".join(header) + " |", "|" + "|".join("---" for _ in header) + "|"]
    out += ["| " + " | ".join(str(c) for c in r) + " |" for r in rows]
    return "\n".join(out)


def manifest(phase, notes, stats, layout, textures, renders, import_log):
    meshes = [(f"`{m['name']}`", f"{m['triangles']:,}", ", ".join(s.replace('Stadium_', '') for s in m["slots"]),
               "yes" if m["nanite"] else "no (translucent)", f"`/Game/Ashfield/Stadium/Meshes/{m['name']}`") for m in stats["meshes"]]
    tex = [(f"`{t.name}`", f"{t.stat().st_size / 1e6:.1f} MB", f"`/Game/Ashfield/Stadium/Textures/{t.stem}`") for t in textures]
    lines = [
        "# Ashfield stadium: published build",
        "",
        f"Phase {phase} - {notes}",
        f"Published {time.strftime('%Y-%m-%d %H:%M:%S')}. Total triangles {stats['total_triangles']:,} (target <= ~3 M, Nanite).",
        "",
        "Blender world axes, centimetres, +X toward the right goal, -Y near touchline. Every mesh has its pivot at the world origin "
        "and is spawned at (0,0,0) with yaw 0 (Unreal imports Blender (x, y, z) as (x, -y, z)). `layout.json` and "
        "`crowd_rows.json` use Unreal coordinates.",
        "",
        "## Reproduce / import",
        "```powershell",
        r"# textures (venv python), then meshes + .blend (Blender), then publish",
        r"Saved\Stadium\venv\Scripts\python.exe Tools\BuildStadiumSources.py",
        r"Saved\Stadium\venv\Scripts\python.exe Tools\BuildStadiumTextures.py",
        r'"<blender.exe>" --background --python-exit-code 1 -t 6 --python Tools\BuildStadium.py -- --phase ' + str(phase),
        r"python Tools\BuildStadiumPublish.py --phase " + str(phase),
        r"# import into a stage project",
        r"powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Invoke-UnrealPython.ps1 -Script Tools\ImportStadium.py "
        r"""-Project Saved\StageStadium\StageStadium.uproject -Env "ASHFIELD_STADIUM_DIR=Saved\Stadium\LATEST" -Show 'LogPython|Error:'""",
        "```",
        "",
        "## Meshes",
        table(meshes, ["Mesh", "Triangles", "Material slots", "Nanite", "Unreal asset"]),
        "",
        "## Layout files",
        "* `layout.json`: mesh list (spawn all at the origin), repeated instances (floodlights: Unreal location + yaw) and the "
        "interface to the pitch mesh (kerb/tarmac start, heights).",
        f"* `crowd_rows.json`: {len(json.loads((BUILD / 'crowd_rows.json').read_text())['rows'])} seat rows (one entry per row per aisle block).",
        "",
        "## Textures",
        table(tex, ["File", "Size", "Unreal asset"]),
        "",
        "## Parameters (instances `MI_Stadium_*`, masters `M_Stadium_*` under `/Game/Ashfield/Stadium/Materials/`)",
        "* `M_Stadium_Surface`: TileWidthCm/TileAspect, Tint, MacroAmount, DirtAmount, DirtColor, MossAmount, WearAmount, WearTint, "
        "RoughScale/RoughBias, MetalScale/MetalBias, NormalStrength, AOStrength.",
        "* `M_Stadium_Seat`: ColorPrimary / ColorSecondary / ColorTertiary (club colours), PatternTex (UV1 seat pattern, one texel per seat), "
        "DirtAmount, Roughness.",
        "* `M_Stadium_Atlas`: AtlasTex, EmissiveStrength, BaseScale, Roughness (hoardings and signage).",
        "* `M_Stadium_Glass`: Tint, Opacity, Roughness, Specular. `M_Stadium_Marking`: PaintColor, WearTex. `M_Stadium_Emissive`: Color, Intensity.",
        "",
        "## Vertex colours / UV sets",
        "UV0 = world-scale box UVs in metres (tile with TileWidthCm), UV1 = macro plan projection (seats: pattern texel). Vertex colour "
        "R = cavity AO, G = dirt/grime, B = edge wear, A = per-part tint variation.",
    ]
    if renders:
        lines += ["", "## Reference renders (Blender Cycles, QA only)", *[f"* `Renders/{r}`" for r in renders]]
    if import_log:
        lines += ["", "## Last Unreal import check", "```", import_log.strip(), "```"]
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--phase", type=int, required=True)
    parser.add_argument("--notes", default="")
    parser.add_argument("--renders", default="")
    parser.add_argument("--import-log", default="")
    args = parser.parse_args()
    stats = json.loads((BUILD / "stats.json").read_text())
    layout = json.loads((BUILD / "layout.json").read_text())
    missing = [e["file"] for e in layout["meshes"] if not (BUILD / e["file"]).exists()]
    if missing:
        sys.exit(f"missing meshes: {missing}")
    tmp = STAGE / "LATEST_new"
    if tmp.exists():
        shutil.rmtree(tmp)
    tmp.mkdir(parents=True)
    shutil.copytree(BUILD / "Meshes", tmp / "Meshes")
    shutil.copytree(BUILD / "Textures", tmp / "Textures")
    for name in ("layout.json", "crowd_rows.json", "stats.json"):
        shutil.copyfile(BUILD / name, tmp / name)
    renders = [r for r in args.renders.split(",") if r]
    if renders:
        (tmp / "Renders").mkdir()
        for r in renders:
            shutil.copyfile(STAGE / "renders" / r, tmp / "Renders" / r)
    log = Path(args.import_log).read_text(errors="replace") if args.import_log and Path(args.import_log).exists() else ""
    textures = sorted((tmp / "Textures").glob("T_Stadium_*.*"))
    (tmp / "MANIFEST.md").write_text(manifest(args.phase, args.notes, stats, layout, textures, renders, log), encoding="utf-8")
    old = STAGE / "LATEST_old"
    if old.exists():
        shutil.rmtree(old)
    if LATEST.exists():
        LATEST.rename(old)
    tmp.rename(LATEST)
    if old.exists():
        shutil.rmtree(old)
    print(f"published phase {args.phase} to {LATEST}")


if __name__ == "__main__":
    main()
