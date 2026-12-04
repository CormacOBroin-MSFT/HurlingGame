"""MANIFEST.md writer and verifier for the published PitchKit (``Saved/PitchKit/LATEST``)."""

import json
import time
from pathlib import Path

import BuildPitchCommon as C
import BuildPitchMaterials as M

# kind, name, description, unreal path. Phases append here; ``verify`` insists every listed file exists.
TEXTURES = [
    ("T_PitchGrass_BC", "Mown turf albedo (ambientCG Grass008, graded to the pitch's mean colour), sRGB, 4096", "Turf"),
    ("T_PitchGrass_N", "Mown turf normal (OpenGL; import flips green), 4096", "Turf"),
    ("T_PitchGrass_ORH", "Mown turf packed AO (R), roughness (G), height (B), 4096", "Turf"),
    ("T_PitchSoil_BC", "Bare trampled soil albedo (Poly Haven baseball_playground, graded), sRGB, 4096", "Turf"),
    ("T_PitchSoil_N", "Bare soil normal (OpenGL), 4096", "Turf"),
    ("T_PitchSoil_ORH", "Bare soil packed AO/roughness/height, 4096", "Turf"),
    ("T_PitchMacro_M", "World control map over x +/-8,100 y +/-5,100: R wear, G colour patches, B scuffs/divots, "
                       "A dryness; 4096 x 2560 RGBA", "Turf"),
    ("T_PitchVariation_M", "Tileable 2048 noise (R low, G mid, B high frequency, A blotches) sampled at 3 scales to "
                           "hide tiling", "Turf"),
]
MESHES = [
    ("SM_PitchSurface", "Flat tessellated plane z = 0 spanning x +/-8,100 y +/-5,100 (33,048 triangles), UV 0-1 over "
                        "that area, slot M_PitchTurf. Spawn at (0,0,0).", "Turf"),
]
MATERIALS = [
    ("M_PitchTurf", "Master turf material: one Custom HLSL node (hex stochastic tiling of grass and soil, "
                    "mowing stripes with view-dependent lean, wear/scuff/dryness from the macro map, analytic "
                    "pitch markings)", "Turf"),
    ("MI_PitchTurf_Match", "Default match-day look (parallel stripes 7.25 m, contrast 0.9)", "Turf"),
    ("MI_PitchTurf_Diamond", "Diamond cross-cut pattern, 6 m cells", "Turf"),
    ("MI_PitchTurf_Worn", "Late-season: more wear, dryness and worn paint, lower stripe contrast", "Turf"),
]


def extra_entries():
    """Later phases register their rows in Data/manifest_rows.json (written by the build scripts)."""
    rows = C.BUILD / "data" / "manifest_rows.json"
    return json.loads(rows.read_text()) if rows.exists() else {"textures": [], "meshes": [], "materials": [], "notes": []}


def all_rows():
    extra = extra_entries()
    return (TEXTURES + [tuple(r) for r in extra["textures"]], MESHES + [tuple(r) for r in extra["meshes"]],
            MATERIALS + [tuple(r) for r in extra["materials"]], extra.get("notes", []))


def write(folder):
    folder = Path(folder)
    textures, meshes, materials, notes = all_rows()
    lines = ["# PitchKit LATEST manifest", "",
             f"Built {time.strftime('%Y-%m-%d %H:%M:%S')} by `Tools\\BuildPitch.py`. Everything is in centimetres in the "
             "pitch frame of the briefs: +X toward the right goal, **Blender -Y is the near (broadcast) touchline**, "
             "Unreal imports Blender (x, y, z) as (x, -y, z). World-positioned meshes have their pivot at the world "
             "origin: spawn them at (0, 0, 0). Goal furniture is for the +X end; rotate 180 degrees about Z for -X.", "",
             "Import (validated in the disposable project `Saved\\StagePitch`):", "",
             "```powershell",
             "powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 "
             "-Script Tools\\ImportPitchKit.py -Project Saved\\StagePitch\\StagePitch.uproject "
             "-Env \"ASHFIELD_PITCHKIT=<repo>\\Saved\\PitchKit\\LATEST\" -Show 'LogPython|Error:'",
             "```", "",
             "Unreal destination `/Game/Ashfield/Pitch/` (subfolders Turf, Goals, Sliotar, Furniture, Environment).", ""]
    lines += ["## Meshes (`Meshes/*.fbx`)", "", "| Asset | Notes |", "|---|---|"]
    lines += [f"| `{name}` | {text} Unreal: `/Game/Ashfield/Pitch/{sub}/{name}` |" for name, text, sub in meshes]
    lines += ["", "## Textures (`Textures/*.png`)", "", "| Asset | Notes |", "|---|---|"]
    lines += [f"| `{name}` | {text}. Unreal: `/Game/Ashfield/Pitch/{sub}/{name}` |" for name, text, sub in textures]
    lines += ["", "## Materials (built by `ImportPitchKit.py`)", "", "| Asset | Notes |", "|---|---|"]
    lines += [f"| `{name}` | {text}. `/Game/Ashfield/Pitch/{sub}/{name}` |" for name, text, sub in materials]
    lines += ["", "## M_PitchTurf parameters", "", "| Parameter | Default | Group |", "|---|---|---|"]
    lines += [f"| `{name}` | {default} | {group} |" for name, default, group in M.TURF_SCALARS]
    lines += [f"| `{name}` | {default} | {group} |" for name, default, group in M.TURF_VECTORS]
    lines += ["", "Texture parameters: " + ", ".join(f"`{p}`" for _, p, _, _ in M.TURF_TEXTURES) + ".", ""]
    for note in notes:
        lines.append(note)
    (folder / "MANIFEST.md").write_text("\n".join(lines) + "\n", encoding="utf-8")


def verify(folder):
    folder = Path(folder)
    textures, meshes, materials, _ = all_rows()
    problems = []
    for name, _text, _sub in textures:
        if not (folder / "Textures" / f"{name}.png").exists():
            problems.append(f"missing texture {name}")
    for name, _text, _sub in meshes:
        if not (folder / "Meshes" / f"{name}.fbx").exists():
            problems.append(f"missing mesh {name}")
    if not (folder / "Data" / "texture_stats.json").exists():
        problems.append("missing Data/texture_stats.json")
    return problems
