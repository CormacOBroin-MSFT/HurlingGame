"""Remaining declared Ashfield hurler clips: receive, block, hit reactions, braking/cut, keeper & celebrations."""

import math

import numpy as np

import HurlerMotionClip as mc
import HurlerMotionGait as gait
import HurlerMotionLib as lib
import HurlerMotionStrike as strike
from HurlerMotionLib import FPS, unit


def foot_track(model, n, side, keys, pivot="ball"):
    """Sample (x, y, yaw, pitch, lift) per frame so sole contact never dips below ground during transitions."""
    track = lib.Track()
    for frame, val in keys:
        track.key(frame / FPS, val)
    samples = track.sample(np.arange(n + 1) / FPS)
    out = []
    for x, y, yaw, pitch, lift in samples:
        if pivot == "heel":
            p = max(0.0, float(pitch))
            out.append(model.foot_target(side, x, y, yaw=yaw, pitch=p, pivot="heel", lift=max(0.0, float(lift)), toe=0.0))
        elif pivot == "flat":
            out.append(model.foot_target(side, x, y, yaw=yaw, pitch=0.0, pivot="flat", lift=max(0.0, float(lift)), toe=0.0))
        else:
            p = min(0.0, float(pitch))
            out.append(model.foot_target(side, x, y, yaw=yaw, pitch=p, pivot="ball", lift=max(0.0, float(lift)), toe=-p))
    return np.array(out)


def fit_clip_hands(model, solver, clip, elbow_limit=140.0, optimize_right_roll=False):
    """Ensure authored hand targets remain reachable without hyper-flexing elbows; handles FK or IK left hand."""
    arrays = clip.param_arrays(solver)
    chest = clip.chest_xforms(solver, arrays)
    has_rh = bool(clip.frames["rh"].keys)
    has_lh = bool(clip.frames["lh"].keys)
    right, handle, face = clip.frames["rh"].resolve(clip.n, chest) if has_rh else (None, None, None)
    left, normal, direction = clip.frames["lh"].resolve(clip.n, chest) if has_lh else (None, None, None)

    if has_rh and optimize_right_roll:
        poses = []
        for frame in range(clip.n + 1):
            pose = dict(clip.pose_at(arrays, frame), rh_pos=right[frame], rh_h=handle[frame], rh_f=face[frame])
            if has_lh:
                pose.update(lh_pos=left[frame], lh_n=normal[frame], lh_a=direction[frame])
            poses.append(pose)
        rolls = strike.fit_rolls(poses, solver, "r", -1)
        face = np.array([mc.roll_face(handle[i], face[i], rolls[i]) for i in range(clip.n + 1)])

    for frame in range(clip.n + 1):
        pose = dict(clip.pose_at(arrays, frame))
        if has_rh:
            pose.update(rh_h=handle[frame], rh_f=face[frame])
        if has_lh:
            pose.update(lh_n=normal[frame], lh_a=direction[frame])
        lh_active = has_lh and float(pose.get("lh_ik", 0.0)) > 0.05
        for _ in range(8):
            if has_rh:
                pose["rh_pos"] = right[frame]
            if has_lh:
                pose["lh_pos"] = left[frame]
            solved = solver.solve(pose)
            moved = False
            sides = []
            if has_rh:
                sides.append(("r", right, "hurley_grip_r"))
            if lh_active:
                sides.append(("l", left, "ball_carry_l"))
            for side, positions, tip in sides:
                reached = solved.H[model.idx[tip]]
                shoulder = solved.H[model.idx[f"upperarm_{side}"]]
                outward = unit(reached - shoulder)
                if solved.err.get(f"{side}h", 0.0) > 0.08:
                    positions[frame] = reached - 2.0 * outward
                    moved = True
                elif elbow_limit is not None:
                    flexion = mc.joint_flex(model, solved, f"upperarm_{side}", f"lowerarm_{side}")
                    if flexion > elbow_limit:
                        positions[frame] += outward * min(5.0, 0.5 * (flexion - elbow_limit))
                        moved = True
            if not moved:
                break

    if has_rh:
        clip.frames["rh"].keys.clear()
        clip.hand_frames("rh", right, handle, face, space="world")
    if has_lh:
        clip.frames["lh"].keys.clear()
        clip.hand_frames("lh", left, normal, direction, space="world")
    return clip


# ------------------------------------------------------------------------------------------------ receive clips
def build_receive_catch(model, solver):
    n = 36
    clip = mc.Clip("Receive_Catch", n, "receive", carry=True,
                   notes="Reach forward with an open left hand to catch the sliotar on the run and cushion it into carry.")
    carry = model.hurley_carry(flex=8, abd=-33, elb=-6, tilt=20)
    tuck = model.hurley_carry(flex=12, abd=-34, elb=2, tilt=26, across=10)
    palm, normal, fingers = gait.CARRY_BALL
    open_a = unit((-0.18, -0.82, 0.54))
    open_n = unit((-0.55, 0.54, 0.64))

    lf = foot_track(model, n, "l", [(0, (15, -14, 8, 0, 0)), (8, (15, -18, 8, 0, 0)),
                                    (18, (15, -16, 8, 0, 0)), (36, (15, -8, 8, 0, 0))])
    rf = foot_track(model, n, "r", [(0, (-15, 10, -8, -8, 0)), (8, (-15, 12, -8, -10, 0)),
                                    (18, (-15, 8, -8, -6, 0)), (36, (-15, 6, -8, 0, 0))])
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, rh, lh_pos, lh_n, lh_a, style, curl in (
        (0, (0, -2, -7), (5, 0, -4), (8, 0, -6), (-4, 0, 6), carry, (16, -42, 134), open_n, open_a, 2.0, 0.12),
        (8, (0, -3, -10), (6, -1, -6), (10, -2, -8), (-5, 0, 8), tuck, (18, -46, 138), open_n, open_a, 1.6, 0.35),
        (16, (1, 3, -12), (4, 2, 4), (5, 3, 6), (2, 0, -2), tuck, (12, -31, 124), normal, fingers, 1.0, 0.72),
        (26, (0, 0, -6), (3, 0, 1), (4, 0, 1), (1, 0, 0), carry, palm, normal, fingers, 1.0, 0.58),
        (36, (0, 0, -4), (2, 0, 0), (3, 0, 0), (1, 0, 0), carry, palm, normal, fingers, 1.0, 0.55),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd,
                 lh_ik=1.0, fing_l_style=style, fing_l=(curl,) * 5, lpole_c=(0.55, 0.45, -0.70))
        clip.hand("rh", t, *rh, space="chest")
        clip.hand("lh", t, lh_pos, lh_n, lh_a, space="chest")

    clip.event("catch", 8 / FPS).event("secure", 16 / FPS).event("end", n / FPS)
    clip.post.append(lambda res: setattr(clip, "contact_point", res.sols[8].H[model.idx["ball_carry_l"]].copy()))
    return fit_clip_hands(model, solver, clip, elbow_limit=138.0)


def build_receive_hurley(model, solver):
    n = 40
    clip = mc.Clip("Receive_Hurley", n, "receive", carry=True,
                   notes="Cushion an incoming sliotar on the flat bas of the hurley, then flick it into the left hand.")
    carry = model.hurley_carry(flex=8, abd=-33, elb=-6, tilt=18)
    palm, normal, fingers = gait.CARRY_BALL

    # World-space hurley frames: cushion forward, draw back flat, lift to palm
    h_trap = unit((0.46, -0.85, -0.24))
    f_trap = unit((-0.30, -0.42, 0.86))
    h_cush = unit((0.52, -0.84, -0.14))
    f_cush = unit((-0.24, -0.32, 0.92))
    h_flick = unit((0.48, -0.86, 0.16))
    f_flick = unit((-0.22, -0.10, 0.97))

    lf = foot_track(model, n, "l", [(0, (16, -12, 8, 0, 0)), (10, (18, -16, 10, 0, 0)),
                                    (24, (16, -12, 8, 0, 0)), (40, (15, -6, 8, 0, 0))])
    rf = foot_track(model, n, "r", [(0, (-16, 10, -10, 0, 0)), (10, (-18, 12, -12, -6, 0)),
                                    (24, (-16, 10, -10, 0, 0)), (40, (-15, 6, -8, 0, 0))])
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, rh_spec, rh_sp, lh_pos, style, curl in (
        (0, (0, 0, -6), (4, 0, 0), (6, 0, 0), (4, 0, 0), carry, "chest", palm, 1.5, 0.20),
        (10, (-2, -4, -14), (10, -2, -6), (14, -3, -8), (16, 0, -6), ((-30, -30, 96), h_trap, f_trap), "world", (16, -34, 118), 1.8, 0.15),
        (16, (-1, 2, -16), (11, -1, -2), (16, -2, -4), (18, 0, -4), ((-28, -24, 94), h_cush, f_cush), "world", (14, -36, 116), 1.5, 0.20),
        (24, (0, -2, -10), (7, 0, 2), (9, 0, 2), (10, 0, 0), ((-26, -30, 102), h_flick, f_flick), "world", (8, -38, 122), 1.0, 0.72),
        (33, (0, 0, -5), (3, 0, 0), (4, 0, 0), (3, 0, 0), carry, "chest", palm, 1.0, 0.60),
        (40, (0, 0, -4), (2, 0, 0), (3, 0, 0), (1, 0, 0), carry, "chest", palm, 1.0, 0.55),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd,
                 lh_ik=1.0, fing_l_style=style, fing_l=(curl,) * 5,
                 r_wrist_swivel=math.radians(42.0),
                 rpole_c=(-0.75, 0.45, -0.45), lpole_c=(0.55, 0.45, -0.70))
        clip.hand("rh", t, *rh_spec, space=rh_sp)
        clip.hand("lh", t, lh_pos, normal, fingers, space="chest")

    clip.event("contact", 10 / FPS).event("catch", 24 / FPS).event("end", n / FPS)
    clip.post.append(lambda res: setattr(clip, "contact_point", res.sols[10].H[model.idx["hurley_bas_r"]].copy()))
    return fit_clip_hands(model, solver, clip, elbow_limit=138.0, optimize_right_roll=True)


# ------------------------------------------------------------------------------------------------ block / hook
def build_block_hook(model, solver):
    n = 38
    clip = mc.Clip("Block_Hook", n, "contest", carry=False,
                   notes="Step into the striker's lane and thrust the hurley upward across the body to block or hook.")
    ready = model.hurley_carry(flex=26, abd=-32, elb=16, tilt=38, across=38)
    h_blk = unit((0.36, -0.52, 0.77))
    f_blk = unit((-0.25, -0.85, -0.46))
    h_rec = unit((0.44, -0.46, 0.77))
    f_rec = unit((-0.20, -0.88, -0.42))

    lf = foot_track(model, n, "l", [(0, (20, -8, 10, 0, 0)), (6, (20, -14, 12, 0, 0)),
                                    (12, (20, -24, 14, 0, 0)), (20, (20, -24, 14, 0, 0)), (38, (20, -8, 10, 0, 0))])
    rf = foot_track(model, n, "r", [(0, (-19, 10, -12, 0, 0)), (6, (-19, 12, -14, -6, 0)),
                                    (12, (-19, 14, -16, -12, 0)), (20, (-19, 14, -14, -10, 0)), (38, (-19, 10, -12, 0, 0))])
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, rh_spec, rh_sp, larm in (
        (0, (0, 0, -10), (8, 0, 0), (8, 0, 4), (-6, 0, -4), ready, "chest", (38, -10, 0, -8)),
        (6, (-3, -4, -16), (12, -2, -8), (14, -4, -10), (-10, 0, 8), ready, "chest", (46, -14, 0, 22)),
        (12, (0, -10, -9), (10, 3, 10), (8, 6, 14), (-8, 0, -10), ((-22, -46, 126), h_blk, f_blk), "world", (58, -4, 0, 38)),
        (19, (0, -7, -12), (9, 2, 8), (6, 4, 10), (-6, 0, -8), ((-20, -40, 124), h_rec, f_rec), "world", (52, -8, 0, 32)),
        (29, (0, -2, -11), (8, 0, 2), (8, 0, 4), (-6, 0, -4), ready, "chest", (40, -10, 0, -4)),
        (38, (0, 0, -10), (8, 0, 0), (8, 0, 4), (-6, 0, -4), ready, "chest", (38, -10, 0, -8)),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd, larm=larm,
                 lh_ik=0.0, fing_l_style=0.0, fing_l=(0.85,) * 5,
                 rpole_c=(-0.55, 0.45, -0.70))
        clip.hand("rh", t, *rh_spec, space=rh_sp)

    clip.event("contact", 12 / FPS).event("recover", 28 / FPS).event("end", n / FPS)
    clip.post.append(lambda res: setattr(clip, "contact_point", res.sols[12].H[model.idx["hurley_bas_r"]].copy()))
    return fit_clip_hands(model, solver, clip, elbow_limit=138.0, optimize_right_roll=True)


# ------------------------------------------------------------------------------------------------ hit reactions & stumble
def build_hit_react_front(model, solver):
    n = 40
    clip = mc.Clip("Hit_React_Front", n, "react", carry=False,
                   notes="Frontal tackle recoil: torso snaps back, rear foot steps to catch balance, then recovers upright.")
    carry = model.hurley_carry(flex=10, abd=-33, elb=-4, tilt=20)
    recoil = model.hurley_carry(flex=20, abd=-12, elb=18, tilt=10, across=-14)
    brace = model.hurley_carry(flex=24, abd=-22, elb=16, tilt=28, across=12)

    lf = foot_track(model, n, "l", [(0, (15, -6, 8, 0, 0)), (6, (15, -4, 8, -4, 0)),
                                    (14, (16, -2, 10, -8, 0)), (26, (15, -5, 8, 0, 0)), (40, (15, -6, 8, 0, 0))])
    rf = foot_track(model, n, "r", [(0, (-15, 6, -8, 0, 0)), (6, (-16, 12, -10, -6, 4)),
                                    (14, (-18, 24, -14, 0, 0)), (24, (-17, 16, -12, -8, 4)), (40, (-15, 6, -8, 0, 0))])
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, rh, larm in (
        (0, (0, 0, -6), (4, 0, 0), (5, 0, 0), (0, 0, 0), carry, (6, -24, 0, -14)),
        (6, (0, 12, -10), (-9, -2, -5), (-18, -4, -10), (12, 0, 6), recoil, (32, 18, 0, 10)),
        (14, (-2, 16, -17), (4, -3, -6), (8, 2, -4), (6, 0, 4), brace, (48, 8, 0, 26)),
        (26, (-1, 6, -11), (6, 0, -2), (10, 0, -2), (2, 0, 0), carry, (20, -16, 0, 0)),
        (40, (0, 0, -6), (4, 0, 0), (5, 0, 0), (0, 0, 0), carry, (6, -24, 0, -14)),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd, larm=larm,
                 lh_ik=0.0, fing_l_style=0.0, fing_l=(0.65,) * 5)
        clip.hand("rh", t, *rh, space="chest")

    clip.event("impact", 6 / FPS).event("recover", 26 / FPS).event("end", n / FPS)
    return fit_clip_hands(model, solver, clip, elbow_limit=138.0)


def build_hit_react_side(model, solver):
    n = 40
    clip = mc.Clip("Hit_React_Side", n, "react", carry=False,
                   notes="Heavy shoulder-to-shoulder impact on the left flank: lateral lurch, wide right brace, recovery.")
    carry = model.hurley_carry(flex=10, abd=-33, elb=-4, tilt=20)
    flinch = model.hurley_carry(flex=14, abd=8, elb=8, tilt=16, across=-22)
    brace = model.hurley_carry(flex=20, abd=-8, elb=14, tilt=28, across=-10)

    lf = foot_track(model, n, "l", [(0, (15, -4, 8, 0, 0)), (7, (12, -2, 6, -10, 4)),
                                    (15, (6, 2, 6, -6, 0)), (27, (13, -3, 8, -4, 3)), (40, (15, -4, 8, 0, 0))])
    rf = foot_track(model, n, "r", [(0, (-15, 4, -8, 0, 0)), (6, (-22, 6, -14, -6, 4)),
                                    (14, (-32, 6, -18, 0, 0)), (26, (-22, 5, -12, -6, 3)), (40, (-15, 4, -8, 0, 0))])
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, rh, larm in (
        (0, (0, 0, -6), (4, 0, 0), (5, 0, 0), (0, 0, 0), carry, (8, -24, 0, -12)),
        (6, (-14, 4, -10), (5, -12, -10), (6, -18, -14), (2, 12, 12), flinch, (38, -24, 0, 46)),
        (14, (-19, 6, -18), (9, -10, -8), (12, -12, -10), (0, 10, 10), brace, (46, 12, 0, 32)),
        (26, (-8, 2, -11), (6, -3, -3), (8, -4, -4), (0, 3, 4), carry, (22, -14, 0, 4)),
        (40, (0, 0, -6), (4, 0, 0), (5, 0, 0), (0, 0, 0), carry, (8, -24, 0, -12)),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd, larm=larm,
                 lh_ik=0.0, fing_l_style=0.0, fing_l=(0.70,) * 5)
        clip.hand("rh", t, *rh, space="chest")

    clip.event("impact", 6 / FPS).event("recover", 26 / FPS).event("end", n / FPS)
    return fit_clip_hands(model, solver, clip, elbow_limit=138.0)


def build_stumble_recover(model, solver):
    n = 48
    clip = mc.Clip("Stumble_Recover", n, "react", carry=False,
                   notes="Forward stumble after a heavy challenge: rapid two-step catch with wide balance arms and recovery.")
    carry = model.hurley_carry(flex=10, abd=-33, elb=-4, tilt=20)
    wide = model.hurley_carry(flex=16, abd=12, elb=4, tilt=34, across=-24)
    swing = model.hurley_carry(flex=24, abd=-12, elb=10, tilt=26, across=8)

    lf = foot_track(model, n, "l", [(0, (15, -8, 8, 0, 0)), (10, (17, -26, 12, 0, 0)),
                                    (22, (15, 14, 6, -18, 6)), (34, (15, -8, 8, 0, 0)), (48, (15, -6, 8, 0, 0))])
    rf = foot_track(model, n, "r", [(0, (-15, 8, -8, -8, 0)), (10, (-16, 22, -10, -20, 8)),
                                    (22, (-17, -20, -12, 0, 0)), (34, (-16, 8, -10, -4, 3)), (48, (-15, 6, -8, 0, 0))])
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, rh, larm in (
        (0, (0, -4, -10), (10, 0, 0), (16, 2, 4), (-8, 0, 0), carry, (28, -8, 0, 12)),
        (10, (4, -12, -22), (18, 4, 8), (28, 6, 10), (-16, 0, -6), wide, (58, 22, 0, 8)),
        (22, (-3, -8, -17), (14, -4, -8), (18, -5, -8), (-10, 0, 6), swing, (-16, 16, 0, 22)),
        (35, (0, -2, -9), (6, 0, 0), (8, 0, 0), (-2, 0, 0), carry, (14, -18, 0, -4)),
        (48, (0, 0, -6), (4, 0, 0), (5, 0, 0), (0, 0, 0), carry, (6, -24, 0, -14)),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd, larm=larm,
                 lh_ik=0.0, fing_l_style=2.0, fing_l=(0.45,) * 5)
        clip.hand("rh", t, *rh, space="chest")

    clip.event("stumble", 10 / FPS).event("recover", 34 / FPS).event("end", n / FPS)
    return fit_clip_hands(model, solver, clip, elbow_limit=138.0)


# ------------------------------------------------------------------------------------------------ skid & sprint cut
def build_stop_skid(model, solver):
    n = 36
    clip = mc.Clip("Stop_Skid", n, "locomotion", carry=False,
                   notes="Hard planted braking skid from a sprint: deep knee compression, heel-brace front boot, low torso.")
    carry = model.hurley_carry(flex=12, abd=-30, elb=4, tilt=24)
    brake = model.hurley_carry(flex=20, abd=2, elb=12, tilt=34, across=-16)

    lf = foot_track(model, n, "l", [(0, (14, -12, 8, 0, 0)), (8, (16, -28, 12, 10, 0)),
                                    (18, (16, -28, 12, 0, 0)), (28, (15, -14, 10, 0, 0)), (36, (15, -6, 8, 0, 0))],
                    pivot="heel")
    rf = foot_track(model, n, "r", [(0, (-14, 12, -8, -12, 4)), (8, (-19, 12, -26, -4, 0)),
                                    (18, (-19, 12, -26, 0, 0)), (28, (-16, 8, -14, 0, 0)), (36, (-15, 6, -8, 0, 0))],
                    pivot="ball")
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, rh, larm in (
        (0, (0, -6, -10), (10, 0, 2), (16, 0, 4), (-6, 0, 0), carry, (36, -18, 0, 36)),
        (8, (-2, 8, -23), (-4, -3, -10), (-6, -3, -8), (6, 0, 8), brake, (44, 16, 0, 16)),
        (18, (-3, 10, -26), (4, -2, -6), (10, -2, -4), (-2, 0, 4), brake, (38, 12, 0, 24)),
        (28, (-1, 2, -12), (5, 0, -2), (7, 0, -2), (0, 0, 0), carry, (18, -18, 0, 2)),
        (36, (0, 0, -6), (4, 0, 0), (5, 0, 0), (0, 0, 0), carry, (6, -24, 0, -14)),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd, larm=larm,
                 lh_ik=0.0, fing_l_style=2.0, fing_l=(0.40,) * 5)
        clip.hand("rh", t, *rh, space="chest")

    clip.event("plant", 8 / FPS).event("skid_peak", 18 / FPS).event("recover", 28 / FPS).event("end", n / FPS)
    return fit_clip_hands(model, solver, clip, elbow_limit=138.0)


def build_turn_cut_sprint(model, solver):
    n = 38
    clip = mc.Clip("Turn_Cut_Sprint", n, "locomotion", carry=False,
                   notes="Hard athletic plant-and-cut sprint turn leaning inward off the planted outside boot.")
    sprint_h = model.hurley_carry(flex=14, abd=-30, elb=8, tilt=25)
    bank_h = model.hurley_carry(flex=24, abd=-22, elb=18, tilt=34, across=22)

    lf = foot_track(model, n, "l", [(0, (12, -10, 6, -6, 4)), (10, (14, 4, 24, -14, 11)),
                                    (20, (22, -26, 22, 0, 0)), (30, (14, -14, 10, -10, 4)), (38, (12, -10, 6, 0, 0))])
    rf = foot_track(model, n, "r", [(0, (-12, 10, -6, 0, 0)), (10, (-27, -14, -24, 0, 0)),
                                    (20, (-24, 10, -18, -22, 0)), (30, (-14, 12, -8, -12, 6)), (38, (-12, 8, -6, 0, 0))])
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, rh, larm in (
        (0, (0, -4, -10), (12, 0, 0), (16, 0, 0), (-6, 0, 0), sprint_h, (38, -24, 0, 44)),
        (10, (-6, -2, -21), (14, 14, 14), (16, 15, 20), (-6, 10, 26), bank_h, (52, -4, 0, 56)),
        (20, (7, -8, -14), (16, 9, 16), (20, 8, 12), (-8, 4, 12), sprint_h, (60, -18, 0, 52)),
        (30, (2, -5, -10), (13, 3, 4), (17, 2, 4), (-6, 0, 4), sprint_h, (24, -24, 0, 38)),
        (38, (0, -4, -10), (12, 0, 0), (16, 0, 0), (-6, 0, 0), sprint_h, (38, -24, 0, 44)),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd, larm=larm,
                 lh_ik=0.0, fing_l_style=0.0, fing_l=(0.80,) * 5)
        clip.hand("rh", t, *rh, space="chest")

    clip.event("plant", 10 / FPS).event("drive", 20 / FPS).event("end", n / FPS)
    return fit_clip_hands(model, solver, clip, elbow_limit=138.0)


# ------------------------------------------------------------------------------------------------ keeper clips
def build_keeper_block_centre(model, solver):
    n = 40
    clip = mc.Clip("Keeper_Block_Centre", n, "keeper", carry=False,
                   notes="Goalkeeper drops into a low central wall to smother a straight shot with hurley and body.")
    ready = model.hurley_carry(flex=28, abd=-36, elb=18, tilt=42, across=50)
    h_wall = unit((0.62, -0.22, 0.75))
    f_wall = unit((-0.24, -0.96, 0.08))
    palm_a = unit((-0.25, -0.88, 0.40))
    palm_n = unit((-0.68, 0.42, 0.60))

    lf = foot_track(model, n, "l", [(0, (22, 2, 10, -4, 0)), (8, (24, -4, 14, 0, 0)),
                                    (16, (24, -4, 14, 0, 0)), (30, (22, 0, 10, -2, 0)), (40, (22, 2, 10, -4, 0))])
    rf = foot_track(model, n, "r", [(0, (-22, -10, -10, -4, 0)), (8, (-24, -4, -14, 0, 0)),
                                    (16, (-24, -4, -14, 0, 0)), (30, (-22, -8, -10, -2, 0)), (40, (-22, -10, -10, -4, 0))])
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, rh_spec, rh_sp, lh_pos, style, curl in (
        (0, (0, 0, -11), (12, 0, 0), (7, 0, 5), (-8, 0, -4), ready, "chest", (22, -26, 114), 1.5, 0.30),
        (8, (0, -4, -22), (14, 0, 0), (18, 0, 4), (4, 0, 0), ((-18, -40, 96), h_wall, f_wall), "world", (14, -40, 104), 2.0, 0.15),
        (16, (0, 3, -24), (16, 0, 0), (22, 0, 2), (10, 0, 0), ((-16, -34, 94), h_wall, f_wall), "world", (12, -34, 102), 1.2, 0.55),
        (29, (0, 0, -14), (12, 0, 0), (10, 0, 4), (-4, 0, -2), ready, "chest", (20, -26, 112), 1.5, 0.35),
        (40, (0, 0, -11), (12, 0, 0), (7, 0, 5), (-8, 0, -4), ready, "chest", (22, -26, 114), 1.5, 0.30),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd,
                 lh_ik=1.0, fing_l_style=style, fing_l=(curl,) * 5,
                 rpole_c=(-0.55, 0.55, -0.60), lpole_c=(0.55, 0.55, -0.60))
        clip.hand("rh", t, *rh_spec, space=rh_sp)
        clip.hand("lh", t, lh_pos, palm_n, palm_a, space="world" if frame in (8, 16) else "chest")

    clip.event("block", 8 / FPS).event("contact", 8 / FPS).event("recover", 28 / FPS).event("end", n / FPS)
    clip.post.append(lambda res: setattr(clip, "contact_point", res.sols[8].H[model.idx["hurley_bas_r"]].copy()))
    return fit_clip_hands(model, solver, clip, elbow_limit=138.0, optimize_right_roll=True)


def build_keeper_gather(model, solver):
    n = 44
    clip = mc.Clip("Keeper_Gather", n, "keeper", carry=True,
                   notes="Goalkeeper drops forward to gather the sliotar securely into the chest cradle, then rises to carry.")
    ready = model.hurley_carry(flex=28, abd=-36, elb=18, tilt=42, across=50)
    carry = model.hurley_carry(flex=6, abd=-33, elb=-8, tilt=18)
    cradle_h = model.hurley_carry(flex=22, abd=-34, elb=16, tilt=30, across=28)
    palm, normal, fingers = gait.CARRY_BALL
    reach_n = unit((0.15, -0.35, 0.92))
    reach_a = unit((-0.12, -0.93, -0.34))

    lf = foot_track(model, n, "l", [(0, (22, 0, 10, -4, 0)), (10, (20, -14, 10, 0, 0)),
                                    (18, (20, -14, 10, 0, 0)), (34, (16, -6, 8, 0, 0)), (44, (15, -4, 8, 0, 0))])
    rf = foot_track(model, n, "r", [(0, (-22, -8, -10, -4, 0)), (10, (-20, 10, -12, -6, 0)),
                                    (18, (-20, 10, -12, -4, 0)), (34, (-16, 4, -8, 0, 0)), (44, (-15, 2, -8, 0, 0))])
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, rh_spec, rh_sp, lh_pos, lh_n, lh_a, lh_sp, style, curl in (
        (0, (0, 0, -11), (12, 0, 0), (8, 0, 4), (-4, 0, 0), ready, "chest", (18, -28, 114), normal, fingers, "chest", 1.5, 0.25),
        (10, (2, -8, -23), (16, 2, -4), (24, 2, -6), (22, 0, -4), ((-22, -40, 82), unit((0.52, -0.82, -0.24)), unit((-0.20, -0.40, 0.89))), "world", (10, -44, 88), reach_n, reach_a, "world", 1.7, 0.18),
        (16, (1, -4, -20), (14, 1, -2), (18, 1, -2), (16, 0, 0), cradle_h, "chest", (6, -28, 116), normal, fingers, "chest", 1.0, 0.78),
        (28, (0, 0, -9), (6, 0, 0), (8, 0, 0), (4, 0, 0), carry, "chest", palm, normal, fingers, "chest", 1.0, 0.62),
        (44, (0, 0, -4), (2, 0, 0), (3, 0, 0), (1, 0, 0), carry, "chest", palm, normal, fingers, "chest", 1.0, 0.55),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd,
                 lh_ik=1.0, fing_l_style=style, fing_l=(curl,) * 5,
                 r_wrist_swivel=math.radians(42.0),
                 rpole_c=(-0.60, 0.45, -0.60), lpole_c=(0.55, 0.45, -0.70))
        clip.hand("rh", t, *rh_spec, space=rh_sp)
        clip.hand("lh", t, lh_pos, lh_n, lh_a, space=lh_sp)

    clip.event("gather", 16 / FPS).event("catch", 16 / FPS).event("end", n / FPS)
    clip.post.append(lambda res: setattr(clip, "contact_point", res.sols[16].H[model.idx["ball_carry_l"]].copy()))
    return fit_clip_hands(model, solver, clip, elbow_limit=138.0, optimize_right_roll=True)


def build_keeper_clear(model, solver):
    """Full-power two-handed goalkeeper puck-out / clearing strike with lofted follow-through."""
    kind = dict(
        timing=(14, 24, 37, 54),
        contact=((-67.5, -59.5, 96.5), (-74, -15)),
        W=((-50, -1, 137), (-148, 65)),
        M=((-33, -16, 131), (-125, 43)),
        P=((33, -39, 132), (25, 19)),
        F=((38, -33, 135), (78, 57)),
        hold=(-26, -47, 113),
        body=strike.scaled_body(yaw=1.30, pitch=1.18, pitch_c=3.0),
        toss_lead=7,
        guide_swivel_lead=3.5,
        footwork=dict(check=45, step=65, width=18, dip=16, brace=0.49, drive=0.71, exit_step=18),
    )
    f_wp, f_c, f_f, n = kind["timing"]
    wp, tc, tf, end = (f / FPS for f in kind["timing"])
    clip = mc.Clip("Keeper_Clear", n, "strike", loop=False, speed=0.0, carry=True,
                   notes="Goalkeeper clearing strike / puck-out: deep coil, planted two-handed drive, high lofted follow-through.")
    times = strike.phase_times(kind)
    travel = strike.strike_footwork(clip, model, kind, times, run=False)
    f_toss = f_wp - kind["toss_lead"]
    toss = f_toss / FPS
    for i, t in enumerate(times):
        clip.key(t, rpole_c=strike.RIGHT_POLES[i], lpole_c=strike.LEFT_POLES[i])
    for i, reach in ((0, 0), (5, 6), (6, 12), (7, 5), (9, 0)):
        clip.key(times[i], clav_l=(0.0, reach))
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
    hold_n, hold_a = unit((-0.1, 0.05, 1.0)), unit((-0.85, -0.48, 0.1))
    hold = strike.reachable_hold(model, solver, clip, kind["hold"], hold_n, hold_a, f_toss, carry)
    clip.hand("lh", 0.0, bp, bn, ba, "chest", "flat")
    clip.hand("lh", toss, hold, hold_n, hold_a, "world", "flat")
    clip.hand("lh", lock_at, hold, hold_n, hold_a, "world", "flat")
    clip.hand("lh", end, bp, bn, ba, "chest", "flat")
    release_to_lock = np.clip((np.arange(n + 1) - f_wp + kind["guide_swivel_lead"]) / 3.0, 0.0, 1.0)
    clip.base(hurley_extension=np.full(n + 1, lib.HURLEY_STRIKE_EXTENSION),
              r_wrist_swivel=np.full(n + 1, math.radians(47.0)),
              l_wrist_swivel=math.radians(47.0) * release_to_lock ** 2 * (3.0 - 2.0 * release_to_lock))
    arr = clip.param_arrays(solver)
    xf = clip.chest_xforms(solver, arr)
    strike.fit_two_handed_grip(clip, solver, arr, *strike.swing_targets(kind, times, carry, xf),
                               *clip.frames["lh"].resolve(n, xf), f_c)
    clip.event("lock_grip", lock_at).event("unlock_grip", release_at)
    clip.event("windup_start", 0.0).event("windup_peak", wp).event("toss_start", toss)
    clip.event("contact", tc).event("follow_peak", tf).event("end", end)
    clip.post.append(lambda res: strike.finish_strike(res, model, f_toss, f_c, travel, kind["contact"][0]))
    return clip


# ------------------------------------------------------------------------------------------------ celebrations & dejected
def build_celebrate_point(model, solver):
    n = 64
    clip = mc.Clip("Celebrate_Point", n, "celebrate", carry=False,
                   notes="Athletic fist-pump stride celebrating a point, lifting the hurley confidently.")
    carry = model.hurley_carry(flex=6, abd=-33, elb=-8, tilt=18)
    cock_h = model.hurley_carry(flex=14, abd=-26, elb=6, tilt=24, across=6)
    lift_h = model.hurley_carry(flex=52, abd=8, elb=-6, tilt=-18, across=-10)
    mid_h = model.hurley_carry(flex=36, abd=-6, elb=6, tilt=-6, across=-4)

    lf = foot_track(model, n, "l", [(0, (15, -4, 8, 0, 0)), (12, (15, -8, 10, 0, 0)),
                                    (22, (16, -14, 12, 0, 0)), (44, (16, -14, 12, 0, 0)), (64, (15, -4, 8, 0, 0))])
    rf = foot_track(model, n, "r", [(0, (-15, 4, -8, 0, 0)), (12, (-15, 6, -8, -4, 0)),
                                    (22, (-16, 8, -10, -10, 0)), (44, (-16, 8, -10, -6, 0)), (64, (-15, 4, -8, 0, 0))])
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, rh, larm in (
        (0, (0, 0, -5), (3, 0, 0), (4, 0, 0), (0, 0, 0), carry, (6, -24, 0, -14)),
        (12, (0, -3, -11), (6, 2, -6), (8, 2, -6), (2, 0, 6), cock_h, (44, -12, 0, 58)),
        (22, (2, -5, -3), (-4, 2, 10), (-10, -4, 14), (-14, 0, 12), lift_h, (132, 18, -8, -10)),
        (34, (2, -3, -10), (2, 1, 4), (0, -2, 6), (-8, 0, 4), mid_h, (66, -4, 0, 62)),
        (45, (1, -4, -4), (-3, 0, -4), (-8, 3, -8), (-12, 3, -10), lift_h, (118, 14, -6, 4)),
        (64, (0, 0, -5), (3, 0, 0), (4, 0, 0), (0, 0, 0), carry, (6, -24, 0, -14)),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd, larm=larm,
                 lh_ik=0.0, fing_l_style=0.0, fing_l=(1.0,) * 5)
        clip.hand("rh", t, *rh, space="chest")

    clip.event("peak", 22 / FPS).event("end", n / FPS)
    return fit_clip_hands(model, solver, clip, elbow_limit=138.0)


def build_celebrate_goal(model, solver):
    n = 84
    clip = mc.Clip("Celebrate_Goal", n, "celebrate", carry=False,
                   notes="Goal roar: athletic celebratory hop with both arms and hurley thrust high overhead.")
    carry = model.hurley_carry(flex=6, abd=-33, elb=-8, tilt=18)
    crouch_h = model.hurley_carry(flex=-10, abd=-22, elb=12, tilt=30, across=-10)
    aloft_h = (np.array((-26.0, -18.0, 178.0)), unit((-0.14, -0.32, 0.94)), unit((-0.20, -0.92, -0.32)))
    pump_h = (np.array((-24.0, -22.0, 172.0)), unit((0.06, -0.34, 0.94)), unit((-0.15, -0.93, -0.34)))

    lf = foot_track(model, n, "l", [(0, (15, -4, 8, 0, 0)), (10, (17, -6, 10, 0, 0)),
                                    (22, (18, -10, 10, -24, 28)), (34, (18, -8, 12, 0, 0)),
                                    (52, (18, -8, 12, 0, 0)), (84, (15, -4, 8, 0, 0))])
    rf = foot_track(model, n, "r", [(0, (-15, 4, -8, 0, 0)), (10, (-17, 6, -10, 0, 0)),
                                    (22, (-18, 12, -10, -26, 26)), (34, (-18, 6, -12, 0, 0)),
                                    (52, (-18, 6, -12, 0, 0)), (84, (-15, 4, -8, 0, 0))])
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, rh_spec, rh_sp, larm in (
        (0, (0, 0, -5), (3, 0, 0), (4, 0, 0), (0, 0, 0), carry, "chest", (6, -24, 0, -14)),
        (10, (0, 0, -18), (10, 0, 0), (14, 0, 0), (-4, 0, 0), crouch_h, "chest", (-18, -12, 0, 26)),
        (22, (0, -4, 14), (-6, 0, 4), (-12, 0, 4), (-22, 0, 0), aloft_h, "chest", (148, 24, -10, -14)),
        (34, (0, -4, -14), (4, 0, 0), (-4, 0, 0), (-16, 0, 0), pump_h, "chest", (128, 20, -6, 16)),
        (48, (2, -4, -3), (-5, -2, -8), (-11, -4, -10), (-20, 0, -8), aloft_h, "chest", (146, 22, -10, -10)),
        (62, (-2, -3, -5), (-4, 2, 8), (-8, 4, 8), (-14, 0, 8), pump_h, "chest", (130, 18, -6, 8)),
        (84, (0, 0, -5), (3, 0, 0), (4, 0, 0), (0, 0, 0), carry, "chest", (6, -24, 0, -14)),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd, larm=larm,
                 lh_ik=0.0, fing_l_style=0.0, fing_l=(1.0,) * 5,
                 r_wrist_swivel=math.radians(42.0),
                 rpole_c=(-0.75, 0.35, -0.55))
        clip.hand("rh", t, *rh_spec, space=rh_sp)

    clip.event("leap", 22 / FPS).event("peak", 48 / FPS).event("end", n / FPS)
    return fit_clip_hands(model, solver, clip, elbow_limit=138.0, optimize_right_roll=True)


def build_dejected(model, solver):
    n = 90
    clip = mc.Clip("Dejected", n, "celebrate", carry=False,
                   notes="Conceded score / missed chance: slumped hands-on-knees posture with head dropped, then slow rise.")
    carry = model.hurley_carry(flex=6, abd=-33, elb=-8, tilt=18)
    droop_h = unit((0.14, -0.62, -0.77))
    droop_f = unit((-0.25, -0.74, 0.62))
    knee_a = unit((-0.05, -0.45, -0.89))
    knee_n = unit((-0.15, 0.88, -0.45))

    lf = foot_track(model, n, "l", [(0, (15, -3, 8, 0, 0)), (18, (16, -6, 8, 0, 0)),
                                    (58, (16, -6, 8, 0, 0)), (90, (15, -3, 8, 0, 0))])
    rf = foot_track(model, n, "r", [(0, (-15, 3, -8, 0, 0)), (18, (-16, 4, -8, 0, 0)),
                                    (58, (-16, 4, -8, 0, 0)), (90, (-15, 3, -8, 0, 0))])
    clip.base(lf=lf, rf=rf)

    for frame, pel, pr, sp, hd, clav, rh_spec, rh_sp, lh_ik, lh_pos in (
        (0, (0, 0, -5), (3, 0, 0), (4, 0, 0), (0, 0, 0), (0, 0), carry, "chest", 0.0, (16, -24, 96)),
        (18, (0, 3, -12), (10, 0, 0), (18, 0, 0), (24, 0, 0), (-4, 5), ((-22, -26, 84), droop_h, droop_f), "world", 0.7, (17, -24, 74)),
        (36, (0, 6, -18), (17, 0, 0), (30, 0, 0), (38, 2, -5), (-6, 8), ((-22, -26, 78), droop_h, droop_f), "world", 1.0, (16, -22, 62)),
        (48, (0, 7, -20), (19, 0, 0), (33, 0, 0), (42, -2, 4), (-7, 9), ((-22, -26, 76), droop_h, droop_f), "world", 1.0, (16, -22, 60)),
        (60, (0, 6, -18), (16, 0, 0), (28, 0, 0), (34, 0, 0), (-5, 7), ((-22, -26, 79), droop_h, droop_f), "world", 1.0, (16, -22, 63)),
        (76, (0, 2, -9), (6, 0, 0), (10, 0, 0), (10, 0, 0), (-2, 2), carry, "chest", 0.3, (16, -22, 92)),
        (90, (0, 0, -5), (3, 0, 0), (4, 0, 0), (0, 0, 0), (0, 0), carry, "chest", 0.0, (16, -22, 102)),
    ):
        t = frame / FPS
        clip.key(t, pelvis=pel, pelvis_r=pr, spine=sp, head=hd,
                 clav_l=clav, clav_r=clav, larm=(6, -24, 0, -14),
                 lh_ik=lh_ik, fing_l_style=1.5, fing_l=(0.35,) * 5,
                 r_wrist_swivel=math.radians(42.0),
                 rpole_c=(-0.50, 0.55, -0.65), lpole_c=(0.60, 0.45, -0.65))
        clip.hand("rh", t, *rh_spec, space=rh_sp)
        clip.hand("lh", t, lh_pos, knee_n, knee_a, space="world")

    clip.event("slump", 36 / FPS).event("recover", 74 / FPS).event("end", n / FPS)
    return fit_clip_hands(model, solver, clip, elbow_limit=138.0, optimize_right_roll=True)


def build_finish_clips(model, solver, names=None):
    builders = {
        "Receive_Catch": lambda: build_receive_catch(model, solver),
        "Receive_Hurley": lambda: build_receive_hurley(model, solver),
        "Block_Hook": lambda: build_block_hook(model, solver),
        "Hit_React_Front": lambda: build_hit_react_front(model, solver),
        "Hit_React_Side": lambda: build_hit_react_side(model, solver),
        "Stumble_Recover": lambda: build_stumble_recover(model, solver),
        "Stop_Skid": lambda: build_stop_skid(model, solver),
        "Turn_Cut_Sprint": lambda: build_turn_cut_sprint(model, solver),
        "Keeper_Block_Centre": lambda: build_keeper_block_centre(model, solver),
        "Keeper_Gather": lambda: build_keeper_gather(model, solver),
        "Keeper_Clear": lambda: build_keeper_clear(model, solver),
        "Celebrate_Point": lambda: build_celebrate_point(model, solver),
        "Celebrate_Goal": lambda: build_celebrate_goal(model, solver),
        "Dejected": lambda: build_dejected(model, solver),
    }
    return [build() for name, build in builders.items() if not names or name in names]
