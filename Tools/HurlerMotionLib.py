"""Procedural animation core for the Ashfield hurler skeleton (Blender 4.5 Python + numpy).

Authoring space is the character frame in centimetres: +Z up, the character faces -Y, its left side is +X. The 59-bone
deform skeleton is frozen; everything here reads joint positions and rest orientations from the rig at run time.

* ``RigModel``   rest data of the contract bones plus derived anatomy (limb hinges, palm frames, hurley grip, foot points).
* ``Solver``     pose parameters -> local rotations of the 59 bones (own forward kinematics, analytic two-bone IK for legs
                 and arms, spine/neck distribution, finger curls, hurley/ball hand targets).
* ``Clip``       keyed or generated pose parameter tracks, compiled into per-frame solutions with quality metrics.
* Blender helpers to write actions on the rig, export them through ``HurlerCommon.export_animation``, and measure foot
  sliding, loop closure, joint ranges, grip and contact errors.

Pose parameters (all optional, see ``NEUTRAL``): ``pelvis`` offset (cm), ``pelvis_r``/``spine``/``head`` as
[pitch (forward +), roll (lean toward +X), yaw (turn toward +X)] in degrees, feet ``lf``/``rf`` as ankle target
[x, y, z, yaw, pitch (toe up +), roll, toe bend] and the hands. The right hand always holds the hurley (frame target
``rh_*``); the left arm is rest-relative FK (``larm``) or an IK target (``lh_*``: sliotar frame, or the hurley handle).
"""

import math
from pathlib import Path

import numpy as np

FPS = 60
GRAVITY = 981.0
BALL_OFFSET = 3.6          # sliotar centre off the palm along the palm normal (ball_carry_l)
GRIP_DEPTH = 2.2           # hurley axis off the palm centre along the palm normal
SPINE_SHARE = (0.25, 0.35, 0.40)
HURLEY_SWEET = 60.0
HURLEY_BUTT = -22.0        # prop coordinates relative to the short-grip mount
HURLEY_TIP = 69.8
HURLEY_STRIKE_EXTENSION = 17.0
HURLEY_LEFT_GRIP = 10.0    # guide hand toward the bas from the dominant fist


# ----------------------------------------------------------------------------------------------------- maths
def unit(v):
    v = np.asarray(v, dtype=float)
    n = float(np.linalg.norm(v))
    return v / n if n > 1e-12 else v.copy()


def rx(deg):
    c, s = math.cos(math.radians(deg)), math.sin(math.radians(deg))
    return np.array([[1, 0, 0], [0, c, -s], [0, s, c]], dtype=float)


def ry(deg):
    c, s = math.cos(math.radians(deg)), math.sin(math.radians(deg))
    return np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]], dtype=float)


def rz(deg):
    c, s = math.cos(math.radians(deg)), math.sin(math.radians(deg))
    return np.array([[c, -s, 0], [s, c, 0], [0, 0, 1]], dtype=float)


def euler(pitch, roll, yaw):
    """Delta rotation in world axes: pitch about +X (forward lean +), roll about +Y, yaw about +Z, applied roll->pitch->yaw."""
    return rz(yaw) @ rx(pitch) @ ry(roll)


def axis_angle(axis, rad):
    x, y, z = unit(axis)
    c, s = math.cos(rad), math.sin(rad)
    k = 1 - c
    return np.array([[c + x * x * k, x * y * k - z * s, x * z * k + y * s],
                     [y * x * k + z * s, c + y * y * k, y * z * k - x * s],
                     [z * x * k - y * s, z * y * k + x * s, c + z * z * k]])


def mat_to_quat(m):
    """Rotation matrix -> (w, x, y, z)."""
    tr = m[0, 0] + m[1, 1] + m[2, 2]
    if tr > 0:
        s = math.sqrt(tr + 1.0) * 2
        q = (0.25 * s, (m[2, 1] - m[1, 2]) / s, (m[0, 2] - m[2, 0]) / s, (m[1, 0] - m[0, 1]) / s)
    elif m[0, 0] > m[1, 1] and m[0, 0] > m[2, 2]:
        s = math.sqrt(1.0 + m[0, 0] - m[1, 1] - m[2, 2]) * 2
        q = ((m[2, 1] - m[1, 2]) / s, 0.25 * s, (m[0, 1] + m[1, 0]) / s, (m[0, 2] + m[2, 0]) / s)
    elif m[1, 1] > m[2, 2]:
        s = math.sqrt(1.0 + m[1, 1] - m[0, 0] - m[2, 2]) * 2
        q = ((m[0, 2] - m[2, 0]) / s, (m[0, 1] + m[1, 0]) / s, 0.25 * s, (m[1, 2] + m[2, 1]) / s)
    else:
        s = math.sqrt(1.0 + m[2, 2] - m[0, 0] - m[1, 1]) * 2
        q = ((m[1, 0] - m[0, 1]) / s, (m[0, 2] + m[2, 0]) / s, (m[1, 2] + m[2, 1]) / s, 0.25 * s)
    q = np.array(q, dtype=float)
    return q / np.linalg.norm(q)


def quat_to_mat(q):
    w, x, y, z = q / np.linalg.norm(q)
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def rot_axis_angle(m):
    """Rotation matrix -> (unit axis, angle in radians in [0, pi])."""
    q = mat_to_quat(m)
    if q[0] < 0:
        q = -q
    angle = 2 * math.atan2(float(np.linalg.norm(q[1:])), float(q[0]))
    axis = q[1:]
    n = float(np.linalg.norm(axis))
    return (axis / n if n > 1e-12 else np.array([0.0, 1.0, 0.0])), angle


def rot_scale(m, f):
    axis, angle = rot_axis_angle(m)
    return axis_angle(axis, angle * f)


def rot_slerp(a, b, t):
    return a @ rot_scale(a.T @ b, t)


def twist_about_y(m):
    """Twist angle (radians) of a bone-local rotation about its own long (Y) axis."""
    q = mat_to_quat(m)
    if q[0] < 0:
        q = -q
    return 2 * math.atan2(q[2], q[0])


def frame_from(y_dir, side_dir, side_local):
    """Rotation whose local +Y maps to ``y_dir`` and whose local ``side_local`` axis maps to ``side_dir``."""
    e1 = np.array([0.0, 1.0, 0.0])
    e2 = np.asarray(side_local, float) - e1 * float(side_local[1])
    e2 = unit(e2)
    e3 = np.cross(e1, e2)
    f1 = unit(y_dir)
    f2 = np.asarray(side_dir, float) - f1 * float(np.dot(side_dir, f1))
    if np.linalg.norm(f2) < 1e-9:
        f2 = np.cross(f1, np.array([0.0, 0.0, 1.0]))
        if np.linalg.norm(f2) < 1e-9:
            f2 = np.cross(f1, np.array([1.0, 0.0, 0.0]))
    f2 = unit(f2)
    f3 = np.cross(f1, f2)
    return np.column_stack([f1, f2, f3]) @ np.column_stack([e1, e2, e3]).T


def orthonormal(v1, v2):
    """Unit v1 and the unit component of v2 orthogonal to it."""
    a = unit(v1)
    b = np.asarray(v2, float) - a * float(np.dot(v2, a))
    if np.linalg.norm(b) < 1e-9:
        b = np.cross(a, np.array([0.0, 0.0, 1.0]))
        if np.linalg.norm(b) < 1e-9:
            b = np.cross(a, np.array([1.0, 0.0, 0.0]))
    return a, unit(b)


def two_bone(root, target, pole, l1, l2, reach=0.998):
    """Analytic two-bone IK. Returns (upper dir, lower dir, hinge axis, joint pos, reached end pos)."""
    v = np.asarray(target, float) - root
    d = float(np.linalg.norm(v))
    if d < 1e-9:
        v, d = np.array([0.0, 0.0, -1.0]), 1e-9
    u = v / d
    dmax = (l1 + l2) * reach
    dmin = abs(l1 - l2) * 1.02 + 1e-3
    de = min(max(d, dmin), dmax)
    pv = np.asarray(pole, float) - u * float(np.dot(pole, u))
    if np.linalg.norm(pv) < 1e-6:
        pv = np.cross(u, np.array([1.0, 0.0, 0.0]))
        if np.linalg.norm(pv) < 1e-6:
            pv = np.cross(u, np.array([0.0, 1.0, 0.0]))
    vh = unit(pv)
    ca = max(-1.0, min(1.0, (l1 * l1 + de * de - l2 * l2) / (2 * l1 * de)))
    sa = math.sqrt(1 - ca * ca)
    t = ca * u + sa * vh
    joint = root + l1 * t
    end = root + u * de
    f = (end - joint) / l2
    hinge = np.cross(t, f)
    if np.linalg.norm(hinge) < 1e-8:
        hinge = np.cross(vh, u)
    return t, unit(f), unit(hinge), joint, end


# --------------------------------------------------------------------------------------------- interpolation
def pchip_tangents(t, y):
    n = len(t)
    h = np.diff(t)
    delta = np.diff(y, axis=0) / h[:, None]
    m = np.zeros_like(y)
    if n == 2:
        m[:] = delta[0]
        return m
    for k in range(1, n - 1):
        d0, d1 = delta[k - 1], delta[k]
        w1, w2 = 2 * h[k] + h[k - 1], h[k] + 2 * h[k - 1]
        same = d0 * d1 > 0
        with np.errstate(divide="ignore", invalid="ignore"):
            hm = (w1 + w2) / (w1 / np.where(d0 == 0, 1, d0) + w2 / np.where(d1 == 0, 1, d1))
        m[k] = np.where(same, hm, 0.0)

    def end(h0, h1, d0, d1):
        e = ((2 * h0 + h1) * d0 - h0 * d1) / (h0 + h1)
        e = np.where(np.sign(e) != np.sign(d0), 0.0, e)
        return np.where((np.sign(d0) != np.sign(d1)) & (np.abs(e) > 3 * np.abs(d0)), 3 * d0, e)

    m[0] = end(h[0], h[1], delta[0], delta[1])
    m[-1] = end(h[-1], h[-2], delta[-1], delta[-2])
    return m


def hermite_eval(tk, yk, mk, t):
    t = np.asarray(t, float)
    idx = np.clip(np.searchsorted(tk, t, side="right") - 1, 0, len(tk) - 2)
    h = (tk[idx + 1] - tk[idx])[:, None]
    s = np.clip((t - tk[idx]) / h[:, 0], 0.0, 1.0)[:, None]
    s2, s3 = s * s, s * s * s
    return ((2 * s3 - 3 * s2 + 1) * yk[idx] + (s3 - 2 * s2 + s) * h * mk[idx]
            + (-2 * s3 + 3 * s2) * yk[idx + 1] + (s3 - s2) * h * mk[idx + 1])


class Track:
    """Keyed parameter curve: monotone cubic (no overshoot) through the keys, zero velocity at the ends unless ``free``."""

    def __init__(self):
        self.keys = []

    def key(self, t, value, ease="auto"):
        self.keys.append((float(t), np.atleast_1d(np.asarray(value, dtype=float)), ease))
        return self

    def sample(self, times, free_ends=False):
        keys = sorted(self.keys, key=lambda k: k[0])
        tk = np.array([k[0] for k in keys])
        if len(keys) > 1 and np.any(np.diff(tk) <= 1e-9):
            raise ValueError(f"duplicate key times {tk}")
        yk = np.stack([k[1] for k in keys])
        if len(keys) == 1:
            return np.repeat(yk[:1], len(times), axis=0)
        mk = pchip_tangents(tk, yk)
        if not free_ends:
            mk[0] = 0.0
            mk[-1] = 0.0
        for i, k in enumerate(keys):
            if k[2] == "flat":
                mk[i] = 0.0
        return hermite_eval(tk, yk, mk, times)


# --------------------------------------------------------------------------------------------------- rig model
class RigModel:
    """Rest data and derived anatomy of the 59 contract bones, read from the armature at run time."""

    def __init__(self, armature, body=None, hurley=None):
        import bpy
        bones = [b for b in armature.data.bones if b.use_deform]
        order, seen = [], set()

        def visit(b):
            if b.name in seen:
                return
            if b.parent is not None:
                visit(b.parent)
            seen.add(b.name)
            order.append(b)

        for b in bones:
            visit(b)
        self.names = [b.name for b in order]
        self.idx = {n: i for i, n in enumerate(self.names)}
        n = self.n = len(self.names)
        self.parent = np.array([self.idx[b.parent.name] if b.parent is not None else -1 for b in order])
        self.head0 = np.zeros((n, 3))
        self.tail0 = np.zeros((n, 3))
        self.R0 = np.zeros((n, 3, 3))
        self.length = np.zeros(n)
        mw = np.array(armature.matrix_world)
        for i, b in enumerate(order):
            m = mw @ np.array(b.matrix_local)
            self.R0[i] = m[:3, :3]
            self.head0[i] = m[:3, 3]
            self.length[i] = b.length
            self.tail0[i] = self.head0[i] + self.R0[i] @ np.array([0.0, b.length, 0.0])
        self.Rel = np.zeros((n, 3, 3))
        self.off = np.zeros((n, 3))
        for i in range(n):
            p = self.parent[i]
            if p < 0:
                self.Rel[i], self.off[i] = self.R0[i], self.head0[i]
            else:
                self.Rel[i] = self.R0[p].T @ self.R0[i]
                self.off[i] = self.R0[p].T @ (self.head0[i] - self.head0[p])
        ix = self.idx
        self.l_thigh = float(self.length[ix["thigh_l"]])
        self.l_calf = float(self.length[ix["calf_l"]])
        self.l_upper = float(self.length[ix["upperarm_l"]])
        self.l_fore = float(self.length[ix["lowerarm_l"]])
        self.ankle_z = float(self.head0[ix["foot_l"]][2])
        self.s_local = {}
        self.arm_rest = {}
        for side in "lr":
            for upper, lower in ((f"thigh_{side}", f"calf_{side}"), (f"upperarm_{side}", f"lowerarm_{side}")):
                t_rest, f_rest = self.R0[ix[upper]][:, 1], self.R0[ix[lower]][:, 1]
                n_rest = unit(np.cross(t_rest, f_rest))
                self.s_local[upper] = self.R0[ix[upper]].T @ n_rest
                self.s_local[lower] = self.R0[ix[lower]].T @ n_rest
            u0 = unit(self.head0[ix[f"lowerarm_{side}"]] - self.head0[ix[f"upperarm_{side}"]])
            f0 = unit(self.head0[ix[f"hand_{side}"]] - self.head0[ix[f"lowerarm_{side}"]])
            self.arm_rest[side] = dict(S0=self.head0[ix[f"upperarm_{side}"]], E0=self.head0[ix[f"lowerarm_{side}"]],
                                       u0=u0, f0=f0, n0=unit(np.cross(u0, f0)))
        self.palm = {}
        for side in "lr":
            wrist, knuckle = self.head0[ix[f"hand_{side}"]], self.tail0[ix[f"hand_{side}"]]
            middle, thumb = self.head0[ix[f"middle_01_{side}"]], self.head0[ix[f"thumb_01_{side}"]]
            along = unit(middle - wrist)
            toward = thumb - middle
            toward = unit(toward - along * float(toward @ along))
            normal = unit(np.cross(along, toward) if side == "l" else np.cross(toward, along))
            self.palm[side] = dict(t=toward, a=along, n=normal, c=wrist + (knuckle - wrist) * 0.5)
        self.finger_axes = {}
        for side in "lr":
            n_palm = self.palm[side]["n"]
            for finger in ("thumb", "index", "middle", "ring", "pinky"):
                for link in (1, 2, 3):
                    name = f"{finger}_{link:02}_{side}"
                    d = unit(self.tail0[ix[name]] - self.head0[ix[name]])
                    ref = n_palm
                    if finger == "thumb":
                        ref = unit(0.55 * n_palm - 0.75 * self.palm[side]["t"])
                    self.finger_axes[name] = self.R0[ix[name]].T @ unit(np.cross(d, ref))
        self._hurley_frame(armature, hurley)
        self._foot_points(body)

    def _hurley_frame(self, armature, hurley):
        import bpy
        ix = self.idx
        if hurley is not None:
            armature.data.pose_position = "REST"
            bpy.context.view_layer.update()
            m = np.array(hurley.matrix_world)
            armature.data.pose_position = "POSE"
            bpy.context.view_layer.update()
            O = m[:3, :3]
            scale = np.linalg.norm(O, axis=0)
            O = O / scale
            G = m[:3, 3]
        else:  # fall back to the grip bone axes
            O = self.R0[ix["hurley_grip_r"]].copy()
            G = self.head0[ix["hurley_grip_r"]].copy()
        self.hurley_O = O          # columns: sweep (X), bas face normal (Y), handle butt->bas (Z)
        self.hurley_G = G          # grip point on the handle axis
        hand = ix["hand_r"]
        self.hurley_C = self.R0[hand].T @ O
        self.hurley_o = self.R0[hand].T @ (G - self.head0[hand])
        pr = self.palm["r"]
        self.palm_in_hurley = {k: O.T @ pr[k] for k in ("t", "a", "n")}   # right palm vectors in the hurley frame
        self.hurley_dir_rest = O[:, 2]
        self.hurley_sweet_rest = G + O[:, 2] * HURLEY_SWEET

    def _foot_points(self, body):
        ix = self.idx
        ankle = self.head0[ix["foot_l"]]
        heel = np.array([ankle[0], ankle[1] + 5.4, 0.0])
        toe = np.array([ankle[0] + 0.1, ankle[1] - 20.6, 0.0])
        if body is not None:
            groups = {g.index: g.name for g in body.vertex_groups}
            pts = []
            for v in body.data.vertices:
                if v.groups:
                    best = max(v.groups, key=lambda g: g.weight)
                    if groups[best.group] in ("foot_l", "ball_l"):
                        pts.append(np.array(v.co))
            pts = np.array(pts)
            sole = pts[pts[:, 2] < 2.0]
            ymax, ymin = sole[:, 1].max(), sole[:, 1].min()
            heel = np.array([sole[sole[:, 1] > ymax - 2.5][:, 0].mean(), ymax, 0.0])
            toe = np.array([sole[sole[:, 1] < ymin + 1.5][:, 0].mean(), ymin, 0.0])
        ball = np.array([self.head0[ix["ball_l"]][0], self.head0[ix["ball_l"]][1], 0.0])
        self.sole_rest = {"heel": heel, "ball": ball, "toe": toe}     # left foot, rest world, on the ground plane
        # ankle-relative vectors (rest axes) used by foot_target
        self.foot_pts = {k: v - ankle for k, v in self.sole_rest.items()}
        self.foot_pts["flat"] = np.array([0.0, 0.0, -ankle[2]])
        self.foot_pts["mid"] = (self.foot_pts["heel"] + self.foot_pts["ball"]) / 2

    # --- authoring helpers -------------------------------------------------------------------------------
    def hip_pos(self, side, pelvis, pelvis_r):
        ix = self.idx
        p = ix["pelvis"]
        d = euler(*pelvis_r)
        return self.head0[p] + np.asarray(pelvis, float) + d @ (self.head0[ix[f"thigh_{side}"]] - self.head0[p])

    def foot_target(self, side, px, py, yaw=0.0, pitch=0.0, roll=0.0, pivot="flat", lift=0.0, toe=0.0):
        """Ankle target so that sole point ``pivot`` (flat/heel/ball/toe/mid) lies at world (px, py, lift)."""
        sgn = 1.0 if side == "l" else -1.0
        d = rz(yaw) @ rx(-pitch) @ ry(roll)
        rp = self.foot_pts[pivot] * np.array([sgn, 1.0, 1.0])
        ankle = np.array([px, py, lift]) - d @ rp
        return np.array([ankle[0], ankle[1], ankle[2], yaw, pitch, roll, toe])

    def arm_rigid(self, side, flex=0.0, abd=0.0, rot=0.0, elb=0.0):
        """Rigid rotation of the rest arm: shoulder (flex fwd+, abd out+, rot internal+) then elbow flexion change.
        Returns a function mapping rest-pose forearm/hand points and vectors to the posed arm."""
        s = 1.0 if side == "l" else -1.0
        a = self.arm_rest[side]
        r_sh = rx(-flex) @ ry(-s * abd)
        u1 = r_sh @ a["u0"]
        r_sh = axis_angle(u1, math.radians(s * rot)) @ r_sh
        hinge = r_sh @ a["n0"]
        r_f = axis_angle(hinge, math.radians(elb)) @ r_sh
        e1 = a["S0"] + r_sh @ (a["E0"] - a["S0"])

        def point(p):
            return e1 + r_f @ (np.asarray(p, float) - a["E0"])

        def vec(v):
            return r_f @ np.asarray(v, float)

        return point, vec, r_sh, r_f

    def hurley_carry(self, flex=0.0, abd=0.0, rot=0.0, elb=0.0, tilt=0.0, across=0.0):
        """Hurley frame (grip pos, handle dir, face dir) for a rigidly rotated right arm; chest-space coordinates.
        ``tilt`` pitches the hurley bas down about the grip and ``across`` swings it toward the body's left."""
        point, vec, _, _ = self.arm_rigid("r", flex, abd, rot, elb)
        O = self.hurley_O
        r = rz(across) @ rx(tilt)
        return point(self.hurley_G), r @ vec(O[:, 2]), r @ vec(O[:, 1])

    def ball_carry(self, flex=0.0, abd=0.0, rot=0.0, elb=0.0):
        """Left palm/ball frame (ball centre, palm normal, finger dir) for a rigidly rotated left arm (chest space)."""
        point, vec, _, _ = self.arm_rigid("l", flex, abd, rot, elb)
        p = self.palm["l"]
        return point(p["c"] + p["n"] * BALL_OFFSET), vec(p["n"]), vec(p["a"])


# -------------------------------------------------------------------------------------------------- the solver
FINGER_NAMES = ("thumb", "index", "middle", "ring", "pinky")
FINGER_RELAX = {"thumb": (4, 6, 6), "index": (14, 20, 12), "middle": (18, 24, 14), "ring": (22, 26, 15), "pinky": (26, 28, 16)}
FINGER_GRIP = {"thumb": (15, 28, 30), "index": (62, 88, 55), "middle": (68, 92, 55), "ring": (74, 92, 52), "pinky": (80, 90, 50)}
FINGER_CUP = {"thumb": (14, 20, 14), "index": (34, 44, 24), "middle": (38, 48, 24), "ring": (42, 48, 24), "pinky": (46, 48, 24)}
FINGER_OPEN = {"thumb": (0, 0, 0), "index": (2, 3, 2), "middle": (2, 3, 2), "ring": (2, 3, 2), "pinky": (2, 3, 2)}

NEUTRAL = {
    "pelvis": (0.0, 0.0, 0.0), "pelvis_r": (0.0, 0.0, 0.0), "spine": (0.0, 0.0, 0.0), "head": (0.0, 0.0, 0.0),
    "jaw": 0.0, "lk": 0.0, "rk": 0.0, "larm": (0.0, 0.0, 0.0, 0.0), "lh_ik": 0.0, "lh_handle": 0.0,
    "lh_grip_z": HURLEY_LEFT_GRIP, "lh_grip_roll": 0.0, "clav_l": (0.0, 0.0), "clav_r": (0.0, 0.0),
    "fing_l": (0.15, 0.15, 0.15, 0.15, 0.15), "fing_r": (1.0, 1.0, 1.0, 1.0, 1.0), "fing_l_style": 0.0,
    "fing_r_style": 0.0,
}


class Solution:
    __slots__ = ("Q", "W", "H", "loc", "err", "targets")

    def quats(self):
        return np.array([mat_to_quat(q) for q in self.Q])


class _State:
    def __init__(self, rig):
        self.r = rig
        n = rig.n
        self.W = np.zeros((n, 3, 3))
        self.H = np.zeros((n, 3))
        self.Q = np.tile(np.eye(3), (n, 1, 1))
        self.done = np.zeros(n, bool)
        self.loc = np.zeros((n, 3))

    def parent_frame(self, b):
        p = self.r.parent[b]
        return (np.eye(3), np.zeros(3)) if p < 0 else (self.W[p], self.H[p])

    def head_of(self, b):
        wp, hp = self.parent_frame(b)
        return hp + wp @ self.r.off[b]

    def place(self, b, wb):
        wp, hp = self.parent_frame(b)
        self.Q[b] = self.r.Rel[b].T @ wp.T @ wb
        self.W[b] = wb
        self.H[b] = hp + wp @ (self.r.off[b] + self.r.Rel[b] @ self.loc[b])
        self.done[b] = True

    def place_local(self, b, q):
        wp, _ = self.parent_frame(b)
        self.place(b, wp @ self.r.Rel[b] @ q)

    def finish(self):
        for b in range(self.r.n):
            if not self.done[b]:
                self.place_local(b, np.eye(3))


class Solver:
    def __init__(self, rig):
        self.r = rig
        ix = rig.idx
        a = rig.head0[ix["foot_l"]]
        self.neutral = dict(NEUTRAL)
        self.neutral["lf"] = (14.0, a[1], a[2], 4.0, 0.0, 0.0, 0.0)
        self.neutral["rf"] = (-14.0, a[1], a[2], -4.0, 0.0, 0.0, 0.0)

    # --- pose access ---------------------------------------------------------------------------------------
    def _g(self, pose, name):
        return np.asarray(pose[name] if name in pose and pose[name] is not None else self.neutral[name], float)

    def chest_xform(self, pose):
        """Rigid transform (A, t): world = A @ p + t for chest-space (rest-aligned) coordinates carried by spine_03."""
        st = _State(self.r)
        self._body(st, pose)
        s3 = self.r.idx["spine_03"]
        p3 = st.W[s3] @ self.r.R0[s3].T
        return p3, st.H[s3] - p3 @ self.r.head0[s3]

    # --- body ----------------------------------------------------------------------------------------------
    def _body(self, st, pose):
        r, ix = self.r, self.r.idx
        st.place_local(ix["root"], np.eye(3))
        pr = self._g(pose, "pelvis_r")
        dp = euler(*pr)
        b = ix["pelvis"]
        target = r.head0[b] + self._g(pose, "pelvis")
        wr, hr = st.parent_frame(b)
        st.loc[b] = r.Rel[b].T @ (wr.T @ (target - hr) - r.off[b])
        st.place(b, dp @ r.R0[b])
        st.H[b] = target
        sp = self._g(pose, "spine")
        pd = dp
        for name, share in zip(("spine_01", "spine_02", "spine_03"), SPINE_SHARE):
            pd = pd @ euler(share * sp[0], share * sp[1], share * sp[2])
            st.place(ix[name], pd @ r.R0[ix[name]])
        p3 = pd
        hd = self._g(pose, "head")
        dh = euler(*hd)
        st.place(ix["neck"], p3 @ rot_scale(p3.T @ dh, 0.35) @ r.R0[ix["neck"]])
        st.place(ix["head"], dh @ r.R0[ix["head"]])
        return p3

    # --- legs ----------------------------------------------------------------------------------------------
    def _leg(self, st, pose, side, pel_yaw):
        r, ix = self.r, self.r.idx
        s = 1.0 if side == "l" else -1.0
        thigh, calf, foot, ball = (ix[f"{n}_{side}"] for n in ("thigh", "calf", "foot", "ball"))
        lf = self._g(pose, f"{side}f")
        ankle, yaw, pitch, roll, toe = lf[:3], lf[3], lf[4], lf[5], lf[6]
        pole = pose.get(f"{side}pole")
        if pole is None:
            pole = rz(0.6 * yaw + 0.4 * pel_yaw + s * float(self._g(pose, f"{side}k"))) @ np.array([0.0, -1.0, 0.0])
        t, f, hinge, _, reached = two_bone(st.head_of(thigh), ankle, pole, r.l_thigh, r.l_calf)
        st.place(thigh, frame_from(t, hinge, r.s_local[f"thigh_{side}"]))
        st.place(calf, frame_from(f, hinge, r.s_local[f"calf_{side}"]))
        st.place(foot, rz(yaw) @ rx(-pitch) @ ry(roll) @ r.R0[foot])
        st.place(ball, rz(yaw) @ rx(-(pitch + toe)) @ ry(roll) @ r.R0[ball])
        return float(np.linalg.norm(reached - ankle))

    # --- arms ----------------------------------------------------------------------------------------------
    def _fk_arm(self, side, larm, p3):
        r = self.r
        arm = r.arm_rest[side]
        _, _, r_sh, r_f = r.arm_rigid(side, *larm)
        u = p3 @ (r_sh @ arm["u0"])
        f = p3 @ (r_f @ arm["f0"])
        hinge = p3 @ (r_sh @ arm["n0"])
        w_hand = p3 @ r_f @ r.R0[r.idx[f"hand_{side}"]]
        return u, f, hinge, w_hand

    def _left_target(self, st, pose, p3, rh):
        """World-space left hand target (ball frame position, palm normal, finger dir) before IK/FK blending."""
        r = self.r
        pos = np.asarray(pose["lh_pos"], float)
        n, a = orthonormal(pose["lh_n"], pose["lh_a"])
        w = float(self._g(pose, "lh_handle"))
        if w > 1e-6 and rh is not None:
            handle_pos, o_t = rh["grip"], rh["O"]
            zl = float(self._g(pose, "lh_grip_z"))
            mirror = np.array([-1.0, 1.0, 1.0])
            shaft = o_t[:, 2]
            grip_roll = axis_angle(shaft, math.radians(float(self._g(pose, "lh_grip_roll"))))
            ta = grip_roll @ o_t @ (mirror * r.palm_in_hurley["a"])
            # The guide palm sits diagonally on the handle rather than copying the dominant hammer grip.
            cant = axis_angle(np.cross(ta, shaft), math.radians(14))
            ta = cant @ ta
            tn = cant @ grip_roll @ o_t @ (mirror * r.palm_in_hurley["n"])
            centre = handle_pos + o_t[:, 2] * zl - tn * GRIP_DEPTH
            hpos = centre + tn * BALL_OFFSET
            pos = pos * (1 - w) + hpos * w
            if w < 1.0:
                # Blend rigid palm frames: separately mixing their axes can collapse at half lock.
                src = np.column_stack([np.cross(a, n), a, n])
                dst = np.column_stack([np.cross(ta, tn), ta, tn])
                palm = rot_slerp(src, dst, w)
                n, a = palm[:, 2], palm[:, 1]
            else:
                n, a = tn, ta
        return pos, n, a

    def solve(self, pose, *, arms_only=False):
        r, ix = self.r, self.r.idx
        st = _State(r)
        p3 = self._body(st, pose)
        pel_yaw = float(self._g(pose, "pelvis_r")[2])
        err = {}
        targets = {}
        s3 = ix["spine_03"]
        a_chest = p3
        t_chest = st.H[s3] - p3 @ r.head0[s3]

        # right hand: the hurley frame
        if "rh_pos" in pose:
            g_pos = np.asarray(pose["rh_pos"], float)
            h_dir, f_dir = orthonormal(pose["rh_h"], pose["rh_f"])
        else:
            g_pos = a_chest @ r.hurley_G + t_chest
            h_dir, f_dir = a_chest @ r.hurley_O[:, 2], a_chest @ r.hurley_O[:, 1]
        o_t = np.column_stack([np.cross(f_dir, h_dir), f_dir, h_dir])
        rh = {"grip": g_pos, "O": o_t}
        targets["hurley_grip"] = g_pos
        targets["hurley_O"] = o_t

        # clavicles + arms
        for side in "rl":
            s = 1.0 if side == "l" else -1.0
            cl, up, lo, hd = (ix[f"{n}_{side}"] for n in ("clavicle", "upperarm", "lowerarm", "hand"))
            # neutral shoulder, to aim the shrug
            w_cl0 = p3 @ r.R0[cl]
            h_cl = st.H[s3] + st.W[s3] @ r.off[cl]
            s_neutral = h_cl + w_cl0 @ r.off[up]
            if side == "r":
                w_hand = o_t @ r.hurley_C.T
                wrist = g_pos - w_hand @ r.hurley_o
                reach_dir = wrist - s_neutral
                mode_ik, fk = True, None
            else:
                ik_w = float(self._g(pose, "lh_ik"))
                larm = self._g(pose, "larm")
                fk = self._fk_arm("l", larm, p3)
                mode_ik = ik_w > 1e-6
                if mode_ik:
                    pos, n_t, a_t = self._left_target(st, pose, p3, rh)
                    pal = r.palm["l"]
                    basis_t = np.column_stack([np.cross(n_t, a_t), a_t, n_t])
                    basis_0 = np.column_stack([pal["t"], pal["a"], pal["n"]])
                    rot = basis_t @ basis_0.T
                    w_hand_ik = rot @ r.R0[hd]
                    centre = pos - n_t * BALL_OFFSET
                    wrist_ik = centre - rot @ (pal["c"] - r.head0[hd])
                    targets["left_ball"] = pos
                    reach_dir = wrist_ik - s_neutral
                else:
                    reach_dir = (fk[0] * r.l_upper + fk[1] * r.l_fore)
            rc = p3.T @ unit(reach_dir)
            up_deg = min(22.0, max(0.0, 35.0 * (rc[2] + 0.3)))
            fwd_deg = min(16.0, max(-6.0, 22.0 * (-rc[1] - 0.35) + 10.0 * max(0.0, -s * rc[0] - 0.1)))
            manual = self._g(pose, f"clav_{side}")
            up_deg, fwd_deg = up_deg + manual[0], fwd_deg + manual[1]
            st.place(cl, p3 @ rz(-s * fwd_deg) @ ry(-s * up_deg) @ r.R0[cl])
            shoulder = st.head_of(up)
            pole = pose.get(f"{side}pole")
            if pole is None and f"{side}pole_c" in pose:
                pole = p3 @ unit(np.asarray(pose[f"{side}pole_c"], float))
            if pole is None:
                pole = p3 @ np.array([s * 0.45, 0.60, -0.65])
            if side == "l" and not mode_ik:
                st.place(up, frame_from(fk[0], fk[2], r.s_local[f"upperarm_{side}"]))
                st.place(lo, frame_from(fk[1], fk[2], r.s_local[f"lowerarm_{side}"]))
                st.place(hd, fk[3])
                err["lh"] = 0.0
            else:
                if side == "l":
                    # blend FK and IK targets when 0 < w < 1
                    wrist_fk = shoulder + fk[0] * r.l_upper + fk[1] * r.l_fore
                    pole_fk = (fk[0] * r.l_upper) - unit(wrist_fk - shoulder) * float((fk[0] * r.l_upper) @ unit(wrist_fk - shoulder))
                    ik_w = float(self._g(pose, "lh_ik"))
                    wrist = wrist_fk * (1 - ik_w) + wrist_ik * ik_w
                    w_hand = rot_slerp(fk[3], w_hand_ik, ik_w)
                    if "lpole" not in pose and ik_w < 1:
                        pole = unit(pole_fk) * (1 - ik_w) + unit(pole) * ik_w
                swivel = pose.get(f"{side}_wrist_swivel", 0.0)
                if swivel > 0.0:
                    # Preserve the authored elbow side; allow only a bounded swivel to meet the wrist.
                    axis = unit(wrist - shoulder)
                    reference = unit(pole - axis * (pole @ axis))
                    want = axis * (w_hand[:, 1] @ axis) - w_hand[:, 1]
                    turn = float(reference @ np.cross(unit(want), axis))
                    pole = axis_angle(axis, turn * swivel) @ reference
                t, f, hinge, _, reached = two_bone(shoulder, wrist, pole, r.l_upper, r.l_fore)
                w_up = frame_from(t, hinge, r.s_local[f"upperarm_{side}"])
                st.place(up, w_up)
                w_lo0 = frame_from(f, hinge, r.s_local[f"lowerarm_{side}"])
                q_hand = r.Rel[hd].T @ w_lo0.T @ w_hand
                tw = max(-1.2, min(1.2, twist_about_y(q_hand)))
                st.place(lo, w_lo0 @ axis_angle([0.0, 1.0, 0.0], 0.5 * tw))
                st.place(hd, w_hand)
                err["rh" if side == "r" else "lh"] = float(np.linalg.norm(reached - wrist))
            if not arms_only:
                self._fingers(st, pose, side)

        # The prop can move along the right fist's axis without changing the skeleton or the carry/pickup clips.
        st.loc[ix["hurley_grip_r"], 1] = pose.get("hurley_extension", 0.0)
        if arms_only:
            for name in ("ball_carry_l", "hurley_grip_r", "hurley_bas_r"):
                st.place_local(ix[name], np.eye(3))
        else:
            for side in "lr":
                err[f"{side}f"] = self._leg(st, pose, side, pel_yaw)
            st.finish()
        sol = Solution()
        sol.Q, sol.W, sol.H, sol.loc, sol.err, sol.targets = st.Q, st.W, st.H, st.loc, err, targets
        return sol

    def _fingers(self, st, pose, side):
        r = self.r
        curl = self._g(pose, f"fing_{side}")
        style = float(self._g(pose, f"fing_{side}_style"))   # 0 grip, 1 cup, 2 open (blend)
        for fi, finger in enumerate(FINGER_NAMES):
            for link in (1, 2, 3):
                name = f"{finger}_{link:02}_{side}"
                b = r.idx[name]
                grip, cup, rel, opn = (FINGER_GRIP[finger][link - 1], FINGER_CUP[finger][link - 1],
                                       FINGER_RELAX[finger][link - 1], FINGER_OPEN[finger][link - 1])
                full = grip * (1 - min(style, 1.0)) + cup * min(style, 1.0)
                if style > 1.0:
                    full = cup * (2 - style) + opn * (style - 1.0)
                angle = rel + float(curl[fi]) * (full - rel)
                st.place_local(b, axis_angle(r.finger_axes[name], math.radians(angle)))
