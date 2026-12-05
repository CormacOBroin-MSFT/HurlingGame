"""Strike clips: Strike_{Point,Goal,Pass,Clear}_{Stand,Run}.

The right fist sits at the butt for the full-length strike. The free hand releases the sliotar during the coil and
then closes beside it toward the bas. The two hands load beside the dominant shoulder, sweep through the ball and
carry across to the other side.

Footwork is keyed on the ground, then made in-place by subtracting the authored forward travel. Unreal replays that
travel through CharacterMovement so the support boot can stay fixed on the turf as the hips move over it.

Strike frames key the handle position and shaft azimuth/elevation independently. The baked in-place asset and
the Unreal motion table share the same contact and footwork events.
"""

import math

import numpy as np

import HurlerMotionLib as lib
import HurlerMotionClip as mc
import HurlerMotionGait as gait
from HurlerMotionLib import FPS, GRAVITY, HURLEY_SWEET, unit

HOLD_FINGERS = gait.CARRY_FINGERS


def shaft_axes(azimuth, elevation):
    """Butt-to-bas direction and the face pointing along the lateral sweep (+azimuth)."""
    az, el = np.radians([azimuth, elevation])
    return np.array([np.sin(az) * np.cos(el), -np.cos(az) * np.cos(el), np.sin(el)]), np.array([np.cos(az), np.sin(az), 0.])


# ------------------------------------------------------------------------------------------------ definitions
PHASES = ("carry", "w1", "w2", "wp", "mid", "c", "p", "f", "r", "end")

# Point body keys per phase: pelvis rotation (pitch, roll, yaw), spine (pitch, roll, yaw), head (world).
POINT_BODY = dict(
    pelvis_r=[(2, -.7, 1), (3, -2, -8), (4, -3, -17), (5, -4, -19), (5, -3, -1), (3, 0, 14), (3, 2, 25), (3, 3, 30), (2.5, 1, 14), (2, -.7, 1)],
    spine=[(2.5, .4, -1), (6, 1, -12), (9, 3, -24), (8, 5, -34), (9, 4, -32), (5, 0, -9), (6, -3, 17), (7, -5, 29), (5, -2, 10), (2.5, .4, -1)],
    head=[(1, .5, 1), (6, 0, -10), (10, 1, -17), (14, 2, -19), (19, 2, -26), (24, 2, -38), (8, 0, -16), (0, 0, 3), (-2, 0, 8), (1, .5, 1)],
)

RIGHT_POLES = ((-.45, .6, -.65), (-.8, .45, -.6), (-1, .2, -.5), (-1, .2, -.6), (-.85, .16, -.7),
               (-.6, -.25, -.8), (-.3, .15, -.9), (-.25, .6, -.8), (-.35, .55, -.7), (-.45, .6, -.65))
LEFT_POLES = ((.45, .6, -.65), (.65, .35, -.75), (.75, .3, -.9), (.6, .2, -.9), (.652, -.462, -.714),
              (.586, -.616, -.646), (.5, .008, -.8), (.65, .35, -.8), (.5, .5, -.8), (.45, .6, -.65))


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


# All targets are in the player's in-place space. For W/M/P/F the position is the grip; for contact it is the bas.
# Shaft direction is (azimuth from forward toward the left, elevation off the ground), in degrees.
KINDS = {
    "Point": dict(timing=(11, 20, 31, 48), contact=((-66.7, -56.8, 100.6), (-73, -15)),
                  W=((-49, -5, 134), (-137, 65)), M=((-32, -19, 129), (-119, 40)),
                  P=((31, -39, 130), (18, 14)), F=((37, -33, 130), (74, 56)),
                  hold=(-24, -45, 112), body=scaled_body(),
                  footwork=dict(check=39, step=60, width=15, dip=12, brace=.47, drive=.69, exit_step=17)),
    "Goal": dict(timing=(9, 17, 28, 43), contact=((-63.28, -57.64, 71.02), (-72, -28)),
                 W=((-47, -9, 125), (-135, 57)), M=((-31, -22, 111), (-118, 32)),
                 P=((30, -40, 118), (13, 7)), F=((32, -35, 122), (58, 60)), hold=(-22, -43, 95),
                 body=scaled_body(yaw=0.8, pitch=1.5, pitch_c=14.0),
                 footwork=dict(check=31, step=52, width=19, dip=19, brace=.58, drive=.69, exit_step=11)),
    "Pass": dict(timing=(9, 17, 27, 42), contact=((-62.96, -54.58, 93.36), (-73, -23)),
                 W=((-42, -15, 124), (-112, 58)), M=((-29, -21, 117), (-111, 30)),
                 P=((32, -36, 127), (12, 14)), F=((32, -32, 123), (51, 46)), hold=(-17, -41, 108),
                 body=scaled_body(yaw=0.55, pitch=0.8), toss_lead=4,
                 footwork=dict(check=25, step=50, width=13, dip=8, brace=.41, drive=.67, exit_step=23)),
    "Clear": dict(timing=(13, 22, 34, 51), contact=((-67.54, -59.46, 95.75), (-74, -18)),
                  W=((-50, -1, 136), (-147, 63)), M=((-33, -16, 130), (-125, 42)),
                  P=((33, -39, 130), (24, 16)), F=((38, -33, 134), (80, 57)), hold=(-26, -47, 112),
                  body=scaled_body(yaw=1.3, pitch=1.2, pitch_c=4.0), toss_lead=7, guide_swivel_lead=1.8,
                  footwork=dict(check=45, step=65, width=17, dip=15, brace=.49, drive=.71, exit_step=18)),
}


def phase_times(kind):
    wp, tc, tf, end = kind["timing"]
    return [round(f) / FPS for f in (0, .35 * wp, .70 * wp, wp, wp + .47 * (tc - wp),
                                    tc, tc + .5 * (tf - tc), tf, tf + .6 * (end - tf), end)]


def swing_targets(kind, times, carry, chest):
    """Keep the bat off the face at load, then let the shaft whip around the hands rather than pitch end over end."""
    p, h, f = carry
    c, angles = kind["contact"]
    contact_grip = np.asarray(c) - (HURLEY_SWEET + lib.HURLEY_STRIKE_EXTENSION) * shaft_axes(*angles)[0]
    track, arc = lib.Track(), lib.Track()
    for i, key in ((3, "W"), (4, "M"), (5, "contact"), (6, "P"), (7, "F")):
        pos, orientation = kind[key]
        track.key(times[i], contact_grip if i == 5 else pos)
        arc.key(times[i], orientation)
    az, el = angles
    arc.key(times[5] - 2 / FPS, (az - 32, el + 12))
    arc.key(times[5] + 2 / FPS, (az + 38, el + 1))
    samples = np.arange(len(chest)) / FPS
    positions = track.sample(samples)
    handles, faces = (np.array(a) for a in zip(*(shaft_axes(*row) for row in arc.sample(samples))))
    for i, (t, (A, t0)) in enumerate(zip(samples, chest)):
        if t < times[3] or t > times[7]:
            u = min(1.0, t / times[3], (times[-1] - t) / (times[-1] - times[7]))
            blend = u * u * (3 - 2 * u)
            positions[i] = (1 - blend) * (A @ p + t0) + blend * positions[i]
            handles[i] = unit((1 - blend) * (A @ h) + blend * handles[i])
            faces[i] = lib.orthonormal(handles[i], (1 - blend) * (A @ f) + blend * faces[i])[1]
    return positions, handles, faces


def reachable_hold(model, solver, clip, hold, n_vec, a_vec, f_toss, carry, margin=6.0):
    """Keep the release point within the ball hand's reach as the trunk coils."""
    arr = clip.param_arrays(solver)
    pose = dict(clip.pose_at(arr, f_toss))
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


def fit_rolls(poses, solver, side, contact):
    """Choose one continuous roll track, not an independent wrist solution that can flip between frames."""
    rolls = np.arange(-180, 180, 12, dtype=float)
    step = (rolls[:, None] - rolls[None, :] + 180) % 360 - 180
    transition = np.where(np.abs(step) <= 36, 1.8 * step**2, np.inf)
    history = []
    cost = np.zeros(len(rolls))
    for frame, pose in enumerate(poses):
        test = pose.copy()
        scores = []
        for roll in rolls:
            if side == "r":
                test["rh_f"] = mc.roll_face(pose["rh_h"], pose["rh_f"], roll)
            else:
                test["lh_grip_roll"] = roll
            result = solver.solve(test, arms_only=True)
            bend = mc.wrist_bend(solver.r, result, side)
            reach = result.err[f"{side}h"]
            elbow = mc.joint_flex(solver.r, result, f"upperarm_{side}", f"lowerarm_{side}")
            scores.append(bend**2 + 100 * reach**2 + 5 * max(elbow - 130, 0)**2 + .045 * roll**2)
        if side == "r" and frame == contact:
            scores = np.where(np.abs(rolls) <= 36, scores, np.inf)
        choice = np.argmin(cost[:, None] + transition, axis=0)
        cost = np.asarray(scores) + cost[choice] + transition[choice, np.arange(len(rolls))]
        history.append(choice)
    at = int(cost.argmin())
    track = np.zeros(len(poses))
    for frame in reversed(range(len(poses))):
        track[frame] = rolls[at]
        at = history[frame][at]
    return track


def fit_two_handed_grip(clip, solver, arrays, right, handle, face, left, normal, direction, contact):
    poses = [dict(clip.pose_at(arrays, i), rh_pos=right[i], rh_h=handle[i], rh_f=face[i],
                  lh_pos=left[i], lh_n=normal[i], lh_a=direction[i]) for i in range(clip.n + 1)]
    for pose, roll in zip(poses, fit_rolls(poses, solver, "r", contact)):
        pose["rh_f"] = mc.roll_face(pose["rh_h"], pose["rh_f"], roll)
    left_roll = fit_rolls(poses, solver, "l", contact)
    for pose, roll in zip(poses, left_roll):
        pose["lh_grip_roll"] = roll

    model, ix = solver.r, solver.r.idx
    for frame, pose in enumerate(poses):
        if frame == contact:
            continue
        lock = float(pose["lh_handle"])
        for _ in range(16):
            result = solver.solve(pose, arms_only=True)
            if max(result.err["rh"], result.err["lh"]) <= .1:
                break
            if result.err["rh"] > .1:
                fist = result.H[ix["hand_r"]] + result.W[ix["hand_r"]] @ model.hurley_o
                right[frame] += fist - right[frame]
            if result.err["lh"] > .1:
                delta = result.H[ix["ball_carry_l"]] - result.targets["left_ball"]
                if lock >= .7:
                    right[frame] += delta / lock
                elif pose["lh_ik"] >= .2:
                    left[frame] += delta / ((1 - lock) * pose["lh_ik"])
    clip.base(lh_grip_roll=left_roll)
    clip.frames["lh"].keys.clear()
    clip.hand_frames("rh", right, handle, [pose["rh_f"] for pose in poses], space="world")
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
    f_toss = f_wp - kind.get("toss_lead", 5)
    toss = f_toss / FPS
    for i, t in enumerate(times):
        clip.key(t, rpole_c=RIGHT_POLES[i], lpole_c=LEFT_POLES[i])
    for i, reach in ((0, 0), (5, 6), (6, 12), (7, 5), (9, 0)):
        clip.key(times[i], clav_l=(0., reach))
    lock_at = (f_wp + 1) / FPS
    release_at = tf
    # The guide hand releases before the load, reaches back to the handle and stays there through the sweep.
    bp, bn, ba = gait.CARRY_BALL
    carry = model.hurley_carry(flex=6, abd=-33, elb=-8, tilt=18)
    clip.key(0.0, ease="flat", lh_ik=1.0, fing_l_style=1.0, fing_l=HOLD_FINGERS, lh_handle=0.0)
    clip.key(toss, ease="flat", lh_handle=0.0, lh_ik=1.0, fing_l_style=1.0, fing_l=HOLD_FINGERS)
    clip.key((f_toss + 1) / FPS, fing_l_style=2.0, fing_l=(1,) * 5)
    for t in (lock_at, release_at):
        clip.key(t, ease="flat", lh_handle=1.0, lh_ik=1.0, fing_l_style=0.0, fing_l=(1.,) * 5)
    clip.key(end, ease="flat", lh_ik=0.0, lh_handle=0.0, fing_l_style=0.0, fing_l=(0.15,) * 5)
    hold_n, hold_a = unit([-.1, .05, 1.]), unit([-.85, -.48, .1])
    hold = reachable_hold(model, solver, clip, kind["hold"], hold_n, hold_a, f_toss, carry)
    clip.hand("lh", 0.0, bp, bn, ba, "chest", "flat")
    clip.hand("lh", toss, hold, hold_n, hold_a, "world", "flat")
    clip.hand("lh", lock_at, hold, hold_n, hold_a, "world", "flat")
    clip.hand("lh", end, bp, bn, ba, "chest", "flat")
    # Keep the elbow on its authored side during the palm turn, then allow the grip to lead its swivel.
    release_to_lock = np.clip((np.arange(n + 1) - f_wp + kind.get("guide_swivel_lead", 0)) / 3, 0, 1)
    clip.base(hurley_extension=np.full(n + 1, lib.HURLEY_STRIKE_EXTENSION),
              r_wrist_swivel=np.full(n + 1, math.radians(47)),
              l_wrist_swivel=math.radians(47) * release_to_lock**2 * (3 - 2 * release_to_lock))
    arr = clip.param_arrays(solver)
    xf = clip.chest_xforms(solver, arr)
    fit_two_handed_grip(clip, solver, arr, *swing_targets(kind, times, carry, xf),
                        *clip.frames["lh"].resolve(n, xf), f_c)
    clip.event("lock_grip", lock_at).event("unlock_grip", release_at)
    clip.event("windup_start", 0.0).event("windup_peak", wp).event("toss_start", toss)
    clip.event("contact", tc).event("follow_peak", tf).event("end", end)
    clip.post.append(lambda res: finish_strike(res, model, f_toss, f_c, travel, kind["contact"][0]))
    return clip


def finish_strike(res, model, f_toss, f_c, travel, expected_contact):
    """Contact point, ball path and strike metrics from the solved pose."""
    ix = model.idx
    clip = res.clip
    bas = np.array([s.H[ix["hurley_bas_r"]] for s in res.sols])
    palm = np.array([s.H[ix["ball_carry_l"]] for s in res.sols])
    clip.contact_point = bas[f_c].copy()
    if f_toss is None:
        res.metrics["bas_min_z_cm"] = round(float(bas[:, 2].min()), 2)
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
    up = np.array([0, 0, 1.0])
    if f_toss is None:
        ball[:f_c + 1] = bas[f_c]
    else:
        ball[: f_toss + 1] = palm[: f_toss + 1]
        T = (f_c - f_toss) / FPS
        ball_from = palm[f_toss] - np.array([0.0, travel[f_toss], 0.0])
        v0 = (bas_world[f_c] - ball_from + 0.5 * GRAVITY * T * T * up) / T
        for f in range(f_toss + 1, f_c + 1):
            t = (f - f_toss) / FPS
            ball[f] = ball_from + v0 * t - 0.5 * GRAVITY * up * t * t + np.array([0.0, travel[f], 0.0])
        clip.meta["toss_point_cm"] = palm[f_toss].round(2).tolist()
        res.metrics["toss_cm"] = (bas_world[f_c] - ball_from).round(1).tolist()
    fdir = res.sols[f_c].targets["hurley_O"][:, 1]
    for f in range(f_c + 1, n + 1):
        t = (f - f_c) / FPS
        ball[f] = bas[f_c] + fdir * 2800.0 * t - 0.5 * GRAVITY * up * t * t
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
    cage = np.array([s.H[head] + s.W[head] @ model.R0[head].T @ np.array([0., -3., 9.]) for s in res.sols])
    along = np.clip(np.sum((cage - grip) * axis, axis=1), lib.HURLEY_BUTT, lib.HURLEY_TIP)
    res.metrics["cage_axis_gap_cm"] = round(float(np.linalg.norm(cage - grip - along[:, None] * axis, axis=1).min()), 2)

    def max_turn(directions):
        dots = np.sum(directions[:-1] * directions[1:], axis=1)
        return round(float(np.degrees(np.arccos(np.clip(dots, -1, 1))).max()), 1)

    res.metrics["max_shaft_turn_deg"] = max_turn(axis)
    res.metrics["max_arm_turn_deg"] = max(max_turn(np.array([s.W[ix[b]][:, 1] for s in res.sols]))
                                          for b in ("upperarm_l", "lowerarm_l", "upperarm_r", "lowerarm_r"))
    # Measure the shaft against a conservative rib-cage envelope in the moving chest frame.
    chest = ix["spine_03"]
    centre, radii = np.array([0, 0, 125]), np.array([17, 9.5, 23])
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
            arm_gaps.append(np.linalg.norm(b + d * np.clip(-(b @ d) / (d @ d), 0., 1.)))
    res.metrics["shaft_torso_gap_ratio"] = round(float(min(gaps)), 2)
    res.metrics["forearm_torso_gap_ratio"] = round(float(min(arm_gaps)), 2)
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
    if not names or "Strike_Ground_Stand" in names:
        out.append(ground_strike_clip(model, solver))
    return out


def ground_strike_clip(model, solver):
    kind = dict(timing=(11, 20, 32, 48), contact=((-42, -58, 9), (-72, -65)),
                W=((-51, -21, 118), (-127, 55)), M=((-35, -30, 105), (-113, 18)),
                P=((29, -41, 88), (9, -13)), F=((33, -34, 104), (62, 52)))
    f_wp, f_c, f_f, n = kind["timing"]
    times = phase_times(kind)
    clip = mc.Clip("Strike_Ground_Stand", n, "ground_strike", notes="Planted two-handed strike off the grass.")
    body = scaled_body(yaw=.82, pitch=1.6, pitch_c=24.)
    dip = (6, 9, 15, 20, 25, 30, 25, 16, 8, 6)
    lf = model.foot_target("l", 20., -23., yaw=10)
    rf = model.foot_target("r", -20., 15., yaw=-22)
    poles = list(LEFT_POLES)
    poles[4] = (.75, -.25, -.83)
    for i, t in enumerate(times):
        clip.key(t, pelvis=(0, -min(dip[i] * .26, 7), -dip[i]), pelvis_r=body["pelvis_r"][i],
                 spine=body["spine"][i], head=(max(10, dip[i] * 1.5), 0, -18),
                 lf=lf, rf=rf, rpole_c=RIGHT_POLES[i], lpole_c=poles[i])
    for i, reach in ((0, 0), (4, 8), (5, 16), (6, 8), (9, 0)):
        clip.key(times[i], clav_l=(0., reach))
    for i, t in ((0, 0.0), (1, times[7]), (2, times[-1])):
        clip.key(t, ease="flat", lh_handle=0.0 if i == 2 else 1.0, lh_ik=0.0 if i == 2 else 1.0,
                 fing_l=(.16,) * 5 if i == 2 else (1.,) * 5)
        clip.hand("lh", t, *gait.CARRY_BALL)
    clip.base(hurley_extension=np.full(n + 1, lib.HURLEY_STRIKE_EXTENSION),
              r_wrist_swivel=np.full(n + 1, math.radians(47)),
              l_wrist_swivel=np.full(n + 1, math.radians(60)))
    carry = model.hurley_carry(flex=6, abd=-33, elb=-8, tilt=18)
    arr = clip.param_arrays(solver)
    xf = clip.chest_xforms(solver, arr)
    fit_two_handed_grip(clip, solver, arr, *swing_targets(kind, times, carry, xf),
                        *clip.frames["lh"].resolve(n, xf), f_c)
    clip.event("windup_peak", f_wp / FPS).event("contact", f_c / FPS).event("follow_peak", f_f / FPS)
    clip.event("lock_grip", 0.0).event("unlock_grip", f_f / FPS).event("end", n / FPS)
    clip.event("rear_plant", 0.0).event("lead_plant", 0.0).event("rear_lift", times[-1]).event("lead_release", times[-1])
    clip.post.append(lambda res: finish_strike(res, model, None, f_c, np.zeros(n + 1), kind["contact"][0]))
    return clip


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
