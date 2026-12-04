"""Hurling helmet (ABS shell with ear holes, vents, rolled rim), chin strap and cup, and the steel faceguard.

All of it is fitted to the athlete's own head, so it follows any skin variant that shares this topology.
"""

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

HEAD_AXIS = np.array([0.0, -5.3])
EDGE_THETA = [0, 35, 58, 66, 75, 112, 128, 150, 180]
EDGE_Z = [176.2, 175.8, 173.6, 168.8, 164.2, 163.8, 165.6, 167.2, 167.8]
SHELL_GAP = 1.65
SHELL_THICKNESS = 0.38
EAR_CENTRE = (4.6, 168.3)   # y (negated below), z
VENTS = [(0.0, -9.2, 0.7, 0.42), (3.3, -8.0, -0.4, 0.36), (-3.3, -8.0, -0.4, 0.36), (1.7, 1.5, 3.2, 0.34), (-1.7, 1.5, 3.2, 0.34)]  # x, y0, y1, half-width


def azimuth(x, y):
    """Degrees around the head axis: 0 = straight ahead (-Y), +90 = the character's left (+X)."""
    return np.degrees(np.arctan2(x, -(y - HEAD_AXIS[1])))


def helmet_edge_z(theta_abs):
    return np.interp(theta_abs, EDGE_THETA, EDGE_Z)


def head_like(vert, deform, names):
    weights = vert[deform]
    top = max(weights.items(), key=lambda kv: kv[1])[0] if weights else None
    return names.get(top) == "head"


def build_helmet_base(src):
    """Dome of the athlete's head surface above the brim line (ear holes and vents are cut after subdivision)."""
    bm = B.new_bm(src)
    deform = bm.verts.layers.deform.active
    names = {g.index: g.name for g in src.obj.vertex_groups}
    bm.faces.ensure_lookup_table()
    doomed = []
    for f in bm.faces:
        c = f.calc_center_median()
        theta = abs(float(azimuth(c.x, c.y)))
        keep = c.z >= float(helmet_edge_z(theta)) and c.z > 162.5 and sum(head_like(v, deform, names) for v in f.verts) >= 2
        if not keep:
            doomed.append(f)
    bmesh.ops.delete(bm, geom=doomed, context="FACES")
    return B.finish_bm(bm, src, "helmet", "Helmet", keep_component_from=(0, -5, 181.5))


def capsule_distance(px, py, x0, y0, x1, y1):
    """Distance from points to the segment (x0, y0)-(x1, y1)."""
    dx, dy = x1 - x0, y1 - y0
    t = np.clip(((px - x0) * dx + (py - y0) * dy) / max(dx * dx + dy * dy, 1e-9), 0, 1)
    return np.hypot(px - (x0 + t * dx), py - (y0 + t * dy))


# vent slots: top slots are (x, y_start, y_end, half_width) running front to back; side slots (side, y_start, y_end, z, half_width)
TOP_VENTS = [(0.0, -9.6, 0.4, 0.46), (3.4, -8.6, -0.6, 0.40), (-3.4, -8.6, -0.6, 0.40), (1.8, 1.8, 4.0, 0.36), (-1.8, 1.8, 4.0, 0.36)]
SIDE_VENTS = [(s, -9.0, -3.6, z, 0.42) for s in (1, -1) for z in (172.6, 174.2)]
EAR_HOLE = (-4.7, 168.3, 3.5, 4.5)       # y centre, z centre, half-extents


def cut_openings(part):
    """Delete the faces of the subdivided dome that fall inside the ear holes and vent slots, then relax the edges."""
    centres = np.array([part.co[list(p)].mean(axis=0) for p in part.polys])
    x, y, z = centres[:, 0], centres[:, 1], centres[:, 2]
    remove = np.zeros(len(centres), dtype=bool)
    top = z > 176.6
    for vx, y0, y1, hw in TOP_VENTS:
        remove |= top & (capsule_distance(x, y, vx, y0 + hw, vx, y1 - hw) < hw)
    for side, y0, y1, vz, hw in SIDE_VENTS:
        near_side = (x * side) > 5.0
        remove |= near_side & (capsule_distance(y, z, y0 + hw, vz, y1 - hw, vz) < hw)
    for side in (1, -1):
        near_side = (x * side) > 5.0
        ey, ez, hy, hz = EAR_HOLE
        remove |= near_side & ((((y - ey) / hy) ** 2 + ((z - ez) / hz) ** 2) < 1.0)
    keep = np.nonzero(~remove)[0]
    used = sorted({v for f in keep for v in part.polys[f]})
    remap = {v: i for i, v in enumerate(used)}
    loop_start = np.concatenate([[0], np.cumsum([len(p) for p in part.polys])])
    loops = np.concatenate([np.arange(loop_start[f], loop_start[f + 1]) for f in keep])
    out = K.Part(part.name, part.co[used], [tuple(remap[v] for v in part.polys[f]) for f in keep],
                 [part.material[f] for f in keep], part.uv[loops], part.weights[used] if part.weights is not None else None,
                 [part.smooth[f] for f in keep])
    # relax every open edge loop along itself so slots read as clean rounded cut-outs
    boundary = K.boundary_edges(out.polys)
    is_b = np.zeros(len(out.co), dtype=bool)
    is_b[boundary.ravel()] = True
    out.co = K.smooth_values(out.co, boundary, 6, 0.5, fixed=~is_b)
    return out


def solidify_split(part, thickness):
    """Thicken inward; returns (outer shell [Helmet], liner + rim [HelmetTrim]) as separate Parts."""
    from HurlerKitMaterials import preview_material
    obj = K.object_from_part(part, "solid_tmp")
    mesh = obj.data
    mesh.materials.clear()
    for slot in ("Helmet", "HelmetTrim"):
        mesh.materials.append(preview_material(slot))
    mesh.polygons.foreach_set("material_index", [0] * len(mesh.polygons))
    mod = obj.modifiers.new("Solid", "SOLIDIFY")
    mod.thickness = thickness
    mod.offset = -1.0
    mod.use_even_offset = True
    mod.use_rim = True
    mod.material_offset = 1
    mod.material_offset_rim = 1
    bpy.context.view_layer.update()
    result = K.part_from_object(obj, part.name, world=False)
    K.remove_object(obj)
    outer = K.extract_faces(result, [i for i, m in enumerate(result.material) if m == "Helmet"], "helmet")
    liner = K.extract_faces(result, [i for i, m in enumerate(result.material) if m != "Helmet"], "helmet_liner")
    return outer, liner


def fit_helmet(src):
    base = build_helmet_base(src)

    def gap(points, normals, info):
        return np.full(len(points), SHELL_GAP) + 0.2 * S.smoothstep(points[:, 2], 175.0, 181.0)
    fitted, _ = B.fit_shell(src, base, gap, iterations=26, alpha=0.5, pin=None, boundary_smooth=0)
    # tidy the open rim: snap the edge to the designed brim curve and relax it along itself
    loops = S.ordered_boundary_loops(fitted.polys)
    outer = max(loops, key=len)
    p = fitted.co[outer]
    theta = np.abs(azimuth(p[:, 0], p[:, 1]))
    p[:, 2] = 0.6 * helmet_edge_z(theta) + 0.4 * p[:, 2]
    for _ in range(3):
        p = 0.5 * p + 0.25 * (np.roll(p, 1, axis=0) + np.roll(p, -1, axis=0))
    fitted.co[outer] = p
    return fitted


def back_seam_edges(part):
    """Edges along the vertical centre line of the back half of the dome (the helmet's UV seam)."""
    edges = K.edges_of(part.polys)
    a, b = part.co[edges[:, 0]], part.co[edges[:, 1]]
    on_line = (np.abs(a[:, 0]) < 0.06) & (np.abs(b[:, 0]) < 0.06) & (a[:, 1] > HEAD_AXIS[1]) & (b[:, 1] > HEAD_AXIS[1])
    return [tuple(e) for e in edges[on_line]]


def build_helmet(src):
    """Returns (outer shell Part [Helmet], liner Part [HelmetTrim], dome used for fitting the cage and strap)."""
    fitted = fit_helmet(src)
    shell = cut_openings(B.subdivide(fitted, 1))
    outer, liner = solidify_split(shell, SHELL_THICKNESS)
    outer = U.unwrap_part(outer, method="conformal", seams=back_seam_edges(outer), margin=0.002)
    liner = U.unwrap_part(liner, method="smart", angle=66.0, margin=0.002)
    return outer, liner, shell


def surface_bvh(part):
    tris, _ = K.triangulate(part.polys)
    return BVHTree.FromPolygons([tuple(v) for v in part.co], [tuple(t) for t in tris], all_triangles=True)


def ray_radius(bvh, theta_deg, z, origin_y=HEAD_AXIS[1], start=2.0, far=40.0):
    """Distance from the head axis to the first surface hit going outward at azimuth theta, height z."""
    th = math.radians(theta_deg)
    direction = Vector((math.sin(th), -math.cos(th), 0.0))
    origin = Vector((0.0, origin_y, z)) + direction * start
    hit = bvh.ray_cast(origin, direction, far)
    if hit[0] is None:
        return None
    return start + hit[3]


def polar_point(theta_deg, z, radius):
    th = math.radians(theta_deg)
    return np.array([radius * math.sin(th), HEAD_AXIS[1] - radius * math.cos(th), z])


def cage_surface(src, thetas, zs, clearance):
    """Radius grid R[z, theta] of a smooth surface standing off the face by ``clearance``(theta, z) cm."""
    raw = np.zeros((len(zs), len(thetas)))
    for i, z in enumerate(zs):
        for j, t in enumerate(thetas):
            r = ray_radius(src.bvh, t, z)
            raw[i, j] = r if r is not None else 0.0
    # envelope (dilate) then smooth, so bars clear the nose, lips and chin and read as clean curves
    padded = np.pad(raw, ((2, 2), (4, 4)), mode="edge")
    dil = np.zeros_like(raw)
    for i in range(len(zs)):
        for j in range(len(thetas)):
            dil[i, j] = padded[i:i + 5, j:j + 9].max()
    kernel_t = np.exp(-0.5 * (np.arange(-6, 7) / 3.0) ** 2)
    kernel_t /= kernel_t.sum()
    kernel_z = np.exp(-0.5 * (np.arange(-4, 5) / 1.8) ** 2)
    kernel_z /= kernel_z.sum()
    sm = np.apply_along_axis(lambda r: np.convolve(np.pad(r, 6, mode="edge"), kernel_t, mode="valid"), 1, dil)
    sm = np.apply_along_axis(lambda c: np.convolve(np.pad(c, 4, mode="edge"), kernel_z, mode="valid"), 0, sm)
    clear = np.array([[clearance(t, z) for t in thetas] for z in zs])
    return np.maximum(sm, raw) + clear


def build_cage(src, helmet_bvh):
    thetas = np.arange(-92.0, 92.1, 2.0)
    zs = np.arange(157.5, 178.1, 0.75)
    helmet_edge = lambda t: float(helmet_edge_z(abs(t)))  # noqa: E731

    def clearance(t, z):
        base = 2.5 - 0.5 * S.smoothstep(abs(t), 20, 90)
        return base + 0.7 * S.smoothstep(163.0, 158.0, z)      # extra air around the chin so a 70 degree head turn stays clear

    R = cage_surface(src, thetas, zs, clearance)

    def radius_at(t, z):
        i = np.clip((z - zs[0]) / (zs[1] - zs[0]), 0, len(zs) - 1.001)
        j = np.clip((t - thetas[0]) / (thetas[1] - thetas[0]), 0, len(thetas) - 1.001)
        i0, j0 = int(i), int(j)
        fi, fj = i - i0, j - j0
        return ((1 - fi) * ((1 - fj) * R[i0, j0] + fj * R[i0, j0 + 1]) + fi * ((1 - fj) * R[i0 + 1, j0] + fj * R[i0 + 1, j0 + 1]))

    parts = []
    bar = 0.25
    # horizontal arcs: top brow bar, upper, nose, mouth bars, chin hoop
    arcs = [(175.3, 80.0), (172.6, 80.0), (166.3, 80.0), (163.2, 80.0), (160.4, 62.0)]
    ends = []
    for z0, span in arcs:
        ts = np.arange(-span, span + 0.1, 2.0)
        pts = []
        for t in ts:
            z = z0
            if z0 < 161:
                z = z0 + 3.6 * S.smoothstep(abs(t), 52.0, 76.0)    # hoop sweeps up to the cheek-flap bolts
            pts.append(polar_point(t, z, radius_at(t, z)))
        pts = np.array(pts)
        parts.append(S.tube(pts, bar, 8, material="Cage", name="cage_arc", uv_length_scale=0.1))
        ends += [pts[0], pts[-1]]
    # vertical bars on the same surface
    for t in (0.0, 19.0, -19.0):
        zz = np.arange(160.4, 175.3 + 0.01, 0.75)
        pts = np.array([polar_point(t, z, radius_at(t, z)) for z in zz])
        parts.append(S.tube(pts, bar, 8, material="Cage", name="cage_vertical", uv_length_scale=0.1))
    # side rails running back along the cheek to the ear-flap bolts, and short stays at the brim clips
    for side in (1, -1):
        rail = []
        for z in (175.3, 172.6, 166.3):
            rail.append(polar_point(side * 80.0, z, radius_at(side * 80.0, z)))
        pts = np.array([polar_point(side * 80.0, z, radius_at(side * 80.0, z)) for z in np.arange(163.5, 175.3, 0.75)])
        parts.append(S.tube(pts, bar * 1.05, 8, material="Cage", name="cage_rail", uv_length_scale=0.1))
        # bolts into the helmet shell
        for z in (174.6, 168.2, 164.9):
            t = side * 84.0
            r_shell = ray_radius(helmet_bvh, t, z, start=2.0, far=60.0)
            if r_shell is None:
                continue
            centre = polar_point(t, z, r_shell + 0.2)
            axis = np.array([math.sin(math.radians(t)), -math.cos(math.radians(t)), 0.0])
            bolt = S.tube(np.array([centre - axis * 0.05, centre + axis * 0.45]), 0.5, 10, material="Cage", name="bolt")
            parts.append(bolt)
    # brow clips: two small blocks where the top bar meets the helmet brim
    for t in (-12.0, 12.0):
        r = ray_radius(helmet_bvh, t, 175.6, start=2.0, far=60.0)
        if r is not None:
            a = polar_point(t, 175.3, radius_at(t, 175.3))
            b = polar_point(t, 176.0, r + 0.1)
            parts.append(S.tube(np.array([a, b]), 0.45, 8, ellipse=(1.0, 1.4), material="Cage", name="clip"))
    for p in parts:
        p.weights = K.rigid_weights(len(p.co), "head")
    return parts


def build_strap(src, helmet_bvh):
    """Chin strap (webbing), chin cup and buckle in HelmetTrim."""
    parts = []
    skin = src

    def pushed(point, clearance):
        q = skin.project(point[None, :])
        return q["loc"][0] + q["normal"][0] * clearance

    for side in (1, -1):
        guide = np.array([[side * 8.4, -3.8, 163.6], [side * 8.0, -5.5, 160.0], [side * 6.6, -8.6, 157.8],
                          [side * 4.4, -12.0, 157.2], [side * 2.2, -14.6, 157.6]])
        # densify and keep off the skin
        t = np.linspace(0, 1, 24)
        dense = np.array([np.interp(t, np.linspace(0, 1, len(guide)), guide[:, k]) for k in range(3)]).T
        dense = np.array([pushed(p, 0.75) for p in dense])
        sm = dense.copy()
        for _ in range(14):
            sm[1:-1] = 0.5 * sm[1:-1] + 0.25 * (sm[:-2] + sm[2:])
        dense = np.array([pushed(p, 0.7) if False else p for p in sm])
        parts.append(S.tube(dense, 0.55, 8, ellipse=(0.28, 1.0), up=(0, 0, 1), material="HelmetTrim", name="strap",
                            uv_length_scale=0.1))
    # chin cup: padded pad hugging the chin
    thetas = np.arange(-24.0, 24.1, 4.0)
    zs = np.arange(155.8, 160.6, 0.8)
    grid = []
    for z in zs:
        row = []
        for t in thetas:
            r = ray_radius(skin.bvh, t, z + 1.5, start=2.0)
            row.append(polar_point(t, z, (r if r else 17.0) + 0.55 + 0.35 * math.cos(math.radians(t * 3.0))))
        grid.append(row)
    grid = np.array(grid)
    rows, cols = grid.shape[:2]
    co = grid.reshape(-1, 3)
    polys = [(i * cols + j, i * cols + j + 1, (i + 1) * cols + j + 1, (i + 1) * cols + j) for i in range(rows - 1) for j in range(cols - 1)]
    cup = K.Part("chin_cup", co, polys, "HelmetTrim", None, None, True)
    cup = B.thicken(cup, 0.5)
    cup.name = "chin_cup"
    parts.append(cup)
    # buckle on the left strap
    anchor = parts[0].co[len(parts[0].co) // 3]
    buckle = S.tube(np.array([anchor + np.array([0.3, -0.2, 0.8]), anchor + np.array([0.3, 0.2, -0.8])]), 0.7, 4,
                    ellipse=(0.5, 1.6), material="HelmetTrim", name="buckle", twist=math.radians(45))
    parts.append(buckle)
    for p in parts:
        p.weights = K.rigid_weights(len(p.co), "head")
    return parts
