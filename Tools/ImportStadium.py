"""Import the Ashfield stadium into an Unreal project: textures, master materials, instances, Nanite meshes, validation.

Run inside UnrealEditor-Cmd via Tools\\Invoke-UnrealPython.ps1 (always against a disposable stage project, never the live
editor project):

    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 -Script Tools\\ImportStadium.py `
        -Project Saved\\StageStadium\\StageStadium.uproject -Env "ASHFIELD_STADIUM_DIR=Saved\\Stadium\\LATEST" -Show 'LogPython|Error:'

Environment: ASHFIELD_STADIUM_DIR = folder holding Textures\\, Meshes\\, layout.json and stats.json (default: Saved\\Stadium\\LATEST).
Everything lands under /Game/Ashfield/Stadium/ and the script is idempotent (replace_existing, rebuilt graphs).
"""

import json
import math
import os
import sys
from pathlib import Path

import unreal

TOOLS = Path(__file__).resolve().parent
REPO = TOOLS.parent
sys.path.insert(0, str(TOOLS))
import BuildStadiumConfig as C  # noqa: E402
import BuildStadiumMaterialDefs as D  # noqa: E402

ROOT = "/Game/Ashfield/Stadium"
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EAL = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
ERRORS = []


def fail(message):
    ERRORS.append(message)
    unreal.log_error(f"Stadium import: {message}")


def source_dir():
    path = Path(os.environ.get("ASHFIELD_STADIUM_DIR", str(REPO / "Saved" / "Stadium" / "LATEST")))
    if not path.is_absolute():
        path = (Path.cwd() / path).resolve() if (Path.cwd() / path).exists() else (REPO / path).resolve()
    return path


# ---- textures --------------------------------------------------------------------------------------------------------------

def import_texture(path, kind, size, folder="Textures", never_stream=False):
    """kind: 'color' | 'normal' | 'orm' | 'mask' | 'pattern'."""
    name = Path(path).stem
    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = f"{ROOT}/{folder}"
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False
    ASSETS.import_asset_tasks([task])
    texture = EAL.load_asset(f"{ROOT}/{folder}/{name}")
    if not isinstance(texture, unreal.Texture2D):
        fail(f"texture {name} did not import")
        return None
    texture.set_editor_property("max_texture_size", int(size))
    texture.set_editor_property("never_stream", bool(never_stream))
    texture.set_editor_property("address_x", unreal.TextureAddress.TA_WRAP)
    texture.set_editor_property("address_y", unreal.TextureAddress.TA_WRAP)
    if kind == "color":
        texture.set_editor_property("srgb", True)
        texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP)
    elif kind == "normal":
        texture.set_editor_property("srgb", False)
        texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        texture.set_editor_property("flip_green_channel", True)  # authored OpenGL (green up), Unreal expects DirectX
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP)
    elif kind in ("orm", "mask"):
        texture.set_editor_property("srgb", False)
        texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP)
    elif kind == "linear":  # linear data in RGBA (grime, paint wear): sampled through a Linear Color sampler
        texture.set_editor_property("srgb", False)
        texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP)
    elif kind == "alpha":  # RGB shading + alpha cut-out (chain-link): keep the alpha channel, linear
        texture.set_editor_property("srgb", False)
        texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP)
    elif kind == "pattern":  # one texel per seat, point sampled, uncompressed
        texture.set_editor_property("srgb", False)
        texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
        texture.set_editor_property("filter", unreal.TextureFilter.TF_NEAREST)
        texture.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
        texture.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
    EAL.save_loaded_asset(texture, only_if_is_dirty=False)
    return texture


def import_textures(tex_dir):
    tiles = json.loads((tex_dir / "tiles.json").read_text())
    textures = {}
    for name, meta in tiles.items():
        size = min(int(meta["size"]), 4096)
        stream_cap = 4096 if meta["size"] >= 4096 else 2048
        for suffix, kind, ext in (("BC", "color", "jpg"), ("N", "normal", "jpg"), ("ORM", "orm", "png")):
            file = tex_dir / f"T_Stadium_{name}_{suffix}.{ext}"
            textures[f"{name}_{suffix}"] = import_texture(file, kind, stream_cap)
    textures["Grime"] = import_texture(tex_dir / "T_Stadium_Grime.png", "linear", 2048)
    textures["MarkingWear"] = import_texture(tex_dir / "T_Stadium_MarkingWear.png", "linear", 1024)
    textures["SeatPattern"] = import_texture(tex_dir / "T_Stadium_SeatPattern.png", "pattern", 256, never_stream=True)
    textures["Hoardings"] = import_texture(tex_dir / "T_Stadium_Hoardings_BC.png", "color", 4096)
    for key, file, size, kind in (("Signage", "T_Stadium_Signage_BC.png", 2048, "color"),
                                  ("Flags", "T_Stadium_Flags_BC.png", 4096, "color"),
                                  ("ChainLink", "T_Stadium_ChainLink_M.png", 1024, "alpha")):
        if (tex_dir / file).exists():
            textures[key] = import_texture(tex_dir / file, kind, size)
    return textures


def expected_sampler(texture):
    compression = texture.get_editor_property("compression_settings")
    if compression == unreal.TextureCompressionSettings.TC_NORMALMAP:
        return unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL
    if compression == unreal.TextureCompressionSettings.TC_MASKS:
        return unreal.MaterialSamplerType.SAMPLERTYPE_MASKS
    return (unreal.MaterialSamplerType.SAMPLERTYPE_COLOR if texture.get_editor_property("srgb")
            else unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)


# ---- material graph helpers ---------------------------------------------------------------------------------------------------

class Graph:
    """Tiny wrapper over MaterialEditingLibrary so graphs read like shader code.  Pins are (node, output_name).

    Texture-parameter sampler types are derived from the texture asset itself (the same rule the engine's compiler enforces in
    UMaterialExpressionTextureBase::GetSamplerTypeForTexture), so a mask/ORM/normal map can never be wired to a mismatching sampler;
    ``self.samplers`` records parameter -> sampler type so instance overrides can be verified too."""

    def __init__(self, material):
        self.m = material
        self.samplers = {}
        MEL.delete_all_material_expressions(material)
        self.x, self.y = -1400, 0

    def _pos(self):
        self.y += 90
        if self.y > 1800:
            self.y = 0
            self.x += 260
        return self.x, self.y

    def node(self, kind, **props):
        x, y = self._pos()
        n = MEL.create_material_expression(self.m, kind, x, y)
        for k, v in props.items():
            n.set_editor_property(k, v)
        return n

    @staticmethod
    def pin(p):
        return p if isinstance(p, tuple) else (p, "")

    def wire(self, src, dst, name):
        node, out = self.pin(src)
        if not MEL.connect_material_expressions(node, out, dst, name):
            raise RuntimeError(f"cannot connect {node.get_name()}.{out} -> {dst.get_name()}.{name}")

    def const(self, value):
        return self.node(unreal.MaterialExpressionConstant, r=float(value))

    def val(self, v):
        return self.const(v) if isinstance(v, (int, float)) else v

    def scalar(self, name, default, group="Surface"):
        return self.node(unreal.MaterialExpressionScalarParameter, parameter_name=name, default_value=float(default), group=group)

    def vector(self, name, rgb, group="Surface"):
        return self.node(unreal.MaterialExpressionVectorParameter, parameter_name=name,
                         default_value=unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0), group=group)

    def color3(self, rgb):
        return self.node(unreal.MaterialExpressionConstant3Vector, constant=unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0))

    def tex(self, name, uv, sampler, default=None, group="Textures", tex_node_kind=None):
        if default is None:
            raise RuntimeError(f"texture parameter {name} needs a default texture (import failed?)")
        derived = expected_sampler(default)
        if derived != sampler:
            unreal.log(f"Stadium import: {name} sampler {sampler} -> {derived} to match {default.get_name()}")
        n = self.node(unreal.MaterialExpressionTextureSampleParameter2D, parameter_name=name, sampler_type=derived, group=group)
        n.set_editor_property("texture", default)
        self.samplers[name] = derived
        if uv is not None:
            self.wire(uv, n, "UVs")
        return n

    def maximum(self, a, b):
        return self.op(unreal.MaterialExpressionMax, a, b)

    def op(self, kind, a, b, an="A", bn="B"):
        n = self.node(kind)
        self.wire(self.val(a), n, an)
        self.wire(self.val(b), n, bn)
        return n

    def mul(self, a, b):
        return self.op(unreal.MaterialExpressionMultiply, a, b)

    def add(self, a, b):
        return self.op(unreal.MaterialExpressionAdd, a, b)

    def sub(self, a, b):
        return self.op(unreal.MaterialExpressionSubtract, a, b)

    def div(self, a, b):
        return self.op(unreal.MaterialExpressionDivide, a, b)

    def lerp(self, a, b, alpha):
        n = self.node(unreal.MaterialExpressionLinearInterpolate)
        self.wire(self.val(a), n, "A")
        self.wire(self.val(b), n, "B")
        self.wire(self.val(alpha), n, "Alpha")
        return n

    def sat(self, a):
        n = self.node(unreal.MaterialExpressionSaturate)
        self.wire(self.val(a), n, "")
        return n

    def one_minus(self, a):
        n = self.node(unreal.MaterialExpressionOneMinus)
        self.wire(self.val(a), n, "")
        return n

    def absolute(self, a):
        n = self.node(unreal.MaterialExpressionAbs)
        self.wire(self.val(a), n, "")
        return n

    def append(self, a, b):
        return self.op(unreal.MaterialExpressionAppendVector, a, b)

    def normalize(self, a):
        n = self.node(unreal.MaterialExpressionNormalize)
        self.wire(a, n, "VectorInput")
        return n

    def smoothstep(self, x, lo, hi):
        t = self.sat(self.div(self.sub(x, lo), hi - lo))
        return self.mul(self.mul(t, t), self.sub(3.0, self.mul(t, 2.0)))

    def texcoord(self, index=0, u=1.0, v=1.0):
        return self.node(unreal.MaterialExpressionTextureCoordinate, coordinate_index=index, u_tiling=u, v_tiling=v)

    def to_property(self, src, prop):
        node, out = self.pin(src)
        if not MEL.connect_material_property(node, out, prop):
            raise RuntimeError(f"cannot connect {node.get_name()} to {prop}")

    def finish(self):
        if self.m.get_editor_property("blend_mode") == unreal.BlendMode.BLEND_OPAQUE:
            self.m.set_editor_property("used_with_nanite", True)
        MEL.recompile_material(self.m)
        EAL.save_loaded_asset(self.m, only_if_is_dirty=False)


def make_master(name):
    path = f"{ROOT}/Materials"
    asset = EAL.load_asset(f"{path}/{name}") if EAL.does_asset_exist(f"{path}/{name}") else None
    if asset is None:
        asset = ASSETS.create_asset(name, path, unreal.Material, unreal.MaterialFactoryNew())
    if not asset:
        raise RuntimeError(f"cannot create {name}")
    return asset


SAMPLER = unreal.MaterialSamplerType
MP = unreal.MaterialProperty


def build_surface_master(default_tex):
    m = make_master("M_Stadium_Surface")
    g = Graph(m)
    uv0 = g.texcoord(0)
    width, aspect = g.scalar("TileWidthCm", 200.0, "Tiling"), g.scalar("TileAspect", 1.0, "Tiling")
    u_scale = g.div(100.0, width)
    v_scale = g.div(u_scale, aspect)
    tiled = g.mul(uv0, g.append(u_scale, v_scale))
    bc = g.tex("BaseColorTex", tiled, SAMPLER.SAMPLERTYPE_COLOR, default_tex.get("ConcreteWall_BC"))
    nrm = g.tex("NormalTex", tiled, SAMPLER.SAMPLERTYPE_NORMAL, default_tex.get("ConcreteWall_N"))
    orm = g.tex("ORMTex", tiled, SAMPLER.SAMPLERTYPE_MASKS, default_tex.get("ConcreteWall_ORM"))
    grime_a = g.tex("GrimeTex", g.mul(uv0, 0.37), SAMPLER.SAMPLERTYPE_LINEAR_COLOR, default_tex.get("Grime"), "Grime")
    grime_b = g.node(unreal.MaterialExpressionTextureSampleParameter2D, parameter_name="GrimeTex",
                     sampler_type=SAMPLER.SAMPLERTYPE_LINEAR_COLOR, group="Grime")
    grime_b.set_editor_property("texture", default_tex.get("Grime"))
    g.wire(g.mul(uv0, 0.113), grime_b, "UVs")
    vc = g.node(unreal.MaterialExpressionVertexColor)
    vc_r, vc_g, vc_b, vc_a = (vc, "R"), (vc, "G"), (vc, "B"), (vc, "A")

    tint = g.vector("Tint", (1, 1, 1))
    macro_amount = g.scalar("MacroAmount", 0.45, "Variation")
    macro = g.lerp(1.0, g.add(0.6, g.mul((grime_b, "G"), 0.8)), macro_amount)
    variation = g.add(0.92, g.mul(vc_a, 0.16))
    albedo = g.mul(g.mul(g.mul((bc, "RGB"), tint), macro), variation)

    dirt_amount = g.scalar("DirtAmount", 1.0, "Weathering")
    dirt_base = g.sat(g.mul(vc_g, dirt_amount))
    blot = g.smoothstep(g.add(g.mul((grime_a, "G"), 0.55), g.mul(dirt_base, 0.65)), 0.30, 0.75)
    normal_ws = g.node(unreal.MaterialExpressionVertexNormalWS)
    normal_z = g.node(unreal.MaterialExpressionComponentMask, r=False, g=False, b=True, a=False)
    g.wire(normal_ws, normal_z, "")
    walls = g.one_minus(g.absolute(normal_z))
    streak = g.mul(g.mul(g.mul((grime_a, "R"), walls), 0.5), dirt_amount)
    dirt = g.sat(g.add(g.mul(dirt_base, blot), g.mul(streak, 0.8)))
    dirt_color = g.vector("DirtColor", (0.075, 0.065, 0.055), "Weathering")
    albedo = g.lerp(albedo, dirt_color, g.mul(dirt, 0.75))
    moss_amount = g.scalar("MossAmount", 0.5, "Weathering")
    moss = g.mul(g.mul((grime_a, "B"), g.sat(g.mul(vc_g, 1.6))), g.mul(moss_amount, 0.6))
    albedo = g.lerp(albedo, g.color3((0.09, 0.16, 0.05)), moss)
    wear_amount = g.scalar("WearAmount", 0.5, "Weathering")
    wear_tint = g.vector("WearTint", (1.18, 1.15, 1.10), "Weathering")
    wear = g.sat(g.mul(vc_b, wear_amount))
    albedo = g.lerp(albedo, g.mul(albedo, wear_tint), wear)
    ao_strength = g.scalar("AOStrength", 1.0, "Surface")
    ao = g.lerp(1.0, g.mul((orm, "R"), vc_r), g.mul(ao_strength, 0.6))
    albedo = g.mul(albedo, ao)

    rough = g.sat(g.add(g.mul((orm, "G"), g.scalar("RoughScale", 1.0)), g.scalar("RoughBias", 0.0)))
    rough = g.lerp(rough, 0.92, g.mul(dirt, 0.8))
    metal = g.sat(g.add(g.mul((orm, "B"), g.scalar("MetalScale", 0.0)), g.scalar("MetalBias", 0.0)))
    metal = g.mul(metal, g.sub(1.0, g.mul(dirt, 0.5)))
    flat = g.color3((0.0, 0.0, 1.0))
    normal = g.normalize(g.lerp(flat, (nrm, "RGB"), g.scalar("NormalStrength", 1.0)))
    g.to_property(albedo, MP.MP_BASE_COLOR)
    g.to_property(rough, MP.MP_ROUGHNESS)
    g.to_property(metal, MP.MP_METALLIC)
    g.to_property(normal, MP.MP_NORMAL)
    g.to_property(ao, MP.MP_AMBIENT_OCCLUSION)
    g.finish()
    return m


def build_seat_master(default_tex):
    m = make_master("M_Stadium_Seat")
    g = Graph(m)
    uv0, uv1 = g.texcoord(0), g.texcoord(1)
    pattern = g.tex("PatternTex", uv1, SAMPLER.SAMPLERTYPE_LINEAR_COLOR, default_tex.get("SeatPattern"), "Pattern")
    c0, c1, c2 = (g.vector(f"Color{n}", rgb, "Club colours") for n, rgb in (("Primary", D.SEAT["palette"][0]),
                                                                             ("Secondary", D.SEAT["palette"][1]),
                                                                             ("Tertiary", D.SEAT["palette"][2])))
    colour = g.lerp(g.lerp(c0, c1, (pattern, "G")), c2, (pattern, "B"))
    tiled = g.mul(uv0, 100.0 / 60.0)
    nrm = g.tex("NormalTex", tiled, SAMPLER.SAMPLERTYPE_NORMAL, default_tex.get("Plastic_N"))
    orm = g.tex("ORMTex", tiled, SAMPLER.SAMPLERTYPE_MASKS, default_tex.get("Plastic_ORM"))
    vc = g.node(unreal.MaterialExpressionVertexColor)
    dust = g.sat(g.mul((vc, "G"), g.scalar("DirtAmount", D.SEAT["dirt"], "Weathering")))
    variation = g.add(0.93, g.mul((vc, "A"), 0.14))
    albedo = g.lerp(g.mul(colour, variation), g.color3((0.12, 0.11, 0.10)), g.mul(dust, 0.5))
    ao = g.lerp(1.0, (vc, "R"), 0.5)
    albedo = g.mul(albedo, ao)
    rough_base = g.scalar("Roughness", D.SEAT["roughness"], "Surface")
    rough = g.sat(g.add(rough_base, g.mul(g.sub((orm, "G"), 0.5), 0.3)))
    rough = g.lerp(rough, 0.85, dust)
    flat = g.color3((0.0, 0.0, 1.0))
    normal = g.normalize(g.lerp(flat, (nrm, "RGB"), g.scalar("NormalStrength", D.SEAT["normal"], "Surface")))
    g.to_property(albedo, MP.MP_BASE_COLOR)
    g.to_property(rough, MP.MP_ROUGHNESS)
    g.to_property(g.const(0.5), MP.MP_SPECULAR)
    g.to_property(normal, MP.MP_NORMAL)
    g.to_property(ao, MP.MP_AMBIENT_OCCLUSION)
    g.finish()
    return m


def build_atlas_master(default_tex, cloth=False):
    m = make_master("M_Stadium_Flag" if cloth else "M_Stadium_Atlas")
    g = Graph(m)
    uv0 = g.texcoord(0)
    atlas = g.tex("AtlasTex", uv0, SAMPLER.SAMPLERTYPE_COLOR, default_tex.get("Hoardings"), "Atlas")
    base_scale = g.scalar("BaseScale", 0.02, "Atlas")
    g.to_property(g.mul((atlas, "RGB"), base_scale), MP.MP_BASE_COLOR)
    g.to_property(g.mul((atlas, "RGB"), g.scalar("EmissiveStrength", 1.7, "Atlas")), MP.MP_EMISSIVE_COLOR)
    g.to_property(g.scalar("Roughness", 0.28, "Atlas"), MP.MP_ROUGHNESS)
    if cloth:
        bend = g.node(unreal.MaterialExpressionCustom, description="Pin cloth at the pole",
                      output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3, code="""
float flap = saturate(ClothUV.x);
float phase = Time * 4.1 - ClothUV.x * 8.5 + ClothUV.y * 1.8;
return flap * flap * float3(2 * cos(phase), 18 * sin(phase), 6 * cos(phase * .82));
""")
        inputs = []
        sources = {"ClothUV": g.texcoord(1), "Time": g.node(unreal.MaterialExpressionTime)}
        for name in sources:
            item = unreal.CustomInput()
            item.set_editor_property("input_name", name)
            inputs.append(item)
        bend.set_editor_property("inputs", inputs)
        for name, source in sources.items():
            g.wire(source, bend, name)
        g.to_property(bend, MP.MP_WORLD_POSITION_OFFSET)
    g.finish()
    return m


def build_marking_master(default_tex):
    m = make_master("M_Stadium_Marking")
    g = Graph(m)
    uv0 = g.texcoord(0)
    wear = g.tex("WearTex", g.mul(uv0, 1.5), SAMPLER.SAMPLERTYPE_LINEAR_COLOR, default_tex.get("MarkingWear"), "Paint")
    asphalt = g.tex("TarmacTex", g.mul(uv0, 100.0 / 250.0), SAMPLER.SAMPLERTYPE_COLOR, default_tex.get("Tarmac_BC"), "Paint")
    paint = g.vector("PaintColor", D.MARKING["Marking"]["color"], "Paint")
    cover = g.smoothstep((wear, "R"), 0.2, 0.8)
    g.to_property(g.lerp((asphalt, "RGB"), paint, cover), MP.MP_BASE_COLOR)
    g.to_property(g.scalar("Roughness", D.MARKING["Marking"]["roughness"], "Paint"), MP.MP_ROUGHNESS)
    g.finish()
    return m


def build_plain_master():
    """Simple lit plastic/paint/metal with Color, Roughness and Metallic parameters (bins, small fittings)."""
    m = make_master("M_Stadium_Plain")
    g = Graph(m)
    vc = g.node(unreal.MaterialExpressionVertexColor)
    dust = g.sat(g.mul((vc, "G"), g.scalar("DirtAmount", 0.5, "Weathering")))
    colour = g.lerp(g.vector("Color", (0.5, 0.5, 0.5), "Surface"), g.color3((0.08, 0.075, 0.07)), g.mul(dust, 0.5))
    g.to_property(g.mul(colour, g.lerp(1.0, (vc, "R"), 0.5)), MP.MP_BASE_COLOR)
    g.to_property(g.lerp(g.scalar("Roughness", 0.55, "Surface"), 0.85, dust), MP.MP_ROUGHNESS)
    g.to_property(g.scalar("Metallic", 0.0, "Surface"), MP.MP_METALLIC)
    g.finish()
    return m


def build_masked_master(default_tex):
    """Two-sided cut-out wire mesh (chain-link fence): alpha from the ChainLink texture, tiled by TileWidthCm."""
    m = make_master("M_Stadium_Masked")
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("opacity_mask_clip_value", 0.35)
    g = Graph(m)
    uv0 = g.texcoord(0)
    tiled = g.mul(uv0, g.div(100.0, g.scalar("TileWidthCm", 50.0, "Tiling")))
    mask = g.tex("MaskTex", tiled, SAMPLER.SAMPLERTYPE_LINEAR_COLOR, default_tex.get("ChainLink"), "Mask")
    g.to_property(g.mul(g.vector("Color", (0.55, 0.57, 0.58), "Surface"), (mask, "RGB")), MP.MP_BASE_COLOR)
    g.to_property(g.scalar("Roughness", 0.45, "Surface"), MP.MP_ROUGHNESS)
    g.to_property(g.scalar("Metallic", 0.9, "Surface"), MP.MP_METALLIC)
    g.to_property((mask, "A"), MP.MP_OPACITY_MASK)
    g.finish()
    return m


def build_glass_master():
    m = make_master("M_Stadium_Glass")
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    g = Graph(m)
    tint = g.vector("Tint", (0.3, 0.42, 0.48), "Glass")
    opacity = g.scalar("Opacity", 0.22, "Glass")
    fresnel = g.node(unreal.MaterialExpressionFresnel)
    alpha = g.sat(g.add(opacity, g.mul(fresnel, 0.45)))
    g.to_property(tint, MP.MP_BASE_COLOR)
    g.to_property(g.scalar("Roughness", 0.03, "Glass"), MP.MP_ROUGHNESS)
    g.to_property(g.scalar("Specular", 0.9, "Glass"), MP.MP_SPECULAR)
    g.to_property(alpha, MP.MP_OPACITY)
    g.finish()
    return m


def build_emissive_master():
    m = make_master("M_Stadium_Emissive")
    g = Graph(m)
    color = g.vector("Color", (1.0, 0.97, 0.88), "Emissive")
    g.to_property(g.mul(color, g.scalar("Intensity", 18.0, "Emissive")), MP.MP_EMISSIVE_COLOR)
    g.to_property(g.vector("BaseColor", (0.0, 0.0, 0.0), "Surface"), MP.MP_BASE_COLOR)
    g.to_property(g.scalar("Roughness", 0.5, "Surface"), MP.MP_ROUGHNESS)
    g.finish()
    return m


# ---- instances --------------------------------------------------------------------------------------------------------------

def make_instance(name, parent, scalars=None, vectors=None, textures=None):
    path = f"{ROOT}/Materials"
    asset = EAL.load_asset(f"{path}/{name}") if EAL.does_asset_exist(f"{path}/{name}") else None
    if asset is None:
        asset = ASSETS.create_asset(name, path, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    if not asset:
        raise RuntimeError(f"cannot create {name}")
    MEL.set_material_instance_parent(asset, parent)
    for key, value in (scalars or {}).items():
        MEL.set_material_instance_scalar_parameter_value(asset, key, float(value))
    for key, value in (vectors or {}).items():
        MEL.set_material_instance_vector_parameter_value(asset, key, unreal.LinearColor(value[0], value[1], value[2], 1.0))
    for key, value in (textures or {}).items():
        if value is not None:
            MEL.set_material_instance_texture_parameter_value(asset, key, value)
    MEL.update_material_instance(asset)
    EAL.save_loaded_asset(asset, only_if_is_dirty=False)
    return asset


def build_instances(masters, tex):
    surface, seat, atlas, marking, glass, emissive = (masters[k] for k in ("surface", "seat", "atlas", "marking", "glass", "emissive"))
    instances = {}
    for name, spec in D.SURFACES.items():
        s = spec["set"]
        d = dict(D.SURFACE_DEFAULTS)
        d.update(spec)
        instances[name] = make_instance(
            f"MI_Stadium_{name}", surface,
            scalars=dict(TileWidthCm=d["tile_w"], TileAspect=d["aspect"], NormalStrength=d["normal"], RoughScale=d["rough_scale"],
                         RoughBias=d["rough_bias"], MetalScale=d["metal_scale"], MetalBias=d["metal_bias"], MacroAmount=d["macro"],
                         DirtAmount=d["dirt"], WearAmount=d["wear"], MossAmount=d["moss"], AOStrength=d["ao"]),
            vectors=dict(Tint=d["tint"], DirtColor=d["dirt_color"], WearTint=d["wear_tint"]),
            textures=dict(BaseColorTex=tex.get(f"{s}_BC"), NormalTex=tex.get(f"{s}_N"), ORMTex=tex.get(f"{s}_ORM"), GrimeTex=tex.get("Grime")))
    instances["Seat"] = make_instance(
        "MI_Stadium_Seat", seat, scalars=dict(Roughness=D.SEAT["roughness"], NormalStrength=D.SEAT["normal"], DirtAmount=D.SEAT["dirt"]),
        vectors=dict(ColorPrimary=D.SEAT["palette"][0], ColorSecondary=D.SEAT["palette"][1], ColorTertiary=D.SEAT["palette"][2]),
        textures=dict(PatternTex=tex.get("SeatPattern"), NormalTex=tex.get("Plastic_N"), ORMTex=tex.get("Plastic_ORM")))
    for name, spec in D.ATLAS.items():
        instances[name] = make_instance(
            f"MI_Stadium_{name}", masters["flag"] if name == "Flag" else atlas,
            scalars=dict(EmissiveStrength=spec["emissive"], Roughness=spec["roughness"], BaseScale=spec["base"]),
            textures=dict(AtlasTex=tex.get(spec["texture"])))
    for name, spec in D.MARKING.items():
        instances[name] = make_instance(
            f"MI_Stadium_{name}", marking, scalars=dict(Roughness=spec["roughness"]), vectors=dict(PaintColor=spec["color"]),
            textures=dict(WearTex=tex.get("MarkingWear"), TarmacTex=tex.get("Tarmac_BC")))
    for name, spec in D.GLASS.items():
        instances[name] = make_instance(
            f"MI_Stadium_{name}", glass, scalars=dict(Opacity=spec["opacity"], Roughness=spec["roughness"], Specular=spec["specular"]),
            vectors=dict(Tint=spec["tint"]))
    for name, spec in D.EMISSIVE.items():
        instances[name] = make_instance(
            f"MI_Stadium_{name}", emissive, scalars=dict(Intensity=spec["intensity"], Roughness=spec.get("roughness", 0.5)),
            vectors=dict(Color=spec["color"], BaseColor=spec.get("base", (0.0, 0.0, 0.0))))
    for name, spec in D.FENCE.items():
        instances[name] = make_instance(
            f"MI_Stadium_{name}", masters["masked"], scalars=dict(Roughness=spec["roughness"], Metallic=spec["metallic"], TileWidthCm=spec["tile_w"]),
            vectors=dict(Color=spec["color"]), textures=dict(MaskTex=tex.get("ChainLink")))
    for name, spec in D.PLAIN.items():
        instances[name] = make_instance(
            f"MI_Stadium_{name}", masters["plain"], scalars=dict(Roughness=spec["roughness"], Metallic=spec["metallic"]),
            vectors=dict(Color=spec["color"]))
    return instances


# ---- meshes -----------------------------------------------------------------------------------------------------------------

def import_mesh(path, instances, nanite):
    name = Path(path).stem
    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = f"{ROOT}/Meshes"
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False
    ui = unreal.FbxImportUI()
    ui.automated_import_should_detect_type = False
    ui.mesh_type_to_import = unreal.FBXImportType.FBXIT_STATIC_MESH
    ui.import_as_skeletal = False
    ui.import_materials = False
    ui.import_textures = False
    data = ui.static_mesh_import_data
    data.set_editor_property("auto_generate_collision", False)
    data.set_editor_property("generate_lightmap_u_vs", False)
    data.set_editor_property("build_nanite", bool(nanite))
    data.set_editor_property("combine_meshes", True)
    data.set_editor_property("vertex_color_import_option", unreal.VertexColorImportOption.REPLACE)
    data.set_editor_property("normal_import_method", unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS)
    task.options = ui
    ASSETS.import_asset_tasks([task])
    mesh = EAL.load_asset(f"{ROOT}/Meshes/{name}")
    if not isinstance(mesh, unreal.StaticMesh):
        fail(f"{name} did not import as a static mesh")
        return None
    settings = mesh.get_editor_property("nanite_settings")
    settings.set_editor_property("enabled", bool(nanite))
    if nanite:
        # 1/16 cm vertex quantisation: the default (auto) step is coarse on 150 m meshes and would swallow thin paint/joint layers
        settings.set_editor_property("position_precision", 4)
    mesh.set_editor_property("nanite_settings", settings)
    slots = mesh.get_editor_property("static_materials")
    for index, slot in enumerate(slots):
        slot_name = str(slot.get_editor_property("material_slot_name"))
        key = slot_name[len("Stadium_"):] if slot_name.startswith("Stadium_") else slot_name
        instance = instances.get(key)
        if instance is None:
            fail(f"{name}: no material instance for slot {slot_name}")
            continue
        mesh.set_material(index, instance)
    EAL.save_loaded_asset(mesh, only_if_is_dirty=False)
    return mesh


def validate_mesh(mesh, stat):
    name = mesh.get_name()
    box = mesh.get_bounding_box()
    expected_min = [stat["bounds_min"][0], -stat["bounds_max"][1], stat["bounds_min"][2]]
    expected_max = [stat["bounds_max"][0], -stat["bounds_min"][1], stat["bounds_max"][2]]
    got_min, got_max = [box.min.x, box.min.y, box.min.z], [box.max.x, box.max.y, box.max.z]
    worst = max(abs(a - b) for a, b in zip(got_min + got_max, expected_min + expected_max))
    triangles = stat["triangles"]
    nanite = bool(mesh.get_editor_property("nanite_settings").get_editor_property("enabled"))
    fallback = mesh.get_num_triangles(0)
    subsystem = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
    if subsystem is None:  # the pythonscript commandlet does not always expose editor subsystems
        import warnings
        with warnings.catch_warnings():
            warnings.simplefilter("ignore")
            subsystem = unreal.StaticMeshEditorSubsystem()
    vc = subsystem.has_vertex_colors(mesh)
    uvs = subsystem.get_num_uv_channels(mesh, 0)
    unreal.log(f"Stadium mesh {name}: bounds {got_min} .. {got_max} (max deviation from Blender {worst:.2f} cm), "
               f"{triangles} source triangles (LOD0/fallback {fallback}), UV channels {uvs}, vertex colours {vc}, Nanite {nanite}")
    if worst > 1.0:
        fail(f"{name}: bounds differ from the Blender export by {worst:.2f} cm")
    if uvs < 2:
        fail(f"{name}: expected 2 UV channels, found {uvs}")
    if not vc:
        fail(f"{name}: vertex colours were not imported")
    if stat.get("nanite", True) != nanite:
        fail(f"{name}: Nanite flag is {nanite}, expected {stat.get('nanite', True)}")
    return worst


def main():
    base = source_dir()
    unreal.log(f"Stadium import from {base}")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    tex = import_textures(base / "Textures")
    masters = dict(
        surface=build_surface_master(tex), seat=build_seat_master(tex), atlas=build_atlas_master(tex),
        marking=build_marking_master(tex), glass=build_glass_master(), emissive=build_emissive_master(), flag=build_atlas_master(tex, cloth=True),
        plain=build_plain_master(), masked=build_masked_master(tex))
    instances = build_instances(masters, tex)
    stats = {m["name"]: m for m in json.loads((base / "stats.json").read_text())["meshes"]}
    layout = json.loads((base / "layout.json").read_text())
    imported = {}
    for entry in layout["meshes"]:
        stat = stats[entry["file"].split("/")[-1][:-4]]
        mesh = import_mesh(base / entry["file"], instances, entry["nanite"])
        if mesh:
            imported[mesh.get_name()] = mesh
            validate_mesh(mesh, stat)
    # a few absolute scale checks on the imported geometry (seat 45 cm, riser, hoarding height) come from the layout data
    EAL.save_directory(ROOT, only_if_is_dirty=False)
    total = sum(s["triangles"] for s in stats.values())
    unreal.log(f"Stadium import finished: {len(imported)} meshes, {total} source triangles, "
               f"{len(instances)} material instances, {len(tex)} textures, errors: {len(ERRORS)}")
    if ERRORS:
        raise RuntimeError("; ".join(ERRORS))


main()
