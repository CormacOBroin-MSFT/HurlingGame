"""Upgrade hurler materials in /Game/Ashfield/Hurler/Surfaces:
- Real CC0 2K Fabric030 / Leather026 / Wood049 / Skin micro-surface maps
- Dedicated Subsurface Scattering skin shader (M_HurlerSkin)
- Matte athletic polyester jersey (M_HurlerJersey, no fake horizontal sine waves)
- Crisp Inter.ttf athletic numerals (M_HurlerNumbers, flush 0.08 cm offset, no 7-segment digits)
- Realistic eye gloss, helmet clearcoat, brushed steel cage, and cloth roughness
"""

import os
from pathlib import Path
import unreal

ROOT = "/Game/Ashfield/Hurler/Surfaces"
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary
MAT = unreal.MaterialEditingLibrary
S = unreal.MaterialSamplerType
MP = unreal.MaterialProperty


def load_or_create(name, cls, factory):
    path = f"{ROOT}/{name}"
    existing = unreal.load_asset(f"{path}.{name}") or (EDIT.load_asset(path) if EDIT.does_asset_exist(path) else None)
    return existing if isinstance(existing, cls) else ASSETS.create_asset(name, ROOT, cls, factory())


def import_tex(path: Path, kind: str):
    name = path.stem
    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = ROOT
    task.destination_name = name
    task.automated = task.replace_existing = task.replace_existing_settings = True
    task.save = False
    ASSETS.import_asset_tasks([task])
    tex = EDIT.load_asset(f"{ROOT}/{name}")
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError(f"Failed to import {path}")
    if kind == "normal":
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        tex.set_editor_property("flip_green_channel", True)
        tex.set_editor_property("max_texture_size", 2048)
    elif kind == "mask":
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
        tex.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
        tex.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
        tex.set_editor_property("max_texture_size", 2048)
    else:
        tex.set_editor_property("srgb", True)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
        tex.set_editor_property("max_texture_size", 2048)
    EDIT.save_loaded_asset(tex, only_if_is_dirty=False)
    return tex


def wire(src, pin, dst, name):
    if not MAT.connect_material_expressions(src, pin, dst, name):
        raise RuntimeError(f"Cannot connect {src.get_name()}.{pin} -> {dst.get_name()}.{name}")


def build_skin_master(skin_bc, skin_n):
    m = load_or_create("M_HurlerSkin", unreal.Material, unreal.MaterialFactoryNew)
    m.set_editor_property("used_with_skeletal_mesh", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_SUBSURFACE)
    MAT.delete_all_material_expressions(m)

    uv = MAT.create_material_expression(m, unreal.MaterialExpressionTextureCoordinate, -920, -100)
    uv.set_editor_property("coordinate_index", 1)
    tint = MAT.create_material_expression(m, unreal.MaterialExpressionVectorParameter, -650, -320)
    tint.set_editor_property("parameter_name", "Color")
    tint.set_editor_property("default_value", unreal.LinearColor(0.55, 0.30, 0.20, 1.0))

    bc = MAT.create_material_expression(m, unreal.MaterialExpressionTextureSample, -650, -120)
    bc.set_editor_property("texture", skin_bc)
    bc.set_editor_property("sampler_type", S.SAMPLERTYPE_COLOR)
    wire(uv, "", bc, "UVs")

    n = MAT.create_material_expression(m, unreal.MaterialExpressionTextureSample, -650, 140)
    n.set_editor_property("texture", skin_n)
    n.set_editor_property("sampler_type", S.SAMPLERTYPE_NORMAL)
    wire(uv, "", n, "UVs")

    flat = MAT.create_material_expression(m, unreal.MaterialExpressionConstant3Vector, -650, 360)
    flat.set_editor_property("constant", unreal.LinearColor(0, 0, 1, 1))
    n_lerp = MAT.create_material_expression(m, unreal.MaterialExpressionLinearInterpolate, -350, 180)
    n_lerp.set_editor_property("const_alpha", 0.38)
    wire(flat, "", n_lerp, "A")
    wire(n, "RGB", n_lerp, "B")

    c_lerp = MAT.create_material_expression(m, unreal.MaterialExpressionLinearInterpolate, -380, -140)
    c_lerp.set_editor_property("const_a", 1.0)
    c_lerp.set_editor_property("const_alpha", 0.45)
    wire(bc, "RGB", c_lerp, "B")

    col = MAT.create_material_expression(m, unreal.MaterialExpressionMultiply, -140, -240)
    wire(tint, "RGB", col, "A")
    wire(c_lerp, "", col, "B")

    sss = MAT.create_material_expression(m, unreal.MaterialExpressionConstant3Vector, -220, 380)
    sss.set_editor_property("constant", unreal.LinearColor(0.72, 0.22, 0.12, 1.0))
    op = MAT.create_material_expression(m, unreal.MaterialExpressionConstant, -220, 500)
    op.set_editor_property("r", 0.48)
    rough = MAT.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -220, 600)
    rough.set_editor_property("parameter_name", "Roughness")
    rough.set_editor_property("default_value", 0.50)
    spec = MAT.create_material_expression(m, unreal.MaterialExpressionConstant, -220, 700)
    spec.set_editor_property("r", 0.38)

    for expr, prop in ((col, MP.MP_BASE_COLOR), (n_lerp, MP.MP_NORMAL), (rough, MP.MP_ROUGHNESS),
                       (spec, MP.MP_SPECULAR), (sss, MP.MP_SUBSURFACE_COLOR), (op, MP.MP_OPACITY)):
        MAT.connect_material_property(expr, "", prop)
    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)
    return m


def build_jersey(cloth_bc, cloth_n):
    m = load_or_create("M_HurlerJersey", unreal.Material, unreal.MaterialFactoryNew)
    m.set_editor_property("used_with_skeletal_mesh", True)
    MAT.delete_all_material_expressions(m)

    def node(kind, x, y, **props):
        e = MAT.create_material_expression(m, kind, x, y)
        for k, v in props.items():
            e.set_editor_property(k, v)
        return e

    pos = node(unreal.MaterialExpressionPreSkinnedPosition, -1230, -240)
    rest = node(unreal.MaterialExpressionVertexInterpolator, -950, -240)
    wire(pos, "", rest, "")
    uv = node(unreal.MaterialExpressionTextureCoordinate, -970, 100, coordinate_index=1)
    colour = node(unreal.MaterialExpressionVectorParameter, -690, -540, parameter_name="Color",
                  default_value=unreal.LinearColor(.018, .15, .20, 1.0))
    accent = node(unreal.MaterialExpressionVectorParameter, -690, -350, parameter_name="SecondaryColor",
                  default_value=unreal.LinearColor(.83, .42, .04, 1.0))
    base = node(unreal.MaterialExpressionTextureSample, -645, 100, texture=cloth_bc, sampler_type=S.SAMPLERTYPE_COLOR)
    detail = node(unreal.MaterialExpressionTextureSample, -645, 355, texture=cloth_n, sampler_type=S.SAMPLERTYPE_NORMAL)
    wire(uv, "", base, "UVs")
    wire(uv, "", detail, "UVs")

    # Authentic matte athletic jersey: clean club panels, fine stitching seams, Ashfield crest, zero fake sine striping
    finish = node(unreal.MaterialExpressionCustom, -200, -360,
                  output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3, code="""
float sideX = abs(Rest.x);
float sidePanel = smoothstep(14.5, 20.5, sideX) * (1 - smoothstep(142, 149, Rest.z));
float seamX = 15.6 + 1.8 * cos((Rest.z - 103) * .063);
float seam = (1 - smoothstep(.1, .45, abs(sideX - seamX))) * (1 - smoothstep(141, 147, Rest.z));
float collarShadow = smoothstep(145, 153, Rest.z) * (1 - smoothstep(8, 15, sideX));
float3 textile = Shirt * lerp(1.0, Weave, 0.55) * (1.0 - .18 * sidePanel - .10 * collarShadow);
textile = lerp(textile, Shirt * .62, seam * .65);

// Original Ashfield crest: stitched shield with crossed ash hurleys
float2 p = (Rest.xz - float2(9.4, 137.0)) / float2(4.0, 4.85);
float d = max(abs(p.x) - (p.y > 0 ? 1 : .47 + .53 * saturate(p.y + 1)), abs(p.y) - 1);
float aa = max(fwidth(d), .025);
float front = smoothstep(5, 9, Rest.y);
float edge = (1 - smoothstep(-aa, aa, d)) * front;
float inset = 1 - smoothstep(-.18 - aa, -.18 + aa, d);
float2 v = abs(p);
float sticks = (1 - smoothstep(.055, .105 + aa, abs(v.x - v.y * .73))) * (1 - smoothstep(.57, .72, v.y));
float2 tip = abs(float2(v.x - .43, p.y - .54));
float blades = (1 - smoothstep(.10, .145 + aa, tip.x)) * (1 - smoothstep(.08, .125 + aa, tip.y));
float thread = .90 + .10 * sin(18 * p.x + 19 * p.y);
float3 badge = lerp(Accent * thread, lerp(float3(.018,.035,.038), float3(.81,.75,.59), max(sticks, blades)), inset);
return lerp(textile, badge, edge);
""")
    sources = {"Rest": (rest, ""), "Shirt": (colour, "RGB"), "Accent": (accent, "RGB"), "Weave": (base, "R")}
    inputs = []
    for k in sources:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", k)
        inputs.append(ci)
    finish.set_editor_property("inputs", inputs)
    for k, (src, pin) in sources.items():
        wire(src, pin, finish, k)

    rough = node(unreal.MaterialExpressionConstant, -210, 170, r=0.84)
    spec = node(unreal.MaterialExpressionConstant, -210, 290, r=0.22)
    for expr, pin, prop in ((finish, "", MP.MP_BASE_COLOR), (detail, "RGB", MP.MP_NORMAL),
                            (rough, "", MP.MP_ROUGHNESS), (spec, "", MP.MP_SPECULAR)):
        MAT.connect_material_property(expr, pin, prop)
    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)


def build_numbers(num_tex):
    m = load_or_create("M_HurlerNumbers", unreal.Material, unreal.MaterialFactoryNew)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    m.set_editor_property("used_with_skeletal_mesh", True)
    MAT.delete_all_material_expressions(m)

    def node(kind, x, y, **props):
        e = MAT.create_material_expression(m, kind, x, y)
        for k, v in props.items():
            e.set_editor_property(k, v)
        return e

    uv = node(unreal.MaterialExpressionTextureCoordinate, -740, -100)
    digit_a = node(unreal.MaterialExpressionScalarParameter, -740, 80, parameter_name="DigitA", default_value=1)
    digit_b = node(unreal.MaterialExpressionScalarParameter, -740, 220, parameter_name="DigitB", default_value=1)
    atlas = node(unreal.MaterialExpressionTextureObjectParameter, -740, 360, parameter_name="NumberAtlas",
                 texture=num_tex, sampler_type=S.SAMPLERTYPE_MASKS)

    mask = node(unreal.MaterialExpressionCustom, -260, 0,
                output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT1, code="""
bool twoDigits = DigitA >= 0.0;
float pick = -1.0;
float localU = 0.0;
if (twoDigits)
{
    pick = UV.x < 0.5 ? DigitA : DigitB;
    localU = frac(UV.x * 2.0);
}
else
{
    // Centre single-digit numbers cleanly on the jersey chest/back
    if (UV.x < 0.25 || UV.x > 0.75) return 0.0;
    pick = DigitB;
    localU = (UV.x - 0.25) * 2.0;
}
if (pick < 0.0) return 0.0;
float cell = clamp(round(pick), 0.0, 9.0);
float u = (cell + 0.02 + 0.96 * saturate(localU)) * 0.1;
float v = 0.02 + 0.96 * saturate(UV.y);
float sampleVal = NumberAtlas.Sample(NumberAtlasSampler, float2(u, v)).r;
return smoothstep(0.35, 0.65, sampleVal);
""")
    sources = {"UV": uv, "DigitA": digit_a, "DigitB": digit_b, "NumberAtlas": atlas}
    inputs = []
    for k in sources:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", k)
        inputs.append(ci)
    mask.set_editor_property("inputs", inputs)
    for k, src in sources.items():
        wire(src, "", mask, k)

    colour = node(unreal.MaterialExpressionVectorParameter, -265, -240, parameter_name="Color",
                  default_value=unreal.LinearColor(0.88, 0.89, 0.86, 1.0))
    rough = node(unreal.MaterialExpressionConstant, -265, -80, r=0.78)
    spec = node(unreal.MaterialExpressionConstant, -265, 200, r=0.24)
    # Keep numbers flush on the cloth (0.08 cm instead of 0.85 cm hovering off the chest!)
    wn = node(unreal.MaterialExpressionVertexNormalWS, -655, 520)
    lift = node(unreal.MaterialExpressionMultiply, -260, 520, const_b=0.08)
    wire(wn, "", lift, "A")

    for expr, prop in ((mask, MP.MP_OPACITY_MASK), (colour, MP.MP_BASE_COLOR),
                       (rough, MP.MP_ROUGHNESS), (spec, MP.MP_SPECULAR), (lift, MP.MP_WORLD_POSITION_OFFSET)):
        MAT.connect_material_property(expr, "", prop)
    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous([ROOT], True)
    tex_dir = Path(os.environ["ASHFIELD_HURLER_SURFACES"]).resolve()

    textures = {
        fam: (import_tex(tex_dir / f"T_Hurler{fam}_BC.png", "color"),
              import_tex(tex_dir / f"T_Hurler{fam}_N.png", "normal"))
        for fam in ("Cloth", "Leather", "Ash", "Skin")
    }
    num_tex = import_tex(tex_dir / "T_HurlerNumbers_M.png", "mask")

    skin_master = build_skin_master(*textures["Skin"])
    build_jersey(*textures["Cloth"])
    build_numbers(num_tex)

    for slot, rough in (("SkinBody", 0.52), ("SkinHead", 0.48)):
        inst = unreal.load_asset(f"{ROOT}/MI_Hurler_{slot}.MI_Hurler_{slot}")
        if isinstance(inst, unreal.MaterialInstanceConstant):
            MAT.set_material_instance_parent(inst, skin_master)
            MAT.set_material_instance_scalar_parameter_value(inst, "Roughness", rough)
            MAT.update_material_instance(inst)
            EDIT.save_loaded_asset(inst, only_if_is_dirty=False)

    tuned = {
        "JerseyTrim": ("Cloth", 0.84, 0.0, 0.65),
        "Shorts": ("Cloth", 0.82, 0.0, 0.65),
        "Socks": ("Cloth", 0.88, 0.0, 0.70),
        "Boots": ("Leather", 0.36, 0.0, 0.72),
        "BootSole": ("Leather", 0.78, 0.0, 0.65),
        "Hurley": ("Ash", 0.44, 0.0, 0.80),
        "HurleyGrip": ("Leather", 0.76, 0.0, 0.72),
        "Helmet": (None, 0.22, 0.0, 0.0),
        "HelmetTrim": (None, 0.66, 0.0, 0.0),
        "Cage": (None, 0.36, 0.85, 0.0),
        "HurleyBand": (None, 0.42, 0.72, 0.0),
        "Eyes": (None, 0.06, 0.0, 0.0),
        "Hair": (None, 0.58, 0.0, 0.0),
        "Brows": (None, 0.62, 0.0, 0.0),
        "Teeth": (None, 0.24, 0.0, 0.0),
    }
    for slot, (fam, rough, metal, strength) in tuned.items():
        inst = unreal.load_asset(f"{ROOT}/MI_Hurler_{slot}.MI_Hurler_{slot}")
        if isinstance(inst, unreal.MaterialInstanceConstant):
            MAT.set_material_instance_scalar_parameter_value(inst, "Roughness", rough)
            MAT.set_material_instance_scalar_parameter_value(inst, "Metallic", metal)
            MAT.set_material_instance_scalar_parameter_value(inst, "DetailAmount", strength)
            if fam:
                MAT.set_material_instance_texture_parameter_value(inst, "DetailColor", textures[fam][0])
                MAT.set_material_instance_texture_parameter_value(inst, "DetailNormal", textures[fam][1])
            MAT.update_material_instance(inst)
            EDIT.save_loaded_asset(inst, only_if_is_dirty=False)

    EDIT.save_directory(ROOT, only_if_is_dirty=False)
    unreal.log("Hurler surfaces upgraded: CC0 2K PBR, SSS skin, matte jersey, Inter.ttf flush numbers.")


if __name__ == "__main__":
    main()
