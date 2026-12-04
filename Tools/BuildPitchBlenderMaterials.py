"""Blender review materials for the PitchKit (Cycles / Workbench previews and the saved .blend).

These mirror the Unreal master materials closely enough to judge shape, scale and surface detail: they read the same
baked PNGs (never packed into the .blend), so the .blend stays small. Material names equal the Unreal slot names.
"""

import bpy

import BuildPitchCommon as C

TEXTURES = C.BUILD / "textures"


def _image(name, colour_space):
    path = TEXTURES / f"{name}.png"
    if not path.exists():
        return None
    existing = bpy.data.images.get(path.name)
    image = existing or bpy.data.images.load(str(path))
    image.colorspace_settings.name = colour_space
    if colour_space == "sRGB":
        image.alpha_mode = "CHANNEL_PACKED"
    return image


def _tex(nodes, links, name, colour_space, scale=(1.0, 1.0), location=(-600, 0)):
    image = _image(name, colour_space)
    if image is None:
        return None
    mapping = nodes.new("ShaderNodeMapping")
    mapping.inputs["Scale"].default_value = (scale[0], scale[1], 1.0)
    mapping.location = (location[0] - 400, location[1])
    coords = nodes.new("ShaderNodeTexCoord")
    coords.location = (location[0] - 600, location[1])
    links.new(coords.outputs["UV"], mapping.inputs["Vector"])
    node = nodes.new("ShaderNodeTexImage")
    node.image = image
    node.interpolation = "Cubic"
    node.location = location
    links.new(mapping.outputs["Vector"], node.inputs["Vector"])
    return node


def _principled(material):
    material.use_nodes = True
    nodes, links = material.node_tree.nodes, material.node_tree.links
    nodes.clear()
    output = nodes.new("ShaderNodeOutputMaterial")
    output.location = (600, 0)
    bsdf = nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.location = (300, 0)
    links.new(bsdf.outputs["BSDF"], output.inputs["Surface"])
    return nodes, links, bsdf, output


def _normal(nodes, links, tex, strength=1.0):
    node = nodes.new("ShaderNodeNormalMap")
    node.inputs["Strength"].default_value = strength
    node.location = (0, -300)
    links.new(tex.outputs["Color"], node.inputs["Color"])
    return node


def plain(name, colour, roughness=0.6, metallic=0.0):
    material = bpy.data.materials.get(name) or bpy.data.materials.new(name)
    nodes, links, bsdf, _ = _principled(material)
    bsdf.inputs["Base Color"].default_value = (*colour, 1.0)
    bsdf.inputs["Roughness"].default_value = roughness
    bsdf.inputs["Metallic"].default_value = metallic
    return material


def goal_paint(name):
    material = bpy.data.materials.get(name) or bpy.data.materials.new(name)
    nodes, links, bsdf, _ = _principled(material)
    bc = _tex(nodes, links, "T_GoalPaint_BC", "sRGB", scale=(2.0, 1.0), location=(-900, 300))
    nrm = _tex(nodes, links, "T_GoalPaint_N", "Non-Color", scale=(2.0, 1.0), location=(-900, -100))
    orm = _tex(nodes, links, "T_GoalPaint_ORM", "Non-Color", scale=(2.0, 1.0), location=(-900, -500))
    if bc is None:
        bsdf.inputs["Base Color"].default_value = (0.72, 0.72, 0.70, 1.0)
        bsdf.inputs["Roughness"].default_value = 0.4
        return material
    rust = nodes.new("ShaderNodeMix")
    rust.data_type = "RGBA"
    rust.location = (-100, 300)
    rust.inputs["B"].default_value = (0.12, 0.045, 0.02, 1.0)
    links.new(bc.outputs["Alpha"], rust.inputs["Factor"])
    links.new(bc.outputs["Color"], rust.inputs["A"])
    steel = nodes.new("ShaderNodeMix")
    steel.data_type = "RGBA"
    steel.location = (100, 300)
    steel.inputs["B"].default_value = (0.35, 0.36, 0.37, 1.0)
    split = nodes.new("ShaderNodeSeparateColor")
    split.location = (-500, -500)
    links.new(orm.outputs["Color"], split.inputs["Color"])
    links.new(split.outputs["Blue"], steel.inputs["Factor"])
    links.new(rust.outputs["Result"], steel.inputs["A"])
    links.new(steel.outputs["Result"], bsdf.inputs["Base Color"])
    links.new(split.outputs["Green"], bsdf.inputs["Roughness"])
    links.new(split.outputs["Blue"], bsdf.inputs["Metallic"])
    links.new(_normal(nodes, links, nrm).outputs["Normal"], bsdf.inputs["Normal"])
    bsdf.inputs["Coat Weight"].default_value = 0.25
    bsdf.inputs["Coat Roughness"].default_value = 0.2
    return material


def goal_padding(name):
    material = bpy.data.materials.get(name) or bpy.data.materials.new(name)
    nodes, links, bsdf, _ = _principled(material)
    bc = _tex(nodes, links, "T_GoalPad_BC", "sRGB", location=(-900, 300))
    nrm = _tex(nodes, links, "T_GoalPad_N", "Non-Color", location=(-900, -100))
    orm = _tex(nodes, links, "T_GoalPad_ORM", "Non-Color", location=(-900, -500))
    if bc is None:
        bsdf.inputs["Base Color"].default_value = (0.8, 0.5, 0.02, 1.0)
        return material
    links.new(bc.outputs["Color"], bsdf.inputs["Base Color"])
    split = nodes.new("ShaderNodeSeparateColor")
    split.location = (-500, -500)
    links.new(orm.outputs["Color"], split.inputs["Color"])
    links.new(split.outputs["Green"], bsdf.inputs["Roughness"])
    links.new(_normal(nodes, links, nrm, 1.0).outputs["Normal"], bsdf.inputs["Normal"])
    bsdf.inputs["Sheen Weight"].default_value = 0.3
    return material


def netting(name, texture, tile_uv=(1.0, 1.0), colour_fallback=(0.7, 0.7, 0.66)):
    material = bpy.data.materials.get(name) or bpy.data.materials.new(name)
    material.use_nodes = True
    nodes, links = material.node_tree.nodes, material.node_tree.links
    nodes.clear()
    output = nodes.new("ShaderNodeOutputMaterial")
    output.location = (700, 0)
    bsdf = nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.location = (300, 0)
    bsdf.inputs["Roughness"].default_value = 0.85
    bsdf.inputs["Specular IOR Level"].default_value = 0.25
    transparent = nodes.new("ShaderNodeBsdfTransparent")
    transparent.location = (300, -300)
    mix = nodes.new("ShaderNodeMixShader")
    mix.location = (520, 0)
    links.new(transparent.outputs["BSDF"], mix.inputs[1])
    links.new(bsdf.outputs["BSDF"], mix.inputs[2])
    links.new(mix.outputs["Shader"], output.inputs["Surface"])
    bc = _tex(nodes, links, f"{texture}_BC", "sRGB", scale=tile_uv, location=(-900, 200))
    nrm = _tex(nodes, links, f"{texture}_N", "Non-Color", scale=tile_uv, location=(-900, -250))
    if bc is None:
        bsdf.inputs["Base Color"].default_value = (*colour_fallback, 1.0)
        mix.inputs["Fac"].default_value = 0.15
    else:
        links.new(bc.outputs["Color"], bsdf.inputs["Base Color"])
        links.new(bc.outputs["Alpha"], mix.inputs["Fac"])
        links.new(_normal(nodes, links, nrm, 0.8).outputs["Normal"], bsdf.inputs["Normal"])
    material.blend_method = "HASHED" if hasattr(material, "blend_method") else None
    return material


def sliotar_leather(name, wear=0.0):
    material = bpy.data.materials.get(name) or bpy.data.materials.new(name)
    nodes, links, bsdf, _ = _principled(material)
    bc = _tex(nodes, links, "T_Sliotar_BC", "sRGB", location=(-900, 300))
    nrm = _tex(nodes, links, "T_Sliotar_N", "Non-Color", location=(-900, -100))
    orm = _tex(nodes, links, "T_Sliotar_ORM", "Non-Color", location=(-900, -500))
    if bc is None:
        bsdf.inputs["Base Color"].default_value = (0.75, 0.72, 0.65, 1.0)
        return material
    links.new(bc.outputs["Color"], bsdf.inputs["Base Color"])
    split = nodes.new("ShaderNodeSeparateColor")
    split.location = (-500, -500)
    links.new(orm.outputs["Color"], split.inputs["Color"])
    links.new(split.outputs["Green"], bsdf.inputs["Roughness"])
    links.new(_normal(nodes, links, nrm, 1.0).outputs["Normal"], bsdf.inputs["Normal"])
    bsdf.inputs["Specular IOR Level"].default_value = 0.45
    bsdf.inputs["Coat Weight"].default_value = 0.12
    bsdf.inputs["Coat Roughness"].default_value = 0.25
    if wear > 0.0:
        stain = _tex(nodes, links, "T_Sliotar_Wear_M", "Non-Color", location=(-900, -900))
        sep = nodes.new("ShaderNodeSeparateColor")
        sep.location = (-500, -900)
        links.new(stain.outputs["Color"], sep.inputs["Color"])
        green = nodes.new("ShaderNodeMix")
        green.data_type = "RGBA"
        green.location = (-100, 300)
        green.inputs["B"].default_value = (0.020, 0.075, 0.012, 1.0)
        mult = nodes.new("ShaderNodeMath")
        mult.operation = "MULTIPLY"
        mult.inputs[1].default_value = min(1.0, wear * 1.4)
        links.new(sep.outputs["Red"], mult.inputs[0])
        links.new(mult.outputs["Value"], green.inputs["Factor"])
        links.new(bc.outputs["Color"], green.inputs["A"])
        dirt = nodes.new("ShaderNodeMix")
        dirt.data_type = "RGBA"
        dirt.location = (100, 300)
        dirt.inputs["B"].default_value = (0.045, 0.030, 0.020, 1.0)
        dmult = nodes.new("ShaderNodeMath")
        dmult.operation = "MULTIPLY"
        dmult.inputs[1].default_value = wear * 0.5
        links.new(sep.outputs["Blue"], dmult.inputs[0])
        links.new(dmult.outputs["Value"], dirt.inputs["Factor"])
        links.new(green.outputs["Result"], dirt.inputs["A"])
        links.new(dirt.outputs["Result"], bsdf.inputs["Base Color"])
        rough_add = nodes.new("ShaderNodeMath")
        rough_add.operation = "ADD"
        rough_add.inputs[1].default_value = 0.18 * wear
        links.new(split.outputs["Green"], rough_add.inputs[0])
        links.new(rough_add.outputs["Value"], bsdf.inputs["Roughness"])
    return material


def build_all():
    """Create every review material (idempotent); returns {name: material}."""
    made = {
        "MI_Sliotar_Leather": sliotar_leather("MI_Sliotar_Leather"),
        "MI_Sliotar_Rib": plain("MI_Sliotar_Rib", (0.030, 0.028, 0.030), 0.52),
        "MI_Sliotar_Thread": plain("MI_Sliotar_Thread", (0.58, 0.54, 0.44), 0.85),
        "MI_GoalPaint_White": goal_paint("MI_GoalPaint_White"),
        "MI_BackstopPaint_DarkSteel": plain("MI_BackstopPaint_DarkSteel", (0.055, 0.058, 0.062), 0.48),
        "MI_GoalPadding_Yellow": goal_padding("MI_GoalPadding_Yellow"),
        "MI_GoalHardware_Galvanised": plain("MI_GoalHardware_Galvanised", (0.62, 0.64, 0.66), 0.34, 1.0),
        "MI_GoalRubber_Black": plain("MI_GoalRubber_Black", (0.018, 0.018, 0.02), 0.62),
        "MI_NetRope_White": plain("MI_NetRope_White", (0.62, 0.62, 0.58), 0.8),
        "MI_NetRope_Black": plain("MI_NetRope_Black", (0.02, 0.022, 0.02), 0.8),
        "MI_NetGoal_White": netting("MI_NetGoal_White", "T_NetGoal"),
        "MI_NetBackstop_Green": netting("MI_NetBackstop_Green", "T_NetBackstop", colour_fallback=(0.05, 0.09, 0.05)),
    }
    return made