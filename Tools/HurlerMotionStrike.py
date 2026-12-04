"""Strike clips: Strike_{Point,Goal,Pass,Clear}_{Stand,Run}.

Timeline (seconds, per kind): frame 0 is the carry pose (sliotar in the left palm at ``ball_carry_l``); the wind-up is a
monotonic coil to ``windup_peak`` with the ball still in the left hand; at ``windup_peak`` (= ``toss_start``) the left
hand tosses the ball a short arc toward the contact point and the right-hand swing runs through; at ``contact`` the
hurley's sweet spot (``hurley_bas_r``) is at ``contact_point_cm`` at peak speed; ``follow_peak`` is the end of the
follow-through and ``end`` a pose that blends into Idle_Free / Run_Free.

The swing is a piecewise-geodesic path through hurley frames W (wind-up) -> M (top) -> C (contact) -> P -> F
(follow-through), driven by an angle profile that accelerates into the contact and decelerates through the follow-through.
The hurley roll about its handle is chosen per frame for the most comfortable wrists.
"""

import math

import numpy as np

import HurlerMotionLib as lib
import HurlerMotionClip as mc
import HurlerMotionGait as gait
from HurlerMotionLib import FPS, GRAVITY, HURLEY_SWEET, orthonormal, rot_scale, unit

HOLD_FINGERS = gait.CARRY_FINGERS


def O_of(h, f):
    h, f = orthonormal(h, f)
    return np.column_stack([np.cross(f, h), f, h])


def hv(theta_deg, lean=0.0):
    """Handle direction in the vertical plane: 0 = up, +90 = forward horizontal, +125 = 35 degrees below horizontal."""
    t = math.radians(theta_deg)
    h = np.array([lean, -math.sin(t), math.cos(t)])
    return unit(h)


def face_of(h):
    """Bas face normal for a swing about the lateral axis: it faces back at the top and forward at contact."""
    return unit([0.0, h[2], -h[1]])


def catmull(points, lam):
    n = len(points)
    k = int(min(max(math.floor(lam), 0), n - 2))
    s = lam - k
    p0 = points[max(k - 1, 0)]
    p1, p2 = points[k], points[k + 1]
    p3 = points[min(k + 2, n - 1)]
    m1 = 0.5 * (p2 - p0) if k > 0 else (p2 - p1)
    m2 = 0.5 * (p3 - p1) if k + 2 < n else (p2 - p1)
    s2, s3 = s * s, s * s * s
    return (2 * s3 - 3 * s2 + 1) * p1 + (s3 - 2 * s2 + s) * m1 + (-2 * s3 + 3 * s2) * p2 + (s3 - s2) * m2


def min_rotation(a, b):
    """Smallest rotation taking unit vector a to unit vector b."""
    a, b = unit(a), unit(b)
    axis = np.cross(a, b)
    s = float(np.linalg.norm(axis))
    c = float(a @ b)
    if s < 1e-9:
        return np.eye(3) if c > 0 else lib.axis_angle(orthonormal(a, [1, 0, 0])[1], math.pi)
    return lib.axis_angle(axis / s, math.atan2(s, c))


def swing_path(frames, f_wp, f_c, f_f, p_exp, c_index=2, p_pos=1.5):
    """frames: [(grip pos, handle dir, face dir or None)] in world space, starting with the wind-up frame; the frame at
    ``c_index`` is the contact. A missing face direction is carried along with the smallest rotation of the handle.
    The hurley orientation follows an angle profile (exponent ``p_exp`` into the contact, matched decay after) and the
    grip travels the position keys on its own profile (exponent ``p_pos``), so the hands move at hand speeds while the
    bas whips. Returns (at(t) -> (pos, h, f), angular speed at contact in rad/s)."""
    Os, prev = [], None
    for _, h, f in frames:
        if f is None:
            f = min_rotation(prev[:, 2], h) @ prev[:, 1]
        O = O_of(h, f)
        Os.append(O)
        prev = O
    pos = [np.asarray(p, float) for p, _, _ in frames]
    angs = [lib.rot_axis_angle(Os[k].T @ Os[k + 1])[1] for k in range(len(Os) - 1)]
    cum = np.concatenate([[0.0], np.cumsum(angs)])
    phi_c, phi_f = cum[c_index], cum[-1]
    t_wp, t_c, t_f = f_wp / FPS, f_c / FPS, f_f / FPS
    omega = phi_c * p_exp / (t_c - t_wp)
    q = omega * (t_f - t_c) / (phi_f - phi_c)
    lam_c, lam_f = float(c_index), float(len(pos) - 1)
    q_pos = p_pos * lam_c * (t_f - t_c) / ((t_c - t_wp) * (lam_f - lam_c))

    def at(t):
        if t <= t_c:
            phi = phi_c * (max(t - t_wp, 0.0) / (t_c - t_wp)) ** p_exp
            lam = lam_c * (max(t - t_wp, 0.0) / (t_c - t_wp)) ** p_pos
        else:
            u = min((t - t_c) / (t_f - t_c), 1.0)
            phi = phi_c + (phi_f - phi_c) * (1 - (1 - u) ** q)
            lam = lam_c + (lam_f - lam_c) * (1 - (1 - u) ** q_pos)
        k = int(min(np.searchsorted(cum, phi, side="right") - 1, len(Os) - 2))
        k = max(k, 0)
        frac = (phi - cum[k]) / (cum[k + 1] - cum[k])
        R = Os[k] @ rot_scale(Os[k].T @ Os[k + 1], frac)
        return catmull(pos, lam), R[:, 2], R[:, 1]

    return at, omega


# ------------------------------------------------------------------------------------------------ definitions
PHASES = ("carry", "w1", "w2", "wp", "mid", "c", "p", "f", "r", "end")

# Point body keys per phase: pelvis xyz, pelvis rotation (pitch, roll, yaw), spine (pitch, roll, yaw), head (world).
POINT_BODY = dict(
    pelvis=[(0, 0, -0.8), (-1.5, 2, -3), (-3, 4, -5), (-4, 5, -6), (-2, 2, -6), (0, -2, -5), (2, -7, -3.5), (2, -9, -3), (1, -4, -1.5), (0, 0, -0.8)],
    pelvis_r=[(2, -0.7, 1), (3, -2, -8), (4, -3, -16), (5, -4, -24), (5, -3, -8), (3, 0, 6), (3, 2, 22), (3, 3, 30), (2.5, 1, 14), (2, -0.7, 1)],
    spine=[(2.5, 0.4, -1), (6, 1, -12), (9, 3, -22), (8, 5, -34), (9, 4, -12), (5, 0, 2), (6, -3, 22), (7, -5, 28), (5, -2, 10), (2.5, 0.4, -1)],
    head=[(1, 0.5, 1), (6, 0, -10), (9, 0, -18), (10, 0, -22), (10, 0, -10), (8, 0, 0), (-2, 0, 10), (-6, 0, 20), (-2, 0, 8), (1, 0.5, 1)],
)

POLES = [(-0.45, 0.60, -0.65), (-0.6, 0.4, -0.6), (-0.7, 0.3, -0.5), (-0.9, 0.35, -0.1), (-0.8, 0.3, -0.3),
         (-0.45, 0.35, -0.8), (-0.4, 0.4, -0.8), (-0.2, 0.5, -0.8), (-0.35, 0.55, -0.7), (-0.45, 0.60, -0.65)]


def scaled_body(yaw=1.0, pitch=1.0, shift=1.0, sink=1.0, pitch_c=0.0, head=1.0):
    """The Point body table scaled for another strike: yaw (coil/follow), pitch, pelvis shift/sink, extra lean at contact."""
    b = POINT_BODY
    out = {"pelvis": [], "pelvis_r": [], "spine": [], "head": []}
    base_z = -0.8
    for i in range(10):
        x, y, z = b["pelvis"][i]
        out["pelvis"].append((x * shift, y * shift, base_z + (z - base_z) * sink))
        pp, pr, py = b["pelvis_r"][i]
        out["pelvis_r"].append((2 + (pp - 2) * pitch, pr, py * yaw))
        sp, sr, sy = b["spine"][i]
        extra = pitch_c if PHASES[i] in ("w2", "wp", "mid", "c", "p", "f") else 0.0
        out["spine"].append((2.5 + (sp - 2.5) * pitch + extra, sr, sy * yaw))
        hp, hr, hy = b["head"][i]
        out["head"].append((hp * head, hr, hy * yaw))
    return out


# W/M/C/P/F: handle angle theta (0 up, +90 forward, >90 down-forward). Grips of W, M, P and F are in chest space
# (rest-aligned coordinates carried by the chest, so the arm geometry holds whatever the trunk does); the contact is
# world space. Handles of P and F are chest-space vectors.
KINDS = {
    "Point": dict(timing=(0.40, 0.55, 0.75, 1.00), contact=(-20, -72, 100), th=(-35, 22, 150),
                  wind=(((-38, -18, 118), (0.0, -0.70, 0.70)), ((-45, -2, 142), (-0.10, 0.30, 0.95))),
                  W=(-31, 12, 174), M=(-25, -20, 168), P=((-8, -42, 134), (0.30, -0.60, -0.74)),
                  F=((8, -36, 124), (0.65, -0.66, -0.40)), hold=(-10, -50, 90), body=scaled_body()),
    "Goal": dict(timing=(0.40, 0.55, 0.75, 1.00), contact=(-19, -76, 82), th=(-45, 30, 158),
                 wind=(((-36, -16, 112), (0.0, -0.7, 0.7)), ((-46, 0, 134), (-0.12, 0.45, 0.9))),
                 W=(-36, 14, 164), M=(-28, -28, 158), P=((-8, -46, 116), (0.25, -0.65, -0.72)),
                 F=((10, -38, 104), (0.62, -0.66, -0.42)), hold=(-12, -54, 76),
                 body=scaled_body(yaw=0.8, pitch=1.5, shift=1.0, sink=1.6, pitch_c=14.0)),
    "Pass": dict(timing=(0.20, 0.30, 0.45, 0.70), contact=(-18, -66, 94), th=(5, 60, 156),
                 wind=(((-36, -12, 118), (0.0, -0.65, 0.76)), ((-42, 0, 136), (-0.02, -0.35, 0.94))),
                 W=(-44, 8, 154), M=(-32, -12, 150), P=((-12, -40, 120), (0.20, -0.75, -0.62)),
                 F=((2, -36, 112), (0.50, -0.75, -0.42)), hold=(-10, -48, 88),
                 body=scaled_body(yaw=0.45, pitch=0.8, shift=0.5, sink=0.8)),
    "Clear": dict(timing=(0.45, 0.60, 0.80, 1.05), contact=(-23, -74, 98), th=(-60, 25, 144),
                  wind=(((-40, -18, 120), (0.0, -0.70, 0.70)), ((-48, 2, 146), (-0.12, 0.45, 0.9))),
                  W=(-34, 14, 172), M=(-26, -22, 166), P=((-8, -44, 130), (0.30, -0.60, -0.74)),
                  F=((10, -38, 120), (0.68, -0.62, -0.38)), hold=(-12, -52, 88),
                  body=scaled_body(yaw=1.3, pitch=1.2, shift=1.3, sink=1.3, pitch_c=4.0)),
}


def phase_times(kind):
    wp, tc, tf, end = kind["timing"]
    q = lambda t: round(t * FPS) / FPS
    return [0.0, q(0.35 * wp), q(0.70 * wp), wp, q(wp + 0.47 * (tc - wp)), tc, q(tc + 0.5 * (tf - tc)), tf, q(tf + 0.6 * (end - tf)), end]


def _frames_of(kind, wind_frame, xf, times):
    """World-space swing frames [W, M, C, P, F]: W as supplied, M/P/F carried by the chest at their phase times, C at
    the world contact point."""
    th_w, th_m, th_c = kind["th"]
    cpos = np.asarray(kind["contact"], float)
    hc = hv(th_c, -0.04)
    C = (cpos - HURLEY_SWEET * hc, hc, face_of(hc))

    def at_phase(i, pos, vec):
        A, t0 = xf[int(round(times[i] * FPS))]
        return A @ np.asarray(pos, float) + t0, A @ unit(vec)

    hm = hv(th_m, -0.05)
    pm, _ = at_phase(4, kind["M"], (0, 0, 1))
    pp, hp = at_phase(6, *kind["P"])
    pf, hf = at_phase(7, *kind["F"])
    return [wind_frame, (pm, hm, face_of(hm)), C, (pp, hp, None), (pf, hf, None)]


def solve_p(frames, f_wp, f_c, f_f, target_cm_s, c_index=2):
    """Angle-profile exponent that puts the sweet spot at ``target_cm_s`` at the contact instant."""
    eps = 0.15 / FPS
    t_c = f_c / FPS
    lo, hi = 1.0, 4.0
    for _ in range(18):
        mid = 0.5 * (lo + hi)
        at, _ = swing_path(frames, f_wp, f_c, f_f, mid, c_index)
        a, b = at(t_c - eps), at(t_c + eps)
        v = np.linalg.norm((a[0] + HURLEY_SWEET * a[1]) - (b[0] + HURLEY_SWEET * b[1])) / (2 * eps)
        lo, hi = (mid, hi) if v < target_cm_s else (lo, mid)
    return 0.5 * (lo + hi)


def reachable_hold(model, solver, clip, hold, n_vec, a_vec, f_wp, carry, margin=6.0):
    """Pull the ball's hold position at windup_peak toward the left shoulder until the left hand reaches it with some
    give in the elbow (the hold is authored in world space, the reach depends on how far the trunk has coiled)."""
    arr = clip.param_arrays(solver)
    pose = dict(clip.pose_at(arr, f_wp))
    A, t0 = solver.chest_xform(pose)
    cp, ch, cf = carry
    pose.update(rh_pos=A @ cp + t0, rh_h=A @ ch, rh_f=A @ cf, lh_n=n_vec, lh_a=a_vec)
    sh = model.idx["upperarm_l"]
    p = np.asarray(hold, float)
    for _ in range(6):
        pose["lh_pos"] = p
        sol = solver.solve(pose)
        err = sol.err.get("lh", 0.0)
        if err < 0.05:
            break
        p = p - unit(p - sol.H[sh]) * (err + margin)
    return p


def scoring_footwork(clip, model, body, times, run, low):
    """Gather onto the rear leg, step onto the left lead foot, then pivot off the rear toe."""
    lead = -39.0 if run else -32.0
    rear = 27.0 if run else 21.0
    plant = times[4]
    lf = model.foot_target("l", 17.0, lead, yaw=14)
    rf = model.foot_target("r", -17.5, rear, yaw=-38)
    pivot = model.foot_target("r", -17.5, rear - 8.0, yaw=-22, pivot="ball", pitch=-25, toe=24)
    clip.key(0.0, ease="flat", lf=model.foot_target("l", 14.5, -12, yaw=8), rf=rf)
    clip.key(times[2], lf=model.foot_target("l", 15.0, -14 if run else -10, yaw=9, lift=6.0 if run else 2.3), rf=rf)
    clip.key(times[3], lf=model.foot_target("l", 16.0, lead + 11, yaw=12, lift=6.5 if run else 4.5), rf=rf)
    clip.key(plant, ease="flat", lf=lf, rf=rf)
    clip.key(times[5], ease="flat", lf=lf, rf=pivot)
    clip.key(times[7], ease="flat", lf=lf, rf=pivot)
    clip.key(times[8], lf=lf, rf=model.foot_target("r", -14.0, -18.0, yaw=-7, lift=9.0))
    clip.key(times[9], ease="flat", lf=lf, rf=model.foot_target("r", -13.0, -43.0 if run else -26.0, yaw=-8))

    forward = (4, 7, 9, 8, -3, -15, -21, -22, -19, -15)
    lateral = (-1, -3, -6, -7, 0, 7, 10, 11, 7, 2)
    sink = (7, 9, 13, 14, 14, 13 if low else 9, 11 if low else 7, 9 if low else 5, 6, 5)
    for i, t in enumerate(times):
        pp, pr, py = body["pelvis_r"][i]
        sp, sr, sy = body["spine"][i]
        clip.key(t, ease="flat" if i in (0, 3, 5, 7, 9) else "auto",
                 pelvis=(lateral[i], forward[i], -sink[i]), pelvis_r=(pp, pr, py),
                 spine=(sp, sr, sy), head=body["head"][i])
    clip.event("lead_plant", plant).event("lead_release", times[7])
    clip.meta["lead_step_cm"] = abs(lead + 12.0)


def fit_two_handed_grip(clip, model, solver):
    arrays = clip.param_arrays(solver)
    chest = clip.chest_xforms(solver, arrays)
    right, handle, face = clip.frames["rh"].resolve(clip.n, chest)
    left, normal, direction = clip.frames["lh"].resolve(clip.n, chest)
    rolls = np.zeros(clip.n + 1)
    for frame in range(clip.n + 1):
        pose = clip.pose_at(arrays, frame)
        pose.update(rh_pos=right[frame], rh_h=handle[frame], rh_f=face[frame],
                    lh_pos=left[frame], lh_n=normal[frame], lh_a=direction[frame])
        lock = float(pose["lh_handle"])
        if lock > .12:
            def cost(roll):
                result = solver.solve({**pose, "lh_grip_roll": roll})
                bend = mc.wrist_bend(model, result, "l")
                return bend**2 + 70 * result.err.get("lh", 0)**2 + .26 * (roll - rolls[frame - 1])**2 + .025 * roll**2

            rolls[frame] = min(range(-160, 161, 10), key=cost)
    rolls[1:-1] = .2 * rolls[:-2] + .6 * rolls[1:-1] + .2 * rolls[2:]
    clip.base(lh_grip_roll=rolls)

    for frame in range(clip.n + 1):
        pose = clip.pose_at(arrays, frame)
        pose.update(rh_h=handle[frame], rh_f=face[frame], lh_n=normal[frame], lh_a=direction[frame], lh_grip_roll=rolls[frame])
        for attempt in range(40):
            pose.update(rh_pos=right[frame], lh_pos=left[frame])
            result = solver.solve(pose)
            right_error = result.err.get("rh", 0)
            left_error = result.err.get("lh", 0)
            elbow_limit = 146.0 if attempt < 12 else 148.0
            right_fold = mc.joint_flex(model, result, "upperarm_r", "lowerarm_r") - elbow_limit
            left_fold = mc.joint_flex(model, result, "upperarm_l", "lowerarm_l") - elbow_limit
            if max(right_error, left_error) < .12 and max(right_fold, left_fold) <= 0.0:
                break
            if right_error >= .12:
                right[frame] += .9 * (result.H[model.idx["hurley_grip_r"]] - right[frame])
            elif right_fold > 0.0:
                arm = result.H[model.idx["hand_r"]] - result.H[model.idx["upperarm_r"]]
                right[frame] += min(.6 * right_fold, 4.0) * unit(arm)
            if left_error >= .12 or left_fold > 0.0:
                if left_error >= .12:
                    delta = result.H[model.idx["ball_carry_l"]] - result.targets["left_ball"]
                else:
                    arm = result.H[model.idx["hand_l"]] - result.H[model.idx["upperarm_l"]]
                    delta = min(.6 * left_fold, 4.0) * unit(arm)
                lock = float(pose["lh_handle"])
                if lock >= .75:
                    right[frame] += .9 * delta
                else:
                    left[frame] += .9 * delta / (1.0 - lock)
    for name in ("rh", "lh"):
        clip.frames[name].keys.clear()
    clip.hand_frames("rh", right, handle, face, space="world")
    clip.hand_frames("lh", left, normal, direction, space="world")


def strike_clip(model, solver, name, kind_name, variant):
    kind = KINDS[kind_name]
    wp, tc, tf, end = kind["timing"]
    run = variant == "Run"
    n_end = int(round(end * FPS))
    scoring = kind_name in ("Point", "Goal")
    n = 80 if run and not scoring else n_end
    clip = mc.Clip(name, n, "strike", loop=False, speed=0.0, carry=True,
                   notes=f"{kind_name} strike from the hand ({variant.lower()}): "
                         + ("gather, plant the lead foot, lock the lower hand, transfer weight, and step out." if scoring
                            else "ball tossed from the left palm and struck at contact."))
    times = phase_times(kind)
    body = kind["body"]
    f_wp, f_c, f_f, f_end = int(round(wp * FPS)), int(round(tc * FPS)), int(round(tf * FPS)), n_end
    # ---- lower body and base arrays
    if scoring:
        scoring_footwork(clip, model, body, times, run, kind_name == "Goal")
    elif run:
        spec = gait.GAITS["Run"]
        free = gait.gait_clip(model, solver, "tmp_free", spec, False)
        tile = lambda a: np.concatenate([a, a[1:]], axis=0)
        clip.base(**{k: tile(free.arrays[k]) for k in ("pelvis", "pelvis_r", "spine", "head", "lf", "rf", "larm")})
        clip.hand_frames("rh", *(tile(v) for v in free.hand_arrays["rh"][:3]), "chest")
        # strike layer is additive on the run base: offsets relative to the carry phase, scaled for running
        for i, t in enumerate(times):
            ease = "flat" if PHASES[i] in ("carry", "wp", "f", "end") else "auto"
            dp = np.array(body["pelvis_r"][i]) - np.array(body["pelvis_r"][0])
            ds = np.array(body["spine"][i]) - np.array(body["spine"][0])
            dh = np.array(body["head"][i]) - np.array(body["head"][0])
            clip.add(t, ease=ease, pelvis_r=dp * [0.4, 0.4, 0.7], spine=ds * [0.6, 0.6, 0.8], head=dh * 0.6)
        clip.add(n / FPS, ease="flat", pelvis_r=(0, 0, 0), spine=(0, 0, 0), head=(0, 0, 0))
    else:
        for i, t in enumerate(times):
            ease = "flat" if PHASES[i] in ("carry", "wp", "f", "end") else "auto"
            clip.key(t, ease=ease, pelvis=body["pelvis"][i], pelvis_r=body["pelvis_r"][i], spine=body["spine"][i], head=body["head"][i])
        lf = model.foot_target("l", 14.5, 0.0, yaw=8.0)
        rf0 = model.foot_target("r", -14.5, -3.0, yaw=-8.0)
        rf1 = model.foot_target("r", -14.5, -3.0, yaw=-8.0, pivot="ball", pitch=-22.0, toe=22.0)
        rf2 = model.foot_target("r", -14.5, -3.0, yaw=-12.0, pivot="ball", pitch=-28.0, toe=28.0)
        clip.key(0.0, ease="flat", lf=lf, rf=rf0)
        clip.key(times[4], lf=lf, rf=rf0)
        clip.key(times[6], lf=lf, rf=rf1)
        clip.key(tf, lf=lf, rf=rf2)
        clip.key(times[8], lf=lf, rf=rf1)
        clip.key(end, ease="flat", lf=lf, rf=rf0)
        clip.key(0.0, ease="flat", larm=(2, -27, 0, -24))
        clip.key(end, ease="flat", larm=(2, -27, 0, -24))
    poles = [np.array(p) for p in POLES]
    for i, t in enumerate(times):
        clip.key(t, ease="flat" if PHASES[i] in ("carry", "wp", "f", "end") else "auto", rpole_c=poles[i])
    t_rel = round((tf + 0.1) * FPS) / FPS
    lock_at = (f_wp + max(2, round(.45 * (f_c - f_wp)))) / FPS
    release_at = (f_f + 3) / FPS
    for t, pole in ((0.0, (0.45, 0.6, -0.65)), (wp, (0.5, 0.5, -0.6)), (tc, (0.6, 0.4, -0.5)), (tf, (0.6, 0.5, -0.5)),
                    (end, (0.45, 0.6, -0.65))):
        clip.key(t, ease="flat" if t in (0.0, wp, end) else "auto", lpole_c=pole)
    if run and not scoring:
        clip.key(n / FPS, ease="flat", lpole_c=(0.45, 0.6, -0.65))
    # ---- left hand: ball in the palm until windup_peak, then it follows the toss, opens and relaxes
    bp, bn, ba = gait.CARRY_BALL
    carry_p, carry_h, carry_f = model.hurley_carry(flex=6, abd=-33, elb=-8, tilt=18)
    t_open = (f_wp + 1) / FPS
    clip.key(0.0, ease="flat", lh_ik=1.0, fing_l_style=1.0, fing_l=HOLD_FINGERS)
    clip.key(wp, ease="flat", lh_handle=0.0, lh_ik=1.0, fing_l_style=1.0, fing_l=HOLD_FINGERS)
    clip.key(t_open, lh_ik=1.0, fing_l_style=2.0, fing_l=(1, 1, 1, 1, 1))
    for t in (lock_at, tc, release_at):
        clip.key(t, ease="flat", lh_handle=1.0, lh_ik=1.0, fing_l_style=0.0, fing_l=(1.,) * 5)
    clip.key(end, ease="flat", lh_handle=0.0)
    clip.key(t_rel, lh_ik=1.0, fing_l_style=2.0, fing_l=(1, 1, 1, 1, 1))
    clip.key(end, ease="flat", lh_ik=0.0, fing_l_style=0.0, fing_l=(0.15,) * 5)
    if run and not scoring:
        clip.key(n / FPS, ease="flat", lh_ik=0.0, fing_l_style=0.0, fing_l=(0.15,) * 5)
    hold_n, hold_a = unit([0.05, 0.08, 1.0]), unit([-0.25, -1.0, 0.05])
    hold = reachable_hold(model, solver, clip, kind["hold"], hold_n, hold_a, f_wp, (carry_p, carry_h, carry_f))
    clip.meta["hold_cm"] = [round(float(v), 1) for v in hold]
    clip.hand("lh", 0.0, bp, bn, ba, "chest", "flat")
    clip.hand("lh", wp, hold, hold_n, hold_a, "world", "flat")
    clip.hand("lh", tc, (26.0, -18.0, 118.0), unit([0.20, 0.25, -1.0]), unit([0.30, -0.90, -0.20]), "chest")
    clip.hand("lh", t_rel, bp, bn, ba, "chest")
    clip.hand("lh", end, bp, bn, ba, "chest", "flat")
    arr = clip.param_arrays(solver)
    xf = clip.chest_xforms(solver, arr)
    lp, l1, l2 = clip.frames["lh"].resolve(n, xf)
    arr["lh_pos"], arr["lh_n"], arr["lh_a"] = lp, l1, l2
    # ---- right hand keys
    A_w, t0_w = xf[f_wp]
    w_h = hv(kind["th"][0], -0.05)                 # the handle at windup_peak is authored in world space like M and C
    wind = [(0.0, carry_p, carry_h, carry_f)]
    wind.append((times[1], np.asarray(kind["wind"][0][0], float), unit(kind["wind"][0][1]), face_of(unit(kind["wind"][0][1]))))
    wind.append((times[2], np.asarray(kind["wind"][1][0], float), unit(kind["wind"][1][1]), face_of(unit(kind["wind"][1][1]))))
    wind.append((wp, np.asarray(kind["W"], float), A_w.T @ w_h, A_w.T @ face_of(w_h)))
    for t, p, h, fa in wind:
        fr = int(round(t * FPS))
        A, t0 = xf[fr]
        if fr > 0:
            pose = dict(clip.pose_at(arr, fr))
            pose.update(lh_pos=lp[fr], lh_n=l1[fr], lh_a=l2[fr])
            if fr == f_wp:                         # the peak pose may tilt and roll the hurley for a comfortable wrist
                tx, ty, dr, bend = mc.best_orient(solver, pose, A @ p + t0, A @ unit(h), A @ unit(fa), tilt_span=36, roll_span=120)
                h_w, f_w = mc.orient_variant(A @ unit(h), A @ unit(fa), tx, ty, dr)
                h, fa = A.T @ h_w, A.T @ f_w
            else:
                dr, bend = mc.best_roll(solver, pose, A @ p + t0, A @ unit(h), A @ unit(fa), span=120)
                fa = A.T @ mc.roll_face(A @ unit(h), A @ unit(fa), dr)
        clip.hand("rh", t, p, h, fa, "chest", "flat" if fr in (0, f_wp) else "auto")
        last_h_chest, last_face_chest = h, fa
    A, t0 = xf[f_wp]
    W_world = (A @ np.asarray(kind["W"], float) + t0, A @ unit(last_h_chest), A @ unit(last_face_chest))
    frames = _frames_of(kind, W_world, xf, times)
    p_exp = solve_p(frames, f_wp, f_c, f_f, kind.get("speed", 2750.0))
    at, omega = swing_path(frames, f_wp, f_c, f_f, p_exp, c_index=2)
    path = {f: at(f / FPS) for f in range(f_wp, f_f + 1)}
    clip.meta["swing_exponent"] = round(float(p_exp), 2)
    swing = []
    for f in range(f_wp + 1, f_f + 1):
        p, h, fa = path[f]
        if f == f_c:
            dr = 0
        else:
            pose = dict(clip.pose_at(arr, f))
            pose.update(lh_pos=lp[f], lh_n=l1[f], lh_a=l2[f])
            dr, bend = mc.best_roll(solver, pose, p, h, fa, span=70)
        swing.append([f, p, h, fa, dr])
    drs = np.array([s[4] for s in swing], float)
    for _ in range(2):                            # smooth the roll sequence, keeping the contact frame as authored
        sm = drs.copy()
        sm[1:-1] = 0.25 * drs[:-2] + 0.5 * drs[1:-1] + 0.25 * drs[2:]
        sm[f_c - f_wp - 1] = 0.0
        drs = sm
    for (f, p, h, fa, _), dr in zip(swing, drs):
        clip.hand("rh", f / FPS, p, h, mc.roll_face(h, fa, dr), "world", "flat" if f == f_f else "auto")
    # return: follow-through frame -> relaxed carry (a direct blend; the orientation relief keeps the wrist comfortable)
    clip.hand("rh", end, carry_p, carry_h, carry_f, "chest", "flat")
    mc.relax_hand(solver, clip, arr, xf, "r", 1, f_wp - 1)
    mc.relax_hand(solver, clip, arr, xf, "r", f_c + 2, f_end - 1)
    mc.limit_elbow(solver, clip, arr, xf, emax=kind.get("elbow_max", 130.0), protect=(f_c,), taper=3, f0=0, f1=f_end)
    clip.event("lock_grip", lock_at).event("unlock_grip", release_at)
    fit_two_handed_grip(clip, model, solver)
    # ---- events
    clip.event("windup_start", 0.0).event("windup_peak", wp).event("toss_start", wp)
    clip.event("contact", tc).event("follow_peak", tf).event("end", end)
    clip.meta["omega_rad_s"] = round(float(omega), 1)
    clip.post.append(lambda res, f1=f_wp, f2=f_c: finish_strike(res, model, f1, f2))
    return clip


def finish_strike(res, model, f_wp, f_c):
    """Contact point, ball path and strike metrics from the solved pose."""
    ix = model.idx
    clip = res.clip
    bas = np.array([s.H[ix["hurley_bas_r"]] for s in res.sols])
    palm = np.array([s.H[ix["ball_carry_l"]] for s in res.sols])
    clip.contact_point = bas[f_c].copy()
    vel = np.linalg.norm(np.diff(bas, axis=0), axis=1) * FPS
    res.metrics["contact_speed_cm_s"] = round(float(vel[f_c - 1:f_c + 1].max()), 0)
    res.metrics["peak_speed_frame"] = int(vel.argmax())
    n = clip.n
    ball = np.zeros((n + 1, 3))
    ball[: f_wp + 1] = palm[: f_wp + 1]
    T = (f_c - f_wp) / FPS
    up = np.array([0, 0, 1.0])
    v0 = (bas[f_c] - palm[f_wp] + 0.5 * GRAVITY * T * T * up) / T
    for f in range(f_wp + 1, f_c + 1):
        t = (f - f_wp) / FPS
        ball[f] = palm[f_wp] + v0 * t - 0.5 * GRAVITY * up * t * t
    fdir = res.sols[f_c].targets["hurley_O"][:, 1]
    for f in range(f_c + 1, n + 1):
        t = (f - f_c) / FPS
        ball[f] = bas[f_c] + fdir * 2800.0 * t - 0.5 * GRAVITY * up * t * t
    clip.ball = ball
    res.metrics["toss_cm"] = [round(float(x), 1) for x in (bas[f_c] - palm[f_wp])]
    res.metrics["ball_hand_err_cm"] = round(float(np.max([np.linalg.norm(res.sols[f].H[ix["ball_carry_l"]] - palm[f]) for f in range(f_wp)])), 2)
    lock = round(clip.events["lock_grip"] * FPS)
    unlock = round(clip.events["unlock_grip"] * FPS)
    grip = np.array([s.H[ix["hurley_grip_r"]] for s in res.sols])
    axis = (bas - grip) / HURLEY_SWEET
    lower_grip = grip + axis * lib.HURLEY_LEFT_GRIP
    res.metrics["locked_grip_gap_cm"] = round(float(np.linalg.norm(palm[lock:unlock + 1] - lower_grip[lock:unlock + 1], axis=1).max()), 2)
    if "lead_plant" in clip.events:
        start = round(clip.events["lead_plant"] * FPS)
        stop = round(clip.events["lead_release"] * FPS)
        sole = np.array([mc.sole_points(model, sol, "l")["heel"] for sol in res.sols[start:stop + 1]])
        res.metrics["lead_plant_drift_cm"] = round(float(np.linalg.norm(sole - sole[0], axis=1).max()), 2)


def build_strike_clips(model, solver, names=None):
    out = []
    for kind_name in KINDS:
        for variant in ("Stand", "Run"):
            name = f"Strike_{kind_name}_{variant}"
            if names and name not in names:
                continue
            out.append(strike_clip(model, solver, name, kind_name, variant))
    if not names or "Hand_Pass" in names:
        out.append(hand_pass_clip(model, solver))
    return out


def hand_pass_clip(model, solver):
    clip = mc.Clip("Hand_Pass", 36, "hand_pass", carry=True,
                   notes="Release the sliotar, then strike it with the same hand while the dominant hand holds the hurley.")
    from HurlerMotionPickup import fit_hands

    carry, normal, direction = gait.CARRY_BALL
    ready = model.hurley_carry(flex=6, abd=-33, elb=-8, tilt=18)
    palm_forward = unit((.02, -.98, .15))
    fingers_up = unit((-.11, .13, .99))
    for frame, at, n, a, curl, style in (
        (0, carry, normal, direction, .95, 1.0),
        (6, (24, -23, 140), normal, direction, .7, 1.0),
        (10, (26, -28, 146), normal, direction, .03, 1.0),
        (14, (29, -7, 127), palm_forward, fingers_up, .10, 2.0),
        (19, (24, -51, 142), palm_forward, fingers_up, .75, 2.0),
        (23, (23, -58, 145), palm_forward, fingers_up, .65, 2.0),
        (36, carry, normal, direction, .15, 0.0),
    ):
        t = frame / FPS
        clip.hand("rh", t, *ready)
        clip.hand("lh", t, at, n, a)
        clip.key(t, lh_ik=1.0, fing_l_style=style, fing_l=(curl,) * 5)
    clip.event("toss_start", 10 / FPS).event("contact", 19 / FPS).event("follow_peak", 23 / FPS).event("end", 36 / FPS)
    clip.post.append(lambda result: setattr(clip, "contact_point", result.sols[19].H[model.idx["ball_carry_l"]].copy()))
    return fit_hands(model, solver, clip, elbow_limit=141.0)
