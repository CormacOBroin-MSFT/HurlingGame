"""QA rendering helpers for the crowd kit: stitched multi-view sheets in Workbench (fast) or Cycles (finals).

``sheet(path, views, ...)`` renders every named view of the current scene and stitches them into one PNG. A view is
``(camera location, target, orthographic scale)``; ``figure_views`` builds the usual front / three-quarter / side / back set
for a figure that faces Blender -Y.
"""

import math
import os
import tempfile

import bpy
import numpy as np
from mathutils import Vector


def setup_scene(engine="workbench", size=(480, 720), background=(0.36, 0.38, 0.41), samples=32, color_type="MATERIAL"):
    scene = bpy.context.scene
    scene.render.resolution_x, scene.render.resolution_y = size
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "PNG"
    world = bpy.data.worlds.new("QAWorld") if scene.world is None else scene.world
    scene.world = world
    world.use_nodes = True
    world.node_tree.nodes.get("Background").inputs["Color"].default_value = (*background, 1)
    world.color = background
    if engine == "workbench":
        scene.render.engine = "BLENDER_WORKBENCH"
        scene.display.shading.light = "STUDIO"
        scene.display.shading.color_type = color_type
        scene.display.shading.show_cavity = True
        scene.view_settings.view_transform = "Standard"
    else:
        scene.render.engine = "CYCLES"
        scene.cycles.samples = samples
        scene.cycles.use_denoising = True
        scene.cycles.device = "CPU"
        scene.view_settings.view_transform = "Standard"
    return scene


def camera(name="QACam", ortho=None, lens=50.0, clip=(1.0, 60000.0)):
    data = bpy.data.cameras.new(name)
    data.clip_start, data.clip_end = clip
    if ortho:
        data.type, data.ortho_scale = "ORTHO", ortho
    else:
        data.lens = lens
    obj = bpy.data.objects.new(name, data)
    bpy.context.scene.collection.objects.link(obj)
    bpy.context.scene.camera = obj
    return obj


def aim(cam, location, target):
    cam.location = Vector(location)
    cam.rotation_euler = (Vector(target) - cam.location).to_track_quat("-Z", "Y").to_euler()


def figure_views(centre_z, height, distance=900.0, azimuths=(("front", 0), ("three_quarter", 40), ("side", 90), ("back", 180))):
    """View table for a figure facing -Y: azimuth 0 looks at the face, 90 at the character's left side."""
    views = {}
    for name, azimuth in azimuths:
        a = math.radians(azimuth)
        views[name] = ((math.sin(a) * distance, -math.cos(a) * distance, centre_z), (0, 0, centre_z), height * 1.12)
    return views


def daylight(sun_elevation=42.0, sun_rotation=210.0, sun_intensity=0.35, sun_size=6.0, exposure=0.0, dust=2.0):
    """Soft overcast-ish daylight: a Nishita sky with a broad sun disc, AgX tone mapping."""
    scene = bpy.context.scene
    world = bpy.data.worlds.new("Daylight")
    scene.world = world
    world.use_nodes = True
    nt = world.node_tree
    nt.nodes.clear()
    sky = nt.nodes.new("ShaderNodeTexSky")
    sky.sky_type = "NISHITA"
    sky.sun_elevation = math.radians(sun_elevation)
    sky.sun_rotation = math.radians(sun_rotation)
    sky.sun_intensity = sun_intensity
    sky.sun_size = math.radians(sun_size)
    sky.air_density, sky.dust_density = 1.0, dust
    bg = nt.nodes.new("ShaderNodeBackground")
    out = nt.nodes.new("ShaderNodeOutputWorld")
    nt.links.new(sky.outputs[0], bg.inputs[0])
    nt.links.new(bg.outputs[0], out.inputs[0])
    scene.view_settings.view_transform = "AgX"
    scene.view_settings.look = "None"
    scene.view_settings.exposure = exposure
    return world


def overcast(hdr_path, strength=1.0, rotation=0.0):
    """Flat overcast Irish daylight from a CC0 HDRI (Poly Haven overcast_soil_puresky); AgX tone mapping."""
    scene = bpy.context.scene
    world = bpy.data.worlds.new("Overcast")
    scene.world = world
    world.use_nodes = True
    nt = world.node_tree
    nt.nodes.clear()
    env = nt.nodes.new("ShaderNodeTexEnvironment")
    env.image = bpy.data.images.load(str(hdr_path))
    mapping = nt.nodes.new("ShaderNodeMapping")
    mapping.inputs["Rotation"].default_value[2] = math.radians(rotation)
    coords = nt.nodes.new("ShaderNodeTexCoord")
    nt.links.new(coords.outputs["Generated"], mapping.inputs["Vector"])
    nt.links.new(mapping.outputs["Vector"], env.inputs["Vector"])
    bg = nt.nodes.new("ShaderNodeBackground")
    bg.inputs["Strength"].default_value = strength
    out = nt.nodes.new("ShaderNodeOutputWorld")
    nt.links.new(env.outputs["Color"], bg.inputs["Color"])
    nt.links.new(bg.outputs["Background"], out.inputs["Surface"])
    scene.view_settings.view_transform = "AgX"
    scene.view_settings.look = "None"
    return world


def read_pixels(path):
    image = bpy.data.images.load(path)
    w, h = image.size
    pixels = np.empty(w * h * 4, dtype=np.float32)
    image.pixels.foreach_get(pixels)
    bpy.data.images.remove(image)
    return pixels.reshape(h, w, 4)


def write_pixels(path, array):
    h, w = array.shape[:2]
    image = bpy.data.images.new("sheet", w, h, alpha=True)
    image.pixels.foreach_set(np.ascontiguousarray(array, dtype=np.float32).reshape(-1))
    image.filepath_raw = str(path)
    image.file_format = "PNG"
    image.save()
    bpy.data.images.remove(image)


def sheet(path, views, columns=None):
    """Render each view ({name: (location, target, ortho_scale)}) and stitch them into one PNG."""
    scene = bpy.context.scene
    cam = camera(ortho=1.0)
    tiles = []
    folder = tempfile.mkdtemp(prefix="crowdqa_")
    for name, (location, target, scale) in views.items():
        cam.data.type = "ORTHO"
        cam.data.ortho_scale = scale
        aim(cam, location, target)
        out = os.path.join(folder, f"{name}.png")
        scene.render.filepath = out
        bpy.ops.render.render(write_still=True)
        tiles.append(read_pixels(out))
        os.remove(out)
    columns = columns or len(tiles)
    rows = [np.concatenate(tiles[i:i + columns], axis=1) for i in range(0, len(tiles), columns)]
    write_pixels(path, np.concatenate(rows[::-1], axis=0))
    os.rmdir(folder)
    bpy.data.objects.remove(cam)
