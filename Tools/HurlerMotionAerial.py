"""Six signature AAA hurling clips: high-fielding catch, weak-side strike, aerial pull, hook behind, officials."""

import math

import numpy as np

import HurlerMotionClip as mc
import HurlerMotionFinish as finish
import HurlerMotionGait as gait
import HurlerMotionLib as lib
import HurlerMotionStrike as strike
from HurlerMotionLib import FPS, GRAVITY, HURLEY_SWEET, unit


def _finish_custom_strike(res, model, f_toss, f_c, travel, expected_contact, *,
                          lead_side=0, rear_side=1, airborne=False):
    """Strike QA metrics matching HurlerMotionStrike.finish_strike, supporting mirrored footwork or aerial leaps."""
    ix = model.idx
    clip = res.clip
    bas = np.array([s.H[ix["hurley_bas_r"]] for s in res.sols])
    palm = np.array([s.H[ix["ball_carry_l"]] for s in res.sols])
    clip.contact_point = bas[f_c].copy()
    bas_world = bas.copy()
    bas_world[:, 1] -= travel
    velocity = np.diff(bas_world, axis=0) * FPS
    vel = np.linalg.norm(velocity, axis=1)
    res.metrics["contact_speed_cm_s"] = round(float(vel[f_c - 1:f_c + 1].max()), 0)
    res.metrics["peak_speed_frame"] = int(vel.argmax())
    res.metrics["bas_contact_err_cm"] = round(float(np.linalg.norm(bas[f_c] - expected_contact)), 2)
    res.metrics["shaft_contact_elevation_deg"] = round(math.degrees(math.asin(res.sols[f_c].targets["hurley_O"][2, 2])), 1)
    res.metrics["contact_forward_speed_cm_s"] = round(float(-velocity[f_c - 1:f_c + 1, 1].mean()), 0)

    n = clip.n
    ball = np.zeros((n + 1, 3))
    up = np.array([0.0, 0.0, 1.0])
    if f_toss is not None:
        ball[:f_toss + 1] = palm[:f_toss + 1]
        T = (f_c - f_toss) / FPS
        ball_from = palm[f_toss] - np.array([0.0, travel[f_toss], 0.0])
        v0 = (bas_world[f_c] - ball_from + 0.5 * GRAVITY * T * T * up) / T
        for f in range(f_toss + 1, f_c + 1):
            t = (f - f_toss) / FPS
            ball[f] = ball_from + v0 * t - 0.5 * GRAVITY * up * t * t + np.array([0.0, travel[f], 0.0])
        clip.meta["toss_point_cm"] = palm[f_toss].round(2).tolist()
        res.metrics["toss_cm"] = (bas_world[f_c] - ball_from).round(1).tolist()
    else:
        ball[:f_c + 1] = bas[f_c]
    fdir = res.sols[f_c].targets["hurley_O"][:, 1]
    for f in range(f_c + 1, n + 1):
        t = (f - f_c) / FPS
        ball[f] = bas[f_c] + fdir * 2600.0 * t - 0.5 * GRAVITY * up * t * t
    clip.ball = ball

    lock = round(clip.events["lock_grip"] * FPS)
    unlock = round(clip.events["unlock_grip"] * FPS)
    grip = np.array([s.H[ix["hurley_grip_r"]] for s in res.sols])
    axis = (bas - grip) / HURLEY_SWEET
    fist = np.array([s.H[ix["hand_r"]] + s.W[ix["hand_r"]] @ model.hurley_o for s in res.sols])
    guide_grip = fist + axis * lib.HURLEY_LEFT_GRIP
    res.metrics["locked_grip_gap_cm"] = round(float(np.linalg.norm(palm[lock:unlock + 1] - guide_grip[lock:unlock + 1], axis=1).max()), 2)
    butt = grip + axis * lib.HURLEY_BUTT
    overhang = np.einsum("ij,ij->i", fist - butt, axis)
    res.metrics["butt_to_right_fist_cm"] = [round(float(overhang.min()), 2), round(float(overhang.max()), 2)]

    head = ix["head"]
    cage = np.array([s.H[head] + s.W[head] @ model.R0[head].T @ np.array([0.0, -3.0, 9.0]) for s in res.sols])
    along = np.clip(np.sum((cage - grip) * axis, axis=1), lib.HURLEY_BUTT, lib.HURLEY_TIP)
    res.metrics["cage_axis_gap_cm"] = round(float(np.linalg.norm(cage - grip - along[:, None] * axis, axis=1).min()), 2)

    def max_turn(directions):
        dots = np.sum(directions[:-1] * directions[1:], axis=1)
        return round(float(np.degrees(np.arccos(np.clip(dots, -1.0, 1.0))).max()), 1)

    res.metrics["max_shaft_turn_deg"] = max_turn(axis)
    res.metrics["max_arm_turn_deg"] = max(max_turn(np.array([s.W[ix[b]][:, 1] for s in res.sols]))
                                          for b in ("upperarm_l", "lowerarm_l", "upperarm_r", "lowerarm_r"))

    chest = ix["spine_03"]
    centre, radii = np.array([0.0, 0.0, 125.0]), np.array([17.0, 9.5, 23.0])
    gaps, arm_gaps = [], []
    for s, g, h in zip(res.sols, grip, axis):
        basis = model.R0[chest] @ s.W[chest].T
        b = (basis @ (g - s.H[chest]) + model.head0[chest] - centre) / radii
        d = (basis @ h) / radii
        gaps.append(np.linalg.norm(b + d * np.clip(-(b @ d) / (d @ d), lib.HURLEY_BUTT, lib.HURLEY_TIP)))
        for side in "rl":
            elbow, wrist = (s.H[ix[f"{bone}_{side}"]] for bone in ("lowerarm", "hand"))
            b = (basis @ (elbow - s.H[chest]) + model.head0[chest] - centre) / radii
            d = (basis @ (wrist - elbow)) / radii
            arm_gaps.append(np.linalg.norm(b + d * np.clip(-(b @ d) / (d @ d), 0.0, 1.0)))
    res.metrics["shaft_torso_gap_ratio"] = round(float(min(gaps)), 2)
    res.metrics["forearm_torso_gap_ratio"] = round(float(min(arm_gaps)), 2)

    soles = [[mc.sole_points(model, sol, side) for sol in res.sols] for side in ("l", "r")]
    clearance = max(min(p[2] for side in soles for p in side[f].values()) for f in range(n + 1))
    if airborne:
        res.metrics["aerial_peak_clearance_cm"] = round(clearance, 2)
    else:
        res.metrics["support_clearance_cm"] = round(clearance, 2)
        for side, start, stop, pivot, name in (
            (lead_side, "lead_plant", "lead_release", "heel", "lead_plant_drift_cm"),
            (rear_side, "rear_plant", "rear_lift", "ball", "rear_plant_drift_cm"),
        ):
            first, last = (round(clip.events[e] * FPS) for e in (start, stop))
            sole = np.array([soles[side][f][pivot] for f in range(first, last + 1)])
            sole[:, 1] -= travel[first:last + 1]
            res.metrics[name] = round(float(np.linalg.norm(sole - sole[0], axis=1).max()), 2)


# ------------------------------------------------------------------------------------------------ 1. Catch_HighField
def build_catch_high_field(model, solver):
    n = 54
    clip = mc.Clip("Catch_HighField", n, "aerial", carry=True,
                   notes="Iconic GAA high-fielding vertical leap: left hand plucks the sliotar overhead while the hurley stays low and safe.")
    safe_h = model.hurley_carry(flex=-4, abd=-34, elb=12, tilt=36, across=12)
    carry = model.hurley_carry(flex=6, abd=-33, elb=-8, tilt=18)
    palm, normal, fingers = gait.CARRY_BALL
    mid_a = unit((-0.12, -0.76, 0.64))
    mid_n = unit((-0.82, -0.36, 0.45))
    sky_a = unit((-0.12, -0.28, 0.95))
    sky_n = unit((-0.58, -0.78, -0.23))

    lf = finish.foot_track(model, n, "l", [
        (0, (15, -6, 8, 0, 0)),
        (10, (15, -10, 8, -14, 0)),
        (16, (15, 4, 8, -26, 26)),
        (22, (15, 10, 6, -28, 38)),
        (28, (15, 2, 8, -20, 22)),
        (34, (16, -8, 10, -8, 0)),
        (40, (16, -8, 10, 0, 0)),
        (54, (15, -4, 8, 0, 0)),
    ])
    rf = finish.foot_track(model, n, "r", [
        (0, (-15, 6, -8, 0, 0)),
        (10, (-15, 10, -8, -10, 4)),
        (16, (-16, -12, -8, -24, 42)),
        (22, (-16, -20, -10, -28, 56)),
        (28, (-16, -6, -8, -18, 34)),
        (34, (-16, 4, -10, -8, 0)),
        (40, (-16, 4, -10, 0, 0)),
        (54, (-15, 4, -8, 0, 0)),
    ])
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, clav_l, rh, lh_pos, lh_n, lh_a, style, curl in (
        (0, (0, 0, -7), (5, 0, 0), (8, 0, 0), (-12, 0, 0), (0, 0), carry, (14, -30, 122), normal, fingers, 1.5, 0.25),
        (10, (0, -4, -19), (14, 0, 0), (18, 0, 0), (-20, 0, 0), (4, 0), safe_h, (16, -30, 126), mid_n, mid_a, 1.8, 0.15),
        (16, (0, -4, 16), (-2, -3, -4), (-4, -3, -6), (-24, 0, 4), (14, 4), safe_h, (15, -26, 182), sky_n, sky_a, 2.0, 0.10),
        (22, (0, -4, 32), (-4, -4, -6), (-8, -5, -8), (-28, 0, 6), (18, 6), safe_h, (14, -22, 194), sky_n, sky_a, 1.4, 0.55),
        (28, (0, -3, 18), (0, -2, -2), (-2, -2, -2), (-16, 0, 2), (10, 2), safe_h, (13, -30, 166), mid_n, mid_a, 1.0, 0.80),
        (34, (0, -2, -16), (12, 0, 0), (14, 0, 0), (-4, 0, 0), (0, 0), carry, (10, -30, 126), normal, fingers, 1.0, 0.78),
        (41, (0, -2, -21), (14, 0, 0), (16, 0, 0), (0, 0, 0), (0, 0), carry, palm, normal, fingers, 1.0, 0.70),
        (54, (0, 0, -5), (3, 0, 0), (4, 0, 0), (1, 0, 0), (0, 0), carry, palm, normal, fingers, 1.0, 0.55),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd, clav_l=clav_l,
                 lh_ik=1.0, fing_l_style=style, fing_l=(curl,) * 5,
                 lpole_c=(0.35, 0.45, -0.82), rpole_c=(-0.60, 0.45, -0.65))
        clip.hand("rh", t, *rh, space="chest")
        clip.hand("lh", t, lh_pos, lh_n, lh_a, space="chest")

    clip.event("takeoff", 10 / FPS).event("catch", 22 / FPS).event("land", 34 / FPS).event("end", n / FPS)
    clip.post.append(lambda res: setattr(clip, "contact_point", res.sols[22].H[model.idx["ball_carry_l"]].copy()))
    return finish.fit_clip_hands(model, solver, clip, elbow_limit=138.0)


# ------------------------------------------------------------------------------------------------ 2. Strike_WeakSide_Run
def _weakside_swing_targets(kind, times, carry, chest):
    """Off-side (left-side) swing trajectory: azimuth sweeps from +130 deg (left-back) to -62 deg (right-follow)."""
    p, h, f = carry
    c, angles = kind["contact"]
    contact_grip = np.asarray(c) - (HURLEY_SWEET + lib.HURLEY_STRIKE_EXTENSION) * strike.shaft_axes(*angles)[0]
    track, arc = lib.Track(), lib.Track()
    for i, key in ((3, "W"), (4, "M"), (5, "contact"), (6, "P"), (7, "F")):
        pos, orientation = kind[key]
        track.key(times[i], contact_grip if i == 5 else pos)
        arc.key(times[i], orientation)
    az, el = angles
    # Sweeping from positive azimuth (+left) through forward (0) toward negative azimuth (-right)
    arc.key(times[5] - 2 / FPS, (az + 30, el + 10))
    arc.key(times[5] + 2 / FPS, (az - 36, el + 2))
    samples = np.arange(len(chest)) / FPS
    positions = track.sample(samples)
    handles, faces = (np.array(a) for a in zip(*(strike.shaft_axes(*row) for row in arc.sample(samples))))
    faces = -faces  # bas hitting face points toward -azimuth (forward-right)
    for i, (t, (A, t0)) in enumerate(zip(samples, chest)):
        if t < times[3] or t > times[7]:
            u = min(1.0, t / times[3], (times[-1] - t) / (times[-1] - times[7]))
            blend = u * u * (3 - 2 * u)
            positions[i] = (1 - blend) * (A @ p + t0) + blend * positions[i]
            handles[i] = unit((1 - blend) * (A @ h) + blend * handles[i])
            faces[i] = lib.orthonormal(handles[i], (1 - blend) * (A @ f) + blend * faces[i])[1]
    return positions, handles, faces


def build_strike_weak_side_run(model, solver):
    kind = dict(
        timing=(11, 20, 31, 48),
        contact=((60.0, -58.0, 99.0), (74, -14)),
        W=((28.0, -36.0, 130.0), (124, 54)),
        M=((22.0, -38.0, 126.0), (110, 34)),
        P=((-28.0, -40.0, 128.0), (-18, 16)),
        F=((-32.0, -38.0, 132.0), (-52, 46)),
        hold=(22.0, -44.0, 112.0),
        footwork=dict(check=36, step=58, width=15, dip=12, brace=0.47, drive=0.69, exit_step=16),
    )
    f_wp, f_c, f_f, n = kind["timing"]
    wp, tc, tf, end = (f / FPS for f in kind["timing"])
    clip = mc.Clip("Strike_WeakSide_Run", n, "strike", loop=False, speed=0.0, carry=True,
                   notes="Off-side (left-side) two-handed running strike: coil left, plant right foot, whip across left-to-right.")
    times = strike.phase_times(kind)
    cfg = kind["footwork"]
    gather, plant, impact = (times[i] for i in (2, 4, 5))
    rear_lift = plant + 1 / FPS
    release = times[7] + 2 / FPS

    rear = cfg["check"]
    step = cfg["step"]
    lead = rear + step
    exit_at = lead + cfg["exit_step"]
    width = cfg["width"]
    d = np.array([0.0, cfg["check"], rear + step * cfg["brace"], rear + step * cfg["drive"], lead + 7.0])
    keys = np.array([0.0, gather, plant, impact, release])
    slopes = lib.pchip_tangents(keys, d[:, None])[:, 0]
    samples = np.arange(n + 1) / FPS
    travel = lib.hermite_eval(keys, d[:, None], slopes[:, None], samples)[:, 0]
    clip.meta["strike_travel"] = np.column_stack((keys, d, slopes)).round(6).tolist()

    def targets(side, fkeys):
        tr = lib.Track()
        for at, val in fkeys:
            tr.key(at, val)
        return np.array([model.foot_target(side, x, y - dist, yaw=yaw, pitch=tilt, pivot="ball", lift=lift, toe=-tilt)
                         for (x, dist, yaw, tilt, lift), y in zip(tr.sample(samples), travel)])

    # Mirrored running footwork: LEFT foot checks back, RIGHT foot steps forward to brace.
    right_start = 0.64 * rear
    right_up = round(0.52 * (plant + gather) * FPS) / FPS
    left_up = round(0.5 * (rear_lift + release) * FPS) / FPS
    rf = targets("r", [
        (0.0, (-width + 2, right_start, -8, -13, 0)),
        (gather, (-width + 2, right_start, -8, -13, 0)),
        (right_up, (-width + 1, 0.48 * right_start + 0.52 * lead, -12, 0, 4.0)),
        (plant, (-width, lead, -15, 0, 0)),
        (release, (-width, lead, -15, 0, 0)),
        (times[8], (-width + 2, lead - 7, -10, -12, 4.0)),
        (end, (-width + 2, lead - 15, -8, 0, 0)),
    ])
    lf = targets("l", [
        (0.0, (width - 3, -9, 14, 0, 3.5)),
        (gather, (width, rear, 28, 0, 0)),
        (plant, (width, rear, 24, -18, 0)),
        (rear_lift, (width, rear, 20, -31, 0)),
        (left_up, (width - 4, (rear + exit_at) / 2.0, 9, -10, 5.5)),
        (release, (width - 2, exit_at, 6, 0, 0)),
        (end, (width - 2, exit_at, 6, 0, 0)),
    ])
    clip.base(lf=lf, rf=rf)

    # Mirrored coil: pelvis & spine wind LEFT (+yaw) at load, whip RIGHT (-yaw) through contact & follow-through.
    pel_r = [(2, 0.7, -1), (3, 2, 10), (4, 3, 20), (5, 4, 24), (5, 3, 6), (3, 0, -14), (3, -2, -24), (3, -3, -28), (2.5, -1, -12), (2, 0.7, -1)]
    spine = [(2.5, -0.4, 1), (6, -1, 16), (9, -3, 28), (8, -5, 38), (9, -4, 32), (5, 0, 6), (6, 3, -18), (7, 5, -28), (5, 2, -10), (2.5, -0.4, 1)]
    head = [(1, -0.5, -1), (6, 0, 10), (10, -1, 18), (14, -2, 22), (18, -2, 26), (22, -2, 34), (8, 0, 14), (0, 0, -4), (-2, 0, -6), (1, -0.5, -1)]
    r_poles = ((-0.45, 0.6, -0.65), (-0.50, -0.15, -0.85), (-0.42, -0.45, -0.78), (-0.38, -0.52, -0.76), (-0.50, -0.42, -0.76),
               (-0.75, -0.15, -0.65), (-0.75, 0.30, -0.58), (-0.65, 0.45, -0.60), (-0.52, 0.55, -0.65), (-0.45, 0.6, -0.65))
    l_poles = ((0.45, 0.6, -0.65), (0.75, 0.35, -0.55), (0.92, 0.20, -0.35), (0.95, 0.15, -0.30), (0.85, 0.10, -0.52),
               (0.60, -0.25, -0.75), (0.35, -0.40, -0.85), (0.30, 0.15, -0.92), (0.40, 0.45, -0.80), (0.45, 0.6, -0.65))
    forward = (0, -3, -7, -7, -1, 5, 7, 4, 1, 0)
    lateral = (0, 3, 6, 7, -1, -6, -8, -5, -2, 0)
    sink = (0.25, 0.52, 0.80, 0.90, 1.0, 0.91, 0.72, 0.56, 0.34, 0.18)

    for i, t in enumerate(times):
        clip.key(t, ease="flat" if i in (0, 3, 5, 7, 9) else "auto",
                 pelvis=(lateral[i], -forward[i], -cfg["dip"] * sink[i]),
                 pelvis_r=pel_r[i], spine=spine[i], head=head[i],
                 rpole_c=r_poles[i], lpole_c=l_poles[i])
    for i, reach in ((0, 0), (2, 10), (3, 14), (4, 12), (5, 6), (7, 0), (9, 0)):
        clip.key(times[i], clav_r=(0.0, reach))
    for i, reach in ((0, 0), (5, 4), (6, 10), (7, 8), (9, 0)):
        clip.key(times[i], clav_l=(0.0, reach))

    f_toss = f_wp - 5
    toss = f_toss / FPS
    lock_at = (f_wp + 1) / FPS
    release_at = tf
    bp, bn, ba = gait.CARRY_BALL
    carry = model.hurley_carry(flex=6, abd=-33, elb=-8, tilt=18)
    clip.key(0.0, ease="flat", lh_ik=1.0, fing_l_style=1.0, fing_l=strike.HOLD_FINGERS, lh_handle=0.0)
    clip.key(toss, ease="flat", lh_handle=0.0, lh_ik=1.0, fing_l_style=1.0, fing_l=strike.HOLD_FINGERS)
    clip.key((f_toss + 1) / FPS, fing_l_style=2.0, fing_l=(1.0,) * 5)
    for t in (lock_at, release_at):
        clip.key(t, ease="flat", lh_handle=1.0, lh_ik=1.0, fing_l_style=0.0, fing_l=(1.0,) * 5)
    clip.key(end, ease="flat", lh_ik=0.0, lh_handle=0.0, fing_l_style=0.0, fing_l=(0.15,) * 5)
    hold_n, hold_a = unit((0.1, 0.05, 1.0)), unit((0.65, -0.72, 0.1))
    hold = strike.reachable_hold(model, solver, clip, kind["hold"], hold_n, hold_a, f_toss, carry)
    clip.hand("lh", 0.0, bp, bn, ba, "chest", "flat")
    clip.hand("lh", toss, hold, hold_n, hold_a, "world", "flat")
    clip.hand("lh", lock_at, hold, hold_n, hold_a, "world", "flat")
    clip.hand("lh", end, bp, bn, ba, "chest", "flat")

    release_to_lock = np.clip((np.arange(n + 1) - f_wp) / 3.0, 0.0, 1.0)
    r_swivel_ramp = np.clip((np.arange(n + 1) - 8.0) / 5.0, 0.0, 1.0)
    r_swivel = math.radians(10.0) + math.radians(38.0) * r_swivel_ramp ** 2 * (3.0 - 2.0 * r_swivel_ramp)
    clip.base(hurley_extension=np.full(n + 1, lib.HURLEY_STRIKE_EXTENSION),
              r_wrist_swivel=r_swivel,
              l_wrist_swivel=math.radians(50.0) * release_to_lock ** 2 * (3.0 - 2.0 * release_to_lock))
    arr = clip.param_arrays(solver)
    xf = clip.chest_xforms(solver, arr)
    strike.fit_two_handed_grip(clip, solver, arr, *_weakside_swing_targets(kind, times, carry, xf),
                               *clip.frames["lh"].resolve(n, xf), f_c)

    clip.event("rear_plant", gather).event("lead_plant", plant).event("rear_lift", rear_lift).event("lead_release", release)
    clip.event("lock_grip", lock_at).event("unlock_grip", release_at)
    clip.event("windup_start", 0.0).event("windup_peak", wp).event("toss_start", toss)
    clip.event("contact", tc).event("follow_peak", tf).event("end", end)
    clip.post.append(lambda res: _finish_custom_strike(res, model, f_toss, f_c, travel, kind["contact"][0],
                                                       lead_side=1, rear_side=0, airborne=False))
    return clip


# ------------------------------------------------------------------------------------------------ 3. Strike_Aerial_Pull
def build_strike_aerial_pull(model, solver):
    kind = dict(
        timing=(13, 22, 33, 50),
        contact=((-62.0, -58.0, 148.0), (-72, 10)),
        W=((-46.0, -10.0, 162.0), (-132, 60)),
        M=((-30.0, -24.0, 158.0), (-116, 40)),
        P=((30.0, -40.0, 152.0), (18, 22)),
        F=((34.0, -34.0, 140.0), (62, 42)),
    )
    f_wp, f_c, f_f, n = kind["timing"]
    wp, tc, tf, end = (f / FPS for f in kind["timing"])
    times = strike.phase_times(kind)
    clip = mc.Clip("Strike_Aerial_Pull", n, "strike", loop=False, speed=0.0, carry=False,
                   notes="Mid-air two-handed overhead/chest-high pull: leap vertically, whip through an airborne sliotar, land cleanly.")
    body = strike.scaled_body(yaw=0.95, pitch=0.75, pitch_c=-3.0, head=0.7)

    # Vertical leap profile peaking at contact frame 22, landing softly around frame 38
    pel_z_keys = [(0, -8), (9, -18), (15, 8), (22, 22), (29, 14), (34, 2), (39, -13), (44, -11), (50, -6)]
    pel_x = (0, -3, -6, -6, 0, 5, 7, 4, 1, 0)
    pel_y = (0, 2, 4, 4, 0, -4, -5, -3, -1, 0)
    pz_tr = lib.Track()
    for fr, zval in pel_z_keys:
        pz_tr.key(fr / FPS, zval)
    pz_arr = pz_tr.sample(np.arange(n + 1) / FPS)[:, 0]

    lf = finish.foot_track(model, n, "l", [
        (0, (16, -8, 10, 0, 0)),
        (9, (17, -10, 10, -8, 0)),
        (16, (17, -14, 12, -24, 24)),
        (22, (18, -16, 14, -26, 36)),
        (29, (18, -12, 12, -18, 24)),
        (36, (18, -10, 12, -8, 0)),
        (43, (17, -8, 10, 0, 0)),
        (50, (15, -6, 8, 0, 0)),
    ])
    rf = finish.foot_track(model, n, "r", [
        (0, (-16, 8, -10, 0, 0)),
        (9, (-17, 10, -10, -6, 0)),
        (16, (-17, 14, -12, -24, 20)),
        (22, (-18, 18, -14, -28, 32)),
        (29, (-17, 12, -12, -20, 20)),
        (36, (-18, 8, -12, -8, 0)),
        (43, (-17, 6, -10, 0, 0)),
        (50, (-15, 6, -8, 0, 0)),
    ])
    clip.base(lf=lf, rf=rf)

    px_tr, py_tr = lib.Track(), lib.Track()
    for i, t in enumerate(times):
        px_tr.key(t, pel_x[i])
        py_tr.key(t, pel_y[i])
        hp, hr, hy = body["head"][i]
        clip.key(t, ease="flat" if i in (0, 3, 5, 7, 9) else "auto",
                 pelvis_r=body["pelvis_r"][i], spine=body["spine"][i],
                 head=(hp - 14.0 if i in (2, 3, 4, 5) else hp, hr, hy),
                 rpole_c=strike.RIGHT_POLES[i], lpole_c=strike.LEFT_POLES[i])
    samps = np.arange(n + 1) / FPS
    clip.base(pelvis=np.column_stack((px_tr.sample(samps)[:, 0], py_tr.sample(samps)[:, 0], pz_arr)))

    for i, reach in ((0, 0), (3, 6), (5, 8), (6, 12), (7, 6), (9, 0)):
        clip.key(times[i], clav_l=(6.0 if i in (3, 4, 5, 6) else 0.0, reach))
        clip.key(times[i], clav_r=(6.0 if i in (3, 4, 5, 6) else 0.0, 0.0))

    lock_at = 0.0
    release_at = 34 / FPS
    bp, bn, ba = gait.CARRY_BALL
    carry = model.hurley_carry(flex=14, abd=-28, elb=6, tilt=16, across=14)
    for t in (lock_at, release_at):
        clip.key(t, ease="flat", lh_ik=1.0, lh_handle=1.0, fing_l_style=0.0, fing_l=(1.0,) * 5)
    clip.key(end, ease="flat", lh_ik=0.0, lh_handle=0.0, fing_l_style=0.0, fing_l=(0.15,) * 5)
    for t in (0.0, release_at, end):
        clip.hand("lh", t, bp, bn, ba, "chest", "flat")

    clip.base(hurley_extension=np.full(n + 1, lib.HURLEY_STRIKE_EXTENSION),
              r_wrist_swivel=np.full(n + 1, math.radians(48.0)),
              l_wrist_swivel=np.full(n + 1, math.radians(52.0)))
    arr = clip.param_arrays(solver)
    xf = clip.chest_xforms(solver, arr)
    strike.fit_two_handed_grip(clip, solver, arr, *strike.swing_targets(kind, times, carry, xf),
                               *clip.frames["lh"].resolve(n, xf), f_c)

    clip.event("windup_start", 0.0).event("lock_grip", lock_at).event("takeoff", 10 / FPS)
    clip.event("windup_peak", wp).event("contact", tc).event("follow_peak", tf)
    clip.event("unlock_grip", release_at).event("land", 36 / FPS).event("end", end)
    clip.post.append(lambda res: _finish_custom_strike(res, model, None, f_c, np.zeros(n + 1), kind["contact"][0],
                                                       airborne=True))
    return clip


# ------------------------------------------------------------------------------------------------ 4. Hook_Behind
def build_hook_behind(model, solver):
    n = 42
    clip = mc.Clip("Hook_Behind", n, "contest", carry=False,
                   notes="Defensive lunge hooking an opponent's backswing from behind with full forward hurley reach.")
    ready = model.hurley_carry(flex=14, abd=-32, elb=4, tilt=24)
    h_hook = unit((0.12, -0.92, 0.37))
    f_hook = unit((-0.94, -0.22, -0.25))
    h_tug = unit((0.14, -0.88, 0.45))
    f_tug = unit((-0.92, -0.28, -0.26))

    lf = finish.foot_track(model, n, "l", [
        (0, (15, -10, 8, 0, 0)),
        (7, (16, -24, 10, -4, 3)),
        (14, (16, -34, 12, 0, 0)),
        (22, (16, -34, 12, 0, 0)),
        (32, (16, -18, 10, 0, 0)),
        (42, (15, -8, 8, 0, 0)),
    ])
    rf = finish.foot_track(model, n, "r", [
        (0, (-15, 10, -8, -6, 0)),
        (7, (-16, 18, -10, -14, 0)),
        (14, (-16, 26, -12, -24, 0)),
        (22, (-16, 24, -12, -20, 0)),
        (32, (-16, 14, -10, -8, 0)),
        (42, (-15, 8, -8, 0, 0)),
    ])
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, clav_r, rh_spec, rh_sp, larm in (
        (0, (0, -2, -8), (8, 0, 0), (10, 0, 0), (-6, 0, 0), (0, 0), ready, "chest", (14, -22, 0, 12)),
        (7, (1, -7, -15), (12, 0, -6), (18, -2, -12), (-12, 0, 8), (4, 6), ((-20, -48, 118), h_hook, f_hook), "world", (-14, -4, 0, 20)),
        (14, (2, -12, -20), (16, 0, -12), (24, -4, -18), (-18, 0, 14), (8, 12), ((-12, -62, 126), h_hook, f_hook), "world", (-32, 10, 0, 18)),
        (22, (1, -10, -18), (14, 0, -10), (20, -3, -14), (-14, 0, 10), (6, 8), ((-14, -56, 130), h_tug, f_tug), "world", (-22, 4, 0, 22)),
        (32, (0, -4, -11), (9, 0, -4), (12, 0, -4), (-8, 0, 4), (2, 2), ready, "chest", (6, -18, 0, 14)),
        (42, (0, -2, -8), (8, 0, 0), (10, 0, 0), (-6, 0, 0), (0, 0), ready, "chest", (14, -22, 0, 12)),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd, clav_r=clav_r, larm=larm,
                 lh_ik=0.0, fing_l_style=0.0, fing_l=(0.75,) * 5,
                 r_wrist_swivel=math.radians(42.0),
                 rpole_c=(-0.40, 0.35, -0.85))
        clip.hand("rh", t, *rh_spec, space=rh_sp)

    clip.event("lunge", 8 / FPS).event("contact", 14 / FPS).event("recover", 30 / FPS).event("end", n / FPS)
    clip.post.append(lambda res: setattr(clip, "contact_point", res.sols[14].H[model.idx["hurley_bas_r"]].copy()))
    return finish.fit_clip_hands(model, solver, clip, elbow_limit=138.0, optimize_right_roll=True)


# ------------------------------------------------------------------------------------------------ 5. Referee_Whistle
def build_referee_whistle(model, solver):
    n = 66
    clip = mc.Clip("Referee_Whistle", n, "official", carry=False,
                   notes="Match referee raises whistle to lips with left hand while extending right arm decisively to signal.")
    clip.meta["check_static_feet"] = True
    idle_h = model.hurley_carry(flex=4, abd=-32, elb=-12, tilt=18)
    sig_h = unit((-0.05, -0.84, 0.54))
    sig_f = unit((-0.90, -0.22, -0.38))
    wh_n = unit((-0.25, 0.88, -0.40))
    wh_a = unit((-0.55, 0.25, 0.80))

    lf = finish.foot_track(model, n, "l", [(0, (13, 0, 6, 0, 0)), (66, (13, 0, 6, 0, 0))], pivot="flat")
    rf = finish.foot_track(model, n, "r", [(0, (-13, -2, -6, 0, 0)), (66, (-13, -2, -6, 0, 0))], pivot="flat")
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, rh_spec, rh_sp, lh_ik, lh_pos, style, curl in (
        (0, (0, 0, -3), (2, 0, 0), (3, 0, 0), (0, 0, 0), idle_h, "chest", 0.0, (14, -22, 118), 0.0, 0.20),
        (12, (0, 0, -3), (2, 0, -2), (1, 0, -4), (4, 0, 0), ((-24, -42, 152), sig_h, sig_f), "world", 1.0, (6, -21, 160), 1.0, 0.65),
        (22, (0, -1, -2), (0, 1, -4), (-3, 1, -6), (3, 0, -2), ((-24, -52, 164), sig_h, sig_f), "world", 1.0, (5, -20, 162), 1.0, 0.72),
        (36, (0, -1, -2), (0, 1, -4), (-3, 1, -6), (2, 0, -2), ((-24, -52, 164), sig_h, sig_f), "world", 1.0, (5, -20, 162), 1.0, 0.72),
        (46, (0, 0, -3), (1, 0, -2), (0, 0, -3), (1, 0, 0), ((-24, -48, 158), sig_h, sig_f), "world", 0.5, (14, -24, 134), 0.5, 0.35),
        (56, (0, 0, -3), (2, 0, 0), (2, 0, 0), (0, 0, 0), idle_h, "chest", 0.0, (16, -20, 114), 0.0, 0.20),
        (66, (0, 0, -3), (2, 0, 0), (3, 0, 0), (0, 0, 0), idle_h, "chest", 0.0, (16, -20, 114), 0.0, 0.20),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd,
                 larm=(4, -26, 0, -18), lh_ik=lh_ik, fing_l_style=style, fing_l=(curl,) * 5,
                 r_wrist_swivel=math.radians(42.0),
                 rpole_c=(-0.55, 0.35, -0.75), lpole_c=(0.60, -0.25, -0.76))
        clip.hand("rh", t, *rh_spec, space=rh_sp)
        clip.hand("lh", t, lh_pos, wh_n, wh_a, space="chest")

    clip.event("whistle_start", 12 / FPS).event("signal", 22 / FPS).event("whistle_end", 40 / FPS).event("end", n / FPS)
    return finish.fit_clip_hands(model, solver, clip, elbow_limit=138.0, optimize_right_roll=True)


# ------------------------------------------------------------------------------------------------ 6. Umpire_Flag_Signal
def build_umpire_flag_signal(model, solver):
    n = 72
    clip = mc.Clip("Umpire_Flag_Signal", n, "official", carry=False,
                   notes="White-coat umpire raises the scoring flag upright and waves it crisply overhead before lowering.")
    clip.meta["check_static_feet"] = True
    h_ready = unit((0.08, -0.30, 0.95))
    h_up = unit((0.0, -0.10, 0.995))
    h_in = unit((0.26, -0.10, 0.96))
    h_out = unit((-0.26, -0.10, 0.96))
    face_fwd = unit((0.0, -1.0, 0.0))

    lf = finish.foot_track(model, n, "l", [(0, (13, 0, 5, 0, 0)), (72, (13, 0, 5, 0, 0))], pivot="flat")
    rf = finish.foot_track(model, n, "r", [(0, (-13, 0, -5, 0, 0)), (72, (-13, 0, -5, 0, 0))], pivot="flat")
    clip.base(lf=lf, rf=rf)

    for frame, pel, sp, hd, grip, hdir in (
        (0, (0, 0, -3), (2, 0, 0), (0, 0, 0), (-26, -24, 102), h_ready),
        (14, (0, 0, -2), (-2, 2, -4), (-6, 0, 4), (-26, -24, 162), h_up),
        (24, (1, 0, -2), (-3, 4, -2), (-6, 2, 4), (-22, -26, 166), h_in),
        (32, (-1, 0, -2), (-3, -1, -6), (-6, -2, 2), (-32, -24, 164), h_out),
        (40, (1, 0, -2), (-3, 4, -2), (-6, 2, 4), (-22, -26, 166), h_in),
        (48, (-1, 0, -2), (-3, -1, -6), (-6, -2, 2), (-31, -24, 164), h_out),
        (56, (0, 0, -2), (-2, 2, -4), (-4, 0, 2), (-26, -24, 162), h_up),
        (72, (0, 0, -3), (2, 0, 0), (0, 0, 0), (-26, -24, 102), h_ready),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=(2, 0, 0), spine=sp, head=hd,
                 larm=(4, -26, 0, -18), lh_ik=0.0, fing_l_style=0.0, fing_l=(0.20,) * 5,
                 rpole_c=(-0.72, 0.35, -0.60))
        clip.hand("rh", t, grip, hdir, face_fwd, space="world")

    clip.event("flag_raise", 14 / FPS).event("signal", 24 / FPS).event("flag_lower", 56 / FPS).event("end", n / FPS)
    return finish.fit_clip_hands(model, solver, clip, elbow_limit=138.0, optimize_right_roll=True)


def build_aerial_clips(model, solver, names=None):
    builders = {
        "Catch_HighField": lambda: build_catch_high_field(model, solver),
        "Strike_WeakSide_Run": lambda: build_strike_weak_side_run(model, solver),
        "Strike_Aerial_Pull": lambda: build_strike_aerial_pull(model, solver),
        "Hook_Behind": lambda: build_hook_behind(model, solver),
        "Referee_Whistle": lambda: build_referee_whistle(model, solver),
        "Umpire_Flag_Signal": lambda: build_umpire_flag_signal(model, solver),
    }
    return [build() for name, build in builders.items() if not names or name in names]
