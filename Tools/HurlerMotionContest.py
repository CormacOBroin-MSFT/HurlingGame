"""Short original poke and shoulder actions; game code retains control of contact and impulses."""

import numpy as np

import HurlerMotionClip as motion
import HurlerMotionGait as gait
from HurlerMotionLib import FPS, unit
from HurlerMotionPickup import fit_hands


def action(model, solver, name, reach):
    poke = name == "Poke_Tackle"
    clip = motion.Clip(name, 37, "contest")
    ready = model.hurley_carry(flex=26, abd=-32, elb=17, tilt=38, across=35)
    hook = unit(np.array((.06, -.98, -.13))) if poke else unit(np.array((.85, -.41, .32)))
    face = unit(ready[2] - hook * float(ready[2] @ hook))
    for frame, amount in ((0, 0), (4, .45), (8, 1), (12, .91), (22, .45), (37, 0)):
        t = frame / FPS
        lf = model.foot_target("l", 20, -8 - 13 * amount, yaw=12)
        rf = model.foot_target("r", -19, 10, yaw=-12)
        clip.key(t, pelvis=(0 if poke else -11 * amount * reach, -10 * amount, -6 - 12 * amount),
                 pelvis_r=(7 + 4 * amount, 0, 0), spine=(7 + 13 * amount, -8 * amount if not poke else 0, 6 * amount),
                 head=(-5 - 4 * amount, 0, -6 * amount), lf=lf, rf=rf,
                 lh_ik=.7, fing_l_style=2., fing_l=(1.,) * 5)
        if frame in (0, 37):
            clip.hand("rh", t, *ready, space="chest")
        else:
            grip = np.array((-29, -36 - 29 * amount if poke else -42, 105 - 28 * amount if poke else 100))
            clip.hand("rh", t, grip, hook, face, space="world")
        at, normal, direction = gait.CARRY_BALL
        clip.hand("lh", t, np.asarray(at) + np.array((0, -13 * amount, 13 * amount)), normal, direction)
    clip.event("contact", 8 / FPS)
    return fit_hands(model, solver, clip, elbow_limit=141.0)


def build_contest_clips(model, solver, names):
    return [action(model, solver, name, amount) for name, amount in
            (("Poke_Tackle", 0), ("Shoulder_Charge", 1), ("Nudge", .55)) if not names or name in names]
