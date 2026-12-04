"""Blender (Cycles) versions of the stadium materials, mirroring the Unreal master materials for QA renders."""

import math
from pathlib import Path

import bpy

import BuildStadiumMaterialDefs as D

_IMAGES = {}


def load_image(path, colorspace):
    key = (str(path), colorspace)
    if key not in _IMAGES:
        img = bpy.data.images.load(str(path), check_existing=True)
        img.colorspace_settings.name = colorspace
        _IMAGES[key] = img
    return _IMAGES[key]


class NodeBuilder:
    def __init__(self, material):
        material.use_nodes = True
        self.nt = material.node_tree
        self.nt.nodes.clear()
        self.col = 0

    def node(self, kind, x=None, y=0, **props):
        n = self.nt.nodes.new(kind)
        for k, v in props.items():
            setattr(n, k, v)
        n.location = (x if x is not None else self.col * 220, y)
        return n

    def link(self, src, dst):
        self.nt.links.new(src, dst)

    def feed(self, socket, value):
        if isinstance(value, (int, float)):
            socket.default_value = value
        elif hasattr(value, "is_output"):
            self.link(value, socket)
        else:
            socket.default_value = value

    def math(self, op, a, b=None, c=None, clamp=False):
        n = self.node("ShaderNodeMath", operation=op, use_clamp=clamp)
        for i, v in enumerate((a, b, c)):
            if v is not None:
                self.feed(n.inputs[i], v)
        return n.outputs[0]

    def mix(self, fac, a, b, kind="RGBA"):
        n = self.node("ShaderNodeMix", data_type=kind)
        self.feed(n.inputs[0], fac)
        idx = (6, 7) if kind == "RGBA" else (2, 3)
        self.feed(n.inputs[idx[0]], a)
        self.feed(n.inputs[idx[1]], b)
        return n.outputs[2 if kind == "FLOAT" else 2] if kind == "FLOAT" else n.outputs[2]

    def mixc(self, fac, a, b):
        n = self.node("ShaderNodeMix", data_type="RGBA")
        self.feed(n.inputs[0], fac)
        self.feed(n.inputs[6], a)
        self.feed(n.inputs[7], b)
        return n.outputs[2]

    def mixf(self, fac, a, b):
        n = self.node("ShaderNodeMix", data_type="FLOAT")
        self.feed(n.inputs[0], fac)
        self.feed(n.inputs[2], a)
        self.feed(n.inputs[3], b)
        return n.outputs[0]

    def vmul(self, a, b):
        n = self.node("ShaderNodeVectorMath", operation="MULTIPLY")
        self.feed(n.inputs[0], a)
        self.feed(n.inputs[1], b)
        return n.outputs[0]

    def image(self, path, colorspace, vector, interpolation="Cubic", extension="REPEAT"):
        n = self.node("ShaderNodeTexImage", image=load_image(path, colorspace), interpolation=interpolation, extension=extension)
        self.link(vector, n.inputs["Vector"])
        return n

    def mapping(self, uv, scale):
        n = self.node("ShaderNodeMapping", vector_type="POINT")
        self.link(uv, n.inputs["Vector"])
        n.inputs["Scale"].default_value = (scale[0], scale[1], 1.0)
        return n.outputs[0]

    def smoothstep(self, x, a, b):
        t = self.math("SUBTRACT", x, a)
        t = self.math("DIVIDE", t, b - a, clamp=True)
        t2 = self.math("MULTIPLY", t, t)
        return self.math("MULTIPLY", t2, self.math("SUBTRACT", 3.0, self.math("MULTIPLY", t, 2.0)))


def surface_material(name, spec, tex_dir):
    d = dict(D.SURFACE_DEFAULTS)
    d.update(spec)
    tex_dir = Path(tex_dir)
    mat = bpy.data.materials.new(f"Stadium_{name}")
    nb = NodeBuilder(mat)
    out = nb.node("ShaderNodeOutputMaterial", x=1800)
    bsdf = nb.node("ShaderNodeBsdfPrincipled", x=1500)
    nb.link(bsdf.outputs[0], out.inputs[0])
    uv = nb.node("ShaderNodeUVMap", x=-900, uv_map="UVMap").outputs[0]
    scale = (100.0 / d["tile_w"], 100.0 / (d["tile_w"] * d["aspect"]))
    vec = nb.mapping(uv, scale)
    s = d["set"]
    bc = nb.image(tex_dir / f"T_Stadium_{s}_BC.jpg", "sRGB", vec)
    nm = nb.image(tex_dir / f"T_Stadium_{s}_N.jpg", "Non-Color", vec)
    orm = nb.image(tex_dir / f"T_Stadium_{s}_ORM.png", "Non-Color", vec)
    orm_sep = nb.node("ShaderNodeSeparateColor", x=300)
    nb.link(orm.outputs[0], orm_sep.inputs[0])
    # grime: streaks / blotches / moss, plus a large-scale macro blotch sample
    gimg = tex_dir / "T_Stadium_Grime.png"
    guv = nb.mapping(uv, (0.37, 0.37))
    grime = nb.image(gimg, "Non-Color", guv)
    gsep = nb.node("ShaderNodeSeparateColor", x=300, y=-300)
    nb.link(grime.outputs[0], gsep.inputs[0])
    muv = nb.mapping(uv, (0.113, 0.113))
    macro_tex = nb.image(gimg, "Non-Color", muv)
    msep = nb.node("ShaderNodeSeparateColor", x=300, y=-500)
    nb.link(macro_tex.outputs[0], msep.inputs[0])
    vcol = nb.node("ShaderNodeVertexColor", x=0, y=-700, layer_name="Col")
    vsep = nb.node("ShaderNodeSeparateColor", x=300, y=-700)
    nb.link(vcol.outputs["Color"], vsep.inputs[0])
    vcR, vcG, vcB = vsep.outputs[0], vsep.outputs[1], vsep.outputs[2]
    vcA = vcol.outputs["Alpha"]
    geom = nb.node("ShaderNodeNewGeometry", x=0, y=-900)
    nz = nb.node("ShaderNodeSeparateXYZ", x=300, y=-900)
    nb.link(geom.outputs["Normal"], nz.inputs[0])
    walls = nb.math("SUBTRACT", 1.0, nb.math("ABSOLUTE", nz.outputs[2]))

    macro = nb.mixf(d["macro"], 1.0, nb.math("ADD", 0.6, nb.math("MULTIPLY", msep.outputs[1], 0.8)))
    variation = nb.math("ADD", 0.92, nb.math("MULTIPLY", vcA, 0.16))
    tint = nb.node("ShaderNodeRGB", x=300, y=200)
    tint.outputs[0].default_value = (*d["tint"], 1.0)
    albedo = nb.vmul(nb.vmul(bc.outputs[0], tint.outputs[0]), nb.math("MULTIPLY", macro, variation))
    dirt_base = nb.math("MULTIPLY", vcG, d["dirt"], clamp=True)
    blot = nb.smoothstep(nb.math("ADD", nb.math("MULTIPLY", gsep.outputs[1], 0.55), nb.math("MULTIPLY", dirt_base, 0.65)), 0.30, 0.75)
    streak = nb.math("MULTIPLY", nb.math("MULTIPLY", gsep.outputs[0], walls), 0.5 * d["dirt"])
    dirt = nb.math("ADD", nb.math("MULTIPLY", dirt_base, blot), nb.math("MULTIPLY", streak, 0.8), clamp=True)
    dirt_col = nb.node("ShaderNodeRGB", x=900, y=200)
    dirt_col.outputs[0].default_value = (*d["dirt_color"], 1.0)
    albedo = nb.mixc(nb.math("MULTIPLY", dirt, 0.75), albedo, dirt_col.outputs[0])
    moss_amt = nb.math("MULTIPLY", nb.math("MULTIPLY", gsep.outputs[2], nb.math("MULTIPLY", vcG, 1.6, clamp=True)), 0.6 * d["moss"])
    moss_col = nb.node("ShaderNodeRGB", x=900, y=100)
    moss_col.outputs[0].default_value = (0.09, 0.16, 0.05, 1.0)
    albedo = nb.mixc(moss_amt, albedo, moss_col.outputs[0])
    wear = nb.math("MULTIPLY", vcB, d["wear"], clamp=True)
    wear_col = nb.node("ShaderNodeRGB", x=900, y=0)
    wear_col.outputs[0].default_value = (*d["wear_tint"], 1.0)
    albedo = nb.mixc(wear, albedo, nb.vmul(albedo, wear_col.outputs[0]))
    ao = nb.mixf(d["ao"] * 0.6, 1.0, nb.math("MULTIPLY", orm_sep.outputs[0], vcR))
    albedo = nb.vmul(albedo, ao)
    floor = nb.node("ShaderNodeRGB", x=1100, y=-100)
    floor.outputs[0].default_value = (d["min_albedo"], d["min_albedo"], d["min_albedo"], 1.0)
    lift = nb.node("ShaderNodeVectorMath", x=1300, y=-100, operation="MAXIMUM")
    nb.link(albedo, lift.inputs[0])
    nb.link(floor.outputs[0], lift.inputs[1])
    albedo = lift.outputs[0]
    nb.link(albedo, bsdf.inputs["Base Color"])
    rough = nb.math("ADD", nb.math("MULTIPLY", orm_sep.outputs[1], d["rough_scale"]), d["rough_bias"], clamp=True)
    rough = nb.mixf(nb.math("MULTIPLY", dirt, 0.8), rough, 0.92)
    nb.link(rough, bsdf.inputs["Roughness"])
    metal = nb.math("MULTIPLY", nb.math("ADD", nb.math("MULTIPLY", orm_sep.outputs[2], d["metal_scale"]), d["metal_bias"], clamp=True),
                    nb.math("SUBTRACT", 1.0, nb.math("MULTIPLY", dirt, 0.5)))
    nb.link(metal, bsdf.inputs["Metallic"])
    normal = nb.node("ShaderNodeNormalMap", x=1200, y=-300, space="TANGENT", uv_map="UVMap")
    normal.inputs["Strength"].default_value = d["normal"]
    nb.link(nm.outputs[0], normal.inputs["Color"])
    nb.link(normal.outputs[0], bsdf.inputs["Normal"])
    return mat


def seat_material(tex_dir):
    tex_dir = Path(tex_dir)
    spec = D.SEAT
    mat = bpy.data.materials.new("Stadium_Seat")
    nb = NodeBuilder(mat)
    out = nb.node("ShaderNodeOutputMaterial", x=1500)
    bsdf = nb.node("ShaderNodeBsdfPrincipled", x=1200)
    nb.link(bsdf.outputs[0], out.inputs[0])
    uv1 = nb.node("ShaderNodeUVMap", x=-600, y=300, uv_map="UVMacro").outputs[0]
    pattern = nb.image(tex_dir / "T_Stadium_SeatPattern.png", "Non-Color", uv1, interpolation="Closest", extension="EXTEND")
    sep = nb.node("ShaderNodeSeparateColor", x=300, y=300)
    nb.link(pattern.outputs[0], sep.inputs[0])
    cols = []
    for i, c in enumerate(spec["palette"]):
        n = nb.node("ShaderNodeRGB", x=300, y=100 - 60 * i)
        n.outputs[0].default_value = (*c, 1.0)
        cols.append(n.outputs[0])
    colour = nb.mixc(sep.outputs[2], nb.mixc(sep.outputs[1], cols[0], cols[1]), cols[2])
    uv0 = nb.node("ShaderNodeUVMap", x=-600, y=-100, uv_map="UVMap").outputs[0]
    vec = nb.mapping(uv0, (100 / 60.0, 100 / 60.0))
    nm = nb.image(tex_dir / "T_Stadium_Plastic_N.jpg", "Non-Color", vec)
    orm = nb.image(tex_dir / "T_Stadium_Plastic_ORM.png", "Non-Color", vec)
    osep = nb.node("ShaderNodeSeparateColor", x=300, y=-300)
    nb.link(orm.outputs[0], osep.inputs[0])
    vcol = nb.node("ShaderNodeVertexColor", x=0, y=-500, layer_name="Col")
    vsep = nb.node("ShaderNodeSeparateColor", x=300, y=-500)
    nb.link(vcol.outputs["Color"], vsep.inputs[0])
    var = nb.math("ADD", 0.93, nb.math("MULTIPLY", vcol.outputs["Alpha"], 0.14))
    dust = nb.math("MULTIPLY", vsep.outputs[1], spec["dirt"], clamp=True)
    albedo = nb.mixc(nb.math("MULTIPLY", dust, 0.5), nb.vmul(colour, var), (0.12, 0.11, 0.10, 1.0))
    albedo = nb.vmul(albedo, nb.mixf(0.5, 1.0, vsep.outputs[0]))
    nb.link(albedo, bsdf.inputs["Base Color"])
    rough = nb.math("ADD", spec["roughness"], nb.math("MULTIPLY", nb.math("SUBTRACT", osep.outputs[1], 0.5), 0.3), clamp=True)
    nb.link(nb.mixf(dust, rough, 0.85), bsdf.inputs["Roughness"])
    bsdf.inputs["Specular IOR Level"].default_value = 0.5
    normal = nb.node("ShaderNodeNormalMap", x=900, y=-200, space="TANGENT", uv_map="UVMap")
    normal.inputs["Strength"].default_value = spec["normal"]
    nb.link(nm.outputs[0], normal.inputs["Color"])
    nb.link(normal.outputs[0], bsdf.inputs["Normal"])
    return mat


def atlas_material(name, spec, tex_dir):
    mat = bpy.data.materials.new(f"Stadium_{name}")
    nb = NodeBuilder(mat)
    out = nb.node("ShaderNodeOutputMaterial", x=900)
    bsdf = nb.node("ShaderNodeBsdfPrincipled", x=600)
    nb.link(bsdf.outputs[0], out.inputs[0])
    uv = nb.node("ShaderNodeUVMap", x=-300, uv_map="UVMap").outputs[0]
    tex = nb.image(Path(tex_dir) / f"T_Stadium_{spec['texture']}_BC.png", "sRGB", uv, extension="EXTEND")
    base = spec["base"]
    if spec["emissive"] > 0:
        bsdf.inputs["Base Color"].default_value = (base, base, base, 1)
        nb.link(tex.outputs[0], bsdf.inputs["Emission Color"])
        bsdf.inputs["Emission Strength"].default_value = spec["emissive"]
    else:
        nb.link(tex.outputs[0], bsdf.inputs["Base Color"])
    bsdf.inputs["Roughness"].default_value = spec["roughness"]
    return mat


def marking_material(name, spec, tex_dir):
    tex_dir = Path(tex_dir)
    mat = bpy.data.materials.new(f"Stadium_{name}")
    nb = NodeBuilder(mat)
    out = nb.node("ShaderNodeOutputMaterial", x=1200)
    bsdf = nb.node("ShaderNodeBsdfPrincipled", x=900)
    nb.link(bsdf.outputs[0], out.inputs[0])
    uv = nb.node("ShaderNodeUVMap", x=-600, uv_map="UVMap").outputs[0]
    vec = nb.mapping(uv, (1.5, 1.5))
    wear = nb.image(tex_dir / "T_Stadium_MarkingWear.png", "Non-Color", vec)
    asphalt = nb.image(tex_dir / "T_Stadium_Tarmac_BC.jpg", "sRGB", nb.mapping(uv, (100 / 250.0, 100 / 250.0)))
    paint = nb.node("ShaderNodeRGB", x=300, y=200)
    paint.outputs[0].default_value = (*spec["color"], 1.0)
    cover = nb.smoothstep(wear.outputs[0], 0.2, 0.8)
    nb.link(nb.mixc(cover, asphalt.outputs[0], paint.outputs[0]), bsdf.inputs["Base Color"])
    bsdf.inputs["Roughness"].default_value = spec["roughness"]
    return mat


def glass_material(name, spec):
    mat = bpy.data.materials.new(f"Stadium_{name}")
    nb = NodeBuilder(mat)
    out = nb.node("ShaderNodeOutputMaterial", x=900)
    transparent = nb.node("ShaderNodeBsdfTransparent", x=300, y=100)
    glossy = nb.node("ShaderNodeBsdfGlossy", x=300, y=-100)
    glossy.inputs["Roughness"].default_value = spec["roughness"]
    glossy.inputs["Color"].default_value = (*spec["tint"], 1.0)
    transparent.inputs["Color"].default_value = (*spec["tint"], 1.0)
    mix = nb.node("ShaderNodeMixShader", x=600)
    mix.inputs[0].default_value = spec["opacity"]
    nb.link(transparent.outputs[0], mix.inputs[1])
    nb.link(glossy.outputs[0], mix.inputs[2])
    nb.link(mix.outputs[0], out.inputs[0])
    return mat


def emissive_material(name, spec):
    mat = bpy.data.materials.new(f"Stadium_{name}")
    nb = NodeBuilder(mat)
    out = nb.node("ShaderNodeOutputMaterial", x=600)
    bsdf = nb.node("ShaderNodeBsdfPrincipled", x=300)
    bsdf.inputs["Base Color"].default_value = (*spec.get("base", (0.0, 0.0, 0.0)), 1.0)
    bsdf.inputs["Roughness"].default_value = spec.get("roughness", 0.5)
    bsdf.inputs["Emission Color"].default_value = (*spec["color"], 1.0)
    bsdf.inputs["Emission Strength"].default_value = spec["intensity"]
    nb.link(bsdf.outputs[0], out.inputs[0])
    return mat


def fence_material(name, spec, tex_dir):
    mat = bpy.data.materials.new(f"Stadium_{name}")
    nb = NodeBuilder(mat)
    out = nb.node("ShaderNodeOutputMaterial", x=1200)
    bsdf = nb.node("ShaderNodeBsdfPrincipled", x=700)
    transparent = nb.node("ShaderNodeBsdfTransparent", x=700, y=-300)
    mix = nb.node("ShaderNodeMixShader", x=1000)
    uv = nb.node("ShaderNodeUVMap", x=-600, uv_map="UVMap").outputs[0]
    vec = nb.mapping(uv, (100.0 / spec["tile_w"], 100.0 / spec["tile_w"]))
    tex = nb.image(Path(tex_dir) / "T_Stadium_ChainLink_M.png", "Non-Color", vec, extension="REPEAT")
    bsdf.inputs["Base Color"].default_value = (*spec["color"], 1.0)
    bsdf.inputs["Roughness"].default_value = spec["roughness"]
    bsdf.inputs["Metallic"].default_value = spec["metallic"]
    nb.link(tex.outputs["Alpha"], mix.inputs[0])
    nb.link(transparent.outputs[0], mix.inputs[1])
    nb.link(bsdf.outputs[0], mix.inputs[2])
    nb.link(mix.outputs[0], out.inputs[0])
    mat.blend_method = "BLEND" if hasattr(mat, "blend_method") else None
    return mat


def plain_material(name, spec):
    mat = bpy.data.materials.new(f"Stadium_{name}")
    nb = NodeBuilder(mat)
    out = nb.node("ShaderNodeOutputMaterial", x=600)
    bsdf = nb.node("ShaderNodeBsdfPrincipled", x=300)
    bsdf.inputs["Base Color"].default_value = (*spec["color"], 1.0)
    bsdf.inputs["Roughness"].default_value = spec["roughness"]
    bsdf.inputs["Metallic"].default_value = spec["metallic"]
    nb.link(bsdf.outputs[0], out.inputs[0])
    return mat


def build_all(tex_dir):
    """Create every stadium material; returns {slot name: bpy material}."""
    mats = {}
    for name, spec in D.SURFACES.items():
        mats[name] = surface_material(name, spec, tex_dir)
    mats["Seat"] = seat_material(tex_dir)
    for name, spec in D.GLASS.items():
        mats[name] = glass_material(name, spec)
    for name, spec in D.ATLAS.items():
        if (Path(tex_dir) / f"T_Stadium_{spec['texture']}_BC.png").exists():
            mats[name] = atlas_material(name, spec, tex_dir)
    for name, spec in D.EMISSIVE.items():
        mats[name] = emissive_material(name, spec)
    for name, spec in D.MARKING.items():
        mats[name] = marking_material(name, spec, tex_dir)
    for name, spec in D.FENCE.items():
        mats[name] = fence_material(name, spec, tex_dir)
    for name, spec in D.PLAIN.items():
        mats[name] = plain_material(name, spec)
    return mats
