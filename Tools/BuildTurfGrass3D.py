"""Build 3D short-cut turf tuft meshes (SM_TurfClump_A, SM_TurfClump_B) and normalize 3 additional CC0 Poly Haven
woodland species (SM_Tree_Broadleaf_C, SM_Tree_Conifer_A, SM_Shrub_Fern_A) in Blender 4.5 (centimetres).

Usage (Blender 4.5 headless):
    blender.exe --background --factory-startup --python-exit-code 1 --python Tools\\BuildTurfGrass3D.py -- --all
"""

import argparse
import json
import math
import os
import random
import shutil
import sys
from pathlib import Path

import bpy
import bmesh
from mathutils import Vector

REPO = Path(__file__).resolve().parents[1]
STAGE = Path(os.environ.get("ASHFIELD_W1D_DIR", str(REPO / "Saved" / "Fleet" / "W1D"))).resolve()
GRASS_OUT = STAGE / "Grass3D"
FOLIAGE_DL = STAGE / "downloads"
FOLIAGE_OUT = STAGE / "Foliage"
EXTRA_LAYOUT_OUT = REPO / "Content" / "Ashfield" / "Data" / "surroundings_extra_layout.json"


def reset_scene_cm():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    units = bpy.context.scene.unit_settings
    units.system = "METRIC"
    units.scale_length = 0.01
    units.length_unit = "CENTIMETERS"


def build_turf_clump(name, blade_count, patch_radius, h_min, h_max, seed):
    """Build a natural bent-blade short-cut turf cluster with skyward-tilted normals and root-to-tip AO vertex colours."""
    reset_scene_cm()
    rng = random.Random(seed)

    verts = []
    faces = []
    loop_uvs = []
    loop_cols = []
    vert_normals = []

    golden = math.pi * (3.0 - math.sqrt(5.0))
    levels = (0.0, 0.34, 0.70, 1.0)
    # Taper from flat ribbon base to a narrow soft tip (never a sharp needle spike)
    width_profile = (1.0, 0.86, 0.56, 0.24)
    ao_profile = (0.40, 0.68, 0.90, 1.00)

    for i in range(blade_count):
        # Stratified golden-angle disc scatter so clumps feel evenly lush with organic jitter
        r_frac = math.sqrt((i + 0.35 + rng.uniform(-0.18, 0.18)) / max(blade_count, 1))
        r = min(1.0, max(0.05, r_frac)) * patch_radius
        theta = i * golden + rng.uniform(-0.28, 0.28)
        bx = r * math.cos(theta)
        by = r * math.sin(theta)

        # Blade azimuth bends gently outward from clump centre with natural scatter
        azimuth = theta + rng.uniform(-0.95, 0.95)
        dir_x = math.cos(azimuth)
        dir_y = math.sin(azimuth)
        perp_x = -dir_y
        perp_y = dir_x

        height = rng.uniform(h_min, h_max)
        base_w = rng.uniform(0.95, 1.48)
        lean = height * rng.uniform(0.38, 0.82)
        twist = rng.uniform(-0.30, 0.30)
        blade_tint = rng.uniform(0.24, 0.86)
        root_z = -0.45

        base_vi = len(verts)
        for li, t in enumerate(levels):
            # Smooth quadratic arch: starts mostly upright and curves over toward the tip
            arch_xy = lean * (t * t * 0.78 + t * 0.22)
            # Height rises fast then gently softens near tip
            z = root_z + (height - root_z) * (t * (1.16 - 0.16 * t))
            cx = bx + dir_x * arch_xy
            cy = by + dir_y * arch_xy

            # Slight per-level twist around blade axis
            ang = twist * t
            px = perp_x * math.cos(ang) - dir_x * math.sin(ang)
            py = perp_y * math.cos(ang) - dir_y * math.sin(ang)
            hw = 0.5 * base_w * width_profile[li]

            verts.append((cx - px * hw, cy - py * hw, z))
            verts.append((cx + px * hw, cy + py * hw, z))

            # Skyward-tilted smooth vertex normal so tuft blends seamlessly into flat pitch shading
            rad_len = max(math.hypot(cx, cy), 1e-4)
            tilt = 0.14 + 0.08 * t
            n = Vector((tilt * (cx / rad_len), tilt * (cy / rad_len), 1.0)).normalized()
            vert_normals.append(n)
            vert_normals.append(n)

        # Build 3 quad strips (6 triangles) per blade
        for seg in range(len(levels) - 1):
            v00 = base_vi + seg * 2
            v01 = v00 + 1
            v10 = base_vi + (seg + 1) * 2
            v11 = v10 + 1

            t0 = levels[seg]
            t1 = levels[seg + 1]
            ao0 = ao_profile[seg]
            ao1 = ao_profile[seg + 1]
            tip0 = t0 ** 1.3
            tip1 = t1 ** 1.3

            # Two triangles per segment for clean explicit topology
            faces.append((v00, v01, v11))
            loop_uvs.extend([(0.0, t0), (1.0, t0), (1.0, t1)])
            loop_cols.extend([
                (ao0, tip0, blade_tint, 1.0),
                (ao0, tip0, blade_tint, 1.0),
                (ao1, tip1, blade_tint, 1.0),
            ])

            faces.append((v00, v11, v10))
            loop_uvs.extend([(0.0, t0), (1.0, t1), (0.0, t1)])
            loop_cols.extend([
                (ao0, tip0, blade_tint, 1.0),
                (ao1, tip1, blade_tint, 1.0),
                (ao1, tip1, blade_tint, 1.0),
            ])

    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts, [], faces)
    mesh.update()

    # Smooth shading + explicit skyward-tilted split normals
    mesh.polygons.foreach_set("use_smooth", [True] * len(mesh.polygons))
    mesh.normals_split_custom_set_from_vertices([tuple(n) for n in vert_normals])

    # UVMap
    uv_layer = mesh.uv_layers.new(name="UVMap")
    for li, uv in enumerate(loop_uvs):
        uv_layer.data[li].uv = uv

    # Root-to-tip AO & metadata vertex colour attribute
    col_attr = mesh.color_attributes.new(name="Col", type="FLOAT_COLOR", domain="CORNER")
    mesh.color_attributes.active_color = col_attr
    mesh.color_attributes.render_color_index = list(mesh.color_attributes).index(col_attr)
    for li, rgba in enumerate(loop_cols):
        col_attr.data[li].color = rgba

    mat = bpy.data.materials.new("M_TurfClump3D")
    mat.use_nodes = True
    mesh.materials.append(mat)

    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)

    GRASS_OUT.mkdir(parents=True, exist_ok=True)
    out_fbx = GRASS_OUT / f"{name}.fbx"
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
        colors_type="LINEAR",
        add_leaf_bones=False,
        bake_anim=False,
    )
    tri_count = len(mesh.polygons)
    print(f"[BuildTurfGrass3D] Exported {name}: {len(verts)} verts, {tri_count} tris -> {out_fbx}")
    return {"name": name, "verts": len(verts), "triangles": tri_count, "path": str(out_fbx)}


def build_scoreboard_screen():
    """Build a 2-triangle 920x303 cm screen quad matching SM_Stadium_Scoreboard's inner face & UVs (facing -X)."""
    reset_scene_cm()
    hw, hh = 460.0, 151.5
    # Matches BuildStadiumDetails.py ScorePanel winding/UVs: BL(0,0)->BR(1,0)->TR(1,1)->TL(0,1) in Blender
    verts = [
        (0.0, +hw, -hh),  # 0: BL (UE Y=-460, Z=-151.5) -> UV_ue=(0,1)
        (0.0, -hw, -hh),  # 1: BR (UE Y=+460, Z=-151.5) -> UV_ue=(1,1)
        (0.0, -hw, +hh),  # 2: TR (UE Y=+460, Z=+151.5) -> UV_ue=(1,0)
        (0.0, +hw, +hh),  # 3: TL (UE Y=-460, Z=+151.5) -> UV_ue=(0,0)
    ]
    faces = [(0, 1, 2), (0, 2, 3)]
    uvs = [(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 0.0), (1.0, 1.0), (0.0, 1.0)]

    mesh = bpy.data.meshes.new("SM_ScoreboardScreen")
    mesh.from_pydata(verts, [], faces)
    mesh.update()
    uv_layer = mesh.uv_layers.new(name="UVMap")
    for li, uv in enumerate(uvs):
        uv_layer.data[li].uv = uv
    mat = bpy.data.materials.new("M_ScoreboardLive")
    mat.use_nodes = True
    mesh.materials.append(mat)

    obj = bpy.data.objects.new("SM_ScoreboardScreen", mesh)
    bpy.context.collection.objects.link(obj)
    GRASS_OUT.mkdir(parents=True, exist_ok=True)
    out_fbx = GRASS_OUT / "SM_ScoreboardScreen.fbx"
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
    print(f"[BuildTurfGrass3D] Exported SM_ScoreboardScreen: 4 verts, 2 tris -> {out_fbx}")
    return {"name": "SM_ScoreboardScreen", "verts": 4, "triangles": 2, "path": str(out_fbx)}


def convert_image_to_png(src_path, dst_path, is_normal=False):
    """Convert EXR or other image into an 8-bit PNG cleanly through Blender."""
    dst_path.parent.mkdir(parents=True, exist_ok=True)
    img = bpy.data.images.load(str(src_path), check_existing=False)
    img.colorspace_settings.name = "Non-Color"
    # Save via scene image settings as 8-bit PNG (linear/non-color data)
    scene = bpy.context.scene
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGB"
    scene.render.image_settings.color_depth = "8"
    scene.view_settings.view_transform = "Raw"
    img.save_render(filepath=str(dst_path), scene=scene)
    bpy.data.images.remove(img)
    print(f"[BuildTurfGrass3D] Converted {src_path.name} -> {dst_path.name}")


def decimate_to_budget(obj, target_tris):
    """Two-pass collapse decimation that preserves silhouette & UVs down to target_tris."""
    tri_count = sum(max(1, len(p.vertices) - 2) for p in obj.data.polygons)
    if tri_count <= target_tris:
        return tri_count
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    # If reduction is steep (>10x), run an intermediate 15% pass first for cleaner topology
    if tri_count > target_tris * 10:
        mod1 = obj.modifiers.new(name="DecimatePass1", type="DECIMATE")
        mod1.decimate_type = "COLLAPSE"
        mod1.ratio = 0.15
        mod1.use_collapse_triangulate = True
        bpy.ops.object.modifier_apply(modifier=mod1.name)
        tri_count = sum(max(1, len(p.vertices) - 2) for p in obj.data.polygons)
    ratio = max(0.002, min(1.0, float(target_tris) / float(max(tri_count, 1))))
    mod2 = obj.modifiers.new(name="DecimateFinal", type="DECIMATE")
    mod2.decimate_type = "COLLAPSE"
    mod2.ratio = ratio
    mod2.use_collapse_triangulate = True
    bpy.ops.object.modifier_apply(modifier=mod2.name)
    return sum(max(1, len(p.vertices) - 2) for p in obj.data.polygons)


def normalize_foliage_species():
    """Normalize & per-material decimate island_tree_03, fir_sapling_medium, and fern_02 to lean 3-8k tri cm FBX."""
    (FOLIAGE_OUT / "Meshes").mkdir(parents=True, exist_ok=True)
    (FOLIAGE_OUT / "Textures").mkdir(parents=True, exist_ok=True)

    # 1. Copy / convert textures for all 3 new species
    t_out = FOLIAGE_OUT / "Textures"

    # island_tree_03 textures
    it3 = FOLIAGE_DL / "island_tree_03" / "textures"
    for dst, src in {
        "T_TreeC_Bark_BC.jpg": it3 / "island_tree_03_diff_1k.jpg",
        "T_TreeC_Branch_BC.png": it3 / "island_tree_03_branches_diff_1k.png",
        "T_TreeC_Branch_N.png": it3 / "island_tree_03_branches_nor_gl_1k.png",
        "T_TreeC_Branch_R.png": it3 / "island_tree_03_branches_rough_1k.png",
        "T_TreeC_Leaf_BC.png": it3 / "island_tree_03_leaves_diff_1k.png",
        "T_TreeC_Leaf_N.png": it3 / "island_tree_03_leaves_nor_gl_1k.png",
        "T_TreeC_Leaf_R.png": it3 / "island_tree_03_leaves_rough_1k.png",
        "T_TreeC_Leaf_A.png": it3 / "island_tree_03_leaves_alpha_1k.png",
    }.items():
        if not src.exists():
            raise RuntimeError(f"Missing texture: {src}")
        shutil.copyfile(src, t_out / dst)

    # fir_sapling_medium textures
    fir = FOLIAGE_DL / "fir_sapling_medium" / "textures"
    for dst, src in {
        "T_Conifer_Branch_BC.png": fir / "fir_sapling_medium_branches_diff_1k.png",
        "T_Conifer_Branch_N.png": fir / "fir_sapling_medium_branches_nor_gl_1k.png",
        "T_Conifer_Branch_R.png": fir / "fir_sapling_medium_branches_rough_1k.png",
        "T_Conifer_Needle_BC.png": fir / "fir_sapling_medium_twigs_diff_1k.png",
        "T_Conifer_Needle_N.png": fir / "fir_sapling_medium_twigs_nor_gl_1k.png",
        "T_Conifer_Needle_R.png": fir / "fir_sapling_medium_twigs_rough_1k.png",
        "T_Conifer_Needle_A.png": fir / "fir_sapling_medium_twigs_alpha_1k.png",
    }.items():
        if not src.exists():
            raise RuntimeError(f"Missing texture: {src}")
        shutil.copyfile(src, t_out / dst)

    # fern_02 textures (convert EXR normal/roughness to PNG via Blender)
    fern = FOLIAGE_DL / "fern_02" / "textures"
    shutil.copyfile(fern / "fern_02_diff_1k.jpg", t_out / "T_Fern_Leaf_BC.jpg")
    shutil.copyfile(fern / "fern_02_alpha_1k.png", t_out / "T_Fern_Leaf_A.png")
    reset_scene_cm()
    convert_image_to_png(fern / "fern_02_nor_gl_1k.exr", t_out / "T_Fern_Leaf_N.png", is_normal=True)
    convert_image_to_png(fern / "fern_02_rough_1k.exr", t_out / "T_Fern_Leaf_R.png", is_normal=False)

    specs = [
        {
            "asset": "SM_Tree_Broadleaf_C",
            "ph_id": "island_tree_03",
            "keep_objects": ["island_tree_03_LOD0"],
            "recenter_each": False,
            "target_h": 1450.0,
            "seat_z": -25.0,
            "mat_budgets": {"TreeC_Bark": 1200, "TreeC_Branch": 1800, "TreeC_Leaf": 4800},
            "slot_fn": lambda raw: (
                "TreeC_Leaf" if ("leaf" in raw or "leaves" in raw or "foliage" in raw)
                else "TreeC_Branch" if "branch" in raw
                else "TreeC_Bark"
            ),
        },
        {
            "asset": "SM_Tree_Conifer_A",
            "ph_id": "fir_sapling_medium",
            # Extract single tallest conifer specimen (FBX contains 3 side-by-side variants a/b/c)
            "keep_objects": ["fir_sapling_medium_a_LOD0"],
            "recenter_each": False,
            "target_h": 1180.0,
            "seat_z": -25.0,
            "mat_budgets": {"Conifer_Branch": 1800, "Conifer_Needle": 5600},
            "slot_fn": lambda raw: (
                "Conifer_Needle" if ("twig" in raw or "needle" in raw or "leaf" in raw or "leaves" in raw)
                else "Conifer_Branch"
            ),
        },
        {
            "asset": "SM_Shrub_Fern_A",
            "ph_id": "fern_02",
            # Combine the two fullest fern specimens centered together into one lush woodland clump
            "keep_objects": ["fern_02_b", "fern_02_c"],
            "recenter_each": True,
            "target_h": 195.0,
            "seat_z": -12.0,
            "mat_budgets": {"Fern_Leaf": 3600},
            "slot_fn": lambda raw: "Fern_Leaf",
        },
    ]

    stats = {}
    for spec in specs:
        reset_scene_cm()
        ph_id = spec["ph_id"]
        asset = spec["asset"]
        fbx_in = FOLIAGE_DL / ph_id / f"{ph_id}_1k.fbx"
        if not fbx_in.exists():
            raise RuntimeError(f"Missing downloaded FBX: {fbx_in}")

        bpy.ops.import_scene.fbx(filepath=str(fbx_in))
        all_meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
        keep_names = set(spec["keep_objects"])
        meshes = [o for o in all_meshes if o.name in keep_names]
        if not meshes:
            meshes = [all_meshes[0]]
        for o in list(bpy.context.scene.objects):
            if o not in meshes:
                bpy.data.objects.remove(o, do_unlink=True)

        # Apply transforms and optionally recenter each selected piece around origin (for clustered shrubs)
        for idx, o in enumerate(meshes):
            bpy.ops.object.select_all(action="DESELECT")
            o.select_set(True)
            bpy.context.view_layer.objects.active = o
            bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
            if spec["recenter_each"]:
                corners = [o.matrix_world @ Vector(b) for b in o.bound_box]
                ox = 0.5 * (min(c.x for c in corners) + max(c.x for c in corners))
                oy = 0.5 * (min(c.y for c in corners) + max(c.y for c in corners))
                oz = min(c.z for c in corners)
                yaw = idx * 0.95
                cs, sn = math.cos(yaw), math.sin(yaw)
                for v in o.data.vertices:
                    rx, ry = v.co.x - ox, v.co.y - oy
                    v.co.x = rx * cs - ry * sn + (idx * 8.0)
                    v.co.y = rx * sn + ry * cs
                    v.co.z = v.co.z - oz
                o.data.update()

        bpy.ops.object.select_all(action="DESELECT")
        for o in meshes:
            o.select_set(True)
        bpy.context.view_layer.objects.active = meshes[0]
        if len(meshes) > 1:
            bpy.ops.object.join()
        obj = bpy.context.view_layer.objects.active
        obj.name = asset

        raw_slots = [(s.material.name if s.material else "") for s in obj.material_slots]
        orig_tris = sum(max(1, len(p.vertices) - 2) for p in obj.data.polygons)

        # Normalize material slots first so per-material separation merges matching slots cleanly
        for slot in obj.material_slots:
            raw = (slot.material.name if slot.material else "").lower()
            target_mat = spec["slot_fn"](raw)
            mat = bpy.data.materials.get(target_mat) or bpy.data.materials.new(target_mat)
            slot.material = mat
        if not obj.material_slots:
            target_mat = spec["slot_fn"]("")
            obj.data.materials.append(bpy.data.materials.get(target_mat) or bpy.data.materials.new(target_mat))

        # Normalize to target height in cm, centered on XY, base seated at seat_z
        corners = [obj.matrix_world @ Vector(b) for b in obj.bound_box]
        min_z = min(c.z for c in corners)
        max_z = max(c.z for c in corners)
        height = max(max_z - min_z, 1e-3)
        scale = spec["target_h"] / height
        cx = 0.5 * (min(c.x for c in corners) + max(c.x for c in corners))
        cy = 0.5 * (min(c.y for c in corners) + max(c.y for c in corners))
        for v in obj.data.vertices:
            v.co.x = (v.co.x - cx) * scale
            v.co.y = (v.co.y - cy) * scale
            v.co.z = (v.co.z - min_z) * scale + spec["seat_z"]
        obj.data.update()

        # Separate by material, decimate each part to its triangle budget, then rejoin cleanly
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        bpy.ops.mesh.separate(type="MATERIAL")
        parts = [o for o in bpy.context.scene.objects if o.type == "MESH"]
        per_mat_tris = {}
        for part in parts:
            # Remove unused material slots from separated piece
            bpy.ops.object.select_all(action="DESELECT")
            part.select_set(True)
            bpy.context.view_layer.objects.active = part
            bpy.ops.object.material_slot_remove_unused()
            mname = part.material_slots[0].material.name if part.material_slots and part.material_slots[0].material else ""
            budget = spec["mat_budgets"].get(mname, 3000)
            kept = decimate_to_budget(part, budget)
            per_mat_tris[mname] = per_mat_tris.get(mname, 0) + kept

        bpy.ops.object.select_all(action="DESELECT")
        for part in parts:
            part.select_set(True)
        bpy.context.view_layer.objects.active = parts[0]
        if len(parts) > 1:
            bpy.ops.object.join()
        obj = bpy.context.view_layer.objects.active
        obj.name = asset
        slot_names = [s.material.name for s in obj.material_slots if s.material]

        final_tris = sum(max(1, len(p.vertices) - 2) for p in obj.data.polygons)
        corners = [obj.matrix_world @ Vector(b) for b in obj.bound_box]
        sx = max(c.x for c in corners) - min(c.x for c in corners)
        sy = max(c.y for c in corners) - min(c.y for c in corners)
        sz = max(c.z for c in corners) - min(c.z for c in corners)

        out_fbx = FOLIAGE_OUT / "Meshes" / f"{asset}.fbx"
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
        stats[asset] = {
            "source_id": ph_id,
            "raw_slots": raw_slots,
            "slots": slot_names,
            "orig_triangles": orig_tris,
            "triangles": final_tris,
            "per_mat_tris": per_mat_tris,
            "bounds_cm": [round(sx, 1), round(sy, 1), round(sz, 1)],
        }
        print(f"[BuildTurfGrass3D] Exported {asset}: {orig_tris:,} -> {final_tris:,} tris ({per_mat_tris}), bounds={sx:.0f}x{sy:.0f}x{sz:.0f} cm, slots={slot_names}")

    (FOLIAGE_OUT / "stats_extra.json").write_text(json.dumps(stats, indent=2), encoding="utf-8")
    write_extra_layout()


def write_extra_layout():
    """Place ~75 varied trees & woodland shrubs outside stadium perimeter walls (Unreal world cm, zero pitch overlap)."""
    rng = random.Random(2026)
    instances = {
        "SM_Tree_Broadleaf_C": [],
        "SM_Tree_Conifer_A": [],
        "SM_Shrub_Fern_A": [],
    }

    def is_outside_stadium(x, y):
        # Strictly outside playing pitch + entire stadium bowl & stands
        if abs(x) < 7600.0 and abs(y) < 7600.0:
            return False
        if abs(x) < 10900.0 and abs(y) < 6250.0:
            return False
        return True

    def add_inst(name, x, y, z, scale_lo, scale_hi):
        if not is_outside_stadium(x, y):
            return
        s = rng.uniform(scale_lo, scale_hi)
        sx = round(s * rng.uniform(0.90, 1.12), 3)
        sz = round(s * rng.uniform(0.88, 1.18), 3)
        instances[name].append({
            "location": [round(x, 1), round(y, 1), round(z, 1)],
            "yaw_degrees": round(rng.uniform(0.0, 360.0), 1),
            "scale": [sx, sx, sz],
        })

    # 1. Corner woodland clusters behind all 4 corners (tall conifers + mature Broadleaf C + fern underbrush)
    for sx in (-1.0, 1.0):
        for sy in (-1.0, 1.0):
            for _ in range(4):
                add_inst("SM_Tree_Broadleaf_C", sx * rng.uniform(7900.0, 11800.0), sy * rng.uniform(6600.0, 9600.0), -10.0, 0.88, 1.38)
            for _ in range(5):
                add_inst("SM_Tree_Conifer_A", sx * rng.uniform(8200.0, 12600.0), sy * rng.uniform(6500.0, 10200.0), -10.0, 0.92, 1.48)
            for _ in range(4):
                add_inst("SM_Shrub_Fern_A", sx * rng.uniform(7800.0, 11200.0), sy * rng.uniform(6400.0, 8200.0), -6.0, 0.90, 1.65)

    # 2. Skyline conifer & broadleaf ridge behind BOTH end terraces (+X behind scoreboard & -X west end)
    for sx in (-1.0, 1.0):
        for i in range(6):
            y = -5800.0 + i * (11600.0 / 5.0) + rng.uniform(-350.0, 350.0)
            add_inst("SM_Tree_Broadleaf_C", sx * rng.uniform(11600.0, 14600.0), y, -15.0, 0.95, 1.45)
        for i in range(7):
            y = -6600.0 + i * (13200.0 / 6.0) + rng.uniform(-320.0, 320.0)
            add_inst("SM_Tree_Conifer_A", sx * rng.uniform(12200.0, 16800.0), y, -18.0, 1.05, 1.62)

    # 3. Flanking evergreens behind the far Main Stand rear corners & woodland backdrop (UE Y < -8400)
    for x in (-6400.0, -4800.0, -2400.0, 2400.0, 4800.0, 6400.0):
        add_inst("SM_Tree_Conifer_A", x + rng.uniform(-350.0, 350.0), -rng.uniform(8800.0, 11800.0), -12.0, 1.05, 1.55)
    for x in (-7900.0, -5600.0, 5600.0, 7900.0):
        add_inst("SM_Tree_Broadleaf_C", x + rng.uniform(-300.0, 300.0), -rng.uniform(8600.0, 11400.0), -12.0, 0.92, 1.36)

    total = sum(len(v) for v in instances.values())
    EXTRA_LAYOUT_OUT.parent.mkdir(parents=True, exist_ok=True)
    EXTRA_LAYOUT_OUT.write_text(json.dumps({
        "version": 1,
        "units": "cm",
        "convention": "Unreal world coordinates (cm). Extra 3 CC0 tree/shrub species outside stadium perimeter walls, zero collision and zero pitch overlap.",
        "instances": instances,
    }, indent=1), encoding="utf-8")
    print(f"[BuildTurfGrass3D] Wrote {EXTRA_LAYOUT_OUT} ({total} extra instances across {len(instances)} species)")


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    parser = argparse.ArgumentParser()
    parser.add_argument("--turf", action="store_true")
    parser.add_argument("--foliage", action="store_true")
    parser.add_argument("--all", action="store_true")
    args = parser.parse_args(argv)
    if not (args.turf or args.foliage or args.all):
        args.all = True

    if args.turf or args.all:
        turf_stats = [
            build_turf_clump("SM_TurfClump_A", blade_count=24, patch_radius=26.0, h_min=3.0, h_max=5.2, seed=1884),
            build_turf_clump("SM_TurfClump_B", blade_count=14, patch_radius=16.0, h_min=2.4, h_max=4.4, seed=1998),
            build_scoreboard_screen(),
        ]
        (GRASS_OUT / "turf_stats.json").write_text(json.dumps(turf_stats, indent=2), encoding="utf-8")

    if args.foliage or args.all:
        normalize_foliage_species()


if __name__ == "__main__":
    main()
