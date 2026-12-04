"""Cycles QA renders of the stadium: broadcast frame, aerial and detail close-ups (sky HDRI, simple green pitch)."""

import math
from pathlib import Path

import bpy
import numpy as np
from mathutils import Vector

import BuildStadiumConfig as C
from BuildPitchCommon import POST_HEIGHT

REPO = Path(__file__).resolve().parents[1]
HDRI_DIR = REPO / "Saved" / "Stadium" / "downloads" / "hdri"
GRASS_DIR = REPO / "Saved" / "Grass001-4K"
RENDER_DIR = REPO / "Saved" / "Stadium" / "renders"

PITCH = math.radians(21.0)
BROADCAST_TARGET = (0, -2200 + math.cos(PITCH) * 10000, 850 - math.sin(PITCH) * 10000)
DEFAULT_SKY = "kloofendal_48d_partly_cloudy_puresky_2k.hdr"

# name -> (location, target, horizontal fov degrees, (aspect w, aspect h))
VIEWS = {
    "broadcast": ((0, -2200, 850), BROADCAST_TARGET, 64, (16, 9)),
    "goal_broadcast": ((4300, -2200, 850), (7250, 400, 250), 64, (16, 9)),
    "goal_behind": ((6300, -1700, 300), (8700, 600, 300), 60, (16, 9)),
    "goal_side": ((7600, -3600, 220), (7600, 500, 360), 56, (3, 4)),
    "broadcast43": ((0, -2200, 850), BROADCAST_TARGET, 64, (4, 3)),
    "broadcast_right": ((4200, -2200, 850), (4200, -2200 + math.cos(PITCH) * 10000, 850 - math.sin(PITCH) * 10000), 64, (16, 9)),
    "broadcast_high": ((0, -2600, 1500), (0, 5000, 500), 64, (16, 9)),
    "aerial": ((-12500, -13500, 8500), (500, 2800, 300), 52, (16, 9)),
    "aerial_rear": ((-4000, 16500, 5200), (500, 5500, 700), 55, (16, 9)),
    "seats": ((500, 5180, 190), (900, 5950, 300), 62, (16, 9)),
    "stairs": ((-300, 5200, 140), (-380, 5900, 260), 58, (16, 9)),
    "truss": ((0, 5000, 420), (0, 6300, 1350), 80, (16, 9)),
    "roof_edge": ((-2000, 4700, 700), (-300, 5500, 1220), 55, (16, 9)),
    "hoarding": ((-1200, 4350, 170), (-300, 5090, 70), 55, (16, 9)),
    "hoarding_close": ((-250, 4880, 120), (-250, 5090, 80), 40, (16, 9)),
    "concrete": ((5200, 5110, 70), (5300, 5450, 45), 55, (16, 9)),
    "walkway": ((3200, 4350, 90), (2100, 5000, 40), 60, (16, 9)),
    "flood": ((6500, 3300, 900), (9400, 6600, 2900), 38, (3, 4)),
    "flood_head": ((8500, 5600, 3400), (9500, 6600, 3560), 45, (16, 9)),
    "dugout": ((700, 4500, 190), (1200, 4985, 110), 62, (16, 9)),
    "table": ((-1200, 4350, 170), (0, 4955, 80), 50, (16, 9)),
    "end_terrace": ((6200, -1500, 500), (9700, 1200, 250), 62, (16, 9)),
    "end_close": ((8000, -300, 170), (9100, 600, 250), 60, (16, 9)),
    "scoreboard": ((7300, -900, 330), (10700, 0, 1000), 52, (16, 9)),
    "flags": ((-3500, 4200, 600), (-1100, 5600, 1900), 55, (16, 9)),
    "rear": ((-3000, 14500, 700), (-1500, 8300, 700), 62, (16, 9)),
    "turnstiles": ((1500, 8100, 250), (3500, 9300, 150), 62, (16, 9)),
    "near_terrace": ((-1500, -4300, 180), (-1900, -5600, 150), 66, (16, 9)),
    "near_terrace_wide": ((3000, -3300, 420), (-2500, -5800, 200), 60, (16, 9)),
    "near_back": ((-2000, -8700, 400), (-1500, -6400, 300), 62, (16, 9)),
}


def setup_device(scene, device):
    cycles = scene.cycles
    if device == "GPU":
        try:
            prefs = bpy.context.preferences.addons["cycles"].preferences
            for kind in ("OPTIX", "CUDA"):
                try:
                    prefs.compute_device_type = kind
                    prefs.get_devices()
                    gpus = [d for d in prefs.devices if d.type == kind]
                    if gpus:
                        for d in prefs.devices:
                            d.use = d.type == kind
                        cycles.device = "GPU"
                        print("cycles device:", kind, [d.name for d in gpus])
                        return
                except Exception as error:  # noqa: BLE001
                    print("device", kind, "failed:", error)
        except Exception as error:  # noqa: BLE001
            print("GPU setup failed:", error)
    cycles.device = "CPU"
    print("cycles device: CPU")


def sun_alignment(hdri_path):
    """Return the (azimuth, elevation) of the brightest HDRI pixel as Blender equirect direction angles."""
    img = bpy.data.images.load(str(hdri_path), check_existing=True)
    w, h = img.size
    px = np.empty(w * h * 4, dtype=np.float32)
    img.pixels.foreach_get(px)
    lum = px.reshape(h, w, 4)[..., :3].sum(axis=2)
    iy, ix = np.unravel_index(np.argmax(lum), lum.shape)
    u, v = (ix + 0.5) / w, (iy + 0.5) / h
    phi = (u - 0.5) * 2 * math.pi
    elev = (v - 0.5) * math.pi
    # Cycles equirectangular: u = 0.5 - azimuth / 2pi, so azimuth = -phi
    direction = Vector((math.cos(phi) * math.cos(elev), -math.sin(phi) * math.cos(elev), math.sin(elev)))
    del px, lum
    return math.atan2(direction.y, direction.x), elev, float(direction.z)


def setup_world(args):
    scene = bpy.context.scene
    world = bpy.data.worlds.new("StadiumSky")
    scene.world = world
    world.use_nodes = True
    nt = world.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputWorld")
    bg = nt.nodes.new("ShaderNodeBackground")
    env = nt.nodes.new("ShaderNodeTexEnvironment")
    mapping = nt.nodes.new("ShaderNodeMapping")
    coord = nt.nodes.new("ShaderNodeTexCoord")
    overcast = args.lighting == "overcast"
    sky_name = "overcast_soil_puresky_2k.hdr" if overcast and args.sky == DEFAULT_SKY else args.sky
    path = HDRI_DIR / sky_name
    env.image = bpy.data.images.load(str(path), check_existing=True)
    az, el, _ = sun_alignment(path)
    # the game's sun travels toward (+0.24, +0.52, -0.82) in Blender axes: it sits behind the near stand, low on the left
    want = math.atan2(-0.52, -0.24)
    mapping.inputs["Rotation"].default_value = (0, 0, az - want)
    nt.links.new(coord.outputs["Generated"], mapping.inputs["Vector"])
    nt.links.new(mapping.outputs[0], env.inputs["Vector"])
    nt.links.new(env.outputs[0], bg.inputs["Color"])
    nt.links.new(bg.outputs[0], out.inputs["Surface"])
    if overcast:
        # flat grey-white Irish daylight: a diffuse sky dome, no hard sun, just a faint directional hint for soft shadows
        bg.inputs["Strength"].default_value = 1.35
        sun = bpy.data.lights.new("SoftSun", "SUN")
        sun.energy = 0.55
        sun.angle = math.radians(18.0)
        sun.color = (0.96, 0.97, 1.0)
        sun_obj = bpy.data.objects.new("SoftSun", sun)
        scene.collection.objects.link(sun_obj)
        sun_obj.rotation_euler = Vector((0.2424, 0.5198, -0.8192)).to_track_quat("-Z", "Y").to_euler()
        print(f"sky {sky_name}: overcast, soft sun hint added")
        return
    bg.inputs["Strength"].default_value = 0.6
    # explicit sun matching the game's directional light (travels toward +X, +Y(blender), down): sits behind the near stand
    sun = bpy.data.lights.new("GameSun", "SUN")
    sun.energy = 3.2
    sun.angle = math.radians(0.9)
    sun.color = (1.0, 0.96, 0.9)
    sun_obj = bpy.data.objects.new("GameSun", sun)
    scene.collection.objects.link(sun_obj)
    travel = Vector((0.2424, 0.5198, -0.8192))
    sun_obj.rotation_euler = travel.to_track_quat("-Z", "Y").to_euler()
    print(f"sky {sky_name}: HDRI sun elevation {math.degrees(el):.1f} deg, rotated {math.degrees(az - want):.1f} deg; game sun added")


def reference_goal(tex_dir, side=1):
    """QA-only stand-ins for the pitch kit's hurling goal (H-posts) and ball-stop net frame, to check clearances and the
    composition behind the goal. Dimensions from the game: inter-county posts, 650 cm apart (inner faces), 14 cm round,
    crossbar underside at 250 cm; net 200 cm deep; ball-stop poles at x = 7,875, 2,460 cm apart and 905 cm high.  Not exported."""
    white = bpy.data.materials.new("QAGoalWhite")
    white.diffuse_color = (0.85, 0.85, 0.83, 1)
    white.use_nodes = True
    white.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.78, 0.78, 0.76, 1)
    white.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.42
    green = bpy.data.materials.new("QABallStop")
    green.use_nodes = True
    green.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.08, 0.12, 0.09, 1)
    green.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.8

    def netting(name, tile_cm, colour):
        mat = bpy.data.materials.new(name)
        mat.use_nodes = True
        nt = mat.node_tree
        nt.nodes.clear()
        out = nt.nodes.new("ShaderNodeOutputMaterial")
        mix = nt.nodes.new("ShaderNodeMixShader")
        trans = nt.nodes.new("ShaderNodeBsdfTransparent")
        diffuse = nt.nodes.new("ShaderNodeBsdfDiffuse")
        diffuse.inputs["Color"].default_value = (*colour, 1.0)
        tex = nt.nodes.new("ShaderNodeTexImage")
        tex.image = bpy.data.images.load(str(Path(tex_dir) / "T_Stadium_ChainLink_M.png"), check_existing=True)
        tex.image.colorspace_settings.name = "Non-Color"
        tex.extension = "REPEAT"
        uvmap = nt.nodes.new("ShaderNodeUVMap")
        mapping = nt.nodes.new("ShaderNodeMapping")
        mapping.inputs["Scale"].default_value = (100.0 / tile_cm, 100.0 / tile_cm, 1)
        nt.links.new(uvmap.outputs[0], mapping.inputs["Vector"])
        nt.links.new(mapping.outputs[0], tex.inputs["Vector"])
        nt.links.new(tex.outputs["Alpha"], mix.inputs[0])
        nt.links.new(trans.outputs[0], mix.inputs[1])
        nt.links.new(diffuse.outputs[0], mix.inputs[2])
        nt.links.new(mix.outputs[0], out.inputs[0])
        return mat

    goal_net = netting("QAGoalNet", 100.0, (0.82, 0.82, 0.8))
    stop_net = netting("QABallStopNet", 390.0, (0.05, 0.09, 0.06))

    def cylinder(x, y, z0, z1, r, mat):
        bpy.ops.mesh.primitive_cylinder_add(radius=r, depth=z1 - z0, vertices=16, location=(x, y, (z0 + z1) / 2))
        o = bpy.context.active_object
        o.data.materials.append(mat)
        return o

    def box(x0, x1, y0, y1, z0, z1, mat):
        bpy.ops.mesh.primitive_cube_add(size=1, location=((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2))
        o = bpy.context.active_object
        o.scale = (abs(x1 - x0), abs(y1 - y0), abs(z1 - z0))
        o.data.materials.append(mat)
        return o

    def panel(p, mat, w, h):
        """Quad from 4 corner points with UV in net-metres."""
        mesh = bpy.data.meshes.new("QAPanel")
        mesh.from_pydata([tuple(c) for c in p], [], [(0, 1, 2, 3)])
        mesh.uv_layers.new(name="UVMap")
        for loop, uv in zip(mesh.loops, [(0, 0), (w * 0.01, 0), (w * 0.01, h * 0.01), (0, h * 0.01)]):
            mesh.uv_layers[0].data[loop.index].uv = uv
        obj = bpy.data.objects.new("QAPanel", mesh)
        bpy.context.scene.collection.objects.link(obj)
        obj.data.materials.append(mat)
        return obj

    gx = side * C.GOAL_X
    for sy in (-1, 1):
        cylinder(gx + side * 7.0, sy * 332.0, 0.0, POST_HEIGHT, 7.0, white)
    box(gx, gx + side * 14.0, -332.0, 332.0, 250.0, 264.0, white)
    depth = 200.0
    front, back = gx + side * 14.0, gx + side * (14.0 + depth)
    top = 264.0
    panel([(back, -325, 0), (back, 325, 0), (back, 325, top), (back, -325, top)], goal_net, 650, top)
    panel([(front, -325, top), (back, -325, top), (back, 325, top), (front, 325, top)], goal_net, depth, 650)
    for sy in (-1, 1):
        panel([(front, sy * 325, 0), (back, sy * 325, 0), (back, sy * 325, top), (front, sy * 325, top)], goal_net, depth, top)
    # ball-stop frame: two square poles and a dark net between them
    sx = side * C.BALLSTOP_X
    for sy in (-1, 1):
        box(sx - 6.5, sx + 6.5, sy * 1230.0 - 6.5, sy * 1230.0 + 6.5, 0.0, 905.0, white)
    panel([(sx, -1230, 0), (sx, 1230, 0), (sx, 1230, 905), (sx, -1230, 905)], stop_net, 2460, 905)


def line(x0, y0, x1, y1, w=10.0):
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    bpy.ops.mesh.primitive_plane_add(size=1, location=(cx, cy, 0.25))
    o = bpy.context.active_object
    o.scale = (abs(x1 - x0) + (w if x1 == x0 else 0), abs(y1 - y0) + (w if y1 == y0 else 0), 1)
    o.data.materials.append(LINE_MATERIAL)
    return o


def add_pitch():
    global LINE_MATERIAL
    # grass material: ambientCG Grass001 (render only) with mowing stripes
    mat = bpy.data.materials.new("PitchGrass")
    mat.use_nodes = True
    nt = mat.node_tree
    bsdf = nt.nodes["Principled BSDF"]
    coord = nt.nodes.new("ShaderNodeNewGeometry")
    mapping = nt.nodes.new("ShaderNodeMapping")
    mapping.inputs["Scale"].default_value = (1 / 140.0, 1 / 140.0, 1)
    tex = nt.nodes.new("ShaderNodeTexImage")
    colour = GRASS_DIR / "Grass001_4K-JPG_Color.jpg"
    if colour.exists():
        tex.image = bpy.data.images.load(str(colour), check_existing=True)
    nt.links.new(coord.outputs["Position"], mapping.inputs["Vector"])
    nt.links.new(mapping.outputs[0], tex.inputs["Vector"])
    sep = nt.nodes.new("ShaderNodeSeparateXYZ")
    nt.links.new(coord.outputs["Position"], sep.inputs[0])
    stripe = nt.nodes.new("ShaderNodeMath")
    stripe.operation = "PINGPONG"
    nt.links.new(sep.outputs[0], stripe.inputs[0])
    stripe.inputs[1].default_value = 1036.0
    shade = nt.nodes.new("ShaderNodeMath")
    shade.operation = "MULTIPLY_ADD"
    nt.links.new(stripe.outputs[0], shade.inputs[0])
    shade.inputs[1].default_value = 0.00022
    shade.inputs[2].default_value = 0.82
    mixc = nt.nodes.new("ShaderNodeMix")
    mixc.data_type = "RGBA"
    mixc.blend_type = "MULTIPLY"
    mixc.inputs[0].default_value = 1.0
    nt.links.new(tex.outputs[0], mixc.inputs[6])
    vm = nt.nodes.new("ShaderNodeVectorMath")
    vm.operation = "SCALE"
    nt.links.new(shade.outputs[0], vm.inputs["Scale"])
    vm.inputs[0].default_value = (1, 1, 1)
    nt.links.new(vm.outputs[0], mixc.inputs[7])
    nt.links.new(mixc.outputs[2], bsdf.inputs["Base Color"])
    bsdf.inputs["Roughness"].default_value = 0.75
    LINE_MATERIAL = bpy.data.materials.new("Chalk")
    LINE_MATERIAL.diffuse_color = (0.8, 0.8, 0.78, 1)
    LINE_MATERIAL.use_nodes = True
    LINE_MATERIAL.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.75, 0.75, 0.72, 1)
    for name, loc, size in (("PitchSurface", (0, 0, 0), (C.KERB_X0 * 2, C.KERB_Y0 * 2)),):
        bpy.ops.mesh.primitive_plane_add(size=1, location=loc)
        o = bpy.context.active_object
        o.name = name
        o.scale = (size[0], size[1], 1)
        o.data.materials.append(mat)
    # the wider ground that fills everything outside the perimeter
    ground = bpy.data.materials.new("OuterGround")
    ground.use_nodes = True
    ground.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.09, 0.15, 0.06, 1)
    ground.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.9
    bpy.ops.mesh.primitive_plane_add(size=1, location=(0, 0, -2.0))
    g = bpy.context.active_object
    g.name = "OuterGround"
    g.scale = (80000, 80000, 1)
    g.data.materials.append(ground)
    gx, gy = C.GOAL_X, C.TOUCH_Y
    line(-gx, -gy, gx, -gy)
    line(-gx, gy, gx, gy)
    line(-gx, -gy, -gx, gy)
    line(gx, -gy, gx, gy)
    for x in (0, 1300 - gx, 2000 - gx, 4500 - gx, 6500 - gx, gx - 1300, gx - 2000, gx - 4500, gx - 6500):
        line(x, -gy, x, gy)


def setup_cycles(args, aspect):
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    cy = scene.cycles
    cy.samples = args.samples
    cy.use_adaptive_sampling = True
    cy.adaptive_threshold = 0.02
    cy.use_denoising = True
    cy.denoiser = "OPENIMAGEDENOISE"
    cy.max_bounces = 6
    cy.diffuse_bounces = 3
    cy.glossy_bounces = 4
    cy.transmission_bounces = 4
    cy.transparent_max_bounces = 8
    scene.render.resolution_x = args.width
    scene.render.resolution_y = int(round(args.width * aspect[1] / aspect[0]))
    scene.render.resolution_percentage = 100
    scene.view_settings.view_transform = "AgX"
    scene.view_settings.look = "None"
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_depth = "8"
    setup_device(scene, args.device)


def render_views(args, out, names):
    RENDER_DIR.mkdir(parents=True, exist_ok=True)
    scene = bpy.context.scene
    setup_world(args)
    add_pitch()
    reference_goal(Path(out) / "Textures", side=1)
    reference_goal(Path(out) / "Textures", side=-1)
    hidden = bpy.data.objects.get("SM_Stadium_Floodlight")
    if hidden:
        hidden.hide_render = True
        hidden.hide_viewport = True
    cam_data = bpy.data.cameras.new("QA")
    cam_data.sensor_fit = "HORIZONTAL"
    cam_data.clip_start, cam_data.clip_end = 5.0, 200000.0
    cam = bpy.data.objects.new("QA", cam_data)
    scene.collection.objects.link(cam)
    scene.camera = cam
    for name in names:
        loc, target, fov, aspect = VIEWS[name]
        setup_cycles(args, aspect)
        cam_data.angle = math.radians(fov)
        cam.location = loc
        cam.rotation_euler = (Vector(target) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
        scene.render.filepath = str(RENDER_DIR / f"{name}.png")
        bpy.ops.render.render(write_still=True)
        print("rendered", scene.render.filepath)
