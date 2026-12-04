"""Small numpy polygon-mesh toolkit used to build garments, hair and props for the Ashfield crowd (units: centimetres).

A ``Mesh`` is vertex positions plus polygons (3-5 corner tuples) and optional per-vertex float attributes. Everything here is
deterministic and independent of Blender operators: exact plane clipping, offset shells with Laplacian relaxation, turned
rims for open edges, lofts through rings, and a few primitives. ``to_object`` converts to a Blender object.
"""

import math

import bpy
import numpy as np


class Mesh:
    def __init__(self, v, f, **attrs):
        self.v = np.asarray(v, dtype=np.float64).reshape(-1, 3)
        self.f = [tuple(int(i) for i in face) for face in f]
        self.attrs = {k: np.asarray(a, dtype=np.float64) for k, a in attrs.items()}

    def copy(self):
        return Mesh(self.v.copy(), list(self.f), **{k: a.copy() for k, a in self.attrs.items()})

    def tri_count(self):
        return sum(len(face) - 2 for face in self.f)

    # --- topology -----------------------------------------------------------------------------------------------------
    def compact(self):
        used = sorted({i for face in self.f for i in face})
        remap = {old: new for new, old in enumerate(used)}
        idx = np.array(used, dtype=np.int64)
        return Mesh(self.v[idx], [[remap[i] for i in face] for face in self.f],
                    **{k: a[idx] for k, a in self.attrs.items()})

    def triangulated(self):
        tris = []
        for face in self.f:
            for k in range(1, len(face) - 1):
                tris.append((face[0], face[k], face[k + 1]))
        return Mesh(self.v, tris, **self.attrs)

    def merge(self, other):
        offset = len(self.v)
        keys = set(self.attrs) & set(other.attrs)
        return Mesh(np.vstack([self.v, other.v]), self.f + [tuple(i + offset for i in face) for face in other.f],
                    **{k: np.concatenate([self.attrs[k], other.attrs[k]]) for k in keys})

    def face_normals(self):
        normals = np.zeros((len(self.f), 3))
        for n, face in enumerate(self.f):
            p = self.v[list(face)]
            q = np.roll(p, -1, axis=0)
            normals[n] = [np.sum((p[:, 1] - q[:, 1]) * (p[:, 2] + q[:, 2])),
                          np.sum((p[:, 2] - q[:, 2]) * (p[:, 0] + q[:, 0])),
                          np.sum((p[:, 0] - q[:, 0]) * (p[:, 1] + q[:, 1]))]
        return normals

    def vertex_normals(self):
        fn = self.face_normals()
        out = np.zeros_like(self.v)
        for n, face in enumerate(self.f):
            for i in face:
                out[i] += fn[n]
        length = np.linalg.norm(out, axis=1, keepdims=True)
        length[length < 1e-12] = 1.0
        return out / length

    def edges(self):
        pairs = set()
        for face in self.f:
            for a, b in zip(face, face[1:] + face[:1]):
                pairs.add((min(a, b), max(a, b)))
        return np.array(sorted(pairs), dtype=np.int64).reshape(-1, 2)

    def boundary_loops(self):
        """Ordered vertex loops along open edges, following face winding (the face lies to the left of each step)."""
        count = {}
        for face in self.f:
            for a, b in zip(face, face[1:] + face[:1]):
                count[(a, b)] = count.get((a, b), 0) + 1
        boundary = {}
        for (a, b) in count:
            if (b, a) not in count:
                boundary.setdefault(a, []).append(b)
        loops, used = [], set()
        for start in sorted(boundary):
            if start in used:
                continue
            loop, current = [start], start
            used.add(start)
            while True:
                nxt = [b for b in boundary.get(current, []) if b not in used or b == start]
                if not nxt:
                    break
                current = nxt[0]
                if current == start:
                    break
                loop.append(current)
                used.add(current)
            if len(loop) >= 3:
                loops.append(loop)
        return loops

    # --- operations ---------------------------------------------------------------------------------------------------
    def clip_plane(self, co, normal, region=None):
        """Remove everything on the positive side of the plane (normal . (p - co) > 0), cutting polygons exactly on it.

        ``region`` (callable on an (N, 3) array returning booleans) limits which vertices may be removed.
        """
        normal = np.asarray(normal, dtype=np.float64)
        normal = normal / np.linalg.norm(normal)
        d = (self.v - np.asarray(co, dtype=np.float64)) @ normal
        if region is not None:
            d = np.where(region(self.v), d, -1.0)
        return self.clip_field(d)

    def clip_field(self, d):
        """Remove the part of the mesh where the per-vertex field ``d`` is positive (linear iso-cut along edges)."""
        d = np.asarray(d, dtype=np.float64)
        new_v, new_attrs, cache = [], {k: [] for k in self.attrs}, {}
        base = len(self.v)

        def cut(a, b):
            key = (min(a, b), max(a, b))
            if key not in cache:
                lo, hi = key
                t = d[lo] / (d[lo] - d[hi])
                cache[key] = base + len(new_v)
                new_v.append(self.v[lo] + (self.v[hi] - self.v[lo]) * t)
                for k, a_ in self.attrs.items():
                    new_attrs[k].append(a_[lo] + (a_[hi] - a_[lo]) * t)
            return cache[key]

        faces = []
        for face in self.f:
            ds = [d[i] for i in face]
            if all(x <= 0 for x in ds):
                faces.append(face)
                continue
            if all(x > 0 for x in ds):
                continue
            poly = []
            for a, b in zip(face, face[1:] + face[:1]):
                da, db = d[a], d[b]
                if da <= 0:
                    poly.append(a)
                if (da <= 0) != (db <= 0):
                    poly.append(cut(a, b))
            if len(poly) >= 3:
                faces.append(tuple(poly))
        v = np.vstack([self.v, np.array(new_v).reshape(-1, 3)]) if new_v else self.v
        attrs = {k: (np.concatenate([self.attrs[k], np.array(new_attrs[k]).reshape((-1,) + self.attrs[k].shape[1:])])
                     if new_v else self.attrs[k]) for k in self.attrs}
        out = Mesh(v, [], **attrs)
        for face in faces:
            out.f.extend(split_polygon(face))
        return out.compact()

    def select(self, keep_vertex):
        """Keep polygons whose vertices all satisfy the boolean array ``keep_vertex``."""
        return Mesh(self.v, [f for f in self.f if all(keep_vertex[i] for i in f)], **self.attrs).compact()

    def relax(self, iterations, amount=0.5, fixed=None):
        """Laplacian smoothing. ``fixed`` (bool array) keeps vertices in place."""
        e = self.edges()
        v = self.v.copy()
        degree = np.bincount(e.ravel(), minlength=len(v)).astype(np.float64)
        degree[degree == 0] = 1.0
        for _ in range(iterations):
            total = np.zeros_like(v)
            np.add.at(total, e[:, 0], v[e[:, 1]])
            np.add.at(total, e[:, 1], v[e[:, 0]])
            target = total / degree[:, None]
            step = (target - v) * amount
            if fixed is not None:
                step[fixed] = 0.0
            v = v + step
        self.v = v
        return self

    def add_rim(self, depth, normals=None, loops=None, which=None):
        """Turn open edges inward by ``depth`` along the (inverse) vertex normal so hems and cuffs have thickness."""
        n = self.vertex_normals() if normals is None else normals
        loops = self.boundary_loops() if loops is None else loops
        if which is not None:
            loops = [lp for lp in loops if which(self.v[lp])]
        v, faces, attrs = [self.v], list(self.f), {k: [a] for k, a in self.attrs.items()}
        base = len(self.v)
        for loop in loops:
            inner = {}
            pts = []
            for i in loop:
                inner[i] = base + len(pts)
                pts.append(self.v[i] - n[i] * depth)
                for k, a in self.attrs.items():
                    attrs[k].append(a[i][None, ...] if a.ndim > 1 else np.array([a[i]]))
            v.append(np.array(pts).reshape(-1, 3))
            base += len(pts)
            for a, b in zip(loop, loop[1:] + loop[:1]):
                faces.append((b, a, inner[a], inner[b]))
        return Mesh(np.vstack(v), faces, **{k: np.concatenate(a) for k, a in attrs.items()})


def split_polygon(face):
    """Polygons with more than four corners become fans of triangles; quads and triangles are kept."""
    if len(face) <= 4:
        return [tuple(face)]
    return [(face[0], face[k], face[k + 1]) for k in range(1, len(face) - 1)]


# --- primitives -------------------------------------------------------------------------------------------------------
def loft(rings, closed=True, cap_start=False, cap_end=False):
    """Quads between consecutive rings (arrays of equal length). Winding follows ring order so normals face outward when
    rings run counter-clockwise seen from the loft's start toward its end."""
    rings = [np.asarray(r, dtype=np.float64) for r in rings]
    m = len(rings[0])
    v = np.vstack(rings)
    faces = []
    for r in range(len(rings) - 1):
        for i in range(m):
            j = (i + 1) % m
            if not closed and j == 0:
                continue
            faces.append((r * m + i, r * m + j, (r + 1) * m + j, (r + 1) * m + i))
    if cap_start:
        faces.append(tuple(reversed(range(m))))
    if cap_end:
        last = (len(rings) - 1) * m
        faces.append(tuple(last + i for i in range(m)))
    return Mesh(v, faces)


def ring(center, radii, count, axes=((1, 0, 0), (0, 1, 0)), phase=0.0):
    """Elliptical ring around ``center`` in the plane spanned by ``axes`` (counter-clockwise seen from axis1 x axis2)."""
    a, b = (np.asarray(x, dtype=np.float64) for x in axes)
    t = np.linspace(0, 2 * math.pi, count, endpoint=False) + phase
    return (np.asarray(center, dtype=np.float64)[None, :] + radii[0] * np.cos(t)[:, None] * a[None, :]
            + radii[1] * np.sin(t)[:, None] * b[None, :])


def uv_sphere(center, radii, rings=10, segments=16):
    c = np.asarray(center, dtype=np.float64)
    pts, faces = [c + np.array([0, 0, radii[2]])], []
    for r in range(1, rings):
        theta = math.pi * r / rings
        for s in range(segments):
            phi = 2 * math.pi * s / segments
            pts.append(c + np.array([radii[0] * math.sin(theta) * math.cos(phi), radii[1] * math.sin(theta) * math.sin(phi),
                                     radii[2] * math.cos(theta)]))
    pts.append(c - np.array([0, 0, radii[2]]))
    last = len(pts) - 1
    for s in range(segments):
        faces.append((0, 1 + (s + 1) % segments, 1 + s))
    for r in range(rings - 2):
        for s in range(segments):
            a = 1 + r * segments + s
            b = 1 + r * segments + (s + 1) % segments
            faces.append((a, b, b + segments, a + segments))
    base = 1 + (rings - 2) * segments
    for s in range(segments):
        faces.append((last, base + s, base + (s + 1) % segments))
    return Mesh(pts, faces)


def tube(path, radius, sides=8, cap=True):
    """Round tube along a polyline ``path`` (N,3); ``radius`` is a scalar or per-point array."""
    path = np.asarray(path, dtype=np.float64)
    radius = np.broadcast_to(np.asarray(radius, dtype=np.float64), (len(path),))
    rings = []
    up = np.array([0.0, 0.0, 1.0])
    for k, p in enumerate(path):
        t = path[min(k + 1, len(path) - 1)] - path[max(k - 1, 0)]
        t = t / (np.linalg.norm(t) + 1e-12)
        a = np.cross(t, up)
        if np.linalg.norm(a) < 1e-6:
            a = np.cross(t, np.array([1.0, 0, 0]))
        a = a / np.linalg.norm(a)
        b = np.cross(t, a)
        rings.append(ring(p, (radius[k], radius[k]), sides, (a, b)))
    return loft(rings, cap_start=cap, cap_end=cap)


# --- deterministic noise ----------------------------------------------------------------------------------------------
def _hash3(ix, iy, iz, seed):
    h = (ix * 374761393 + iy * 668265263 + iz * 2147483647 + seed * 1274126177) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    h = (h ^ (h >> 16)) & 0xFFFFFFFF
    return h.astype(np.float64) / 4294967295.0


def value_noise3(p, scale, seed=0):
    """Smooth value noise in [-1, 1] at points ``p`` (N,3)."""
    q = np.asarray(p, dtype=np.float64) / scale
    i = np.floor(q).astype(np.int64)
    f = q - i
    f = f * f * (3 - 2 * f)
    out = 0.0
    for dx in (0, 1):
        for dy in (0, 1):
            for dz in (0, 1):
                w = ((f[:, 0] if dx else 1 - f[:, 0]) * (f[:, 1] if dy else 1 - f[:, 1]) * (f[:, 2] if dz else 1 - f[:, 2]))
                out = out + w * _hash3(i[:, 0] + dx, i[:, 1] + dy, i[:, 2] + dz, seed)
    return out * 2 - 1


def fbm3(p, scale, octaves=3, seed=0):
    total, amp, norm = 0.0, 1.0, 0.0
    for o in range(octaves):
        total = total + amp * value_noise3(p, scale / (2 ** o), seed + o * 17)
        norm += amp
        amp *= 0.5
    return total / norm


def smoothstep(a, b, x):
    t = np.clip((np.asarray(x, dtype=np.float64) - a) / (b - a), 0.0, 1.0)
    return t * t * (3 - 2 * t)


# --- Blender bridge ---------------------------------------------------------------------------------------------------
def to_object(mesh, name, collection=None, smooth=True):
    data = bpy.data.meshes.new(name)
    data.from_pydata([tuple(p) for p in mesh.v], [], [list(f) for f in mesh.f])
    data.update()
    for poly in data.polygons:
        poly.use_smooth = smooth
    obj = bpy.data.objects.new(name, data)
    (collection or bpy.context.scene.collection).objects.link(obj)
    return obj


def from_object(obj, evaluated=False):
    """Read a Blender mesh object back as a triangulated-or-quad Mesh (object space)."""
    if evaluated:
        graph = bpy.context.evaluated_depsgraph_get()
        owner = obj.evaluated_get(graph)
        data = owner.to_mesh()
    else:
        owner, data = obj, obj.data
    mesh = Mesh([tuple(v.co) for v in data.vertices], [tuple(p.vertices) for p in data.polygons])
    if evaluated:
        owner.to_mesh_clear()
    return mesh


def decimate(mesh, target_triangles, name="tmp"):
    """Collapse-decimate ``mesh`` to about ``target_triangles`` triangles (geometry only; boundaries are kept)."""
    current = mesh.tri_count()
    if current <= target_triangles:
        return mesh.triangulated()
    obj = to_object(mesh, name)
    mod = obj.modifiers.new("dec", "DECIMATE")
    mod.decimate_type = "COLLAPSE"
    mod.ratio = max(0.02, min(1.0, target_triangles / current))
    mod.use_collapse_triangulate = True
    result = from_object(obj, evaluated=True)
    bpy.data.objects.remove(obj)
    return result
