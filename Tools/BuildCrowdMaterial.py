"""Blender preview material that mirrors the Unreal master material M_Spectator.

The atlas holds neutral luminance plus tint masks (see BuildCrowdPaint). Per object, a hashed random number picks skin tone,
hair colour, garment colour pair and trousers colour from the palette texture (nearest filtering); object custom properties
``SkinMin``/``SkinMax`` (0..1 palette range) and ``County`` (0 casual colours .. 1 county pairs) steer the choice. This is the
reference the Unreal material is built to match; it also drives the Cycles QA renders.
"""

from pathlib import Path

import bpy

import BuildCrowdPaint as paint
from BuildCrowdTextures import ROWS

SKIN_BASE = (0.5428, 0.2747, 0.1878)   # linear value of #c58f78, the skin tone the tints are relative to


def _image(path, colorspace, name):
    image = bpy.data.images.get(name) or bpy.data.images.load(str(path))
    image.name = name
    image.colorspace_settings.name = colorspace
    image.alpha_mode = "CHANNEL_PACKED"  # alpha carries tint-mask data, never transparency
    return image


def build_material(texture_dir, name="M_Spectator_Preview", with_sss=True):
    texture_dir = Path(texture_dir)
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    out.location = (1800, 0)
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.location = (1500, 0)
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])

    def tex(path, cs, label, loc, interp="Linear", extension="REPEAT"):
        n = nt.nodes.new("ShaderNodeTexImage")
        n.image = _image(path, cs, label)
        n.interpolation, n.extension, n.label, n.location = interp, extension, label, loc
        return n

    uv = nt.nodes.new("ShaderNodeUVMap")
    uv.uv_map, uv.location = "UVMap", (-1400, 200)
    bc = tex(texture_dir / "T_Spectator_BC.png", "sRGB", "BC", (-1100, 700), "Smart", "EXTEND")
    mk = tex(texture_dir / "T_Spectator_M.png", "Non-Color", "M", (-1100, 400), "Smart", "EXTEND")
    orm = tex(texture_dir / "T_Spectator_ORM.png", "Non-Color", "ORM", (-1100, 100), "Smart", "EXTEND")
    nrm = tex(texture_dir / "T_Spectator_N.png", "Non-Color", "N", (-1100, -200), "Smart", "EXTEND")
    pal_image = _image(texture_dir / "T_Spectator_Palette.png", "sRGB", "Palette")
    for n in (bc, mk, orm, nrm):
        nt.links.new(uv.outputs["UV"], n.inputs["Vector"])

    def math(op, a=None, b=None, loc=(0, 0), clamp=False):
        n = nt.nodes.new("ShaderNodeMath")
        n.operation, n.use_clamp, n.location = op, clamp, loc
        for i, v in enumerate((a, b)):
            if v is None:
                continue
            if isinstance(v, (int, float)):
                n.inputs[i].default_value = v
            else:
                nt.links.new(v, n.inputs[i])
        return n.outputs[0]

    def attr(prop, loc):
        n = nt.nodes.new("ShaderNodeAttribute")
        n.attribute_type, n.attribute_name, n.location = "OBJECT", prop, loc
        return n.outputs["Fac"]

    rand = nt.nodes.new("ShaderNodeObjectInfo")
    rand.location = (-1700, -400)
    base_r = rand.outputs["Random"]

    def hashed(k, loc):
        s = math("MULTIPLY", base_r, 12.9898 + 7.3 * k, loc)
        s = math("ADD", s, 78.233 * (k + 1), (loc[0] + 120, loc[1]))
        s = math("SINE", s, None, (loc[0] + 240, loc[1]))
        s = math("MULTIPLY", s, 43758.5453, (loc[0] + 360, loc[1]))
        return math("FRACT", s, None, (loc[0] + 480, loc[1]))

    r_skin, r_hair, r_a, r_bot = (hashed(k, (-1700, -700 - 120 * k)) for k in range(4))
    skin_min, skin_max = attr("SkinMin", (-1700, -1250)), attr("SkinMax", (-1700, -1330))
    county = attr("County", (-1700, -1410))
    span = math("SUBTRACT", skin_max, skin_min, (-1100, -1000))
    skin_u = math("ADD", math("MULTIPLY", r_skin, span, (-950, -1000)), skin_min, (-800, -1000), True)
    hair_min, hair_max = attr("HairMin", (-1700, -1490)), attr("HairMax", (-1700, -1570))
    hair_span = math("SUBTRACT", hair_max, hair_min, (-1100, -1100))
    hair_u = math("ADD", math("MULTIPLY", r_hair, hair_span, (-950, -1100)), hair_min, (-800, -1100), True)

    def sample(u, row, loc):
        comb = nt.nodes.new("ShaderNodeCombineXYZ")
        comb.location = (loc[0] - 200, loc[1])
        nt.links.new(u, comb.inputs[0])
        comb.inputs[1].default_value = 1.0 - (row + 0.5) / 16.0
        s = nt.nodes.new("ShaderNodeTexImage")
        s.image, s.interpolation, s.extension, s.location = pal_image, "Closest", "EXTEND", loc
        nt.links.new(comb.outputs["Vector"], s.inputs["Vector"])
        return s.outputs["Color"]

    def mix(a, b, fac, loc):
        n = nt.nodes.new("ShaderNodeMix")
        n.data_type, n.location = "RGBA", loc
        nt.links.new(fac, n.inputs[0])
        nt.links.new(a, n.inputs[6])
        nt.links.new(b, n.inputs[7])
        return n.outputs[2]

    def vector_op(op, a, loc, b=None, vector_b=None, scale=None):
        n = nt.nodes.new("ShaderNodeVectorMath")
        n.operation, n.location = op, loc
        nt.links.new(a, n.inputs[0])
        if b is not None:
            nt.links.new(b, n.inputs["Scale"] if op == "SCALE" else n.inputs[1])
        if vector_b is not None:
            n.inputs[1].default_value = vector_b
        if scale is not None:
            n.inputs["Scale"].default_value = scale
        return n.outputs[0]

    skin_c = sample(skin_u, ROWS["skin"], (-300, -900))
    hair_c = sample(hair_u, ROWS["hair"], (-300, -1050))
    casual_a = sample(r_a, ROWS["casual_a"], (-300, -1200))
    casual_b = sample(r_a, ROWS["casual_b"], (-300, -1350))
    county_a = sample(r_a, ROWS["county_a"], (-300, -1500))
    county_b = sample(r_a, ROWS["county_b"], (-300, -1650))
    bottom_c = sample(r_bot, ROWS["bottoms"], (-300, -1800))
    colour_a = mix(casual_a, county_a, county, (0, -1300))
    colour_b = mix(casual_b, county_b, county, (0, -1500))
    k = 1.0 / paint.NEUTRAL
    skin_tint = vector_op("DIVIDE", skin_c, (300, -900), vector_b=SKIN_BASE)
    hair_tint = vector_op("SCALE", hair_c, (300, -1050), scale=k)
    a_tint = vector_op("SCALE", colour_a, (300, -1200), scale=k)
    b_tint = vector_op("SCALE", colour_b, (300, -1350), scale=k)
    bot_tint = vector_op("SCALE", bottom_c, (300, -1800), scale=k)

    sep_m = nt.nodes.new("ShaderNodeSeparateColor")
    sep_m.location = (-700, 400)
    nt.links.new(mk.outputs["Color"], sep_m.inputs["Color"])
    m_b, m_skin, m_hair = sep_m.outputs[0], sep_m.outputs[1], sep_m.outputs[2]
    m_bot, m_a = mk.outputs["Alpha"], bc.outputs["Alpha"]
    total = math("ADD", math("ADD", math("ADD", math("ADD", m_a, m_b, (-500, 300)), m_skin, (-380, 300)), m_hair, (-260, 300)),
                 m_bot, (-140, 300), True)
    keep = math("SUBTRACT", 1.0, total, (0, 300), True)
    keep_vec = nt.nodes.new("ShaderNodeCombineXYZ")
    keep_vec.location = (200, 300)
    for i in range(3):
        nt.links.new(keep, keep_vec.inputs[i])
    t = keep_vec.outputs[0]
    for n, (tint, mask) in enumerate(((a_tint, m_a), (b_tint, m_b), (skin_tint, m_skin), (hair_tint, m_hair), (bot_tint, m_bot))):
        scaled = vector_op("SCALE", tint, (500, 800 - 150 * n), b=mask)
        t = vector_op("ADD", t, (800 + 100 * n, 800 - 100 * n), b=scaled)
    final = vector_op("MULTIPLY", bc.outputs["Color"], (1250, 600), b=t)
    sep_o = nt.nodes.new("ShaderNodeSeparateColor")
    sep_o.location = (-700, 100)
    nt.links.new(orm.outputs["Color"], sep_o.inputs["Color"])
    shaded = vector_op("SCALE", final, (1380, 600), b=sep_o.outputs[0])
    nt.links.new(shaded, bsdf.inputs["Base Color"])
    nt.links.new(sep_o.outputs[1], bsdf.inputs["Roughness"])
    nt.links.new(sep_o.outputs[2], bsdf.inputs["Metallic"])
    nmap = nt.nodes.new("ShaderNodeNormalMap")
    nmap.location = (1300, -200)
    nt.links.new(nrm.outputs["Color"], nmap.inputs["Color"])
    nt.links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])
    if with_sss:
        nt.links.new(math("MULTIPLY", m_skin, 0.35, (1250, 150)), bsdf.inputs["Subsurface Weight"])
        bsdf.inputs["Subsurface Radius"].default_value = (1.0, 0.35, 0.2)
        bsdf.inputs["Subsurface Scale"].default_value = 0.25
    return mat


def set_variation(obj, skin=(0.0, 1.0), county=0.0, hair=(0.0, 1.0)):
    obj["SkinMin"], obj["SkinMax"], obj["County"] = float(skin[0]), float(skin[1]), float(county)
    obj["HairMin"], obj["HairMax"] = float(hair[0]), float(hair[1])
