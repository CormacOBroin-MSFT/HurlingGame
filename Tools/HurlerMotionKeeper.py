"""Short original keeper stances and high/low reaches on the frozen Ashfield rig."""

import numpy as np

import HurlerMotionClip as motion
import HurlerMotionStance as stance
from HurlerMotionLib import FPS, unit
from HurlerMotionPickup import fit_hands


def save_clip(model, solver, side, high):
    name = f"Keeper_Save_{'High' if high else 'Low'}_{'L' if side > 0 else 'R'}"
    clip = motion.Clip(name, 39, "keeper", notes="Split stance, reach to parry, then return to the set position.")
    ready = model.hurley_carry(flex=28, abd=-36, elb=18, tilt=42, across=50)
    reach = np.array((14 if side > 0 else -38, -57, 127 if high else 64), float)
    handle = unit(np.array((side * .66, -.67, .38 if high else -.35)))
    face = unit(ready[2] - handle * float(ready[2] @ handle))
    for frame, shift, drop, lean, hit in (
        (0, 0, -9, 8, 0), (4, 7, -13, 9, .55), (11, 24, -10 if high else -23, 12, 1),
        (17, 26, -11 if high else -25, 16, .86), (28, 12, -15, 13, .27), (39, 0, -9, 8, 0),
    ):
        t = frame / FPS
        lf = model.foot_target("l", 22 + (19 * hit if side > 0 else 0), -6, yaw=12)
        rf = model.foot_target("r", -22 - (19 * hit if side < 0 else 0), 6, yaw=-12)
        clip.key(t, pelvis=(side * shift, 0, drop), pelvis_r=(lean, side * 4 * hit, 0),
                 spine=(lean, side * 15 * hit, -side * 11 * hit), head=(-8, -side * 7 * hit, side * 12 * hit),
                 lf=lf, rf=rf, lh_ik=.9, fing_l_style=2., fing_l=(hit,) * 5)
        if frame in (0, 39):
            clip.hand("rh", t, *ready, space="chest")
        else:
            target = reach + np.array((-side * (1 - hit) * 29, -7 * (1 - hit), (1 - hit) * (106 - reach[2])))
            clip.hand("rh", t, target, handle, face, space="world")
        clip.hand("lh", t, np.array((24 + side * 13 * hit, -24 - 11 * hit, 104 + (29 if high else -32) * hit)),
                  unit((.25, -.38, .89)), unit((.30, -.92, -.2)), space="world")
    clip.event("parry", 11 / FPS).event("recover", 28 / FPS)
    return fit_hands(model, solver, clip, elbow_limit=141.0)


def build_keeper_clips(model, solver, names):
    clips = []
    if not names or "Keeper_Set" in names:
        clips.append(stance.guard_idle_clip(model, solver, "Keeper_Set", False))
    for side in (-1, 1):
        for high in (False, True):
            name = f"Keeper_Save_{'High' if high else 'Low'}_{'L' if side > 0 else 'R'}"
            if not names or name in names:
                clips.append(save_clip(model, solver, side, high))
    return clips
