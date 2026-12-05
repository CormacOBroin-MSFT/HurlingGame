"""Strike clips: Strike_{Point,Goal,Pass,Clear}_{Stand,Run}.

Timeline (seconds, per kind): frame 0 is the carry pose (sliotar in the left palm at ``ball_carry_l``); the wind-up is a
monotonic coil to ``windup_peak`` with the ball still in the left hand; at ``windup_peak`` (= ``toss_start``) the left
hand tosses the ball a short arc toward the contact point and the right-hand swing runs through; at ``contact`` the
hurley's sweet spot (``hurley_bas_r``) is at ``contact_point_cm`` at peak speed; ``follow_peak`` is the end of the
follow-through and ``end`` a pose that blends into Idle_Free / Run_Free.

Footwork is keyed on the ground, then made in-place by subtracting the authored forward travel. Unreal replays that
travel through CharacterMovement so the support boot can stay fixed on the turf as the hips move over it.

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

# Point body keys per phase: pelvis rotation (pitch, roll, yaw), spine (pitch, roll, yaw), head (world).
POINT_BODY = dict(
    pelvis_r=[(2, -0.7, 1), (3, -2, -8), (4, -3, -16), (5, -4, -24), (5, -3, -8), (3, 0, 6), (3, 2, 22), (3, 3, 30), (2.5, 1, 14), (2, -0.7, 1)],
    spine=[(2.5, 0.4, -1), (6, 1, -12), (9, 3, -22), (8, 5, -34), (9, 4, -12), (5, 0, 2), (6, -3, 22), (7, -5, 28), (5, -2, 10), (2.5, 0.4, -1)],
    head=[(1, 0.5, 1), (6, 0, -10), (9, 0, -18), (10, 0, -22), (10, 0, -10), (8, 0, 0), (-2, 0, 10), (-6, 0, 20), (-2, 0, 8), (1, 0.5, 1)],
)

POLES = [(-0.45, 0.60, -0.65), (-0.6, 0.4, -0.6), (-0.7, 0.3, -0.5), (-0.9, 0.35, -0.1), (-0.8, 0.3, -0.3),
         (-0.45, 0.35, -0.8), (-0.4, 0.4, -0.8), (-0.2, 0.5, -0.8), (-0.35, 0.55, -0.7), (-0.45, 0.60, -0.65)]


def scaled_body(yaw=1.0, pitch=1.0, pitch_c=0.0, head=1.0):
    """The Point body rotations scaled for another strike: coil, pitch and extra lean through contact."""
    b = POINT_BODY
    out = {"pelvis_r": [], "spine": [], "head": []}
    for i, phase in enumerate(PHASES):
        pp, pr, py = b["pelvis_r"][i]
        out["pelvis_r"].append((2 + (pp - 2) * pitch, pr, py * yaw))
        sp, sr, sy = b["spine"][i]
        extra = pitch_c if phase in ("w2", "wp", "mid", "c", "p", "f") else 0.0
        out["spine"].append((2.5 + (sp - 2.5) * pitch + extra, sr, sy * yaw))
        hp, hr, hy = b["head"][i]
        out["head"].append((hp * head, hr, hy * yaw))
    return out


# W/M/C/P/F: handle angle theta (0 up, +90 forward, >90 down-forward). Grips of W, M, P and F are in chest space
# (rest-aligned coordinates carried by the chest, so the arm geometry holds whatever the trunk does); the contact is
# world space. Handles of P and F are chest-space vectors. Timing is in source frames.
KINDS = {
    "Point": dict(timing=(11, 20, 30, 48), contact=(-20, -72, 91), th=(-42, 22, 150),
                  wind=(((-38, -18, 118), (0.0, -0.70, 0.70)), ((-45, -2, 142), (-0.10, 0.30, 0.95))),
                  W=(-31, 12, 174), M=(-25, -20, 168), P=((-8, -42, 134), (0.30, -0.60, -0.74)),
                  F=((8, -35, 132), (0.73, -0.65, -0.20)), hold=(-5, -45, 117), body=scaled_body(),
                  footwork=dict(check=39, step=60, width=15, dip=12, brace=.47, drive=.69, exit_step=17)),
    "Goal": dict(timing=(9, 17, 26, 43), contact=(-19, -73, 73), th=(-38, 38, 171),
                 wind=(((-36, -16, 112), (0.0, -0.7, 0.7)), ((-46, 0, 134), (-0.12, 0.45, 0.9))),
                 W=(-36, 14, 160), M=(-28, -28, 151), P=((-8, -46, 111), (0.25, -0.72, -0.63)),
                 F=((10, -38, 106), (0.76, -0.63, -0.18)), hold=(-9, -44, 101),
                 body=scaled_body(yaw=0.8, pitch=1.5, pitch_c=14.0),
                 footwork=dict(check=31, step=52, width=19, dip=19, brace=.58, drive=.69, exit_step=11)),
    "Pass": dict(timing=(7, 15, 23, 39), contact=(-18, -67, 86), th=(5, 60, 162),
                 wind=(((-36, -12, 118), (0.0, -0.65, 0.76)), ((-42, 0, 136), (-0.02, -0.35, 0.94))),
                 W=(-40, 3, 151), M=(-33, -17, 143), P=((-12, -43, 119), (0.20, -0.78, -0.58)),
                 F=((2, -39, 111), (0.54, -0.80, -0.26)), hold=(-7, -41, 108),
                 body=scaled_body(yaw=0.45, pitch=0.8),
                 footwork=dict(check=25, step=50, width=13, dip=8, brace=.41, drive=.67, exit_step=23)),
    "Clear": dict(timing=(13, 22, 33, 51), contact=(-22, -74, 92), th=(-56, 25, 146),
                  wind=(((-40, -18, 120), (0.0, -0.70, 0.70)), ((-48, 2, 146), (-0.12, 0.45, 0.9))),
                  W=(-34, 14, 172), M=(-26, -22, 166), P=((-8, -44, 130), (0.30, -0.60, -0.74)),
                  F=((13, -34, 129), (0.81, -0.52, -0.26)), hold=(-9, -46, 119),
                  body=scaled_body(yaw=1.3, pitch=1.2, pitch_c=4.0),
                  footwork=dict(check=45, step=65, width=17, dip=15, brace=.49, drive=.71, exit_step=18)),
}


def phase_times(kind):
    wp, tc, tf, end = kind["timing"]
    return [round(f) / FPS for f in (0, .35 * wp, .70 * wp, wp, wp + .47 * (tc - wp),
                                    tc, tc + .5 * (tf - tc), tf, tf + .6 * (end - tf), end)]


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


def strike_footwork(clip, model, kind, times, run):
    """A shallow check step, lead-foot brace, rear-toe pivot and step out, with overlapping support."""
    cfg, body = kind["footwork"], kind["body"]
    gather, plant, impact = (times[i] for i in (2, 4, 5))
    rear_lift = plant + 1 / FPS
    release = times[7] + 2 / FPS
    end = times[-1]
    rear = cfg["check"] if run else -10
    step = cfg["step"] * (1.0 if run else .70)
    lead = rear + step
    exit_at = lead + (cfg["exit_step"] if run else 3)
    width = cfg["width"]
    d = np.array([0, cfg["check"] if run else 0, rear + step * cfg["brace"], rear + step * cfg["drive"],
                  lead + (7 if run else -5)])
    keys = np.array([0.0, gather, plant, impact, release])
    slopes = lib.pchip_tangents(keys, d[:, None])[:, 0]
    samples = np.arange(clip.n + 1) / FPS
    travel = lib.hermite_eval(keys, d[:, None], slopes[:, None], samples)[:, 0]
    clip.meta["strike_travel"] = np.column_stack((keys, d, slopes)).round(6).tolist()

    def targets(side, keys):
        track = lib.Track()
        for at, target in keys:
            track.key(at, target)
        return np.array([model.foot_target(side, x, y - distance, yaw=yaw, pitch=tilt, pivot="ball", lift=lift, toe=-tilt)
                         for (x, distance, yaw, tilt, lift), y in zip(track.sample(samples), travel)])

    left_start = .64 * rear if run else 10
    left_up = round(.52 * (plant + gather) * FPS) / FPS
    right_up = round(.5 * (rear_lift + release) * FPS) / FPS
    lf = targets("l", [
        (0., (width - 2, left_start, 8, -13 if run else 0, 0)),
        (gather, (width - 2, left_start, 8, -13 if run else 0, 0)),
        (left_up, (width - 1, .48 * left_start + .52 * lead, 12, 0, 4.0 if run else 3.0)),
        (plant, (width, lead, 15, 0, 0)),
        (release, (width, lead, 15, 0, 0)),
        (times[8], (width - 2, lead + (-7 if run else 5), 10, -12, 4)),
        (end, (width - 2, lead + (-15 if run else 8), 8, 0, 0)),
    ])
    rf = targets("r", [
        (0., (-width + 3, -9 if run else rear, -14 if run else -30, 0, 3.5 if run else 0)),
        (gather, (-width, rear, -30, 0, 0)),
        (plant, (-width, rear, -25, -18, 0)),
        (rear_lift, (-width, rear, -21, -31, 0)),
        (right_up, (-width + 4, (rear + exit_at) / 2, -9, -10, 5.5 if run else 4)),
        (release, (-width + 2, exit_at, -6, 0, 0)),
        (end, (-width + 2, exit_at, -6, 0, 0)),
    ])
    clip.base(lf=lf, rf=rf)

    forward = (0, -3, -7, -7, -1, 5, 7, 4, 1, 0)
    lateral = (0, -3, -7, -8, 1, 7, 9, 6, 2, 0)
    sink = (.25, .52, .8, .9, 1., .91, .72, .56, .34, .18)
    for i, t in enumerate(times):
        clip.key(t, ease="flat" if i in (0, 3, 5, 7, 9) else "auto",
                 pelvis=(lateral[i], -forward[i], -cfg["dip"] * sink[i]), pelvis_r=body["pelvis_r"][i],
                 spine=body["spine"][i], head=body["head"][i])
    clip.event("rear_plant", gather).event("lead_plant", plant).event("rear_lift", rear_lift).event("lead_release", release)
    return travel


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
    f_wp, f_c, f_f, n = kind["timing"]
    wp, tc, tf, end = (f / FPS for f in kind["timing"])
    run = variant == "Run"
    clip = mc.Clip(name, n, "strike", loop=False, speed=0.0, carry=True,
                   notes=f"{kind_name} strike from the hand ({variant.lower()}): gather, plant, two-hand strike and step out.")
    times = phase_times(kind)
    travel = strike_footwork(clip, model, kind, times, run)
    poles = [np.array(p) for p in POLES]
    for i, t in enumerate(times):
        clip.key(t, ease="flat" if PHASES[i] in ("carry", "wp", "f", "end") else "auto", rpole_c=poles[i])
    t_rel = (f_f + 6) / FPS
    lock_at = (f_wp + max(2, round(.45 * (f_c - f_wp)))) / FPS
    release_at = (f_f + 3) / FPS
    for t, pole in ((0.0, (0.45, 0.6, -0.65)), (wp, (0.5, 0.5, -0.6)), (tc, (0.6, 0.4, -0.5)), (tf, (0.6, 0.5, -0.5)),
                    (end, (0.45, 0.6, -0.65))):
        clip.key(t, ease="flat" if t in (0.0, wp, end) else "auto", lpole_c=pole)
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
    mc.relax_hand(solver, clip, arr, xf, "r", f_c + 2, n - 1)
    mc.limit_elbow(solver, clip, arr, xf, emax=kind.get("elbow_max", 130.0), protect=(f_c,), taper=3, f0=0, f1=n)
    clip.event("lock_grip", lock_at).event("unlock_grip", release_at)
    fit_two_handed_grip(clip, model, solver)
    # ---- events
    clip.event("windup_start", 0.0).event("windup_peak", wp).event("toss_start", wp)
    clip.event("contact", tc).event("follow_peak", tf).event("end", end)
    clip.meta["omega_rad_s"] = round(float(omega), 1)
    clip.post.append(lambda res: finish_strike(res, model, f_wp, f_c, travel))
    return clip


def finish_strike(res, model, f_wp, f_c, travel):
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
    soles = [[mc.sole_points(model, sol, side) for sol in res.sols] for side in ("l", "r")]
    res.metrics["support_clearance_cm"] = round(max(min(p[2] for side in soles for p in side[f].values())
                                                    for f in range(n + 1)), 2)
    for side, start, stop, pivot, name in (
        (0, "lead_plant", "lead_release", "heel", "lead_plant_drift_cm"),
        (1, "rear_plant", "rear_lift", "ball", "rear_plant_drift_cm"),
    ):
        first, last = (round(clip.events[e] * FPS) for e in (start, stop))
        sole = np.array([soles[side][f][pivot] for f in range(first, last + 1)])
        sole[:, 1] -= travel[first:last + 1]
        res.metrics[name] = round(float(np.linalg.norm(sole - sole[0], axis=1).max()), 2)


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
