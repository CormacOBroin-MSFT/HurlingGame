"""Idle loops and the guard (jockey) set built on the gait engine."""

import math

import numpy as np

import HurlerMotionLib as lib
import HurlerMotionClip as mc
import HurlerMotionGait as gait
from HurlerMotionLib import FPS, unit

IDLE_N = 240
GUARD_IDLE_N = 120

GUARD_MOVE = dict(
    speed=325, N=30, duty=0.40, td_frac=0.36, step_w=15.0, toe_out=8.0, k_td=42.0, k_to=50.0, bob=0, dip_scale=0.8,
    pitch_keys=[(0, 4), (0.15, 0), (0.62, 0), (1.0, -32)],
    swing_keys=[(0.22, -6, 78), (0.50, 14, 84), (0.78, 26, 60)],
    swing_pitch=[(0.35, -20), (0.7, -6)], swing_toe=[(0.3, 12), (0.6, 4)],
    sw_bump=1.0, sway=1.6, roll=2.0, yaw=3.0, chest=3.0, lean=15.0, head_pitch=-6.0, head_follow=0.3,
    clear=2.2,
)


def idle_clip(model, solver, name, carry):
    N = IDLE_N
    f = np.arange(N + 1)
    w = 2 * math.pi * f / N
    shift = 1.5 * np.sin(w + 0.4) + 0.4 * np.sin(2 * w + 1.3)
    breath = np.sin(w - 0.6)
    pel = np.stack([shift, np.zeros_like(w), -0.8 + 0.22 * breath - 0.25 * np.abs(shift)], axis=1)
    pel_r = np.stack([2.0 + 0.3 * breath, -0.7 * shift, 1.2 * np.sin(w + 2.0)], axis=1)
    spine = np.stack([2.5 + 0.7 * breath, 0.45 * shift, -1.0 * np.sin(w + 2.0) + 1.0 * np.sin(2 * w)], axis=1)
    head = np.stack([1.0 + 1.0 * np.sin(2 * w + 0.5), 0.5 * np.sin(w + 0.3), 2.5 * np.sin(w + 1.0) + 1.5 * np.sin(2 * w + 2.0)],
                    axis=1)
    lf = np.tile(model.foot_target("l", 14.5, 0.0, yaw=8.0), (N + 1, 1))
    rf = np.tile(model.foot_target("r", -14.5, -3.0, yaw=-8.0), (N + 1, 1))
    clip = mc.Clip(name, N, "locomotion", loop=True, speed=0.0, carry=carry,
                   notes="Standing breathing and weight-shift loop; both feet stay planted (about 4 s).")
    clip.meta["check_static_feet"] = True
    clip.base(pelvis=pel, pelvis_r=pel_r, spine=spine, head=head, lf=lf, rf=rf)
    hp, h1, h2 = [], [], []
    for i in f:
        p, a, b = model.hurley_carry(flex=6 + 1.2 * math.sin(w[i] + 0.5), abd=-33, elb=-8 + 1.5 * math.sin(w[i] + 1.0), tilt=18)
        hp.append(p)
        h1.append(a)
        h2.append(b)
    clip.hand_frames("rh", np.array(hp), np.array(h1), np.array(h2), "chest")
    if carry:
        gait.carry_left(clip, N)
    else:
        larm = np.stack([2 + 1.2 * np.sin(w + 0.5), -27 + 1.0 * np.sin(w), np.zeros_like(w), -24 + 2.0 * np.sin(w + 1.0)], axis=1)
        clip.base(larm=larm)
    return clip


def guard_arms(clip, model, ph, frames, carry):
    N = clip.n
    w = 2 * math.pi * ph
    hp, h1, h2 = [], [], []
    for i in frames:
        p, a, b = model.hurley_carry(flex=28 + 1.5 * math.sin(2 * w[i]), abd=-36, elb=18 + 1.5 * math.sin(2 * w[i] + 1), tilt=42, across=50)
        hp.append(p)
        h1.append(a)
        h2.append(b)
    clip.hand_frames("rh", np.array(hp), np.array(h1), np.array(h2), "chest")
    if carry:
        gait.carry_left(clip, N, pos=np.array([7.0, -23.0, 122.0]))
    else:
        larm = np.stack([42 + 3 * np.sin(2 * w + 0.5), np.full(N + 1, -8.0) + 2 * np.sin(2 * w), np.zeros(N + 1), np.full(N + 1, -12.0)], axis=1)
        clip.base(larm=larm)


def guard_idle_clip(model, solver, name, carry):
    N = GUARD_IDLE_N
    f = np.arange(N + 1)
    w = 2 * math.pi * f / N
    shift = 1.8 * np.sin(w + 0.3)
    bounce = np.sin(2 * w)
    pel = np.stack([shift, np.zeros_like(w), -11.0 + 0.6 * bounce], axis=1)
    pel_r = np.stack([12.0 + 0.8 * bounce, -0.8 * shift, 1.5 * np.sin(w + 1.0)], axis=1)
    spine = np.stack([7.0 + 0.8 * bounce, 0.5 * shift, 5.0 + 1.5 * np.sin(w)], axis=1)
    head = np.stack([-8.0 + 0.8 * np.sin(2 * w + 1.0), 0.5 * np.sin(w), -4.0 + 1.5 * np.sin(w + 2.0)], axis=1)
    lf = np.tile(model.foot_target("l", 22.0, 2.0, yaw=10.0, pivot="ball", pitch=-4.0, toe=4.0), (N + 1, 1))
    rf = np.tile(model.foot_target("r", -22.0, -10.0, yaw=-10.0, pivot="ball", pitch=-4.0, toe=4.0), (N + 1, 1))
    clip = mc.Clip(name, N, "guard", loop=True, speed=0.0, carry=carry,
                   notes="Low balanced defensive stance with a small weight-shift bounce; both feet stay planted.")
    clip.meta["check_static_feet"] = True
    clip.base(pelvis=pel, pelvis_r=pel_r, spine=spine, head=head, lf=lf, rf=rf)
    guard_arms(clip, model, f / N, f, carry)
    return clip


def guard_move_clip(model, solver, name, direction, carry=False):
    spec = dict(GUARD_MOVE)
    spec["dir"] = direction
    if direction[0] != 0:          # sideways: feet are staggered front/back instead of left/right
        spec.update(speed=325, duty=0.36, off=(5.0, -7.0), td_frac=0.34, k_td=48.0, k_to=56.0, toe_out=6.0,
                    pitch_keys=[(0, 0), (0.5, 0), (1.0, -14)], tuck=0,
                    polar_keys=[(0.25, -40, 72), (0.5, -8, 60), (0.75, 24, 72)],
                    swing_pitch=[(0.5, -4)], swing_toe=[(0.5, 3)], sw_bump=1.0, sway=1.2, roll=1.5, yaw=2.0, chest=2.0)
        if direction[0] < 0:
            spec["off"] = (7.0, -5.0)
    elif direction[1] > 0:         # backwards: the forward shuffle played in reverse
        spec["dir"] = (0.0, -1.0)
        clip = gait.gait_clip(model, solver, name, spec, carry, family="guard", arms=guard_arms)
        stance_frames = int(round(spec["duty"] * spec["N"]))
        gait.time_reverse(clip, stance_frames)
        clip.events = {"FootPlant_L": 0.0, "FootPlant_R": clip.n / FPS / 2,
                       "FootLift_L": stance_frames / FPS, "FootLift_R": clip.n / FPS / 2 + stance_frames / FPS}
        return clip
    else:
        spec.update(tuck=-1)
    clip = gait.gait_clip(model, solver, name, spec, carry, family="guard", arms=guard_arms)
    return clip


def build_stance_clips(model, solver, names=None):
    out = []
    plan = [("Idle_Free", lambda n: idle_clip(model, solver, n, False)),
            ("Idle_Carry", lambda n: idle_clip(model, solver, n, True)),
            ("Guard_Idle", lambda n: guard_idle_clip(model, solver, n, False)),
            ("Guard_Idle_Carry", lambda n: guard_idle_clip(model, solver, n, True)),
            ("Guard_Fwd", lambda n: guard_move_clip(model, solver, n, (0.0, -1.0))),
            ("Guard_Back", lambda n: guard_move_clip(model, solver, n, (0.0, 1.0))),
            ("Guard_Left", lambda n: guard_move_clip(model, solver, n, (1.0, 0.0))),
            ("Guard_Right", lambda n: guard_move_clip(model, solver, n, (-1.0, 0.0)))]
    for name, make in plan:
        if names and name not in names:
            continue
        out.append(make(name))
    return out
