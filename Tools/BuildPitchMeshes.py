"""Build the PitchKit meshes in Blender (centimetres, pitch frame of the briefs) and export FBX files.

    blender --background --factory-startup --python Tools/BuildPitchMeshes.py -- --only surface --out <dir>

Objects are exported already in world coordinates with their origin at the world origin; Unreal imports Blender
(x, y, z) as (x, -y, z). Goal furniture is authored for the +X end only (the game rotates it 180 degrees for -X).
"""

import argparse
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import bmesh  # noqa: E402
import bpy  # noqa: E402
import numpy as np  # noqa: E402
from mathutils import Matrix, Vector  # noqa: E402

import BuildPitchCommon as C  # noqa: E402
import HurlerCommon as H  # noqa: E402

BUILDERS = {}


def builder(name):
    def wrap(fn):
        BUILDERS[name] = fn
        return fn
    return wrap


# --- scene helpers -------------------------------------------------------------------------------------------
def fresh_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    H.use_centimetres()
    return bpy.context.scene


def new_object(name, bm, material_names=(), collection=None):
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    (collection or bpy.context.collection).objects.link(obj)
    for material in material_names:
        obj.data.materials.append(get_material(material))
    return obj


def get_material(name):
    material = bpy.data.materials.get(name)
    if material is None:
        material = bpy.data.materials.new(name)
        material.use_nodes = True
    return material


def export_static(path, objects):
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    H.export_static_mesh(str(path), objects)
    C.log(f"exported {Path(path).name}")


def mesh_stats(obj):
    depsgraph = bpy.context.evaluated_depsgraph_get()
    evaluated = obj.evaluated_get(depsgraph)
    mesh = evaluated.to_mesh()
    mesh.calc_loop_triangles()
    tris = len(mesh.loop_triangles)
    verts = len(mesh.vertices)
    evaluated.to_mesh_clear()
    return tris, verts


# --- pitch surface ---------------------------------------------------------------------------------------------
@builder("surface")
def build_surface(out):
    cell = 100.0
    nx = int(round(C.SURFACE_SIZE[0] / cell))
    ny = int(round(C.SURFACE_SIZE[1] / cell))
    bm = bmesh.new()
    verts = [[bm.verts.new((-C.SURFACE_HALF_X + i * C.SURFACE_SIZE[0] / nx, -C.SURFACE_HALF_Y + j * C.SURFACE_SIZE[1] / ny, 0.0))
              for i in range(nx + 1)] for j in range(ny + 1)]
    for j in range(ny):
        for i in range(nx):
            bm.faces.new((verts[j][i], verts[j][i + 1], verts[j + 1][i + 1], verts[j + 1][i]))
    uv_layer = bm.loops.layers.uv.new("UVMap")
    for face in bm.faces:
        face.smooth = True
        for loop in face.loops:
            x, y, _ = loop.vert.co
            loop[uv_layer].uv = ((x + C.SURFACE_HALF_X) / C.SURFACE_SIZE[0], (y + C.SURFACE_HALF_Y) / C.SURFACE_SIZE[1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    obj = new_object("SM_PitchSurface", bm, ["M_PitchTurf"])
    tris, nverts = mesh_stats(obj)
    C.log(f"SM_PitchSurface: {tris} triangles, {nverts} vertices")
    export_static(Path(out) / "SM_PitchSurface.fbx", [obj])
    return [obj]




def build_asset(name, materials, fill, out, export=True):
    """Build one static mesh: ``fill(bm, slot_map)`` adds geometry; the FBX name is the asset name."""
    bm = bmesh.new()
    fill(bm, {material: index for index, material in enumerate(materials)})
    bm.normal_update()
    obj = new_object(name, bm, materials)
    tris, nverts = mesh_stats(obj)
    box = [obj.matrix_world @ Vector(corner) for corner in obj.bound_box]
    lo = Vector((min(p.x for p in box), min(p.y for p in box), min(p.z for p in box)))
    hi = Vector((max(p.x for p in box), max(p.y for p in box), max(p.z for p in box)))
    C.log(f"{name}: {tris} triangles, {nverts} vertices, bounds {tuple(round(v, 1) for v in lo)} to "
          f"{tuple(round(v, 1) for v in hi)}")
    STATS[name] = {"triangles": tris, "vertices": nverts, "min": [round(v, 2) for v in lo], "max": [round(v, 2) for v in hi]}
    if export:
        export_static(Path(out) / f"{name}.fbx", [obj])
    return obj


STATS = {}


@builder("goals")
def build_goals(out):
    import BuildPitchGoals as GL
    return [build_asset("SM_GoalPosts", [GL.PAINT, GL.HARDWARE, GL.PADDING, GL.RUBBER], GL.build_goal_posts, out)]


@builder("goalnet")
def build_goal_net(out):
    import BuildPitchGoals as GL
    return [build_asset("SM_GoalNet", [GL.NET, GL.ROPE], GL.build_goal_net, out)]


@builder("backstop")
def build_backstop(out):
    import BuildPitchGoals as GL
    net = build_asset("SM_BackstopNet", [GL.STOP_NET, GL.STRAP], GL.build_backstop_net, out)
    frame = build_asset("SM_BackstopFrame", [GL.STOP_PAINT, GL.HARDWARE, GL.STRAP, GL.ROPE], GL.build_backstop_frame, out)
    return [net, frame]

@builder("sliotar")
def build_sliotar(out):
    import BuildPitchSliotar as SL
    obj = build_asset("SM_Sliotar", [SL.LEATHER, SL.RIB, SL.THREAD], SL.build, out, export=False)
    SL.unwrap(obj)
    SL.spherical_normals(obj)
    report = SL.uv_report(obj)
    C.write_json(C.BUILD / "data" / "sliotar_layout.json", report)
    C.log(f"sliotar UV layout: {report}")
    tris, nverts = mesh_stats(obj)
    STATS["SM_Sliotar"].update({"triangles": tris, "vertices": nverts})
    export_static(Path(out) / "SM_Sliotar.fbx", [obj])
    return [obj]

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--only", default="surface")
    parser.add_argument("--out", default=str(C.BUILD / "meshes"))
    parser.add_argument("--save-blend", default="")
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    fresh_scene()
    names = list(BUILDERS) if args.only == "all" else args.only.split(",")
    for name in names:
        BUILDERS[name](args.out)
    import BuildPitchBlenderMaterials as BM
    BM.build_all()
    for obj in bpy.data.objects:
        for slot in obj.material_slots:
            if slot.material is not None:
                slot.material = bpy.data.materials.get(slot.material.name, slot.material)
    C.write_json(C.BUILD / "data" / "mesh_stats.json", STATS)
    if args.save_blend:
        bpy.ops.wm.save_as_mainfile(filepath=args.save_blend, compress=True)
    C.log("meshes done")


if __name__ == "__main__":
    main()