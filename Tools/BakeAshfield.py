"""Bake editable Ashfield meshes and foley using Blender's bundled Python."""

import argparse
import json
import math
import sys
import wave
from pathlib import Path

import bpy
import bmesh
import numpy as np
from mathutils import Vector


def mesh(name, vertices, faces, slots, indices=None):
    data = bpy.data.meshes.new(name)
    data.from_pydata(vertices, [], faces)
    data.update()
    obj = bpy.data.objects.new(name, data)
    bpy.context.collection.objects.link(obj)
    for slot in slots:
        material = bpy.data.materials.get(slot) or bpy.data.materials.new(slot)
        data.materials.append(material)
    for poly in data.polygons:
        poly.use_smooth = True
        if indices is not None:
            poly.material_index = indices[poly.index]
    return obj


def join(name, parts):
    bpy.ops.object.select_all(action="DESELECT")
    for part in parts:
        part.select_set(True)
    bpy.context.view_layer.objects.active = parts[0]
    if len(parts) > 1:
        bpy.ops.object.join()
    obj = parts[0]
    obj.name = name
    return obj


def loft(name, rings, slots, bands=None, segments=24, exponent=1.0, longitudinal=False):
    vertices = []
    for height, depth, width, centre in rings:
        for i in range(segments):
            angle = math.tau * i / segments
            c, s = math.cos(angle), math.sin(angle)
            x = centre + math.copysign(abs(c) ** exponent, c) * depth
            y = math.copysign(abs(s) ** exponent, s) * width
            vertices.append((height, y, -x) if longitudinal else (x, y, height))
    faces = [tuple(reversed(range(segments)))]
    indices = [0]
    for ring in range(len(rings) - 1):
        start = ring * segments
        for i in range(segments):
            j = (i + 1) % segments
            faces.append((start + i, start + j, start + j + segments, start + i + segments))
            indices.append(bands.get(ring, 0) if bands else 0)
    faces.append(tuple(range(len(vertices) - segments, len(vertices))))
    indices.append(0)
    return mesh(name, vertices, faces, slots, indices)


def ball(name, centre, radii, slot, segments=16):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=segments, ring_count=12)
    obj = bpy.context.object
    obj.name = name
    for vert in obj.data.vertices:
        vert.co = tuple(offset + scale * value for offset, scale, value in zip(centre, radii, vert.co))
    obj.data.materials.append(bpy.data.materials.get(slot) or bpy.data.materials.new(slot))
    for poly in obj.data.polygons:
        poly.use_smooth = True
    return obj


def rod(name, start, end, radius, slot, segments=8):
    direction = Vector(end) - Vector(start)
    obj = loft(name, [(-0.5, radius, radius, 0), (0.5, radius, radius, 0)], [slot], segments=segments)
    centre = (Vector(start) + Vector(end)) * 0.5
    rotation = Vector((0, 0, 1)).rotation_difference(direction.normalized())
    for vert in obj.data.vertices:
        vert.co.z *= direction.length
        vert.co = rotation @ vert.co + centre
    return obj


def jersey():
    body = loft("Jersey", [
        (-0.50, .33, .39, 0), (-.46, .38, .43, 0), (-.40, .40, .43, 0),
        (-.23, .42, .39, .00), (.07, .48, .46, .025), (.26, .48, .51, .025),
        (.33, .42, .51, .005), (.43, .30, .35, 0), (.48, .22, .23, 0),
        (.515, .20, .21, 0),
    ], ["Jersey", "JerseyTrim"], {0: 1, 7: 1, 8: 1}, exponent=.82)
    bpy.ops.object.text_add()
    number = bpy.context.object
    number.data.body = "7"
    number.data.align_x = "CENTER"
    number.data.align_y = "CENTER"
    number.data.size = .48
    number.data.extrude = .002
    number.data.materials.append(bpy.data.materials["JerseyTrim"])
    bpy.ops.object.convert(target="MESH")
    for vert in number.data.vertices:
        x, y, z = vert.co
        vert.co = (-.488 - z, -x, y + .02)
    return join("SM_Jersey", [body, number])


def kit():
    shorts = loft("SM_Shorts", [
        (-.55, .35, .43, 0), (-.46, .47, .51, 0), (-.11, .50, .52, .035),
        (.24, .45, .48, .03), (.5, .37, .42, 0),
    ], ["Shorts"], exponent=.75)
    sleeve = loft("SM_Sleeve", [
        (-.58, .24, .24, 0), (-.49, .43, .43, 0), (-.27, .49, .48, 0),
        (.28, .44, .46, 0), (.37, .41, .42, 0), (.59, .25, .26, 0),
    ], ["Jersey", "JerseyTrim"], {3: 1})
    limb = loft("SM_Limb", [
        (-.575, .20, .24, 0), (-.43, .44, .43, 0), (-.17, .50, .50, .025),
        (.21, .39, .42, .06), (.50, .29, .31, .035), (.58, .195, .23, .025),
    ], ["Skin"])
    sock = loft("SM_Sock", [
        (-.54, .33, .34, 0), (-.46, .48, .48, 0), (-.37, .50, .49, 0),
        (-.3, .50, .49, 0), (-.11, .46, .48, 0), (.37, .32, .33, .018),
        (.62, .31, .33, .025),
    ], ["Sock", "Jersey"], {1: 1, 2: 1})
    boot = loft("SM_Boot", [
        (-.47, .16, .29, -.02), (-.36, .44, .40, 0), (-.18, .49, .47, -.035),
        (.04, .40, .49, .07), (.29, .25, .49, .16), (.47, .21, .36, .17),
        (.54, .08, .20, .18),
    ], ["Boot"], longitudinal=True, exponent=.68)
    sole = loft("Sole", [
        (-.47, .065, .31, .29), (-.34, .080, .43, .31), (.10, .09, .50, .34),
        (.45, .065, .43, .34), (.55, .035, .24, .30),
    ], ["BootSole"], longitudinal=True, exponent=.65)
    boot = join("SM_Boot", [boot, sole])
    helmet = loft("SM_Helmet", [
        (-.40, .48, .50, -.035), (-.29, .54, .54, -.005), (-.03, .55, .54, 0),
        (.22, .49, .49, .00), (.43, .34, .38, -.015), (.54, .14, .19, -.04),
    ], ["Helmet", "HelmetTrim"], {0: 1}, exponent=.83)
    grille = []
    for height, width in ((.33, .44), (.13, .46), (-.075, .44), (-.28, .36)):
        points = [(.24, -width, height), (.56, -.26, height - .04),
                  (.62, .0, height - .06), (.56, .26, height - .04), (.24, width, height)]
        grille.extend(rod("Bar", p, q, .026, "Steel") for p, q in zip(points, points[1:]))
    for side in (-1, 1):
        grille.append(rod("Support", (.26, side * .43, .32), (.25, side * .36, -.28), .032, "Steel"))
        grille.append(rod("Support", (.56, side * .26, .29), (.56, side * .26, -.31), .028, "Steel"))
    blade = loft("SM_Blade", [
        (-.53, .13, .18, -.07), (-.32, .17, .20, -.04), (.0, .35, .21, 0),
        (.29, .51, .21, -.045), (.43, .47, .20, -.095), (.52, .20, .10, -.10),
    ], ["Ash"], segments=16, exponent=.62)
    return [jersey(), shorts, sleeve, limb, sock, boot, helmet, join("SM_Grille", grille), blade]


def human_head(base_path):
    verts, face_groups = [], {}
    with base_path.open(encoding="utf-8") as source:
        for line in source:
            parts = line.split()
            if not parts:
                continue
            if parts[0] == "v":
                verts.append(tuple(float(value) for value in parts[1:4]))
            elif parts[0] == "g":
                faces = face_groups.setdefault(parts[1], [])
            elif parts[0] == "f":
                faces.append(tuple(int(index.split("/")[0]) - 1 for index in parts[1:]))
    faces, indices = [], []
    for face in face_groups["body"]:
        points = [verts[index] for index in face]
        lateral, height, depth = np.mean(points, axis=0)
        if any(point[1] < 5.85 or abs(point[0]) > .935 for point in points):
            continue
        hairline = 7.38 + .72 * np.clip((depth + .12) / 1.48, 0, 1)
        if height > hairline:
            slot = 5
        else:
            slot = 1 if depth > .76 and abs(lateral) < .79 and height > 6.10 else 0
        faces.append(face)
        indices.append(slot)

    eye_rings = (0.02, .10, .19, .29, .41, .56, .74, .94, 1.18, 1.48, 1.82, 2.17, 2.56, 2.88, 3.12)
    sides = 48
    for group in ("helper-l-eye", "helper-r-eye"):
        ids = sorted({i for face in face_groups[group] for i in face})
        points = np.array([verts[i] for i in ids])
        cx, cy, cz = (points.max(axis=0) + points.min(axis=0)) / 2
        first = len(verts)
        for polar in eye_rings:
            width = math.sin(polar)
            for i in range(sides):
                turn = math.tau * i / sides
                verts.append((cx + .138 * width * math.cos(turn), cy + .138 * width * math.sin(turn),
                              cz + .147 * math.cos(polar)))
        faces.append(tuple(range(first, first + sides)))
        indices.append(4)
        for ring in range(len(eye_rings) - 1):
            start = first + ring * sides
            for i in range(sides):
                j = (i + 1) % sides
                faces.append((start + i, start + j, start + j + sides, start + i + sides))
                indices.append(4 if ring < 2 else 3 if ring < 5 else 2)
        faces.append(tuple(range(first + (len(eye_rings) - 1) * sides, len(verts))))
        indices.append(2)
    used = sorted({index for face in faces for index in face})
    new_indices = {index: i for i, index in enumerate(used)}
    head = mesh("SM_Head",
                [((verts[i][2] - .65) / 2.10, -verts[i][0] / 1.76, (verts[i][1] - 7.29) / 2.42) for i in used],
                [tuple(new_indices[i] for i in face) for face in faces],
                ["Skin", "Face", "Eye", "Iris", "Pupil", "Hair"], indices)
    uv = head.data.uv_layers.new(name="FaceProjection")
    for loop in head.data.loops:
        lateral, height, _ = verts[used[loop.vertex_index]]
        uv.data[loop.index].uv = (.5 + lateral / 1.76, (height - 6.045) / 2.45)
    cut = bmesh.new()
    cut.from_mesh(head.data)
    seam = bmesh.ops.bisect_plane(cut, geom=[*cut.verts, *cut.edges, *cut.faces], dist=.00001,
                                 plane_co=(0, 0, -.49), plane_no=(0, 0, 1), clear_inner=True)
    rim = [edge for edge in seam["geom_cut"] if isinstance(edge, bmesh.types.BMEdge) and edge.is_boundary]
    bmesh.ops.holes_fill(cut, edges=rim)
    cut.to_mesh(head.data)
    cut.free()
    return head


def spectator():
    upper = loft("Jacket", [
        (.40, .135, .18, -.03), (.57, .15, .20, -.05), (.77, .14, .24, -.09), (.85, .09, .12, -.09),
    ], ["Coat"], segments=12, exponent=.75)
    parts = [upper, ball("Head", (-.06, 0, .96), (.092, .081, .107), "SpectatorSkin", 12),
             ball("Hair", (-.075, 0, 1.02), (.095, .083, .060), "Hair", 12)]
    for side in (-1, 1):
        parts.append(rod("Arm", (-.055, side * .19, .74), (.11, side * .17, .50), .068, "Coat"))
        parts.append(ball("Hand", (.15, side * .17, .49), (.046, .036, .038), "SpectatorSkin", 10))
        parts.append(rod("Thigh", (-.03, side * .091, .40), (.37, side * .102, .37), .084, "Trousers"))
        parts.append(rod("Shin", (.36, side * .102, .40), (.50, side * .102, .04), .063, "Trousers"))
        parts.append(ball("Shoe", (.56, side * .102, .039), (.105, .062, .046), "Trousers", 10))
    return join("SM_Spectator", parts)


def recalculate_normals(obj):
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.mesh.normals_make_consistent(inside=False)
    bpy.ops.object.mode_set(mode="OBJECT")


def export_mesh(obj, output):
    recalculate_normals(obj)
    bpy.ops.export_scene.fbx(filepath=str(output / (obj.name + ".fbx")), use_selection=True,
                            axis_forward="X", axis_up="Z", object_types={"MESH"},
                            bake_anim=False, use_mesh_modifiers=True, add_leaf_bones=False)


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def rgba_image(name, rgb, path, non_color=False):
    height, width, _ = rgb.shape
    image = bpy.data.images.new(name, width=width, height=height, alpha=False)
    if non_color:
        image.colorspace_settings.name = "Non-Color"
    pixels = np.concatenate((rgb, np.ones((height, width, 1), dtype=np.float32)), axis=2)
    image.pixels.foreach_set(pixels.astype(np.float32).ravel())
    image.filepath_raw = str(path)
    image.file_format = "PNG"
    image.save()
    return image


def portrait(config, output):
    resolution = 768
    u, v = np.meshgrid(np.linspace(0, 1, resolution), np.linspace(0, 1, resolution))
    result = np.empty((resolution, resolution, 3), dtype=np.float32)
    result[:] = np.array([.74, .51, .42], dtype=np.float32)
    for view in config["views"]:
        photo = bpy.data.images.load(view["photo"], check_existing=False)
        width, height = photo.size
        rows = np.array(view["rows"], dtype=np.float32)
        x = np.interp(v, rows[:, 0], rows[:, 1]) + (u - .5) * np.interp(v, rows[:, 0], rows[:, 3])
        y = height - 1 - (np.interp(v, rows[:, 0], rows[:, 2]) + (u - .5) * view.get("tilt", 0))
        x, y = np.clip(x, 0, width - 1.01), np.clip(y, 0, height - 1.01)
        source = np.empty(width * height * 4, dtype=np.float32)
        photo.pixels.foreach_get(source)
        source = source.reshape(height, width, 4)[..., :3]
        ix, iy = x.astype(int), y.astype(int)
        tx, ty = (x - ix)[..., None], (y - iy)[..., None]
        rgb = (source[iy, ix] * (1 - tx) + source[iy, ix + 1] * tx) * (1 - ty)
        rgb += (source[iy + 1, ix] * (1 - tx) + source[iy + 1, ix + 1] * tx) * ty
        rgb = np.clip(rgb * np.array(view.get("gain", [1, 1, 1])), 0, 1)
        left, right, bottom, top = view.get("bounds", [.14, .86, .06, .9])
        x_radius, y_radius = (right - left) * .5, (top - bottom) * .5
        distance = np.hypot((u - left - x_radius) / x_radius, (v - bottom - y_radius) / y_radius)
        mask = 1 - smooth(.68, 1.0, distance)
        result = result * (1 - mask[..., None]) + rgb * mask[..., None]
        bpy.data.images.remove(photo)
    luminance = result @ np.array([.213, .715, .072])
    fy, fx = np.meshgrid(np.fft.fftfreq(resolution), np.fft.rfftfreq(resolution), indexing="ij")
    softened = np.fft.irfft2(np.fft.rfft2(luminance) * np.exp(-75 * (fy * fy + fx * fx)),
                            s=luminance.shape, axes=(0, 1))
    detail = luminance - softened
    dy, dx = np.gradient(detail)
    normal = np.stack((-dx * 1.65, -dy * 1.65, np.ones_like(detail)), axis=2)
    normal /= np.linalg.norm(normal, axis=2)[..., None]
    return (rgba_image("Private face albedo", result, output / "T_Portrait.png"),
            rgba_image("Private skin detail", normal * .5 + .5, output / "T_PortraitNormal.png", True))


def sculpt_head(head, profile):
    def bell(value, centre, spread):
        return math.exp(-((value - centre) / spread) ** 2)

    for vert in head.data.vertices:
        x, y, z = vert.co
        front = bell(x, .37, .31)
        jaw = bell(z, -.34, .15) * bell(x, .19, .40)
        chin = bell(z, -.43, .092) * bell(y, 0, .22) * front
        nose = bell(z, -.145, .10) * bell(y, 0, .16) * bell(x, .46, .10)
        bridge = bell(z, .015, .18) * bell(y, 0, .13) * front
        cheeks = bell(z, -.12, .17) * bell(abs(y), .29, .16) * front
        eyes = bell(z, -.002, .092) * bell(abs(y), .176, .105) * front
        vert.co = (x + profile.get("chin_depth", 0) * chin + profile.get("nose_depth", 0) * nose
                   + profile.get("bridge_depth", 0) * bridge + profile.get("cheek_depth", 0) * cheeks,
                   y * (1 + profile.get("jaw_width", 0) * jaw + profile.get("nose_width", 0) * nose),
                   z + profile.get("chin_height", 0) * chin + z * profile.get("lid_shape", 0) * eyes)
    head.data.update()


def groom(head, sweep):
    scalp = [poly for poly in head.data.polygons if head.data.materials[poly.material_index].name == "Hair" and poly.area > .00001]
    odds = np.array([poly.area for poly in scalp], dtype=np.float64)
    rng = np.random.default_rng(1408)
    vertices, faces = [], []
    for pick in rng.choice(len(scalp), size=2800, p=odds / odds.sum()):
        poly = scalp[pick]
        weights = rng.dirichlet(np.ones(len(poly.vertices)))
        root = sum((head.data.vertices[index].co * weight for index, weight in zip(poly.vertices, weights)), Vector())
        lift = Vector((root.x, root.y, root.z - .16)).normalized()
        height = rng.uniform(.025, .09) * (.44 + .90 * smooth(.25, .48, root.z))
        direction = (lift * .54 + Vector((-.41, sweep, .49))).normalized()
        half_width = direction.cross(lift).normalized() * rng.uniform(.0007, .0015)
        middle = root + direction * height * .54
        tip = root + direction * height + Vector((-.018, sweep * .042, 0))
        start = len(vertices)
        vertices.extend((root - half_width, root + half_width, middle + half_width * .51,
                         tip, middle - half_width * .51))
        faces.extend(((start, start + 1, start + 2, start + 4), (start + 4, start + 2, start + 3)))
    return mesh("Short brushed groom", vertices, faces, ["Hair"])


def studio_material(material, rgba, roughness, maps=None):
    material.use_nodes = True
    shader = material.node_tree.nodes.get("Principled BSDF")
    shader.inputs["Base Color"].default_value = (*rgba, 1)
    shader.inputs["Roughness"].default_value = roughness
    if maps:
        shader.inputs["Subsurface Weight"].default_value = .10
        albedo = material.node_tree.nodes.new("ShaderNodeTexImage")
        albedo.image = maps[0]
        material.node_tree.links.new(albedo.outputs["Color"], shader.inputs["Base Color"])
        detail = material.node_tree.nodes.new("ShaderNodeTexImage")
        detail.image = maps[1]
        normal = material.node_tree.nodes.new("ShaderNodeNormalMap")
        normal.inputs["Strength"].default_value = .38
        material.node_tree.links.new(detail.outputs["Color"], normal.inputs["Color"])
        material.node_tree.links.new(normal.outputs["Normal"], shader.inputs["Normal"])


def make_studio(head, maps, output):
    swatches = {"Skin": (.507, .224, .147), "Face": (.507, .224, .147), "Eye": (.72, .68, .59),
                "Iris": (.065, .04, .026), "Pupil": (.009, .008, .005), "Hair": (.024, .015, .010),
                "Jersey": (.016, .109, .159), "JerseyTrim": (.86, .43, .025)}
    shirt = jersey()
    shirt.name = "Ashfield club kit"
    shirt.scale = (1.45, 2.45, 1.11)
    shirt.location = (-.03, 0, -1.02)
    neck = loft("Neck", [(-.72, .268, .272, -.11), (-.55, .235, .237, -.105),
                         (-.39, .220, .220, -.08)], ["Skin"])
    for name, value in swatches.items():
        slot = bpy.data.materials.get(name)
        studio_material(slot, value, .29 if name in ("Eye", "Iris", "Pupil") else .68, maps if name == "Face" else None)

    bpy.ops.object.camera_add(location=(3.05, .58, .12))
    camera = bpy.context.object
    camera.rotation_euler = (Vector((.12, 0, -.10)) - camera.location).to_track_quat("-Z", "Y").to_euler()
    camera.data.type = "ORTHO"
    camera.data.ortho_scale = 1.56
    bpy.context.scene.camera = camera
    for location, power, size, tint in (((3, -1.5, 2), 310, 3.8, (1, .94, .88)),
                                        ((2.5, 2.8, .25), 90, 3, (.89, .94, 1)),
                                        ((-1.6, 1.8, 2.4), 170, 2.8, (1, .88, .75))):
        bpy.ops.object.light_add(type="AREA", location=location)
        light = bpy.context.object
        light.rotation_euler = (-light.location).to_track_quat("-Z", "Y").to_euler()
        light.data.energy = power
        light.data.size = size
        light.data.color = tint

    scene = bpy.context.scene
    scene.world = bpy.data.worlds.new("Ashfield studio")
    scene.world.use_nodes = True
    scene.world.node_tree.nodes["Background"].inputs[0].default_value = (.050, .058, .073, 1)
    scene.render.engine = "BLENDER_EEVEE_NEXT"
    scene.render.resolution_x = 760
    scene.render.resolution_y = 900
    scene.render.resolution_percentage = 100
    scene.render.filepath = str(output / "AshfieldFacePreview.png")
    bpy.ops.object.select_all(action="DESELECT")
    head.select_set(True)
    bpy.context.view_layer.objects.active = head
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type == "VIEW_3D":
                area.spaces.active.region_3d.view_perspective = "CAMERA"
                area.spaces.active.shading.type = "MATERIAL"
    bpy.ops.file.pack_all()
    bpy.ops.wm.save_as_mainfile(filepath=str(output / "AshfieldFace.blend"))
    bpy.ops.render.render(write_still=True)


def foley(output):
    rate = 32000
    rng = np.random.default_rng(2027)

    def clock(seconds):
        return np.arange(round(seconds * rate)) / rate

    def noise(t, low, high):
        hz = np.fft.rfftfreq(len(t), 1 / rate)
        rolloff = (1 - np.exp(-(hz / low) ** 2)) * np.exp(-(hz / high) ** 2)
        raw = np.fft.irfft(np.fft.rfft(rng.normal(size=len(t))) * rolloff, n=len(t))
        return raw / max(np.std(raw), .00001)

    def write(name, signal, peak):
        signal = signal * peak / max(np.max(np.abs(signal)), .00001)
        with wave.open(str(output / (name + ".wav")), "wb") as stream:
            stream.setparams((1, 2, rate, 0, "NONE", "not compressed"))
            stream.writeframes((signal * 32767).astype("<i2").tobytes())

    t = clock(.26)
    write("SW_Hurley", .63 * noise(t, 260, 3900) * np.exp(-t * 74)
          + .55 * np.sin(math.tau * 490 * t) * np.exp(-t * 42)
          + .28 * np.sin(math.tau * 185 * t) * np.exp(-t * 30), .88)
    t = clock(.14)
    write("SW_Bounce", .20 * noise(t, 160, 1650) * np.exp(-t * 47)
          + .65 * np.sin(math.tau * 125 * t) * np.exp(-t * 43), .67)
    t = clock(.33)
    write("SW_Post", .24 * noise(t, 400, 4200) * np.exp(-t * 82)
          + np.sin(math.tau * 860 * t) * np.exp(-t * 21)
          + .58 * np.sin(math.tau * 1520 * t) * np.exp(-t * 32), .85)
    t = clock(.21)
    write("SW_GrassStep", (1 - np.exp(-t * 160)) * (.34 * noise(t, 300, 3600) * np.exp(-t * 19)
          + .43 * np.sin(math.tau * 81 * t) * np.exp(-t * 26)), .72)

    t = clock(12)
    murmur = .28 * noise(t, 150, 920) + .13 * noise(t, 820, 2460)
    for i in range(21):
        voice = 1.0 + .32 * np.sin(math.tau * (4 + i % 8) * t / 12 + rng.uniform(0, math.tau))
        voice *= .58 + .42 * np.sin(math.tau * (11 + i % 7) * t / 12 + rng.uniform(0, math.tau)) ** 4
        murmur += .058 * voice * noise(t, 180 + i * 18, 660 + i * 26)
    write("SW_CrowdBed", murmur, .68)
    t = clock(2.6)
    lift = (1 - np.exp(-t * 14)) * np.exp(-t * 1.32) * (1 - smooth(2.05, 2.6, t))
    cheer = .35 * noise(t, 330, 2990) + .30 * noise(t, 120, 690)
    for _ in range(28):
        at = rng.uniform(.02, 1.75)
        cheer += .08 * (t > at) * np.exp(-np.maximum(t - at, 0) * 55) * noise(t, 650, 5400)
    write("SW_ScoreCrowd", cheer * lift, .88)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--head", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--reference", type=Path)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    args.out.mkdir(parents=True, exist_ok=True)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    for obj in [*kit(), human_head(args.head), spectator()]:
        export_mesh(obj, args.out)
    foley(args.out)
    if args.reference:
        private = args.out / "Private"
        private.mkdir(exist_ok=True)
        with args.reference.open(encoding="utf-8") as definition:
            reference = json.load(definition)
        bpy.ops.wm.read_factory_settings(use_empty=True)
        head = human_head(args.head)
        sculpt_head(head, reference.get("sculpt", {}))
        head = join("SM_LocalHead", [head, groom(head, reference.get("hair_sweep", .24))])
        export_mesh(head, private)
        make_studio(head, portrait(reference, private), private)
    print("Baked Ashfield meshes and audio.")


if __name__ == "__main__":
    main()
