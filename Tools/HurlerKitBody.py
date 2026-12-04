"""Body-derived parts for the Ashfield hurler kit: skin pieces and the cut-and-fitted garments (centimetres).

Garments are the athlete's own surface, clipped with planes, offset along the surface normal into loose fabric,
relaxed so cloth bridges concave areas (armpits, waist) and never sinks into the body, then subdivided once.  Because every
garment vertex is attached to a point on the skinned body, skin weights transfer exactly and stay smooth.
"""

import math

import bmesh
import bpy
import numpy as np
from mathutils import Vector

import HurlerKitCore as K
import HurlerKitUV as U

# Landmarks measured from the athlete (see Saved/HurlerKit/work/inspect_body.py output).
SHORTS_WAIST_Z = 106.0
SHORTS_HEM_Z = 70.0
SOCK_TOP_Z = 46.5
SOCK_BOTTOM_Z = 6.0
NECK_POINT = (0.0, -4.0, 155.3)
NECK_SLOPE = 0.38
SLEEVE_FRACTION = 0.44
COLLAR_BAND = 2.4
CUFF_BAND = 2.8

ARM_NAMES = ("upperarm", "lowerarm", "hand", "thumb", "index", "middle", "ring", "pinky")


def side_of(bone):
    return "l" if bone.endswith("_l") else "r" if bone.endswith("_r") else ""


def region_codes(src):
    """Per source vertex: 0 body, 1 left arm, 2 right arm (arm = upper arm, forearm, hand, fingers)."""
    code = np.zeros(len(src.co), dtype=np.int8)
    for i, name in enumerate(src.dom_name):
        base = name.rsplit("_", 1)[0] if name[-2:] in ("_l", "_r") else name
        base = base.split("_")[0] if base not in ARM_NAMES else base
        if base in ARM_NAMES:
            code[i] = 1 if name.endswith("_l") else 2
    return code


def new_bm(src):
    """BMesh copy of the body (positions from ``src``, so proxies work) with a region code per face in material_index."""
    bm = bmesh.new()
    bm.from_mesh(src.obj.data)
    bm.verts.ensure_lookup_table()
    for v in bm.verts:
        v.co = Vector(src.co[v.index])
    codes = region_codes(src)
    bm.faces.ensure_lookup_table()
    for face in bm.faces:
        votes = [int(codes[v.index]) for v in face.verts]
        face.material_index = max(set(votes), key=votes.count)
    return bm


def faces_with_code(bm, code):
    return [f for f in bm.faces if f.material_index == code]


def arm_plane(src, side, fraction):
    """Plane perpendicular to the upper arm at ``fraction`` of its length: (point, normal pointing to the hand)."""
    head, tail = src.head[f"upperarm_{side}"], src.tail[f"upperarm_{side}"]
    axis = src.bone_axis(f"upperarm_{side}")
    return head + (tail - head) * fraction, axis


def neck_plane(offset=0.0):
    """Tilted collar plane: z = z0 + slope * (y - y0) + offset.  Returns (point, normal pointing up/back)."""
    x0, y0, z0 = NECK_POINT
    normal = np.array([0.0, -NECK_SLOPE, 1.0])
    return np.array([x0, y0, z0 + offset]), normal / np.linalg.norm(normal)


def cut_arm(bm, src, side, fraction, keep):
    """Clip only the arm faces of one side with the plane perpendicular to its upper arm."""
    code = 1 if side == "l" else 2
    point, axis = arm_plane(src, side, fraction)
    faces = faces_with_code(bm, code)
    K.bisect(bm, point, axis, keep=keep, faces=faces)


def finish_bm(bm, src, name, material, keep_component_from=None):
    """Drop everything not connected to the seed point, compact and convert to a Part."""
    bm.verts.ensure_lookup_table()
    if keep_component_from is not None:
        seed = min(bm.verts, key=lambda v: (v.co - Vector(keep_component_from)).length)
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
        bmesh.ops.delete(bm, geom=doomed, context="VERTS")
    part, _ = K.bm_to_part(bm, name, material, src)
    return part


# --------------------------------------------------------------------------------------------------------------------
# Fitting
# --------------------------------------------------------------------------------------------------------------------


def fit_shell(src, part, gap_fn, iterations=14, alpha=0.5, pin=None, boundary_smooth=0, field=None, min_clearance=None):
    """Offset ``part`` (vertices lying on the body) into a loose shell.

    gap_fn(points, normals, info) -> minimum distance from the skin per vertex (cm), where info gives the nearest
    source vertex region data.  Interior vertices are Laplacian-relaxed so the shell bridges concavities, then pushed out
    to at least the gap.  Boundary vertices keep the offset but are projected back to ``pin`` planes (list of
    (point, normal)); ``boundary_smooth`` relaxes the open edges along themselves (rounds toe notches, hem wobble).

    ``field`` is a low-pass filtered copy of the body (see ``smooth_field``): offsets and clearances are measured against it so
    cloth bridges creases (gluteal cleft, armpits) instead of folding into them; ``min_clearance`` then keeps a hard minimum
    distance from the real skin.
    """
    base_src = src
    src = field if field is not None else src
    q = src.project(part.co)
    part.weights = q["weights"].copy()
    normals = q["normal"]
    n = len(part.co)
    edges = K.edges_of(part.polys)
    boundary = K.boundary_edges(part.polys)
    is_boundary = np.zeros(n, dtype=bool)
    is_boundary[boundary.ravel()] = True
    info = {"z": part.co[:, 2], "nearest_vertex": q["verts"][:, 0], "base": part.co.copy()}
    gap = gap_fn(part.co, normals, info)
    # open edges that lie on a cut plane stay in that plane: they offset sideways within it, never up or down
    plane_of = np.full(n, -1)
    push = normals.copy()
    planes = []
    for point, normal in (pin or []):
        nn = np.asarray(normal, dtype=float)
        planes.append((np.asarray(point, dtype=float), nn / np.linalg.norm(nn)))
    if planes:
        dist = np.stack([np.abs((part.co - p) @ nn) for p, nn in planes], axis=1)
        nearest = dist.argmin(axis=1)
        close = is_boundary & (dist[np.arange(n), nearest] < 0.3)
        plane_of[close] = nearest[close]
    pinned = plane_of >= 0
    for k, (p, nn) in enumerate(planes):
        sel = plane_of == k
        v = normals[sel] - (normals[sel] @ nn)[:, None] * nn[None, :]
        length = np.linalg.norm(v, axis=1, keepdims=True)
        push[sel] = np.where(length > 1e-6, v / np.maximum(length, 1e-9), normals[sel])
    pts = part.co + push * gap[:, None]
    fixed = is_boundary.copy()

    def project_pins(values):
        for k, (p, nn) in enumerate(planes):
            sel = plane_of == k
            d = (values[sel] - p) @ nn
            values[sel] -= d[:, None] * nn[None, :]
        return values

    def enforce_gap(values):
        signed, qq = src.signed_gap(values)
        low = signed < gap
        free = low & ~pinned
        values[free] = qq["loc"][free] + qq["normal"][free] * gap[free, None]
        edge = low & pinned
        values[edge] += push[edge] * (gap[edge] - signed[edge])[:, None]
        return values

    for _ in range(iterations):
        pts = K.smooth_values(pts, edges, 1, alpha, fixed=fixed)
        pts = enforce_gap(pts)
    if boundary_smooth:
        pts = K.smooth_values(pts, boundary, boundary_smooth, 0.5, fixed=~is_boundary)
        pts = project_pins(pts)
        pts = enforce_gap(pts)
    pts = project_pins(pts)
    if min_clearance is not None and field is not None:
        signed, qq = base_src.signed_gap(pts)
        low = signed < min_clearance
        pts[low] += qq["normal"][low] * (min_clearance - signed[low])[:, None]
    out = part.copy()
    out.co = pts
    return out, q


def smooth_field(src, iterations=70, region=None):
    """Low-pass filtered copy of the athlete for cloth fitting (volume-preserving Taubin smoothing, same topology)."""
    weight = np.ones(len(src.co)) if region is None else np.asarray(region, dtype=np.float64)
    smoothed = K.taubin_smooth(src.co, K.edges_of(src.polys), weight, iterations=iterations, lam=0.5, mu=-0.53)
    return src.with_coordinates(smoothed)


def unwrap_subdivide(part, levels=1, method="smart", angle=66.0, seams=None):
    """Unwrap on the coarse base (clean islands), then subdivide; UVs and weights interpolate."""
    part = U.unwrap_part(part, method=method, angle=angle, seams=seams)
    return subdivide(part, levels) if levels else part


def subdivide(part, levels=1, crease_boundary=False):
    obj = K.object_from_part(part, "subd_tmp")
    mod = obj.modifiers.new("Subsurf", "SUBSURF")
    mod.levels = levels
    mod.render_levels = levels
    mod.subdivision_type = "CATMULL_CLARK"
    mod.uv_smooth = "NONE"
    mod.boundary_smooth = "PRESERVE_CORNERS" if crease_boundary else "ALL"
    bpy.context.view_layer.update()
    result = K.part_from_object(obj, part.name, world=False)
    K.remove_object(obj)
    return result


def gap_profile(z, table):
    zs = np.array([t[0] for t in table])
    gs = np.array([t[1] for t in table])
    order = np.argsort(zs)
    return np.interp(z, zs[order], gs[order])


def S_smooth(x, e0, e1):
    t = np.clip((np.asarray(x, dtype=np.float64) - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3 - 2 * t)


# --------------------------------------------------------------------------------------------------------------------
# Skin pieces
# --------------------------------------------------------------------------------------------------------------------


def build_skin(src, head_levels=1):
    parts = []
    # head and neck: everything above the collar plane (minus a hidden overlap), split into SkinHead / SkinBody at the neck
    bm = new_bm(src)
    point, normal = neck_plane(-3.0)
    K.bisect(bm, point, normal, keep="above")
    bm.faces.ensure_lookup_table()
    # drop shoulder/trapezius faces that survive the plane (clavicle- or spine-dominated)
    deform = bm.verts.layers.deform.active
    names = {g.index: g.name for g in src.obj.vertex_groups}

    def head_like(vert):
        weights = vert[deform]
        top = max(weights.items(), key=lambda kv: kv[1])[0] if weights else None
        return names.get(top) in ("head", "neck")

    doomed = [f for f in bm.faces if sum(head_like(v) for v in f.verts) < 2]
    bmesh.ops.delete(bm, geom=doomed, context="FACES")
    head = finish_bm(bm, src, "skin_head", "SkinHead", keep_component_from=(0, -10, 168))
    head = subdivide(head, head_levels) if head_levels else head          # keeps MakeHuman's face-friendly UV islands
    head.material = ["SkinHead"] * len(head.polys)       # the whole neck-up surface (neck included) is one swappable slot
    parts.append(head)
    # arms: from inside the sleeve to the fingertips
    for side in ("l", "r"):
        bm = new_bm(src)
        code = 1 if side == "l" else 2
        # keep arm faces only
        others = [f for f in bm.faces if f.material_index != code]
        bmesh.ops.delete(bm, geom=others, context="FACES")
        point, axis = arm_plane(src, side, SLEEVE_FRACTION - 0.20)
        K.bisect(bm, point, axis, keep="above")
        hand_seed = tuple(src.tail[f"lowerarm_{side}"])
        arm = finish_bm(bm, src, f"skin_arm_{side}", "SkinBody", keep_component_from=hand_seed)
        parts.append(arm)
    # knees: between the sock top and the shorts hem, with hidden overlap on both sides
    bm = new_bm(src)
    K.bisect(bm, (0, 0, SOCK_TOP_Z - 9.0), (0, 0, 1), keep="above")
    K.bisect(bm, (0, 0, SHORTS_HEM_Z + 7.0), (0, 0, 1), keep="below")
    legs = [f for f in bm.faces if f.material_index != 0 or abs(f.calc_center_median().x) < 4.0]
    bmesh.ops.delete(bm, geom=legs, context="FACES")
    bm_part = finish_bm(bm, src, "skin_knees", "SkinBody")
    parts.append(subdivide(bm_part, 1))
    return parts


def src_family_name(src, index):
    name = src.dom_name[index]
    return name.rsplit("_", 1)[0] if name[-2:] in ("_l", "_r") else name


# --------------------------------------------------------------------------------------------------------------------
# Garments
# --------------------------------------------------------------------------------------------------------------------

JERSEY_GAP = [(150, 0.8), (141, 1.5), (130, 2.4), (118, 2.8), (104, 3.0), (100, 3.2), (96, 3.4)]
SLEEVE_GAP_START, SLEEVE_GAP_END = 2.0, 2.8
HEM_Z = 96.0              # untucked hurling jersey ending at the hip line, about 10 cm below the top of the shorts
HEM_CUT_Z = 101.0         # the jersey body is cut here (above the crotch) so it is one clean tube, then hangs to HEM_Z
SKIRT_CLEARANCE = 3.8     # cm of air kept between the hanging hem and the hips/shorts
SKIRT_RINGS = 3
LEG_FREE_Z = (96.0, 108.0)  # below this band the jersey stops following the thighs (it hangs from pelvis and spine)


def build_jersey_base(src):
    bm = new_bm(src)
    K.bisect(bm, (0, 0, HEM_CUT_Z), (0, 0, 1), keep="above")
    for side in ("l", "r"):
        cut_arm(bm, src, side, SLEEVE_FRACTION, keep="below")
    point, normal = neck_plane(0.0)
    K.bisect(bm, point, normal, keep="below")
    # extra edge loops so the collar rib and sleeve cuffs end on clean lines
    point, normal = neck_plane(-COLLAR_BAND)
    K.bisect(bm, point, normal, keep="below", clear=False)
    for side in ("l", "r"):
        length = float(np.linalg.norm(src.tail[f"upperarm_{side}"] - src.head[f"upperarm_{side}"]))
        p0, axis = arm_plane(src, side, SLEEVE_FRACTION - CUFF_BAND / length)
        K.bisect(bm, p0, axis, keep="below", faces=faces_with_code(bm, 1 if side == "l" else 2), clear=False)
    part = finish_bm(bm, src, "jersey", "Jersey", keep_component_from=(0, -8, 125))
    return part


def jersey_gap_fn(src):
    codes = region_codes(src)

    def fn(points, normals, info):
        z = info["z"]
        gap = gap_profile(z, JERSEY_GAP)
        arm = codes[info["nearest_vertex"]] > 0
        # sleeves: gap grows toward the hem of the sleeve, measured along the upper arm
        for side, code in (("l", 1), ("r", 2)):
            sel = codes[info["nearest_vertex"]] == code
            if sel.any():
                head = src.head[f"upperarm_{side}"]
                axis = src.bone_axis(f"upperarm_{side}")
                length = np.linalg.norm(src.tail[f"upperarm_{side}"] - head)
                t = ((points[sel] - head) @ axis) / length
                gap[sel] = np.interp(t, [0.0, SLEEVE_FRACTION], [SLEEVE_GAP_START, SLEEVE_GAP_END])
        return gap
    return fn


def tag_jersey_trim(src, jersey):
    """Collar rib and sleeve cuffs become JerseyTrim: faces whose every vertex lies beyond the pre-cut edge loops."""
    point, normal = neck_plane(0.0)
    cut_point, _ = neck_plane(-COLLAR_BAND)
    cut_d = float((cut_point - point) @ normal)
    verts = jersey.co
    vert_d = (verts - point) @ normal
    face_min = np.array([vert_d[list(p)].min() for p in jersey.polys])
    trim = face_min >= cut_d - 1e-3
    for side in ("l", "r"):
        p0, axis = arm_plane(src, side, SLEEVE_FRACTION)
        head, tail = src.head[f"upperarm_{side}"], src.tail[f"upperarm_{side}"]
        seg = tail - head
        t = np.clip(((verts - head) @ seg) / (seg @ seg), 0, 1)
        radial = np.linalg.norm(verts - (head + t[:, None] * seg), axis=1)
        da = (verts - p0) @ axis
        face_da = np.array([da[list(p)].min() for p in jersey.polys])
        face_radial = np.array([radial[list(p)].max() for p in jersey.polys])
        trim |= (face_da >= -CUFF_BAND - 1e-3) & (face_radial < 13.0)
    jersey.material = ["JerseyTrim" if flag else m for flag, m in zip(trim, jersey.material)]
    return jersey


def extend_skirt(src, part, z_from, z_to, rings=SKIRT_RINGS, clearance=SKIRT_CLEARANCE):
    """Continue the lower open loop of ``part`` straight down to ``z_to`` as a loosely hanging hem (flares clear of the hips)."""
    import HurlerKitShapes as S

    loops = S.ordered_boundary_loops(part.polys)
    loop = min(loops, key=lambda l: part.co[l][:, 2].mean())
    base = part.co[loop].copy()
    centre = base.mean(axis=0)
    co = [part.co]
    weights = [part.weights]
    polys = list(part.polys)
    material = list(part.material)
    smooth = list(part.smooth)
    previous = list(loop)
    top_weights = part.weights[loop]
    for k in range(1, rings + 1):
        t = k / rings
        ring = base.copy()
        ring[:, 2] = z_from + (z_to - z_from) * t
        # push each point outward (horizontally) until it clears the athlete by `clearance`
        radial = ring - np.array([centre[0], centre[1], ring[:, 2].mean()])
        radial[:, 2] = 0
        radial /= np.maximum(np.linalg.norm(radial, axis=1, keepdims=True), 1e-9)
        for _ in range(12):
            gap, _ = src.signed_gap(ring)
            low = gap < clearance
            if not low.any():
                break
            ring[low] += radial[low] * (clearance - gap[low] + 0.05)[:, None]
        ring = K.smooth_values(ring, np.array([(i, (i + 1) % len(ring)) for i in range(len(ring))]), 3, 0.5)
        start = sum(len(c) for c in co)
        co.append(ring)
        blend = 0.5 * t
        proj = src.project(ring)["weights"]
        weights.append((1 - blend) * top_weights + blend * proj)
        ids = list(range(start, start + len(ring)))
        for q in S.link_rings(previous, ids):
            polys.append(tuple(reversed(q)))
            material.append("Jersey")
            smooth.append(True)
        previous = ids
    out = K.Part(part.name, np.vstack(co), polys, material, None, np.vstack(weights), smooth)
    return out


def waist_leg_factor(z):
    """1 where a garment should follow the thighs fully (legs, torso), 0.3 across the waist band where jersey hem and shorts
    waistband overlap, so both layers there ride the pelvis together and slide over each other instead of shearing."""
    bump = S_smooth(z, 86.0, 98.0) * (1.0 - S_smooth(z, 108.0, 118.0))
    return 1.0 - 0.7 * bump


def free_from_legs(part):
    """Move part of the thigh influence of waist-band vertices onto the pelvis (shared by the jersey and the shorts)."""
    w = part.weights.copy()
    legs = [K.BONE_INDEX[b] for b in ("thigh_l", "thigh_r", "calf_l", "calf_r")]
    keep = waist_leg_factor(part.co[:, 2])
    moved = w[:, legs].sum(axis=1) * (1.0 - keep)
    w[:, legs] *= keep[:, None]
    w[:, K.BONE_INDEX["pelvis"]] += moved
    part.weights = w
    return part

def build_jersey(src, under=()):
    """Jersey fitted over the athlete and, via ``under`` (list of K.Surface), kept outside the shorts and other inner layers."""
    base = tag_jersey_trim(src, build_jersey_base(src))
    pins = [(np.array([0, 0, HEM_CUT_Z]), np.array([0, 0, 1.0])), neck_plane(0.0)]
    for side in ("l", "r"):
        point, axis = arm_plane(src, side, SLEEVE_FRACTION)
        pins.append((point, axis))
    fitted, _ = fit_shell(src, base, jersey_gap_fn(src), iterations=30, alpha=0.55, pin=pins, boundary_smooth=14,
                          field=smooth_field(src, 90), min_clearance=0.6)
    fitted = extend_skirt(src, fitted, HEM_CUT_Z, HEM_Z)
    fitted = free_from_legs(fitted)
    if under:
        fitted.co = K.separate_layers(fitted.co, fitted.polys, under, 1.7, iterations=18, smooth_alpha=0.4, reach=3)
    centres = np.array([fitted.co[list(p)].mean(axis=0) for p in fitted.polys])
    nearest, dy = nearest_axis_y(src, centres, ["pelvis", "spine_01", "spine_02", "spine_03", "neck", "upperarm_l", "upperarm_r"])
    trim = np.array([m == "JerseyTrim" for m in fitted.material])
    classes = (dy > 0).astype(int) + 2 * trim.astype(int)
    unwrapped = U.pelt_unwrap(fitted, classes)
    return thicken(subdivide(unwrapped, 1), 0.12)


def build_numbers(src, jersey, shorts):
    """Digit decal patches (slot Numbers): jersey back, jersey front (chest), left leg of the shorts.

    Each patch is two quad grids (one per digit) of about 1 cm cells, conformed to the outer cloth and floated 0.12 cm
    above it.  UV u in [0, 0.5] is digit A and [0.5, 1] digit B, v 0..1, so the material picks the atlas cells with DigitA and
    DigitB.  Skin weights are copied from the cloth underneath, so the decals deform exactly with it.
    """
    from mathutils.bvhtree import BVHTree

    def bvh_of(part):
        tris, _ = K.triangulate(part.polys)
        return BVHTree.FromPolygons([tuple(v) for v in part.co], [tuple(t) for t in tris], all_triangles=True)

    jersey_bvh, shorts_bvh = bvh_of(jersey), bvh_of(shorts)
    patches = []

    def patch(bvh, cloth, name, centre_x, centre_z, width, height, view_from, offset=0.12, gap=1.0, cell=1.0):
        """view_from -1: seen from in front of the player (digit A on the viewer's left = player's right); +1: from behind."""
        digit_w = (width - gap) / 2
        nx, nz = max(2, round(digit_w / cell)), max(2, round(height / cell))
        sign = 1.0 if view_from < 0 else -1.0
        ray_y, ray_dir = (-90.0, 1.0) if view_from < 0 else (90.0, -1.0)
        for digit in (0, 1):
            x_start = centre_x + sign * (-width / 2 + digit * (digit_w + gap))
            grid, normals = [], []
            for j in range(nz + 1):
                row, nrow = [], []
                for i in range(nx + 1):
                    x = x_start + sign * (i / nx) * digit_w
                    z = centre_z - height / 2 + (j / nz) * height
                    hit = bvh.ray_cast(Vector((x, ray_y, z)), Vector((0.0, ray_dir, 0.0)))
                    if hit[0] is None:
                        row.append(np.array([x, 0.0, z]))
                        nrow.append(np.array([0.0, -ray_dir * -1.0 if False else (-1.0 if view_from < 0 else 1.0), 0.0]))
                    else:
                        row.append(np.array(hit[0]) + np.array(hit[1]) * offset)
                        nrow.append(np.array(hit[1]))
                grid.append(row)
                normals.append(nrow)
            co = np.array(grid).reshape(-1, 3)
            mean_normal = np.array(normals).reshape(-1, 3).mean(axis=0)
            stride = nx + 1
            polys, loop_uv = [], []
            for j in range(nz):
                for i in range(nx):
                    a, b, c, d = j * stride + i, j * stride + i + 1, (j + 1) * stride + i + 1, (j + 1) * stride + i
                    u0, u1 = i / nx, (i + 1) / nx
                    v0, v1 = j / nz, (j + 1) / nz
                    quad = [(u0 * 0.5 + 0.5 * digit, v0), (u1 * 0.5 + 0.5 * digit, v0),
                            (u1 * 0.5 + 0.5 * digit, v1), (u0 * 0.5 + 0.5 * digit, v1)]
                    face = (a, b, c, d)
                    n = np.cross(co[b] - co[a], co[d] - co[a])
                    if float(n @ mean_normal) < 0:          # wind every decal quad so it faces away from the cloth
                        face = (a, d, c, b)
                        quad = [quad[0], quad[3], quad[2], quad[1]]
                    polys.append(face)
                    loop_uv.extend(quad)
            part = K.Part(name, co, polys, "Numbers", np.array(loop_uv), None, True)
            part.weights = K.transfer_weights(co, cloth)
            patches.append(part)

    patch(jersey_bvh, jersey, "number_back", 0.0, 129.0, 24.0, 21.0, +1)
    patch(jersey_bvh, jersey, "number_front", -9.0, 134.5, 8.4, 7.0, -1, cell=0.8)
    patch(shorts_bvh, shorts, "number_shorts", 14.2, 78.0, 9.0, 8.5, -1, cell=0.9)
    return patches


# --------------------------------------------------------------------------------------------------------------------
# Front/back classification, thickness, shorts, socks
# --------------------------------------------------------------------------------------------------------------------


def nearest_axis_y(src, centres, bones):
    """For face centres: (index of the nearest bone segment, signed y offset of the centre from that bone's axis)."""
    heads = np.array([src.head[b] for b in bones])
    tails = np.array([src.tail[b] for b in bones])
    seg = tails - heads
    t = np.clip(np.einsum("fbk,bk->fb", centres[:, None, :] - heads[None], seg) / np.einsum("bk,bk->b", seg, seg)[None], 0, 1)
    closest = heads[None] + t[:, :, None] * seg[None]
    dist = np.linalg.norm(centres[:, None, :] - closest, axis=2)
    nearest = dist.argmin(axis=1)
    rows = np.arange(len(centres))
    return nearest, centres[:, 1] - closest[rows, nearest, 1]


def thicken(part, thickness):
    """Give an open shell real thickness (inward) with a rim; inner faces keep the outer faces' material and UVs.

    The result carries ``face_layer``: 0 for the outer (visible) shell faces, 1 for the inner and rim faces."""
    obj = K.object_from_part(part, "thick_tmp", slot_order=sorted(set(part.material)))
    mod = obj.modifiers.new("Solid", "SOLIDIFY")
    mod.thickness = thickness
    mod.offset = -1.0
    mod.use_even_offset = True
    mod.use_rim = True
    mod.nonmanifold_thickness_mode = "CONSTRAINTS"
    bpy.context.view_layer.update()
    out = K.part_from_object(obj, part.name, world=False)
    K.remove_object(obj)
    original = K.Surface(part.co, part.polys)
    centres = np.array([out.co[list(p)].mean(axis=0) for p in out.polys])
    distance = np.array([original.bvh.find_nearest(Vector(c))[3] for c in centres])
    out.face_layer = [0 if d < 0.4 * thickness else 1 for d in distance]
    return out


def build_shorts(src, with_surface=False):
    bm = new_bm(src)
    K.bisect(bm, (0, 0, SHORTS_HEM_Z), (0, 0, 1), keep="above")
    K.bisect(bm, (0, 0, SHORTS_WAIST_Z), (0, 0, 1), keep="below")
    arms = [f for f in bm.faces if f.material_index != 0]
    bmesh.ops.delete(bm, geom=arms, context="FACES")
    base = finish_bm(bm, src, "shorts", "Shorts", keep_component_from=(0, -8, 95))

    def gap(points, normals, info):
        z = info["z"]
        g = gap_profile(z, [(106, 1.3), (96, 1.7), (86, 2.0), (78, 1.9), (70, 2.0)])
        return g + 0.5 * S_smooth(z, 102.8, 104.2) + 0.2 * S_smooth(z, 71.0, 70.0)   # raised waistband, flared hem
    pins = [(np.array([0, 0, SHORTS_HEM_Z]), np.array([0, 0, 1.0])), (np.array([0, 0, SHORTS_WAIST_Z]), np.array([0, 0, 1.0]))]
    fitted, _ = fit_shell(src, base, gap, iterations=20, alpha=0.5, pin=pins, field=smooth_field(src, 90), min_clearance=0.5)
    fitted = free_from_legs(fitted)
    surface = K.Surface(fitted.co, fitted.polys)
    centres = np.array([fitted.co[list(p)].mean(axis=0) for p in fitted.polys])
    nearest, dy = nearest_axis_y(src, centres, ["pelvis", "thigh_l", "thigh_r"])
    classes = (centres[:, 0] > 0).astype(int) * 2 + (dy > 0).astype(int)
    unwrapped = U.pelt_unwrap(fitted, classes)
    shell = thicken(subdivide(unwrapped, 1), 0.12)
    return (shell, surface) if with_surface else shell


def build_drawstring(src, shorts):
    """Knot and two cords at the front of the waistband (material Shorts, tinted by the trim colour)."""
    from mathutils.bvhtree import BVHTree
    import HurlerKitShapes as S

    tris, _ = K.triangulate(shorts.polys)
    bvh = BVHTree.FromPolygons([tuple(v) for v in shorts.co], [tuple(t) for t in tris], all_triangles=True)
    parts = []
    z = SHORTS_WAIST_Z - 2.4
    hit = bvh.ray_cast(Vector((0.0, -60.0, z)), Vector((0, 1, 0)))
    if hit[0] is None:
        return parts
    knot = np.array(hit[0]) + np.array(hit[1]) * 0.35
    parts.append(S.uv_sphere(knot, 0.45, 6, 10, "Shorts", "drawstring_knot", scale=(1, 0.8, 0.9)))
    for side, length, drift in ((1, 9.5, 1.6), (-1, 7.0, 2.4)):
        pts = []
        for t in np.linspace(0, 1, 9):
            x = side * (0.5 + drift * t + 0.3 * math.sin(t * math.pi))
            zz = knot[2] - length * t
            h = bvh.ray_cast(Vector((x, -60.0, zz)), Vector((0, 1, 0)))
            y = (h[0].y + h[1].y * (0.28 + 0.1 * t)) if h[0] is not None else knot[1] - 0.3
            pts.append((x, y, zz))
        parts.append(S.tube(np.array(pts), 0.17, 6, material="Shorts", name="drawstring_cord"))
        end = np.array(pts[-1])
        direction = np.array(pts[-1]) - np.array(pts[-2])
        direction /= np.linalg.norm(direction)
        parts.append(S.tube(np.array([end, end + direction * 1.1]), 0.24, 6, material="Shorts", name="aglet"))
    for p in parts:
        p.weights = K.transfer_weights(p.co, shorts)
    return parts


def build_socks(src):
    bm = new_bm(src)
    K.bisect(bm, (0, 0, SOCK_BOTTOM_Z), (0, 0, 1), keep="above")
    K.bisect(bm, (0, 0, SOCK_TOP_Z), (0, 0, 1), keep="below")
    doomed = [f for f in bm.faces if f.material_index != 0 or abs(f.calc_center_median().x) < 4.0 or f.calc_center_median().z > 100]
    bmesh.ops.delete(bm, geom=doomed, context="FACES")
    base = finish_bm(bm, src, "socks", "Socks")

    def gap(points, normals, info):
        z = info["z"]
        # tight knit: a little ease, plus a shin-guard bulge on the front of the shin
        g = np.full(len(z), 0.35)
        front = np.clip(-normals[:, 1], 0, 1)
        g += 0.55 * np.exp(-((z - 27.0) / 9.0) ** 2) * front
        g += 0.16 * S_smooth(z, 40.5, 43.5)              # thicker rib at the top band
        return g
    pins = [(np.array([0, 0, SOCK_BOTTOM_Z]), np.array([0, 0, 1.0])), (np.array([0, 0, SOCK_TOP_Z]), np.array([0, 0, 1.0]))]
    fitted, _ = fit_shell(src, base, gap, iterations=6, alpha=0.4, pin=pins)
    centres = np.array([fitted.co[list(p)].mean(axis=0) for p in fitted.polys])
    nearest, dy = nearest_axis_y(src, centres, ["calf_l", "calf_r"])
    classes = (centres[:, 0] > 0).astype(int) * 2 + (dy > 0).astype(int)
    unwrapped = U.pelt_unwrap(fitted, classes)
    return thicken(subdivide(unwrapped, 1), 0.10)
