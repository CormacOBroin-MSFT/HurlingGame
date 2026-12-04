"""Pose library for crowd members. Each pose configures a ``BuildCrowdPose.Pose`` in character axes and returns how the
finished figure is placed: ``seated`` (origin at the seat contact, hips on the seat surface) or ``standing`` (feet on z = 0).

Offsets scale with stature (k = height / 180) so adults, teenagers and children share the definitions. The seat model: seat
surface at ``seat_height`` above the floor, feet flat on the floor when the legs can reach it (children dangle).
"""

import math

import numpy as np
from mathutils import Vector

from BuildCrowdCommon import SIDES

SOLE = 2.4


def D(x, y, z):
    return Vector((x, y, z)).normalized()


def sx(side):
    return 1.0 if side == "l" else -1.0


def seated_legs(P, rest_ankle_z, k, seat_height, hip_above_seat, knees_out=0.10, foot_forward=0.94, feet_out=0.0):
    """Thighs forward, shins down, feet on the floor if reachable (else the legs hang)."""
    for side in SIDES:
        thigh, calf, foot = f"thigh_{side}", f"calf_{side}", f"foot_{side}"
        upper = (P.rest[thigh]["tail"] - P.rest[thigh]["head"]).length
        lower = (P.rest[calf]["tail"] - P.rest[calf]["head"]).length
        drop = seat_height + hip_above_seat - (rest_ankle_z + SOLE)
        forward = upper * foot_forward
        if math.hypot(forward, drop) < 0.97 * (upper + lower) and drop > 0:
            P.reach((thigh, calf), lambda p, s=side: p.pos(f"thigh_{s}") + Vector((sx(s) * (3.5 * k + feet_out), -forward, -drop)),
                    Vector((sx(side) * knees_out, -1.0, 0.0)))
        else:
            P.aim(thigh, D(sx(side) * knees_out, -1.0, 0.02))
            P.aim(calf, D(sx(side) * 0.02, -0.10, -1.0))
        P.aim_rest(foot)


def relaxed_hand(P, side, curl=(16, 22, 14), thumb=(6, 0)):
    P.fingers(side, curl, thumb)


def spine(P, lean, side=0.0, twist=0.0, head_pitch=0.0, head_yaw=0.0, head_roll=0.0):
    """lean: total forward bend in degrees, distributed over the spine; head compensates by head_pitch."""
    P.rot("spine_01", x=lean * 0.30, y=side * 0.3, z=twist * 0.3)
    P.rot("spine_02", x=lean * 0.40, y=side * 0.4, z=twist * 0.3)
    P.rot("spine_03", x=lean * 0.30, y=side * 0.3, z=twist * 0.4)
    P.rot("neck", x=-lean * 0.35 + head_pitch * 0.4, z=head_yaw * 0.5, y=head_roll * 0.4)
    P.rot("head", x=-lean * 0.25 + head_pitch * 0.6, z=head_yaw * 0.5, y=head_roll * 0.6)


# --- seated -----------------------------------------------------------------------------------------------------------
def seated_relaxed(P, k, rest, seat_height=45.0, hip_above=9.0, **kw):
    seated_legs(P, rest["ankle_z"], k, seat_height, hip_above)
    spine(P, 7, head_yaw=kw.get("yaw", 0.0), head_pitch=kw.get("pitch", 0.0), head_roll=kw.get("roll", 0.0))
    for s in SIDES:
        P.reach(s, lambda p, s=s: p.pos(f"thigh_{s}") + Vector((sx(s) * 3.5 * k, -23 * k, 12.8 * k)), Vector((sx(s) * 1.0, 0.9, 0.0)))
        P.palm(s, D(0, 0, -1))
        relaxed_hand(P, s)
    return "seated"


def seated_lean(P, k, rest, seat_height=45.0, hip_above=9.0, **kw):
    seated_legs(P, rest["ankle_z"], k, seat_height, hip_above, knees_out=0.14)
    spine(P, 26, head_pitch=-14, head_yaw=kw.get("yaw", 0.0))
    for s in SIDES:
        P.reach(s, lambda p, s=s: p.pos(f"thigh_{s}") + Vector((sx(s) * -2 * k, -33 * k, 11 * k)), Vector((sx(s) * 1.0, 0.4, -0.2)))
        P.palm(s, D(-sx(s), 0, -0.4))
        relaxed_hand(P, s, (28, 34, 24), (14, 0))
    return "seated"


def seated_crossed(P, k, rest, seat_height=45.0, hip_above=9.0, **kw):
    seated_legs(P, rest["ankle_z"], k, seat_height, hip_above, knees_out=0.04, feet_out=-1.0)
    spine(P, 3, head_yaw=kw.get("yaw", 0.0), head_pitch=kw.get("pitch", 0.0))
    front = lambda p: p.pos("spine_03", "head")[1] - 14.5 * k
    for s, (dx, dz) in (("l", (-14.0, -11.0)), ("r", (13.0, -8.5))):
        P.reach(s, lambda p, dx=dx, dz=dz: Vector((dx * k, front(p) - 3.5 * k + (0 if dz == -11.0 else -2.5 * k),
                                                     p.pos("spine_03", "head")[2] + dz * k)), Vector((sx(s) * 0.5, -0.4, -1.0)))
        P.palm(s, D(0, 0.5, 0.5))
        relaxed_hand(P, s, (30, 38, 26), (10, 0))
    return "seated"


def seated_clap(P, k, rest, seat_height=45.0, hip_above=9.0, phase=0.0, **kw):
    seated_legs(P, rest["ankle_z"], k, seat_height, hip_above, knees_out=0.08)
    spine(P, 5, head_pitch=3, head_yaw=kw.get("yaw", 0.0))
    gap = 3.0 + 6.0 * phase
    for s in SIDES:
        P.reach(s, lambda p, s=s: Vector((sx(s) * gap * k, p.pos("spine_03", "head")[1] - 21 * k, p.pos("spine_03", "head")[2] - 9 * k)),
                Vector((sx(s) * 1.0, 0.3, -0.8)))
        P.aim(f"hand_{s}", D(sx(s) * -0.04, -0.85, 0.52))
        P.palm_hand(s, D(-sx(s), 0, 0))
        relaxed_hand(P, s, (3, 5, 3), (2, 0))
    return "seated"


def seated_cheer(P, k, rest, seat_height=45.0, hip_above=9.0, **kw):
    seated_legs(P, rest["ankle_z"], k, seat_height, hip_above, knees_out=0.12)
    spine(P, -4, head_pitch=6)
    for s in SIDES:
        P.rot(f"clavicle_{s}", y=-sx(s) * 12)
        P.aim(f"upperarm_{s}", D(sx(s) * 0.45, -0.20, 0.87))
        P.aim(f"lowerarm_{s}", D(sx(s) * 0.30, -0.25, 0.92))
        P.fingers(s, (70, 84, 58), (28, 0))
    return "seated"


# --- standing ---------------------------------------------------------------------------------------------------------
def stand_legs(P, narrow=4.0, step=0.0):
    P.rot("thigh_l", y=narrow)
    P.rot("thigh_r", y=-narrow)
    P.aim_rest("foot_l")
    P.aim_rest("foot_r")


def stand_arms_up(P, k, rest, **kw):
    stand_legs(P)
    spine(P, -5, head_pitch=8, head_yaw=kw.get("yaw", 0.0))
    for s in SIDES:
        P.rot(f"clavicle_{s}", y=-sx(s) * 16)
        P.aim(f"upperarm_{s}", D(sx(s) * 0.42, -0.14, 0.89))
        P.aim(f"lowerarm_{s}", D(sx(s) * 0.34, -0.22, 0.91))
        P.fingers(s, (72, 86, 60), (28, 0))
    return "standing"


def stand_fist_pump(P, k, rest, **kw):
    stand_legs(P, 3.0)
    spine(P, 2, head_pitch=4, head_yaw=kw.get("yaw", 0.0))
    P.rot("clavicle_r", y=10)
    P.aim("upperarm_r", D(-0.45, -0.42, 0.78))
    P.aim("lowerarm_r", D(-0.30, -0.45, 0.84))
    P.fingers("r", (76, 90, 64), (30, 0))
    P.aim("upperarm_l", D(0.30, -0.05, -0.95))
    P.aim("lowerarm_l", D(0.10, -0.55, -0.80))
    P.palm("l", D(-1, 0, 0))
    relaxed_hand(P, "l")
    return "standing"


def stand_relaxed(P, k, rest, **kw):
    stand_legs(P, 2.0)
    spine(P, 3, head_yaw=kw.get("yaw", 0.0), head_pitch=kw.get("pitch", 0.0))
    for s in SIDES:
        P.aim(f"upperarm_{s}", D(sx(s) * 0.16, 0.0, -1.0))
        P.aim(f"lowerarm_{s}", D(sx(s) * 0.08, -0.45, -0.88))
        P.palm(s, D(-sx(s), 0, 0))
        relaxed_hand(P, s)
    return "standing"


def stand_clap(P, k, rest, **kw):
    stand_legs(P, 3.0)
    spine(P, 6, head_pitch=2)
    for s in SIDES:
        P.reach(s, lambda p, s=s: Vector((sx(s) * 3.0 * k, p.pos("spine_03", "head")[1] - 21 * k, p.pos("spine_03", "head")[2] - 9 * k)),
                Vector((sx(s) * 1.0, 0.3, -0.8)))
        P.aim(f"hand_{s}", D(sx(s) * -0.04, -0.85, 0.52))
        P.palm_hand(s, D(-sx(s), 0, 0))
        relaxed_hand(P, s, (3, 5, 3), (2, 0))
    return "standing"


POSES = {
    "seated_relaxed": seated_relaxed, "seated_lean": seated_lean, "seated_crossed": seated_crossed, "seated_clap": seated_clap,
    "seated_cheer": seated_cheer, "stand_arms_up": stand_arms_up, "stand_fist_pump": stand_fist_pump,
    "stand_relaxed": stand_relaxed, "stand_clap": stand_clap,
}


def rest_info(pose):
    foot = pose.rest["foot_l"]["head"]
    return {"ankle_z": float(foot[2])}


def configure(pose, name, height, hip_above=None, seat_height=45.0, **kw):
    """Reset ``pose`` and apply the named pose. Returns the placement mode."""
    pose.ops = {}
    pose.final = {}
    k = height / 180.0
    fn = POSES[name]
    extra = {"hip_above": hip_above if hip_above is not None else 0.05 * height, "seat_height": seat_height} if name.startswith("seated") else {}
    return fn(pose, k, rest_info(pose), **extra, **kw)
