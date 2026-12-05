"""Fetch verified CC0 Poly Haven broadleaf trees, normalize them to cm FBX, and write surroundings_layout.json.

Step 1 (fetch, normal Python):
    python Tools\\BuildStadiumSurroundings.py --fetch

Step 2 (normalize + export FBX + layout JSON, Blender 4.5):
    "<blender.exe>" --background --factory-startup --python-exit-code 1 --python Tools\\BuildStadiumSurroundings.py -- --export
"""

import argparse
import hashlib
import json
import math
import random
import shutil
import sys
import urllib.request
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO / "Saved" / "Surroundings"
DL = ROOT / "downloads"
OUT = ROOT / "build"
DATA_OUT = REPO / "Content" / "Ashfield" / "Data" / "surroundings_layout.json"

TREES = {
    "SM_Tree_Broadleaf_A": "island_tree_01",
    "SM_Tree_Broadleaf_B": "island_tree_02",
}


def download(url, dest):
    dest.parent.mkdir(parents=True, exist_ok=True)
    if dest.exists() and dest.stat().st_size > 0:
        return
    req = urllib.request.Request(url, headers={"User-Agent": "AshfieldHurlingGame/1.0"})
    with urllib.request.urlopen(req, timeout=90) as resp, open(dest, "wb") as fp:
        shutil.copyfileobj(resp, fp)


def fetch_trees():
    DL.mkdir(parents=True, exist_ok=True)
    receipt = {}
    for asset_name, ph_id in TREES.items():
        req = urllib.request.Request(
            f"https://api.polyhaven.com/files/{ph_id}",
            headers={"User-Agent": "AshfieldHurlingGame/1.0"},
        )
        data = json.loads(urllib.request.urlopen(req, timeout=30).read())
        f = data["fbx"]["1k"]["fbx"]
        tdir = DL / ph_id
        tdir.mkdir(parents=True, exist_ok=True)
        fbx_path = tdir / f"{ph_id}_1k.fbx"
        download(f["url"], fbx_path)
        sha = hashlib.sha256(fbx_path.read_bytes()).hexdigest()
        files = {fbx_path.name: {"url": f["url"], "sha256": sha, "md5": f.get("md5", "")}}
        for rel, info in f.get("include", {}).items():
            # Keep PNG/JPG maps; skip raw EXR where PNG/JPG equivalents exist or convert in Blender
            target = tdir / rel
            download(info["url"], target)
            files[rel] = {"url": info["url"], "md5": info.get("md5", "")}
        receipt[asset_name] = {"polyhaven_id": ph_id, "license": "CC0 1.0", "files": files}
        print(f"Fetched {ph_id} ({len(files)} files) -> {tdir}")
    (DL / "sources.json").write_text(json.dumps(receipt, indent=2), encoding="utf-8")


def export_trees_blender():
    import bpy
    import numpy as np

    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "Meshes").mkdir(exist_ok=True)
    (OUT / "Textures").mkdir(exist_ok=True)

    # Copy shared foliage/bark PNG/JPG textures once into build/Textures
    src_tex = DL / "island_tree_01" / "textures"
    tex_map = {
        "T_Tree_Bark_BC.jpg": src_tex / "island_tree_01_diff_1k.jpg",
        "T_Tree_Branch_BC.png": src_tex / "island_tree_01_branches_diff_1k.png",
        "T_Tree_Branch_N.png": src_tex / "island_tree_01_branches_nor_gl_1k.png",
        "T_Tree_Branch_R.png": src_tex / "island_tree_01_branches_rough_1k.png",
        "T_Tree_Leaf_BC.png": src_tex / "island_tree_01_leaves_diff_1k.png",
        "T_Tree_Leaf_N.png": src_tex / "island_tree_01_leaves_nor_gl_1k.png",
        "T_Tree_Leaf_R.png": src_tex / "island_tree_01_leaves_rough_1k.png",
        "T_Tree_Leaf_A.png": src_tex / "island_tree_01_leaves_alpha_1k.png",
    }
    for dst_name, src_path in tex_map.items():
        if not src_path.exists():
            raise RuntimeError(f"Missing fetched texture: {src_path}")
        shutil.copyfile(src_path, OUT / "Textures" / dst_name)

    stats = {}
    for asset_name, ph_id in TREES.items():
        bpy.ops.wm.read_factory_settings(use_empty=True)
        scene = bpy.context.scene
        scene.unit_settings.system = "METRIC"
        scene.unit_settings.scale_length = 0.01
        scene.unit_settings.length_unit = "CENTIMETERS"

        fbx_in = DL / ph_id / f"{ph_id}_1k.fbx"
        bpy.ops.import_scene.fbx(filepath=str(fbx_in))
        meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
        if not meshes:
            raise RuntimeError(f"No meshes imported from {fbx_in}")

        bpy.ops.object.select_all(action="DESELECT")
        for o in meshes:
            o.select_set(True)
        bpy.context.view_layer.objects.active = meshes[0]
        bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
        if len(meshes) > 1:
            bpy.ops.object.join()
        obj = bpy.context.view_layer.objects.active
        obj.name = asset_name

        # Normalize dimensions to a ~13.5 m mature Irish tree in cm, base seated at z = -30 cm
        bbox = [obj.matrix_world @ v for v in [bpy.mathutils.Vector(b) for b in obj.bound_box]] if hasattr(bpy, "mathutils") else None
        from mathutils import Vector
        corners = [obj.matrix_world @ Vector(b) for b in obj.bound_box]
        min_z = min(c.z for c in corners)
        max_z = max(c.z for c in corners)
        height = max(max_z - min_z, 1e-3)
        target_h = 1350.0  # 13.5 metres in centimetres
        scale = target_h / height
        cx = 0.5 * (min(c.x for c in corners) + max(c.x for c in corners))
        cy = 0.5 * (min(c.y for c in corners) + max(c.y for c in corners))
        for v in obj.data.vertices:
            v.co.x = (v.co.x - cx) * scale
            v.co.y = (v.co.y - cy) * scale
            v.co.z = (v.co.z - min_z) * scale - 25.0
        obj.data.update()

        # Keep triangle count lean for 80+ real-time instanced trees (~35k tris max)
        tri_count = sum(max(1, len(p.vertices) - 2) for p in obj.data.polygons)
        if tri_count > 42000:
            ratio = 36000.0 / float(tri_count)
            mod = obj.modifiers.new(name="Decimate", type="DECIMATE")
            mod.ratio = max(0.18, min(1.0, ratio))
            bpy.ops.object.modifier_apply(modifier=mod.name)

        # Standardize material slot names by keyword so Unreal maps them cleanly
        slot_names = []
        for slot in obj.material_slots:
            raw = (slot.material.name if slot.material else "").lower()
            if "leaf" in raw or "leaves" in raw or "foliage" in raw:
                target_mat = "Tree_Leaf"
            elif "branch" in raw:
                target_mat = "Tree_Branch"
            else:
                target_mat = "Tree_Bark"
            mat = bpy.data.materials.get(target_mat) or bpy.data.materials.new(target_mat)
            slot.material = mat
            slot_names.append(target_mat)

        final_tris = sum(max(1, len(p.vertices) - 2) for p in obj.data.polygons)
        out_fbx = OUT / "Meshes" / f"{asset_name}.fbx"
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        bpy.ops.export_scene.fbx(
            filepath=str(out_fbx),
            use_selection=True,
            object_types={"MESH"},
            axis_forward="-Y",
            axis_up="Z",
            apply_unit_scale=True,
            apply_scale_options="FBX_SCALE_NONE",
            mesh_smooth_type="FACE",
            add_leaf_bones=False,
            bake_anim=False,
        )
        stats[asset_name] = {"triangles": final_tris, "slots": slot_names, "height_cm": target_h}
        print(f"Exported {asset_name}: {final_tris:,} tris, slots={slot_names}")

    (OUT / "stats.json").write_text(json.dumps(stats, indent=2), encoding="utf-8")
    write_layout()


def write_layout():
    """Place lush Irish deciduous tree clusters behind the 4 corners and both end terraces (Unreal coordinates, cm)."""
    rng = random.Random(1884)
    assets = list(TREES.keys())
    instances = {name: [] for name in assets}

    def add_tree(x, y, z=0.0, scale_lo=0.82, scale_hi=1.35):
        name = rng.choice(assets)
        s = round(rng.uniform(scale_lo, scale_hi), 3)
        sx = round(s * rng.uniform(0.92, 1.10), 3)
        sz = round(s * rng.uniform(0.90, 1.15), 3)
        instances[name].append({
            "location": [round(x, 1), round(y, 1), round(z, 1)],
            "yaw_degrees": round(rng.uniform(0.0, 360.0), 1),
            "scale": [sx, sx, sz],
        })

    # 1. Dense mature broadleaf clusters behind all 4 stadium corners (visible in Broadcast & Upfield corner gaps!)
    for sx in (-1.0, 1.0):
        for sy in (-1.0, 1.0):
            # Behind the corner concrete wall (|X| = 7600..10800, |Y| = 6000..8400)
            for _ in range(12):
                x = sx * rng.uniform(7650.0, 11400.0)
                y = sy * rng.uniform(6150.0, 8800.0)
                add_tree(x, y, -10.0, 0.90, 1.42)

    # 2. Lush tree belt behind BOTH end terraces (+X and -X beyond X = 10900, framing the scoreboard and goal ends)
    for sx in (-1.0, 1.0):
        # Inner tree row right behind the end-terrace back wall
        for i in range(18):
            y = -6200.0 + i * (12400.0 / 17.0) + rng.uniform(-220.0, 220.0)
            x = sx * rng.uniform(11100.0, 12600.0)
            add_tree(x, y, -15.0, 0.88, 1.38)
        # Second deeper woodland ridge behind the first row for parallax depth
        for i in range(16):
            y = -7600.0 + i * (15200.0 / 15.0) + rng.uniform(-300.0, 300.0)
            x = sx * rng.uniform(13000.0, 16200.0)
            add_tree(x, y, -20.0, 1.05, 1.65)

    # 3. Flanking trees behind the far Main Stand corners (|X| = 7500..9600, Y = -7200..-10500)
    for sx in (-1.0, 1.0):
        for _ in range(8):
            x = sx * rng.uniform(7400.0, 10200.0)
            y = -rng.uniform(7600.0, 11200.0)
            add_tree(x, y, -10.0, 0.95, 1.48)

    total = sum(len(v) for v in instances.values())
    DATA_OUT.parent.mkdir(parents=True, exist_ok=True)
    DATA_OUT.write_text(json.dumps({
        "version": 1,
        "units": "cm",
        "convention": "Unreal world coordinates (cm). Placed outside the stadium perimeter walls with no collision.",
        "instances": instances,
    }, indent=1), encoding="utf-8")
    print(f"Wrote {DATA_OUT} ({total} tree instances across {len(instances)} variants)")


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    parser = argparse.ArgumentParser()
    parser.add_argument("--fetch", action="store_true")
    parser.add_argument("--export", action="store_true")
    args = parser.parse_args(argv)
    if args.fetch:
        fetch_trees()
    if args.export:
        export_trees_blender()
    if not args.fetch and not args.export:
        parser.error("Specify --fetch or --export")


if __name__ == "__main__":
    main()
