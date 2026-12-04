"""Core helpers for the Ashfield hurler kit build (Blender 4.5 Python + numpy, centimetres).

Everything here is deterministic.  Geometry is kept as plain numpy arrays (``Part``) between stages so garments, gear
and the final merged skinned mesh are easy to reason about; Blender objects are only used where a modifier or bmesh
operator does the job better (subdivision, bisecting, solidify).
"""

import math
import sys
from pathlib import Path

import bmesh
import bpy
import numpy as np
from mathutils import Matrix, Vector
from mathutils.bvhtree import BVHTree

sys.path.insert(0, str(Path(__file__).resolve().parent))
import HurlerCommon as common  # noqa: E402

# --------------------------------------------------------------------------------------------------------------------
# numpy mesh utilities
# --------------------------------------------------------------------------------------------------------------------


def triangulate(polys):
    """Fan-triangulate polygons; returns (tris (m,3) int, owner (m,) polygon index)."""
    tris, owner = [], []
    for index, poly in enumerate(polys):
        for k in range(1, len(poly) - 1):
            tris.append((poly[0], poly[k], poly[k + 1]))
            owner.append(index)
    return np.array(tris, dtype=np.int64).reshape(-1, 3), np.array(owner, dtype=np.int64)


def face_normals(co, tris):
    a, b, c = co[tris[:, 0]], co[tris[:, 1]], co[tris[:, 2]]
    return np.cross(b - a, c - a)


def vertex_normals(co, tris):
    n = np.zeros_like(co)
    fn = face_normals(co, tris)
    for k in range(3):
        np.add.at(n, tris[:, k], fn)
    length = np.linalg.norm(n, axis=1, keepdims=True)
    length[length < 1e-12] = 1.0
    return n / length


def edges_of(polys):
    edges = set()
    for poly in polys:
        for i in range(len(poly)):
            a, b = poly[i], poly[(i + 1) % len(poly)]
            edges.add((a, b) if a < b else (b, a))
    return np.array(sorted(edges), dtype=np.int64).reshape(-1, 2)


def boundary_edges(polys):
    count = {}
    for poly in polys:
        for i in range(len(poly)):
            a, b = poly[i], poly[(i + 1) % len(poly)]
            key = (a, b) if a < b else (b, a)
            count[key] = count.get(key, 0) + 1
    return np.array(sorted(k for k, v in count.items() if v == 1), dtype=np.int64).reshape(-1, 2)


def smooth_values(values, edges, iterations=1, alpha=0.5, fixed=None):
    """Laplacian smoothing of per-vertex values (n,k) over an edge list. ``fixed`` vertices never move."""
    values = np.array(values, dtype=np.float64, copy=True)
    n = len(values)
    if len(edges) == 0:
        return values
    a, b = edges[:, 0], edges[:, 1]
    deg = np.bincount(np.concatenate([a, b]), minlength=n).astype(np.float64)
    deg[deg == 0] = 1.0
    for _ in range(iterations):
        acc = np.zeros_like(values)
        for k in range(values.shape[1]):
            acc[:, k] = (np.bincount(a, weights=values[b, k], minlength=n) +
                         np.bincount(b, weights=values[a, k], minlength=n))
        avg = acc / deg[:, None]
        new = values * (1 - alpha) + avg * alpha
        if fixed is not None:
            new[fixed] = values[fixed]
        values = new
    return values


def taubin_smooth(values, edges, weight, iterations=20, lam=0.55, mu=-0.58):
    """Shrinkage-free (Taubin) smoothing with a per-vertex blend weight in 0..1."""
    values = np.array(values, dtype=np.float64, copy=True)
    n = len(values)
    a, b = edges[:, 0], edges[:, 1]
    deg = np.bincount(np.concatenate([a, b]), minlength=n).astype(np.float64)
    deg[deg == 0] = 1.0
    w = np.asarray(weight, dtype=np.float64)[:, None]

    def lap(v):
        acc = np.zeros_like(v)
        for k in range(v.shape[1]):
            acc[:, k] = np.bincount(a, weights=v[b, k], minlength=n) + np.bincount(b, weights=v[a, k], minlength=n)
        return acc / deg[:, None] - v

    for _ in range(iterations):
        values += w * lam * lap(values)
        values += w * mu * lap(values)
    return values


def limit_influences(weights, limit=4, minimum=1e-3):
    """Keep the strongest ``limit`` influences per row and renormalise (rows with no weight are left zero)."""
    w = np.array(weights, dtype=np.float64, copy=True)
    if w.shape[1] > limit:
        part = np.argpartition(-w, limit - 1, axis=1)[:, limit:]
        rows = np.arange(len(w))[:, None]
        w[rows, part] = 0.0
    w[w < minimum] = 0.0
    total = w.sum(axis=1, keepdims=True)
    total[total == 0] = 1.0
    return w / total


# --------------------------------------------------------------------------------------------------------------------
# Parts: the unit of geometry exchanged between stages
# --------------------------------------------------------------------------------------------------------------------


class Part:
    """Polygon soup with per-loop UVs, per-face material names, per-vertex skin weights over BONES."""

    def __init__(self, name, co, polys, material, uv=None, weights=None, smooth=True, uv2=None):
        self.name = name
        self.co = np.asarray(co, dtype=np.float64).reshape(-1, 3)
        self.polys = [tuple(int(i) for i in p) for p in polys]
        if isinstance(material, str):
            material = [material] * len(self.polys)
        self.material = list(material)
        n_loops = sum(len(p) for p in self.polys)
        self.uv = np.zeros((n_loops, 2)) if uv is None else np.asarray(uv, dtype=np.float64).reshape(-1, 2)
        self.uv2 = None if uv2 is None else np.asarray(uv2, dtype=np.float64).reshape(-1, 2)
        self.weights = weights
        self.smooth = smooth if not isinstance(smooth, bool) else [smooth] * len(self.polys)
        self.smooth = list(self.smooth)

    @property
    def tri_count(self):
        return sum(len(p) - 2 for p in self.polys)

    def copy(self, name=None):
        out = Part(name or self.name, self.co.copy(), list(self.polys), list(self.material), self.uv.copy(),
                   None if self.weights is None else self.weights.copy(), list(self.smooth),
                   None if self.uv2 is None else self.uv2.copy())
        out.face_layer = list(getattr(self, "face_layer", []) or [])
        return out


def extract_faces(part, face_ids, name=None):
    """New Part with only the given faces (vertices compacted, UVs/weights/smooth carried over)."""
    face_ids = list(face_ids)
    loop_start = np.concatenate([[0], np.cumsum([len(p) for p in part.polys])])
    loops = (np.concatenate([np.arange(loop_start[f], loop_start[f + 1]) for f in face_ids])
             if face_ids else np.zeros(0, dtype=np.int64))
    used = sorted({v for f in face_ids for v in part.polys[f]})
    remap = {v: i for i, v in enumerate(used)}
    return Part(name or part.name, part.co[used], [tuple(remap[v] for v in part.polys[f]) for f in face_ids],
                [part.material[f] for f in face_ids], part.uv[loops],
                None if part.weights is None else part.weights[used], [part.smooth[f] for f in face_ids],
                None if part.uv2 is None else part.uv2[loops])


def merge_parts(parts, name="merged"):
    co, polys, mats, uv, uv2, weights, smooth, face_part, layer = [], [], [], [], [], [], [], [], []
    offset = 0
    have_uv2 = any(p.uv2 is not None for p in parts)
    for p in parts:
        co.append(p.co)
        polys.extend(tuple(i + offset for i in poly) for poly in p.polys)
        mats.extend(p.material)
        uv.append(p.uv)
        uv2.append(p.uv2 if p.uv2 is not None else np.zeros_like(p.uv))
        weights.append(p.weights if p.weights is not None else np.zeros((len(p.co), BONE_COUNT)))
        smooth.extend(p.smooth)
        face_part.extend([p.name] * len(p.polys))
        fl = list(getattr(p, "face_layer", []) or [])
        layer.extend(fl if len(fl) == len(p.polys) else [0] * len(p.polys))
        offset += len(p.co)
    out = Part(name, np.concatenate(co), polys, mats, np.concatenate(uv), np.concatenate(weights), smooth,
               np.concatenate(uv2) if have_uv2 else None)
    out.face_part = face_part
    out.face_layer = layer
    return out


BONES = list(common.SKELETON_BONES)
BONE_INDEX = {n: i for i, n in enumerate(BONES)}
BONE_COUNT = len(BONES)


def rigid_weights(count, bone):
    w = np.zeros((count, BONE_COUNT))
    w[:, BONE_INDEX[bone]] = 1.0
    return w


# --------------------------------------------------------------------------------------------------------------------
# Blender <-> numpy bridges
# --------------------------------------------------------------------------------------------------------------------


def object_from_part(part, name=None, collection=None, slot_order=None):
    mesh = bpy.data.meshes.new(name or part.name)
    mesh.from_pydata([tuple(v) for v in part.co], [], part.polys)
    mesh.update()
    obj = bpy.data.objects.new(name or part.name, mesh)
    (collection or bpy.context.collection).objects.link(obj)
    layer = mesh.uv_layers.new(name="UVMap")
    layer.data.foreach_set("uv", part.uv.reshape(-1))
    for poly, smooth in zip(mesh.polygons, part.smooth):
        poly.use_smooth = smooth
    slot_names = [s for s in (slot_order or sorted(set(part.material))) if s in set(part.material)]
    for slot in slot_names:
        mesh.materials.append(material_for(slot))
    index = {n: i for i, n in enumerate(slot_names)}
    mesh.polygons.foreach_set("material_index", [index[m] for m in part.material])
    if part.weights is not None:
        for bone_i in np.nonzero(part.weights.sum(axis=0) > 0)[0]:
            group = obj.vertex_groups.new(name=BONES[bone_i])
            rows = np.nonzero(part.weights[:, bone_i] > 0)[0]
            for row in rows:
                group.add([int(row)], float(part.weights[row, bone_i]), "REPLACE")
    return obj


def part_from_object(obj, name=None, evaluated=True, world=True):
    depsgraph = bpy.context.evaluated_depsgraph_get()
    source = obj.evaluated_get(depsgraph) if evaluated else obj
    mesh = source.to_mesh()
    try:
        n = len(mesh.vertices)
        co = np.empty(n * 3)
        mesh.vertices.foreach_get("co", co)
        co = co.reshape(n, 3)
        if world:
            m = np.array(obj.matrix_world)
            co = co @ m[:3, :3].T + m[:3, 3]
        polys = [tuple(p.vertices) for p in mesh.polygons]
        smooth = [p.use_smooth for p in mesh.polygons]
        slot_names = [m.name if m else "None" for m in mesh.materials]
        material = [slot_names[p.material_index] if slot_names else "None" for p in mesh.polygons]
        uv = np.zeros((len(mesh.loops), 2))
        if mesh.uv_layers:
            buffer = np.empty(len(mesh.loops) * 2)
            mesh.uv_layers[0].data.foreach_get("uv", buffer)
            uv = buffer.reshape(-1, 2)
        weights = np.zeros((n, BONE_COUNT))
        names = {g.index: g.name for g in obj.vertex_groups}
        for v in mesh.vertices:
            for g in v.groups:
                bone = names.get(g.group)
                if bone in BONE_INDEX:
                    weights[v.index, BONE_INDEX[bone]] = g.weight
        return Part(name or obj.name, co, polys, material, uv, weights, smooth)
    finally:
        source.to_mesh_clear()


_MATERIALS = {}


def material_for(name):
    if name in _MATERIALS and _MATERIALS[name].name in bpy.data.materials:
        return _MATERIALS[name]
    mat = bpy.data.materials.get(name) or bpy.data.materials.new(name)
    _MATERIALS[name] = mat
    return mat


def remove_object(obj):
    mesh = obj.data if obj.type == "MESH" else None
    bpy.data.objects.remove(obj, do_unlink=True)
    if mesh is not None and mesh.users == 0:
        bpy.data.meshes.remove(mesh)


# --------------------------------------------------------------------------------------------------------------------
# Source body, surface queries, weight transfer
# --------------------------------------------------------------------------------------------------------------------


class Source:
    """The rest-pose skinned athlete from AshfieldHurlerRig.blend (read only)."""

    def __init__(self, _clone_of=None):
        if _clone_of is not None:
            self.__dict__.update(_clone_of.__dict__)
            return
        self.rig = bpy.data.objects[common.ARMATURE_OBJECT]
        self.obj = bpy.data.objects[common.BODY_OBJECT]
        me = self.obj.data
        n = len(me.vertices)
        co = np.empty(n * 3)
        me.vertices.foreach_get("co", co)
        self.co = co.reshape(n, 3)
        self.polys = [tuple(p.vertices) for p in me.polygons]
        self.uv = np.empty(len(me.loops) * 2)
        me.uv_layers[0].data.foreach_get("uv", self.uv)
        self.uv = self.uv.reshape(-1, 2)
        names = {g.index: g.name for g in self.obj.vertex_groups}
        self.W = np.zeros((n, BONE_COUNT))
        for v in me.vertices:
            for g in v.groups:
                self.W[v.index, BONE_INDEX[names[g.group]]] = g.weight
        self.tris, self.tri_owner = triangulate(self.polys)
        self.normals = vertex_normals(self.co, self.tris)
        self.bvh = BVHTree.FromPolygons([tuple(v) for v in self.co], [tuple(t) for t in self.tris], all_triangles=True)
        self.head = {b.name: np.array(b.head_local) for b in self.rig.data.bones}
        self.tail = {b.name: np.array(b.tail_local) for b in self.rig.data.bones}
        self.dom = self.W.argmax(axis=1)
        self.dom_name = np.array([BONES[i] for i in self.dom])

    def bone_axis(self, name):
        d = self.tail[name] - self.head[name]
        return d / np.linalg.norm(d)

    def with_coordinates(self, co):
        """A proxy of the athlete with altered vertex positions (same topology, weights and UVs)."""
        clone = Source(_clone_of=self)
        clone.co = np.asarray(co, dtype=np.float64).copy()
        clone.normals = vertex_normals(clone.co, clone.tris)
        clone.bvh = BVHTree.FromPolygons([tuple(v) for v in clone.co], [tuple(t) for t in clone.tris], all_triangles=True)
        return clone

    def with_mesh(self, co, polys):
        """A proxy surface with new topology; skin weights come from the nearest point on the athlete."""
        clone = Source(_clone_of=self)
        clone.co = np.asarray(co, dtype=np.float64).copy()
        clone.polys = [tuple(p) for p in polys]
        clone.tris, clone.tri_owner = triangulate(clone.polys)
        clone.normals = vertex_normals(clone.co, clone.tris)
        clone.bvh = BVHTree.FromPolygons([tuple(v) for v in clone.co], [tuple(t) for t in clone.tris], all_triangles=True)
        clone.W = self.project(clone.co)["weights"]
        return clone

    def project(self, points):
        """Closest surface point for each query: returns dict of locations, normals (interpolated), weights, dist."""
        points = np.asarray(points, dtype=np.float64).reshape(-1, 3)
        n = len(points)
        loc = np.zeros((n, 3))
        tri_ids = np.zeros(n, dtype=np.int64)
        dist = np.zeros(n)
        for i, p in enumerate(points):
            hit = self.bvh.find_nearest(Vector(p))
            loc[i] = hit[0]
            tri_ids[i] = hit[2]
            dist[i] = hit[3]
        tv = self.tris[tri_ids]
        a, b, c = self.co[tv[:, 0]], self.co[tv[:, 1]], self.co[tv[:, 2]]
        bary = barycentric(loc, a, b, c)
        normal = (self.normals[tv[:, 0]] * bary[:, 0:1] + self.normals[tv[:, 1]] * bary[:, 1:2] +
                  self.normals[tv[:, 2]] * bary[:, 2:3])
        length = np.linalg.norm(normal, axis=1, keepdims=True)
        length[length < 1e-9] = 1
        weights = (self.W[tv[:, 0]] * bary[:, 0:1] + self.W[tv[:, 1]] * bary[:, 1:2] + self.W[tv[:, 2]] * bary[:, 2:3])
        return {"loc": loc, "normal": normal / length, "weights": weights, "dist": dist, "tri": tri_ids, "bary": bary,
                "verts": tv}

    def signed_gap(self, points):
        """Distance to the body surface, negative inside (using the interpolated surface normal)."""
        q = self.project(points)
        sign = np.sign(np.einsum("ij,ij->i", points - q["loc"], q["normal"]))
        sign[sign == 0] = 1
        return q["dist"] * sign, q


class Surface:
    """Any triangulated surface with outward normals: nearest-point queries and signed gap (positive outside)."""

    def __init__(self, co, polys):
        self.co = np.asarray(co, dtype=np.float64)
        self.polys = [tuple(p) for p in polys]
        self.tris, _ = triangulate(self.polys)
        self.normals = vertex_normals(self.co, self.tris)
        self.bvh = BVHTree.FromPolygons([tuple(v) for v in self.co], [tuple(t) for t in self.tris], all_triangles=True)

    def signed_gap(self, points):
        points = np.asarray(points, dtype=np.float64).reshape(-1, 3)
        n = len(points)
        loc = np.zeros((n, 3))
        tri_ids = np.zeros(n, dtype=np.int64)
        dist = np.zeros(n)
        for i, p in enumerate(points):
            hit = self.bvh.find_nearest(Vector(p))
            if hit[0] is None:
                loc[i], tri_ids[i], dist[i] = p, 0, 1e9
                continue
            loc[i], tri_ids[i], dist[i] = hit[0], hit[2], hit[3]
        tv = self.tris[tri_ids]
        bary = barycentric(loc, self.co[tv[:, 0]], self.co[tv[:, 1]], self.co[tv[:, 2]])
        normal = (self.normals[tv[:, 0]] * bary[:, 0:1] + self.normals[tv[:, 1]] * bary[:, 1:2] +
                  self.normals[tv[:, 2]] * bary[:, 2:3])
        length = np.linalg.norm(normal, axis=1, keepdims=True)
        length[length < 1e-9] = 1
        normal = normal / length
        sign = np.sign(np.einsum("ij,ij->i", points - loc, normal))
        sign[sign == 0] = 1
        return dist * sign, {"loc": loc, "normal": normal, "dist": dist}


def separate_layers(co, polys, inner_surfaces, min_gap, iterations=10, smooth_alpha=0.35, fixed=None, reach=2.0):
    """Push the vertices ``co`` of an outer garment outside every inner Surface by at least ``min_gap``.

    Only vertices that actually had to move (plus their neighbours up to ``reach`` hops) are relaxed afterwards, so the rest
    of the garment keeps the shape it was fitted with."""
    co = np.array(co, dtype=np.float64, copy=True)
    edges = edges_of(polys)
    n = len(co)
    active = np.zeros(n, dtype=bool)
    for _ in range(iterations):
        moved = np.zeros(n, dtype=bool)
        for surface in inner_surfaces:
            gap, q = surface.signed_gap(co)
            low = (gap < min_gap) & (q["dist"] < 6.0 * min_gap + 2.0)
            if fixed is not None:
                low &= ~fixed
            if low.any():
                co[low] += q["normal"][low] * (min_gap - gap[low])[:, None]
                moved |= low
        if not moved.any():
            break
        active |= moved
        spread = active.copy()
        for _hop in range(int(reach)):
            nxt = spread.copy()
            nxt[edges[spread[edges[:, 0]], 1]] = True
            nxt[edges[spread[edges[:, 1]], 0]] = True
            spread = nxt
        free = ~spread if fixed is None else (~spread | fixed)
        co = smooth_values(co, edges, 1, smooth_alpha, fixed=free)
    for surface in inner_surfaces:
        gap, q = surface.signed_gap(co)
        low = (gap < min_gap) & (q["dist"] < 6.0 * min_gap + 2.0)
        if fixed is not None:
            low &= ~fixed
        co[low] += q["normal"][low] * (min_gap - gap[low])[:, None]
    return co


def transfer_weights(points, part):
    """Skin weights for ``points`` copied from the nearest surface point of ``part`` (barycentric over its triangles)."""
    points = np.asarray(points, dtype=np.float64).reshape(-1, 3)
    tris, _ = triangulate(part.polys)
    bvh = BVHTree.FromPolygons([tuple(v) for v in part.co], [tuple(t) for t in tris], all_triangles=True)
    out = np.zeros((len(points), BONE_COUNT))
    for i, p in enumerate(points):
        hit = bvh.find_nearest(Vector(p))
        tv = tris[hit[2]]
        bary = barycentric(np.array([hit[0]]), part.co[tv[0:1]], part.co[tv[1:2]], part.co[tv[2:3]])[0]
        out[i] = part.weights[tv[0]] * bary[0] + part.weights[tv[1]] * bary[1] + part.weights[tv[2]] * bary[2]
    return out


def barycentric(p, a, b, c):
    v0, v1, v2 = b - a, c - a, p - a
    d00 = np.einsum("ij,ij->i", v0, v0)
    d01 = np.einsum("ij,ij->i", v0, v1)
    d11 = np.einsum("ij,ij->i", v1, v1)
    d20 = np.einsum("ij,ij->i", v2, v0)
    d21 = np.einsum("ij,ij->i", v2, v1)
    den = d00 * d11 - d01 * d01
    den[np.abs(den) < 1e-12] = 1e-12
    v = (d11 * d20 - d01 * d21) / den
    w = (d00 * d21 - d01 * d20) / den
    u = 1.0 - v - w
    out = np.stack([u, v, w], axis=1)
    out = np.clip(out, 0.0, 1.0)
    return out / out.sum(axis=1, keepdims=True)


# --------------------------------------------------------------------------------------------------------------------
# bmesh slicing: planes, region extraction
# --------------------------------------------------------------------------------------------------------------------


def source_bmesh(src, face_filter=None):
    """BMesh copy of the source body keeping UVs; face material_index holds a region id if given."""
    bm = bmesh.new()
    bm.from_mesh(src.obj.data)
    return bm


def bisect(bm, point, normal, keep="below", faces=None, clear=True):
    """Cut with a plane and delete the geometry on one side. keep='below' keeps (p - point).normal <= 0.
    ``faces`` restricts the operation to a list of BMFaces; clear=False only splits (adds an edge loop)."""
    point, normal = Vector(point), Vector(normal).normalized()
    if faces is None:
        faces = list(bm.faces)
    geom = list(faces) + list({e for f in faces for e in f.edges}) + list({v for f in faces for v in f.verts})
    result = bmesh.ops.bisect_plane(bm, geom=geom, dist=1e-5, plane_co=point, plane_no=normal,
                                    clear_inner=(clear and keep == "above"), clear_outer=(clear and keep == "below"))
    return result


def part_to_bm(part):
    """BMesh from a Part (positions and faces only)."""
    bm = bmesh.new()
    verts = [bm.verts.new(tuple(v)) for v in part.co]
    bm.verts.ensure_lookup_table()
    for poly, smooth in zip(part.polys, part.smooth):
        try:
            face = bm.faces.new([verts[i] for i in poly])
            face.smooth = bool(smooth)
        except ValueError:
            pass
    bm.faces.ensure_lookup_table()
    return bm


def bm_to_part(bm, name, material, src=None, weights_from_deform=True, uv_layer=0):
    """Convert a bmesh (with deform + uv layers) to a Part, compacting unused vertices."""
    bm.verts.ensure_lookup_table()
    bm.faces.ensure_lookup_table()
    used = sorted({v.index for f in bm.faces for v in f.verts})
    remap = {old: new for new, old in enumerate(used)}
    co = np.array([bm.verts[i].co[:] for i in used])
    deform = bm.verts.layers.deform.active
    names = {g.index: g.name for g in src.obj.vertex_groups} if src is not None else {}
    weights = np.zeros((len(used), BONE_COUNT))
    if deform is not None and weights_from_deform:
        for new, old in enumerate(used):
            for group, weight in bm.verts[old][deform].items():
                bone = names.get(group)
                if bone in BONE_INDEX:
                    weights[new, BONE_INDEX[bone]] = weight
    uv_l = bm.loops.layers.uv.verify() if uv_layer is not None else None
    polys, uvs, smooth = [], [], []
    for face in bm.faces:
        polys.append(tuple(remap[v.index] for v in face.verts))
        smooth.append(face.smooth)
        if uv_l is not None:
            uvs.extend(tuple(loop[uv_l].uv) for loop in face.loops)
    mats = material if not isinstance(material, str) else [material] * len(polys)
    return Part(name, co, polys, mats, np.array(uvs).reshape(-1, 2), weights, smooth), used


# --------------------------------------------------------------------------------------------------------------------
# Image utilities (numpy only)
# --------------------------------------------------------------------------------------------------------------------


def save_png(path, array):
    """Write an (h,w,3|4) float array in 0..1 (or uint8) to PNG through Blender's image writer."""
    array = np.asarray(array)
    if array.dtype != np.uint8:
        array = (np.clip(array, 0, 1) * 255.0 + 0.5).astype(np.uint8)
    if array.ndim == 2:
        array = np.repeat(array[:, :, None], 3, axis=2)
    h, w, c = array.shape
    rgba = np.ones((h, w, 4), np.float32)
    rgba[:, :, :c] = array.astype(np.float32) / 255.0
    image = bpy.data.images.new("tmp_png", w, h, alpha=True, float_buffer=False)
    image.colorspace_settings.name = "Non-Color"
    image.pixels.foreach_set(rgba[::-1].reshape(-1))
    image.filepath_raw = str(path)
    image.file_format = "PNG"
    image.save()
    bpy.data.images.remove(image)


def draw_lines(canvas, segments, color):
    """Rasterise line segments (k,2,2) in pixel coordinates onto an (h,w,3) canvas."""
    h, w = canvas.shape[:2]
    for (x0, y0), (x1, y1) in segments:
        n = int(max(abs(x1 - x0), abs(y1 - y0))) + 1
        xs = np.linspace(x0, x1, n)
        ys = np.linspace(y0, y1, n)
        ix = np.clip(xs.astype(int), 0, w - 1)
        iy = np.clip(ys.astype(int), 0, h - 1)
        canvas[iy, ix] = color
