"""Render a contact sheet of the current .blend for visual QA (no GUI, no GPU needed).

    blender -b scene.blend --python Tools/RenderSheet.py -- --out sheet.png \
        --views front,left,back,three_quarter --frames 1,24 [--action NAME] [--engine workbench|eevee|cycles]

Rows are frames, columns are views. Views orbit the target; ``front`` looks at a character that faces -Y. Everything
is in centimetres (1 Blender unit = 1 cm). Hide objects with ``--hide a,b`` or show only some with ``--only a,b``.
"""

import argparse
import math
import sys

import bpy
import numpy as np
from mathutils import Vector

VIEWS = {
    "front": (0, 6), "left": (90, 6), "back": (180, 6), "right": (-90, 6), "three_quarter": (38, 10),
    "three_quarter_back": (145, 10), "top": (0, 85), "low": (25, -8),
}


def parse():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", required=True)
    parser.add_argument("--views", default="front,left")
    parser.add_argument("--frames", default="")
    parser.add_argument("--action", default="")
    parser.add_argument("--tile", type=int, default=480)
    parser.add_argument("--target", default="0,0,92")
    parser.add_argument("--distance", type=float, default=420)
    parser.add_argument("--lens", type=float, default=70)
    parser.add_argument("--ortho", type=float, default=0, help="orthographic scale in cm; 0 for perspective")
    parser.add_argument("--engine", default="workbench", choices=("workbench", "eevee", "cycles"))
    parser.add_argument("--samples", type=int, default=32)
    parser.add_argument("--hide", default="")
    parser.add_argument("--only", default="")
    parser.add_argument("--texture", action="store_true", help="workbench: show base-colour textures")
    parser.add_argument("--background", default="0.32,0.34,0.37")
    return parser.parse_args(sys.argv[sys.argv.index("--") + 1:])


def setup_scene(args):
    scene = bpy.context.scene
    scene.render.resolution_x = scene.render.resolution_y = args.tile
    scene.render.resolution_percentage = 100
    scene.render.film_transparent = False
    scene.view_settings.view_transform = "Standard"
    scene.view_settings.look = "None"
    world = bpy.data.worlds.new("SheetWorld") if scene.world is None else scene.world
    scene.world = world
    background = tuple(float(v) for v in args.background.split(","))
    world.use_nodes = True
    node = world.node_tree.nodes.get("Background")
    node.inputs["Color"].default_value = (*background, 1)
    node.inputs["Strength"].default_value = 1.0 if args.engine != "workbench" else 1.0
    world.color = background
    if args.engine == "workbench":
        scene.render.engine = "BLENDER_WORKBENCH"
        shading = scene.display.shading
        shading.light = "STUDIO"
        shading.color_type = "TEXTURE" if args.texture else "MATERIAL"
        shading.show_cavity = True
        shading.show_shadows = True
        shading.background_type = "WORLD"
        scene.render.image_settings.file_format = "PNG"
    else:
        scene.render.engine = "BLENDER_EEVEE_NEXT" if args.engine == "eevee" else "CYCLES"
        if args.engine == "cycles":
            scene.cycles.samples = args.samples
            scene.cycles.use_denoising = True
            scene.cycles.device = "CPU"
        sun = bpy.data.lights.new("SheetSun", "SUN")
        sun.energy, sun.angle = 3.2, math.radians(4)
        sun_obj = bpy.data.objects.new("SheetSun", sun)
        bpy.context.collection.objects.link(sun_obj)
        sun_obj.rotation_euler = (math.radians(55), 0, math.radians(-35))
        fill = bpy.data.lights.new("SheetFill", "AREA")
        fill.energy, fill.size = 60000, 250
        fill_obj = bpy.data.objects.new("SheetFill", fill)
        bpy.context.collection.objects.link(fill_obj)
        fill_obj.location = (-250, -300, 260)
        fill_obj.rotation_euler = (math.radians(65), 0, math.radians(-40))
    hidden = {name for name in args.hide.split(",") if name}
    only = {name for name in args.only.split(",") if name}
    for obj in bpy.data.objects:
        if obj.type in {"MESH", "CURVE", "ARMATURE"} and obj.name not in {"SheetSun", "SheetFill"}:
            if obj.name in hidden or (only and obj.name not in only):
                obj.hide_render = True
                obj.hide_viewport = True
            if obj.type == "ARMATURE":
                obj.hide_render = True
    camera_data = bpy.data.cameras.new("SheetCamera")
    camera = bpy.data.objects.new("SheetCamera", camera_data)
    bpy.context.collection.objects.link(camera)
    scene.camera = camera
    camera_data.lens = args.lens
    camera_data.clip_start, camera_data.clip_end = 5, 40000
    if args.ortho:
        camera_data.type = "ORTHO"
        camera_data.ortho_scale = args.ortho
    return scene, camera


def place_camera(camera, args, name):
    azimuth, elevation = VIEWS[name]
    az, el = math.radians(azimuth), math.radians(elevation)
    target = Vector(tuple(float(v) for v in args.target.split(",")))
    offset = Vector((math.sin(az) * math.cos(el), -math.cos(az) * math.cos(el), math.sin(el))) * args.distance
    camera.location = target + offset
    camera.rotation_euler = (target - camera.location).to_track_quat("-Z", "Y").to_euler()


def render_tile(scene, path):
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True)
    image = bpy.data.images.load(path)
    pixels = np.empty(len(image.pixels), dtype=np.float32)
    image.pixels.foreach_get(pixels)
    size = image.size[0]
    bpy.data.images.remove(image)
    return pixels.reshape(size, size, 4)


def main():
    args = parse()
    scene, camera = setup_scene(args)
    rig = bpy.data.objects.get("Armature")
    if args.action and rig is not None:
        rig.animation_data_create()
        rig.animation_data.action = bpy.data.actions[args.action]
    frames = [int(f) for f in args.frames.split(",") if f] or [scene.frame_current]
    views = [v for v in args.views.split(",") if v]
    rows = []
    import tempfile, os
    folder = tempfile.mkdtemp(prefix="sheet_")
    for frame in frames:
        scene.frame_set(frame)
        row = []
        for view in views:
            place_camera(camera, args, view)
            row.append(render_tile(scene, os.path.join(folder, f"{frame}_{view}.png")))
        rows.append(np.concatenate(row, axis=1))
    sheet = np.concatenate(rows[::-1], axis=0)  # Blender images are bottom-up, so reverse to keep frame order
    image = bpy.data.images.new("sheet", sheet.shape[1], sheet.shape[0], alpha=True)
    image.pixels.foreach_set(sheet.reshape(-1))
    image.filepath_raw = args.out
    image.file_format = "PNG"
    image.save()
    print(f"SHEET {args.out} {sheet.shape[1]}x{sheet.shape[0]}")


main()
