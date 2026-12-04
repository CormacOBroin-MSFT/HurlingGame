"""Deformation QA for the Ashfield hurler kit (Blender, run with the kit blend loaded).

For every extreme pose the kit mesh is deformed by the shared armature and each garment is tested against what really lies
under it in the game mesh: the skin pieces that exist (forearms, upper arm under the sleeve, knees, neck/head) and the
garment layers beneath it (jersey over shorts, shorts over socks, helmet over scalp and hair, cage in front of the face).
Torso and thigh skin are not part of the mesh (the garments cover them), so those regions are not tested.

Reported per pose and garment: vertices that end up inside the layer below, and the worst depth in cm.  Exit code 1 if a
gameplay-range pose exceeds the tolerance.

    blender -b AshfieldHurlerKit.blend --python Tools/HurlerKitQA.py -- --out report.json [--poses a,b,c]
"""

import argparse
import json
import sys
from pathlib import Path

import bpy
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree

sys.path.insert(0, str(Path(__file__).resolve().parent))
import HurlerKitPoses as poses  # noqa: E402

# garment -> (its own slots, [slot groups it must stay outside of])
LAYERS = {
    "Jersey": (("Jersey", "JerseyTrim"), (("SkinBody", "SkinHead"), ("Shorts",))),
    "Shorts": (("Shorts",), (("SkinBody",), ("Socks",))),
    "Socks": (("Socks",), (("SkinBody",),)),
    "Helmet": (("Helmet",), (("SkinHead", "Hair"),)),
    "Cage": (("Cage",), (("SkinHead",),)),
}
GAMEPLAY_POSES = ("rest", "run_hurley_low", "running_stride", "hurley_swing", "deep_lunge", "spine_twist_45",
                  "arms_forward_reach", "catch_one_hand_up", "arms_overhead", "elbows_bent", "neck_turn_70")


def evaluated(obj):
    depsgraph = bpy.context.evaluated_depsgraph_get()
    ev = obj.evaluated_get(depsgraph)
    mesh = ev.to_mesh()
    co = np.empty(len(mesh.vertices) * 3)
    mesh.vertices.foreach_get("co", co)
    polys = [tuple(p.vertices) for p in mesh.polygons]
    slots = [s.name for s in ev.material_slots]
    mats = [slots[p.material_index] if slots else "" for p in mesh.polygons]
    layer = np.zeros(len(polys), dtype=np.int32)
    attribute = mesh.attributes.get("ash_layer")
    if attribute is not None:
        attribute.data.foreach_get("value", layer)
    ev.to_mesh_clear()
    return co.reshape(-1, 3), polys, mats, layer


def bvh_of(co, polys):
    tris = []
    for poly in polys:
        for k in range(1, len(poly) - 1):
            tris.append((poly[0], poly[k], poly[k + 1]))
    return BVHTree.FromPolygons([tuple(v) for v in co], tris, all_triangles=True)


def signed(bvh, points, reach=4.0):
    """Signed distance to the nearest face (negative behind the face normal); 1e9 if farther than ``reach``."""
    out = np.full(len(points), 1e9)
    for i, p in enumerate(points):
        loc, normal, _, dist = bvh.find_nearest(Vector(p), reach)
        if loc is None:
            continue
        side = (Vector(p) - loc).dot(normal)
        out[i] = dist if side >= 0 else -dist
    return out


class Layer:
    """A queryable surface: signed distance that ignores hits on open boundary edges (no meaningful inside/outside there)."""

    def __init__(self, co, polys):
        self.co = co
        self.polys = polys
        count = {}
        for poly in polys:
            for i in range(len(poly)):
                a, b = poly[i], poly[(i + 1) % len(poly)]
                key = (a, b) if a < b else (b, a)
                count[key] = count.get(key, 0) + 1
        self.boundary = [k for k, c in count.items() if c == 1]
        self.edges_of_vertex = {}
        for a, b in self.boundary:
            self.edges_of_vertex.setdefault(a, []).append((a, b))
            self.edges_of_vertex.setdefault(b, []).append((a, b))
        self.tris = []
        self.owner = []
        for fi, poly in enumerate(polys):
            for k in range(1, len(poly) - 1):
                self.tris.append((poly[0], poly[k], poly[k + 1]))
                self.owner.append(fi)
        self.bvh = BVHTree.FromPolygons([tuple(v) for v in co], self.tris, all_triangles=True)

    def _on_boundary(self, point, tri_index):
        ids = self.tris[tri_index]
        for v in ids:
            for a, b in self.edges_of_vertex.get(v, ()):
                pa, pb = np.asarray(self.co[a]), np.asarray(self.co[b])
                ab = pb - pa
                t = np.clip(np.dot(point - pa, ab) / max(np.dot(ab, ab), 1e-12), 0, 1)
                if np.linalg.norm(point - (pa + t * ab)) < 2e-3:
                    return True
        return False

    def signed(self, points, reach=4.0):
        out = np.full(len(points), 1e9)
        for i, p in enumerate(points):
            loc, normal, index, dist = self.bvh.find_nearest(Vector(p), reach)
            if loc is None or self._on_boundary(np.asarray(loc), index):
                continue
            side = (Vector(p) - loc).dot(normal)
            out[i] = dist if side >= 0 else -dist
        return out


def measure(co, polys, mats, layer):
    """Garment vertices on the visible outer shell against the outer shell of whatever lies beneath."""
    vertex_mats = {}
    for poly, m, lyr in zip(polys, mats, layer):
        if lyr != 0:
            continue
        for v in poly:
            vertex_mats.setdefault(v, set()).add(m)
    report = {}
    for garment, (own, below_groups) in LAYERS.items():
        idx = np.array([v for v, ms in vertex_mats.items() if ms & set(own) and not ms - set(own)])
        if len(idx) == 0:
            continue
        worst, inside, detail = 0.0, 0, {}
        for group in below_groups:
            group_polys = [p for p, m, lyr in zip(polys, mats, layer) if m in group and lyr == 0]
            if not group_polys:
                continue
            gap = Layer(co, group_polys).signed(co[idx])
            depth = float(max(0.0, -gap.min()))
            count = int((gap < -0.02).sum())
            detail["/".join(group)] = {"vertices": count, "worst_cm": round(depth, 3)}
            worst, inside = max(worst, depth), inside + count
        report[garment] = {"worst_cm": round(worst, 3), "vertices": inside, "against": detail}
    return report


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--poses", default="")
    parser.add_argument("--tolerance", type=float, default=0.3)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    rig = bpy.data.objects["Armature"]
    kit = bpy.data.objects["SK_AshfieldHurler"]
    names = [p for p in args.poses.split(",") if p] or ["rest", *poses.ALL_QA_POSES]
    results, failed = {}, []
    for pose in names:
        poses.apply_pose(rig, pose)
        bpy.context.view_layer.update()
        report = measure(*evaluated(kit))
        results[pose] = report
        worst_pose = max((v["worst_cm"] for v in report.values()), default=0.0)
        print(f"QA {pose:22s} worst {worst_pose:6.3f} cm  " + "  ".join(
            f"{g}:{report[g]['vertices']}v/{report[g]['worst_cm']}" for g in report), flush=True)
        if pose in GAMEPLAY_POSES and worst_pose > args.tolerance:
            failed.append(pose)
    poses.apply_pose(rig, "rest")
    args.out.write_text(json.dumps({"poses": results, "tolerance_cm": args.tolerance, "gameplay_poses": GAMEPLAY_POSES,
                                    "failed": failed}, indent=1))
    print("QA FAILED poses:" if failed else "QA OK", failed)
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
