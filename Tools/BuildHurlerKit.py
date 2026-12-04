"""Build the Ashfield hero hurler kit (Blender 4.5).  Run with the rig blend loaded:

    blender --background --python-exit-code 1 -t 6 Art/AshfieldHurlerRig.blend --python Tools/BuildHurlerKit.py -- --out <dir>

Writes SK_AshfieldHurler.fbx (single skeletal mesh, frozen 59-bone skeleton), SM_AshfieldHurley.fbx and
AshfieldHurlerKit.blend to ``--out``.  Everything is deterministic.
"""

import argparse
import json
import math
import sys
import time
from pathlib import Path

import bmesh
import bpy
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import HurlerCommon as common  # noqa: E402
import HurlerKitBody as body  # noqa: E402
import HurlerKitCore as K  # noqa: E402
import HurlerKitMaterials as mats  # noqa: E402
import HurlerKitUV as uvtools  # noqa: E402
import HurlerKitUV as U  # noqa: E402

REPO = Path(__file__).resolve().parent.parent

LOG = []
DEBUG_DIR = None


def log(message):
    LOG.append(message)
    print(f"[kit] {message}", flush=True)


def reset_rig(rig):
    if rig.animation_data:
        rig.animation_data.action = None
    for pb in rig.pose.bones:
        pb.rotation_mode = "QUATERNION"
        pb.rotation_quaternion = (1, 0, 0, 0)
        pb.location = (0, 0, 0)
        pb.scale = (1, 1, 1)
    bpy.context.scene.frame_set(1)
    bpy.context.view_layer.update()


def build_parts(src, options):
    import HurlerKitBoots as boots
    import HurlerKitFace as face
    import HurlerKitHead as head
    import HurlerKitHurley as hurley

    parts = []
    parts += body.build_skin(src, head_levels=options.head_levels)
    shorts, shorts_surface = body.build_shorts(src, with_surface=True)
    jersey = body.build_jersey(src, under=[shorts_surface])
    parts.append(jersey)
    parts.append(shorts)
    parts += body.build_drawstring(src, shorts)
    parts.append(body.build_socks(src))
    parts += body.build_numbers(src, jersey, shorts)
    parts += boots.build_boots(src)
    outer, liner, dome = head.build_helmet(src)
    for piece in (outer, liner):
        piece.weights = K.rigid_weights(len(piece.co), "head")
    helmet_bvh = head.surface_bvh(outer)
    parts += [outer, liner]
    parts += head.build_cage(src, helmet_bvh)
    parts += head.build_strap(src, helmet_bvh)
    parts.append(hurley.mount(hurley.merge_hurley(hurley.build_hurley()), hurley.hurley_frame(src)))
    parts += face.build_eyes(src)
    helpers = face.load_helpers(options.base_obj)
    parts += face.build_lashes_teeth(helpers)
    parts += face.build_brows(src)
    parts += face.build_hair(src)
    return parts


ATLAS_OF_MATERIAL = {
    "SkinBody": "skin", "SkinHead": "skin", "Jersey": "kit", "JerseyTrim": "kit", "Shorts": "kit", "Socks": "kit",
    "Numbers": "numbers", "Boots": "gear", "BootSole": "gear", "Helmet": "gear", "HelmetTrim": "gear", "Cage": "gear",
    "Hurley": "gear", "HurleyGrip": "gear", "HurleyBand": "gear", "Eyes": "eyes", "Lashes": "face", "Brows": "face",
    "Hair": "hair", "Teeth": "teeth",
}

DENSITY = {"SkinHead": 2.0, "SkinBody": 1.0, "Eyes": 1.0, "Teeth": 1.0, "Jersey": 1.0, "JerseyTrim": 1.0, "Shorts": 1.0,
           "Socks": 1.0, "Numbers": 1.0, "Hurley": 1.2, "HurleyGrip": 1.2, "HurleyBand": 1.2, "Boots": 1.0, "BootSole": 0.8}


def lay_out_uvs(merged):
    """Pack every atlas group into its own unit square (different textures, so groups may overlap) and add UV2."""
    atlas = np.array([ATLAS_OF_MATERIAL[m] for m in merged.material])
    uv = merged.uv.copy()
    for name in sorted(set(atlas)):
        if name == "numbers":
            continue   # decal patches keep their authored 0..1 digit UVs
        faces = np.nonzero(atlas == name)[0]
        sub, loops = subpart(merged, faces)
        weights = [DENSITY.get(m, 1.0) for m in sub.material]
        sub, _, _ = uvtools.normalise_density(sub, weights)
        sub = uvtools.pack(sub, margin=0.004 if name in ("skin", "kit", "gear") else 0.008)
        uv[loops] = sub.uv
        if DEBUG_DIR is not None:
            colors = [(1, .6, .3) if m.startswith("Skin") else (.4, .8, 1) for m in sub.material]
            K.save_png(DEBUG_DIR / f"uv_{name}.png", uvtools.draw_layout(sub, 2048 if name in ("skin", "kit", "gear") else 512,
                                                                         face_colors=colors))
        stats = uvtools.layout_stats(sub)
        log(f"UV atlas {name}: {len(faces)} faces, {stats['islands']} islands, "
            f"{stats['texels_per_cm_at_4k']:.1f} texels/cm at 4096, coverage {stats['uv_coverage']:.2f}")
    merged.uv = uv
    merged.uv2 = uvtools.tiling_uv(merged, 10.0)
    return merged


def subpart(part, face_ids):
    """Extract faces (keeping vertices/UVs) into a new Part; returns (part, loop index array into the source)."""
    face_ids = list(face_ids)
    loop_starts = np.concatenate([[0], np.cumsum([len(p) for p in part.polys])])
    loops = np.concatenate([np.arange(loop_starts[f], loop_starts[f + 1]) for f in face_ids]) if face_ids else np.zeros(0, int)
    used = sorted({v for f in face_ids for v in part.polys[f]})
    remap = {v: i for i, v in enumerate(used)}
    out = K.Part(part.name, part.co[used], [tuple(remap[v] for v in part.polys[f]) for f in face_ids],
                 [part.material[f] for f in face_ids], part.uv[loops],
                 None if part.weights is None else part.weights[used], [part.smooth[f] for f in face_ids])
    return out, loops


def finalise_weights(merged, src):
    w = merged.weights.copy()
    empty = w.sum(axis=1) < 1e-6
    if empty.any():
        log(f"{int(empty.sum())} vertices without weights; projecting")
        q = src.project(merged.co[empty])
        w[empty] = q["weights"]
    w = K.limit_influences(w, 4)
    merged.weights = w
    return merged


def make_skeletal_object(merged, rig, name=common.BODY_OBJECT):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata([tuple(v) for v in merged.co], [], merged.polys)
    mesh.update()
    for poly, smooth in zip(mesh.polygons, merged.smooth):
        poly.use_smooth = smooth
    layer = mesh.uv_layers.new(name="UVMap")
    layer.data.foreach_set("uv", merged.uv.reshape(-1))
    if merged.uv2 is not None:
        layer2 = mesh.uv_layers.new(name="UVTile")
        layer2.data.foreach_set("uv", merged.uv2.reshape(-1))
    mats.ensure_previews()
    for slot in mats.MATERIAL_SLOTS:
        mesh.materials.append(bpy.data.materials[slot])
    index = {n: i for i, n in enumerate(mats.MATERIAL_SLOTS)}
    mesh.polygons.foreach_set("material_index", [index[m] for m in merged.material])
    layer_attr = mesh.attributes.new("ash_layer", "INT", "FACE")       # 0 = visible outer shell, 1 = inner/rim (QA only)
    layer_attr.data.foreach_set("value", list(getattr(merged, "face_layer", [0] * len(merged.polys))))
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    bm = bmesh.new()
    bm.from_mesh(mesh)
    deform = bm.verts.layers.deform.verify()
    groups = {}
    for bone_i in np.nonzero(merged.weights.sum(axis=0) > 0)[0]:
        groups[bone_i] = obj.vertex_groups.new(name=K.BONES[bone_i]).index
    bm.verts.ensure_lookup_table()
    for i, row in enumerate(merged.weights):
        for bone_i in np.nonzero(row > 0)[0]:
            bm.verts[i][deform][groups[bone_i]] = float(row[bone_i])
    bm.to_mesh(mesh)
    bm.free()
    obj.parent = rig
    mod = obj.modifiers.new("Armature", "ARMATURE")
    mod.object = rig
    return obj


def kit_report(merged, kit, rig):
    """Numbers the manifest and acceptance checks need."""
    counts = {}
    for slot, poly in zip(merged.material, merged.polys):
        counts[slot] = counts.get(slot, 0) + len(poly) - 2
    influences = (merged.weights > 0).sum(axis=1)
    skin = [i for i, m in enumerate(merged.material) if m in ("SkinHead", "SkinBody")]
    skin_verts = sorted({v for i in skin for v in merged.polys[i]})
    z = merged.co[:, 2]
    return {
        "triangles": int(merged.tri_count), "vertices": int(len(merged.co)),
        "material_slots": list(mats.MATERIAL_SLOTS), "triangles_per_slot": counts,
        "max_influences_per_vertex": int(influences.max()), "unweighted_vertices": int((merged.weights.sum(axis=1) < 0.999).sum()),
        "skin_top_cm": round(float(merged.co[skin_verts, 2].max()), 2), "bounds_z_cm": [round(float(z.min()), 2), round(float(z.max()), 2)],
        "bounds_x_cm": [round(float(merged.co[:, 0].min()), 2), round(float(merged.co[:, 0].max()), 2)],
        "bones": len([b for b in rig.data.bones if b.use_deform]),
        "uv_layers": [layer.name for layer in kit.data.uv_layers],
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--head-levels", type=int, default=1)
    parser.add_argument("--no-export", action="store_true")
    parser.add_argument("--save-art", action="store_true")
    parser.add_argument("--debug-dir", type=Path, default=None)
    parser.add_argument("--base-obj", type=Path, default=REPO / "Saved" / "HurlerRig" / "base_male.obj")
    options = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    global DEBUG_DIR
    DEBUG_DIR = options.debug_dir
    if DEBUG_DIR is not None:
        DEBUG_DIR.mkdir(parents=True, exist_ok=True)
    options.out.mkdir(parents=True, exist_ok=True)
    started = time.time()
    common.use_centimetres()
    src = K.Source()
    rig = src.rig
    reset_rig(rig)
    parts = build_parts(src, options)
    for p in parts:
        log(f"part {p.name}: {len(p.co)} verts, {p.tri_count} tris")
    merged = K.merge_parts(parts, "kit")
    merged = lay_out_uvs(merged)
    merged = finalise_weights(merged, src)
    log(f"merged: {len(merged.co)} verts, {merged.tri_count} tris, {len(set(merged.material))} slots used")
    # keep the source athlete as a hidden fitting reference (never exported; QA scripts measure garment penetration against it)
    for obj in list(bpy.data.objects):
        if obj.name == "SM_AshfieldHurley":
            K.remove_object(obj)
    reference = bpy.data.objects.get(common.BODY_OBJECT)
    reference.name = "FitBody_Reference"
    reference.hide_viewport = True
    reference.hide_render = True
    kit = make_skeletal_object(merged, rig)
    bpy.context.view_layer.update()
    common.verify_skeleton(rig)
    import HurlerKitHurley as hurley_module
    static_part = hurley_module.merge_hurley(hurley_module.build_hurley())
    hurley_faces = [i for i, name in enumerate(merged.face_part) if name == "hurley"]
    loop_start = np.concatenate([[0], np.cumsum([len(p) for p in merged.polys])])
    hurley_loops = np.concatenate([np.arange(loop_start[f], loop_start[f + 1]) for f in hurley_faces])
    if len(hurley_loops) != len(static_part.uv):
        raise RuntimeError("Hurley UV transfer mismatch between the skinned and the static hurley")
    static_part.uv = merged.uv[hurley_loops]          # the static hurley shares the Gear atlas layout exactly
    static = K.object_from_part(static_part, "SM_AshfieldHurley", slot_order=["Hurley", "HurleyGrip", "HurleyBand"])
    if not options.no_export:
        common.export_skeletal_mesh(options.out / "SK_AshfieldHurler.fbx", rig, [kit])
        common.export_static_mesh(options.out / "SM_AshfieldHurley.fbx", [static])
    static.hide_viewport = True
    static.hide_render = True
    report = kit_report(merged, kit, rig)
    report["log"] = LOG
    (options.out / "kit_report.json").write_text(json.dumps(report, indent=1))
    log(f"report: {report['triangles']} tris, {len(set(merged.material))} slots, max {report['max_influences_per_vertex']} "
        f"influences, skin top {report['skin_top_cm']} cm, bounds z {report['bounds_z_cm']}")
    bpy.ops.wm.save_as_mainfile(filepath=str(options.out / "AshfieldHurlerKit.blend"), compress=True)
    log(f"done in {time.time() - started:.1f}s")


if __name__ == "__main__":
    main()
