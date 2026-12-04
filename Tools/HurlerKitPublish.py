"""Publish a validated hurler-kit build to Saved/HurlerKit/LATEST atomically (stdlib only).

    python Tools/HurlerKitPublish.py --build <build dir> [--qa <dir>] [--textures <dir>] --phase 1 --notes notes.md

The folder is assembled in LATEST.new, checked, then swapped in, so the orchestrator always sees a complete set.
"""

import argparse
import datetime
import json
import shutil
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
CONTRACT = (
    ("SkinBody", "bare skin below the neck: forearms, hands, knees, neck base"),
    ("SkinHead", "neck-up skin, ears, nose, lips (hide this slot to swap in another head)"),
    ("Eyes", "eyeballs with corneal bulge, bound rigidly to eye_l / eye_r"),
    ("Lashes", "upper/lower lash strips (alpha masked)"),
    ("Brows", "brow ribbons (alpha masked strands)"),
    ("Hair", "two short-crop shells over the scalp (alpha masked)"),
    ("Teeth", "teeth and tongue, behind the closed lips"),
    ("Jersey", "short-sleeved jersey body, side/hem/back panels"),
    ("JerseyTrim", "collar rib and sleeve cuffs"),
    ("Shorts", "mid-thigh shorts with waistband"),
    ("Socks", "knee-high socks with turnover band and shin-guard bulge"),
    ("Boots", "boot upper, tongue, laces, collar"),
    ("BootSole", "outsole, welt and studs"),
    ("Helmet", "ABS helmet shell with vents and ear holes"),
    ("HelmetTrim", "helmet rim, liner, chin strap, chin cup, buckle"),
    ("Cage", "steel faceguard bars, bolts and clips"),
    ("Hurley", "ash hurley (91.8 cm) wood"),
    ("HurleyGrip", "grip tape wrap and rubber butt cap"),
    ("HurleyBand", "steel band and nails at the bas heel"),
    ("Numbers", "digit decal patches (jersey back, jersey front, shorts); UV u<0.5 = DigitA, u>=0.5 = DigitB"),
)


def build_manifest(report, phase, notes, files, extras):
    now = datetime.datetime.now().strftime("%Y-%m-%d %H:%M")
    lines = [f"# Ashfield hurler kit: LATEST (phase {phase}, published {now})", ""]
    lines += ["Complete, validated and importable. Replaced atomically after every validated phase.", ""]
    lines += ["## Files", "", "| File | What it is |", "|---|---|"]
    lines += [f"| `{name}` | {text} |" for name, text in files]
    lines += ["", "## Unreal import (disposable stage project, headless)", "", "```powershell",
              "$env:ASHFIELD_KIT_DIR = '<this LATEST folder>'",
              "$env:ASHFIELD_RIG_OUTPUT = '<REPO>\\Saved\\HurlerRigMale'   # optional: proves A_Proof.fbx plays on the kit skeleton",
              "powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 -Script Tools\\ImportHurlerKit.py "
              "-Project Saved\\StageKit\\StageKit.uproject",
              "```", "",
              "Assets land in `/Game/Ashfield/Hurler/`: `SK_AshfieldHurler` (+ `SK_AshfieldHurler_Skeleton`, `SK_AshfieldHurler_PhysicsAsset`), "
              "`SM_AshfieldHurley`, and from phase 2 the `T_Hurler*` textures, `M_Hurler*` masters and `MI_Hurler_*` instances.", ""]
    lines += ["## Material slot contract (names are exact; the game assigns by name)", "", "| Slot | Contents |", "|---|---|"]
    lines += [f"| `{name}` | {text} |" for name, text in CONTRACT]
    if report:
        lines += ["", "## Measured", "",
                  f"* Triangles (LOD0, whole character incl. kit and gear): **{report['triangles']:,}** (budget 160,000)",
                  f"* Vertices: {report['vertices']:,}; max influences per vertex: **{report['max_influences_per_vertex']}**; "
                  f"unweighted vertices: {report['unweighted_vertices']}",
                  f"* Skeleton: {report['bones']} deform bones (frozen contract skeleton, unchanged)",
                  f"* Height: skin top {report['skin_top_cm']} cm; mesh bounds z {report['bounds_z_cm'][0]} to {report['bounds_z_cm'][1]} cm "
                  "(studs on the ground, helmet adds about 1.9 cm)",
                  f"* UV channels: {', '.join(report['uv_layers'])} (UVMap = unique atlas layout per material group, UVTile = 10 cm tiling detail)",
                  "", "| Slot | Triangles |", "|---|---:|"]
        lines += [f"| {slot} | {report['triangles_per_slot'].get(slot, 0):,} |" for slot in report["material_slots"]]
    if extras:
        lines += [""] + extras
    if notes:
        lines += ["", notes.strip()]
    lines += [""]
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", required=True, type=Path)
    parser.add_argument("--qa", type=Path)
    parser.add_argument("--textures", type=Path)
    parser.add_argument("--phase", default="1")
    parser.add_argument("--notes", type=Path)
    parser.add_argument("--out", type=Path, default=REPO / "Saved" / "HurlerKit" / "LATEST")
    parser.add_argument("--extra-md", type=Path, help="markdown appended to the manifest (e.g. the material parameter contract)")
    args = parser.parse_args()
    staging = args.out.with_name(args.out.name + ".new")
    old = args.out.with_name(args.out.name + ".old")
    if staging.exists():
        shutil.rmtree(staging)
    staging.mkdir(parents=True)
    files = []
    for name, text in (("SK_AshfieldHurler.fbx", "skinned hero hurler: ONE skeletal mesh, 59-bone shared skeleton, 20 material slots"),
                       ("SM_AshfieldHurley.fbx", "static ash hurley, origin at the grip, long axis +Z (z -22 .. +69.8 cm)"),
                       ("AshfieldHurlerKit.blend", "editable Blender source (also copied to Art/AshfieldHurlerKit.blend)"),
                       ("kit_report.json", "machine-readable build metrics")):
        source = args.build / name
        if not source.exists():
            sys.exit(f"missing {source}")
        shutil.copy2(source, staging / name)
        files.append((name, text))
    for name in ("SK_AshfieldHurler.fbx", "SM_AshfieldHurley.fbx"):
        with (staging / name).open("rb") as handle:
            if not handle.read(20).startswith(b"Kaydara FBX Binary"):
                sys.exit(f"{name} is not a binary FBX")
    if args.textures and args.textures.exists():
        target = staging / "Textures"
        shutil.copytree(args.textures, target)
        files.append(("Textures/", f"{len(list(target.glob('*.*')))} authored texture files (PNG, linear/sRGB as named)"))
    if args.qa and args.qa.exists():
        target = staging / "QA"
        shutil.copytree(args.qa, target)
        files.append(("QA/", f"{len(list(target.glob('*.png')))} review renders and deformation contact sheets"))
    report = json.loads((args.build / "kit_report.json").read_text())
    extras = [args.extra_md.read_text()] if args.extra_md and args.extra_md.exists() else []
    notes = args.notes.read_text() if args.notes and args.notes.exists() else ""
    (staging / "MANIFEST.md").write_text(build_manifest(report, args.phase, notes, files, extras), encoding="utf-8")
    files.append(("MANIFEST.md", "this file"))
    if old.exists():
        shutil.rmtree(old)
    if args.out.exists():
        args.out.rename(old)
    staging.rename(args.out)
    if old.exists():
        shutil.rmtree(old)
    print(f"Published phase {args.phase} to {args.out}")


if __name__ == "__main__":
    main()
