"""Extreme-pose library for deformation QA of the Ashfield hurler (Blender, centimetres, character faces -Y, left = +X).

A pose is an ordered list of operations applied parent-first about each bone's *current* head, so poses are written as
intent ("aim the forearm up") rather than bone-local angles:

    ("aim", bone, (dx, dy, dz))     shortest-arc swing so the bone points along the world direction
    ("rot", bone, (ax, ay, az), deg)  rotation about a world axis
    ("twist", bone, deg)            roll about the bone's own long axis
"""

import math

import bpy
from mathutils import Matrix, Quaternion, Vector


def _bone_dir(pb):
    return (pb.tail - pb.head).normalized()


def reset(rig):
    for pb in rig.pose.bones:
        pb.rotation_mode = "QUATERNION"
        pb.rotation_quaternion = (1, 0, 0, 0)
        pb.location = (0, 0, 0)
        pb.scale = (1, 1, 1)
    bpy.context.view_layer.update()


def _apply_matrix(pb, matrix):
    pb.matrix = matrix
    bpy.context.view_layer.update()


def aim(rig, bone, direction):
    pb = rig.pose.bones[bone]
    current = _bone_dir(pb)
    target = Vector(direction).normalized()
    q = current.rotation_difference(target)
    head = pb.head.copy()
    m = pb.matrix.copy()
    _apply_matrix(pb, Matrix.Translation(head) @ q.to_matrix().to_4x4() @ Matrix.Translation(-head) @ m)


def rot(rig, bone, axis, degrees):
    pb = rig.pose.bones[bone]
    head = pb.head.copy()
    m = pb.matrix.copy()
    r = Matrix.Rotation(math.radians(degrees), 4, Vector(axis).normalized())
    _apply_matrix(pb, Matrix.Translation(head) @ r @ Matrix.Translation(-head) @ m)


def twist(rig, bone, degrees):
    pb = rig.pose.bones[bone]
    rot(rig, bone, _bone_dir(pb), degrees)


def _rest_dir(rig, bone):
    b = rig.data.bones[bone]
    return (b.tail_local - b.head_local).normalized()


def _mirror(d):
    return (-d[0], d[1], d[2])


def build_poses(rig):
    """Return {name: [ops]} using rest directions read from the rig (never hard-coded limb lengths)."""
    up_l, fo_l = _rest_dir(rig, "upperarm_l"), _rest_dir(rig, "lowerarm_l")
    poses = {}

    def both(op, bone, *rest):
        return [(op, f"{bone}_l", *rest[0]), (op, f"{bone}_r", *rest[1])] if False else None

    poses["rest"] = []
    poses["arms_overhead"] = [
        ("aim", "upperarm_l", (0.10, -0.05, 1)), ("aim", "upperarm_r", (-0.10, -0.05, 1)),
        ("aim", "lowerarm_l", (0.04, -0.04, 1)), ("aim", "lowerarm_r", (-0.04, -0.04, 1)),
    ]
    poses["arms_across_chest"] = [
        ("aim", "upperarm_l", (0.20, -0.55, -0.80)), ("aim", "upperarm_r", (-0.20, -0.55, -0.80)),
        ("aim", "lowerarm_l", (-0.95, -0.30, 0.18)), ("aim", "lowerarm_r", (0.95, -0.30, -0.02)),
    ]
    poses["elbows_bent"] = [
        ("aim", "upperarm_l", (0.25, -0.25, -0.93)), ("aim", "upperarm_r", (-0.25, -0.25, -0.93)),
        ("aim", "lowerarm_l", (-0.05, -0.55, 0.83)), ("aim", "lowerarm_r", (0.05, -0.55, 0.83)),
    ]
    poses["arms_forward_reach"] = [
        ("aim", "upperarm_l", (0.12, -1, 0.0)), ("aim", "upperarm_r", (-0.12, -1, 0.0)),
        ("aim", "lowerarm_l", (0.05, -1, 0.0)), ("aim", "lowerarm_r", (-0.05, -1, 0.0)),
    ]
    poses["arms_back"] = [
        ("aim", "upperarm_l", (0.15, 0.75, -0.65)), ("aim", "upperarm_r", (-0.15, 0.75, -0.65)),
        ("aim", "lowerarm_l", (0.1, 0.8, -0.6)), ("aim", "lowerarm_r", (-0.1, 0.8, -0.6)),
    ]
    poses["deep_lunge"] = [
        ("aim", "thigh_l", (0.05, -0.85, -0.52)), ("aim", "calf_l", (0.0, 0.15, -1.0)), ("aim", "foot_l", (0.0, -1.0, -0.05)),
        ("aim", "thigh_r", (-0.08, 0.80, -0.60)), ("aim", "calf_r", (-0.05, 0.95, -0.25)), ("aim", "foot_r", (0.0, 0.30, -1.0)),
        ("rot", "spine_01", (1, 0, 0), 14),
    ]
    poses["deep_squat"] = [
        ("aim", "thigh_l", (0.22, -0.95, -0.15)), ("aim", "calf_l", (0.18, 0.42, -0.89)), ("aim", "foot_l", (0.1, -1.0, -0.05)),
        ("aim", "thigh_r", (-0.22, -0.95, -0.15)), ("aim", "calf_r", (-0.18, 0.42, -0.89)), ("aim", "foot_r", (-0.1, -1.0, -0.05)),
        ("rot", "spine_01", (1, 0, 0), 22), ("rot", "spine_02", (1, 0, 0), 12),
    ]
    poses["spine_twist_45"] = [
        ("rot", "spine_01", (0, 0, 1), 12), ("rot", "spine_02", (0, 0, 1), 16), ("rot", "spine_03", (0, 0, 1), 17),
        ("aim", "upperarm_l", (0.35, -0.50, -0.80)), ("aim", "upperarm_r", (-0.35, -0.50, -0.80)),
    ]
    poses["spine_bend_50"] = [
        ("rot", "spine_01", (1, 0, 0), 14), ("rot", "spine_02", (1, 0, 0), 20), ("rot", "spine_03", (1, 0, 0), 16),
        ("aim", "upperarm_l", (0.15, -0.35, -0.92)), ("aim", "upperarm_r", (-0.15, -0.35, -0.92)),
    ]
    poses["spine_bend_side"] = [
        ("rot", "spine_01", (0, 1, 0), -8), ("rot", "spine_02", (0, 1, 0), -12), ("rot", "spine_03", (0, 1, 0), -10),
        ("aim", "upperarm_l", (0.80, -0.05, 0.55)),
    ]
    poses["neck_turn_70"] = [("rot", "neck", (0, 0, 1), 28), ("rot", "head", (0, 0, 1), 42)]
    poses["neck_look_up_down"] = [("rot", "neck", (1, 0, 0), -18), ("rot", "head", (1, 0, 0), -22)]
    poses["wrist_rotated"] = [
        ("aim", "upperarm_l", (0.25, -0.60, -0.76)), ("aim", "lowerarm_l", (0.15, -0.95, 0.25)),
        ("twist", "hand_l", 85), ("rot", "hand_l", (1, 0, 0), 25),
        ("aim", "upperarm_r", (-0.25, -0.60, -0.76)), ("aim", "lowerarm_r", (-0.15, -0.95, 0.25)),
        ("twist", "hand_r", -85), ("rot", "hand_r", (1, 0, 0), -25),
    ]
    poses["leg_raised_high"] = [
        ("aim", "thigh_r", (-0.10, -0.92, 0.40)), ("aim", "calf_r", (-0.05, -0.55, -0.83)), ("aim", "foot_r", (0.0, -0.95, -0.25)),
        ("rot", "spine_01", (1, 0, 0), -6),
    ]
    poses["leg_side_split"] = [
        ("aim", "thigh_l", (0.90, 0.0, -0.43)), ("aim", "thigh_r", (-0.55, 0.0, -0.83)),
    ]
    poses["running_stride"] = [
        ("aim", "thigh_l", (0.05, -0.62, -0.78)), ("aim", "calf_l", (0.0, 0.30, -0.95)), ("aim", "foot_l", (0.0, -1.0, -0.10)),
        ("aim", "thigh_r", (-0.06, 0.52, -0.85)), ("aim", "calf_r", (-0.05, 0.90, -0.43)), ("aim", "foot_r", (0.0, 0.35, -0.94)),
        ("aim", "upperarm_l", (0.10, 0.55, -0.83)), ("aim", "lowerarm_l", (0.0, -0.75, -0.66)),
        ("aim", "upperarm_r", (-0.10, -0.60, -0.80)), ("aim", "lowerarm_r", (0.0, -0.30, 0.95)),
        ("rot", "spine_01", (1, 0, 0), 6), ("rot", "spine_02", (0, 0, 1), 8),
    ]
    poses["run_hurley_low"] = [
        # the reference broadcast cue: hurley carried low in the right hand, the left arm pumping, mid-stride, slight lean
        ("rot", "spine_01", (1, 0, 0), 7), ("rot", "spine_02", (1, 0, 0), 4), ("rot", "spine_02", (0, 0, 1), 6),
        ("aim", "thigh_l", (0.06, -0.60, -0.80)), ("aim", "calf_l", (0.0, 0.25, -0.97)), ("aim", "foot_l", (0.0, -1.0, -0.12)),
        ("aim", "thigh_r", (-0.05, 0.50, -0.86)), ("aim", "calf_r", (-0.04, 0.92, -0.38)), ("aim", "foot_r", (0.0, 0.40, -0.92)),
        ("aim", "upperarm_r", (-0.16, -0.30, -0.94)), ("aim", "lowerarm_r", (-0.10, -0.80, -0.59)),
        ("aim", "upperarm_l", (0.14, 0.52, -0.84)), ("aim", "lowerarm_l", (0.06, -0.93, -0.35)),
    ]
    poses["hurley_swing"] = [
        ("rot", "spine_01", (0, 0, 1), -10), ("rot", "spine_02", (0, 0, 1), -18), ("rot", "spine_03", (0, 0, 1), -12),
        ("aim", "upperarm_r", (-0.50, -0.20, 0.84)), ("aim", "lowerarm_r", (-0.35, -0.30, 0.89)),
        ("aim", "upperarm_l", (0.15, -0.65, 0.74)), ("aim", "lowerarm_l", (-0.30, -0.55, 0.78)),
        ("aim", "thigh_l", (0.10, -0.45, -0.89)), ("aim", "thigh_r", (-0.12, 0.35, -0.93)),
    ]
    poses["shrug_reach_across"] = [
        ("rot", "clavicle_l", (0, 1, 0), 18), ("rot", "clavicle_r", (0, 1, 0), -18),
        ("aim", "upperarm_l", (-0.55, -0.80, 0.0)), ("aim", "lowerarm_l", (-0.7, -0.7, 0.0)),
    ]
    poses["catch_one_hand_up"] = [
        ("aim", "upperarm_l", (0.50, -0.15, 0.85)), ("aim", "lowerarm_l", (0.25, -0.30, 0.92)),
        ("rot", "spine_02", (0, 1, 0), 6), ("twist", "hand_l", 40),
    ]
    return poses


ORDER = ("hierarchy",)


def _depth(bone):
    d = 0
    while bone.parent:
        bone = bone.parent
        d += 1
    return d


def apply_pose(rig, name):
    reset(rig)
    if not name or name == "rest":
        return
    poses = build_poses(rig)
    if name not in poses:
        raise KeyError(f"Unknown pose {name}; choose from {sorted(poses)}")
    # parent-first so aims are relative to already-posed parents
    ops = sorted(poses[name], key=lambda op: _depth(rig.data.bones[op[1]]))
    for op in ops:
        kind, bone = op[0], op[1]
        if kind == "aim":
            aim(rig, bone, op[2])
        elif kind == "rot":
            rot(rig, bone, op[2], op[3])
        elif kind == "twist":
            twist(rig, bone, op[2])


ALL_QA_POSES = (
    "arms_overhead", "arms_across_chest", "elbows_bent", "arms_forward_reach", "deep_lunge", "deep_squat",
    "spine_twist_45", "spine_bend_50", "neck_turn_70", "wrist_rotated", "leg_raised_high", "running_stride",
    "run_hurley_low", "hurley_swing", "leg_side_split", "arms_back", "spine_bend_side", "shrug_reach_across",
    "catch_one_hand_up",
)
