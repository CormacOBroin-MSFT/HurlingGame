"""Original single-cycle solo and lift poses for the Ashfield hurler."""

import numpy as np

import HurlerMotionClip as motion
import HurlerMotionGait as gait
from HurlerMotionLib import FPS, unit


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
    base = gait.gait_clip(model, solver, "solo_base", gait.GAITS["Run"], True)
    clip = motion.Clip("Solo_Run", 33, "solo", carry=True, notes="Open the left hand, tap the sliotar with the bas, then regather.")
    clip.base(**{key: values[:clip.n + 1] for key, values in base.arrays.items()})
    position, normal, direction = gait.CARRY_BALL
    position = np.array(position)
    for frame, flex, tilt, hand, fingers, hinge in (
        (0, 6, 18, (0, 0, 0), .8, 0),
        (4, 8, 30, (0, -8, -8), .15, -3),
        (8, 20, -8, (-5, -12, -20), .02, -10),
        (16, 11, -23, (1, -8, 5), .09, -3),
        (29, 6, 18, (0, 0, 6), .65, 0),
        (33, 6, 18, (0, 0, 0), .8, 0),
    ):
        t = frame / FPS
        clip.hand("rh", t, *model.hurley_carry(flex=flex, abd=-32, elb=-8, tilt=tilt), space="chest")
        clip.hand("lh", t, position + hand, normal, direction, space="chest")
        clip.key(t, lh_ik=1.0, fing_l_style=1.0, fing_l=(fingers,) * 5)
        clip.add(t, head=(hinge, 0, 0))
    clip.event("release", 2 / FPS).event("tap", 8 / FPS).event("catch", 31 / FPS)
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
