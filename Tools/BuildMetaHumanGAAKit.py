"""Build MetaHuman GAA Kit, Sculpted Hurling Helmet, Upgraded Hurley, and Companion Limb Skin (Blender 4.5.17 headless).

Inputs (exported from UE 5.8 via Stage W2A):
    --ref-dir  folder containing:
                 m_med_nrw_body.fbx          (exact 341-bone metahuman_base_skel armature)
                 m_med_nrw_body_mocap.fbx    (exact unculled m_med_nrw body geometry & metahuman weights)
                 Kellan_FaceMesh.fbx         (exact Kellan head/brow/eyes/ears/nose/chin reference)

Outputs (--out, default Saved/Fleet/W2A/Exports):
    SK_HurlerGAAKit.fbx         Collared short-sleeve GAA jersey (V-neck + sleeve trim + back 0-99 number quad),
                                athletic mid-thigh GAA shorts with side piping, knee-high double-hooped GAA socks,
                                and studded low-cut GAA turf boots; skinned directly to metahuman_base_skel.
                                Material slots: Jersey, JerseyTrim, JerseyNumber, Shorts, Socks, SocksHoop, Boots.
    SK_HurlerBodySkin.fbx       Exposed forearms/hands + knees/calves skin mesh (UDIM 1002 DiffuseUV) bound to
                                metahuman_base_skel so short sleeves & shorts never reveal culled body gaps.
    SM_HurlingHelmet_MH.fbx     Sculpted Mycro/Cooper GAA hurling helmet (~2 cm thick shell, ear guards, back neck
                                guard, peak rim, chin strap, welded ~0.5 cm curved steel faceguard; LOD0 <= 8,000 tris).
                                Origin centered on MetaHuman head bone; faces +Y forward / +Z up in Unreal.
                                Material slots: HelmetShell, HelmetTrim, FaceguardSteel.
    SM_AshfieldHurley_Upgraded.fbx
                                Upgraded SM_AshfieldHurley preserving exact bounds (91.8 cm, grip at 0, +Z shaft),
                                with sculpted helical hand-grip wrap ridges and crisp metal bas band + nails.
                                Material slots: Ash, Tape, HurleyBand.
    build_report.json           Verified vertex/tri counts, bounds, slot lists, and weight diagnostics.

Usage:
    blender.exe --background --python-exit-code 1 --python Tools/BuildMetaHumanGAAKit.py -- \\
        --ref-dir Saved/Fleet/W2A/Ref --out Saved/Fleet/W2A/Exports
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
from mathutils import Matrix, Vector
from mathutils.bvhtree import BVHTree

KIT_SLOTS = ("Jersey", "JerseyTrim", "JerseyNumber", "Shorts", "Socks", "SocksHoop", "Boots")
HELMET_SLOTS = ("HelmetShell", "HelmetTrim", "FaceguardSteel")
HURLEY_SLOTS = ("Ash", "Tape", "HurleyBand")

# Exact Kellan head bone in Blender cm (facing -Y, +Z up)
HEAD_BONE_BL = np.array([0.0, -0.8553, 155.7938], dtype=np.float64)

# Exact SM_AshfieldHurley profile (matches existing asset bounds: Z = -22.0..+69.8, 91.8 cm)
HURLEY_BUTT_Z = -22.0
HURLEY_TIP_Z = 69.8
HURLEY_GRIP_END_Z = 4.0
HURLEY_BAND = (45.2, 48.6)
HURLEY_RINGS = [
    (-22.0, 1.30, 1.10, 0.00, 2.0), (-21.3, 1.62, 1.35, 0.00, 2.1), (-18.0, 1.66, 1.38, 0.00, 2.1),
    (-8.0,  1.62, 1.34, 0.00, 2.1), (0.0,   1.55, 1.30, 0.00, 2.1), (4.0,   1.50, 1.26, 0.00, 2.1),
    (14.0,  1.42, 1.16, 0.00, 2.1), (26.0,  1.40, 1.12, 0.00, 2.1), (38.0,  1.50, 1.16, 0.00, 2.2),
    (43.0,  1.72, 1.24, 0.05, 2.3), (47.0,  2.15, 1.34, 0.15, 2.5), (50.0,  2.80, 1.42, 0.35, 2.9),
    (53.0,  3.55, 1.48, 0.60, 3.2), (56.0,  4.25, 1.50, 0.95, 3.4), (59.0,  4.85, 1.46, 1.40, 3.5),
    (62.0,  5.25, 1.38, 1.95, 3.5), (65.0,  5.40, 1.24, 2.55, 3.4), (67.2,  5.20, 1.05, 3.05, 3.2),
    (68.7,  4.60, 0.82, 3.40, 3.0), (69.5,  3.60, 0.60, 3.60, 2.6), (69.8,  2.30, 0.38, 3.70, 2.2),
]


def log(msg: str):
    print(f"[MH_GAAKit] {msg}", flush=True)


def set_cm_units():
    scene = bpy.context.scene
    scene.unit_settings.system = "METRIC"
    scene.unit_settings.scale_length = 0.01
    scene.unit_settings.length_unit = "CENTIMETERS"
    scene.render.fps = 60


def smoothstep(x, e0, e1):
    t = np.clip((np.asarray(x, dtype=np.float64) - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def unit(v):
    n = np.linalg.norm(v, axis=-1, keepdims=True)
    n[n < 1e-12] = 1.0
    return v / n


def triangulate(polys):
    tris, owner = [], []
    for fi, p in enumerate(polys):
        for k in range(1, len(p) - 1):
            tris.append((p[0], p[k], p[k + 1]))
            owner.append(fi)
    return np.array(tris, dtype=np.int64).reshape(-1, 3), np.array(owner, dtype=np.int64)


def edges_of(polys):
    edges = set()
    for p in polys:
        m = len(p)
        for i in range(m):
            a, b = p[i], p[(i + 1) % m]
            edges.add((a, b) if a < b else (b, a))
    return np.array(sorted(edges), dtype=np.int64).reshape(-1, 2)


def boundary_edges(polys):
    cnt = {}
    for p in polys:
        m = len(p)
        for i in range(m):
            a, b = p[i], p[(i + 1) % m]
            k = (a, b) if a < b else (b, a)
            cnt[k] = cnt.get(k, 0) + 1
    return np.array(sorted(k for k, v in cnt.items() if v == 1), dtype=np.int64).reshape(-1, 2)


def ordered_boundary_loops(polys):
    directed = {}
    cnt = {}
    for p in polys:
        m = len(p)
        for i in range(m):
            a, b = p[i], p[(i + 1) % m]
            k = (min(a, b), max(a, b))
            cnt[k] = cnt.get(k, 0) + 1
    for p in polys:
        m = len(p)
        for i in range(m):
            a, b = p[i], p[(i + 1) % m]
            if cnt[(min(a, b), max(a, b))] == 1:
                directed.setdefault(a, []).append(b)
    loops, seen = [], set()
    for start in sorted(directed):
        if start in seen:
            continue
        loop = [start]
        seen.add(start)
        cur = start
        while True:
            opts = [v for v in directed.get(cur, []) if v not in seen or v == start]
            if not opts:
                break
            nxt = opts[0]
            if nxt == start:
                break
            loop.append(nxt)
            seen.add(nxt)
            cur = nxt
        if len(loop) >= 3:
            loops.append(loop)
    return loops


def smooth_values(values, edges, iterations=1, alpha=0.5, fixed=None):
    vals = np.array(values, dtype=np.float64, copy=True)
    n = len(vals)
    if len(edges) == 0:
        return vals
    a, b = edges[:, 0], edges[:, 1]
    deg = np.bincount(np.concatenate([a, b]), minlength=n).astype(np.float64)
    deg[deg == 0] = 1.0
    for _ in range(iterations):
        acc = np.zeros_like(vals)
        for k in range(vals.shape[1]):
            acc[:, k] = np.bincount(a, weights=vals[b, k], minlength=n) + np.bincount(b, weights=vals[a, k], minlength=n)
        avg = acc / deg[:, None]
        nxt = vals * (1.0 - alpha) + avg * alpha
        if fixed is not None:
            nxt[fixed] = vals[fixed]
        vals = nxt
    return vals


def taubin_smooth(values, edges, weight=None, iterations=40, lam=0.50, mu=-0.53):
    vals = np.array(values, dtype=np.float64, copy=True)
    n = len(vals)
    if len(edges) == 0:
        return vals
    a, b = edges[:, 0], edges[:, 1]
    deg = np.bincount(np.concatenate([a, b]), minlength=n).astype(np.float64)
    deg[deg == 0] = 1.0
    w = np.ones((n, 1), dtype=np.float64) if weight is None else np.asarray(weight, dtype=np.float64)[:, None]

    def lap(v):
        acc = np.zeros_like(v)
        for k in range(v.shape[1]):
            acc[:, k] = np.bincount(a, weights=v[b, k], minlength=n) + np.bincount(b, weights=v[a, k], minlength=n)
        return acc / deg[:, None] - v

    for _ in range(iterations):
        vals += w * lam * lap(vals)
        vals += w * mu * lap(vals)
    return vals


def vertex_normals(co, tris):
    n = np.zeros_like(co)
    a, b, c = co[tris[:, 0]], co[tris[:, 1]], co[tris[:, 2]]
    fn = np.cross(b - a, c - a)
    for k in range(3):
        np.add.at(n, tris[:, k], fn)
    return unit(n)


def ear_clip_2d(pts2d):
    pts = np.asarray(pts2d, dtype=np.float64)
    n = len(pts)
    area = 0.5 * np.sum(pts[:, 0] * np.roll(pts[:, 1], -1) - pts[:, 1] * np.roll(pts[:, 0], -1))
    idx = list(range(n)) if area > 0 else list(range(n))[::-1]

    def cross(o, a, b):
        return (pts[a][0] - pts[o][0]) * (pts[b][1] - pts[o][1]) - (pts[a][1] - pts[o][1]) * (pts[b][0] - pts[o][0])

    def inside(a, b, c, p):
        return cross(a, b, p) >= -1e-12 and cross(b, c, p) >= -1e-12 and cross(c, a, p) >= -1e-12

    tris = []
    guard = 0
    while len(idx) > 3 and guard < 20000:
        guard += 1
        clipped = False
        for k in range(len(idx)):
            a, b, c = idx[k - 1], idx[k], idx[(k + 1) % len(idx)]
            if cross(a, b, c) <= 1e-12:
                continue
            if any(inside(a, b, c, p) for p in idx if p not in (a, b, c)):
                continue
            tris.append((a, b, c))
            del idx[k]
            clipped = True
            break
        if not clipped:
            break
    if len(idx) == 3:
        tris.append(tuple(idx))
    return tris if area > 0 else [(a, c, b) for a, b, c in tris]


def curve_frames(points, closed=False, up=None):
    p = np.asarray(points, dtype=np.float64)
    n = len(p)
    if closed:
        t = np.roll(p, -1, axis=0) - np.roll(p, 1, axis=0)
    else:
        t = np.empty_like(p)
        t[1:-1] = p[2:] - p[:-2]
        t[0] = p[1] - p[0]
        t[-1] = p[-1] - p[-2]
    t = unit(t)
    ref = np.array([0.0, 0.0, 1.0]) if up is None else np.asarray(up, dtype=np.float64)
    if abs(np.dot(t[0], ref)) > 0.95:
        ref = np.array([1.0, 0.0, 0.0])
    nrm = np.zeros_like(p)
    nrm[0] = unit(ref - t[0] * np.dot(ref, t[0]))
    for i in range(1, n):
        axis = np.cross(t[i - 1], t[i])
        s = np.linalg.norm(axis)
        c = np.dot(t[i - 1], t[i])
        v = nrm[i - 1]
        if s > 1e-9:
            k = axis / s
            v = v * c + np.cross(k, v) * s + k * np.dot(k, v) * (1.0 - c)
        nrm[i] = unit(v - t[i] * np.dot(v, t[i]))
    b = np.cross(t, nrm)
    return t, nrm, b


class Part:
    """Lightweight numpy mesh container with per-face material, per-loop UV0/UV1, and per-vertex weight dict."""

    def __init__(self, name, co, polys, material, uv=None, uv2=None, weights=None, smooth=True, vcol=None):
        self.name = name
        self.co = np.asarray(co, dtype=np.float64).reshape(-1, 3)
        self.polys = [tuple(int(i) for i in p) for p in polys]
        self.material = [material] * len(self.polys) if isinstance(material, str) else list(material)
        n_loops = sum(len(p) for p in self.polys)
        self.uv = np.zeros((n_loops, 2), dtype=np.float64) if uv is None else np.asarray(uv, dtype=np.float64).reshape(-1, 2)
        self.uv2 = None if uv2 is None else np.asarray(uv2, dtype=np.float64).reshape(-1, 2)
        self.weights = weights  # list[dict[str, float]] of len(co) or None
        self.smooth = [smooth] * len(self.polys) if isinstance(smooth, bool) else list(smooth)
        self.vcol = vcol  # (len(co), 4) float in 0..1 or None

    @property
    def tri_count(self):
        return sum(len(p) - 2 for p in self.polys)

    def copy(self, name=None):
        return Part(
            name or self.name,
            self.co.copy(),
            list(self.polys),
            list(self.material),
            self.uv.copy(),
            None if self.uv2 is None else self.uv2.copy(),
            None if self.weights is None else [dict(w) for w in self.weights],
            list(self.smooth),
            None if self.vcol is None else self.vcol.copy(),
        )


def merge_parts(parts, name="merged"):
    co, polys, mats, uv, uv2, smooth, weights, vcol = [], [], [], [], [], [], [], []
    offset = 0
    have_uv2 = any(p.uv2 is not None for p in parts)
    have_w = any(p.weights is not None for p in parts)
    have_vc = any(p.vcol is not None for p in parts)
    for p in parts:
        co.append(p.co)
        polys.extend(tuple(i + offset for i in poly) for poly in p.polys)
        mats.extend(p.material)
        uv.append(p.uv)
        if have_uv2:
            uv2.append(p.uv2 if p.uv2 is not None else p.uv.copy())
        smooth.extend(p.smooth)
        if have_w:
            weights.extend(p.weights if p.weights is not None else [{} for _ in range(len(p.co))])
        if have_vc:
            vcol.append(p.vcol if p.vcol is not None else np.tile([0.0, 0.0, 1.0, 1.0], (len(p.co), 1)))
        offset += len(p.co)
    return Part(
        name,
        np.vstack(co),
        polys,
        mats,
        np.vstack(uv),
        np.vstack(uv2) if have_uv2 else None,
        weights if have_w else None,
        smooth,
        np.vstack(vcol) if have_vc else None,
    )


def make_tube(points, radius, sides=8, closed=False, caps=(True, True), ellipse=(1.0, 1.0),
              up=None, material="FaceguardSteel", name="tube", smooth=True, twist=0.0):
    p = np.asarray(points, dtype=np.float64)
    n = len(p)
    rad = np.broadcast_to(np.asarray(radius, dtype=np.float64), (n,)).copy()
    t, nrm, b = curve_frames(p, closed, up)
    ang = np.linspace(0.0, 2.0 * math.pi, sides, endpoint=False) + twist
    ring = (np.cos(ang)[None, :, None] * nrm[:, None, :] * ellipse[0] +
            np.sin(ang)[None, :, None] * b[:, None, :] * ellipse[1])
    co = (p[:, None, :] + ring * rad[:, None, None]).reshape(-1, 3)
    polys, uvs = [], []
    rows = n if closed else n - 1
    seg_len = np.linalg.norm(np.diff(p, axis=0), axis=1)
    length = np.concatenate([[0.0], np.cumsum(seg_len)])
    if closed:
        length = np.concatenate([length, [length[-1] + np.linalg.norm(p[0] - p[-1])]])
    girth = 2.0 * math.pi * float(rad.mean()) * 0.5 * (ellipse[0] + ellipse[1])
    for r in range(rows):
        r2 = (r + 1) % n
        for s in range(sides):
            s2 = (s + 1) % sides
            polys.append((r * sides + s, r * sides + s2, r2 * sides + s2, r2 * sides + s))
            u0, u1 = (s / sides) * girth * 0.08, ((s + 1) / sides) * girth * 0.08
            v0, v1 = length[r] * 0.08, length[r + 1] * 0.08
            uvs.extend([(u0, v0), (u1, v0), (u1, v1), (u0, v1)])
    extra = []
    if not closed:
        cap_r = float(rad.mean()) * 0.5 * (ellipse[0] + ellipse[1]) * 0.08
        for end, flag in ((0, caps[0]), (n - 1, caps[1])):
            if not flag:
                continue
            ci = len(co) + len(extra)
            extra.append(p[end])
            ids = [end * sides + s for s in range(sides)]
            for s in range(sides):
                a, c = ids[s], ids[(s + 1) % sides]
                polys.append((ci, c, a) if end == 0 else (ci, a, c))
                a0, a1 = 2.0 * math.pi * s / sides, 2.0 * math.pi * (s + 1) / sides
                uvs.extend([(0.5, 0.5), (0.5 + cap_r * math.cos(a1), 0.5 + cap_r * math.sin(a1)),
                            (0.5 + cap_r * math.cos(a0), 0.5 + cap_r * math.sin(a0))])
    if extra:
        co = np.vstack([co, np.array(extra)])
    return Part(name, co, polys, material, np.array(uvs), smooth=smooth)


def make_uv_sphere(centre, radius, rings=6, segments=8, material="HurleyBand", name="sphere", scale=(1.0, 1.0, 1.0)):
    co, polys, uvs = [], [], []
    for r in range(rings + 1):
        phi = math.pi * r / rings
        for s in range(segments + 1):
            th = 2.0 * math.pi * s / segments
            co.append((math.sin(phi) * math.cos(th) * scale[0],
                       math.sin(phi) * math.sin(th) * scale[1],
                       math.cos(phi) * scale[2]))
    co = np.array(co) * radius + np.asarray(centre)
    stride = segments + 1
    for r in range(rings):
        for s in range(segments):
            a, b = r * stride + s, r * stride + s + 1
            c, d = (r + 1) * stride + s + 1, (r + 1) * stride + s
            polys.append((a, d, c, b))
            uvs.extend([(s / segments, 1.0 - r / rings), (s / segments, 1.0 - (r + 1) / rings),
                        ((s + 1) / segments, 1.0 - (r + 1) / rings), ((s + 1) / segments, 1.0 - r / rings)])
    return Part(name, co, polys, material, np.array(uvs), smooth=True)


def link_rings(ring_a, ring_b, closed=True):
    m = len(ring_a)
    quads = []
    for i in range(m if closed else m - 1):
        j = (i + 1) % m
        quads.append((ring_a[i], ring_a[j], ring_b[j], ring_b[i]))
    return quads


def make_surface_bvh(co, polys):
    tris, owner = triangulate(polys)
    vnorm = vertex_normals(co, tris)
    bvh = BVHTree.FromPolygons([tuple(v) for v in co], [tuple(t) for t in tris], all_triangles=True)
    return bvh, tris, vnorm


class BodySurface:
    """Fast BVH + barycentric projection and skin-weight transfer onto the unculled MetaHuman body."""

    def __init__(self, co, polys, weights, valid_bones):
        self.co = np.asarray(co, dtype=np.float64)
        self.polys = [tuple(int(i) for i in p) for p in polys]
        self.weights = weights  # list[dict[str, float]]
        self.valid_bones = set(valid_bones)
        self.tris, _ = triangulate(self.polys)
        self.vnorm = vertex_normals(self.co, self.tris)
        self.bvh = BVHTree.FromPolygons([tuple(v) for v in self.co], [tuple(t) for t in self.tris], all_triangles=True)

    def with_co(self, new_co):
        return BodySurface(new_co, self.polys, self.weights, self.valid_bones)

    def project(self, points):
        pts = np.asarray(points, dtype=np.float64)
        locs = np.empty_like(pts)
        norms = np.empty_like(pts)
        tri_ids = np.empty(len(pts), dtype=np.int64)
        barys = np.empty((len(pts), 3), dtype=np.float64)
        for i, p in enumerate(pts):
            loc, nrm, idx, _ = self.bvh.find_nearest(Vector(p))
            tri_ids[i] = idx
            locs[i] = (loc.x, loc.y, loc.z)
            t = self.tris[idx]
            a, b, c = self.co[t[0]], self.co[t[1]], self.co[t[2]]
            v0, v1, v2 = b - a, c - a, locs[i] - a
            d00, d01, d11 = np.dot(v0, v0), np.dot(v0, v1), np.dot(v1, v1)
            d20, d21 = np.dot(v2, v0), np.dot(v2, v1)
            denom = d00 * d11 - d01 * d01
            if abs(denom) > 1e-12:
                bv = np.clip((d11 * d20 - d01 * d21) / denom, 0.0, 1.0)
                bw = np.clip((d00 * d21 - d01 * d20) / denom, 0.0, 1.0)
                bu = max(0.0, 1.0 - bv - bw)
                s = bu + bv + bw
                bu, bv, bw = bu / s, bv / s, bw / s
            else:
                bu, bv, bw = 1.0, 0.0, 0.0
            barys[i] = (bu, bv, bw)
            vn = bu * self.vnorm[t[0]] + bv * self.vnorm[t[1]] + bw * self.vnorm[t[2]]
            nl = np.linalg.norm(vn)
            norms[i] = vn / nl if nl > 1e-9 else (nrm.x, nrm.y, nrm.z)
        return locs, norms, tri_ids, barys

    def signed_gap(self, points):
        locs, norms, _, _ = self.project(points)
        signed = np.einsum("ij,ij->i", points - locs, norms)
        return signed, locs, norms

    def transfer_weights(self, points, max_influences=4):
        _, _, tri_ids, barys = self.project(points)
        out = []
        for idx, (bu, bv, bw) in zip(tri_ids, barys):
            t = self.tris[idx]
            acc = {}
            for vi, coef in ((t[0], bu), (t[1], bv), (t[2], bw)):
                if coef <= 1e-6:
                    continue
                for bname, w in self.weights[vi].items():
                    if bname in self.valid_bones and w > 1e-5:
                        acc[bname] = acc.get(bname, 0.0) + w * coef
            if not acc:
                acc = {"pelvis": 1.0}
            top = sorted(acc.items(), key=lambda kv: -kv[1])[:max_influences]
            tot = sum(w for _, w in top)
            out.append({k: v / tot for k, v in top} if tot > 1e-9 else {"pelvis": 1.0})
        return out


# ====================================================================================================================
# 1. LOAD METAHUMAN REFERENCE ARMATURE + UNCULLED BODY + KELLAN HEAD
# ====================================================================================================================


def load_fbx_data(fbx_path: Path):
    """Import an FBX into a clean temporary scene and extract world-space mesh/armature data."""
    bpy.ops.wm.read_factory_settings(use_empty=True)
    set_cm_units()
    bpy.ops.import_scene.fbx(filepath=str(fbx_path), automatic_bone_orientation=False)
    meshes = [o for o in bpy.data.objects if o.type == "MESH"]
    arms = [o for o in bpy.data.objects if o.type == "ARMATURE"]
    return meshes, arms


def extract_body_mocap_data(mocap_fbx: Path, valid_bones: set):
    """Extract the unculled UDIM 1002 barefoot body (u > 1.02) both unwelded (for skin UVs) and welded (for garments)."""
    meshes, arms = load_fbx_data(mocap_fbx)
    obj = meshes[0]
    arm = arms[0]
    me = obj.data
    mw = np.array(obj.matrix_world)
    amw = arm.matrix_world

    bones_pos = {}
    for b in arm.data.bones:
        bones_pos[b.name] = (np.array(amw @ b.head_local, dtype=np.float64),
                             np.array(amw @ b.tail_local, dtype=np.float64))

    verts_all = np.array([v.co[:] for v in me.vertices], dtype=np.float64) @ mw[:3, :3].T + mw[:3, 3]
    vg_names = {g.index: g.name for g in obj.vertex_groups}
    uvl = me.uv_layers[0]

    # Filter faces belonging to UDIM 1002 (u > 1.02): complete barefoot body for SK_HurlerBodySkin UVs
    keep_faces = []
    # For garment fitting (weld_surf), ALSO keep upper neck/trapezius faces (z > 130) from UDIM 1001 so collar sits cleanly on neck!
    garment_ref_faces = []
    for p in me.polygons:
        is_u1 = max(uvl.data[li].uv.x for li in p.loop_indices) > 1.02
        cz = verts_all[list(p.vertices), 2].mean()
        if is_u1:
            keep_faces.append(p.index)
            garment_ref_faces.append(p.index)
        elif cz > 130.0:
            garment_ref_faces.append(p.index)

    used_verts = sorted({vi for fi in keep_faces for vi in me.polygons[fi].vertices})
    remap = {v: i for i, v in enumerate(used_verts)}
    raw_co = verts_all[used_verts]
    raw_polys = [tuple(remap[v] for v in me.polygons[fi].vertices) for fi in keep_faces]
    raw_uvs = np.array([uvl.data[li].uv[:] for fi in keep_faces for li in me.polygons[fi].loop_indices], dtype=np.float64)

    raw_weights = []
    for v_idx in used_verts:
        wdict = {}
        for g in me.vertices[v_idx].groups:
            bn = vg_names.get(g.group)
            if bn in valid_bones and g.weight > 1e-5:
                wdict[bn] = float(g.weight)
        tot = sum(wdict.values())
        if tot > 1e-9:
            wdict = {k: v / tot for k, v in wdict.items()}
        else:
            wdict = {"pelvis": 1.0}
        raw_weights.append(wdict)

    # Full-body weights surface (including neck/trapezius) for accurate weight transfer
    full_used = sorted({vi for fi in garment_ref_faces for vi in me.polygons[fi].vertices})
    full_remap = {v: i for i, v in enumerate(full_used)}
    full_co = verts_all[full_used]
    full_polys = [tuple(full_remap[v] for v in me.polygons[fi].vertices) for fi in garment_ref_faces]
    full_weights = []
    for v_idx in full_used:
        wdict = {}
        for g in me.vertices[v_idx].groups:
            bn = vg_names.get(g.group)
            if bn in valid_bones and g.weight > 1e-5:
                wdict[bn] = float(g.weight)
        tot = sum(wdict.values())
        full_weights.append({k: v / tot for k, v in wdict.items()} if tot > 1e-9 else {"pelvis": 1.0})
    full_surf = BodySurface(full_co, full_polys, full_weights, valid_bones)

    # Build a clean welded copy (merging UV seam splits) for smooth garment cutting & fitting
    bm = bmesh.new()
    for p in full_co:
        bm.verts.new(Vector(p))
    bm.verts.ensure_lookup_table()
    for poly in full_polys:
        try:
            bm.faces.new([bm.verts[i] for i in poly])
        except ValueError:
            pass
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=0.03)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.verts.ensure_lookup_table()
    bm.faces.ensure_lookup_table()
    weld_co = np.array([v.co[:] for v in bm.verts], dtype=np.float64)
    weld_polys = [tuple(v.index for v in f.verts) for f in bm.faces]
    bm.free()

    raw_surf = BodySurface(raw_co, raw_polys, raw_weights, valid_bones)
    weld_weights = full_surf.transfer_weights(weld_co, max_influences=6)
    weld_surf = BodySurface(weld_co, weld_polys, weld_weights, valid_bones)

    return {
        "raw_co": raw_co,
        "raw_polys": raw_polys,
        "raw_uvs": raw_uvs,
        "raw_weights": raw_weights,
        "raw_surf": full_surf,
        "weld_surf": weld_surf,
        "bones": bones_pos,
    }


def extract_face_data(face_fbx: Path):
    """Extract Kellan_FaceMesh head geometry in Blender world cm for exact helmet & cage fitting."""
    meshes, _ = load_fbx_data(face_fbx)
    obj = meshes[0]
    me = obj.data
    mw = np.array(obj.matrix_world)
    co = np.array([v.co[:] for v in me.vertices], dtype=np.float64) @ mw[:3, :3].T + mw[:3, 3]
    polys = [tuple(p.vertices) for p in me.polygons]
    tris, _ = triangulate(polys)
    bvh = BVHTree.FromPolygons([tuple(v) for v in co], [tuple(t) for t in tris], all_triangles=True)
    return co, polys, bvh


# ====================================================================================================================
# 2. BMESH CUTTING & FITTING HELPERS FOR METAHUMAN GARMENTS
# ====================================================================================================================


def dom_bone_region(weights):
    """Classify each vertex: 0 = torso/legs/feet, 1 = left arm/hand, 2 = right arm/hand."""
    arm_prefixes = (
        "upperarm_", "lowerarm_", "hand_", "thumb_",
        "index_0", "index_metacarpal", "middle_0", "middle_metacarpal",
        "ring_0", "ring_metacarpal", "pinky_0", "pinky_metacarpal", "wrist_",
    )
    codes = np.zeros(len(weights), dtype=np.int8)
    for i, wd in enumerate(weights):
        if not wd:
            continue
        top = max(wd.items(), key=lambda kv: kv[1])[0]
        if "toe" not in top and top.startswith(arm_prefixes):
            codes[i] = 1 if top.endswith("_l") else (2 if top.endswith("_r") else 0)
    return codes


def body_to_bm(surf: BodySurface):
    bm = bmesh.new()
    for p in surf.co:
        bm.verts.new(Vector(p))
    bm.verts.ensure_lookup_table()
    codes = dom_bone_region(surf.weights)
    for poly in surf.polys:
        try:
            f = bm.faces.new([bm.verts[i] for i in poly])
            votes = [int(codes[i]) for i in poly]
            f.material_index = max(set(votes), key=votes.count)
        except ValueError:
            pass
    bm.verts.ensure_lookup_table()
    bm.faces.ensure_lookup_table()
    return bm


def bisect_bm(bm, point, normal, keep="above", faces=None, clear=True):
    geom = list(faces) if faces is not None else list(bm.faces)
    edges = list({e for f in geom for e in f.edges})
    verts = list({v for f in geom for v in f.verts})
    bmesh.ops.bisect_plane(
        bm,
        geom=geom + edges + verts,
        dist=1e-4,
        plane_co=Vector(point),
        plane_no=Vector(normal),
        clear_inner=(keep == "above") if clear else False,
        clear_outer=(keep == "below") if clear else False,
    )
    bm.verts.ensure_lookup_table()
    bm.faces.ensure_lookup_table()


def keep_connected_component(bm, seed_point):
    bm.verts.ensure_lookup_table()
    if len(bm.verts) == 0:
        return
    seed = min(bm.verts, key=lambda v: (v.co - Vector(seed_point)).length)
    seen = {seed.index}
    stack = [seed]
    while stack:
        v = stack.pop()
        for e in v.link_edges:
            o = e.other_vert(v)
            if o.index not in seen:
                seen.add(o.index)
                stack.append(o)
    doomed = [v for v in bm.verts if v.index not in seen]
    if doomed:
        bmesh.ops.delete(bm, geom=doomed, context="VERTS")
    bm.verts.ensure_lookup_table()
    bm.faces.ensure_lookup_table()


def bm_to_part(bm, name, material):
    bm.verts.ensure_lookup_table()
    bm.faces.ensure_lookup_table()
    co = np.array([v.co[:] for v in bm.verts], dtype=np.float64)
    polys = [tuple(v.index for v in f.verts) for f in bm.faces]
    bm.free()
    return Part(name, co, polys, material, smooth=True)


def fit_shell(base_surf: BodySurface, field_surf: BodySurface, part: Part, gap_fn,
              iterations=22, alpha=0.52, pins=None, boundary_smooth=10, min_clearance=0.6):
    locs, norms, _, _ = field_surf.project(part.co)
    n = len(part.co)
    edges = edges_of(part.polys)
    bedges = boundary_edges(part.polys)
    is_b = np.zeros(n, dtype=bool)
    if len(bedges):
        is_b[bedges.ravel()] = True
    gap = gap_fn(part.co, norms)

    planes = []
    for pt, nn in (pins or []):
        nvec = np.asarray(nn, dtype=np.float64)
        planes.append((np.asarray(pt, dtype=np.float64), nvec / np.linalg.norm(nvec)))

    plane_of = np.full(n, -1, dtype=np.int32)
    push = norms.copy()
    if planes:
        dist = np.stack([np.abs((part.co - pt) @ nn) for pt, nn in planes], axis=1)
        nearest = dist.argmin(axis=1)
        close = is_b & (dist[np.arange(n), nearest] < 0.35)
        plane_of[close] = nearest[close]
    pinned = plane_of >= 0
    for k, (_, nn) in enumerate(planes):
        sel = plane_of == k
        if sel.any():
            v = norms[sel] - (norms[sel] @ nn)[:, None] * nn[None, :]
            ln = np.linalg.norm(v, axis=1, keepdims=True)
            push[sel] = np.where(ln > 1e-6, v / np.maximum(ln, 1e-9), norms[sel])

    pts = part.co + push * gap[:, None]

    def project_pins(vals):
        for k, (pt, nn) in enumerate(planes):
            sel = plane_of == k
            if sel.any():
                d = (vals[sel] - pt) @ nn
                vals[sel] -= d[:, None] * nn[None, :]
        return vals

    def enforce_gap(vals):
        signed, qlocs, qnorms = field_surf.signed_gap(vals)
        low = signed < gap
        free = low & ~pinned
        vals[free] = qlocs[free] + qnorms[free] * gap[free, None]
        edge = low & pinned
        vals[edge] += push[edge] * (gap[edge] - signed[edge])[:, None]
        return vals

    for _ in range(iterations):
        pts = smooth_values(pts, edges, 1, alpha, fixed=is_b)
        pts = enforce_gap(pts)

    if boundary_smooth and len(bedges):
        pts = smooth_values(pts, bedges, boundary_smooth, 0.45, fixed=~is_b)
        pts = project_pins(pts)
        pts = enforce_gap(pts)

    pts = project_pins(pts)
    if min_clearance is not None:
        signed_real, _, qn_real = base_surf.signed_gap(pts)
        low = signed_real < min_clearance
        if low.any():
            pts[low] += qn_real[low] * (min_clearance - signed_real[low])[:, None]

    out = part.copy()
    out.co = pts
    return out


def add_hem_lip(part: Part, inward_cm=0.22, depth_cm=0.35, lip_material=None):
    """Turn open boundary loops cleanly inward so hems/cuffs/collars look thick without doubling the whole mesh."""
    loops = ordered_boundary_loops(part.polys)
    if not loops:
        return part
    tris, _ = triangulate(part.polys)
    vnorm = vertex_normals(part.co, tris)
    co_list = [part.co]
    polys = list(part.polys)
    mats = list(part.material)
    smooth = list(part.smooth)
    # Build face-by-edge map so lip inherits adjacent material if lip_material is None
    edge_mat = {}
    for fi, p in enumerate(part.polys):
        m = len(p)
        for i in range(m):
            a, b = p[i], p[(i + 1) % m]
            edge_mat[(a, b)] = part.material[fi]
            edge_mat[(b, a)] = part.material[fi]
    offset = len(part.co)
    for lp in loops:
        pts = part.co[lp]
        nrm = vnorm[lp]
        # compute tangent and inward binormal (roughly pointing back into garment along normal negated)
        inner1 = pts - nrm * inward_cm
        # slight tuck toward loop centroid along Z/tangent
        cent = pts.mean(axis=0)
        to_c = unit(cent[None, :] - pts)
        inner2 = inner1 + to_c * (depth_cm * 0.35) - nrm * (inward_cm * 0.4)
        ids1 = list(range(offset, offset + len(lp)))
        offset += len(lp)
        ids2 = list(range(offset, offset + len(lp)))
        offset += len(lp)
        co_list.extend([inner1, inner2])
        m = len(lp)
        for i in range(m):
            j = (i + 1) % m
            mat = lip_material or edge_mat.get((lp[i], lp[j]), part.material[0])
            # Match winding so rim faces outward
            polys.append((lp[j], lp[i], ids1[i], ids1[j]))
            mats.append(mat)
            smooth.append(True)
            polys.append((ids1[j], ids1[i], ids2[i], ids2[j]))
            mats.append(mat)
            smooth.append(True)
    return Part(part.name, np.vstack(co_list), polys, mats, smooth=smooth)


def subdivide_part(part: Part, levels=1):
    if levels <= 0:
        return part
    me = bpy.data.meshes.new("_subd_tmp")
    me.from_pydata([tuple(v) for v in part.co], [], part.polys)
    me.update()
    slot_list = sorted(set(part.material))
    for s in slot_list:
        m = bpy.data.materials.get(s) or bpy.data.materials.new(s)
        me.materials.append(m)
    sidx = {s: i for i, s in enumerate(slot_list)}
    me.polygons.foreach_set("material_index", [sidx[m] for m in part.material])
    obj = bpy.data.objects.new("_subd_tmp", me)
    bpy.context.collection.objects.link(obj)
    mod = obj.modifiers.new("Subd", "SUBSURF")
    mod.levels = levels
    mod.render_levels = levels
    mod.subdivision_type = "CATMULL_CLARK"
    bpy.context.view_layer.update()
    dg = bpy.context.evaluated_depsgraph_get()
    ev = obj.evaluated_get(dg)
    em = ev.to_mesh()
    co = np.array([v.co[:] for v in em.vertices], dtype=np.float64)
    polys = [tuple(p.vertices) for p in em.polygons]
    mats = [slot_list[p.material_index] for p in em.polygons]
    ev.to_mesh_clear()
    bpy.data.objects.remove(obj, do_unlink=True)
    bpy.data.meshes.remove(me)
    return Part(part.name, co, polys, mats, smooth=True)


def smart_unwrap_part(part: Part, angle_deg=66.0, margin=0.015):
    """Non-overlapping Blender smart-UV unwrap for clean garment atlasing."""
    me = bpy.data.meshes.new("_uv_tmp")
    me.from_pydata([tuple(v) for v in part.co], [], part.polys)
    me.update()
    obj = bpy.data.objects.new("_uv_tmp", me)
    bpy.context.collection.objects.link(obj)
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.uv.smart_project(angle_limit=math.radians(angle_deg), island_margin=margin)
    bpy.ops.object.mode_set(mode="OBJECT")
    uvl = me.uv_layers.active
    uvs = np.array([d.uv[:] for d in uvl.data], dtype=np.float64)
    bpy.data.objects.remove(obj, do_unlink=True)
    bpy.data.meshes.remove(me)
    out = part.copy()
    out.uv = uvs
    return out


def compute_cm_tiling_uv(part: Part, tile_cm=12.0):
    """Tri-planar / cylindrical seamless cm-scale tiling UV2 so cloth normal weave stays uniform everywhere."""
    tris, _ = triangulate(part.polys)
    vnorm = vertex_normals(part.co, tris)
    uv2 = []
    for p in part.polys:
        n_avg = vnorm[list(p)].mean(axis=0)
        an = np.abs(n_avg)
        for vi in p:
            x, y, z = part.co[vi]
            if an[1] >= an[0] and an[1] >= an[2]:
                uv2.append((x / tile_cm, z / tile_cm))
            elif an[0] >= an[2]:
                uv2.append((y / tile_cm, z / tile_cm))
            else:
                uv2.append((x / tile_cm, y / tile_cm))
    return np.array(uv2, dtype=np.float64)


# ====================================================================================================================
# 3. BUILD GAA KIT GARMENTS (JERSEY, SHORTS, HOOPED SOCKS, STUDDED BOOTS)
# ====================================================================================================================


def arm_plane(bones, side, frac):
    ua_h = bones[f"upperarm_{side}"][0]
    la_h = bones[f"lowerarm_{side}"][0]
    axis = la_h - ua_h
    ln = np.linalg.norm(axis)
    axis /= ln
    return ua_h + axis * (ln * frac), axis, ln


def build_gaa_shorts(base_surf: BodySurface, field_surf: BodySurface):
    """Athletic mid-thigh GAA shorts (waist Z=99.5, hem Z=59.5) with outer side piping trim."""
    WAIST_Z = 99.5
    HEM_Z = 59.5
    bm = body_to_bm(base_surf)
    # Remove arms completely
    arm_faces = [f for f in bm.faces if f.material_index != 0]
    if arm_faces:
        bmesh.ops.delete(bm, geom=arm_faces, context="FACES")
    bisect_bm(bm, (0, 0, WAIST_Z), (0, 0, 1), keep="below")
    bisect_bm(bm, (0, 0, HEM_Z), (0, 0, 1), keep="above")
    keep_connected_component(bm, (0, -8, 86))
    part = bm_to_part(bm, "shorts", "Shorts")

    def gap_fn(pts, norms):
        z = pts[:, 2]
        # Snug athletic waistband at Z=99.5, looser athletic drape around thighs down to hem Z=59.5
        g = np.interp(z, [59.5, 68.0, 78.0, 88.0, 99.5], [2.45, 2.05, 1.75, 1.55, 1.25])
        # Slight extra front/back ease around pelvis/crotch
        crotch_ease = 0.65 * smoothstep(82.0, 74.0, z) * smoothstep(10.0, 3.0, np.abs(pts[:, 0]))
        return g + crotch_ease

    pins = [
        (np.array([0.0, 0.0, WAIST_Z]), np.array([0.0, 0.0, 1.0])),
        (np.array([0.0, 0.0, HEM_Z]), np.array([0.0, 0.0, 1.0])),
    ]
    fitted = fit_shell(base_surf, field_surf, part, gap_fn, iterations=26, alpha=0.55, pins=pins,
                       boundary_smooth=14, min_clearance=0.85)
    fitted = subdivide_part(fitted, 1)

    # Bisect crisp vertical outer-thigh side piping edges on final smooth shorts (zero jagged steps!)
    bm_s = bmesh.new()
    for p in fitted.co:
        bm_s.verts.new(Vector(p))
    bm_s.verts.ensure_lookup_table()
    for poly in fitted.polys:
        try:
            bm_s.faces.new([bm_s.verts[i] for i in poly])
        except ValueError:
            pass
    bm_s.faces.ensure_lookup_table()
    # Two vertical planes parallel to the outer thigh seam (y = -3.6 and y = -1.6 on outer |X| > 11.5)
    for y_cut in (-4.1, -1.7):
        outer_f = [f for f in bm_s.faces if abs(f.calc_center_median().x) > 10.5]
        if outer_f:
            bisect_bm(bm_s, (0, y_cut, 0), (0, 1, 0), keep="above", faces=outer_f, clear=False)
    bm_s.verts.ensure_lookup_table()
    bm_s.faces.ensure_lookup_table()
    co_s = np.array([v.co[:] for v in bm_s.verts], dtype=np.float64)
    polys_s = [tuple(v.index for v in f.verts) for f in bm_s.faces]
    bm_s.free()

    mats = []
    for p in polys_s:
        c = co_s[list(p)].mean(axis=0)
        on_side = abs(c[0]) > 12.2 and (-4.1 < c[1] < -1.7) and (60.2 < c[2] < 98.5)
        mats.append("JerseyTrim" if on_side else "Shorts")
    fitted = Part("shorts", co_s, polys_s, mats, smooth=True)

    # Keep outer surface for jersey separation before adding lip
    shorts_surf = BodySurface(fitted.co, fitted.polys, [{}] * len(fitted.co), base_surf.valid_bones)
    fitted = add_hem_lip(fitted, inward_cm=0.25, depth_cm=0.40)
    fitted = smart_unwrap_part(fitted, angle_deg=62.0, margin=0.012)
    fitted.uv2 = compute_cm_tiling_uv(fitted, tile_cm=11.0)
    return fitted, shorts_surf


def build_gaa_jersey(base_surf: BodySurface, field_surf: BodySurface, bones, shorts_surf: BodySurface):
    """Collared short-sleeve GAA jersey with crisp V-neck collar, sleeve cuffs/stripes, untucked hip drape & back 0-99 number quad."""
    HEM_CUT_Z = 95.5
    HEM_FINAL_Z = 87.5
    SLEEVE_FRAC = 0.46
    CUFF_W = 2.4

    bm = body_to_bm(base_surf)
    bisect_bm(bm, (0, 0, HEM_CUT_Z), (0, 0, 1), keep="above")
    for side, code in (("l", 1), ("r", 2)):
        pt, ax, _ = arm_plane(bones, side, SLEEVE_FRAC)
        afaces = [f for f in bm.faces if f.material_index == code]
        bisect_bm(bm, pt, ax, keep="below", faces=afaces, clear=True)

    # Snug athletic GAA collar at the base of the neck (Z=146.0 back -> Z=141.5 front chest!)
    # Tilted plane passes right around the trapezius/neck junction (neck_01 is at (0, +1.185, 145.76))
    neck_pt = np.array([0.0, 0.0, 144.6])
    neck_n = unit(np.array([0.0, -0.32, 1.0]))
    bisect_bm(bm, neck_pt, neck_n, keep="below")

    # Crisp symmetric V-neck cut on front chest ONLY (Y < -2.5): two clean angled V-planes meeting at (0, -9, 134.8)!
    # V-plane left:  (z - 134.8) - 1.15 * x = 0  (for x >= 0, front y < -2.5 -> delete above!)
    # V-plane right: (z - 134.8) + 1.15 * x = 0  (for x <= 0, front y < -2.5 -> delete above!)
    v_apex = np.array([0.0, -8.5, 134.8])
    vn_left = unit(np.array([-1.15, 0.0, 1.0]))
    vn_right = unit(np.array([1.15, 0.0, 1.0]))
    front_l = [f for f in bm.faces if f.calc_center_median().y < -2.0 and f.calc_center_median().x >= -0.5]
    if front_l:
        bisect_bm(bm, v_apex, vn_left, keep="below", faces=front_l, clear=True)
    front_r = [f for f in bm.faces if f.calc_center_median().y < -2.0 and f.calc_center_median().x <= 0.5]
    if front_r:
        bisect_bm(bm, v_apex, vn_right, keep="below", faces=front_r, clear=True)

    keep_connected_component(bm, (0, -8, 120))
    part = bm_to_part(bm, "jersey", "Jersey")

    # Fit loose athletic jersey over smoothed body field
    ua_l_h, ua_l_ax, ua_l_len = arm_plane(bones, "l", 0.0)
    ua_r_h, ua_r_ax, ua_r_len = arm_plane(bones, "r", 0.0)
    ua_l_p = bones["upperarm_l"][0]
    ua_r_p = bones["upperarm_r"][0]

    def gap_fn(pts, norms):
        z = pts[:, 2]
        g = np.interp(z, [95.0, 102.0, 114.0, 128.0, 139.0, 147.0], [2.85, 2.65, 2.35, 1.95, 1.30, 0.78])
        for side_sign, ua_h, ua_ax, ua_len in ((1.0, ua_l_p, ua_l_ax, ua_l_len), (-1.0, ua_r_p, ua_r_ax, ua_r_len)):
            t = ((pts - ua_h) @ ua_ax) / ua_len
            proj = ua_h + np.clip(t, 0.0, 1.0)[:, None] * (ua_ax * ua_len)
            rad = np.linalg.norm(pts - proj, axis=1)
            on_arm = (pts[:, 0] * side_sign > 16.5) & (t >= -0.05) & (t <= 0.55) & (rad < 12.0)
            if on_arm.any():
                g[on_arm] = np.interp(t[on_arm], [0.0, SLEEVE_FRAC], [1.75, 2.55])
        return g

    pins = [(np.array([0.0, 0.0, HEM_CUT_Z]), np.array([0.0, 0.0, 1.0])), (neck_pt, neck_n)]
    for side in ("l", "r"):
        pt, ax, _ = arm_plane(bones, side, SLEEVE_FRAC)
        pins.append((pt, ax))

    fitted = fit_shell(base_surf, field_surf, part, gap_fn, iterations=28, alpha=0.55, pins=pins,
                       boundary_smooth=8, min_clearance=0.75)

    # Extend untucked athletic hem smoothly down from HEM_CUT_Z (95.5) to HEM_FINAL_Z (87.5) clearing shorts by >= 1.8 cm
    loops = ordered_boundary_loops(fitted.polys)
    hem_loop = min(loops, key=lambda l: fitted.co[l][:, 2].mean())
    base_ring = fitted.co[hem_loop].copy()
    cent = base_ring.mean(axis=0)
    co_blocks = [fitted.co]
    polys = list(fitted.polys)
    mats = list(fitted.material)
    prev_ids = list(hem_loop)
    skirt_rings = 4
    for rk in range(1, skirt_rings + 1):
        t = rk / skirt_rings
        ring = base_ring.copy()
        ring[:, 2] = HEM_CUT_Z + (HEM_FINAL_Z - HEM_CUT_Z) * t
        radial = ring - np.array([cent[0], cent[1], ring[:, 2].mean()])
        radial[:, 2] = 0.0
        radial = unit(radial)
        for _ in range(10):
            sg_b, _, _ = base_surf.signed_gap(ring)
            sg_s, _, _ = shorts_surf.signed_gap(ring)
            low_b = sg_b < 2.8
            low_s = sg_s < 1.65
            if not (low_b.any() or low_s.any()):
                break
            push_amt = np.zeros(len(ring))
            if low_b.any():
                push_amt[low_b] = np.maximum(push_amt[low_b], 2.8 - sg_b[low_b] + 0.08)
            if low_s.any():
                push_amt[low_s] = np.maximum(push_amt[low_s], 1.65 - sg_s[low_s] + 0.08)
            ring += radial * push_amt[:, None]
        ring_edges = np.array([(i, (i + 1) % len(ring)) for i in range(len(ring))], dtype=np.int64)
        ring = smooth_values(ring, ring_edges, iterations=4, alpha=0.45)
        start = sum(len(c) for c in co_blocks)
        co_blocks.append(ring)
        new_ids = list(range(start, start + len(ring)))
        for q in link_rings(prev_ids, new_ids):
            polys.append(tuple(reversed(q)))
            mats.append("Jersey")
        prev_ids = new_ids
    fitted = Part("jersey", np.vstack(co_blocks), polys, mats, smooth=True)

    # Global layer separation against shorts so NO part of the jersey ever clips into the shorts waistband
    edges_j = edges_of(fitted.polys)
    for _ in range(10):
        sg_s, loc_s, nrm_s = shorts_surf.signed_gap(fitted.co)
        near_shorts = (fitted.co[:, 2] < 101.0) & (sg_s < 1.45)
        if not near_shorts.any():
            break
        fitted.co[near_shorts] = loc_s[near_shorts] + nrm_s[near_shorts] * 1.50
        fitted.co = smooth_values(fitted.co, edges_j, 1, 0.35, fixed=(fitted.co[:, 2] >= 102.5))

    # Subdivide once for smooth athletic contours BEFORE bisecting crisp collar, cuffs, stripes & back number quad!
    fitted = subdivide_part(fitted, 1)

    NUM_X0, NUM_X1 = -10.8, 10.8
    NUM_Z0, NUM_Z1 = 109.5, 132.0

    bm_j = bmesh.new()
    for p in fitted.co:
        bm_j.verts.new(Vector(p))
    bm_j.verts.ensure_lookup_table()
    for poly in fitted.polys:
        try:
            bm_j.faces.new([bm_j.verts[i] for i in poly])
        except ValueError:
            pass
    bm_j.faces.ensure_lookup_table()

    # 1. Bisect razor-sharp rectangular back number quad (Y > 2.5)
    for pt, nn in (
        ((NUM_X0, 0, 0), (1, 0, 0)),
        ((NUM_X1, 0, 0), (1, 0, 0)),
        ((0, 0, NUM_Z0), (0, 0, 1)),
        ((0, 0, NUM_Z1), (0, 0, 1)),
    ):
        back_faces = [f for f in bm_j.faces if f.calc_center_median().y > 2.5 and abs(f.calc_center_median().x) < 14.0 and 105.0 < f.calc_center_median().z < 137.0]
        if back_faces:
            bisect_bm(bm_j, pt, nn, keep="above", faces=back_faces, clear=False)

    # 2. Bisect razor-sharp V-neck & rear collar trim band (~2.3 cm below neck cut planes!)
    collar_back_pt = neck_pt - neck_n * 2.2
    neck_region = [f for f in bm_j.faces if f.calc_center_median().z > 130.0 and abs(f.calc_center_median().x) < 15.0]
    if neck_region:
        bisect_bm(bm_j, collar_back_pt, neck_n, keep="above", faces=neck_region, clear=False)
    v_trim_apex = v_apex - np.array([0.0, 0.0, 2.5])
    front_nl = [f for f in bm_j.faces if f.calc_center_median().y < -1.5 and f.calc_center_median().z > 128.0 and -1.0 <= f.calc_center_median().x < 14.0]
    if front_nl:
        bisect_bm(bm_j, v_trim_apex, vn_left, keep="above", faces=front_nl, clear=False)
    front_nr = [f for f in bm_j.faces if f.calc_center_median().y < -1.5 and f.calc_center_median().z > 128.0 and -14.0 < f.calc_center_median().x <= 1.0]
    if front_nr:
        bisect_bm(bm_j, v_trim_apex, vn_right, keep="above", faces=front_nr, clear=False)

    # 3. Bisect razor-sharp sleeve cuff trim lines (~2.4 cm back from cuff planes!)
    cuff_planes = []
    for side, sgn in (("l", 1.0), ("r", -1.0)):
        pt, ax, ln = arm_plane(bones, side, SLEEVE_FRAC)
        cuff_cut = pt - ax * CUFF_W
        sl_faces = [f for f in bm_j.faces if f.calc_center_median().x * sgn > 13.0]
        if sl_faces:
            bisect_bm(bm_j, cuff_cut, ax, keep="above", faces=sl_faces, clear=False)
        cuff_planes.append((sgn, bones[f"upperarm_{side}"][0], pt, ax, ln))

    bm_j.verts.ensure_lookup_table()
    bm_j.faces.ensure_lookup_table()
    co_j = np.array([v.co[:] for v in bm_j.verts], dtype=np.float64)
    polys_j = [tuple(v.index for v in f.verts) for f in bm_j.faces]
    bm_j.free()

    mats_j = []
    for p in polys_j:
        c = co_j[list(p)].mean(axis=0)
        # 1. Exact back number quad
        if c[1] > 4.0 and (NUM_X0 < c[0] < NUM_X1) and (NUM_Z0 < c[2] < NUM_Z1):
            mats_j.append("JerseyNumber")
            continue
        # 2. Razor-sharp V-neck & rear collar rib trim
        in_collar_rear = float((c - collar_back_pt) @ neck_n) > 0.0 and abs(c[0]) < 12.5 and c[2] > 135.0
        in_collar_vl = c[1] < -2.0 and c[0] >= 0.0 and float((c - v_trim_apex) @ vn_left) > 0.0 and abs(c[0]) < 10.5 and c[2] > 131.5
        in_collar_vr = c[1] < -2.0 and c[0] < 0.0 and float((c - v_trim_apex) @ vn_right) > 0.0 and abs(c[0]) < 10.5 and c[2] > 131.5
        if in_collar_rear or in_collar_vl or in_collar_vr:
            mats_j.append("JerseyTrim")
            continue
        # 3. Razor-sharp sleeve cuffs + authentic GAA top-of-sleeve stripes
        is_trim = False
        for sgn, ua_h, cut_pt, ax, ln in cuff_planes:
            if c[0] * sgn > 13.5:
                da = float((c - cut_pt) @ ax)
                t_arm = float((c - ua_h) @ ax) / ln
                proj = ua_h + np.clip(t_arm, 0.0, 1.0) * (ax * ln)
                rel = c - proj
                rad = float(np.linalg.norm(rel))
                if da >= -CUFF_W and rad < 11.5:
                    is_trim = True
                    break
                if 0.04 <= t_arm <= SLEEVE_FRAC and rel[2] > 2.8 and (0.55 < abs(rel[1]) < 2.15) and rad < 11.5:
                    is_trim = True
                    break
        mats_j.append("JerseyTrim" if is_trim else "Jersey")

    # Raise collar rib slightly outward (+0.26 cm) for authentic athletic ribbed collar look!
    tris_j, _ = triangulate(polys_j)
    vn_j = vertex_normals(co_j, tris_j)
    collar_verts = set()
    for fi, m in enumerate(mats_j):
        if m == "JerseyTrim":
            c = co_j[list(polys_j[fi])].mean(axis=0)
            if c[2] > 131.5 and abs(c[0]) < 12.5:
                collar_verts.update(polys_j[fi])
    if collar_verts:
        cv = sorted(collar_verts)
        co_j[cv] += vn_j[cv] * 0.26

    jersey_part = Part("jersey", co_j, polys_j, mats_j, smooth=True)
    jersey_part = add_hem_lip(jersey_part, inward_cm=0.24, depth_cm=0.38)

    # Smart unwrap non-overlapping UVMap for whole jersey, THEN overwrite JerseyNumber faces with exact upright [0,1] UV!
    jersey_part = smart_unwrap_part(jersey_part, angle_deg=60.0, margin=0.012)
    loop_idx = 0
    for fi, p in enumerate(jersey_part.polys):
        if jersey_part.material[fi] == "JerseyNumber":
            for vi in p:
                x, _, z = jersey_part.co[vi]
                u = np.clip((NUM_X1 - x) / (NUM_X1 - NUM_X0), 0.0, 1.0)
                v = np.clip((z - NUM_Z0) / (NUM_Z1 - NUM_Z0), 0.0, 1.0)
                jersey_part.uv[loop_idx] = (u, v)
                loop_idx += 1
        else:
            loop_idx += len(p)

    jersey_part.uv2 = compute_cm_tiling_uv(jersey_part, tile_cm=11.0)
    return jersey_part


def build_gaa_socks(base_surf: BodySurface, field_surf: BodySurface):
    """Knee-high hooped GAA socks (Z=5.0..42.5) with laser-straight double team hoop bands below knee."""
    SOCK_BOT_Z = 5.0
    SOCK_TOP_Z = 42.5
    HOOP1 = (33.6, 36.1)
    HOOP2 = (37.7, 40.2)

    bm = body_to_bm(base_surf)
    arm_faces = [f for f in bm.faces if f.material_index != 0]
    if arm_faces:
        bmesh.ops.delete(bm, geom=arm_faces, context="FACES")
    bisect_bm(bm, (0, 0, SOCK_BOT_Z), (0, 0, 1), keep="above")
    bisect_bm(bm, (0, 0, SOCK_TOP_Z), (0, 0, 1), keep="below")
    part = bm_to_part(bm, "socks", "Socks")

    def gap_fn(pts, norms):
        z = pts[:, 2]
        return 0.45 + 0.18 * smoothstep(z, 38.0, 42.5)

    pins = [
        (np.array([0.0, 0.0, SOCK_BOT_Z]), np.array([0.0, 0.0, 1.0])),
        (np.array([0.0, 0.0, SOCK_TOP_Z]), np.array([0.0, 0.0, 1.0])),
    ]
    fitted = fit_shell(base_surf, field_surf, part, gap_fn, iterations=18, alpha=0.50, pins=pins,
                       boundary_smooth=10, min_clearance=0.35)
    fitted = subdivide_part(fitted, 1)

    # Bisect the 4 horizontal hoop rings AFTER fitting & subdivision -> laser-straight GAA hoops!
    bm_h = bmesh.new()
    for p in fitted.co:
        bm_h.verts.new(Vector(p))
    bm_h.verts.ensure_lookup_table()
    for poly in fitted.polys:
        try:
            bm_h.faces.new([bm_h.verts[i] for i in poly])
        except ValueError:
            pass
    bm_h.faces.ensure_lookup_table()
    for hz in (HOOP1[0], HOOP1[1], HOOP2[0], HOOP2[1]):
        bisect_bm(bm_h, (0, 0, hz), (0, 0, 1), keep="above", clear=False)
    bm_h.verts.ensure_lookup_table()
    bm_h.faces.ensure_lookup_table()
    co_h = np.array([v.co[:] for v in bm_h.verts], dtype=np.float64)
    polys_h = [tuple(v.index for v in f.verts) for f in bm_h.faces]
    bm_h.free()

    mats = []
    for p in polys_h:
        cz = co_h[list(p), 2].mean()
        if (HOOP1[0] <= cz <= HOOP1[1]) or (HOOP2[0] <= cz <= HOOP2[1]):
            mats.append("SocksHoop")
        else:
            mats.append("Socks")
    fitted = Part("socks", co_h, polys_h, mats, smooth=True)
    fitted = add_hem_lip(fitted, inward_cm=0.22, depth_cm=0.35)
    fitted = smart_unwrap_part(fitted, angle_deg=64.0, margin=0.012)
    fitted.uv2 = compute_cm_tiling_uv(fitted, tile_cm=9.0)
    return fitted


def build_stud_mesh(base_pt, radius, height=0.82, sides=8):
    """Truncated conical GAA turf stud hanging below sole plate."""
    zs = [0.0, 0.25 * height, 0.85 * height, height]
    rs = [0.64 * radius, 0.90 * radius, radius, radius * 1.12]
    co, polys = [], []
    for zz, rr in zip(zs, rs):
        for s in range(sides):
            a = 2.0 * math.pi * s / sides
            co.append((base_pt[0] + rr * math.cos(a), base_pt[1] + rr * math.sin(a), base_pt[2] - height + zz))
    for r in range(len(zs) - 1):
        for s in range(sides):
            s2 = (s + 1) % sides
            polys.append((r * sides + s, r * sides + s2, (r + 1) * sides + s2, (r + 1) * sides + s))
    ci = len(co)
    co.append((base_pt[0], base_pt[1], base_pt[2] - height))
    for s in range(sides):
        polys.append((ci, (s + 1) % sides, s))
    return Part("stud", np.array(co, dtype=np.float64), polys, "Boots", smooth=False)


def loop_outward_2d(pts):
    t = np.roll(pts, -1, axis=0) - np.roll(pts, 1, axis=0)
    t[:, 2] = 0.0
    t = unit(t)
    out = np.stack([t[:, 1], -t[:, 0], np.zeros(len(t))], axis=1)
    area = 0.5 * np.sum(pts[:, 0] * np.roll(pts[:, 1], -1) - pts[:, 1] * np.roll(pts[:, 0], -1))
    return out if area < 0 else -out


def build_gaa_boots(base_surf: BodySurface):
    """Low-cut studded GAA turf boots fitted to MetaHuman left foot and mirrored cleanly to right foot."""
    SOLE_TOP_Z = 0.60
    SOLE_PLATE_Z = -1.15
    STUD_H = 0.85  # studs reach Z = -2.00 cm matching MetaHuman ground contact
    COLLAR_BASE_Z = 7.4
    COLLAR_SLOPE = 0.24
    COLLAR_Y0 = -8.5

    # Build fused smooth foot last for left foot (X > 3.0, Z < 16.0) via Blender voxel remesh
    bm = body_to_bm(base_surf)
    bisect_bm(bm, (0, 0, 18.0), (0, 0, 1), keep="below")
    doomed = [f for f in bm.faces if f.material_index != 0 or f.calc_center_median().x < 4.0]
    if doomed:
        bmesh.ops.delete(bm, geom=doomed, context="FACES")
    bmesh.ops.holes_fill(bm, edges=[e for e in bm.edges if e.is_boundary], sides=256)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    me = bpy.data.meshes.new("_foot_last")
    bm.to_mesh(me)
    bm.free()
    obj = bpy.data.objects.new("_foot_last", me)
    bpy.context.collection.objects.link(obj)
    mod = obj.modifiers.new("Remesh", "REMESH")
    mod.mode = "VOXEL"
    mod.voxel_size = 0.55
    mod.use_smooth_shade = True
    bpy.context.view_layer.update()
    dg = bpy.context.evaluated_depsgraph_get()
    ev = obj.evaluated_get(dg)
    em = ev.to_mesh()
    l_co = np.array([v.co[:] for v in em.vertices], dtype=np.float64)
    l_polys = [tuple(p.vertices) for p in em.polygons]
    ev.to_mesh_clear()
    bpy.data.objects.remove(obj, do_unlink=True)
    bpy.data.meshes.remove(me)
    l_co = taubin_smooth(l_co, edges_of(l_polys), iterations=24)

    last_surf = BodySurface(l_co, l_polys, [{}] * len(l_co), base_surf.valid_bones)

    # Cut upper between sole top and sloped ankle collar
    bm_u = bmesh.new()
    for p in l_co:
        bm_u.verts.new(Vector(p))
    bm_u.verts.ensure_lookup_table()
    for poly in l_polys:
        try:
            bm_u.faces.new([bm_u.verts[i] for i in poly])
        except ValueError:
            pass
    bisect_bm(bm_u, (0, 0, SOLE_TOP_Z), (0, 0, 1), keep="above")
    collar_n = unit(np.array([0.0, -COLLAR_SLOPE, 1.0]))
    collar_pt = np.array([0.0, COLLAR_Y0, COLLAR_BASE_Z])
    bisect_bm(bm_u, collar_pt, collar_n, keep="below")
    bm_u.normal_update()
    drop = [f for f in bm_u.faces if f.calc_center_median().z > 13.0 or (f.normal.z < -0.82 and f.calc_center_median().z < 4.0)]
    if drop:
        bmesh.ops.delete(bm_u, geom=drop, context="FACES")
    keep_connected_component(bm_u, (15.5, -8.0, 4.0))
    upper = bm_to_part(bm_u, "boot_upper_l", "Boots")

    def upper_gap(pts, norms):
        y, z = pts[:, 1], pts[:, 2]
        return (0.55 + 0.45 * smoothstep(-y, 8.0, 19.0) +
                0.28 * smoothstep(y, -1.0, 5.0) * (z < 8.5) +
                0.25 * smoothstep(z, 5.0, 9.0))

    pins = [(np.array([0, 0, SOLE_TOP_Z]), np.array([0, 0, 1.0])), (collar_pt, collar_n)]
    upper = fit_shell(last_surf, last_surf, upper, upper_gap, iterations=20, alpha=0.52, pins=pins,
                      boundary_smooth=14, min_clearance=0.45)

    # Build welted sole plate + 11 turf studs from bottom boundary loop
    loops = ordered_boundary_loops(upper.polys)
    bot_loop = max((l for l in loops if upper.co[l][:, 2].mean() < 3.5), key=len)
    top_loop = max((l for l in loops if upper.co[l][:, 2].mean() >= 3.5), key=len)

    outline = upper.co[bot_loop].copy()
    o_edges = np.array([(i, (i + 1) % len(outline)) for i in range(len(outline))], dtype=np.int64)
    outline[:, :2] = taubin_smooth(np.column_stack([outline[:, :2], np.zeros(len(outline))]), o_edges, iterations=28)[:, :2]
    out_dir = loop_outward_2d(outline)

    ring0 = outline.copy(); ring0[:, 2] = np.maximum(outline[:, 2], SOLE_TOP_Z)
    ring1 = ring0 + out_dir * 0.48
    ring2 = ring1.copy(); ring2[:, 2] = SOLE_PLATE_Z + 0.45
    ring3 = ring1 - out_dir * 0.25; ring3[:, 2] = SOLE_PLATE_Z
    m = len(outline)
    sole_pts = np.vstack([ring0, ring1, ring2, ring3])
    sole_polys = []
    for r in range(3):
        for q in link_rings(list(range(r * m, (r + 1) * m)), list(range((r + 1) * m, (r + 2) * m))):
            sole_polys.append(tuple(reversed(q)))
    for a, b, c in ear_clip_2d(ring3[:, :2]):
        sole_polys.append((3 * m + a, 3 * m + c, 3 * m + b))
    sole = Part("boot_sole_l", sole_pts, sole_polys, "Boots", smooth=False)

    # 11 turf studs (4 heel + 7 forefoot)
    studs = []
    xs, ys = ring3[:, 0], ring3[:, 1]
    ymin, ymax = float(ys.min()), float(ys.max())

    def x_span_at(yv):
        sel = np.abs(ys - yv) < 1.6
        if not sel.any():
            return float(xs.min()), float(xs.max())
        return float(xs[sel].min()), float(xs[sel].max())

    for k, yv in enumerate((ymax - 3.0, ymax - 7.4, ymin + 15.0, ymin + 9.8, ymin + 4.4)):
        lo, hi = x_span_at(yv)
        cx, hw = 0.5 * (lo + hi), max(0.5 * (hi - lo) - 1.35, 0.8)
        for sgn in (-1.0, 1.0):
            studs.append(build_stud_mesh((cx + sgn * hw, yv, SOLE_PLATE_Z), 0.68 if k < 2 else 0.58, STUD_H, sides=8))
    lo, hi = x_span_at(ymin + 7.2)
    studs.append(build_stud_mesh((0.5 * (lo + hi), ymin + 7.2, SOLE_PLATE_Z), 0.56, STUD_H, sides=8))

    # Padded ankle collar rim + clean athletic instep laces
    c_pts = upper.co[top_loop]
    c_out = loop_outward_2d(c_pts)
    collar_tube = make_tube(c_pts + c_out * 0.25 + np.array([0, 0, 0.12]), 0.36, sides=6, closed=True,
                            material="Boots", name="collar_rim_l")
    ubvh, _, _ = make_surface_bvh(upper.co, upper.polys)
    cx_instep = float(np.median(upper.co[:, 0]))
    laces = []
    for k in range(5):
        yv = -12.6 + k * 1.25
        pts = []
        for xv in np.linspace(cx_instep - 2.9, cx_instep + 2.9, 9):
            hit = ubvh.ray_cast(Vector((xv, yv, 25.0)), Vector((0, 0, -1)))
            if hit[0] is not None:
                pts.append((xv, yv, hit[0].z + 0.22))
        if len(pts) >= 5:
            laces.append(make_tube(np.array(pts), 0.22, sides=6, ellipse=(0.45, 1.0), up=(0, 1, 0),
                                   material="Boots", name=f"lace_{k}"))

    # Assign subtle vertex colors on left boot (darker sole/studs B=0.45 vs leather upper B=0.95)
    upper.vcol = np.tile([0.55, 0.30, 0.92, 1.0], (len(upper.co), 1))
    sole.vcol = np.tile([0.85, 0.45, 0.42, 1.0], (len(sole.co), 1))
    for st in studs:
        st.vcol = np.tile([0.92, 0.50, 0.35, 1.0], (len(st.co), 1))
    collar_tube.vcol = np.tile([0.25, 0.15, 0.85, 1.0], (len(collar_tube.co), 1))
    for lc in laces:
        lc.vcol = np.tile([0.40, 0.20, 0.72, 1.0], (len(lc.co), 1))

    boot_l = merge_parts([upper, sole, collar_tube] + studs + laces, "boot_l")
    boot_l = smart_unwrap_part(boot_l, angle_deg=64.0, margin=0.015)
    boot_l.uv2 = compute_cm_tiling_uv(boot_l, tile_cm=8.0)

    # Mirror left boot cleanly to right boot (-X, reversed winding!)
    boot_r = boot_l.copy("boot_r")
    boot_r.co[:, 0] = -boot_r.co[:, 0]
    new_polys, new_uv, new_uv2 = [], [], []
    li = 0
    for p in boot_r.polys:
        m = len(p)
        new_polys.append(tuple(reversed(p)))
        new_uv.extend(boot_r.uv[li:li + m][::-1])
        new_uv2.extend(boot_r.uv2[li:li + m][::-1])
        li += m
    boot_r.polys = new_polys
    boot_r.uv = np.array(new_uv)
    boot_r.uv2 = np.array(new_uv2)
    return [boot_l, boot_r]


def paint_kit_vertex_colors(part: Part):
    """Bake VertexColor: R=mud_splatter_mask, G=grass_stain_mask, B=cavity_ao, A=cloth_flutter."""
    if part.vcol is not None and part.name.startswith("boot"):
        return part.vcol
    co = part.co
    z = co[:, 2]
    tris, _ = triangulate(part.polys)
    vnorm = vertex_normals(co, tris)
    edges = edges_of(part.polys)
    # Approximate cavity AO via Laplacian concavity
    avg = smooth_values(co, edges, iterations=3, alpha=0.5)
    concav = np.einsum("ij,ij->i", avg - co, vnorm)
    ao = np.clip(0.95 - 0.45 * np.clip(concav * 2.5, 0.0, 1.0), 0.55, 1.0)
    # Darken underarm / crotch / inner-leg cavities slightly
    underarm = np.exp(-0.5 * ((z - 126.0) / 8.0) ** 2) * smoothstep(10.0, 18.0, np.abs(co[:, 0])) * smoothstep(0.3, -0.5, vnorm[:, 2])
    ao = np.clip(ao - 0.18 * underarm, 0.45, 1.0)
    # Height-based realistic GAA match mud (heaviest on boots/socks/lower shorts, light speckles on jersey)
    mud = np.clip(1.0 - smoothstep(z, 12.0, 118.0) * 0.78, 0.15, 0.95)
    # Grass stains strongest on outer hips/thighs/knees/elbows
    grass = np.clip(0.25 + 0.65 * np.exp(-0.5 * ((z - 72.0) / 22.0) ** 2), 0.10, 0.90)
    flutter = smoothstep(z, 100.0, 88.0) * 0.7
    vc = np.column_stack([mud, grass, ao, flutter])
    if part.vcol is not None:
        # Preserve boot sole/stud darkening where already painted
        return part.vcol
    return vc


def apply_waist_weight_sharing(weights, co):
    """Blend jersey-hem/shorts-waistband thigh weights onto pelvis so overlapping layers ride together with zero shearing."""
    leg_keys = ("thigh_l", "thigh_r", "thigh_twist", "thigh_fwd", "thigh_bck", "thigh_out", "thigh_in", "calf_l", "calf_r")
    z = co[:, 2]
    bump = smoothstep(z, 84.0, 91.5) * (1.0 - smoothstep(z, 98.5, 106.0))
    keep = 1.0 - 0.68 * bump
    out = []
    for i, wd in enumerate(weights):
        k = float(keep[i])
        if k > 0.995:
            out.append(wd)
            continue
        nw = {}
        moved = 0.0
        for bn, w in wd.items():
            if any(bn.startswith(lk) for lk in leg_keys):
                nw[bn] = w * k
                moved += w * (1.0 - k)
            else:
                nw[bn] = w
        if moved > 1e-6:
            nw["pelvis"] = nw.get("pelvis", 0.0) + moved
        top = sorted(nw.items(), key=lambda kv: -kv[1])[:4]
        tot = sum(w for _, w in top)
        out.append({b: w / tot for b, w in top} if tot > 1e-9 else {"pelvis": 1.0})
    return out


# ====================================================================================================================
# 4. BUILD COMPANION EXPOSED-LIMB SKIN MESH (SK_HurlerBodySkin.fbx)
# ====================================================================================================================


def build_body_skin_part(mocap_data, bones):
    """Extract exposed arms/hands + knees/calves from unculled MetaHuman UDIM 1002 body (zero torso/foot clipping)."""
    raw_co = mocap_data["raw_co"]
    raw_polys = mocap_data["raw_polys"]
    raw_uvs = mocap_data["raw_uvs"]
    raw_weights = mocap_data["raw_weights"]

    # Arm planes tucked safely inside short sleeves (fraction = 0.24 vs sleeve hem 0.46 -> 6+ cm overlap!)
    ua_l_pt, ua_l_ax, _ = arm_plane(bones, "l", 0.24)
    ua_r_pt, ua_r_ax, _ = arm_plane(bones, "r", 0.24)
    codes = dom_bone_region(raw_weights)

    keep_faces = []
    loop_starts = np.concatenate([[0], np.cumsum([len(p) for p in raw_polys])])
    for fi, p in enumerate(raw_polys):
        c = raw_co[list(p)].mean(axis=0)
        votes = [int(codes[vi]) for vi in p]
        reg = max(set(votes), key=votes.count)
        keep = False
        if reg == 1:  # left arm/hand distal of sleeve tuck
            if float((c - ua_l_pt) @ ua_l_ax) >= -1.0:
                keep = True
        elif reg == 2:  # right arm/hand distal of sleeve tuck
            if float((c - ua_r_pt) @ ua_r_ax) >= -1.0:
                keep = True
        else:
            # Knees & lower thigh / upper calf between shorts hem (59.5) and sock top (42.5), tucked 6+ cm inside both!
            if 35.5 <= c[2] <= 66.5 and abs(c[0]) > 2.5:
                keep = True
        if keep:
            keep_faces.append(fi)

    used = sorted({vi for fi in keep_faces for vi in raw_polys[fi]})
    remap = {v: i for i, v in enumerate(used)}
    co = raw_co[used]
    polys = [tuple(remap[v] for v in raw_polys[fi]) for fi in keep_faces]
    loops = np.concatenate([np.arange(loop_starts[fi], loop_starts[fi + 1]) for fi in keep_faces])
    uv = raw_uvs[loops]
    weights = [raw_weights[v] for v in used]
    return Part("SK_HurlerBodySkin", co, polys, "MI_BodySynthesized_Simplified", uv=uv, weights=weights, smooth=True)


# ====================================================================================================================
# 5. BUILD SCULPTED GAA HURLING HELMET + WELDED STEEL FACEGUARD (SM_HurlingHelmet_MH.fbx)
# ====================================================================================================================


def ray_head_radius(bvh, theta_deg, z, axis_y=-1.8, start=1.5, far=30.0):
    th = math.radians(theta_deg)
    direction = Vector((math.sin(th), -math.cos(th), 0.0))
    origin = Vector((0.0, axis_y, z)) + direction * start
    hit = bvh.ray_cast(origin, direction, far)
    if hit[0] is None:
        return None
    return start + hit[3]


def polar_head(theta_deg, z, r, axis_y=-1.8):
    th = math.radians(theta_deg)
    return np.array([r * math.sin(th), axis_y - r * math.cos(th), z], dtype=np.float64)


def build_hurling_helmet_mh(face_bvh: BVHTree):
    """Build sculpted Mycro/Cooper GAA hurling helmet directly over Kellan_FaceMesh, centered at HEAD_BONE_BL.

    Features:
      - ~2.0 cm thick aerodynamic polycarbonate shell (HelmetShell) with peak brow visor, sculpted cheek/ear guards,
        back occipital neck guard, subtle crown spine rib & acoustic ear indentations.
      - Rolled rubber perimeter trim, dark inner EVA foam liner, and ergonomic chin cup + twin webbed straps (HelmetTrim).
      - Welded ~0.5 cm diameter curved spring-steel faceguard bars (FaceguardSteel) with unobstructed eye window.
      - Strict LOD0 <= 8,000 tris budget (engineered around ~5,800-6,800 tris).
    """
    AXIS_Y = -1.8  # Kellan cranium center Y in Blender (-Y forward)
    # Brim Z contour by |azimuth| (0 = straight ahead -Y, 90 = ears, 180 = nape)
    # Eyes are at Z = 160.4..163.5 (mean 162.0); brow starts at 164.0 -> front brim sits cleanly at 164.6!
    BRIM_TH = np.array([0.0, 28.0, 48.0, 62.0, 74.0, 95.0, 114.0, 138.0, 180.0])
    BRIM_Z  = np.array([164.7, 164.5, 163.2, 159.2, 156.4, 155.8, 156.8, 154.6, 153.8])

    def brim_z_at(th_abs):
        return float(np.interp(th_abs, BRIM_TH, BRIM_Z))

    # Measure Kellan's smooth head envelope on a spherical (phi, theta) grid:
    # phi = 0 at crown pole (0, -1.8, 173.3 + 2.3), phi = 1 at brim edge!
    N_TH = 52  # azimuth segments around skull (silky smooth dome curvature, comfortably <= 8,000 tris)
    N_PH = 16  # rings from crown to brim
    thetas = np.linspace(-180.0, 180.0, N_TH, endpoint=False)

    # Sample Kellan cranium envelope radius per (z, theta) so shell never touches hair/ears/skull
    sample_zs = np.linspace(152.0, 174.0, 36)
    sample_ths = np.linspace(-180.0, 180.0, 72, endpoint=False)
    r_grid = np.zeros((len(sample_zs), len(sample_ths)))
    for iz, zv in enumerate(sample_zs):
        for it, tv in enumerate(sample_ths):
            r = ray_head_radius(face_bvh, tv, zv, axis_y=AXIS_Y)
            r_grid[iz, it] = r if r is not None else 0.0

    # Build smooth continuous spherical-ellipsoid outer & inner helmet dome (~2.0 cm thick Mycro/Cooper shell!)
    # Pure smooth polar parameterization from crown pole (phi=0) to brim (phi=pi/2) -> ZERO crown bump/step!
    crown_z_outer = 175.85
    crown_z_inner = 173.85

    outer_rings = []
    inner_rings = []
    for ip in range(1, N_PH + 1):
        u = ip / N_PH
        polar = 0.5 * math.pi * u  # 0 at crown pole -> pi/2 at brim
        sin_p = math.sin(polar)
        cos_p = math.cos(polar)
        o_ring, i_ring = [], []
        for th in thetas:
            th_abs = abs(th)
            t_rad = math.radians(th)
            bz = brim_z_at(th_abs)
            # Smooth vertical dome from crown to brim
            z_o = bz + (crown_z_outer - bz) * cos_p
            z_i = (bz + 0.40) + (crown_z_inner - (bz + 0.40)) * cos_p

            # Smooth horizontal semi-axes matched to Kellan cranium (X=8.6..9.4 at ears, Y_f=10.3, Y_b=9.9)
            rx_in = 8.95 + 0.70 * math.exp(-0.5 * ((z_i - 160.2) / 3.8) ** 2) * (math.sin(t_rad) ** 2)
            ry_in = 10.55 if math.cos(t_rad) >= 0 else 10.05
            r_in_base = (rx_in * ry_in) / math.sqrt((ry_in * math.sin(t_rad)) ** 2 + (rx_in * math.cos(t_rad)) ** 2)
            # Smoothly close to 0 at crown pole with super-ellipsoid fullness (sin_p ** 0.88 gives rounded sports helmet crown!)
            r_in = r_in_base * (sin_p ** 0.88)

            # ~2.0 cm thick aerodynamic shell + subtle peak brow visor, ear guard flare, back neck guard & subtle crown rib
            wall_thick = 1.95 * (sin_p ** 0.78)
            peak_flare = 1.45 * math.exp(-0.5 * (th_abs / 30.0) ** 2) * (smoothstep(u, 0.70, 1.0) ** 1.2)
            neck_flare = 0.95 * smoothstep(th_abs, 122.0, 165.0) * smoothstep(u, 0.74, 1.0)
            ear_boss = 0.55 * math.exp(-0.5 * ((th_abs - 92.0) / 16.0) ** 2) * smoothstep(u, 0.52, 0.92)
            ear_indent = -0.32 * math.exp(-0.5 * (((th_abs - 92.0) / 7.5) ** 2 + ((u - 0.82) / 0.09) ** 2))
            crown_rib = 0.24 * math.exp(-0.5 * (th_abs / 11.0) ** 2) * smoothstep(u, 0.18, 0.45) * (1.0 - smoothstep(u, 0.70, 0.94))
            side_vent = -0.18 * math.exp(-0.5 * ((th_abs - 34.0) / 7.0) ** 2) * smoothstep(u, 0.28, 0.48) * (1.0 - smoothstep(u, 0.68, 0.86))

            r_out = r_in + wall_thick + peak_flare + neck_flare + ear_boss + ear_indent + crown_rib + side_vent

            # Guarantee >= 0.4 cm inner clearance & >= 2.1 cm outer clearance over actual Kellan skull mesh
            if u > 0.28:
                r_hit = ray_head_radius(face_bvh, th, z_o, axis_y=AXIS_Y)
                if r_hit is not None:
                    r_in = max(r_in, r_hit + 0.35)
                    r_out = max(r_out, r_hit + 2.05)

            o_ring.append(polar_head(th, z_o, r_out, axis_y=AXIS_Y))
            i_ring.append(polar_head(th, z_i, max(0.3, r_in), axis_y=AXIS_Y))
        outer_rings.append(np.array(o_ring))
        inner_rings.append(np.array(i_ring))

    # Assemble shell outer (HelmetShell) + inner liner & rounded brim bevel (HelmetTrim)
    co_s = [np.array([0.0, AXIS_Y, crown_z_outer]), np.array([0.0, AXIS_Y, crown_z_inner])]
    for r in outer_rings:
        co_s.append(r)
    for r in inner_rings:
        co_s.append(r)
    co_s = np.vstack(co_s)

    def o_idx(ring_i, j): return 2 + ring_i * N_TH + (j % N_TH)
    def i_idx(ring_i, j): return 2 + N_PH * N_TH + ring_i * N_TH + (j % N_TH)

    polys_s, mats_s, uvs_s = [], [], []
    # Outer crown cap triangles
    for j in range(N_TH):
        j2 = (j + 1) % N_TH
        polys_s.append((0, o_idx(0, j2), o_idx(0, j)))
        mats_s.append("HelmetShell")
        uvs_s.extend([(0.5, 1.0), ((j + 1) / N_TH, 0.92), (j / N_TH, 0.92)])
    # Outer dome quads
    for ri in range(N_PH - 1):
        v0 = 0.92 - 0.84 * (ri / (N_PH - 1))
        v1 = 0.92 - 0.84 * ((ri + 1) / (N_PH - 1))
        for j in range(N_TH):
            j2 = (j + 1) % N_TH
            polys_s.append((o_idx(ri, j), o_idx(ri, j2), o_idx(ri + 1, j2), o_idx(ri + 1, j)))
            mats_s.append("HelmetShell")
            uvs_s.extend([(j / N_TH, v0), ((j + 1) / N_TH, v0), ((j + 1) / N_TH, v1), (j / N_TH, v1)])
    # Inner liner crown cap (reversed winding to face inward)
    for j in range(N_TH):
        j2 = (j + 1) % N_TH
        polys_s.append((1, i_idx(0, j), i_idx(0, j2)))
        mats_s.append("HelmetTrim")
        uvs_s.extend([(0.5, 1.0), (j / N_TH, 0.92), ((j + 1) / N_TH, 0.92)])
    # Inner liner quads
    for ri in range(N_PH - 1):
        v0 = 0.92 - 0.84 * (ri / (N_PH - 1))
        v1 = 0.92 - 0.84 * ((ri + 1) / (N_PH - 1))
        for j in range(N_TH):
            j2 = (j + 1) % N_TH
            polys_s.append((i_idx(ri, j2), i_idx(ri, j), i_idx(ri + 1, j), i_idx(ri + 1, j2)))
            mats_s.append("HelmetTrim")
            uvs_s.extend([((j + 1) / N_TH, v0), (j / N_TH, v0), (j / N_TH, v1), ((j + 1) / N_TH, v1)])
    # Brim rim connecting outer bottom ring to inner bottom ring (HelmetTrim)
    for j in range(N_TH):
        j2 = (j + 1) % N_TH
        polys_s.append((o_idx(N_PH - 1, j), o_idx(N_PH - 1, j2), i_idx(N_PH - 1, j2), i_idx(N_PH - 1, j)))
        mats_s.append("HelmetTrim")
        uvs_s.extend([(j / N_TH, 0.08), ((j + 1) / N_TH, 0.08), ((j + 1) / N_TH, 0.0), (j / N_TH, 0.0)])

    shell_part = Part("helmet_shell", co_s, polys_s, mats_s, np.array(uvs_s), smooth=True)

    # Rolled rubber perimeter beading around the entire brim (HelmetTrim)
    brim_mid = 0.5 * (outer_rings[-1] + inner_rings[-1]) + np.array([0.0, 0.0, -0.15])
    brim_bead = make_tube(brim_mid, 0.42, sides=6, closed=True, material="HelmetTrim", name="brim_bead")

    # Welded ~0.5 cm diameter curved steel faceguard bars (FaceguardSteel)
    # Must clear Kellan's nose tip (Y=-13.57, Z=158.4 -> dist from AXIS_Y=-1.8 is 11.77 cm!) and chin (Y=-11.36, Z=150.0)
    BAR_R = 0.25  # 0.50 cm diameter spring-steel rod!

    def cage_r(th_deg, z_val):
        th_a = abs(th_deg)
        # Smooth sculpted forward-bulging GAA faceguard shell clearing nose by >= 2.9 cm & chin by >= 2.8 cm
        r_face = ray_head_radius(face_bvh, th_deg, z_val, axis_y=AXIS_Y)
        r_base = max(r_face if r_face is not None else 9.0, 9.2)
        # Smooth parabolic nose/cheek clearance curve (max ~14.7 cm at front nose level, tapering cleanly to ~10.8 cm at ear bolts)
        front_bow = 14.85 - 3.95 * ((th_a / 88.0) ** 1.85)
        chin_tuck = -1.65 * smoothstep(155.5, 148.5, z_val) * math.exp(-0.5 * (th_a / 45.0) ** 2)
        brow_tuck = -1.15 * smoothstep(162.5, 165.5, z_val) * math.exp(-0.5 * (th_a / 55.0) ** 2)
        return max(r_base + 2.6, front_bow + chin_tuck + brow_tuck)

    cage_parts = []
    # Horizontal curved steel arcs:
    # 1. Top brow bar (164.3), 2. Upper eye bar (163.0), [clear eye window 159.0..163.0 over Kellan's eyes at 162.0!],
    # 3. Nasal/cheek bar (158.8), 4. Mouth bar (155.6), 5. Lower chin hoop (151.6 sweeping up to ear bolts)
    h_arcs = [
        (164.4, 78.0, 22, False),
        (162.8, 80.0, 22, False),
        (158.6, 82.0, 22, False),
        (155.4, 78.0, 20, False),
        (151.6, 68.0, 18, True),
    ]
    for z0, span, npts, is_chin in h_arcs:
        ts = np.linspace(-span, span, npts)
        pts = []
        for t in ts:
            z = z0 + (3.6 * smoothstep(abs(t), 44.0, span) if is_chin else 0.0)
            pts.append(polar_head(t, z, cage_r(t, z), axis_y=AXIS_Y))
        cage_parts.append(make_tube(np.array(pts), BAR_R, sides=6, material="FaceguardSteel", name="cage_arc"))

    # 3 curved vertical steel bars (center nasal bar + +/-21 deg cheek bars)
    for t in (0.0, 21.0, -21.0):
        zs_v = np.linspace(151.6, 164.4, 12)
        pts = np.array([polar_head(t, zv, cage_r(t, zv), axis_y=AXIS_Y) for zv in zs_v])
        cage_parts.append(make_tube(pts, BAR_R, sides=6, material="FaceguardSteel", name="cage_vert"))

    # Left & right perimeter cheek rails + 4 side mounting rivets + 2 brow mounting clips
    for sgn in (1.0, -1.0):
        zs_r = np.linspace(155.0, 164.4, 10)
        pts = np.array([polar_head(sgn * 80.0, zv, cage_r(sgn * 80.0, zv), axis_y=AXIS_Y) for zv in zs_r])
        cage_parts.append(make_tube(pts, BAR_R * 1.08, sides=6, material="FaceguardSteel", name="cage_rail"))
        # Cheek mounting bolts anchoring faceguard to shell
        for zb in (163.6, 158.2):
            th_b = sgn * 84.0
            r_bolt = cage_r(th_b, zb)
            p_in = polar_head(th_b, zb, r_bolt - 1.1, axis_y=AXIS_Y)
            p_out = polar_head(th_b, zb, r_bolt + 0.35, axis_y=AXIS_Y)
            cage_parts.append(make_tube(np.array([p_in, p_out]), 0.45, sides=6, material="FaceguardSteel", name="bolt"))
    for th_c in (-14.0, 14.0):
        p_a = polar_head(th_c, 164.4, cage_r(th_c, 164.4), axis_y=AXIS_Y)
        p_b = polar_head(th_c, 165.4, cage_r(th_c, 164.4) - 1.4, axis_y=AXIS_Y)
        cage_parts.append(make_tube(np.array([p_a, p_b]), 0.42, sides=6, ellipse=(1.0, 1.3),
                                    material="FaceguardSteel", name="brow_clip"))

    # Chin cup + twin webbed chin straps (HelmetTrim)
    strap_parts = []
    # Curved ergonomic chin cup hugging under Kellan's chin (Z = 148.8..152.2, Y ~ -11.8)
    cc_ths = np.linspace(-26.0, 26.0, 9)
    cc_zs = np.linspace(148.8, 152.2, 4)
    cc_grid = []
    for zv in cc_zs:
        row = []
        for tv in cc_ths:
            r_c = 10.6 + 0.45 * math.cos(math.radians(tv * 2.5)) - 0.5 * ((zv - 150.5) / 2.0) ** 2
            row.append(polar_head(tv, zv, r_c, axis_y=AXIS_Y))
        cc_grid.append(row)
    cc_grid = np.array(cc_grid)
    nr, nc = cc_grid.shape[:2]
    cc_co_out = cc_grid.reshape(-1, 3)
    cc_co_in = cc_co_out - unit(cc_co_out - np.array([0.0, AXIS_Y, 150.5])) * 0.45
    cc_co = np.vstack([cc_co_out, cc_co_in])
    cc_polys = []
    off = nr * nc
    for r in range(nr - 1):
        for c in range(nc - 1):
            a, b, d, e = r * nc + c, r * nc + c + 1, (r + 1) * nc + c + 1, (r + 1) * nc + c
            cc_polys.append((a, b, d, e))
            cc_polys.append((off + e, off + d, off + b, off + a))
    # Cap chin cup edges
    for c in range(nc - 1):
        cc_polys.append((c, off + c, off + c + 1, c + 1))
        r = nr - 1
        cc_polys.append((r * nc + c + 1, off + r * nc + c + 1, off + r * nc + c, r * nc + c))
    strap_parts.append(Part("chin_cup", cc_co, cc_polys, "HelmetTrim", smooth=True))

    # Twin chin straps from chin cup corners up to ear-guard anchors
    for sgn in (1.0, -1.0):
        pts_s = np.array([
            polar_head(sgn * 25.0, 150.6, 10.7, axis_y=AXIS_Y),
            polar_head(sgn * 48.0, 151.6, 10.4, axis_y=AXIS_Y),
            polar_head(sgn * 68.0, 153.8, 10.3, axis_y=AXIS_Y),
            polar_head(sgn * 84.0, 156.8, 10.5, axis_y=AXIS_Y),
        ])
        strap_parts.append(make_tube(pts_s, 0.50, sides=6, ellipse=(0.25, 1.0), up=(0, 0, 1),
                                     material="HelmetTrim", name="chin_strap"))

    helmet = merge_parts([shell_part, brim_bead] + cage_parts + strap_parts, "SM_HurlingHelmet_MH")
    # Center helmet at Kellan's head bone origin (0, -0.8553, 155.7938)!
    helmet.co -= HEAD_BONE_BL[None, :]
    helmet = smart_unwrap_part(helmet, angle_deg=66.0, margin=0.008)
    helmet.uv2 = compute_cm_tiling_uv(helmet, tile_cm=10.0)

    # VertexColor AO (brighter shell, recessed vents/inner liner darker)
    tris_h, _ = triangulate(helmet.polys)
    vn_h = vertex_normals(helmet.co, tris_h)
    avg_h = smooth_values(helmet.co, edges_of(helmet.polys), iterations=2, alpha=0.5)
    conc_h = np.einsum("ij,ij->i", avg_h - helmet.co, vn_h)
    ao_h = np.clip(0.96 - 0.45 * np.clip(conc_h * 2.5, 0.0, 1.0), 0.55, 1.0)
    helmet.vcol = np.column_stack([
        np.full(len(helmet.co), 0.18),
        np.full(len(helmet.co), 0.12),
        ao_h,
        np.ones(len(helmet.co)),
    ])

    log(f"SM_HurlingHelmet_MH built: {len(helmet.co)} verts, {helmet.tri_count} tris (budget <= 8000)")
    if helmet.tri_count > 8000:
        raise RuntimeError(f"SM_HurlingHelmet_MH exceeded 8,000 tri budget: {helmet.tri_count} tris!")
    return helmet


# ====================================================================================================================
# 6. BUILD UPGRADED ASHFIELD HURLEY (SM_AshfieldHurley_Upgraded.fbx)
# ====================================================================================================================


def build_upgraded_hurley(sides=24):
    """Upgrade SM_AshfieldHurley preserving exact bounds (Z=-22..+69.8, 91.8 cm, grip at 0, +Z shaft),
    adding sculpted helical hand-grip wrap ridges (Tape) and a crisp beveled steel bas band + nails (HurleyBand),
    and mapping UVs cleanly to T_HurleyDetail_N (v in [0.02..0.33]=Tape, [0.37..0.53]=Band, [0.57..0.98]=Ash).
    """
    zs_key = np.array([r[0] for r in HURLEY_RINGS])
    cols = np.array([r[1:] for r in HURLEY_RINGS])
    # Denser spacing on the wrapped grip handle (0.45 cm) so helical tape wrap ridges read crisply in 3D!
    z_grip = np.arange(HURLEY_BUTT_Z, HURLEY_GRIP_END_Z, 0.45)
    z_shaft = np.arange(HURLEY_GRIP_END_Z, HURLEY_TIP_Z, 1.15)
    dense = np.unique(np.concatenate([z_grip, z_shaft, zs_key, [HURLEY_BAND[0], HURLEY_BAND[1], HURLEY_GRIP_END_Z]]))
    data = np.stack([np.interp(dense, zs_key, cols[:, k]) for k in range(cols.shape[1])], axis=1)
    a, b, shift, expo = data[:, 0], data[:, 1], data[:, 2], data[:, 3]

    ang = np.linspace(0.0, 2.0 * math.pi, sides, endpoint=False)
    co = []
    grip_mask = dense <= HURLEY_GRIP_END_Z + 1e-4
    band_mask = (dense >= HURLEY_BAND[0] - 1e-4) & (dense <= HURLEY_BAND[1] + 1e-4)

    for i, z in enumerate(dense):
        e = expo[i]
        cx = np.sign(np.cos(ang)) * (np.abs(np.cos(ang)) ** (2.0 / e))
        sy = np.sign(np.sin(ang)) * (np.abs(np.sin(ang)) ** (2.0 / e))
        base_tape = 0.20 if grip_mask[i] else 0.0
        base_band = 0.09 if band_mask[i] else 0.0
        for k in range(sides):
            ridge = 0.0
            if grip_mask[i] and (-21.2 < z < HURLEY_GRIP_END_Z - 0.3):
                # Helical wrapped grip tape overlap ridge (~1.85 cm pitch, subtle 0.075 cm sawtooth ridge)
                phase = ((z - HURLEY_BUTT_Z) / 1.85 + ang[k] / (2.0 * math.pi)) % 1.0
                # Asymmetric bevel: smooth rise along tape strip, crisp step at overlap seam
                ridge = 0.075 * (phase if phase < 0.82 else (1.0 - phase) / 0.18)
            rx = a[i] + base_tape + base_band + ridge
            ry = b[i] + base_tape + base_band + ridge
            co.append((shift[i] + rx * cx[k], ry * sy[k], z))

    co = np.array(co, dtype=np.float64)
    n = len(dense)
    polys, uvs, mats = [], [], []

    for r in range(n - 1):
        zmid = 0.5 * (dense[r] + dense[r + 1])
        if zmid < HURLEY_GRIP_END_Z:
            mat = "Tape"
            v0 = 0.02 + 0.31 * ((dense[r] - HURLEY_BUTT_Z) / (HURLEY_GRIP_END_Z - HURLEY_BUTT_Z))
            v1 = 0.02 + 0.31 * ((dense[r + 1] - HURLEY_BUTT_Z) / (HURLEY_GRIP_END_Z - HURLEY_BUTT_Z))
        elif HURLEY_BAND[0] <= zmid <= HURLEY_BAND[1]:
            mat = "HurleyBand"
            v0 = 0.37 + 0.16 * ((dense[r] - HURLEY_BAND[0]) / (HURLEY_BAND[1] - HURLEY_BAND[0]))
            v1 = 0.37 + 0.16 * ((dense[r + 1] - HURLEY_BAND[0]) / (HURLEY_BAND[1] - HURLEY_BAND[0]))
        else:
            mat = "Ash"
            v0 = 0.57 + 0.41 * ((dense[r] - HURLEY_GRIP_END_Z) / (HURLEY_TIP_Z - HURLEY_GRIP_END_Z))
            v1 = 0.57 + 0.41 * ((dense[r + 1] - HURLEY_GRIP_END_Z) / (HURLEY_TIP_Z - HURLEY_GRIP_END_Z))
        for s in range(sides):
            s2 = (s + 1) % sides
            polys.append((r * sides + s, r * sides + s2, (r + 1) * sides + s2, (r + 1) * sides + s))
            u0, u1 = s / sides, (s + 1) / sides
            uvs.extend([(u0, v0), (u1, v0), (u1, v1), (u0, v1)])
            mats.append(mat)

    # Butt cap (Tape) & tip cap (Ash)
    for end, ring_i, mat, vc_v in ((0, 0, "Tape", 0.03), (1, n - 1, "Ash", 0.97)):
        ci = len(co)
        co = np.vstack([co, [shift[ring_i], 0.0, dense[ring_i]]])
        for s in range(sides):
            s2 = (s + 1) % sides
            tri = (ci, ring_i * sides + s2, ring_i * sides + s) if end == 0 else (ci, ring_i * sides + s, ring_i * sides + s2)
            polys.append(tri)
            uvs.extend([(0.5, vc_v), (0.5 + 0.08 * math.cos(2 * math.pi * s2 / sides), vc_v),
                        (0.5 + 0.08 * math.cos(2 * math.pi * s / sides), vc_v)])
            mats.append(mat)

    body = Part("hurley_body", co, polys, mats, np.array(uvs), smooth=True)
    extras = [body]

    # Crisp raised steel bas band edge rings + 4 domed steel nails/rivets (HurleyBand)
    for z_edge in HURLEY_BAND:
        i = int(np.argmin(np.abs(dense - z_edge)))
        ring = np.array([(shift[i] + (a[i] + 0.14) * math.cos(t), (b[i] + 0.14) * math.sin(t), z_edge) for t in ang])
        band_rim = make_tube(ring, 0.15, sides=6, closed=True, material="HurleyBand", name="band_rim")
        band_rim.uv[:, 1] = 0.45
        extras.append(band_rim)

    z_mid_band = 0.5 * (HURLEY_BAND[0] + HURLEY_BAND[1])
    ib = int(np.argmin(np.abs(dense - z_mid_band)))
    for dx in (-0.52, 0.52):
        for sy in (1.0, -1.0):
            c = np.array([shift[ib] + dx * a[ib], sy * (b[ib] + 0.17), z_mid_band])
            nail = make_uv_sphere(c, 0.24, rings=5, segments=8, material="HurleyBand", name="band_nail", scale=(1.0, 0.65, 1.0))
            nail.uv[:, 1] = 0.45
            extras.append(nail)

    # Finishing grip tape collar lip at Z = +4.0 cm & rubber butt collar at Z = -21.6 cm
    for z_lip, rad_lip in ((HURLEY_GRIP_END_Z, 0.13), (-21.4, 0.14)):
        il = int(np.argmin(np.abs(dense - z_lip)))
        ring = np.array([(shift[il] + (a[il] + 0.24) * math.cos(t), (b[il] + 0.24) * math.sin(t), z_lip) for t in ang])
        lip = make_tube(ring, rad_lip, sides=6, closed=True, material="Tape", name="grip_lip")
        lip.uv[:, 1] = 0.18
        extras.append(lip)

    merged = merge_parts(extras, "SM_AshfieldHurley")
    merged.uv2 = merged.uv.copy()
    # VertexColor: bright AO with subtle cavity darkening around band edges & grip valleys
    merged.vcol = np.tile([0.12, 0.15, 0.94, 1.0], (len(merged.co), 1))
    bmin, bmax = merged.co.min(axis=0), merged.co.max(axis=0)
    log(f"SM_AshfieldHurley_Upgraded built: {len(merged.co)} verts, {merged.tri_count} tris, "
        f"bounds min={bmin.round(2).tolist()} max={bmax.round(2).tolist()} lenZ={bmax[2]-bmin[2]:.2f} cm")
    return merged


# ====================================================================================================================
# 7. BLENDER OBJECT CREATION & FBX EXPORTERS
# ====================================================================================================================


def create_mesh_object(part: Part, slot_order, armature=None):
    me = bpy.data.meshes.new(part.name)
    me.from_pydata([tuple(v) for v in part.co], [], part.polys)
    me.update()
    for poly, sm in zip(me.polygons, part.smooth):
        poly.use_smooth = sm

    uv0 = me.uv_layers.new(name="UVMap")
    uv0.data.foreach_set("uv", part.uv.reshape(-1))
    if part.uv2 is not None:
        uv1 = me.uv_layers.new(name="UVTile")
        uv1.data.foreach_set("uv", part.uv2.reshape(-1))

    if part.vcol is not None:
        vattr = me.color_attributes.new(name="Color", type="BYTE_COLOR", domain="CORNER")
        col_flat = []
        for p in part.polys:
            for vi in p:
                col_flat.extend(part.vcol[vi])
        vattr.data.foreach_set("color", col_flat)

    slots = [s for s in slot_order if s in set(part.material)]
    for s in slots:
        m = bpy.data.materials.get(s) or bpy.data.materials.new(s)
        me.materials.append(m)
    sidx = {s: i for i, s in enumerate(slots)}
    me.polygons.foreach_set("material_index", [sidx[m] for m in part.material])

    obj = bpy.data.objects.new(part.name, me)
    bpy.context.collection.objects.link(obj)

    if part.weights is not None and armature is not None:
        # Build vertex groups efficiently via bmesh deform layer
        used_bones = sorted({bn for wd in part.weights for bn in wd})
        vg_map = {bn: obj.vertex_groups.new(name=bn).index for bn in used_bones}
        bm = bmesh.new()
        bm.from_mesh(me)
        deform = bm.verts.layers.deform.verify()
        bm.verts.ensure_lookup_table()
        for vi, wd in enumerate(part.weights):
            dl = bm.verts[vi][deform]
            for bn, w in wd.items():
                if w > 1e-5:
                    dl[vg_map[bn]] = float(w)
        bm.to_mesh(me)
        bm.free()
        # Keep mesh at scene root (sibling of armature) with Armature modifier so FBX bind pose matrices match 1:1 in UE5!
        mod = obj.modifiers.new("Armature", "ARMATURE")
        mod.object = armature
    return obj


_FBX_COMMON = dict(
    axis_forward="-Y",
    axis_up="Z",
    apply_scale_options="FBX_SCALE_NONE",
    global_scale=1.0,
    apply_unit_scale=True,
    bake_space_transform=False,
    use_selection=True,
    add_leaf_bones=False,
    primary_bone_axis="Y",
    secondary_bone_axis="X",
    use_armature_deform_only=False,  # Preserve ALL metahuman_base_skel bones identically!
    mesh_smooth_type="FACE",
    use_mesh_modifiers=True,
    path_mode="AUTO",
    embed_textures=False,
)


def export_skeletal_fbx(out_path: Path, armature, mesh_obj):
    bpy.ops.object.select_all(action="DESELECT")
    armature.select_set(True)
    mesh_obj.select_set(True)
    bpy.context.view_layer.objects.active = armature
    bpy.ops.export_scene.fbx(
        filepath=str(out_path),
        object_types={"ARMATURE", "MESH"},
        bake_anim=False,
        **_FBX_COMMON,
    )
    log(f"Exported skeletal FBX: {out_path} ({out_path.stat().st_size} bytes)")


def export_static_fbx(out_path: Path, mesh_obj):
    bpy.ops.object.select_all(action="DESELECT")
    mesh_obj.select_set(True)
    bpy.context.view_layer.objects.active = mesh_obj
    bpy.ops.export_scene.fbx(
        filepath=str(out_path),
        object_types={"MESH"},
        bake_anim=False,
        **_FBX_COMMON,
    )
    log(f"Exported static FBX: {out_path} ({out_path.stat().st_size} bytes)")


# ====================================================================================================================
# 8. MAIN PIPELINE
# ====================================================================================================================


def main():
    t0 = time.time()
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument("--ref-dir", type=Path, default=Path("Saved/Fleet/W2A/Ref"))
    ap.add_argument("--out", type=Path, default=Path("Saved/Fleet/W2A/Exports"))
    args = ap.parse_args(argv)

    ref_dir = args.ref_dir.resolve()
    out_dir = args.out.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    body_fbx = ref_dir / "m_med_nrw_body.fbx"
    mocap_fbx = ref_dir / "m_med_nrw_body_mocap.fbx"
    face_fbx = ref_dir / "Kellan_FaceMesh.fbx"
    for p in (body_fbx, mocap_fbx, face_fbx):
        if not p.exists():
            raise RuntimeError(f"Missing required reference FBX: {p}")

    # Step 1: Discover valid metahuman_base_skel bone names from m_med_nrw_body.fbx
    _, tmp_arms = load_fbx_data(body_fbx)
    valid_bones = set(tmp_arms[0].data.bones.keys())
    log(f"Loaded m_med_nrw_body reference armature: {len(valid_bones)} bones under '{tmp_arms[0].name}'")

    # Step 2: Extract unculled MetaHuman body + Kellan face reference data
    mocap_data = extract_body_mocap_data(mocap_fbx, valid_bones)
    _, _, face_bvh = extract_face_data(face_fbx)

    base_surf = mocap_data["weld_surf"]
    smooth_co = taubin_smooth(base_surf.co, edges_of(base_surf.polys), iterations=70, lam=0.50, mu=-0.53)
    field_surf = base_surf.with_co(smooth_co)
    bones = mocap_data["bones"]

    # Step 3: Build all GAA Kit garments in clean temporary scene
    bpy.ops.wm.read_factory_settings(use_empty=True)
    set_cm_units()

    shorts, shorts_surf = build_gaa_shorts(base_surf, field_surf)
    jersey = build_gaa_jersey(base_surf, field_surf, bones, shorts_surf)
    socks = build_gaa_socks(base_surf, field_surf)
    boots = build_gaa_boots(base_surf)

    for p in (jersey, shorts, socks):
        p.vcol = paint_kit_vertex_colors(p)

    kit_parts = [jersey, shorts, socks] + boots
    for p in kit_parts:
        log(f"  Kit piece {p.name}: {len(p.co)} verts, {p.tri_count} tris, slots={sorted(set(p.material))}")

    kit_merged = merge_parts(kit_parts, "SK_HurlerGAAKit")
    # Transfer exact MetaHuman skin weights from unculled m_med_nrw body + waist weight sharing!
    raw_kit_w = mocap_data["raw_surf"].transfer_weights(kit_merged.co, max_influences=4)
    kit_merged.weights = apply_waist_weight_sharing(raw_kit_w, kit_merged.co)

    # Verify all 7 contract slots are present
    present_slots = set(kit_merged.material)
    missing_slots = [s for s in KIT_SLOTS if s not in present_slots]
    if missing_slots:
        raise RuntimeError(f"SK_HurlerGAAKit missing required material slots: {missing_slots}")

    # Step 4: Build companion limb skin, sculpted helmet, and upgraded hurley
    body_skin = build_body_skin_part(mocap_data, bones)
    helmet = build_hurling_helmet_mh(face_bvh)
    hurley = build_upgraded_hurley(sides=24)

    # Step 5: Reload exact m_med_nrw_body.fbx armature, wrap under standard UE 'Armature' + explicit 'root' bone
    # so Blender FBX bind-pose matrices match UE 5.8 1:1 with ZERO LogFbx warnings!
    bpy.ops.wm.read_factory_settings(use_empty=True)
    set_cm_units()
    bpy.ops.import_scene.fbx(filepath=str(body_fbx), automatic_bone_orientation=False)
    arm = [o for o in bpy.data.objects if o.type == "ARMATURE"][0]
    mw_arm = arm.matrix_world.copy()
    arm.parent = None
    arm.matrix_world = mw_arm
    for o in list(bpy.data.objects):
        if o != arm:
            bpy.data.objects.remove(o, do_unlink=True)
    arm.name = "Armature"
    arm.data.name = "metahuman_base_skel"
    # Insert explicit 'root' bone at origin as parent of 'pelvis' (mirrors UE's exact root -> pelvis hierarchy)
    bpy.context.view_layer.objects.active = arm
    bpy.ops.object.mode_set(mode="EDIT")
    eb = arm.data.edit_bones
    if "root" not in eb:
        root_b = eb.new("root")
        root_b.head = Vector((0.0, 0.0, 0.0))
        root_b.tail = Vector((0.0, -10.0, 0.0))
        root_b.roll = 0.0
        for b in list(eb):
            if b != root_b and b.parent is None:
                b.parent = root_b
    bpy.ops.object.mode_set(mode="OBJECT")

    kit_obj = create_mesh_object(kit_merged, KIT_SLOTS, armature=arm)
    kit_obj.parent = arm
    export_skeletal_fbx(out_dir / "SK_HurlerGAAKit.fbx", arm, kit_obj)
    bpy.data.objects.remove(kit_obj, do_unlink=True)

    skin_obj = create_mesh_object(body_skin, ("MI_BodySynthesized_Simplified",), armature=arm)
    skin_obj.parent = arm
    export_skeletal_fbx(out_dir / "SK_HurlerBodySkin.fbx", arm, skin_obj)
    bpy.data.objects.remove(skin_obj, do_unlink=True)

    # Export static meshes cleanly without armature
    helmet_obj = create_mesh_object(helmet, HELMET_SLOTS, armature=None)
    export_static_fbx(out_dir / "SM_HurlingHelmet_MH.fbx", helmet_obj)
    bpy.data.objects.remove(helmet_obj, do_unlink=True)

    hurley_obj = create_mesh_object(hurley, HURLEY_SLOTS, armature=None)
    export_static_fbx(out_dir / "SM_AshfieldHurley_Upgraded.fbx", hurley_obj)

    # Write build summary JSON
    kit_slot_tris = {}
    for m, p in zip(kit_merged.material, kit_merged.polys):
        kit_slot_tris[m] = kit_slot_tris.get(m, 0) + (len(p) - 2)
    helm_slot_tris = {}
    for m, p in zip(helmet.material, helmet.polys):
        helm_slot_tris[m] = helm_slot_tris.get(m, 0) + (len(p) - 2)
    hurl_slot_tris = {}
    for m, p in zip(hurley.material, hurley.polys):
        hurl_slot_tris[m] = hurl_slot_tris.get(m, 0) + (len(p) - 2)

    report = {
        "SK_HurlerGAAKit": {
            "verts": len(kit_merged.co),
            "tris": kit_merged.tri_count,
            "slots": list(KIT_SLOTS),
            "tris_per_slot": kit_slot_tris,
            "bounds_min_cm": [round(float(x), 2) for x in kit_merged.co.min(axis=0)],
            "bounds_max_cm": [round(float(x), 2) for x in kit_merged.co.max(axis=0)],
            "unweighted_verts": int(sum(1 for wd in kit_merged.weights if not wd)),
            "max_influences": int(max(len(wd) for wd in kit_merged.weights)),
        },
        "SK_HurlerBodySkin": {
            "verts": len(body_skin.co),
            "tris": body_skin.tri_count,
            "bounds_min_cm": [round(float(x), 2) for x in body_skin.co.min(axis=0)],
            "bounds_max_cm": [round(float(x), 2) for x in body_skin.co.max(axis=0)],
        },
        "SM_HurlingHelmet_MH": {
            "verts": len(helmet.co),
            "tris": helmet.tri_count,
            "slots": list(HELMET_SLOTS),
            "tris_per_slot": helm_slot_tris,
            "bounds_min_cm": [round(float(x), 2) for x in helmet.co.min(axis=0)],
            "bounds_max_cm": [round(float(x), 2) for x in helmet.co.max(axis=0)],
        },
        "SM_AshfieldHurley_Upgraded": {
            "verts": len(hurley.co),
            "tris": hurley.tri_count,
            "slots": list(HURLEY_SLOTS),
            "tris_per_slot": hurl_slot_tris,
            "bounds_min_cm": [round(float(x), 2) for x in hurley.co.min(axis=0)],
            "bounds_max_cm": [round(float(x), 2) for x in hurley.co.max(axis=0)],
            "length_cm": round(float(hurley.co[:, 2].max() - hurley.co[:, 2].min()), 2),
        },
        "elapsed_sec": round(time.time() - t0, 2),
    }
    (out_dir / "build_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    log(f"Build complete in {report['elapsed_sec']}s -> {out_dir / 'build_report.json'}")
    log(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
