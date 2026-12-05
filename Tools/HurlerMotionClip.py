"""Clips (keyed or generated pose tracks), compilation to per-frame solutions, quality metrics, and Blender IO.

``Clip`` collects parameter tracks for ``HurlerMotionLib.Solver``; hand targets are keyed in chest space (rigid with the
chest) or world (character) space and blended per frame. ``Clip.compile`` solves every frame and returns a ``Result``
with sign-continuous quaternions ready for ``write_action``.
"""

import math
from pathlib import Path

import numpy as np

import HurlerMotionLib as lib
from HurlerMotionLib import FPS, Track, mat_to_quat, unit


# ----------------------------------------------------------------------------------------------- hand frame keys
class FrameTrack:
    """Position + two direction vectors keyed in 'chest' or 'world' space, resolved to world space per frame."""

    def __init__(self):
        self.keys = []

    def key(self, t, pos, v1, v2, space="chest", ease="auto"):
        self.keys.append((float(t), np.asarray(pos, float), np.asarray(v1, float), np.asarray(v2, float), space, ease))

    def resolve(self, n, xforms):
        keys = sorted(self.keys, key=lambda k: k[0])
        names = ("pos_w", "pos_c", "v1_w", "v1_c", "v2_w", "v2_c", "s")
        tracks = {k: Track() for k in names}
        for t, pos, v1, v2, space, ease in keys:
            a, off = xforms[min(max(int(round(t * FPS)), 0), n)]
            if space == "chest":
                vals = dict(pos_c=pos, pos_w=a @ pos + off, v1_c=v1, v1_w=a @ v1, v2_c=v2, v2_w=a @ v2, s=1.0)
            else:
                vals = dict(pos_w=pos, pos_c=a.T @ (pos - off), v1_w=v1, v1_c=a.T @ v1, v2_w=v2, v2_c=a.T @ v2, s=0.0)
            for k in names:
                tracks[k].key(t, vals[k], ease)
        times = np.arange(n + 1) / FPS
        samp = {k: tracks[k].sample(times) for k in names}
        pos = np.zeros((n + 1, 3))
        v1 = np.zeros((n + 1, 3))
        v2 = np.zeros((n + 1, 3))
        for f in range(n + 1):
            a, off = xforms[f]
            s = float(np.clip(samp["s"][f, 0], 0.0, 1.0))
            pos[f] = (1 - s) * samp["pos_w"][f] + s * (a @ samp["pos_c"][f] + off)
            v1[f] = unit((1 - s) * samp["v1_w"][f] + s * (a @ samp["v1_c"][f]))
            v2[f] = unit((1 - s) * samp["v2_w"][f] + s * (a @ samp["v2_c"][f]))
        return pos, v1, v2


# ------------------------------------------------------------------------------------------------------- clip
class Clip:
    def __init__(self, name, n, family, loop=False, speed=0.0, carry=False, direction=(0.0, -1.0), notes=""):
        self.name, self.n, self.family = name, int(n), family
        self.loop, self.speed, self.carry, self.notes = loop, float(speed), carry, notes
        self.dir = unit(np.array([direction[0], direction[1], 0.0]))
        self.tracks, self.adds, self.arrays = {}, {}, {}
        self.mix, self.hand_mix, self.post = {}, {}, []
        self.frames = {"rh": FrameTrack(), "lh": FrameTrack()}
        self.hand_arrays = {}
        self.events = {}
        self.contact_point = None
        self.ball = None             # (n+1, 3) QA sliotar world path or None
        self.meta = {}

    # -- authoring
    def key(self, t, ease="auto", **params):
        for k, v in params.items():
            self.tracks.setdefault(k, Track()).key(t, v, ease)
        return self

    def add(self, t, ease="auto", **params):
        for k, v in params.items():
            self.adds.setdefault(k, Track()).key(t, v, ease)
        return self

    def base(self, **arrays):
        for k, v in arrays.items():
            v = np.asarray(v, float)
            self.arrays[k] = v if v.ndim == 2 else v[:, None]
        return self

    def hand(self, which, t, pos, v1, v2, space="chest", ease="auto"):
        self.frames[which].key(t, pos, v1, v2, space, ease)
        return self

    def hand_frames(self, which, pos, v1, v2, space="chest"):
        """Per-frame hand frame arrays (n+1, 3) given in 'chest' or 'world' space (used by generated clips)."""
        self.hand_arrays[which] = (np.asarray(pos, float), np.asarray(v1, float), np.asarray(v2, float), space)
        return self

    def event(self, name, t):
        self.events[name] = float(t)
        return self

    @property
    def duration(self):
        return self.n / FPS

    # -- compile
    def param_arrays(self, solver):
        """Per-frame arrays for every pose parameter except the hand targets."""
        n = self.n
        times = np.arange(n + 1) / FPS
        arr = {k: np.array(v, float) for k, v in self.arrays.items()}
        for k, tr in self.tracks.items():
            val = tr.sample(times)
            if k in self.mix and k in arr:
                w = np.asarray(self.mix[k], float)[:, None]
                val = (1 - w) * arr[k] + w * val
            arr[k] = val
        for k, tr in self.adds.items():
            base = arr.get(k)
            if base is None:
                base = np.tile(np.atleast_1d(np.asarray(solver.neutral[k], float)), (n + 1, 1))
            arr[k] = base + tr.sample(times)
        return arr

    @staticmethod
    def pose_at(arr, f):
        return {k: (v[f] if v.shape[1] > 1 else v[f, 0]) for k, v in arr.items()}

    def chest_xforms(self, solver, arr):
        return [solver.chest_xform(self.pose_at(arr, f)) for f in range(self.n + 1)]

    def compile(self, solver):
        n = self.n
        arr = self.param_arrays(solver)
        if any(ft.keys for ft in self.frames.values()) or self.hand_arrays:
            xf = self.chest_xforms(solver, arr)
            for which, (kp, k1, k2) in (("rh", ("rh_pos", "rh_h", "rh_f")), ("lh", ("lh_pos", "lh_n", "lh_a"))):
                base = None
                if which in self.hand_arrays:
                    pos, v1, v2, space = self.hand_arrays[which]
                    if space == "chest":
                        pos = np.array([xf[f][0] @ pos[f] + xf[f][1] for f in range(n + 1)])
                        v1 = np.array([xf[f][0] @ v1[f] for f in range(n + 1)])
                        v2 = np.array([xf[f][0] @ v2[f] for f in range(n + 1)])
                    base = (pos, v1, v2)
                if self.frames[which].keys:
                    track = self.frames[which].resolve(n, xf)
                    if base is not None and which in self.hand_mix:
                        w = np.asarray(self.hand_mix[which], float)[:, None]
                        track = ((1 - w) * base[0] + w * track[0],
                                 np.array([unit(v) for v in (1 - w) * base[1] + w * track[1]]),
                                 np.array([unit(v) for v in (1 - w) * base[2] + w * track[2]]))
                    base = track
                if base is not None:
                    arr[kp], arr[k1], arr[k2] = base
        poses = [self.pose_at(arr, f) for f in range(n + 1)]
        sols = [solver.solve(p) for p in poses]
        if self.loop:
            sols[n] = sols[0]
        res = Result(self, sols, poses)
        for fn in self.post:
            fn(res)
        return res


class Result:
    def __init__(self, clip, sols, poses):
        self.clip, self.sols, self.poses = clip, sols, poses
        self.name, self.n = clip.name, clip.n
        quats = np.array([s.quats() for s in sols])          # (frames, bones, 4)
        for f in range(1, len(quats)):                         # sign continuity per bone
            flip = np.sum(quats[f] * quats[f - 1], axis=1) < 0
            quats[f][flip] *= -1
        self.quats = quats
        self.loc = np.array([s.loc for s in sols])
        self.metrics = {}


# ------------------------------------------------------------------------------------------------- sole points
def sole_points(rig, sol, side):
    sgn = 1.0 if side == "l" else -1.0
    out = {}
    for key, bone in (("heel", "foot"), ("ball", "foot"), ("toe", "ball")):
        p_rest = rig.sole_rest[key] * np.array([sgn, 1.0, 1.0])
        b = rig.idx[f"{bone}_{side}"]
        out[key] = sol.H[b] + sol.W[b] @ (rig.R0[b].T @ (p_rest - rig.head0[b]))
    return out


def bone_dir(rig, sol, name):
    return sol.W[rig.idx[name]][:, 1]


def wrist_bend(rig, sol, side="r"):
    """Angle in degrees between the forearm axis and the hand axis (about 25 in the rest pose)."""
    c = float(np.clip(bone_dir(rig, sol, f"lowerarm_{side}") @ bone_dir(rig, sol, f"hand_{side}"), -1, 1))
    return math.degrees(math.acos(c))


def best_roll(solver, pose, g, h, f_des, span=84, step=6, penalty=0.12, left_weight=0.0):
    """Roll the hurley about its handle (within +-span degrees of the wanted face direction) to the most comfortable
    wrists (the left wrist counts by ``left_weight`` while that hand is on the handle). Returns (roll offset in
    degrees, right wrist bend in degrees)."""
    h, f0 = lib.orthonormal(h, f_des)
    p = dict(pose)
    best = (1e9, 0, 0.0)
    for dr in range(-span, span + 1, step):
        f = lib.axis_angle(h, math.radians(dr)) @ f0
        p.update(rh_pos=g, rh_h=h, rh_f=f)
        sol = solver.solve(p)
        bend = wrist_bend(solver.r, sol)
        cost = bend + penalty * abs(dr) + (60.0 if sol.err.get("rh", 0.0) > 0.4 else 0.0)
        if left_weight > 0:
            cost += left_weight * wrist_bend(solver.r, sol, "l") + (60.0 * left_weight if sol.err.get("lh", 0.0) > 0.4 else 0.0)
        if cost < best[0]:
            best = (cost, dr, bend)
    return best[1], best[2]


def roll_face(h, f_des, dr):
    h, f0 = lib.orthonormal(h, f_des)
    return lib.axis_angle(h, math.radians(dr)) @ f0


def orient_variant(h, f_des, tx, ty, dr):
    """The hurley orientation (handle, face) tilted by tx/ty degrees about two axes perpendicular to the handle and
    rolled by dr degrees about the tilted handle."""
    h0, f0 = lib.orthonormal(h, f_des)
    R = lib.axis_angle(f0, math.radians(tx)) @ lib.axis_angle(np.cross(h0, f0), math.radians(ty))
    h1, f1 = R @ h0, R @ f0
    return h1, lib.axis_angle(h1, math.radians(dr)) @ f1


def best_orient(solver, pose, g, h, f_des, tilt_span=24, tilt_step=12, roll_span=90, roll_step=18, w_roll=0.12, w_tilt=0.5, side="r"):
    """Coarse search over handle tilt and roll (right hand: hurley handle and face; left hand: finger direction and
    palm normal) for the most comfortable wrist at a fixed grip. Returns (tx, ty, dr, wrist bend)."""
    keys = ("rh_pos", "rh_h", "rh_f") if side == "r" else ("lh_pos", "lh_a", "lh_n")
    p = dict(pose)
    best = (1e9, 0, 0, 0, 0.0)
    for tx in range(-tilt_span, tilt_span + 1, tilt_step):
        for ty in range(-tilt_span, tilt_span + 1, tilt_step):
            for dr in range(-roll_span, roll_span + 1, roll_step):
                h1, f1 = orient_variant(h, f_des, tx, ty, dr)
                p.update({keys[0]: g, keys[1]: h1, keys[2]: f1})
                sol = solver.solve(p)
                bend = wrist_bend(solver.r, sol, side)
                cost = bend + w_roll * abs(dr) + w_tilt * math.hypot(tx, ty) + (60.0 if sol.err.get(f"{side}h", 0.0) > 0.4 else 0.0)
                if cost < best[0]:
                    best = (cost, tx, ty, dr, bend)
    return best[1:]


def joint_flex(rig, sol, upper, lower):
    c = float(np.clip(bone_dir(rig, sol, upper) @ bone_dir(rig, sol, lower), -1, 1))
    return math.degrees(math.acos(c))


def relax_hand(solver, clip, arr, xf, side, f0, f1, ramp=4, tilt_span=24, roll_span=90):
    """Per frame in [f0, f1] find the tilt and roll of the hurley (right hand) or of the palm frame (left hand) that are
    most comfortable for the wrist at the authored position, smooth them in time, fade them in and out over ``ramp``
    frames, and store dense world-space keys."""
    which = "rh" if side == "r" else "lh"
    n = clip.n
    ft = clip.frames[which]
    P, V1, V2 = ft.resolve(n, xf)                      # right: handle, face; left: palm normal, finger direction
    frames = list(range(f0, f1 + 1))
    ops = np.zeros((len(frames), 3))
    for i, f in enumerate(frames):
        pose = dict(clip.pose_at(arr, f))
        if side == "r":
            res = best_orient(solver, pose, P[f], V1[f], V2[f], tilt_span=tilt_span, roll_span=roll_span)
        else:
            res = best_orient(solver, pose, P[f], V2[f], V1[f], tilt_span=tilt_span, roll_span=roll_span, side="l")
        ops[i] = res[:3]
    for _ in range(3):
        sm = ops.copy()
        if len(sm) > 2:
            sm[1:-1] = 0.25 * ops[:-2] + 0.5 * ops[1:-1] + 0.25 * ops[2:]
        ops = sm
    keys = [k for k in ft.keys if not (f0 <= round(k[0] * FPS) <= f1)]
    for i, f in enumerate(frames):
        w = min(1.0, (i + 1) / (ramp + 1.0), (len(frames) - i) / (ramp + 1.0))
        if side == "r":
            v1, v2 = orient_variant(V1[f], V2[f], w * ops[i, 0], w * ops[i, 1], w * ops[i, 2])
        else:
            v2, v1 = orient_variant(V2[f], V1[f], w * ops[i, 0], w * ops[i, 1], w * ops[i, 2])
        keys.append((f / FPS, P[f], v1, v2, "world", "auto"))
    ft.keys = sorted(keys, key=lambda k: k[0])


def limit_elbow(solver, clip, arr, xf, emax=125.0, protect=(), taper=4, f0=0, f1=None, passes=3):
    """Resolve the right-hand track to per-frame targets and move the grip so the elbow neither folds beyond ``emax``
    degrees (grip pushed away from the shoulder) nor over-reaches (grip pulled in). The change is smoothed in time and
    fades out around the ``protect`` frames. The result replaces the track with dense world-space keys."""
    rig = solver.r
    n = clip.n
    f1 = n if f1 is None else f1
    sh = rig.idx["upperarm_r"]
    P, H, F = clip.frames["rh"].resolve(n, xf)
    P = P.copy()
    w = np.ones(n + 1)
    for pf in protect:
        for f in range(n + 1):
            w[f] = min(w[f], min(abs(f - pf) / float(taper), 1.0) ** 2)
    for it in range(passes):
        inc = np.zeros((n + 1, 3))
        for f in range(f0, f1 + 1):
            pose = dict(clip.pose_at(arr, f))
            p = P[f].copy()
            for _ in range(12):
                pose.update(rh_pos=p, rh_h=H[f], rh_f=F[f])
                sol = solver.solve(pose)
                fl = joint_flex(rig, sol, "upperarm_r", "lowerarm_r")
                err = sol.err.get("rh", 0.0)
                if fl > emax:
                    p = p + unit(p - sol.H[sh]) * min(0.4 * (fl - emax) + 0.2, 5.0)
                elif err > 0.15 and f not in protect:
                    p = p - unit(p - sol.H[sh]) * (err + 0.5)
                else:
                    break
            inc[f] = p - P[f]
        if not inc.any():
            break
        if it < passes - 1:
            for _ in range(2):
                inc[1:-1] = 0.25 * inc[:-2] + 0.5 * inc[1:-1] + 0.25 * inc[2:]
        P += inc * w[:, None]
    ft = FrameTrack()
    for f in range(n + 1):
        ft.key(f / FPS, P[f], H[f], F[f], "world", "auto")
    clip.frames["rh"] = ft


def analyze(rig, res):
    """Quality metrics written to res.metrics (and returned)."""
    clip, sols = res.clip, res.sols
    n = len(sols)
    m = {}
    # loop closure
    if clip.loop:
        pos = max(float(np.max(np.linalg.norm(sols[0].H - sols[-1].H, axis=1))), 0.0)
        ang = 0.0
        for b in range(rig.n):
            q0, q1 = res.quats[0][b], res.quats[-1][b]
            ang = max(ang, math.degrees(2 * math.acos(min(1.0, abs(float(q0 @ q1))))))
        m["loop_pos_cm"], m["loop_deg"] = pos, ang
    # anatomy
    knee = {s: [joint_flex(rig, so, f"thigh_{s}", f"calf_{s}") for so in sols] for s in "lr"}
    elbow = {s: [joint_flex(rig, so, f"upperarm_{s}", f"lowerarm_{s}") for so in sols] for s in "lr"}
    m["knee_flex"] = [round(min(min(knee["l"]), min(knee["r"])), 1), round(max(max(knee["l"]), max(knee["r"])), 1)]
    m["elbow_flex"] = [round(min(min(elbow["l"]), min(elbow["r"])), 1), round(max(max(elbow["l"]), max(elbow["r"])), 1)]
    m["wrist_bend_max"] = [round(max(wrist_bend(rig, so, "l") for so in sols), 0), round(max(wrist_bend(rig, so, "r") for so in sols), 0)]
    m["reach_err_cm"] = round(max(max(so.err.values()) for so in sols), 2)
    m["reach_err_hands_cm"] = round(max(max(so.err.get("rh", 0), so.err.get("lh", 0)) for so in sols), 2)
    # feet: ground penetration and drift
    lowest, drift = 0.0, 0.0
    drift_info = ""
    speed = clip.speed
    for side in "lr":
        series = {k: np.array([sole_points(rig, so, side)[k] for so in sols]) for k in ("heel", "toe")}
        series["ball"] = np.array([sole_points(rig, so, side)["ball"] for so in sols])
        for k, p in series.items():
            lowest = min(lowest, float(p[:, 2].min()))
            if k == "ball" or (speed <= 0 and not clip.meta.get("check_static_feet")):
                continue
            contact = p[:, 2] < 0.12
            f = 0
            while f < n:
                if not contact[f]:
                    f += 1
                    continue
                g = f
                while g < n and contact[g]:
                    g += 1
                if g - f >= 3:
                    t = np.arange(f, g) / FPS
                    world = p[f:g, :2] + (clip.dir[:2][None, :] * speed) * t[:, None]
                    d = float(np.max(np.linalg.norm(world - world.mean(axis=0), axis=1)))
                    if d > drift:
                        drift, drift_info = d, f"{side}.{k}@{f}-{g}"
                f = g
    m["sole_min_z_cm"] = round(lowest, 2)
    clear = 1e9
    for side in "lr":
        low = np.array([min(p[2] for p in sole_points(rig, so, side).values()) for so in sols])
        air = low[low > 0.45]
        if air.size:
            clear = min(clear, float(air.min()))
    if clear < 1e8:
        m["swing_clear_cm"] = round(clear, 2)
    if speed > 0 or clip.meta.get("check_static_feet"):
        m["foot_drift_cm"] = round(drift, 2)
        m["foot_drift_at"] = drift_info
    # pelvis excursion
    pel = np.array([so.H[rig.idx["pelvis"]] for so in sols])
    m["pelvis_z_range"] = [round(float(pel[:, 2].min()), 1), round(float(pel[:, 2].max()), 1)]
    bas = np.array([so.H[rig.idx["hurley_bas_r"]] for so in sols])
    vel = np.linalg.norm(np.diff(bas, axis=0), axis=1) * FPS
    m["bas_peak_speed_cm_s"] = round(float(vel.max()), 0)
    m["bas_peak_frame"] = int(vel.argmax())
    res.metrics = {**res.metrics, **m}
    return res.metrics


# ------------------------------------------------------------------------------------------- Blender actions
def prepare_rig(rig):
    for pb in rig.pose.bones:
        pb.rotation_mode = "QUATERNION"
        pb.location = (0, 0, 0)
        pb.rotation_quaternion = (1, 0, 0, 0)
        pb.scale = (1, 1, 1)


def write_action(rig_model, rig, res, fake_user=True, controls=None):
    """Create an action holding the rotations and the authored pelvis and hurley translations."""
    import bpy
    old = bpy.data.actions.get(res.name)
    if old is not None:
        bpy.data.actions.remove(old)
    action = bpy.data.actions.new(res.name)
    action.use_fake_user = fake_user
    frames = np.arange(res.n + 1, dtype=float)

    def put(path, index, group, values):
        fc = action.fcurves.new(data_path=path, index=index, action_group=group)
        keyed = frames if np.ptp(values) > 1e-9 else frames[:1]      # constant channels need one key only
        fc.keyframe_points.add(len(keyed))
        co = np.empty(2 * len(keyed))
        co[0::2], co[1::2] = keyed, values[:len(keyed)]
        fc.keyframe_points.foreach_set("co", co)
        for kp in fc.keyframe_points:
            kp.interpolation = "LINEAR"
        fc.update()

    for b, name in enumerate(rig_model.names):
        if name == "root":
            continue
        for i in range(4):
            put(f'pose.bones["{name}"].rotation_quaternion', i, name, res.quats[:, b, i])
    for name in ("pelvis", "hurley_grip_r"):
        for i in range(3):
            put(f'pose.bones["{name}"].location', i, name, res.loc[:, rig_model.idx[name], i])
    if controls:
        controls.write(action, res)
    return action


def assign(rig, action):
    if rig.animation_data is None:
        rig.animation_data_create()
    rig.animation_data.action = action


def verify_against_blender(rig_model, rig, res, frames=(0, None)):
    """Largest bone-head and bone-axis disagreement between the numpy solver and Blender's evaluation."""
    import bpy
    worst_pos, worst_ang = 0.0, 0.0
    sample = [f for f in (frames if frames[1] is not None else (0, res.n // 2, res.n))]
    for f in sample:
        bpy.context.scene.frame_set(int(f))
        bpy.context.view_layer.update()
        sol = res.sols[f]
        for b, name in enumerate(rig_model.names):
            pb = rig.pose.bones[name]
            head = np.array(pb.head)
            worst_pos = max(worst_pos, float(np.linalg.norm(head - sol.H[b])))
            y_axis = np.array(pb.matrix.to_3x3().col[1])
            worst_ang = max(worst_ang, math.degrees(math.acos(float(np.clip(unit(y_axis) @ sol.W[b][:, 1], -1, 1)))))
    return worst_pos, worst_ang
