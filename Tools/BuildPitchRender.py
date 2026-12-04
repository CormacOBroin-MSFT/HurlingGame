"""Render review images of the PitchKit from a saved .blend (Blender 4.5, centimetres, pitch frame of the briefs).

    blender --background --factory-startup <kit.blend> --python Tools/BuildPitchRender.py -- --shot goalmouth \
        --out shot.png [--engine workbench|cycles] [--samples 64] [--res 1920x1080]

Shots are named presets (camera, target, lens in mm for a 36 mm sensor) so the acceptance views are reproducible;
``--cam x,y,z --target x,y,z --lens mm`` overrides them. A plain green ground plane gives context; use ``--ground
turf`` to use the baked turf textures when present. Cycles uses the physical sky with a low afternoon sun.
"""

import argparse
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import bpy  # noqa: E402
from mathutils import Vector  # noqa: E402

import BuildPitchCommon as C  # noqa: E402

# name: (camera, target, 35 mm-equivalent lens (mm) on a 36 mm sensor, description). Blender coordinates, cm.
# The broadcast camera uses a 64 degree horizontal field of view, i.e. a 28.8 mm lens on a 36 mm sensor.
LENS_64 = 36.0 / (2.0 * math.tan(math.radians(32.0)))
SHOTS = {
    "goalmouth_behind": ((7640, -560, 150), (7300, 20, 135), 30.0, "behind the +X goal: net sag, posts, backstop"),
    "goal_front": ((6900, -520, 175), (7300, 0, 150), 28.0, "from the pitch: posts, padding, net inside"),
    "goal_three_quarter": ((6700, -1350, 330), (7330, 30, 200), 30.0, "three-quarter view of the goal and net"),
    "goal_broadcast": ((3800, -2200, 850), (7300, 0, 220), LENS_64, "broadcast camera looking toward the +X goal"),
    "goal_and_stop": ((5900, -2300, 520), (7500, 100, 380), 26.0, "goal with the ball-stop net behind"),
    "post_base": ((7160, -420, 70), (7257, -332, 60), 40.0, "post base, padding, sleeve and flange"),
    "post_top": ((7080, -430, 480), (7257, -332, 255), 55.0, "crossbar junction, welds, clamps"),
    "net_macro": ((7330, 150, 230), (7464, 250, 190), 50.0, "net cords and knots up close"),
    "backstop_wide": ((7050, -1900, 420), (7875, -200, 430), 28.0, "ball-stop net with poles and folds"),
    "backstop_pole": ((7650, -1000, 120), (7875, -1230, 260), 45.0, "ball-stop pole base and straps"),
    "broadcast": ((0, -2200, 850), (0, -2200 + 1000 * math.cos(math.radians(21)), 850 - 1000 * math.sin(math.radians(21))),
                  LENS_64, "near-side broadcast camera, 21 degrees down"),
    "ball_macro": ((0, -26, 4), (0, 0, 0), 120.0, "sliotar macro"),
}


def setup_world(engine):
    scene = bpy.context.scene
    world = bpy.data.worlds.new("PitchWorld")
    scene.world = world
    world.use_nodes = True
    nodes, links = world.node_tree.nodes, world.node_tree.links
    nodes.clear()
    background = nodes.new("ShaderNodeBackground")
    output = nodes.new("ShaderNodeOutputWorld")
    if engine == "cycles":
        sky = nodes.new("ShaderNodeTexSky")
        sky.sky_type = "NISHITA"
        sky.sun_elevation = math.radians(34.0)
        sky.sun_rotation = math.radians(215.0)
        sky.sun_size = math.radians(0.8)
        sky.sun_intensity = 0.55
        sky.air_density, sky.dust_density = 1.0, 1.4
        links.new(sky.outputs["Color"], background.inputs["Color"])
        background.inputs["Strength"].default_value = 1.0
    else:
        background.inputs["Color"].default_value = (0.4, 0.5, 0.65, 1.0)
    links.new(background.outputs["Background"], output.inputs["Surface"])


def add_ground(kind):
    half = 9000.0
    mesh = bpy.data.meshes.new("Ground")
    cx, cy = 7250.0, 0.0
    verts = [(cx - half, cy - half, -0.8), (cx + half, cy - half, -0.8), (cx + half, cy + half, -0.8), (cx - half, cy + half, -0.8)]
    mesh.from_pydata(verts, [], [(0, 1, 2, 3)])
    layer = mesh.uv_layers.new(name="UVMap")
    tile = 170.0
    for loop, (x, y, _) in zip(mesh.loops, [verts[i] for i in (0, 1, 2, 3)]):
        layer.data[loop.index].uv = (x / tile, y / tile)
    ground = bpy.data.objects.new("Ground", mesh)
    bpy.context.collection.objects.link(ground)
    material = bpy.data.materials.new("GroundPreview")
    material.use_nodes = True
    nodes, links = material.node_tree.nodes, material.node_tree.links
    bsdf = nodes["Principled BSDF"]
    bsdf.inputs["Roughness"].default_value = 0.75
    colour = C.BUILD / "textures" / "T_PitchGrass_BC.png"
    normal = C.BUILD / "textures" / "T_PitchGrass_N.png"
    if colour.exists():
        tex = nodes.new("ShaderNodeTexImage")
        tex.image = bpy.data.images.load(str(colour))
        tex.image.colorspace_settings.name = "sRGB"
        links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
        if normal.exists():
            ntex = nodes.new("ShaderNodeTexImage")
            ntex.image = bpy.data.images.load(str(normal))
            ntex.image.colorspace_settings.name = "Non-Color"
            nmap = nodes.new("ShaderNodeNormalMap")
            links.new(ntex.outputs["Color"], nmap.inputs["Color"])
            links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])
    else:
        bsdf.inputs["Base Color"].default_value = (0.055, 0.12, 0.022, 1.0)
    ground.data.materials.append(material)
    return ground


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--shot", default="goalmouth_behind")
    parser.add_argument("--out", required=True)
    parser.add_argument("--engine", default="workbench", choices=("workbench", "cycles"))
    parser.add_argument("--samples", type=int, default=64)
    parser.add_argument("--res", default="1600x900")
    parser.add_argument("--cam", default="")
    parser.add_argument("--target", default="")
    parser.add_argument("--lens", type=float, default=0.0)
    parser.add_argument("--hide", default="")
    parser.add_argument("--no-ground", action="store_true")
    parser.add_argument("--threads", type=int, default=6)
    parser.add_argument("--exposure", type=float, default=0.0)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    scene = bpy.context.scene
    width, height = (int(v) for v in args.res.split("x"))
    scene.render.resolution_x, scene.render.resolution_y = width, height
    scene.render.resolution_percentage = 100
    scene.render.threads_mode = "FIXED"
    scene.render.threads = args.threads
    setup_world(args.engine)
    if not args.no_ground:
        add_ground("plane")
    camera_pos, target, lens, _ = SHOTS[args.shot]
    if args.cam:
        camera_pos = tuple(float(v) for v in args.cam.split("/"))
    if args.target:
        target = tuple(float(v) for v in args.target.split("/"))
    if args.lens:
        lens = args.lens
    camera_data = bpy.data.cameras.new("PitchCam")
    camera_data.lens = lens
    camera_data.sensor_width = 36.0
    camera_data.clip_start, camera_data.clip_end = 2.0, 90000.0
    camera = bpy.data.objects.new("PitchCam", camera_data)
    bpy.context.collection.objects.link(camera)
    camera.location = Vector(camera_pos)
    camera.rotation_euler = (Vector(target) - camera.location).to_track_quat("-Z", "Y").to_euler()
    scene.camera = camera
    for name in (n for n in args.hide.split(",") if n):
        if name in bpy.data.objects:
            bpy.data.objects[name].hide_render = True
    if args.engine == "workbench":
        sun = bpy.data.lights.new("Sun", "SUN")
        sun.energy = 4.0
        sun.angle = math.radians(0.8)
        sun_obj = bpy.data.objects.new("Sun", sun)
        bpy.context.collection.objects.link(sun_obj)
        sun_obj.rotation_euler = (math.radians(52.0), 0.0, math.radians(-110.0))
    scene.view_settings.view_transform = "AgX" if args.engine == "cycles" else "Standard"
    if args.engine == "cycles":
        scene.view_settings.look = "AgX - Medium High Contrast"
        scene.view_settings.exposure = args.exposure
    if args.engine == "cycles":
        scene.render.engine = "CYCLES"
        scene.cycles.samples = args.samples
        scene.cycles.use_denoising = True
        scene.cycles.device = "CPU"
        scene.cycles.max_bounces = 6
        scene.cycles.transparent_max_bounces = 16
    else:
        scene.render.engine = "BLENDER_WORKBENCH"
        scene.display.shading.light = "STUDIO"
        scene.display.shading.color_type = "MATERIAL"
        scene.display.shading.show_cavity = True
        scene.display.shading.show_shadows = True
    scene.render.image_settings.file_format = "PNG"
    scene.render.filepath = args.out
    bpy.ops.render.render(write_still=True)
    C.log(f"rendered {args.shot} -> {args.out}")


main()
