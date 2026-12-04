"""Numpy mesh construction helpers for the Ashfield stadium (Blender 4.5, centimetres, world coordinates).

Every structure is built as a triangle soup in a ``Geo`` and converted to one Blender mesh object whose pivot is the
world origin.  Conventions shared with the Unreal import (ImportStadium.py):

* UV0 is a world-scale box projection in **metres** (one UV unit = 1 m), so tiling PBR sets are scaled per material
  instance by their real-world tile size.  Tube-like parts use cylindrical UVs, atlas parts supply explicit UVs.
* UV1 is the "macro" set: a plan projection of the mesh bounds into 0-1 (seats overwrite it with their pattern texel).
* Vertex colour: R = cavity/occlusion hint (1 open), G = dirt/grime, B = edge wear (1 on chamfers), A = per-part random
  tint variation.  The FBX is exported with linear colours so the Unreal material reads the raw values.
* Hard edges are made by vertex duplication and per-triangle smooth flags (FBX smoothing groups), because Unreal welds
  coincident positions and would otherwise round every box edge.
"""

import math

import numpy as np

try:  # Blender only
    import bpy
    import mathutils
    from mathutils import geometry as mgeo
except ImportError:  # pragma: no cover - lets the pure-numpy parts be imported for tests
    bpy = None


# --------------------------------------------------------------------------------------------------------------------
# small vector helpers
# --------------------------------------------------------------------------------------------------------------------

def vec(*v):
    return np.asarray(v, dtype=np.float64)


def unit(v):
    v = np.asarray(v, dtype=np.float64)
    n = np.linalg.norm(v, axis=-1, keepdims=True)
    return v / np.maximum(n, 1e-12)


def rot_z(points, yaw, pivot=(0.0, 0.0)):
    """Rotate (..., 3) points about the vertical axis through *pivot* by *yaw* radians."""
    c, s = math.cos(yaw), math.sin(yaw)
    p = np.array(points, dtype=np.float64, copy=True)
    x, y = p[..., 0] - pivot[0], p[..., 1] - pivot[1]
    p[..., 0] = x * c - y * s + pivot[0]
    p[..., 1] = x * s + y * c + pivot[1]
    return p


def perpendicular_frame(direction, up_hint=(0.0, 0.0, 1.0)):
    """Return (side, up) unit vectors orthogonal to *direction* (N,3), with *up* as close to up_hint as possible."""
    d = unit(direction)
    hint = np.broadcast_to(np.asarray(up_hint, dtype=np.float64), d.shape).copy()
    parallel = np.abs(np.einsum("ij,ij->i", d, hint)) > 0.98
    if parallel.any():
        hint[parallel] = np.array([1.0, 0.0, 0.0])
    side = unit(np.cross(hint, d))
    up = unit(np.cross(d, side))
    return side, up


def fix_winding(P, T, centres):
    """Flip triangles whose normal points toward *centres* (per-triangle (M,3) interior points) so convex solids face out."""
    a, b, c = P[T[:, 0]], P[T[:, 1]], P[T[:, 2]]
    n = np.cross(b - a, c - a)
    centroid = (a + b + c) / 3.0
    flip = np.einsum("ij,ij->i", n, centroid - centres) < 0
    T = T.copy()
    T[flip, 1], T[flip, 2] = T[flip, 2].copy(), T[flip, 1].copy()
    return T


def box_uv(P, T, scale=0.01):
    """World-scale box projection UVs (metres); each vertex takes the projection of a triangle that uses it."""
    a, b, c = P[T[:, 0]], P[T[:, 1]], P[T[:, 2]]
    n = np.abs(np.cross(b - a, c - a))
    axis = np.argmax(n, axis=1)
    uv = np.zeros((len(P), 2), dtype=np.float64)
    for k in range(3):
        idx = T[:, k]
        p = P[idx]
        u = np.where(axis == 0, p[:, 1], p[:, 0])
        v = np.where(axis == 2, p[:, 1], p[:, 2])
        uv[idx, 0] = u * scale
        uv[idx, 1] = v * scale
    return uv


# --------------------------------------------------------------------------------------------------------------------
# the mesh container
# --------------------------------------------------------------------------------------------------------------------

class Geo:
    """Triangle-soup mesh with per-vertex UV0/UV1/colour and per-triangle material slot and smoothing."""

    def __init__(self, name, seed=1):
        self.name = name
        self.rng = np.random.default_rng(seed)
        self.slots = []
        self._P, self._T, self._M, self._S = [], [], [], []
        self._UV0, self._UV1, self._C = [], [], []
        self.count = 0

    # -- materials ---------------------------------------------------------------------------------------------------
    def slot(self, name):
        if name not in self.slots:
            self.slots.append(name)
        return self.slots.index(name)

    # -- adding geometry ---------------------------------------------------------------------------------------------
    def add(self, P, T, mat, smooth=False, uv0=None, uv1=None, ao=1.0, dirt="auto", wear=0.0, var=None, dirt_scale=1.0):
        P = np.asarray(P, dtype=np.float64)
        T = np.asarray(T, dtype=np.int64)
        if len(T) == 0:
            return
        n, m = len(P), len(T)
        if uv0 is None:
            uv0 = box_uv(P, T)
        if isinstance(dirt, str):  # height-driven splash-back grime, dirtier near the ground
            dirt = dirt_scale * 0.7 * np.clip(1.0 - P[:, 2] / 140.0, 0.0, 1.0) ** 1.7
        if var is None:
            var = self.rng.random()
        colour = np.empty((n, 4), dtype=np.float32)
        colour[:, 0] = ao
        colour[:, 1] = dirt
        colour[:, 2] = wear
        colour[:, 3] = var
        self._P.append(P.astype(np.float32))
        self._T.append((T + self.count).astype(np.int32))
        if isinstance(mat, str):
            mat_index = np.full(m, self.slot(mat), dtype=np.int32)
        elif np.ndim(mat) == 0:
            mat_index = np.full(m, int(mat), dtype=np.int32)
        else:
            mat_index = np.asarray(mat, dtype=np.int32)
        self._M.append(mat_index)
        self._S.append(np.broadcast_to(np.asarray(smooth, dtype=bool), (m,)).copy())
        self._UV0.append(np.asarray(uv0, dtype=np.float32))
        self._UV1.append(np.full((n, 2), np.nan, dtype=np.float32) if uv1 is None else np.asarray(uv1, dtype=np.float32))
        self._C.append(np.clip(colour, 0.0, 1.0))
        self.count += n

    @property
    def triangles(self):
        return int(sum(len(t) for t in self._T)) - getattr(self, "dropped", 0)

    def bounds(self):
        P = np.concatenate(self._P)
        return P.min(axis=0), P.max(axis=0)

    def finalize(self):
        P = np.concatenate(self._P)
        UV1 = np.concatenate(self._UV1)
        lo, hi = P.min(axis=0), P.max(axis=0)
        missing = np.isnan(UV1[:, 0])
        UV1[missing, 0] = (P[missing, 0] - lo[0]) / max(hi[0] - lo[0], 1e-6)
        UV1[missing, 1] = (P[missing, 1] - lo[1]) / max(hi[1] - lo[1], 1e-6)
        T = np.concatenate(self._T)
        M, S = np.concatenate(self._M), np.concatenate(self._S)
        UV0 = np.concatenate(self._UV0)
        # drop degenerate triangles (zero area in space or in UV0): they give Unreal zero tangents
        a, b, c = P[T[:, 0]].astype(np.float64), P[T[:, 1]].astype(np.float64), P[T[:, 2]].astype(np.float64)
        area = 0.5 * np.linalg.norm(np.cross(b - a, c - a), axis=1)
        ua, ub, uc = UV0[T[:, 0]].astype(np.float64), UV0[T[:, 1]].astype(np.float64), UV0[T[:, 2]].astype(np.float64)
        uv_area = 0.5 * np.abs((ub[:, 0] - ua[:, 0]) * (uc[:, 1] - ua[:, 1]) - (uc[:, 0] - ua[:, 0]) * (ub[:, 1] - ua[:, 1]))
        keep = (area > 1e-5) & (uv_area > 1e-9)
        self.dropped = int((~keep).sum())
        if self.dropped:
            print(f"{self.name}: dropped {self.dropped} degenerate triangles")
            T, M, S = T[keep], M[keep], S[keep]
        return dict(P=P, T=T, M=M, S=S, UV0=UV0, UV1=UV1, C=np.concatenate(self._C), slots=list(self.slots))

    # -- primitives --------------------------------------------------------------------------------------------------
    def boxes(self, centers, sizes, mat, yaw=0.0, chamfer=0.6, **kw):
        """Axis-aligned (optionally yawed) boxes; *centers* (N,3) or (3,), *sizes* (N,3) or (3,)."""
        centers = np.atleast_2d(np.asarray(centers, dtype=np.float64))
        sizes = np.broadcast_to(np.atleast_2d(np.asarray(sizes, dtype=np.float64)), centers.shape)
        yaws = np.broadcast_to(np.asarray(yaw, dtype=np.float64), (len(centers),))
        P, T, wear = _box_arrays(centers, sizes, yaws, chamfer)
        kw.setdefault("wear", wear)
        self.add(P, T, mat, **kw)

    def slab(self, x0, x1, y0, y1, z0, z1, mat, chamfer=0.6, **kw):
        c = vec((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2)
        s = vec(abs(x1 - x0), abs(y1 - y0), abs(z1 - z0))
        self.boxes(c, s, mat, chamfer=chamfer, **kw)

    def beams(self, p0, p1, w, h, mat, up=(0.0, 0.0, 1.0), **kw):
        """Rectangular-section beams between point arrays p0 -> p1 (N,3); w across the side vector, h along up."""
        p0 = np.atleast_2d(np.asarray(p0, dtype=np.float64))
        p1 = np.atleast_2d(np.asarray(p1, dtype=np.float64))
        N = len(p0)
        w = np.broadcast_to(np.asarray(w, dtype=np.float64), (N,))
        h = np.broadcast_to(np.asarray(h, dtype=np.float64), (N,))
        P, T, uv0 = _beam_arrays(p0, p1, w, h, up, self.rng)
        kw.setdefault("wear", 0.0)
        self.add(P, T, mat, uv0=uv0, **kw)

    def tubes(self, p0, p1, radius, mat, sides=10, caps=True, **kw):
        p0 = np.atleast_2d(np.asarray(p0, dtype=np.float64))
        p1 = np.atleast_2d(np.asarray(p1, dtype=np.float64))
        N = len(p0)
        radius = np.broadcast_to(np.asarray(radius, dtype=np.float64), (N,))
        P, T, uv0, smooth = _tube_arrays(p0, p1, radius, sides, caps)
        self.add(P, T, mat, uv0=uv0, smooth=smooth, **kw)

    def quad(self, a, b, c, d, mat, uv0=None, **kw):
        P = np.array([a, b, c, d], dtype=np.float64)
        T = np.array([[0, 1, 2], [0, 2, 3]])
        self.add(P, T, mat, uv0=uv0, **kw)

    def polygon(self, poly3d, mat, **kw):
        """A single flat polygon (n,3), triangulated (planar, any winding fixed to the given order)."""
        poly3d = np.asarray(poly3d, dtype=np.float64)
        T = triangulate_planar(poly3d)
        self.add(poly3d, T, mat, **kw)

    def extrude(self, poly2d, origin, ex, ey, direction, length, mat, cap_mat=None, edge_wear=None, **kw):
        """Extrude a closed 2D polygon (n,2) drawn in the plane (origin, ex, ey) along *direction* by *length*.

        *mat* may be a callable taking the 2D edge vector and returning a slot name (e.g. tread vs riser).
        """
        poly2d = np.asarray(poly2d, dtype=np.float64)
        ex, ey = unit(ex), unit(ey)
        d = unit(direction) * length
        base = np.asarray(origin, dtype=np.float64) + poly2d[:, :1] * ex + poly2d[:, 1:2] * ey
        P, T = _extrude_arrays(base, d, ex, ey, poly2d)
        n = len(poly2d)
        if callable(mat):
            edges = np.roll(poly2d, -1, axis=0) - poly2d
            names = [mat(e) for e in edges]
            slots = np.array([self.slot(nm) for nm in names for _ in range(2)] +
                             [self.slot(cap_mat or names[0])] * (len(T) - 2 * n), dtype=np.int32)
        else:
            slots = np.full(len(T), self.slot(mat), dtype=np.int32)
            if cap_mat:
                slots[2 * n:] = self.slot(cap_mat)
        if edge_wear is not None:
            wear = np.zeros(len(P), dtype=np.float32)
            wear[:4 * n] = np.repeat(np.asarray(edge_wear, dtype=np.float32), 4)
            kw["wear"] = wear
        self.add(P, T, slots, **kw)

    def instances(self, P, T, UV0, smooth, tri_mat, offsets, yaw=0.0, uv1=None, var=None, ao=1.0, dirt=0.0, wear=None):
        """Place copies of one template (P (V,3), T (M,3), UV0 (V,2)) at *offsets* (N,3).

        *tri_mat* is a list of slot names per template triangle; *uv1* (N,2) gives each copy a constant macro UV.
        """
        offsets = np.atleast_2d(np.asarray(offsets, dtype=np.float64))
        N, V, M = len(offsets), len(P), len(T)
        yaws = np.broadcast_to(np.asarray(yaw, dtype=np.float64), (N,))
        local = np.broadcast_to(P[None], (N, V, 3)).copy()
        if np.any(yaws != 0):
            cs, sn = np.cos(yaws)[:, None], np.sin(yaws)[:, None]
            x, y = local[..., 0].copy(), local[..., 1].copy()
            local[..., 0] = x * cs - y * sn
            local[..., 1] = x * sn + y * cs
        PP = (local + offsets[:, None, :]).reshape(-1, 3)
        TT = (np.asarray(T)[None] + (np.arange(N) * V)[:, None, None]).reshape(-1, 3)
        slots = np.tile(np.array([self.slot(nm) for nm in tri_mat], dtype=np.int32), N)
        UVs = np.tile(np.asarray(UV0, dtype=np.float32), (N, 1))
        c = np.empty((N, V, 4), dtype=np.float32)
        c[..., 0] = ao
        c[..., 1] = dirt
        c[..., 2] = 0.0 if wear is None else wear[None, :]
        c[..., 3] = (self.rng.random(N) if var is None else np.asarray(var))[:, None]
        self._P.append(PP.astype(np.float32))
        self._T.append((TT + self.count).astype(np.int32))
        self._M.append(slots)
        self._S.append(np.tile(np.asarray(smooth, dtype=bool), N))
        self._UV0.append(UVs)
        self._UV1.append(np.full((N * V, 2), np.nan, dtype=np.float32) if uv1 is None
                         else np.repeat(np.asarray(uv1, dtype=np.float32), V, axis=0))
        self._C.append(np.clip(c.reshape(-1, 4), 0, 1))
        self.count += N * V

    def lathe(self, profile_rz, center, mat, sides=16, smooth=True, **kw):
        """Surface of revolution about the vertical axis through *center*; profile is a list of (radius, z)."""
        prof = np.asarray(profile_rz, dtype=np.float64)
        n = len(prof)
        ang = np.linspace(0, 2 * math.pi, sides, endpoint=False)
        P = np.empty((n * sides, 3))
        for i, (r, z) in enumerate(prof):
            P[i * sides:(i + 1) * sides, 0] = center[0] + r * np.cos(ang)
            P[i * sides:(i + 1) * sides, 1] = center[1] + r * np.sin(ang)
            P[i * sides:(i + 1) * sides, 2] = center[2] + z
        T = []
        for i in range(n - 1):
            for k in range(sides):
                a, b = i * sides + k, i * sides + (k + 1) % sides
                c, d = (i + 1) * sides + (k + 1) % sides, (i + 1) * sides + k
                T += [[a, b, c], [a, c, d]]
        T = np.array(T)
        centroid_z = P[T].mean(axis=1)[:, 2]
        axis_points = np.stack([np.full(len(T), center[0]), np.full(len(T), center[1]), centroid_z], axis=1)
        T = fix_winding(P, T, axis_points)  # outward = away from the axis
        radius = np.repeat(prof[:, 0], sides)
        u = np.tile(np.linspace(0, 1, sides, endpoint=False), n) * 2 * math.pi * radius * 0.01
        v = np.repeat(np.cumsum(np.r_[0, np.hypot(np.diff(prof[:, 0]), np.diff(prof[:, 1]))]) * 0.01, sides)
        self.add(P, T, mat, uv0=np.stack([u, v], axis=1), smooth=smooth, **kw)

    def grid(self, X, Y, Z, mat, flip=False, smooth=True, uv0=None, **kw):
        """Triangulated grid surface from (nu, nv) coordinate arrays; winding follows increasing u then v."""
        nu, nv = X.shape
        P = np.stack([X, Y, Z], axis=-1).reshape(-1, 3)
        idx = np.arange(nu * nv).reshape(nu, nv)
        a, b, c, d = idx[:-1, :-1].ravel(), idx[1:, :-1].ravel(), idx[1:, 1:].ravel(), idx[:-1, 1:].ravel()
        T = np.concatenate([np.stack([a, b, c], 1), np.stack([a, c, d], 1)])
        if flip:
            T = T[:, ::-1]
        self.add(P, T, mat, uv0=uv0, smooth=smooth, **kw)

    def merge_arrays(self, P, T, mat, **kw):
        self.add(P, T, mat, **kw)


# --------------------------------------------------------------------------------------------------------------------
# array builders
# --------------------------------------------------------------------------------------------------------------------

def _make_box_templates():
    axes = (0, 1, 2)
    # plain box: 6 faces x 4 vertices (sign per axis)
    plain_spec, plain_tris = [], []
    for a in axes:
        for s in (-1, 1):
            b, c = [x for x in axes if x != a]
            corners = [(-1, -1), (1, -1), (1, 1), (-1, 1)]
            base = len(plain_spec)
            for sb, sc in corners:
                v = [0, 0, 0]
                v[a], v[b], v[c] = s, sb, sc
                plain_spec.append(v)
            plain_tris += [[base, base + 1, base + 2], [base, base + 2, base + 3]]
    plain_spec = np.array(plain_spec, dtype=np.float64)
    plain_tris = np.array(plain_tris)
    plain_tris = fix_winding(plain_spec, plain_tris, np.zeros((len(plain_tris), 3)))

    # chamfered box: vertices defined as (sign, shrink) per axis
    spec, kind, tris = [], [], []

    def add_vertices(items, k):
        base = len(spec)
        for it in items:
            spec.append(it)
            kind.append(k)
        return base

    for a in axes:  # faces
        for s in (-1, 1):
            b, c = [x for x in axes if x != a]
            items = []
            for sb, sc in [(-1, -1), (1, -1), (1, 1), (-1, 1)]:
                v = [(0, 0)] * 3
                v[a], v[b], v[c] = (s, 0), (sb, 1), (sc, 1)
                items.append(v)
            base = add_vertices(items, 0)
            tris += [[base, base + 1, base + 2], [base, base + 2, base + 3]]
    for e in axes:  # edge strips
        a, b = [x for x in axes if x != e]
        for sa in (-1, 1):
            for sb in (-1, 1):
                items = []
                for se, p in [(-1, 1), (1, 1), (1, 2), (-1, 2)]:
                    v = [(0, 0)] * 3
                    v[e] = (se, 1)
                    v[a], v[b] = ((sa, 0), (sb, 1)) if p == 1 else ((sa, 1), (sb, 0))
                    items.append(v)
                base = add_vertices(items, 1)
                tris += [[base, base + 1, base + 2], [base, base + 2, base + 3]]
    for sx in (-1, 1):  # corner triangles
        for sy in (-1, 1):
            for sz in (-1, 1):
                items = [[(sx, 0), (sy, 1), (sz, 1)], [(sx, 1), (sy, 0), (sz, 1)], [(sx, 1), (sy, 1), (sz, 0)]]
                base = add_vertices(items, 2)
                tris += [[base, base + 1, base + 2]]
    spec = np.array(spec, dtype=np.float64)  # (V, 3, 2)
    sign, shrink = spec[..., 0], spec[..., 1]
    tris = np.array(tris)
    reference = sign * (1.0 - shrink * 0.3)
    tris = fix_winding(reference, tris, np.zeros((len(tris), 3)))
    return plain_spec, plain_tris, sign, shrink, np.array(kind), tris


_PLAIN_SPEC, _PLAIN_TRIS, _CH_SIGN, _CH_SHRINK, _CH_KIND, _CH_TRIS = _make_box_templates()


def _box_arrays(centers, sizes, yaws, chamfer):
    N = len(centers)
    half = sizes / 2.0
    if chamfer and chamfer > 0:
        c = np.minimum(chamfer, 0.45 * half.min(axis=1))
        local = _CH_SIGN[None] * (half[:, None, :] - _CH_SHRINK[None] * c[:, None, None])
        tri_t, nv = _CH_TRIS, len(_CH_SIGN)
        wear = np.tile((_CH_KIND > 0).astype(np.float32), N)
    else:
        local = _PLAIN_SPEC[None] * half[:, None, :]
        tri_t, nv = _PLAIN_TRIS, len(_PLAIN_SPEC)
        wear = np.zeros(N * nv, dtype=np.float32)
    if np.any(yaws != 0):
        cs, sn = np.cos(yaws)[:, None], np.sin(yaws)[:, None]
        x, y = local[..., 0].copy(), local[..., 1].copy()
        local[..., 0] = x * cs - y * sn
        local[..., 1] = x * sn + y * cs
    P = (local + centers[:, None, :]).reshape(-1, 3)
    T = (tri_t[None] + (np.arange(N) * nv)[:, None, None]).reshape(-1, 3)
    return P, T, wear


def _beam_arrays(p0, p1, w, h, up, rng):
    N = len(p0)
    d = p1 - p0
    length = np.linalg.norm(d, axis=1)
    side, upv = perpendicular_frame(d, up)
    hw, hh = (w / 2)[:, None, None], (h / 2)[:, None, None]
    # corner order around the section: (-,-), (+,-), (+,+), (-,+)
    sx = np.array([-1, 1, 1, -1], dtype=np.float64)[None, :, None]
    sy = np.array([-1, -1, 1, 1], dtype=np.float64)[None, :, None]
    ring = sx * hw * side[:, None, :] + sy * hh * upv[:, None, :]  # (N,4,3)
    a, b = p0[:, None, :] + ring, p1[:, None, :] + ring
    P, T, UV = [], [], []
    base = 0
    perim = np.stack([w, h, w, h], axis=1) * 0.01
    offset = rng.random(N) * 3.0
    cum = np.concatenate([np.zeros((N, 1)), np.cumsum(perim, axis=1)], axis=1)
    for k in range(4):
        k2 = (k + 1) % 4
        quad = np.stack([a[:, k], a[:, k2], b[:, k2], b[:, k]], axis=1)  # (N,4,3)
        P.append(quad.reshape(-1, 3))
        v0 = (cum[:, k] + offset)[:, None]
        v1 = (cum[:, k + 1] + offset)[:, None]
        L = (length * 0.01)[:, None]
        uv = np.stack([np.concatenate([np.zeros((N, 1)), np.zeros((N, 1)), L, L], 1),
                       np.concatenate([v0, v1, v1, v0], 1)], axis=-1)  # (N,4,2)
        UV.append(uv.reshape(-1, 2))
    for end, ringpts in ((0, a), (1, b)):
        quad = ringpts if end == 1 else ringpts[:, ::-1]
        P.append(quad.reshape(-1, 3))
        u = ((sx[:, :, 0] * hw[:, :, 0]) * 0.01 + 0.5)
        v = ((sy[:, :, 0] * hh[:, :, 0]) * 0.01 + 0.5)
        uv = np.stack([np.broadcast_to(u, (N, 4)), np.broadcast_to(v, (N, 4))], axis=-1)
        UV.append((uv if end == 1 else uv[:, ::-1]).reshape(-1, 2))
    # P layout: 6 groups of (N,4); interleave per beam
    P = np.concatenate([p.reshape(N, 4, 3) for p in P], axis=1).reshape(-1, 3)  # per beam: 24 verts
    UV = np.concatenate([u.reshape(N, 4, 2) for u in UV], axis=1).reshape(-1, 2)
    tri_local = np.array([[g * 4, g * 4 + 1, g * 4 + 2] for g in range(6)] + [[g * 4, g * 4 + 2, g * 4 + 3] for g in range(6)])
    T = (tri_local[None] + (np.arange(N) * 24)[:, None, None]).reshape(-1, 3)
    centres = np.repeat((p0 + p1) / 2.0, len(tri_local), axis=0)
    T = fix_winding(P, T, centres)
    return P, T, UV


def _tube_arrays(p0, p1, radius, sides, caps):
    N = len(p0)
    d = p1 - p0
    length = np.linalg.norm(d, axis=1)
    side, upv = perpendicular_frame(d)
    ang = np.linspace(0, 2 * math.pi, sides, endpoint=False)
    ring = (np.cos(ang)[None, :, None] * side[:, None, :] + np.sin(ang)[None, :, None] * upv[:, None, :]) * radius[:, None, None]
    a, b = p0[:, None, :] + ring, p1[:, None, :] + ring  # (N,sides,3)
    per = 2 * sides + (2 * (sides + 1) if caps else 0)
    Pn = np.empty((N, per, 3))
    UVn = np.empty((N, per, 2))
    Pn[:, :sides], Pn[:, sides:2 * sides] = a, b
    circ = (2 * math.pi * radius * 0.01)[:, None]
    u = (np.linspace(0, 1, sides, endpoint=False)[None, :] * circ)
    UVn[:, :sides, 0], UVn[:, sides:2 * sides, 0] = u, u
    UVn[:, :sides, 1], UVn[:, sides:2 * sides, 1] = 0.0, (length * 0.01)[:, None]
    tris, smooth = [], []
    for k in range(sides):
        k2 = (k + 1) % sides
        tris += [[k, k2, sides + k2], [k, sides + k2, sides + k]]
        smooth += [True, True]
    if caps:
        base = 2 * sides
        for end, pts, centre in ((0, a, p0), (1, b, p1)):
            Pn[:, base:base + sides] = pts
            Pn[:, base + sides] = centre
            UVn[:, base:base + sides, 0] = (np.cos(ang)[None, :] * radius[:, None]) * 0.01
            UVn[:, base:base + sides, 1] = (np.sin(ang)[None, :] * radius[:, None]) * 0.01
            UVn[:, base + sides] = 0.0
            for k in range(sides):
                tris.append([base + k, base + (k + 1) % sides, base + sides])
                smooth.append(False)
            base += sides + 1
    tris = np.array(tris)
    smooth = np.array(smooth)
    P = Pn.reshape(-1, 3)
    UV = UVn.reshape(-1, 2)
    T = (tris[None] + (np.arange(N) * per)[:, None, None]).reshape(-1, 3)
    centres = np.repeat((p0 + p1) / 2.0, len(tris), axis=0)
    T = fix_winding(P, T, centres)
    return P, T, UV, np.tile(smooth, N)


def triangulate_planar(poly3d):
    """Triangulate a planar polygon given as (n,3); returns (m,3) indices (keeps the input winding direction)."""
    poly3d = np.asarray(poly3d, dtype=np.float64)
    n = np.zeros(3)
    for i in range(len(poly3d)):  # Newell normal
        a, b = poly3d[i], poly3d[(i + 1) % len(poly3d)]
        n += np.array([(a[1] - b[1]) * (a[2] + b[2]), (a[2] - b[2]) * (a[0] + b[0]), (a[0] - b[0]) * (a[1] + b[1])])
    n = unit(n)
    ex, ey = perpendicular_frame(n[None], (0, 0, 1))
    ex, ey = ey[0], np.cross(n, ey[0])
    flat = [mathutils.Vector((float(p @ ex), float(p @ ey), 0.0)) for p in poly3d]
    tris = mgeo.tessellate_polygon([flat])
    out = []
    for t in tris:
        a, b, c = poly3d[t[0]], poly3d[t[1]], poly3d[t[2]]
        if np.dot(np.cross(b - a, c - a), n) < 0:
            t = (t[0], t[2], t[1])
        out.append(t)
    return np.array(out, dtype=np.int64)


def orient_to(P, T, want):
    """Flip triangles so their geometric normal agrees with the per-triangle desired direction *want* (M,3)."""
    a, b, c = P[T[:, 0]], P[T[:, 1]], P[T[:, 2]]
    n = np.cross(b - a, c - a)
    flip = np.einsum("ij,ij->i", n, want) < 0
    T = T.copy()
    T[flip, 1], T[flip, 2] = T[flip, 2].copy(), T[flip, 1].copy()
    return T


def _extrude_arrays(base, d, ex, ey, poly2d):
    """Prism from a closed polygon (any winding): flat side quads plus triangulated caps, normals outward."""
    n = len(base)
    normal = np.cross(ex, ey)
    area = 0.5 * np.sum(poly2d[:, 0] * np.roll(poly2d[:, 1], -1) - np.roll(poly2d[:, 0], -1) * poly2d[:, 1])
    handed = 1.0 if area > 0 else -1.0
    P, T, want = [], [], []
    dhat = d / max(np.linalg.norm(d), 1e-9)
    for i in range(n):
        j = (i + 1) % n
        k = len(P)
        P.extend([base[i], base[j], base[j] + d, base[i] + d])
        T += [[k, k + 1, k + 2], [k, k + 2, k + 3]]
        outward = handed * np.cross(base[j] - base[i], normal)  # outward for a CCW polygon is edge x normal
        want += [outward, outward]
    flat = [mathutils.Vector((float(p[0]), float(p[1]), 0.0)) for p in poly2d]
    cap = np.array(mgeo.tessellate_polygon([flat]), dtype=np.int64)
    k0 = len(P)
    P.extend(base)
    T += (cap + k0).tolist()
    want += [-dhat] * len(cap)
    k1 = len(P)
    P.extend(base + d)
    T += (cap + k1).tolist()
    want += [dhat] * len(cap)
    P = np.array(P)
    T = orient_to(P, np.array(T), np.array(want))
    return P, T


# --------------------------------------------------------------------------------------------------------------------
# Blender conversion
# --------------------------------------------------------------------------------------------------------------------

def to_object(geo, collection, materials=None, location=(0.0, 0.0, 0.0)):
    """Create (and link) the Blender mesh object for *geo*; *materials* maps slot name -> bpy material."""
    data = geo.finalize()
    P, T = data["P"], data["T"]
    nv, nt = len(P), len(T)
    mesh = bpy.data.meshes.new(geo.name)
    mesh.vertices.add(nv)
    mesh.vertices.foreach_set("co", P.ravel())
    mesh.loops.add(nt * 3)
    mesh.loops.foreach_set("vertex_index", T.ravel())
    mesh.polygons.add(nt)
    mesh.polygons.foreach_set("loop_start", (np.arange(nt, dtype=np.int32) * 3))
    mesh.polygons.foreach_set("material_index", data["M"])
    mesh.polygons.foreach_set("use_smooth", data["S"])
    mesh.update(calc_edges=True)
    uv_layer = mesh.uv_layers.new(name="UVMap")
    uv_layer.data.foreach_set("uv", data["UV0"][T].reshape(-1))
    uv_layer1 = mesh.uv_layers.new(name="UVMacro")
    uv_layer1.data.foreach_set("uv", data["UV1"][T].reshape(-1))
    colour = mesh.color_attributes.new(name="Col", type="FLOAT_COLOR", domain="CORNER")
    colour.data.foreach_set("color", data["C"][T].reshape(-1))
    mesh.color_attributes.active_color = colour
    mesh.color_attributes.render_color_index = list(mesh.color_attributes).index(colour)
    for slot in data["slots"]:
        mesh.materials.append(materials[slot] if materials and slot in materials else None)
    obj = bpy.data.objects.new(geo.name, mesh)
    obj.location = location
    collection.objects.link(obj)
    return obj


def text_arrays(text, size_cm, depth_cm=3.0, embolden_cm=0.0, align="CENTER", font=None):
    """Return (P, T, smooth) for extruded lettering lying in the XZ plane facing -Y; origin at the text centre.

    Uses a temporary Blender text object (default bundled sans).  Letters read correctly when viewed from -Y.
    """
    curve = bpy.data.curves.new("tmp_text", "FONT")
    curve.body = text
    curve.size = size_cm
    curve.extrude = depth_cm / 2.0
    curve.offset = embolden_cm
    curve.align_x = align
    curve.align_y = "CENTER"
    curve.resolution_u = 3
    if font:
        curve.font = font
    obj = bpy.data.objects.new("tmp_text", curve)
    bpy.context.scene.collection.objects.link(obj)
    obj.rotation_euler = (math.pi / 2, 0, 0)  # lay the text into the XZ plane, front toward -Y
    bpy.context.view_layer.update()
    depsgraph = bpy.context.evaluated_depsgraph_get()
    evaluated = obj.evaluated_get(depsgraph)
    mesh = evaluated.to_mesh()
    mesh.calc_loop_triangles()
    P = np.empty(len(mesh.vertices) * 3, dtype=np.float64)
    mesh.vertices.foreach_get("co", P)
    P = P.reshape(-1, 3)
    # object rotation is baked via matrix_world
    M = np.array(obj.matrix_world)
    P = P @ M[:3, :3].T
    T = np.empty(len(mesh.loop_triangles) * 3, dtype=np.int64)
    mesh.loop_triangles.foreach_get("vertices", T)
    T = T.reshape(-1, 3)
    evaluated.to_mesh_clear()
    bpy.data.objects.remove(obj)
    bpy.data.curves.remove(curve)
    return P, T
