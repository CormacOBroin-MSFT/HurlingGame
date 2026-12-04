"""Parametric garments, skin pieces and shoes for the crowd, built as offset shells of the full-resolution MakeHuman body.

Every builder works on the *rest* (A-pose) body in centimetres and returns ``Part`` objects: a polygon mesh plus the UV rules
that map its faces into islands of the shared atlas (BuildCrowdAtlas.py). Parts are decimated, UV-mapped and skinned later
(BuildCrowdSpectators.finalize), so shells are built dense and smooth here. Garments are cut with exact iso-lines (hems,
cuffs, neck openings), inflated along the body normals with a relaxation pass (loose cloth bridges concavities, quilting
and cuffs shape the ease) and finished with turned rims after decimation.
"""

import math

import numpy as np
from mathutils import Vector

import BuildCrowdAtlas as atlas
from BuildCrowdMesh import Mesh, fbm3, loft, ring, smoothstep, tube, uv_sphere

ARM_BONES = ("upperarm_l", "lowerarm_l", "upperarm_r", "lowerarm_r")
HAND_BONES = ("hand_l", "hand_r") + tuple(f"{f}_{n:02}_{s}" for f in ("thumb", "index", "middle", "ring", "pinky")
                                          for n in (1, 2, 3) for s in ("l", "r"))
LEG_BONES = ("thigh_l", "calf_l", "thigh_r", "calf_r")
FOOT_BONES = ("foot_l", "foot_r", "ball_l", "ball_r")


def np_(v):
    return np.array([v[0], v[1], v[2]], dtype=np.float64)


def unit(v):
    v = np.asarray(v, dtype=np.float64)
    return v / (np.linalg.norm(v, axis=-1, keepdims=True) + 1e-12)


def side_sign(side):
    return 1.0 if side == "l" else -1.0


class UVRule:
    """Maps selected faces into one atlas island. ``select(ctx)`` -> bool per triangle, ``uv(P)`` -> (n, 2) normalised."""

    def __init__(self, island, select, uv, mirror=False):
        self.island, self.select, self.uv, self.mirror = island, select, uv, mirror


class Part:
    """A mesh plus how to UV-map and skin it. ``rules`` is ordered; the first matching rule claims a face."""

    def __init__(self, name, mesh, kind, rules, target_tris, rim=0.0, bone=None, smooth=True):
        self.name, self.mesh, self.kind, self.rules = name, mesh, kind, rules
        self.target_tris, self.rim, self.bone, self.smooth = target_tris, rim, bone, smooth


def polyline_project(points, poly):
    """Nearest point on a polyline for each of ``points``: (distance along it, closest point, tangent, segment)."""
    seg = [poly[i + 1] - poly[i] for i in range(len(poly) - 1)]
    lens = [np.linalg.norm(s) for s in seg]
    best = np.full(len(points), np.inf)
    out_t, out_c, out_tan, out_k = np.zeros(len(points)), np.zeros((len(points), 3)), np.zeros((len(points), 3)), np.zeros(len(points), dtype=int)
    cum = 0.0
    for k, (a, s, ln) in enumerate(zip(poly[:-1], seg, lens)):
        t = np.clip(((points - a) @ s) / (ln * ln), 0.0, 1.0)
        closest = a + t[:, None] * s[None, :]
        dist = np.linalg.norm(points - closest, axis=1)
        better = dist < best
        best[better] = dist[better]
        out_t[better] = cum + t[better] * ln
        out_c[better] = closest[better]
        out_tan[better] = s / ln
        out_k[better] = k
        cum += ln
    return out_t, out_c, out_tan, out_k


class Rest:
    """Rest-pose body analysis shared by the garment builders."""

    def __init__(self, body):
        from BuildCrowdCommon import kd_tree
        self.body = body
        self.H = body.height
        self.P = np.array([tuple(p) for p in body.points], dtype=np.float64)
        self.mesh = Mesh(self.P, body.faces)
        self.N = self.mesh.vertex_normals()
        self.dom = np.array(body.dominant_bone())
        self.tree = kd_tree([Vector(tuple(p)) for p in self.P])
        self.j = {n: np_(body.joint(n)) for n in ("pelvis", "spine-3", "spine-2", "spine-1", "neck", "head", "head-2", "jaw",
                                                  "mouth", "l-eye", "r-eye", "l-eye-target", "r-eye-target")}
        self.bones = {b.name: (np_(b.head_local), np_(b.tail_local)) for b in body.rig.data.bones}
        torso = np.isin(self.dom, ("pelvis", "spine_01", "spine_02", "spine_03")) & (np.abs(self.P[:, 0]) < 0.14 * self.H)
        self.zs = np.arange(0.0, self.H, 1.0)
        cy = np.full(len(self.zs), np.nan)
        for k, z in enumerate(self.zs):
            sel = torso & (np.abs(self.P[:, 2] - z) < 1.5)
            if sel.any():
                cy[k] = self.P[sel, 1].mean()
        good = ~np.isnan(cy)
        self.cy = np.interp(self.zs, self.zs[good], cy[good])
        self.head = self.head_landmarks()

    # --- landmarks ----------------------------------------------------------------------------------------------------
    def centre_y(self, z):
        return np.interp(z, self.zs, self.cy)

    def torso_angle(self, p):
        """Angle around the torso axis: 0 at the front (-Y), +pi/2 at the character's left (+X)."""
        return np.arctan2(p[:, 0], -(p[:, 1] - self.centre_y(p[:, 2])))

    def arm_path(self, side):
        up, low = self.bones[f"upperarm_{side}"], self.bones[f"lowerarm_{side}"]
        return [up[0], low[0], low[1]]

    def leg_path(self, side):
        th, ca, fo = self.bones[f"thigh_{side}"], self.bones[f"calf_{side}"], self.bones[f"foot_{side}"]
        return [th[0], ca[0], fo[0]]

    def path_point(self, poly, fraction):
        """Point and direction at ``fraction`` of the polyline's length."""
        total = sum(np.linalg.norm(poly[i + 1] - poly[i]) for i in range(len(poly) - 1))
        goal, cum = fraction * total, 0.0
        for i in range(len(poly) - 1):
            ln = np.linalg.norm(poly[i + 1] - poly[i])
            if goal <= cum + ln or i == len(poly) - 2:
                d = (poly[i + 1] - poly[i]) / ln
                return poly[i] + d * (goal - cum), d
            cum += ln

    def nearest(self, points):
        idx = np.array([self.tree.find(Vector(tuple(p)))[1] for p in points], dtype=np.int64)
        return self.dom[idx], idx

    def head_landmarks(self):
        eye = (self.j["l-eye"] + self.j["r-eye"]) / 2
        head_mask = np.isin(self.dom, ("head", "neck")) & (self.P[:, 2] > eye[2] - 0.12 * self.H)
        slab = head_mask & (np.abs(self.P[:, 2] - eye[2]) < 2.0)
        y_front, y_back = self.P[slab, 1].min(), self.P[slab, 1].max()
        front = head_mask & (np.abs(self.P[:, 0]) < 2.5) & (self.P[:, 1] < y_front + 4.0)
        chin_z = self.P[front & (self.P[:, 2] < self.j["mouth"][2]), 2].min()
        return dict(eye=eye, eye_x=abs(self.j["l-eye"][0]), y_front=y_front, y_back=y_back,
                    yc=(y_front + y_back) / 2, chin_z=chin_z, mouth_z=self.j["mouth"][2], eye_z=eye[2],
                    top_z=self.j["head-2"][2], neck_z=self.j["neck"][2])


# --- shell construction ----------------------------------------------------------------------------------------------
def inflate(mesh, ease, relax=0, relax_amount=0.5, noise=0.0, noise_scale=7.0, seed=0, floor=None, fixed=None):
    """Offset ``mesh`` along its vertex normals by ``ease`` (cm, array or scalar) with cloth-like relaxation."""
    n = mesh.vertex_normals()
    base = mesh.v.copy()
    ease = np.broadcast_to(np.asarray(ease, dtype=np.float64), (len(base),)).copy()
    if noise:
        ease += noise * fbm3(base, noise_scale, 3, seed)
    floor = ease.copy() if floor is None else np.broadcast_to(np.asarray(floor, dtype=np.float64), (len(base),))
    mesh.v = base + n * ease[:, None]
    for _ in range(relax):
        mesh.relax(1, relax_amount, fixed=fixed)
        depth = np.einsum("ij,ij->i", mesh.v - base, n)
        short = depth < floor
        mesh.v[short] += n[short] * (floor[short] - depth[short])[:, None]
    return mesh


def boundary_mask(mesh):
    fixed = np.zeros(len(mesh.v), dtype=bool)
    for loop in mesh.boundary_loops():
        fixed[loop] = True
    return fixed


# --- UV helpers ---------------------------------------------------------------------------------------------------------
def cylinder_u(angle):
    return (angle / (2 * math.pi)) % 1.0


def tube_uv(points, poly, inward_ref, v_range):
    """Cylindrical UVs around a polyline: u from the angle about the axis (0 toward ``inward_ref``), v from distance along it."""
    t, closest, tangent, _ = polyline_project(points, poly)
    w = points - closest
    ref = inward_ref[None, :] - tangent * np.sum(tangent * inward_ref[None, :], axis=1, keepdims=True)
    a = unit(ref)
    b = np.cross(tangent, a)
    angle = np.arctan2(np.sum(w * b, axis=1), np.sum(w * a, axis=1))
    v0, v1 = v_range
    return np.stack([cylinder_u(angle), np.clip((t - v0) / (v1 - v0), 0.0, 1.0)], axis=1)


# --- upper garments ---------------------------------------------------------------------------------------------------
# hem: fraction of stature; sleeve: fraction of the arm (shoulder -> elbow -> wrist) covered; ease in cm
UPPER_STYLES = {
    "puffer": dict(island="puffer", hem=0.505, sleeve=1.0, ease_t=3.3, ease_a=2.7, relax=5, bump=1.7, bump_period=12.5,
                   rim=1.2, collar="stand", collar_h=4.6, noise=0.4, tight_hem=0.62, tight_cuff=0.55, tris=2000),
    "parka": dict(island="parka", hem=0.440, sleeve=1.0, ease_t=3.0, ease_a=2.3, relax=10, bump=0.0, rim=1.1,
                  collar="stand", collar_h=6.0, noise=0.7, tight_hem=1.0, tight_cuff=0.7, tris=2000),
    "hoodie": dict(island="hoodie", hem=0.515, sleeve=1.0, ease_t=2.0, ease_a=1.6, relax=10, bump=0.0, rim=0.9,
                   collar="hood", collar_h=2.6, noise=0.55, tight_hem=0.7, tight_cuff=0.6, tris=1900),
    "jersey": dict(island="jersey", hem=0.535, sleeve=0.34, ease_t=1.3, ease_a=1.3, relax=6, bump=0.0, rim=0.5,
                   collar="crew", collar_h=1.3, noise=0.3, tight_hem=1.0, tight_cuff=0.8, tris=1700),
    "jersey2": dict(island="jersey2", hem=0.535, sleeve=0.34, ease_t=1.3, ease_a=1.3, relax=6, bump=0.0, rim=0.5,
                    collar="crew", collar_h=1.3, noise=0.3, tight_hem=1.0, tight_cuff=0.8, tris=1700),
    "coat": dict(island="coat", hem=0.385, sleeve=1.0, ease_t=2.6, ease_a=2.0, relax=14, bump=0.0, rim=1.0,
                 collar="lapel", collar_h=3.8, noise=0.4, tight_hem=1.0, tight_cuff=0.9, tris=2200),
    "tee": dict(island="jersey", hem=0.535, sleeve=0.30, ease_t=0.9, ease_a=0.8, relax=5, bump=0.0, rim=0.35,
                collar="crew", collar_h=0.6, noise=0.2, tight_hem=1.0, tight_cuff=1.0, tris=1500),
}


def upper_garment(rest, style, seed=0, **over):
    """Torso + sleeves shell (and collar part) for ``style``; returns a list of Parts."""
    st = dict(UPPER_STYLES[style])
    st.update(over)
    H = rest.H
    hem_z = st["hem"] * H
    neck = rest.j["neck"]
    r_open = 0.036 * H + (1.2 if st["collar"] in ("stand", "hood", "lapel") else 0.0)
    z_low, z_top = neck[2] - 0.045 * H, min(neck[2] + 0.02 * H, rest.head["chin_z"] - 1.0)
    mesh = rest.mesh.copy()

    def neck_field(p):
        r = np.hypot(p[:, 0], p[:, 1] - neck[1])
        d = np.maximum(p[:, 2] - z_top, np.minimum(r_open - r, p[:, 2] - z_low))
        if st["collar"] == "lapel":  # V opening at the front
            width = 0.07 * H
            tip = neck[2] - 0.10 * H
            v_edge = tip + (z_low - tip) * np.clip(np.abs(p[:, 0]) / width, 0.0, 1.0)
            in_v = (p[:, 1] < neck[1]) & (np.abs(p[:, 0]) < width)
            d = np.maximum(d, np.where(in_v, p[:, 2] - v_edge, -1.0))
        return d

    mesh = mesh.clip_field(neck_field(mesh.v))
    cy_neck = rest.centre_y(neck[2])
    mesh = mesh.clip_field(np.where(np.abs(mesh.v[:, 0]) < 0.19 * H, hem_z + 0.10 * (mesh.v[:, 1] - cy_neck) - mesh.v[:, 2], -1.0))
    cuff_info = {}
    for side in ("l", "r"):
        path = rest.arm_path(side)
        point, direction = rest.path_point(path, st["sleeve"] if st["sleeve"] < 1.0 else 0.985)
        field = np.where(mesh.v[:, 0] * side_sign(side) > 0.10 * H, (mesh.v - point) @ direction, -1.0)
        mesh = mesh.clip_field(field)
        cuff_info[side] = (point, direction)
    dom, _ = rest.nearest(mesh.v)
    arm = np.isin(dom, ARM_BONES + HAND_BONES) & (np.abs(mesh.v[:, 0]) > 0.085 * H)
    ease = np.where(arm, st["ease_a"], st["ease_t"]).astype(np.float64)
    if st["bump"]:
        phase_t = np.cos(2 * math.pi * (mesh.v[:, 2] - hem_z) / st["bump_period"])
        arm_len = np.zeros(len(mesh.v))
        for side in ("l", "r"):
            sel = arm & (mesh.v[:, 0] * side_sign(side) > 0)
            if sel.any():
                arm_len[sel] = polyline_project(mesh.v[sel], rest.arm_path(side))[0]
        phase = np.where(arm, np.cos(2 * math.pi * arm_len / (st["bump_period"] * 0.85)), phase_t)
        ease = ease + st["bump"] * (0.5 + 0.5 * phase) ** 0.7
    # elastic hem and cuffs pull the cloth in; extra ease over the waist keeps the top outside the trousers beneath it
    ease = ease + 0.9 * (1.0 - smoothstep(0, 14.0, mesh.v[:, 2] - hem_z)) * (~arm)
    ease = ease * (st["tight_hem"] + (1 - st["tight_hem"]) * smoothstep(0, 7.0, mesh.v[:, 2] - hem_z))
    for side in ("l", "r"):
        point, direction = cuff_info[side]
        sel = arm & (mesh.v[:, 0] * side_sign(side) > 0)
        distance = np.where(sel, -((mesh.v - point) @ direction), 99.0)
        ease = np.where(sel, ease * (st["tight_cuff"] + (1 - st["tight_cuff"]) * smoothstep(0, 7.0, distance)), ease)
    if st["collar"] == "hood":  # hood hanging down the upper back
        back = (mesh.v[:, 1] > cy_neck) & (np.abs(mesh.v[:, 0]) < 0.075 * H) & ~arm
        bag = smoothstep(neck[2] - 0.12 * H, neck[2] - 0.02 * H, mesh.v[:, 2]) * smoothstep(0.075 * H, 0.02 * H, np.abs(mesh.v[:, 0]))
        ease = ease + 2.6 * bag * back
    floor = ease * 0.55
    inflate(mesh, ease, st["relax"], 0.45, st["noise"], 6.5, seed, floor, boundary_mask(mesh))
    parts = [Part(f"{style}_shell", mesh, "cloth", shell_rules(rest, st["island"]), st["tris"], rim=st["rim"])]
    loops = sorted(mesh.boundary_loops(), key=lambda lp: -mesh.v[lp][:, 2].mean())
    if loops and st["collar"] != "none":
        parts.append(collar_part(rest, mesh.v[loops[0]], st, style))
    return parts


def shell_rules(rest, island):
    def is_arm(ctx, side):
        lab = ctx["labels"]
        tri = ctx["tris"]
        votes = np.isin(lab[tri], ARM_BONES + HAND_BONES).sum(axis=1)
        centre = ctx["P"][tri].mean(axis=1)
        return (votes >= 2) & (centre[:, 0] * side_sign(side) > 0.08 * rest.H)

    def sleeve_uv(side):
        path = rest.arm_path(side)
        inward = np.array([-side_sign(side), 0.0, 0.0])
        total = sum(np.linalg.norm(path[i + 1] - path[i]) for i in range(2))

        def fn(P):
            uv = tube_uv(P, path, inward, (0.0, total * 0.985))
            uv[:, 1] = 1.0 - uv[:, 1]  # v = 1 at the shoulder, 0 at the cuff
            return uv
        return fn

    def torso_uv(P):
        angle = rest.torso_angle(P)
        z0, z1 = 0.46 * rest.H, rest.j["neck"][2] - 0.02 * rest.H
        return np.stack([(angle / (2 * math.pi) + 0.5) % 1.0, np.clip((P[:, 2] - z0) / (z1 - z0), 0.0, 1.0)], axis=1)

    return [UVRule(f"{island}.sleeve", lambda c: is_arm(c, "l"), sleeve_uv("l")),
            UVRule(f"{island}.sleeve", lambda c: is_arm(c, "r"), sleeve_uv("r"), mirror=True),
            UVRule(f"{island}.torso", lambda c: np.ones(len(c["tris"]), dtype=bool), torso_uv)]


def collar_part(rest, loop_points, st, style):
    """Collar band (and hood roll) loft around the neck opening loop."""
    pts = np.asarray(loop_points)
    neck = rest.j["neck"]
    centre = np.array([0.0, neck[1], pts[:, 2].mean()])
    pts = pts[np.linspace(0, len(pts) - 1, 32, endpoint=False).astype(int)]
    radial = pts - centre
    radial[:, 2] = 0
    out = unit(radial)
    up = np.array([0.0, 0.0, 1.0])
    h = st["collar_h"]
    angle = np.arctan2(pts[:, 0] - centre[0], -(pts[:, 1] - centre[1]))
    back = smoothstep(math.radians(70), math.radians(140), np.abs(angle))
    kind = st["collar"]
    if kind == "lapel":  # turn-down collar: an open flared sheet (rings run top to bottom so normals face outward)
        rings = [pts + up * (h * 0.8) + out * 4.0, pts + up * h * 0.95 + out * 3.6, pts + up * h * 0.7 + out * 1.8,
                 pts + out * 0.6, pts - up * 1.0]
        mesh = loft(rings)
        rim = 0.5
    else:
        # closed roll: an elliptical section swept around the neck opening (clockwise section => outward normals)
        n = 9
        phi = -np.linspace(0, 2 * math.pi, n, endpoint=False)
        if kind == "crew":
            rx, ry, cx, cy = 0.8, 0.8 + h * 0.3, 0.3, h * 0.35
        elif kind == "stand":
            rx, ry, cx, cy = 1.2, h / 2 + 0.2, 0.7, h / 2 - 0.6
        else:  # hood: a bulky roll that grows into a bag at the back
            rx, ry, cx, cy = 1.2 + 1.8 * back, h / 2 + 0.3 + 1.6 * back, 0.5 + 1.2 * back, h / 2 + 0.5 + 0.8 * back
        rings = []
        for p in phi:
            dx = cx + rx * np.cos(p) + (0.25 * h * np.sin(p) * 0.2 if kind == "stand" else 0.0)
            dy = cy + ry * np.sin(p)
            rings.append(pts + out * np.broadcast_to(dx, (len(pts),))[:, None] + up * np.broadcast_to(dy, (len(pts),))[:, None])
        rings.append(rings[0])
        mesh = loft(rings)
        rim = 0.0

    def uv(P):
        a = np.arctan2(P[:, 0] - centre[0], -(P[:, 1] - centre[1]))
        z0 = pts[:, 2].mean() - 1.2
        return np.stack([(a / (2 * math.pi) + 0.5) % 1.0, np.clip((P[:, 2] - z0) / (h + 2.0), 0.0, 1.0)], axis=1)

    return Part(f"{style}_collar", mesh, "cloth", [UVRule(f"{st['island']}.collar", lambda c: np.ones(len(c["tris"]), dtype=bool), uv)],
                320, rim=rim)


# --- lower garments ---------------------------------------------------------------------------------------------------
LOWER_STYLES = {
    "jeans": dict(island="jeans", waist=0.575, ease_thigh=1.1, ease_calf=1.0, flare=1.4, hem_up=1.6, relax=8, noise=0.3, tris=1150,
                  rim=0.8),
    "chinos": dict(island="chinos", waist=0.585, ease_thigh=0.9, ease_calf=0.8, flare=0.5, hem_up=2.2, relax=8, noise=0.25, tris=1150,
                   rim=0.7),
    "track": dict(island="jeans", waist=0.57, ease_thigh=1.7, ease_calf=1.4, flare=-0.6, hem_up=1.4, relax=10, noise=0.45, tris=1150,
                  rim=0.9),
}


def lower_garment(rest, style, seed=0, cover_z=None, **over):
    """Trousers; ``cover_z`` is the hem height of the top worn over them (they then stop 6 cm above it, hidden underneath)."""
    st = dict(LOWER_STYLES[style])
    st.update(over)
    H = rest.H
    mesh = rest.mesh.copy()
    waist_z = st["waist"] * H
    if cover_z is not None:
        waist_z = min(waist_z, cover_z + 6.0)
    cy = rest.centre_y(waist_z)
    mesh = mesh.clip_field(np.maximum(mesh.v[:, 2] - (waist_z - 0.12 * (mesh.v[:, 1] - cy)), np.abs(mesh.v[:, 0]) - 0.2 * H))
    ankle_info = {}
    for side in ("l", "r"):
        ankle = rest.bones[f"foot_{side}"][0]
        knee = rest.bones[f"calf_{side}"][0]
        along = unit(ankle - knee)
        point = ankle - along * st["hem_up"]
        field = np.where(mesh.v[:, 0] * side_sign(side) > 0.0, (mesh.v - point) @ along, -1.0)
        mesh = mesh.clip_field(field)
        ankle_info[side] = (point, along)
    t_leg = np.zeros(len(mesh.v))
    for side in ("l", "r"):
        sel = mesh.v[:, 0] * side_sign(side) >= 0
        if sel.any():
            path = rest.leg_path(side)
            tt = polyline_project(mesh.v[sel], path)[0]
            t_leg[sel] = tt / sum(np.linalg.norm(path[i + 1] - path[i]) for i in range(2))
    ease = st["ease_thigh"] + (st["ease_calf"] - st["ease_thigh"]) * smoothstep(0.2, 0.7, t_leg) + st["flare"] * smoothstep(0.7, 1.0, t_leg)
    floor = ease * 0.6
    inflate(mesh, ease, st["relax"], 0.4, st["noise"], 7.0, seed, floor, boundary_mask(mesh))

    def is_leg(ctx):
        lab = ctx["labels"][ctx["tris"]]
        return np.isin(lab, LEG_BONES + FOOT_BONES).sum(axis=1) >= 2

    def leg_uv(side):
        path = rest.leg_path(side)
        total = sum(np.linalg.norm(path[i + 1] - path[i]) for i in range(2))
        inward = np.array([-side_sign(side), 0.0, 0.0])

        def fn(P):
            uv = tube_uv(P, path, inward, (0.0, total * 1.02))
            uv[:, 1] = 1.0 - uv[:, 1]
            return uv
        return fn

    def hips_uv(P):
        angle = rest.torso_angle(P)
        z0, z1 = rest.j["pelvis"][2] - 0.07 * H, waist_z + 0.01 * H
        return np.stack([(angle / (2 * math.pi) + 0.5) % 1.0, np.clip((P[:, 2] - z0) / (z1 - z0), 0.0, 1.0)], axis=1)

    rules = [UVRule(f"{st['island']}.leg", lambda c, s=s: is_leg(c) & (c["P"][c["tris"]].mean(axis=1)[:, 0] * side_sign(s) >= 0),
                    leg_uv(s), mirror=(s == "r")) for s in ("l", "r")]
    rules.append(UVRule(f"{st['island']}.hips", lambda c: np.ones(len(c["tris"]), dtype=bool), hips_uv))
    return [Part(f"{style}", mesh, "cloth", rules, st["tris"], rim=st["rim"])]


# --- shoes ------------------------------------------------------------------------------------------------------------
# heights (cm above the foot sole level) and widths along the shoe, heel (s = 0) to toe (s = 1)
SHOE_STYLES = {
    "trainer": dict(island="shoe_trainer", sole=2.4, top=[(0, 6.0), (0.10, 8.6), (0.26, 10.2), (0.45, 8.4), (0.65, 6.4), (0.85, 5.0), (1, 2.6)],
                    width=[(0, 0.56), (0.10, 0.78), (0.30, 0.92), (0.65, 1.0), (0.85, 0.93), (0.95, 0.72), (1, 0.36)], exp=2.7, tris=300),
    "boot": dict(island="shoe_boot", sole=2.6, top=[(0, 8.0), (0.10, 13.5), (0.28, 17.0), (0.45, 12.0), (0.65, 6.8), (0.85, 5.4), (1, 2.8)],
                 width=[(0, 0.60), (0.10, 0.82), (0.30, 0.95), (0.65, 1.02), (0.85, 0.95), (0.95, 0.74), (1, 0.38)], exp=2.5, tris=360),
    "brogue": dict(island="shoe_brogue", sole=2.0, top=[(0, 5.4), (0.10, 7.8), (0.26, 9.0), (0.45, 7.6), (0.65, 5.8), (0.85, 4.4), (1, 2.4)],
                   width=[(0, 0.52), (0.10, 0.74), (0.30, 0.88), (0.65, 0.97), (0.85, 0.90), (0.95, 0.66), (1, 0.32)], exp=2.9, tris=300),
}


def _interp(table, s):
    xs, ys = zip(*table)
    return np.interp(s, xs, ys)


def shoes(rest, style):
    """Lofted shoes (flat sole band, rounded toe) sized from each foot's bones; UV = around the section x along the length."""
    st = SHOE_STYLES[style]
    mesh = None
    frames = []
    for side in ("l", "r"):
        foot, ball = rest.bones[f"foot_{side}"], rest.bones[f"ball_{side}"]
        ankle = foot[0]
        toe_y = ball[1][1] - 1.2
        reach = ankle[1] - toe_y
        y_heel, y_toe = ankle[1] + 0.26 * reach, toe_y - 1.0
        width = 0.36 * (y_heel - y_toe) + 1.0
        centre_x = ankle[0] * 1.0
        frames.append((centre_x, y_heel, y_toe, width))
        sections = []
        count = 22
        for k in range(15):
            s = k / 14.0
            y = y_heel + (y_toe - y_heel) * s
            w = width * _interp(st["width"], s)
            top = _interp(st["top"], s) * (width / 10.4) ** 0.5
            bottom = -st["sole"]
            hh, zc = (top - bottom) / 2, (top + bottom) / 2
            t = -math.pi / 2 + np.linspace(0, 2 * math.pi, count, endpoint=False)
            e = st["exp"]
            x_ = -(w / 2) * np.sign(np.cos(t)) * np.abs(np.cos(t)) ** (2 / e)
            z_ = hh * np.sign(np.sin(t)) * np.abs(np.sin(t)) ** (2 / e) + zc
            sections.append(np.stack([centre_x - x_ * 1.0, np.full(count, y), z_], axis=1))
        piece = loft(sections, cap_start=True, cap_end=True)
        mesh = piece if mesh is None else mesh.merge(piece)

    def uv(P):
        out = np.zeros((len(P), 2))
        for centre_x, y_heel, y_toe, width in frames:
            sel = np.abs(P[:, 0] - centre_x) < width
            s = np.clip((y_heel - P[sel, 1]) / (y_heel - y_toe), 0, 1)
            w = width * _interp(st["width"], s) / 2
            top = _interp(st["top"], s) * (width / 10.4) ** 0.5
            bottom = -st["sole"]
            hh, zc = (top - bottom) / 2, (top + bottom) / 2
            xn = -(P[sel, 0] - centre_x) / np.maximum(w, 0.4)
            zn = (P[sel, 2] - zc) / np.maximum(hh, 0.4)
            angle = np.arctan2(zn, xn) + math.pi / 2
            out[sel, 0] = (angle / (2 * math.pi)) % 1.0
            out[sel, 1] = s
        return out

    return [Part(f"shoe_{style}", mesh, "cloth", [UVRule(st["island"], lambda c: np.ones(len(c["tris"]), dtype=bool), uv)],
                 st["tris"], rim=0.0)]


# --- skin pieces -------------------------------------------------------------------------------------------------------
HEAD_ISLAND = {"adult_man": "head_man_a", "adult_man_heavy": "head_man_b", "adult_man_b": "head_man_a",
               "adult_woman": "head_woman_a", "adult_woman_b": "head_woman_b", "older_man": "head_man_old",
               "older_woman": "head_woman_old", "teen": "head_teen", "child": "head_child"}

# canonical head texture layout: (landmark -> v) for height and (angle in degrees -> u offset from the centre) for azimuth
V_KNOTS = ("neck_low", 0.0), ("chin", 0.17), ("mouth", 0.285), ("nose", 0.385), ("eye", 0.50), ("brow", 0.575), ("hair", 0.70), ("top", 0.90)
U_KNOTS_DEG = (0.0, 0.0), (20.0, 0.12), (60.0, 0.30), (90.0, 0.38), (180.0, 0.5)


def head_uv_fn(rest):
    lm = rest.head
    z_knots = [rest.j["neck"][2] - 0.07 * rest.H, lm["chin_z"], lm["mouth_z"], lm["eye_z"] - (lm["eye_z"] - lm["mouth_z"]) * 0.38,
               lm["eye_z"], lm["eye_z"] + 0.03 * rest.H, lm["eye_z"] + 0.075 * rest.H, lm["top_z"]]
    v_knots = [v for _, v in V_KNOTS]
    eye_angle = math.degrees(math.atan2(lm["eye_x"], lm["yc"] - lm["y_front"] - 0.0))
    u_deg = [0.0, eye_angle, 60.0, 90.0, 180.0]
    u_val = [u for _, u in U_KNOTS_DEG]
    centre = np.array([0.0, lm["yc"], lm["eye_z"]])

    def fn(P):
        w = P - centre
        angle = np.degrees(np.arctan2(w[:, 0], -w[:, 1]))
        u = 0.5 + np.sign(angle) * np.interp(np.abs(angle), u_deg, u_val)
        v = np.interp(P[:, 2], z_knots, v_knots)
        v = np.where(P[:, 2] > z_knots[-1], np.interp(P[:, 2], [z_knots[-1], z_knots[-1] + 6.0], [v_knots[-1], 1.0]), v)
        # the crown is a pole of the cylindrical map: blend to a planar map there so triangles never wrap around the island
        crown = smoothstep_np(z_knots[-1] - 6.0, z_knots[-1] - 1.0, P[:, 2])
        u = u * (1 - crown) + (0.5 + 0.30 * w[:, 0] / 9.0) * crown
        return np.stack([u, np.clip(v, 0.0, 1.0)], axis=1)

    return fn


def smoothstep_np(a, b, x):
    t = np.clip((np.asarray(x, dtype=np.float64) - a) / (b - a), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def head_piece(rest, island=None):
    H = rest.H
    neck = rest.j["neck"]
    z_low = neck[2] - 0.07 * H
    keep = (np.isin(rest.dom, ("head", "neck")) & (rest.P[:, 2] > z_low)) | (
        (rest.P[:, 2] > z_low) & (np.hypot(rest.P[:, 0], rest.P[:, 1] - neck[1]) < 0.046 * H) & (rest.P[:, 2] < neck[2]))
    mesh = rest.mesh.select(keep)
    name = island or HEAD_ISLAND[rest.body.name]
    return Part("head", mesh, "skin", [UVRule(name, lambda c: np.ones(len(c["tris"]), dtype=bool), head_uv_fn(rest))], 1500, rim=0.0)


def hand_pieces(rest, sleeve=1.0):
    """Hands (with a wrist/forearm lead-in under the sleeve); the forearm shows when the sleeve is short."""
    parts = []
    for side in ("l", "r"):
        path = rest.arm_path(side)
        total = sum(np.linalg.norm(path[i + 1] - path[i]) for i in range(2))
        point, direction = rest.path_point(path, min(sleeve, 0.985) - 0.06)
        mine = np.array([(n.endswith(f"_{side}") and (n in ARM_BONES or n in HAND_BONES)) for n in rest.dom])
        mesh = rest.mesh.select(mine)
        mesh = mesh.clip_field(-((mesh.v - point) @ direction))
        frame = rest.body.hand_frame(side)
        origin = np_(frame["centre"])
        along, thumb = np_(frame["along"]), np_(frame["thumb"])

        def hand_uv(P, origin=origin, along=along, thumb=thumb, side=side):
            rel = P - origin
            u = 0.5 + (rel @ thumb) / 26.0 * (1 if side == "l" else -1)
            v = 0.5 + (rel @ along) / 26.0
            return np.stack([u, v], axis=1)

        def forearm_uv(P, side=side, path=path, total=total):
            uv = tube_uv(P, path, np.array([-side_sign(side), 0.0, 0.0]), (total * 0.3, total))
            return uv

        def is_forearm(ctx):
            lab = ctx["labels"][ctx["tris"]]
            return np.isin(lab, ARM_BONES).sum(axis=1) >= 2

        parts.append(Part(f"hand_{side}", mesh, "skin",
                          [UVRule("forearm", is_forearm, forearm_uv, mirror=(side == "r")),
                           UVRule("hand", lambda c: np.ones(len(c["tris"]), dtype=bool), hand_uv, mirror=False)],
                          320 if sleeve >= 0.9 else 440))
    return parts


def eyes(rest, iris_island="eye_0"):
    """Eyeball spheres at the eye joints, pupils toward the eye targets (UV: spherical, pupil at the island centre)."""
    parts = []
    lm = rest.head
    radius = 0.0084 * rest.H
    for side in ("l", "r"):
        centre = rest.j[f"{side}-eye"].copy()
        target = rest.j[f"{side}-eye-target"]
        forward = unit(target - rest.j[f"{side}-eye"])
        mesh = uv_sphere(centre, (radius, radius, radius), rings=8, segments=12)

        def uv(P, c=centre, f=forward):
            w = unit(P - c)
            up = np.array([0.0, 0.0, 1.0])
            a = unit(np.cross(up, f))
            b = np.cross(f, a)
            x, y = w @ a, w @ b
            return np.stack([0.5 + 0.45 * x, 0.5 + 0.45 * y], axis=1)

        parts.append(Part(f"eye_{side}", mesh, "eye", [UVRule(iris_island, lambda c: np.ones(len(c["tris"]), dtype=bool), uv)], 90, bone="head"))
    return parts
