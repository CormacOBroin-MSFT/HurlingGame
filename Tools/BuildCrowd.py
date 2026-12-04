"""Build the Ashfield crowd kit: the spectator catalogue and a shared set of textures.

    blender --background --python-exit-code 1 -t 6 --python Tools/BuildCrowd.py -- --phase spectators [--only A,B]
    blender --background --python-exit-code 1 -t 6 --python Tools/BuildCrowd.py -- --phase textures

Phases (each writes to Saved/CrowdKit/build/<phase>/ and is deterministic):

* ``bodies``     MakeHumanVariants -> the nine body OBJ files (needs the pinned base.obj)
* ``textures``   the shared 4K atlas, palette and detail normals (BuildCrowdTextures)
* ``spectators`` every catalogue mesh posed, clothed, baked and exported as FBX + crowd_palette.json
Import the completed textures and catalogue with ImportCrowd.py.
"""

import argparse
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import BuildCrowdCommon as C  # noqa: E402

REPO = C.REPO
BUILD = C.BUILD
BASE_OBJ = REPO / "Saved" / "HurlerRig" / "base.obj"
MAKEHUMAN_CACHE = REPO / "Saved" / "MakeHumanTargets"


def ensure_bodies():
    import MakeHumanVariants as mhv
    C.BODIES.mkdir(parents=True, exist_ok=True)
    missing = [n for n in mhv.RECIPES if not (C.BODIES / f"{n}.obj").exists()]
    if not missing:
        return
    pins = mhv.load_pins()
    MAKEHUMAN_CACHE.mkdir(parents=True, exist_ok=True)
    lines, vertex_lines, base_positions = mhv.read_base(BASE_OBJ)
    targets = {}
    for name in missing:
        positions = mhv.blend_positions(base_positions, mhv.RECIPES[name], MAKEHUMAN_CACHE, pins, targets)
        mhv.write_variant(lines, vertex_lines, positions, C.BODIES / f"{name}.obj")
        print(f"body {name} built")


def build_textures(out):
    import BuildCrowdTextures as T
    painted, _ = T.build(out)
    print(f"textures: painted {len(painted)} islands")


# --- spectators -----------------------------------------------------------------------------------------------------------------
def build_spectators(out_dir, only=None, keep_scene=False):
    import bpy

    import BuildCrowdCatalogue as CAT
    import BuildCrowdMaterial as MAT
    import BuildCrowdPose as PS
    import BuildCrowdSpectators as BS

    ensure_bodies()
    out_dir = Path(out_dir)
    (out_dir / "Meshes").mkdir(parents=True, exist_ok=True)
    scene = C.reset_scene()
    mat = MAT.build_material(BUILD / "textures")
    cache, records, objects = {}, [], []
    t0 = time.time()
    for k, item in enumerate(CAT.SPECTATORS):
        if only and item["name"] not in only:
            continue
        if item["body"] not in cache:
            body = C.Body(item["body"]).build()
            cache[item["body"]] = (body, BS.Assembler(body), PS.Pose(body))
        body, asm, pose = cache[item["body"]]
        spec_ = {key: item.get(key) for key in ("top", "bottom", "shoe", "hat", "glasses", "scarf", "eye", "pompom", "backwards")}
        spec_["hair"] = item.get("hairstyle", "short")
        parts = BS.build_parts(asm, {key: value for key, value in spec_.items() if value is not None}, seed=k + 1)
        finals = [asm.finalize(p) for p in parts]
        mode, body_points = BS.pose_figure(asm, pose, item["pose"])
        baked = asm.bake(finals)
        V, T, UV, _ = BS.merge(finals, baked)
        origin = BS.seat_origin(asm, mode, body_points, V)
        V = V - origin
        asm.clear()
        data = BS.vertex_data(asm, finals, V, T)
        name = CAT.mesh_name(item)
        obj = BS.static_object(name, V, T, UV, mat, colors=data)
        tris = len(T)
        if tris > 8000:
            bpy.context.view_layer.objects.active = obj
            reduction = obj.modifiers.new("Spectator triangle budget", "DECIMATE")
            reduction.ratio = 7900 / tris
            bpy.ops.object.modifier_apply(modifier=reduction.name)
            obj.data.calc_loop_triangles()
            tris = len(obj.data.loop_triangles)
        if not 3000 <= tris <= 8000:
            raise RuntimeError(f"{name}: {tris} triangles is outside the 3,000-8,000 budget")
        BS.export_static(out_dir / "Meshes" / f"{name}.fbx", obj)
        size = V.max(axis=0) - V.min(axis=0)
        records.append({
            "name": name, "label": item["name"], "body": item["body"], "pose": item["pose"], "kind": item["kind"],
            "seated": mode == "seated", "weight": item["weight"], "triangles": tris,
            "height_cm": round(float(V[:, 2].max()), 1), "size_cm": [round(float(x), 1) for x in size],
            "skin_range": list(item["skin"]), "hair_range": list(item["hair_range"]), "county_share": item["county"],
            "material_instance": CAT.instance_name(item),
        })
        MAT.set_variation(obj, item["skin"], item["county"], item["hair_range"])
        obj["rnd"] = k
        objects.append(obj)
        print(f"{name}: {tris} tris, top {V[:, 2].max():.1f} cm ({time.time() - t0:.0f}s)", flush=True)
    (out_dir / "records.json").write_text(json.dumps(records, indent=1))
    write_palette(records, out_dir)
    return (scene, objects, records) if keep_scene else None


def write_palette(records, out):
    from BuildCrowdTextures import ROWS
    doc = {
        "version": 1, "units": "cm",
        "mesh_forward_axis": "+Y in Unreal mesh space (Blender -Y); to face world yaw Y use instance yaw = Y - 90 degrees",
        "origin": "seated meshes: hips on the seat surface, centred on the seat pan (z = 0 is the seat surface); "
                  "standing meshes: ground contact between the feet",
        "seat_model": {"seat_surface_above_floor_cm": 45, "seat_width_cm": 50},
        "palette_texture": "T_Spectator_Palette", "palette_rows": ROWS,
        "variation": "PerInstanceRandom drives colour, hair, skin and the phase of arm sway.",
        "runtime_material_parameters": {"Excitement": "0 calm .. 1 reacting to a score"},
        "meshes": [{k: r[k] for k in ("name", "body", "pose", "kind", "seated", "weight", "triangles", "height_cm", "size_cm",
                                      "skin_range", "hair_range", "county_share", "material_instance")} for r in records],
    }
    (Path(out) / "crowd_palette.json").write_text(json.dumps(doc, indent=1))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--phase", required=True, choices=("bodies", "textures", "spectators", "all"))
    parser.add_argument("--only", default="")
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else None)
    only = {n for n in args.only.split(",") if n} or None
    if args.phase in ("bodies", "all"):
        ensure_bodies()
    if args.phase in ("textures", "all"):
        build_textures(BUILD / "textures")
    if args.phase in ("spectators", "all"):
        build_spectators(BUILD / "spectators", only)


if __name__ == "__main__":
    main()
