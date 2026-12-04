"""Face detail for the hurler: eyes, lashes, brows, teeth/tongue and cropped hair (centimetres).

Eyes and lashes use the CC0 MakeHuman helper meshes (same vertex space as base_male.obj, converted exactly like
BuildHurlerRig.make_body) so they sit in the skin's lids; everything is deterministic.
"""

import math
from pathlib import Path

import bmesh
import numpy as np
from mathutils import Vector

import HurlerCommon as common
import HurlerKitBody as B
import HurlerKitCore as K
import HurlerKitHead as H
import HurlerKitShapes as S


def load_helpers(path):
    """Parse base_male.obj helper groups into {name: (co (cm), polys (local indexing), uv per loop)}."""
    vertices, uvs, groups = [], [], {}
    current = None
    with Path(path).open(encoding="utf-8") as lines:
        for line in lines:
            parts = line.split()
            if not parts:
                continue
            kind, *data = parts
            if kind == "v":
                vertices.append(tuple(map(float, data[:3])))
            elif kind == "vt":
                uvs.append(tuple(map(float, data[:2])))
            elif kind == "g":
                current = groups.setdefault(data[0], [])
            elif kind == "f" and current is not None:
                current.append([tuple(int(i) - 1 for i in item.split("/")[:2]) for item in data])
    body = np.array([vertices[i] for face in groups["body"] for i, _ in face])
    floor = body[:, 1].min()
    scale = common.HEIGHT_CM / (body[:, 1].max() - floor)
    out = {}
    for name, faces in groups.items():
        if name.startswith("joint-") or name in ("body", "helper-tights", "helper-skirt", "helper-genital"):
            continue
        used = sorted({i for face in faces for i, _ in face})
        remap = {v: k for k, v in enumerate(used)}
        co = np.array([(vertices[i][0] * scale, -vertices[i][2] * scale, (vertices[i][1] - floor) * scale) for i in used])
        polys = [tuple(remap[i] for i, _ in face) for face in faces]
        uv = np.array([uvs[t] for face in faces for _, t in face])
        out[name] = (co, polys, uv)
    return out


def helper_part(helpers, name, material, bone, smooth=True):
    co, polys, uv = helpers[name]
    part = K.Part(name, co, polys, material, uv, None, smooth)
    part.weights = K.rigid_weights(len(co), bone)
    return part


def eyeball(side, src):
    """Sphere with a corneal bulge, centred on the helper eye (radius from the lid opening), rigid to eye_<side>."""
    sign = 1 if side == "l" else -1
    centre = np.array([sign * 3.05, -13.55, 170.75])
    radius = 1.46
    rings, segments = 16, 24
    co, polys, uv = [], [], []
    for r in range(rings + 1):
        phi = math.pi * r / rings       # 0 at the front pole (-Y)
        for s in range(segments + 1):
            theta = 2 * math.pi * s / segments
            local = np.array([math.sin(phi) * math.cos(theta), -math.cos(phi), math.sin(phi) * math.sin(theta)])
            bulge = 1.0 + 0.13 * float(S.smoothstep(math.cos(phi), 0.72, 1.0))
            co.append(centre + local * radius * bulge)
            # planar front projection: iris texture centred, back hemisphere folds toward the border
            k = 0.5 / (radius * 1.0)
            u = 0.5 + local[0] * radius * k * 0.92
            v = 0.5 + local[2] * radius * k * 0.92
            uv.append((u, v))
    stride = segments + 1
    loop_uv = []
    for r in range(rings):
        for s in range(segments):
            a, b = r * stride + s, r * stride + s + 1
            c, d = (r + 1) * stride + s + 1, (r + 1) * stride + s
            polys.append((a, b, c, d))
            loop_uv.extend([uv[a], uv[b], uv[c], uv[d]])
    part = K.Part(f"eye_{side}", np.array(co), polys, "Eyes", np.array(loop_uv), None, True)
    part.weights = K.rigid_weights(len(part.co), f"eye_{side}")
    return part


def build_eyes(src):
    return [eyeball("l", src), eyeball("r", src)]


def build_lashes_teeth(helpers):
    parts = []
    for name in ("helper-l-eyelashes-1", "helper-l-eyelashes-2", "helper-r-eyelashes-1", "helper-r-eyelashes-2"):
        if name in helpers:
            parts.append(helper_part(helpers, name, "Lashes", "head", smooth=True))
    for name in ("helper-upper-teeth", "helper-lower-teeth", "helper-tongue"):
        if name in helpers:
            parts.append(helper_part(helpers, name, "Teeth", "head", smooth=True))
    return parts


def build_brows(src):
    """Tapered ribbons following the brow ridge, projected onto the skin."""
    parts = []
    for sign, side in ((1, "l"), (-1, "r")):
        guide = np.array([(1.0, 173.0), (2.2, 173.75), (3.5, 174.15), (4.8, 173.85), (5.9, 172.9)])
        t = np.linspace(0, 1, 14)
        xs = np.interp(t, np.linspace(0, 1, len(guide)), guide[:, 0])
        zs = np.interp(t, np.linspace(0, 1, len(guide)), guide[:, 1])
        width = 0.55 * (1.0 - 0.55 * t) + 0.15
        rows = []
        for x, z, w in zip(xs, zs, width):
            row = []
            for dz in (-w, 0.0, w):
                hit = src.bvh.ray_cast(Vector((sign * x, -40.0, z + dz)), Vector((0, 1, 0)))
                p = np.array(hit[0]) if hit[0] is not None else np.array([sign * x, -16.5, z + dz])
                n = np.array(hit[1]) if hit[1] is not None else np.array([0, -1, 0])
                row.append(p + n * 0.1)
            rows.append(row)
        grid = np.array(rows)
        co = grid.reshape(-1, 3)
        polys, uv = [], []
        for i in range(len(rows) - 1):
            for j in range(2):
                a, b, c, d = i * 3 + j, i * 3 + j + 1, (i + 1) * 3 + j + 1, (i + 1) * 3 + j
                polys.append((a, b, c, d) if sign > 0 else (a, d, c, b))
                uv.extend([(t[i], j / 2), (t[i], (j + 1) / 2), (t[i + 1], (j + 1) / 2), (t[i + 1], j / 2)])
        part = K.Part(f"brow_{side}", co, polys, "Brows", np.array(uv), None, True)
        part.weights = K.rigid_weights(len(co), "head")
        parts.append(part)
    return parts


HAIR_THETA = [0, 40, 60, 75, 100, 130, 150, 180]
HAIR_Z = [177.8, 176.6, 171.5, 167.0, 167.4, 163.4, 161.8, 161.4]


def build_hair(src):
    """Two shells of short cropped hair over the scalp, from the hairline over the crown to the nape."""
    bm = B.new_bm(src)
    deform = bm.verts.layers.deform.active
    names = {g.index: g.name for g in src.obj.vertex_groups}
    doomed = []
    for f in bm.faces:
        c = f.calc_center_median()
        theta = abs(float(H.azimuth(c.x, c.y)))
        keep = c.z >= float(np.interp(theta, HAIR_THETA, HAIR_Z)) and c.z > 160 and sum(H.head_like(v, deform, names) for v in f.verts) >= 2
        if keep and abs(c.x) > 6.4:
            dy, dz = (c.y + H.EAR_CENTRE[0]) / 4.2, (c.z - H.EAR_CENTRE[1]) / 5.4
            if dy * dy + dz * dz < 1.0:
                keep = False
        if not keep:
            doomed.append(f)
    bmesh.ops.delete(bm, geom=doomed, context="FACES")
    base = B.finish_bm(bm, src, "hair_base", "Hair", keep_component_from=(0, -5, 181.5))
    shells = []
    for k, off in enumerate((0.20, 0.42)):
        fitted, _ = B.fit_shell(src, base.copy(), lambda p, n, i, off=off: np.full(len(p), off), iterations=6, alpha=0.3,
                                pin=None, boundary_smooth=0)
        fitted.name = f"hair_{k}"
        fitted.weights = fitted.weights.copy()
        shells.append(fitted)
    return shells
