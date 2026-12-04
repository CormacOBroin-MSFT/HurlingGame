"""Forward-kinematics pose solver for the crowd skeleton, working in character axes (Blender: +X left, -Y forward, +Z up).

Every bone carries a world-axis rotation ``Rw`` applied about its joint after the parent chain has moved it, so poses read
naturally: "aim the upper arm up and out", "bend the spine forward 12 degrees", "curl the fingers". The accumulated delta
``D`` of a bone is its final orientation relative to rest. Two-bone IK (``reach``) places a wrist or ankle on a target.

    pose = Pose(body); pose.aim("thigh_l", (0.1, -1, 0.1)); pose.reach("l", target, pole); pose.apply()
"""

import math

import bpy
from mathutils import Matrix, Vector

from BuildCrowdCommon import FINGERS, SIDES, bone_table


def solve_order():
    """Parent before child, with the legs first so arm targets can refer to leg joints."""
    parents = {name: parent for name, parent, _, _ in bone_table()}
    names = [n for n, _, _, _ in bone_table()]
    legs = [n for n in names if n.startswith(("thigh", "calf", "foot", "ball"))]
    pending = ["pelvis"] + legs + [n for n in names if n != "pelvis" and n not in legs]
    order, seen = [], {"root"}
    while pending:
        before = len(pending)
        for name in list(pending):
            if parents[name] in seen:
                order.append(name)
                seen.add(name)
                pending.remove(name)
        if len(pending) == before:
            raise RuntimeError("Bone hierarchy has a cycle")
    return order, parents


ORDER, PARENT = solve_order()


def unit(v):
    v = Vector(v)
    return v.normalized() if v.length > 1e-9 else Vector((0, 0, 1))


def arc(a, b):
    """Shortest-arc rotation matrix taking unit vector a to unit vector b."""
    a, b = unit(a), unit(b)
    dot = max(-1.0, min(1.0, a.dot(b)))
    if dot > 0.999999:
        return Matrix.Identity(3)
    if dot < -0.999999:
        axis = a.cross(Vector((1, 0, 0)))
        if axis.length < 1e-6:
            axis = a.cross(Vector((0, 1, 0)))
        return Matrix.Rotation(math.pi, 3, axis.normalized())
    return a.rotation_difference(b).to_matrix()


def axis_angle(axis, degrees):
    return Matrix.Rotation(math.radians(degrees), 3, unit(axis))


def signed_angle(a, b, axis):
    """Angle in radians from a to b about *axis* (both projected onto the plane perpendicular to it)."""
    a = a - axis * a.dot(axis)
    b = b - axis * b.dot(axis)
    if a.length < 1e-6 or b.length < 1e-6:
        return 0.0
    a.normalize()
    b.normalize()
    return math.atan2(axis.dot(a.cross(b)), a.dot(b))


class Pose:
    def __init__(self, body):
        self.body = body
        self.rig = body.rig
        self.rest = {}
        for bone in body.rig.data.bones:
            self.rest[bone.name] = {"head": Vector(bone.head_local), "tail": Vector(bone.tail_local),
                                    "R": bone.matrix_local.to_3x3().copy(), "M": bone.matrix_local.copy()}
        self.hand = {side: body.hand_frame(side) for side in SIDES}
        self.ops = {}
        self.final = {}
        self.solving = False

    # --- spec ---------------------------------------------------------------------------------------------------------
    def op(self, bone):
        self.final = {}
        return self.ops.setdefault(bone, {})

    def aim(self, bone, direction):
        self.op(bone)["aim"] = unit(direction)

    def aim_rest(self, bone):
        self.op(bone)["aim_rest"] = True

    def rot(self, bone, x=0.0, y=0.0, z=0.0):
        """World-axis Euler rotation in degrees about the joint, applied after any aim."""
        old = self.op(bone).get("rot", (0.0, 0.0, 0.0))
        self.op(bone)["rot"] = (old[0] + x, old[1] + y, old[2] + z)

    def twist(self, bone, degrees):
        self.op(bone)["twist"] = self.op(bone).get("twist", 0.0) + degrees

    def reach(self, pair, target, pole):
        """Two-bone IK: pair is 'l'/'r' for an arm or ('thigh_l', 'calf_l') for a leg; target/pole may be callable(pose)."""
        upper, lower = (f"upperarm_{pair}", f"lowerarm_{pair}") if pair in SIDES else pair
        self.op(upper)["reach"] = (lower, target, pole)

    def palm(self, side, direction, share=0.6):
        """Twist the forearm (and hand) so the palm normal turns toward *direction*."""
        self.op(f"lowerarm_{side}")["palm"] = (unit(direction), share)

    def palm_hand(self, side, direction):
        """Twist the hand alone (after any aim) so its palm normal turns toward *direction*."""
        self.op(f"hand_{side}")["palm_hand"] = unit(direction)

    def curl(self, bone, degrees):
        self.op(bone)["curl"] = degrees

    def fingers(self, side, curl, thumb=(0.0, 0.0)):
        """curl: degrees at the three joints of the four fingers; thumb: (flex, spread) degrees."""
        for finger in FINGERS[1:]:
            for link, value in enumerate(curl, 1):
                self.curl(f"{finger}_{link:02}_{side}", value)
        self.op(f"thumb_01_{side}")["spread"] = thumb[1]
        for link, share in enumerate((1.0, 0.7, 0.5), 1):
            self.curl(f"thumb_{link:02}_{side}", thumb[0] * share)

    # --- solving ------------------------------------------------------------------------------------------------------
    def solve(self):
        final = {"root": {"head": self.rest["root"]["head"].copy(), "D": Matrix.Identity(3),
                          "tail": self.rest["root"]["tail"].copy()}}
        self.final = final
        self.solving = True
        reach_target, pending_twist = {}, {}
        for name in ORDER:
            rest, parent = self.rest[name], PARENT[name]
            pfinal = final[parent]
            head = pfinal["head"] + pfinal["D"] @ (rest["head"] - self.rest[parent]["head"])
            length = rest["tail"] - rest["head"]
            direction_rest = unit(length)
            inherited = pfinal["D"] @ direction_rest
            ops = self.ops.get(name, {})
            Rw, current = Matrix.Identity(3), inherited
            final[name] = {"head": head, "D": pfinal["D"], "tail": head + inherited * length.length}
            if "reach" in ops:
                lower, target, pole = ops["reach"]
                target = Vector(target(self) if callable(target) else target)
                pole = Vector(pole(self) if callable(pole) else pole)
                upper_len = length.length
                lower_len = (self.rest[lower]["tail"] - self.rest[lower]["head"]).length
                to_target = target - head
                dist = max(abs(upper_len - lower_len) + 0.5, min(upper_len + lower_len - 0.5, to_target.length))
                u = unit(to_target)
                side = pole - u * pole.dot(u)
                side = unit(side) if side.length > 1e-6 else unit(u.cross(Vector((1, 0, 0))))
                cos_t = (upper_len ** 2 + dist ** 2 - lower_len ** 2) / (2 * upper_len * dist)
                theta = math.acos(max(-1.0, min(1.0, cos_t)))
                elbow = head + (u * math.cos(theta) + side * math.sin(theta)) * upper_len
                reach_target[lower] = head + u * dist
                Rw, current = arc(inherited, elbow - head), unit(elbow - head)
            elif "aim" in ops:
                Rw, current = arc(inherited, ops["aim"]), ops["aim"]
            elif "aim_rest" in ops:
                Rw, current = arc(inherited, direction_rest), direction_rest
            elif name in reach_target:
                to_target = reach_target[name] - head
                Rw, current = arc(inherited, to_target), unit(to_target)
            if "rot" in ops:
                x, y, z = ops["rot"]
                Rr = (Matrix.Rotation(math.radians(z), 3, "Z") @ Matrix.Rotation(math.radians(y), 3, "Y")
                      @ Matrix.Rotation(math.radians(x), 3, "X"))
                Rw, current = Rr @ Rw, Rr @ current
            twist = ops.get("twist", 0.0) + pending_twist.get(name, 0.0)
            if "palm" in ops:
                desired, share = ops["palm"]
                hand = f"hand_{name[-1]}"
                palm_now = (Rw @ pfinal["D"]) @ self.hand[name[-1]]["normal"]
                phi = math.degrees(signed_angle(palm_now, desired, unit(current)))
                twist += phi * share
                pending_twist[hand] = pending_twist.get(hand, 0.0) + phi * (1.0 - share)
            if "palm_hand" in ops:
                palm_now = (Rw @ pfinal["D"]) @ self.hand[name[-1]]["normal"]
                if twist:
                    palm_now = axis_angle(current, twist) @ palm_now
                twist += math.degrees(signed_angle(palm_now, ops["palm_hand"], unit(current)))
            if twist:
                Rw = axis_angle(current, twist) @ Rw
            if "curl" in ops or "spread" in ops:
                frame = self.hand[name[-1]]
                if name.startswith("thumb"):
                    flex_axis = pfinal["D"] @ unit(frame["thumb"].cross(frame["normal"]))
                else:
                    flex_axis = pfinal["D"] @ unit(frame["along"].cross(frame["normal"]))
                Rw = axis_angle(flex_axis, ops.get("curl", 0.0)) @ Rw
                if ops.get("spread"):
                    Rw = axis_angle(pfinal["D"] @ frame["normal"], ops["spread"]) @ Rw
            D = Rw @ pfinal["D"]
            final[name] = {"head": head, "D": D, "tail": head + D @ length}
        self.solving = False
        return final

    def pos(self, bone, which="head"):
        if bone not in self.final and not self.solving:
            self.solve()
        return self.final[bone][which].copy()

    def apply(self):
        final = self.solve()
        for name in ORDER:
            rest, parent = self.rest[name], PARENT[name]
            f, pf = final[name], final[parent]
            F = Matrix.Translation(f["head"]) @ (f["D"] @ rest["R"]).to_4x4()
            PF = Matrix.Translation(pf["head"]) @ (pf["D"] @ self.rest[parent]["R"]).to_4x4()
            rest_rel = self.rest[parent]["M"].inverted() @ rest["M"]
            self.rig.pose.bones[name].matrix_basis = rest_rel.inverted() @ PF.inverted() @ F
        bpy.context.view_layer.update()
