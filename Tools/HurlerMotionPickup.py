"""Solo-run and lift poses for the Ashfield hurler."""

import numpy as np

import HurlerMotionClip as motion
import HurlerMotionGait as gait
from HurlerMotionLib import FPS, HURLEY_LEFT_GRIP, unit


def fit_hands(model, solver, clip, elbow_limit=None):
    arrays = clip.param_arrays(solver)
    chest = clip.chest_xforms(solver, arrays)
    right, handle, face = clip.frames["rh"].resolve(clip.n, chest)
    left, normal, direction = clip.frames["lh"].resolve(clip.n, chest)
    for frame in range(clip.n + 1):
        pose = clip.pose_at(arrays, frame)
        pose.update(rh_h=handle[frame], rh_f=face[frame], lh_n=normal[frame], lh_a=direction[frame])
        for _ in range(5):
            pose.update(rh_pos=right[frame], lh_pos=left[frame])
            solved = solver.solve(pose)
            moved = False
            for side, positions, tip in (("r", right, "hurley_grip_r"), ("l", left, "ball_carry_l")):
                reached = solved.H[model.idx[tip]]
                shoulder = solved.H[model.idx[f"upperarm_{side}"]]
                outward = unit(reached - shoulder)
                if solved.err.get(f"{side}h", 0) > .08:
                    positions[frame] = reached - 3.0 * outward
                    moved = True
                elif elbow_limit is not None:
                    flexion = motion.joint_flex(model, solved, f"upperarm_{side}", f"lowerarm_{side}")
                    if flexion > elbow_limit:
                        positions[frame] += outward * min(6.0, .55 * (flexion - elbow_limit))
                        moved = True
            if not moved:
                break
    for name in ("rh", "lh"):
        clip.frames[name].keys.clear()
    clip.hand_frames("rh", right, handle, face, space="world")
    clip.hand_frames("lh", left, normal, direction, space="world")
    return clip


def build_solo(model, solver):
    clip = motion.Clip("Solo_Run", 36, "solo", carry=True,
                       notes="Place the sliotar on a flat bas, sustain that frame over locomotion, and lift it back to the palm.")
    carry = model.hurley_carry(flex=8, abd=-33, elb=-8, tilt=18)
    palm, normal, fingers = gait.CARRY_BALL
    up = np.array([0., 0., 1.])
    level = unit([.36, -.93, .02])
    ready = (np.array([-12., -22., 103.]), level, -up)
    lifted = (np.array([-12., -22., 106.]), unit([.40, -.90, .19]), -up)
    lf = model.foot_target("l", 14., -4., yaw=6.)
    rf = model.foot_target("r", -14., 6., yaw=-7.)
    release, balance, catch = 5, 14, 29
    for frame, hurley, hand, lock, curl, finger_style, look in (
        (0, carry, palm, 0., .55, 1., 2.),
        (release, ready, np.array([1., -48., 125.]), 0., .15, 2., 12.),
        (balance, ready, np.array([-12., -42., 105.]), 1., .88, 0., 16.),
        (20, lifted, np.array([3., -41., 123.]), 0., .12, 1., 12.),
        (catch, carry, palm + [0, -4, 4], 0., .55, 1., 5.),
        (36, carry, palm, 0., .55, 1., 2.),
    ):
        t = frame / FPS
        clip.hand("rh", t, *hurley, space="world" if frame in (release, balance, 20) else "chest")
        clip.hand("lh", t, hand, normal, fingers, space="world" if frame in (release, balance, 20) else "chest")
        clip.key(t, pelvis=(0, 0, -7.), spine=(5., 0, 0), head=(look, 0, 0), lf=lf, rf=rf,
                 rpole_c=(-.80, .5, -.30), r_wrist_swivel=np.radians(42.), lpole_c=(.65, .25, -.9), lh_ik=1., lh_handle=lock,
                 lh_grip_z=HURLEY_LEFT_GRIP + 2., lh_grip_roll=-24., fing_l_style=finger_style, fing_l=(curl,) * 5)
    clip.event("release", release / FPS).event("balance", balance / FPS).event("catch", catch / FPS).event("end", clip.duration)

    def check_balance(result):
        solved = result.sols[balance]
        result.metrics["solo_bas_up"] = round(abs(float(solved.targets["hurley_O"][2, 1])), 3)
        result.metrics["solo_wrist_deg"] = round(max(motion.wrist_bend(model, solved, side) for side in "rl"), 1)

    clip.post.append(check_balance)
    return fit_hands(model, solver, clip)


def build_scoop(model, solver, run):
    clip = motion.Clip(f"Scoop_Ground_{'Run' if run else 'Stand'}", 36, "scoop",
                       notes="Roll the bas underneath the ball and raise it into the left palm.")
    position, normal, direction = gait.CARRY_BALL
    lf = model.foot_target("l", 16.0, -10.0, yaw=6.0)
    rf = model.foot_target("r", -17.0, 13.0, yaw=-11.0)
    rest = model.hurley_carry(flex=8, abd=-33, elb=-8, tilt=18)
    handle = unit(np.array([.08, -.72, -.69]))
    face = unit(np.cross(np.array([1., 0, 0]), handle))
    bas_at_ground = np.array([-24., -73., 10.])
    for frame, drop, hinge, grip, palm in (
        (0, -3, 5, rest, (0, 0, 0)),
        (7, -21, 21, (bas_at_ground - 55 * handle, handle, face), (6, -8, -23)),
        (12, -31, 31, (bas_at_ground - 60 * handle, handle, face), (6, -16, -35)),
        (20, -18, 19, (np.array([-26., -39., 87.]), unit([.18, -.95, .18]), face), (1, -12, -7)),
        (30, -5, 6, rest, (0, 0, 0)),
        (36, 0, 0, rest, (0, 0, 0)),
    ):
        t = frame / FPS
        clip.key(t, pelvis=(0, 0, drop), spine=(hinge, 0, -7 if frame in (7, 12) else 0),
                 head=(-hinge * .45, 0, 0), lf=lf, rf=rf,
                 lh_ik=1.0, fing_l_style=1.0, fing_l=(.1 if frame < 20 else .72,) * 5)
        clip.hand("rh", t, *grip, space="world" if frame in (7, 12, 20) else "chest")
        clip.hand("lh", t, np.asarray(position) + palm, normal, direction, space="chest")
    clip.event("scoop", 12 / FPS).event("catch", 24 / FPS)
    clip.post.append(lambda result: result.metrics.update(
        scoop_bas_height_cm=round(float(result.sols[12].H[model.idx["hurley_bas_r"]][2]), 2)))
    return fit_hands(model, solver, clip)


def build_pickup_clips(model, solver, names):
    builders = {"Solo_Run": lambda: build_solo(model, solver),
                "Scoop_Ground_Stand": lambda: build_scoop(model, solver, False),
                "Scoop_Ground_Run": lambda: build_scoop(model, solver, True)}
    return [build() for name, build in builders.items() if not names or name in names]
