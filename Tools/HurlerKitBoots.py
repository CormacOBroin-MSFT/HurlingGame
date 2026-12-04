"""Studded hurling boots (field boots): upper fitted over the athlete's own foot, welted sole, studs, laces, collar."""

import math

import bmesh
import bpy
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree

import HurlerKitBody as B
import HurlerKitCore as K
import HurlerKitShapes as S
import HurlerKitUV as U

SOLE_TOP = 1.9
SOLE_PLATE_Z = 0.9
STUD_HEIGHT = 0.9
COLLAR_BASE = 8.8
COLLAR_SLOPE = 0.27
COLLAR_Y0 = -9.0


def collar_plane():
    normal = np.array([0.0, -COLLAR_SLOPE, 1.0])
    return np.array([0.0, COLLAR_Y0, COLLAR_BASE]), normal / np.linalg.norm(normal)


def collar_z(y):
    return COLLAR_BASE + COLLAR_SLOPE * (np.asarray(y) - COLLAR_Y0)


def foot_last(src, voxel=0.5):
    """Closed, voxel-remeshed left foot and lower leg: the toes fuse into one smooth, rounded forefoot."""
    bm = B.new_bm(src)
    K.bisect(bm, (0, 0, 24.0), (0, 0, 1), keep="below")
    bm.faces.ensure_lookup_table()
    doomed = [f for f in bm.faces if f.material_index != 0 or f.calc_center_median().x < 4.0]
    bmesh.ops.delete(bm, geom=doomed, context="FACES")
    # toes curl upward on the athlete; ground the underside of the forefoot so the last stands flat on the sole line
    bm.normal_update()
    for v in bm.verts:
        w = float(S.smoothstep(-v.co.y, 15.0, 19.0)) * (1.0 if v.normal.z < -0.2 and v.co.z < 8.0 else 0.0)
        if w > 0.0:
            v.co.z = v.co.z * (1 - w) + 0.35 * w
    boundary = [e for e in bm.edges if e.is_boundary]
    bmesh.ops.holes_fill(bm, edges=boundary, sides=256)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new("last_tmp")
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new("last_tmp", mesh)
    bpy.context.collection.objects.link(obj)
    mod = obj.modifiers.new("Remesh", "REMESH")
    mod.mode = "VOXEL"
    mod.voxel_size = voxel
    mod.adaptivity = 0.0
    mod.use_smooth_shade = True
    bpy.context.view_layer.update()
    part = K.part_from_object(obj, "last", world=False)
    K.remove_object(obj)
    part.co = K.taubin_smooth(part.co, K.edges_of(part.polys), np.ones(len(part.co)), iterations=30)
    return part


def build_upper_base(src, last):
    """Cut the fused foot at the sole line and the ankle collar; returns (base Part, proxy surface)."""
    proxy = src.with_mesh(last.co, last.polys)
    bm = K.part_to_bm(last)
    K.bisect(bm, (0, 0, SOLE_TOP), (0, 0, 1), keep="above")
    point, normal = collar_plane()
    K.bisect(bm, point, normal, keep="below")
    bm.normal_update()
    bm.faces.ensure_lookup_table()
    doomed = []
    for f in bm.faces:
        c = f.calc_center_median()
        if c.z > 16.0 or (f.normal.z < -0.85 and c.z < 6.0):
            doomed.append(f)
    bmesh.ops.delete(bm, geom=doomed, context="FACES")
    part = B.finish_bm(bm, src, "boot_l", "Boots", keep_component_from=(21, -8, 5))
    return part, proxy


def upper_gap(points, normals, info):
    y, z = points[:, 1], points[:, 2]
    g = np.full(len(y), 0.60)
    g += 0.50 * S.smoothstep(-y, 9.0, 19.0)             # roomy toe box
    g += 0.30 * S.smoothstep(y, -1.0, 4.0) * (z < 10)   # heel counter
    g += 0.35 * S.smoothstep(z, 5.5, 9.5)               # padded collar
    return g


def fit_upper(proxy, base):
    point, normal = collar_plane()
    pins = [(np.array([0, 0, SOLE_TOP]), np.array([0, 0, 1.0])), (point, normal)]
    fitted, _ = B.fit_shell(proxy, base, upper_gap, iterations=26, alpha=0.55, pin=pins, boundary_smooth=18)
    return fitted


def loop_outward(co, loop):
    """Horizontal outward direction per loop vertex from the loop's own polygon (works for concave outlines)."""
    p = co[loop]
    t = np.roll(p, -1, axis=0) - np.roll(p, 1, axis=0)
    t[:, 2] = 0
    t = t / np.maximum(np.linalg.norm(t, axis=1, keepdims=True), 1e-9)
    out = np.stack([t[:, 1], -t[:, 0], np.zeros(len(t))], axis=1)  # tangent rotated -90 deg in the XY plane
    area = 0.5 * np.sum(p[:, 0] * np.roll(p[:, 1], -1) - p[:, 1] * np.roll(p[:, 0], -1))
    return out if area < 0 else -out


def build_sole(src, upper):
    """Welt, sidewall, plate and studs from the upper's lower boundary loop. Returns a BootSole Part."""
    loops = S.ordered_boundary_loops(upper.polys)
    bottom = max((l for l in loops if upper.co[l][:, 2].mean() < 5.0), key=len)
    co = upper.co
    # smooth the outline in plan so toe notches vanish
    outline = co[bottom][:, :2].copy()
    outline = K.taubin_smooth(np.column_stack([outline, np.zeros(len(outline))]),
                              np.array([(i, (i + 1) % len(outline)) for i in range(len(outline))]),
                              np.ones(len(outline)), iterations=40, lam=0.5, mu=-0.53)[:, :2]
    base = np.column_stack([outline, co[bottom][:, 2]])
    work = co.copy()
    out_dir = loop_outward(np.vstack([base]), list(range(len(base))))
    top_z = np.maximum(base[:, 2], SOLE_TOP)
    ring0 = base.copy()
    ring0[:, 2] = top_z
    ring1 = ring0 + out_dir * 0.55                                     # welt ledge
    ring2 = ring1.copy(); ring2[:, 2] = SOLE_PLATE_Z + 0.55            # sidewall
    ring3 = ring1 - out_dir * 0.30; ring3[:, 2] = SOLE_PLATE_Z           # bevelled bottom edge
    rings = [ring0, ring1, ring2, ring3]
    pts = np.vstack(rings)
    m = len(base)
    polys = []
    for r in range(3):
        for q in S.link_rings(list(range(r * m, (r + 1) * m)), list(range((r + 1) * m, (r + 2) * m))):
            polys.append(tuple(reversed(q)))
    # flat plate
    tri = S.ear_clip(ring3[:, :2])
    for a, b, c in tri:
        polys.append((3 * m + a, 3 * m + c, 3 * m + b))
    sole = K.Part("sole_l", pts, polys, "BootSole", None, None, False)
    # studs: heel 2x2 and forefoot 3x2 on the foot centre line
    studs = []
    xs, ys = ring3[:, 0], ring3[:, 1]
    y_min, y_max = ys.min(), ys.max()
    def width_at(y):
        sel = np.abs(ys - y) < 1.2
        return xs[sel].min(), xs[sel].max()
    stations = [y_max - 3.4, y_max - 8.2, y_min + 17.0, y_min + 11.3, y_min + 5.2]
    for k, y in enumerate(stations):
        lo, hi = width_at(y)
        centre, half = 0.5 * (lo + hi), 0.5 * (hi - lo)
        for s in (-1, 1):
            studs.append(stud_mesh(np.array([centre + s * (half - 1.5), y, SOLE_PLATE_Z]), 0.72 if k < 2 else 0.62))
    # mid-forefoot centre studs
    for y in (y_min + 8.0,):
        lo, hi = width_at(y)
        studs.append(stud_mesh(np.array([0.5 * (lo + hi), y, SOLE_PLATE_Z]), 0.6))
    sole.smooth = [False] * len(sole.polys)
    parts = [sole] + studs
    co_all, polys_all, smooth_all = [], [], []
    offset = 0
    for p in parts:
        co_all.append(p.co)
        polys_all.extend(tuple(i + offset for i in poly) for poly in p.polys)
        smooth_all.extend(p.smooth)
        offset += len(p.co)
    out = K.Part("sole_l", np.vstack(co_all), polys_all, "BootSole", None, None, smooth_all)
    out.weights = src.project(out.co)["weights"]
    # sidewall/welt take the upper's weights (same attachment)
    out.weights[: len(pts)] = np.vstack([upper.weights[bottom]] * 4)
    return out, bottom, ring0


def stud_mesh(base, radius, sides=12):
    """Truncated cone stud with a rounded tip, hanging below ``base`` (the sole plate)."""
    h = STUD_HEIGHT
    z = [0.0, 0.18 * h, 0.85 * h, h]
    r = [0.62 * radius, 0.88 * radius, radius, radius * 1.1]
    co, polys = [], []
    for zz, rr in zip(z, r):
        for s in range(sides):
            a = 2 * math.pi * s / sides
            co.append((base[0] + rr * math.cos(a), base[1] + rr * math.sin(a), base[2] - h + zz))
    for row in range(len(z) - 1):
        for s in range(sides):
            s2 = (s + 1) % sides
            polys.append((row * sides + s, row * sides + s2, (row + 1) * sides + s2, (row + 1) * sides + s))
    centre = len(co)
    co.append((base[0], base[1], base[2] - h))
    for s in range(sides):
        polys.append((centre, (s + 1) % sides, s))
    return K.Part("stud", np.array(co), polys, "BootSole", None, None, False)


def collar_rim(src, upper):
    loops = S.ordered_boundary_loops(upper.polys)
    top = max((l for l in loops if upper.co[l][:, 2].mean() > 7.0), key=len)
    pts = upper.co[top]
    out = loop_outward(pts, list(range(len(pts))))
    path = pts + out * 0.30 + np.array([0, 0, 0.10])
    rim = S.tube(path, 0.42, 8, closed=True, material="Boots", name="collar_rim")
    rim.weights = np.zeros((len(rim.co), K.BONE_COUNT))
    return rim, top


def build_boot_left(src):
    last = foot_last(src)
    base, proxy = build_upper_base(src, last)
    fitted = fit_upper(proxy, base)
    upper = B.unwrap_subdivide(fitted, 0, angle=66.0)
    upper.name = "boot_upper_l"
    sole, bottom, _ = build_sole(src, upper)
    sole = U.unwrap_part(sole, "smart", angle=60.0)
    tris, _ = K.triangulate(upper.polys)
    bvh = BVHTree.FromPolygons([tuple(v) for v in upper.co], [tuple(t) for t in tris], all_triangles=True)
    extras = build_laces(src, upper, bvh)
    rim, _ = collar_rim(src, upper)
    extras.append(rim)
    for p in extras:
        S.assign_weights_from_source(p, src)
    parts = [upper, sole] + extras
    return K.merge_parts(parts, "boot_l")


def build_boots(src):
    left = build_boot_left(src)
    right = S.mirror_part(left, "boot_r")
    return [left, right]


def build_laces(src, upper, upper_bvh):
    """Flat laces straight across the instep, eyelets and a small bow, as Boots geometry."""
    parts = []
    centre_x = 21.0
    for k in range(6):
        y = -13.6 + k * 1.25
        pts = []
        for x in np.linspace(centre_x - 3.6, centre_x + 3.6, 15):
            hit = upper_bvh.ray_cast(Vector((x, y, 40.0)), Vector((0, 0, -1)))
            if hit[0] is None:
                continue
            pts.append((x, y, hit[0].z + 0.28))
        if len(pts) >= 6:
            parts.append(S.tube(np.array(pts), 0.28, 6, ellipse=(0.45, 1.0), up=(0, 1, 0), material="Boots",
                                name=f"lace_{k}"))
            for end in (pts[0], pts[-1]):
                parts.append(S.torus((end[0], end[1], end[2] - 0.05), (0, 0, 1), 0.34, 0.11, 12, 5, "Boots", "eyelet"))
    # bow
    hit = upper_bvh.ray_cast(Vector((centre_x, -6.6, 40.0)), Vector((0, 0, -1)))
    if hit[0] is not None:
        c = np.array([centre_x, -6.6, hit[0].z + 0.45])
        for s in (-1, 1):
            loop = np.array([c + np.array([0.0, 0.0, 0.0]), c + np.array([s * 1.2, -0.3, 0.9]),
                             c + np.array([s * 2.3, 0.2, 0.4]), c + np.array([s * 1.5, 0.5, -0.1]), c])
            parts.append(S.tube(loop, 0.2, 6, ellipse=(0.5, 1.0), up=(0, 1, 0), material="Boots", name="bow"))
        parts.append(S.uv_sphere(c, 0.4, 6, 8, "Boots", "knot"))
    return parts
