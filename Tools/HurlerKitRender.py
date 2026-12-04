"""Headless review renders for the Ashfield hurler kit (Blender 4.5, run with --background).

    blender -b scene.blend --python Tools/HurlerKitRender.py -- --out sheet.png --views front,left --engine workbench

Views are ``name`` presets or ``az:el:dist[:lens[:tx,ty,tz]]``.  Azimuth 0 looks at a character that faces -Y (so the
camera sits at -Y); 90 is the character's left (+X).  Everything is centimetres.  ``--pose NAME`` applies a pose from
HurlerKitPoses before rendering; several ``--pose a,b`` give one row per pose.  Use ``--hide``/``--only`` to filter
object names and ``--wire`` for a topology overlay (workbench only).
"""

import argparse
import math
import os
import sys
import tempfile
from pathlib import Path

import bpy
import numpy as np
from mathutils import Vector

sys.path.insert(0, str(Path(__file__).resolve().parent))

PRESETS = {
    "front": (0, 5, 420, 70, (0, 0, 92)), "left": (90, 5, 420, 70, (0, 0, 92)), "back": (180, 5, 420, 70, (0, 0, 92)),
    "right": (-90, 5, 420, 70, (0, 0, 92)), "three_quarter": (38, 9, 420, 70, (0, 0, 92)),
    "three_quarter_back": (145, 9, 420, 70, (0, 0, 92)),
    "head_front": (0, 3, 95, 85, (0, -6, 170)), "head_left": (90, 3, 95, 85, (0, -6, 170)),
    "head_three_quarter": (35, 6, 95, 85, (0, -6, 170)), "head_back": (180, 3, 95, 85, (0, -6, 170)),
    "head_top": (0, 70, 95, 85, (0, -6, 170)),
    "boots": (35, 18, 140, 70, (0, -10, 12)), "boots_side": (90, 8, 130, 70, (20, -10, 10)),
    "boots_top": (0, 70, 140, 70, (0, -10, 8)),
    "hands": (30, 15, 110, 70, (-45, -25, 108)), "hands_l": (-30, 15, 90, 70, (50, -26, 106)),
    "torso": (20, 6, 190, 70, (0, 0, 125)), "legs": (30, 5, 210, 70, (0, 0, 52)),
    "broadcast": (62, 4, 2300, 38, (0, 0, 92)),
}


def parse():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", required=True)
    parser.add_argument("--views", default="front,left")
    parser.add_argument("--pose", default="")
    parser.add_argument("--tile", type=int, default=480)
    parser.add_argument("--tile-h", type=int, default=0)
    parser.add_argument("--engine", default="workbench", choices=("workbench", "eevee", "cycles"))
    parser.add_argument("--samples", type=int, default=32)
    parser.add_argument("--hide", default="")
    parser.add_argument("--only", default="")
    parser.add_argument("--texture", action="store_true")
    parser.add_argument("--wire", action="store_true")
    parser.add_argument("--background", default="0.32,0.34,0.37")
    parser.add_argument("--sun", type=float, default=3.2)
    parser.add_argument("--gpu", action="store_true")
    parser.add_argument("--sky", action="store_true", help="cycles/eevee: physically based sky instead of flat world")
    parser.add_argument("--ground", action="store_true", help="add a grass-coloured ground plane at z=0")
    parser.add_argument("--hair-quality", action="store_true")
    parser.add_argument("--checker", action="store_true")
    parser.add_argument("--grid", type=int, default=1, help="poses per sheet row")
    return parser.parse_args(sys.argv[sys.argv.index("--") + 1:])


def enable_gpu(scene):
    prefs = bpy.context.preferences.addons["cycles"].preferences
    for kind in ("OPTIX", "CUDA"):
        try:
            prefs.compute_device_type = kind
            prefs.get_devices()
            gpus = [d for d in prefs.devices if d.type == kind]
            if gpus:
                for d in prefs.devices:
                    d.use = d.type == kind
                scene.cycles.device = "GPU"
                return kind
        except Exception:  # noqa: BLE001
            continue
    scene.cycles.device = "CPU"
    return "CPU"


def setup_scene(args):
    scene = bpy.context.scene
    tile_h = args.tile_h or args.tile
    scene.render.resolution_x, scene.render.resolution_y = args.tile, tile_h
    scene.render.resolution_percentage = 100
    scene.render.film_transparent = False
    scene.view_settings.view_transform = "Standard" if args.engine == "workbench" else "AgX"
    scene.view_settings.look = "None"
    scene.render.image_settings.file_format = "PNG"
    background = tuple(float(v) for v in args.background.split(","))
    world = bpy.data.worlds.new("ReviewWorld")
    scene.world = world
    world.use_nodes = True
    nodes = world.node_tree.nodes
    node = nodes.get("Background")
    node.inputs["Color"].default_value = (*background, 1)
    node.inputs["Strength"].default_value = 1.0
    world.color = background
    if args.engine == "workbench":
        scene.render.engine = "BLENDER_WORKBENCH"
        shading = scene.display.shading
        shading.light = "STUDIO"
        shading.color_type = "TEXTURE" if args.texture else "MATERIAL"
        shading.show_cavity = True
        shading.show_shadows = True
        shading.background_type = "WORLD"
        scene.display.render_aa = "8"
        scene.view_settings.view_transform = "Standard"
    else:
        scene.render.engine = "BLENDER_EEVEE_NEXT" if args.engine == "eevee" else "CYCLES"
        if args.engine == "cycles":
            scene.cycles.samples = args.samples
            scene.cycles.use_denoising = True
            scene.cycles.denoiser = "OPENIMAGEDENOISE"
            if args.gpu:
                print("CYCLES DEVICE", enable_gpu(scene))
            else:
                scene.cycles.device = "CPU"
            scene.cycles.max_bounces = 6
            scene.cycles.diffuse_bounces = 3
            scene.cycles.glossy_bounces = 3
            scene.cycles.transmission_bounces = 4
            scene.cycles.transparent_max_bounces = 8
            scene.cycles.sample_clamp_indirect = 8
        if args.sky:
            sky = nodes.new("ShaderNodeTexSky")
            sky.sky_type = "NISHITA"
            sky.sun_elevation = math.radians(48)
            sky.sun_rotation = math.radians(210)
            sky.sun_size = math.radians(0.6)
            sky.sun_intensity = 1.0
            sky.air_density = 1.0
            sky.dust_density = 1.0
            world.node_tree.links.new(sky.outputs["Color"], node.inputs["Color"])
            node.inputs["Strength"].default_value = 1.0
        else:
            sun = bpy.data.lights.new("ReviewSun", "SUN")
            sun.energy, sun.angle = args.sun, math.radians(4)
            sun_obj = bpy.data.objects.new("ReviewSun", sun)
            bpy.context.collection.objects.link(sun_obj)
            sun_obj.rotation_euler = (math.radians(55), 0, math.radians(-35))
            fill = bpy.data.lights.new("ReviewFill", "AREA")
            fill.energy, fill.size = 60000, 250
            fill_obj = bpy.data.objects.new("ReviewFill", fill)
            bpy.context.collection.objects.link(fill_obj)
            fill_obj.location = (-250, -300, 260)
            fill_obj.rotation_euler = (math.radians(65), 0, math.radians(-40))
    if args.ground:
        bpy.ops.mesh.primitive_plane_add(size=6000, location=(0, 0, 0))
        ground = bpy.context.object
        ground.name = "ReviewGround"
        mat = bpy.data.materials.new("ReviewGround")
        mat.use_nodes = True
        mat.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.05, 0.16, 0.04, 1)
        mat.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.9
        ground.data.materials.append(mat)
    hidden = {n for n in args.hide.split(",") if n}
    only = {n for n in args.only.split(",") if n}
    for obj in bpy.data.objects:
        if obj.type in {"MESH", "CURVE", "ARMATURE"} and not obj.name.startswith("Review"):
            if obj.name in hidden or (only and obj.name not in only and obj.type != "ARMATURE"):
                obj.hide_render = True
                obj.hide_viewport = True
            if obj.type == "ARMATURE":
                obj.hide_render = True
    camera_data = bpy.data.cameras.new("ReviewCamera")
    camera = bpy.data.objects.new("ReviewCamera", camera_data)
    bpy.context.collection.objects.link(camera)
    scene.camera = camera
    camera_data.clip_start, camera_data.clip_end = 3, 40000
    camera_data.sensor_width = 36
    return scene, camera


def view_spec(token):
    if token in PRESETS:
        return PRESETS[token]
    parts = token.split(":")
    az, el, dist = float(parts[0]), float(parts[1]), float(parts[2])
    lens = float(parts[3]) if len(parts) > 3 else 70
    target = tuple(float(v) for v in parts[4].replace(";", ",").split(",")) if len(parts) > 4 else (0, 0, 92)
    return az, el, dist, lens, target


def place_camera(camera, spec):
    azimuth, elevation, distance, lens, target = spec
    az, el = math.radians(azimuth), math.radians(elevation)
    target = Vector(target)
    offset = Vector((math.sin(az) * math.cos(el), -math.cos(az) * math.cos(el), math.sin(el))) * distance
    camera.location = target + offset
    camera.rotation_euler = (target - camera.location).to_track_quat("-Z", "Y").to_euler()
    camera.data.lens = lens


def add_wire(scene):
    for obj in list(bpy.data.objects):
        if obj.type == "MESH" and not obj.hide_render and not obj.name.startswith("Review"):
            copy = obj.copy()
            copy.data = obj.data
            copy.name = "ReviewWire_" + obj.name
            bpy.context.collection.objects.link(copy)
            copy.modifiers.clear()
            if obj.parent:
                copy.parent = obj.parent
            for m in obj.modifiers:
                if m.type == "ARMATURE":
                    n = copy.modifiers.new("Armature", "ARMATURE")
                    n.object = m.object
            w = copy.modifiers.new("ReviewWire", "WIREFRAME")
            w.thickness = 0.05
            w.use_replace = True


def apply_checker():
    image = bpy.data.images.new("ReviewChecker", 2048, 2048, alpha=False)
    image.generated_type = "COLOR_GRID"
    for mat in bpy.data.materials:
        if not mat.use_nodes:
            mat.use_nodes = True
        nodes = mat.node_tree.nodes
        tex = nodes.new("ShaderNodeTexImage")
        tex.image = image
        nodes.active = tex
        shader = nodes.get("Principled BSDF")
        if shader is not None:
            mat.node_tree.links.new(tex.outputs["Color"], shader.inputs["Base Color"])


def render_tile(scene, path):
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True)
    image = bpy.data.images.load(path)
    pixels = np.empty(len(image.pixels), dtype=np.float32)
    image.pixels.foreach_get(pixels)
    w, h = image.size
    bpy.data.images.remove(image)
    return pixels.reshape(h, w, 4)


def main():
    args = parse()
    import HurlerKitPoses as poses
    scene, camera = setup_scene(args)
    if args.checker:
        args.texture = True
        scene.display.shading.color_type = "TEXTURE"
        apply_checker()
    if args.wire and args.engine == "workbench":
        add_wire(scene)
    rig = bpy.data.objects.get("Armature")
    views = [v for v in args.views.split(",") if v]
    pose_names = [p for p in args.pose.split(",") if p] or [""]
    folder = str(Path(args.out).resolve().parent / "_tiles")
    os.makedirs(folder, exist_ok=True)
    rows = []
    for pose in pose_names:
        if rig is not None:
            poses.apply_pose(rig, pose)
            bpy.context.view_layer.update()
        row = []
        for view in views:
            place_camera(camera, view_spec(view))
            row.append(render_tile(scene, os.path.join(folder, f"{pose or 'rest'}_{view.replace(':', '_')}.png")))
        rows.append(np.concatenate(row, axis=1))
    sheet_rows = rows
    if args.grid > 1:
        sheet_rows = []
        for i in range(0, len(rows), args.grid):
            chunk = rows[i:i + args.grid]
            while len(chunk) < args.grid:
                chunk.append(np.full_like(rows[0], 0.2))
            sheet_rows.append(np.concatenate(chunk, axis=1))
    sheet = np.concatenate(sheet_rows[::-1], axis=0)
    image = bpy.data.images.new("sheet", sheet.shape[1], sheet.shape[0], alpha=True)
    image.pixels.foreach_set(sheet.reshape(-1))
    image.filepath_raw = args.out
    image.file_format = "PNG"
    image.save()
    for name in os.listdir(folder):
        if name.endswith(".png"):
            os.remove(os.path.join(folder, name))
    print(f"SHEET {args.out} {sheet.shape[1]}x{sheet.shape[0]}")


if __name__ == "__main__":
    main()
