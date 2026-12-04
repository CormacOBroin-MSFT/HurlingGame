"""Build the editable Ashfield rig proof from the pinned CC0 MakeHuman base."""

import argparse
import math
import sys
from pathlib import Path

import bpy
from mathutils import Matrix, Vector


HEIGHT = 1.82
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
    obj = bpy.data.objects.new("SK_AshfieldHurler", data)
    bpy.context.collection.objects.link(obj)
    for name in ("Skin", "Jersey", "Shorts", "Socks", "Boots", "Hair"):
        data.materials.append(material(name))
    layer = data.uv_layers.new(name="MakeHumanUV")
    for poly, face in zip(data.polygons, faces):
        x, y, z = poly.center
        poly.use_smooth = True
        for corner, (_, texel) in zip(poly.loop_indices, face):
            layer.uv[corner].vector = uv[texel]
        if z < .12:
            poly.material_index = 4
        elif z < .43:
            poly.material_index = 3
        elif z < 1.0 and abs(x) < .33:
            poly.material_index = 2
        elif 1.0 <= z <= 1.53 and abs(x) < .31:
            poly.material_index = 1
        elif z > 1.72 or (z > 1.64 and y > .045):
            poly.material_index = 5
    return obj


def make_rig(vertices, faces, convert):
    def joint(name):
        unique = {index for face in faces["joint-" + name] for index, _ in face}
        return convert(sum((vertices[i] for i in unique), Vector()) / len(unique))

    data = bpy.data.armatures.new("Ashfield shared deform skeleton")
    rig = bpy.data.objects.new("AshfieldRig", data)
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
            item.use_connect = (item.head - item.parent.tail).length < .00001

    bone("root", (0, 0, 0), (0, 0, .22), deform=False)
    bone("pelvis", joint("pelvis"), joint("spine-3"), "root")
    bone("spine_01", joint("spine-3"), joint("spine-2"), "pelvis")
    bone("spine_02", joint("spine-2"), joint("spine-1"), "spine_01")
    bone("spine_03", joint("spine-1"), joint("neck"), "spine_02")
    bone("neck", joint("neck"), joint("head"), "spine_03")
    bone("head", joint("head"), joint("head-2"), "neck")
    for side in ("l", "r"):
        def part(name):
            return joint(f"{side}-{name}")

        def limb(name, start, end, parent, deform=True):
            bone(f"{name}_{side}", part(start), part(end), parent, deform)

        limb("clavicle", "clavicle", "shoulder", "spine_03")
        limb("upperarm", "shoulder", "elbow", f"clavicle_{side}")
        limb("lowerarm", "elbow", "hand", f"upperarm_{side}")
        limb("hand", "hand", "hand-2", f"lowerarm_{side}")
        for number, finger in enumerate(("thumb", "index", "middle", "ring", "pinky"), 1):
            for link in range(1, 4):
                limb(f"{finger}_{link:02}", f"finger-{number}-{link}", f"finger-{number}-{link + 1}",
                     f"hand_{side}" if link == 1 else f"{finger}_{link - 1:02}_{side}")
        limb("thigh", "upper-leg", "knee", "pelvis")
        limb("calf", "knee", "ankle", f"thigh_{side}")
        limb("foot", "ankle", "foot-1", f"calf_{side}")
        limb("ball", "foot-1", "foot-2", f"foot_{side}")
    grip = joint("r-hand-2")
    bone("hurley_grip_r", grip, grip + Vector((0, -.12, 0)), "hand_r", deform=False)
    bpy.ops.object.mode_set(mode="OBJECT")
    return rig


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


def proof_action(rig, body):
    bpy.context.scene.render.fps = 30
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
    rig.animation_data.action.name = "Deformation proof (not a locomotion clip)"
    bpy.context.scene.frame_set(24)
    deformed = body.evaluated_get(bpy.context.evaluated_depsgraph_get()).data.vertices
    largest = max((v.co - origin).length for v, origin in zip(deformed, original))
    if not .09 < largest < .8:
        raise RuntimeError(f"Pose deformation is not plausible: {largest:.3f} m")


def build_hurley(output, rig):
    rings = [
        (-.11, .016, .012, 0), (-.102, .017, .013, 0), (-.04, .015, .011, 0),
        (.13, .013, .010, 0), (.19, .013, .010, 0), (.50, .019, .011, .005),
        (.62, .030, .012, .015), (.70, .056, .013, .034), (.76, .068, .013, .046),
        (.79, .054, .009, .050), (.808, .026, .004, .052),
    ]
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
        face.material_index = int(face.index <= 3 * sides)
        corners = face.vertices
        seam = 0 in {i % sides for i in corners} and sides - 1 in {i % sides for i in corners}
        for loop_index, i in zip(face.loop_indices, corners):
            ring, column = divmod(i, sides)
            uvs.uv[loop_index].vector = (1.0 if seam and column == 0 else column / sides,
                                          (rings[ring][0] + .11) / .918)
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.export_scene.fbx(filepath=str(output / "SM_AshfieldHurley.fbx"), use_selection=True,
                            axis_forward="-Y", axis_up="Z", object_types={"MESH"}, bake_anim=False, mesh_smooth_type="FACE")
    bpy.context.scene.frame_set(1)
    anchor = rig.pose.bones["hurley_grip_r"]
    display = Matrix.Translation(anchor.head) @ Vector((-.65, -.64, -.4)).to_track_quat("Z", "Y").to_matrix().to_4x4()
    obj.parent, obj.parent_type, obj.parent_bone = rig, "BONE", anchor.name
    bpy.context.view_layer.update()
    obj.matrix_world = display
    bpy.context.scene.frame_set(24)


def build(source, output):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    vertices, uv, groups = load_base(source)
    body_positions = [vertices[i] for face in groups["body"] for i, _ in face]
    floor = min(v.y for v in body_positions)
    scale = HEIGHT / (max(v.y for v in body_positions) - floor)

    def convert(point):
        return Vector((point.x, -point.z, point.y - floor)) * scale

    output.mkdir(parents=True, exist_ok=True)
    bpy.context.scene.unit_settings.system = "METRIC"
    body = make_body(vertices, uv, groups["body"], convert)
    rig = make_rig(vertices, groups, convert)
    skin(body, rig)
    bpy.ops.export_scene.fbx(filepath=str(output / "SK_AshfieldHurler.fbx"), use_selection=True,
                            axis_forward="-Y", axis_up="Z", object_types={"ARMATURE", "MESH"},
                            add_leaf_bones=False, bake_anim=False, mesh_smooth_type="FACE")
    proof_action(rig, body)
    build_hurley(output, rig)
    bpy.ops.object.select_all(action="DESELECT")
    rig.select_set(True)
    bpy.context.view_layer.objects.active = rig
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type == "VIEW_3D":
                view = area.spaces.active.region_3d
                view.view_location = (0, 0, .92)
                view.view_distance = 3.2
                view.view_rotation = Vector((-.46, .9, -.17)).to_track_quat("-Z", "Y")
                area.spaces.active.shading.color_type = "MATERIAL"
    bpy.ops.wm.save_as_mainfile(filepath=str(output / "AshfieldHurlerRig.blend"))
    print(f"Ashfield rig ready: {len(rig.data.bones)} bones, {len(body.data.vertices)} weighted vertices, {HEIGHT} m.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    build(args.base, args.out)
