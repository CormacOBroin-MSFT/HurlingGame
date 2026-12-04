"""Build the editable Ashfield rig from the pinned CC0 MakeHuman base (1 Blender unit = 1 cm).

Produces ``AshfieldHurlerRig.blend`` (skinned body, the shared deform skeleton with socket helpers, an original ash
hurley held in the right hand, and a deformation proof action), plus ``SK_AshfieldHurler.fbx`` and
``SM_AshfieldHurley.fbx``. Use ``--proof-fbx`` to also write ``A_Proof.fbx`` for pipeline checks.
"""

import argparse
import json
import math
import sys
from pathlib import Path

import bpy
from mathutils import Matrix, Vector

sys.path.insert(0, str(Path(__file__).resolve().parent))
import HurlerCommon as common  # noqa: E402

PALETTE = {
    "Skin": ((.46, .225, .15), .63),
    "Jersey": ((.023, .16, .32), .78),
    "Shorts": ((.66, .72, .74), .75),
    "Socks": ((.037, .087, .13), .78),
    "Boots": ((.016, .020, .025), .59),
    "Hair": ((.038, .025, .017), .76),
    "Ash": ((.57, .345, .158), .51),
    "Tape": ((.028, .035, .044), .83),
}

# Hurley frame, in centimetres along the handle from the right-hand grip point (the hurley's local origin).
HURLEY_BUTT_Z = -22.0
HURLEY_TIP_Z = 69.8
HURLEY_SWEET_Z = 60.0
HURLEY_LEFT_GRIP_Z = -10.0
GRIP_CANT_DEGREES = 15.0


def load_base(path):
    vertices, uv, groups = [], [], {}
    with path.open(encoding="utf-8") as lines:
        for line in lines:
            parts = line.split()
            if not parts:
                continue
            kind, *data = parts
            if kind == "v":
                vertices.append(Vector(tuple(map(float, data[:3]))))
            elif kind == "vt":
                uv.append(tuple(map(float, data[:2])))
            elif kind == "g":
                faces = groups.setdefault(data[0], [])
            elif kind == "f":
                faces.append([tuple(int(i) - 1 for i in item.split("/")[:2]) for item in data])
    return vertices, uv, groups


def material(name):
    color, roughness = PALETTE[name]
    slot = bpy.data.materials.new(name)
    slot.diffuse_color = (*color, 1)
    slot.use_nodes = True
    shader = slot.node_tree.nodes.get("Principled BSDF")
    shader.inputs["Base Color"].default_value = (*color, 1)
    shader.inputs["Roughness"].default_value = roughness
    return slot


def make_body(vertices, uv, faces, convert):
    used = sorted({i for face in faces for i, _ in face})
    indices = {index: new for new, index in enumerate(used)}
    data = bpy.data.meshes.new("Ashfield human topology")
    data.from_pydata([convert(vertices[i]) for i in used], [],
                     [[indices[i] for i, _ in face] for face in faces])
    data.update()
    obj = bpy.data.objects.new(common.BODY_OBJECT, data)
    bpy.context.collection.objects.link(obj)
    for name in ("Skin", "Jersey", "Shorts", "Socks", "Boots", "Hair"):
        data.materials.append(material(name))
    layer = data.uv_layers.new(name="MakeHumanUV")
    for poly, face in zip(data.polygons, faces):
        x, y, z = poly.center
        poly.use_smooth = True
        for corner, (_, texel) in zip(poly.loop_indices, face):
            layer.uv[corner].vector = uv[texel]
        if z < 12:
            poly.material_index = 4
        elif z < 43:
            poly.material_index = 3
        elif z < 100 and abs(x) < 33:
            poly.material_index = 2
        elif 100 <= z <= 153 and abs(x) < 31:
            poly.material_index = 1
        elif z > 172 or (z > 164 and y > 4.5):
            poly.material_index = 5
    return obj


def make_rig(vertices, faces, convert):
    def joint(name):
        unique = {index for face in faces["joint-" + name] for index, _ in face}
        return convert(sum((vertices[i] for i in unique), Vector()) / len(unique))

    data = bpy.data.armatures.new("Ashfield shared deform skeleton")
    rig = bpy.data.objects.new(common.ARMATURE_OBJECT, data)
    bpy.context.collection.objects.link(rig)
    bpy.context.view_layer.objects.active = rig
    rig.select_set(True)
    rig.show_in_front = True
    bpy.ops.object.mode_set(mode="EDIT")

    def bone(name, start, end, parent=None, deform=True):
        item = data.edit_bones.new(name)
        item.head, item.tail = start, end
        item.use_deform = deform
        if parent:
            item.parent = data.edit_bones[parent]
            item.use_connect = (item.head - item.parent.tail).length < .001

    # The root only becomes a deform bone after skinning so it never collects automatic weights.
    bone("root", (0, 0, 0), (0, 0, 22), deform=False)
    bone("pelvis", joint("pelvis"), joint("spine-3"), "root")
    bone("spine_01", joint("spine-3"), joint("spine-2"), "pelvis")
    bone("spine_02", joint("spine-2"), joint("spine-1"), "spine_01")
    bone("spine_03", joint("spine-1"), joint("neck"), "spine_02")
    bone("neck", joint("neck"), joint("head"), "spine_03")
    bone("head", joint("head"), joint("head-2"), "neck")
    for side in common.SIDES:
        def part(name):
            return joint(f"{side}-{name}")

        def limb(name, start, end, parent):
            bone(f"{name}_{side}", part(start), part(end), parent)

        limb("clavicle", "clavicle", "shoulder", "spine_03")
        limb("upperarm", "shoulder", "elbow", f"clavicle_{side}")
        limb("lowerarm", "elbow", "hand", f"upperarm_{side}")
        limb("hand", "hand", "hand-2", f"lowerarm_{side}")
        for number, finger in enumerate(common.FINGERS, 1):
            for link in range(1, 4):
                limb(f"{finger}_{link:02}", f"finger-{number}-{link}", f"finger-{number}-{link + 1}",
                     f"hand_{side}" if link == 1 else f"{finger}_{link - 1:02}_{side}")
        limb("thigh", "upper-leg", "knee", "pelvis")
        limb("calf", "knee", "ankle", f"thigh_{side}")
        limb("foot", "ankle", "foot-1", f"calf_{side}")
        limb("ball", "foot-1", "foot-2", f"foot_{side}")
    bpy.ops.object.mode_set(mode="OBJECT")
    return rig, joint


def skin(body, rig):
    bpy.ops.object.select_all(action="DESELECT")
    body.select_set(True)
    rig.select_set(True)
    bpy.context.view_layer.objects.active = rig
    bpy.ops.object.parent_set(type="ARMATURE_AUTO")
    empty = [v for v in body.data.vertices if not any(group.weight > .0001 for group in v.groups)]
    if empty:
        raise RuntimeError(f"Automatic bind left {len(empty)} unweighted vertices")
    # Export bounded, normalized influences for stable runtime skinning.
    for vertex in body.data.vertices:
        groups = sorted(((link.weight, link.group) for link in vertex.groups), reverse=True)
        kept = groups[:4]
        total = sum(weight for weight, _ in kept)
        for _, group in groups[4:]:
            body.vertex_groups[group].remove([vertex.index])
        for weight, group in kept:
            body.vertex_groups[group].add([vertex.index], weight / total, "REPLACE")


def hand_frames(joint):
    """Anatomical frames from the base mesh's hand joints: palm centre, palm normal and grip directions."""
    frames = {}
    for side in common.SIDES:
        wrist, knuckle = joint(f"{side}-hand"), joint(f"{side}-hand-2")
        middle, thumb = joint(f"{side}-finger-3-1"), joint(f"{side}-finger-1-1")
        along = (middle - wrist).normalized()
        toward_thumb = thumb - middle
        toward_thumb = (toward_thumb - along * toward_thumb.dot(along)).normalized()
        normal = along.cross(toward_thumb) if side == "l" else toward_thumb.cross(along)
        frames[side] = {"centre": wrist + (knuckle - wrist) * .5, "along": along, "thumb": toward_thumb,
                        "normal": normal.normalized()}
    return frames


def hurley_basis(hand):
    """Right-hand hammer grip: the bas leads from the thumb side, canted slightly toward the fingers."""
    cant = math.radians(GRIP_CANT_DEGREES)
    handle = (hand["thumb"] * math.cos(cant) + hand["along"] * math.sin(cant)).normalized()
    face = hand["along"] - handle * hand["along"].dot(handle)
    face = face.normalized()
    sweep = face.cross(handle).normalized()
    origin = hand["centre"] + hand["normal"] * 2.2
    return Matrix((sweep, face, handle)).transposed().to_4x4() @ Matrix.Identity(4), origin, handle, face


def add_helpers(rig, joint, hands):
    rig.data.bones["root"].use_deform = True
    bpy.context.view_layer.objects.active = rig
    bpy.ops.object.mode_set(mode="EDIT")
    edit = rig.data.edit_bones

    def add(name, head, tail, parent):
        item = edit.new(name)
        item.head, item.tail = Vector(head), Vector(tail)
        item.parent = edit[parent]
        item.use_connect = False
        item.use_deform = True

    add("jaw", joint("jaw"), joint("mouth"), "head")
    for side in common.SIDES:
        eye = joint(f"{side}-eye")
        add(f"eye_{side}", eye, eye + (joint(f"{side}-eye-target") - eye).normalized() * 2.0, "head")
    left = hands["l"]
    carry = left["centre"] + left["normal"] * 3.6
    add("ball_carry_l", carry, carry + left["normal"] * 4.0, "hand_l")
    _, origin, handle, _ = hurley_basis(hands["r"])
    add("hurley_grip_r", origin, origin + handle * 10.0, "hand_r")
    sweet = origin + handle * HURLEY_SWEET_Z
    add("hurley_bas_r", sweet, sweet + handle * 6.0, "hurley_grip_r")
    bpy.ops.object.mode_set(mode="OBJECT")


def hurley_mesh():
    # (z from butt, half-width, half-thickness, sideways shift of the bas), centimetres.
    rings = [
        (-11, 1.6, 1.2, 0), (-10.2, 1.7, 1.3, 0), (-4, 1.5, 1.1, 0), (13, 1.3, 1.0, 0), (19, 1.3, 1.0, 0),
        (50, 1.9, 1.1, .5), (62, 3.0, 1.2, 1.5), (70, 5.6, 1.3, 3.4), (76, 6.8, 1.3, 4.6), (79, 5.4, .9, 5.0),
        (80.8, 2.6, .4, 5.2),
    ]
    rings = [(z - 11.0, wide, deep, shift) for z, wide, deep, shift in rings]
    sides = 16
    points = [(shift + wide * math.cos(angle), deep * math.sin(angle), height)
              for height, wide, deep, shift in rings for angle in (math.tau * i / sides for i in range(sides))]
    faces = [tuple(reversed(range(sides)))]
    for row in range(len(rings) - 1):
        for i in range(sides):
            j = (i + 1) % sides
            faces.append((row * sides + i, row * sides + j, (row + 1) * sides + j, (row + 1) * sides + i))
    faces.append(tuple(range(len(points) - sides, len(points))))
    mesh = bpy.data.meshes.new("Ashfield ash hurley")
    mesh.from_pydata(points, [], faces)
    mesh.update()
    obj = bpy.data.objects.new("SM_AshfieldHurley", mesh)
    bpy.context.collection.objects.link(obj)
    mesh.materials.append(material("Ash"))
    mesh.materials.append(material("Tape"))
    uvs = mesh.uv_layers.new(name="LengthwiseGrain")
    for face in mesh.polygons:
        face.use_smooth = 0 < face.index < len(faces) - 1
        row = (face.index - 1) // sides
        face.material_index = int(0 <= face.index - 1 and row <= 3 or face.index == 0)
        corners = face.vertices
        seam = 0 in {i % sides for i in corners} and sides - 1 in {i % sides for i in corners}
        for loop_index, i in zip(face.loop_indices, corners):
            ring, column = divmod(i, sides)
            uvs.uv[loop_index].vector = (1.0 if seam and column == 0 else column / sides,
                                          (rings[ring][0] - HURLEY_BUTT_Z) / (HURLEY_TIP_Z - HURLEY_BUTT_Z))
    return obj


def mount_hurley(obj, rig, hands):
    basis, origin, _, _ = hurley_basis(hands["r"])
    bpy.context.view_layer.update()
    obj.parent, obj.parent_type, obj.parent_bone = rig, "BONE", "hurley_grip_r"
    bpy.context.view_layer.update()
    obj.matrix_world = Matrix.Translation(origin) @ basis


def proof_action(rig, body):
    bpy.context.scene.frame_start = 1
    bpy.context.scene.frame_end = 48
    angles = {
        "upperarm_r": (0, 0, -22), "lowerarm_r": (0, 0, 34),
        "upperarm_l": (0, 0, 15), "lowerarm_l": (0, 0, -27),
        "thigh_l": (20, 0, 0), "calf_l": (-29, 0, 0),
        "thigh_r": (-13, 0, 0), "calf_r": (19, 0, 0),
        "spine_02": (0, 0, 9),
    }
    original = [v.co.copy() for v in body.data.vertices]
    for frame, amount in ((1, 0), (24, 1), (48, 0)):
        for name, rotation in angles.items():
            pose = rig.pose.bones[name]
            pose.rotation_mode = "XYZ"
            pose.rotation_euler = tuple(math.radians(a * amount) for a in rotation)
            pose.keyframe_insert(data_path="rotation_euler", frame=frame, group=name)
    action = rig.animation_data.action
    action.name = "Deformation proof (not a locomotion clip)"
    bpy.context.scene.frame_set(24)
    deformed = body.evaluated_get(bpy.context.evaluated_depsgraph_get()).data.vertices
    largest = max((v.co - origin).length for v, origin in zip(deformed, original))
    if not 9 < largest < 80:
        raise RuntimeError(f"Pose deformation is not plausible: {largest:.3f} cm")
    return action


def write_reference(rig, path):
    """Blender-space positions plus the Unreal component-space positions the export settings should produce."""
    reference = {}
    for frame in (1, 24):
        bpy.context.scene.frame_set(frame)
        reference[str(frame)] = {
            bone.name: {"head": list(rig.matrix_world @ bone.head), "ue": list(common.ue_position(rig.matrix_world @ bone.head))}
            for bone in rig.pose.bones if bone.name in ("foot_l", "foot_r", "ball_l", "hand_r", "head", "calf_l", "hurley_bas_r", "ball_carry_l")
        }
    path.write_text(json.dumps(reference, indent=1))


def build(source, output, proof_fbx):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    common.use_centimetres()
    vertices, uv, groups = load_base(source)
    body_positions = [vertices[i] for face in groups["body"] for i, _ in face]
    floor = min(v.y for v in body_positions)
    scale = common.HEIGHT_CM / (max(v.y for v in body_positions) - floor)

    def convert(point):
        return Vector((point.x, -point.z, point.y - floor)) * scale

    output.mkdir(parents=True, exist_ok=True)
    body = make_body(vertices, uv, groups["body"], convert)
    rig, joint = make_rig(vertices, groups, convert)
    skin(body, rig)
    hands = hand_frames(joint)
    add_helpers(rig, joint, hands)
    common.verify_skeleton(rig)
    common.export_skeletal_mesh(output / "SK_AshfieldHurler.fbx", rig, [body])
    hurley = hurley_mesh()
    common.export_static_mesh(output / "SM_AshfieldHurley.fbx", [hurley])
    mount_hurley(hurley, rig, hands)
    action = proof_action(rig, body)
    if proof_fbx:
        common.export_animation(output / "A_Proof.fbx", rig, action)
    write_reference(rig, output / "rig_reference.json")
    bpy.context.scene.frame_start, bpy.context.scene.frame_end = 1, 48
    bpy.ops.object.select_all(action="DESELECT")
    rig.select_set(True)
    bpy.context.view_layer.objects.active = rig
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type == "VIEW_3D":
                view = area.spaces.active.region_3d
                view.view_location = (0, 0, 92)
                view.view_distance = 320
                view.view_rotation = Vector((-.46, .9, -.17)).to_track_quat("-Z", "Y")
                area.spaces.active.shading.color_type = "MATERIAL"
    bpy.context.scene.frame_set(24)
    bpy.ops.wm.save_as_mainfile(filepath=str(output / "AshfieldHurlerRig.blend"))
    print(f"Ashfield rig ready: {len(rig.data.bones)} bones, {len(body.data.vertices)} weighted vertices, "
          f"{common.HEIGHT_CM} cm.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--proof-fbx", action="store_true")
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    build(args.base, args.out, args.proof_fbx)
