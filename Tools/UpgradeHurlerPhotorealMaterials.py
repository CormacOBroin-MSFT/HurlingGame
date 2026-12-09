"""Upgrade all Ashfield hurler character materials in /Game/Ashfield/Hurler/Surfaces to UE 5.7 photorealism.

Builds and verifies:
  - SP_HurlerSkin (USubsurfaceProfile: Burley AFIS normalized diffusion + dual-lobe specular)
  - M_HurlerSkin (MSM_SubsurfaceProfile: 3D rest-space anatomical face/head maps, per-zone T-zone/cheek/body
    roughness, 2K micro-pore normals, VertexColor.B cavity AO, dynamic MudAmount/GrassStainAmount/SweatAmount)
  - M_HurlerJersey (MSM_Cloth: microfiber fuzz sheen, CC0 2K Fabric030 BC/N/RA, stitched Ashfield shield crest,
    breathable side panels, VertexColor.B fold AO, live MudAmount/GrassStainAmount/SweatAmount)
  - M_HurlerCloth (MSM_Cloth: Shorts, GAA hooped Socks, JerseyTrim with CC0 Fabric030 & live wear/sweat)
  - M_HurlerHelmet (MSM_ClearCoat: ClearCoat 0.88 / ClearCoatRoughness 0.08 polycarbonate Mycro/Cooper shell
    with CC0 Plastic011 micro-scuffs, VertexColor.B vent/rib AO, dynamic mud/grass/sweat)
  - M_HurlerHair (Anisotropic directional strand-flow hair/beards/brows/lashes with T_HurlerHair_BC/N/R,
    root-to-tip AO, silky highlight breakup)
  - M_HurlerEyes (MSM_ClearCoat wet cornea 1.0 / roughness 0.035 + exact PreSkinnedPosition projected photoreal
    sclera/veins/limbal-ring/hazel-iris/pupil + concave iris caustic bowl normal)
  - M_HurlerSurface (Upgraded equipment/boots/hurley/brushed-steel-cage/trim/teeth with CC0 Leather026,
    Wood049, Metal049A BC/N/R, VertexColor.B cavity AO, and dynamic MudAmount/GrassStainAmount)
  - M_HurlerNumbers (BLEND_MASKED Inter.ttf crisp flush numerals with cloth weave normal, AO & dirt wear)
  - All 20 MI_Hurler_* MaterialInstanceConstant assets preserved with exact contract names & parameters.

All texture lookups use native MaterialExpressionTextureSample nodes (zero raw HLSL .Sample() or ddx/ddy calls)
so every material compiles cleanly under DX12 PCD3D_SM6 + SkinCache + Hardware Ray Tracing Lumen HitLighting.

Environment:
    ASHFIELD_HURLER_SURFACES  folder containing the 2K PNGs built by Tools/BuildHurlerPhotorealSurfaces.py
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
TA = unreal.TextureAddress


# ====================================================================================================================
# HELPERS
# ====================================================================================================================


def log(msg: str):
    unreal.log(f"[UpgradeHurlerPhotoreal] {msg}")


def load_or_create(name: str, cls, factory):
    path = f"{ROOT}/{name}"
    existing = unreal.load_asset(f"{path}.{name}") or (EDIT.load_asset(path) if EDIT.does_asset_exist(path) else None)
    if isinstance(existing, cls):
        return existing
    asset = ASSETS.create_asset(name, ROOT, cls, factory())
    if not isinstance(asset, cls):
        raise RuntimeError(f"Failed to create {cls.__name__} at {path}")
    return asset


def import_tex(path: Path, kind: str, wrap_x=True, wrap_y=True):
    if not path.exists():
        raise RuntimeError(f"Missing texture source: {path}")
    name = path.stem
    task = unreal.AssetImportTask()
    task.filename = str(path.resolve())
    task.destination_path = ROOT
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False
    ASSETS.import_asset_tasks([task])

    tex = EDIT.load_asset(f"{ROOT}/{name}")
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError(f"Failed to import Texture2D {path}")

    if kind == "normal":
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        tex.set_editor_property("flip_green_channel", True)
        tex.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER_NORMAL_MAP)
        tex.set_editor_property("max_texture_size", 2048)
    elif kind == "mask":
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
        tex.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER_SPECULAR)
        tex.set_editor_property("max_texture_size", 2048)
    else:
        tex.set_editor_property("srgb", True)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
        tex.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER)
        tex.set_editor_property("max_texture_size", 2048)

    tex.set_editor_property("address_x", TA.TA_WRAP if wrap_x else TA.TA_CLAMP)
    tex.set_editor_property("address_y", TA.TA_WRAP if wrap_y else TA.TA_CLAMP)
    EDIT.save_loaded_asset(tex, only_if_is_dirty=False)
    return tex


def make_node(mat, cls, x, y, **props):
    expr = MAT.create_material_expression(mat, cls, x, y)
    for k, v in props.items():
        expr.set_editor_property(k, v)
    return expr


def wire(src, src_pin, dst, dst_pin):
    if not MAT.connect_material_expressions(src, src_pin, dst, dst_pin):
        raise RuntimeError(f"Cannot connect {src.get_name()}.{src_pin} -> {dst.get_name()}.{dst_pin}")


def make_custom(mat, x, y, out_type, code, sources: dict):
    """Create a MaterialExpressionCustom and wire its named inputs {name: (expr, pin)}."""
    expr = make_node(mat, unreal.MaterialExpressionCustom, x, y, output_type=out_type, code=code)
    inputs = []
    for name in sources:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", name)
        inputs.append(ci)
    expr.set_editor_property("inputs", inputs)
    for name, (src, pin) in sources.items():
        wire(src, pin, expr, name)
    return expr


def connect_mma(mat, mma, connections: dict):
    """Connect {pin_name: (expr, src_pin)} into MakeMaterialAttributes and bind to MP_MATERIAL_ATTRIBUTES."""
    for dst_pin, (src, src_pin) in connections.items():
        wire(src, src_pin, mma, dst_pin)
    if not MAT.connect_material_property(mma, "", MP.MP_MATERIAL_ATTRIBUTES):
        raise RuntimeError(f"Cannot connect MakeMaterialAttributes -> MP_MATERIAL_ATTRIBUTES on {mat.get_name()}")


def make_rest_pos(mat, x=-1500, y=-300):
    pos = make_node(mat, unreal.MaterialExpressionPreSkinnedPosition, x, y)
    interp = make_node(mat, unreal.MaterialExpressionVertexInterpolator, x + 260, y)
    wire(pos, "", interp, "")
    return interp


def make_scaled_uv(mat, coord_index, scale_param_name, default_scale, x=-1350, y=100):
    uv = make_node(mat, unreal.MaterialExpressionTextureCoordinate, x, y, coordinate_index=coord_index)
    sc = make_node(mat, unreal.MaterialExpressionScalarParameter, x, y + 110,
                   parameter_name=scale_param_name, default_value=default_scale)
    mul = make_node(mat, unreal.MaterialExpressionMultiply, x + 210, y)
    wire(uv, "", mul, "A")
    wire(sc, "", mul, "B")
    return mul


def finish_material(mat):
    MAT.recompile_material(mat)
    EDIT.save_loaded_asset(mat, only_if_is_dirty=False)
    log(f"Compiled & saved {mat.get_name()} (shading={mat.get_editor_property('shading_model')})")
    return mat


# ====================================================================================================================
# 1. SUBSURFACE PROFILE: SP_HurlerSkin (Burley AFIS + Dual-Lobe Human Skin Specular)
# ====================================================================================================================


def build_subsurface_profile():
    sp = load_or_create("SP_HurlerSkin", unreal.SubsurfaceProfile, unreal.SubsurfaceProfileFactory)
    st = sp.get_editor_property("settings")
    # Physically calibrated athletic human skin Burley AFIS scattering + dual-lobe epidermis specular:
    # - MeanFreePathDistance 1.45 cm & warm hemoglobin MeanFreePathColor gives lifelike backlit ears/nose/lips
    #   without over-blurring pore normals or turning faces waxy.
    # - Dual-lobe specular (Roughness0=0.72 crisp oil lobe + Roughness1=1.32 broad velvet peach-fuzz lobe).
    st.set_editor_property("enable_burley", True)
    st.set_editor_property("enable_mean_free_path", True)
    st.set_editor_property("mean_free_path_distance", 1.45)
    st.set_editor_property("mean_free_path_color", unreal.LinearColor(1.00, 0.14, 0.08, 1.0))
    st.set_editor_property("surface_albedo", unreal.LinearColor(0.88, 0.36, 0.28, 1.0))
    st.set_editor_property("tint", unreal.LinearColor(1.0, 1.0, 1.0, 1.0))
    st.set_editor_property("world_unit_scale", 0.10)
    st.set_editor_property("normal_scale", 0.08)
    st.set_editor_property("roughness0", 0.72)
    st.set_editor_property("roughness1", 1.32)
    st.set_editor_property("lobe_mix", 0.82)
    st.set_editor_property("ior", 1.42)
    sp.set_editor_property("settings", st)
    EDIT.save_loaded_asset(sp, only_if_is_dirty=False)
    log("Saved SP_HurlerSkin (Burley AFIS + Dual-Lobe Skin Specular)")
    return sp


# ====================================================================================================================
# 2. M_HurlerSkin (MSM_SubsurfaceProfile + 3D Cylindrical Anatomical Head + Micro-Pores + Dynamic Wear/Sweat)
# ====================================================================================================================


def build_skin_master(sp_skin, tex: dict):
    m = load_or_create("M_HurlerSkin", unreal.Material, unreal.MaterialFactoryNew)
    m.set_editor_property("used_with_skeletal_mesh", True)
    m.set_editor_property("use_material_attributes", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_SUBSURFACE_PROFILE)
    m.set_editor_property("subsurface_profile", sp_skin)
    MAT.delete_all_material_expressions(m)

    rest = make_rest_pos(m, -1700, -420)
    vc = make_node(m, unreal.MaterialExpressionVertexColor, -1420, 520)
    uv_micro = make_scaled_uv(m, 1, "MicroTileScale", 1.85, -1550, 80)

    # Parameters (preserving Color + Roughness + adding anatomical/wear/sweat controls)
    color_p = make_node(m, unreal.MaterialExpressionVectorParameter, -1100, -760,
                        parameter_name="Color", default_value=unreal.LinearColor(0.55, 0.30, 0.20, 1.0))
    is_head = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -560,
                        parameter_name="IsHead", default_value=1.0)
    rough_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -460,
                        parameter_name="Roughness", default_value=0.46)
    n_str = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -360,
                      parameter_name="NormalStrength", default_value=0.60)
    sss_op = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -260,
                       parameter_name="SubsurfaceOpacity", default_value=0.92)
    wear_sc = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 620,
                        parameter_name="WearMaskScale", default_value=0.50)
    mud_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 720,
                      parameter_name="MudAmount", default_value=0.0)
    grass_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 820,
                        parameter_name="GrassStainAmount", default_value=0.0)
    sweat_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 920,
                        parameter_name="SweatAmount", default_value=0.0)

    # Exact 360-degree cylindrical UV in PreSkinnedPosition matching BuildHurlerPhotorealSurfaces.py
    head_uv = make_custom(
        m, -1180, -140, unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        """
float theta = atan2(Rest.x, Rest.y - 5.3);
float u = frac(0.5 + theta * 0.15915494);
float v = saturate((182.5 - Rest.z) / 31.0);
return float2(u, v);
""",
        {"Rest": (rest, "")},
    )

    # Native TextureSample nodes (100% DX12 SM6 + HWRT HitLighting safe!)
    head_bc = make_node(m, unreal.MaterialExpressionTextureSample, -860, -240,
                        texture=tex["T_HurlerHeadAnat_BC"], sampler_type=S.SAMPLERTYPE_COLOR)
    head_arm = make_node(m, unreal.MaterialExpressionTextureSample, -860, 0,
                         texture=tex["T_HurlerHeadAnat_ARM"], sampler_type=S.SAMPLERTYPE_MASKS)
    wire(head_uv, "", head_bc, "UVs")
    wire(head_uv, "", head_arm, "UVs")

    skin_bc = make_node(m, unreal.MaterialExpressionTextureSample, -860, 240,
                        texture=tex["T_HurlerSkin_BC"], sampler_type=S.SAMPLERTYPE_COLOR)
    skin_n = make_node(m, unreal.MaterialExpressionTextureSample, -860, 480,
                       texture=tex["T_HurlerSkin_N"], sampler_type=S.SAMPLERTYPE_NORMAL)
    skin_r = make_node(m, unreal.MaterialExpressionTextureSample, -860, 720,
                       texture=tex["T_HurlerSkin_R"], sampler_type=S.SAMPLERTYPE_MASKS)
    wire(uv_micro, "", skin_bc, "UVs")
    wire(uv_micro, "", skin_n, "UVs")
    wire(uv_micro, "", skin_r, "UVs")

    # Unified skin albedo + anatomical body warmth + mud/grass/sweat wear
    albedo_out = make_custom(
        m, -320, -340, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
float3 baseCol = Tint * lerp(float3(1.0, 1.0, 1.0), MicroBC, 0.42);

// Head uses 3D-baked anatomical face map; Body uses rest-space athletic forearm/knee/collar tone!
float ax = abs(Rest.x);
float forearmTan = smoothstep(20.0, 38.0, ax) * smoothstep(100.0, 118.0, Rest.z) * smoothstep(144.0, 128.0, Rest.z);
float kneeWarm = exp(-0.5 * pow((Rest.z - 55.0) / 7.5, 2.0)) * smoothstep(-4.0, 6.0, Rest.y);
float shinTan = smoothstep(37.0, 46.0, Rest.z) * smoothstep(70.0, 56.0, Rest.z);
float3 bodyAnat = float3(1.0, 1.0, 1.0);
bodyAnat *= lerp(float3(1.0, 1.0, 1.0), float3(0.95, 0.89, 0.82), saturate(forearmTan * 0.55 + shinTan * 0.45));
bodyAnat *= lerp(float3(1.0, 1.0, 1.0), float3(1.06, 0.92, 0.88), kneeWarm * 0.65);

float3 anatTint = lerp(bodyAnat, HeadBC, saturate(IsHead));
float3 skin = baseCol * anatTint;

// Subtle cavity darkening from VertexColor.B
skin *= lerp(0.84, 1.0, saturate(VC.b));

// Dynamic match wear: peat mud (VC.R) and turf chlorophyll stain (VC.G)
float noiseMod = 0.65 + 0.70 * MicroR.b;
float mudMask = saturate(VC.r * MudAmt * WearScale * 1.45 * noiseMod);
float grassMask = saturate(VC.g * GrassAmt * WearScale * 1.35 * noiseMod);
float3 mudCol = float3(0.042, 0.029, 0.018);
float3 grassCol = float3(0.048, 0.105, 0.028);
skin = lerp(skin, grassCol, grassMask * 0.62);
skin = lerp(skin, mudCol, mudMask * 0.86);

// Sweat slightly deepens skin albedo due to oil/moisture saturation
skin *= (1.0 - 0.06 * saturate(SweatAmt));
return saturate(skin);
""",
        {
            "Tint": (color_p, "RGB"),
            "MicroBC": (skin_bc, "RGB"),
            "HeadBC": (head_bc, "RGB"),
            "MicroR": (skin_r, "RGB"),
            "Rest": (rest, ""),
            "IsHead": (is_head, ""),
            "VC": (vc, ""),
            "WearScale": (wear_sc, ""),
            "MudAmt": (mud_p, ""),
            "GrassAmt": (grass_p, ""),
            "SweatAmt": (sweat_p, ""),
        },
    )

    # Scalar outputs packed into float4: (Roughness, Specular, Opacity(SSS), AO)
    pbr_pack = make_custom(
        m, -320, 80, unreal.CustomMaterialOutputType.CMOT_FLOAT4,
        """
float noiseMod = 0.65 + 0.70 * MicroR.b;
float mudMask = saturate(VC.r * MudAmt * WearScale * 1.45 * noiseMod);
float grassMask = saturate(VC.g * GrassAmt * WearScale * 1.35 * noiseMod);

// Anatomical per-zone roughness on head (T-zone 0.34, lips 0.30, cheeks 0.46, jaw/neck 0.55) vs body base roughness
float headRough = HeadARM.g + (BaseRough - 0.46) * 0.65;
float bodyRough = BaseRough + (MicroR.r - 0.48) * 0.24;
float rough = lerp(bodyRough, headRough + (MicroR.r - 0.48) * 0.16, saturate(IsHead));

// Match sweat glistens strongly on forehead, nose, temples, cheeks & forearms
float sweatZone = lerp(0.75, 0.65 + 0.35 * smoothstep(166.0, 177.0, Rest.z), saturate(IsHead));
float sweatEff = saturate(SweatAmt) * sweatZone * (0.70 + 0.30 * MicroR.b);
rough = lerp(rough, max(0.18, rough - 0.24), sweatEff);
rough = lerp(rough, 0.66, grassMask * 0.45);
rough = lerp(rough, 0.78, mudMask * 0.85);
rough = clamp(rough, 0.16, 0.92);

// Realistic human epidermis specular (F0 ~ 0.034 -> UE Specular ~ 0.42), boosted by sweat sheen, dulled by mud
float spec = lerp(0.42 + 0.14 * sweatEff, 0.24, mudMask * 0.75);

// In UE5 MSM_SubsurfaceProfile, Opacity scales the SSS scatter radius (0.85..0.95 clean skin, blocked under mud!)
float op = clamp(SSSOpacity * (1.0 - 0.82 * mudMask) * (1.0 - 0.30 * grassMask), 0.08, 1.0);

// Wire VertexColor.B cavity AO * 64-ray 3D Head AO * micro-pore AO into MP_AMBIENT_OCCLUSION!
float anatAO = lerp(1.0, HeadARM.r, saturate(IsHead));
float ao = clamp(VC.b * anatAO * lerp(1.0, MicroR.g, 0.55), 0.18, 1.0);

return float4(rough, spec, op, ao);
""",
        {
            "HeadARM": (head_arm, "RGB"),
            "MicroR": (skin_r, "RGB"),
            "BaseRough": (rough_p, ""),
            "IsHead": (is_head, ""),
            "Rest": (rest, ""),
            "VC": (vc, ""),
            "WearScale": (wear_sc, ""),
            "MudAmt": (mud_p, ""),
            "GrassAmt": (grass_p, ""),
            "SweatAmt": (sweat_p, ""),
            "SSSOpacity": (sss_op, ""),
        },
    )

    # Crisp pore + Langer line micro-normal (attenuated slightly where mud coats the skin)
    normal_out = make_custom(
        m, -320, 420, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
float3 n = lerp(float3(0.0, 0.0, 1.0), MicroN, clamp(NStr, 0.0, 1.2));
return normalize(n);
""",
        {"MicroN": (skin_n, "RGB"), "NStr": (n_str, "")},
    )

    r_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 20, r=True, g=False, b=False, a=False)
    s_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 110, r=False, g=True, b=False, a=False)
    o_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 200, r=False, g=False, b=True, a=False)
    a_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 290, r=False, g=False, b=False, a=True)
    for ch in (r_ch, s_ch, o_ch, a_ch):
        wire(pbr_pack, "", ch, "")

    mma = make_node(m, unreal.MaterialExpressionMakeMaterialAttributes, 240, -60)
    connect_mma(m, mma, {
        "BaseColor": (albedo_out, ""),
        "Roughness": (r_ch, ""),
        "Specular": (s_ch, ""),
        "Opacity": (o_ch, ""),
        "AmbientOcclusion": (a_ch, ""),
        "Normal": (normal_out, ""),
    })
    return finish_material(m)


# ====================================================================================================================
# 3. M_HurlerJersey (MSM_Cloth + CC0 Fabric030 + Ashfield Crest + Seams + Fold AO + Mud/Grass/Sweat)
# ====================================================================================================================


def build_jersey_master(tex: dict):
    m = load_or_create("M_HurlerJersey", unreal.Material, unreal.MaterialFactoryNew)
    m.set_editor_property("used_with_skeletal_mesh", True)
    m.set_editor_property("use_material_attributes", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_CLOTH)
    MAT.delete_all_material_expressions(m)

    rest = make_rest_pos(m, -1650, -400)
    vc = make_node(m, unreal.MaterialExpressionVertexColor, -1400, 520)
    uv = make_scaled_uv(m, 1, "TileScale", 1.15, -1480, 100)

    colour = make_node(m, unreal.MaterialExpressionVectorParameter, -1100, -760,
                       parameter_name="Color", default_value=unreal.LinearColor(0.018, 0.15, 0.20, 1.0))
    accent = make_node(m, unreal.MaterialExpressionVectorParameter, -1100, -560,
                       parameter_name="SecondaryColor", default_value=unreal.LinearColor(0.83, 0.42, 0.04, 1.0))
    rough_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -380,
                        parameter_name="Roughness", default_value=0.84)
    fuzz_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -280,
                       parameter_name="ClothFuzz", default_value=0.76)
    mud_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 620,
                      parameter_name="MudAmount", default_value=0.0)
    grass_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 720,
                        parameter_name="GrassStainAmount", default_value=0.0)
    sweat_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 820,
                        parameter_name="SweatAmount", default_value=0.0)

    c_bc = make_node(m, unreal.MaterialExpressionTextureSample, -860, 40,
                     texture=tex["T_HurlerCloth_BC"], sampler_type=S.SAMPLERTYPE_COLOR)
    c_n = make_node(m, unreal.MaterialExpressionTextureSample, -860, 280,
                    texture=tex["T_HurlerCloth_N"], sampler_type=S.SAMPLERTYPE_NORMAL)
    c_ra = make_node(m, unreal.MaterialExpressionTextureSample, -860, 520,
                     texture=tex["T_HurlerCloth_RA"], sampler_type=S.SAMPLERTYPE_MASKS)
    for ts in (c_bc, c_n, c_ra):
        wire(uv, "", ts, "UVs")

    # Authentic GAA interlock athletic jersey + breathable side mesh + stitched seams + Ashfield crest + dynamic wear
    jersey_bc = make_custom(
        m, -320, -340, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
float sideX = abs(Rest.x);
float sidePanel = smoothstep(14.5, 20.5, sideX) * (1.0 - smoothstep(142.0, 149.0, Rest.z));
float seamX = 15.6 + 1.8 * cos((Rest.z - 103.0) * 0.063);
float seam = (1.0 - smoothstep(0.10, 0.45, abs(sideX - seamX))) * (1.0 - smoothstep(141.0, 147.0, Rest.z));
float collarShadow = smoothstep(145.0, 153.0, Rest.z) * (1.0 - smoothstep(8.0, 15.0, sideX));

// Breathable athletic side-panel micro-mesh texture contrast
float3 textile = Shirt * lerp(1.0, Weave, 0.58) * (1.0 - 0.16 * sidePanel - 0.10 * collarShadow);
textile = lerp(textile, Shirt * 0.58, seam * 0.68);

// Original Ashfield stitched shield crest with crossed ash hurleys (zero fwidth -> 100% HWRT safe!)
float2 p = (Rest.xz - float2(9.4, 137.0)) / float2(4.0, 4.85);
float d = max(abs(p.x) - (p.y > 0.0 ? 1.0 : 0.47 + 0.53 * saturate(p.y + 1.0)), abs(p.y) - 1.0);
float aa = 0.028;
float front = smoothstep(5.0, 9.0, Rest.y);
float edge = (1.0 - smoothstep(-aa, aa, d)) * front;
float inset = 1.0 - smoothstep(-0.18 - aa, -0.18 + aa, d);
float2 v = abs(p);
float sticks = (1.0 - smoothstep(0.055, 0.105 + aa, abs(v.x - v.y * 0.73))) * (1.0 - smoothstep(0.57, 0.72, v.y));
float2 tip = abs(float2(v.x - 0.43, p.y - 0.54));
float blades = (1.0 - smoothstep(0.10, 0.145 + aa, tip.x)) * (1.0 - smoothstep(0.08, 0.125 + aa, tip.y));
float thread = 0.90 + 0.10 * sin(18.0 * p.x + 19.0 * p.y);
float3 badge = lerp(Accent * thread, lerp(float3(0.018, 0.035, 0.038), float3(0.81, 0.75, 0.59), max(sticks, blades)), inset);
float3 col = lerp(textile, badge, edge);

// Fold & crease cavity depth from VertexColor.B
col *= lerp(0.76, 1.0, saturate(VC.b));

// Sweat absorption darkening on upper chest, center back & underarms
float chestSweat = exp(-0.5 * (pow(Rest.x / 12.5, 2.0) + pow((Rest.z - 134.0) / 11.5, 2.0)));
float sweatMask = saturate(SweatAmt) * chestSweat * (0.65 + 0.35 * ClothRA.b);
col *= (1.0 - 0.28 * sweatMask);

// Dynamic mud splatter (VC.R) and grass skid stains (VC.G)
float wearNoise = 0.55 + 0.90 * ClothRA.b;
float mudMask = saturate(VC.r * MudAmt * 1.45 * wearNoise);
float grassMask = saturate(VC.g * GrassAmt * 1.40 * wearNoise);
col = lerp(col, float3(0.052, 0.118, 0.030), grassMask * 0.72);
col = lerp(col, float3(0.044, 0.030, 0.019), mudMask * 0.88);
return saturate(col);
""",
        {
            "Rest": (rest, ""),
            "Shirt": (colour, "RGB"),
            "Accent": (accent, "RGB"),
            "Weave": (c_bc, "R"),
            "ClothRA": (c_ra, "RGB"),
            "VC": (vc, ""),
            "MudAmt": (mud_p, ""),
            "GrassAmt": (grass_p, ""),
            "SweatAmt": (sweat_p, ""),
        },
    )

    # Grazing microfiber fuzz color for MSM_Cloth (SubsurfaceColor pin)
    fuzz_col = make_custom(
        m, -320, -20, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
float3 sheen = lerp(BaseCol * 1.45 + float3(0.04, 0.04, 0.04), float3(0.82, 0.82, 0.80), 0.28);
return saturate(sheen);
""",
        {"BaseCol": (jersey_bc, "")},
    )

    # Packed (Roughness, Specular, ClothAmount, AmbientOcclusion)
    pbr_pack = make_custom(
        m, -320, 260, unreal.CustomMaterialOutputType.CMOT_FLOAT4,
        """
float2 p = (Rest.xz - float2(9.4, 137.0)) / float2(4.0, 4.85);
float d = max(abs(p.x) - (p.y > 0.0 ? 1.0 : 0.47 + 0.53 * saturate(p.y + 1.0)), abs(p.y) - 1.0);
float badgeMask = (1.0 - smoothstep(-0.028, 0.028, d)) * smoothstep(5.0, 9.0, Rest.y);

float chestSweat = exp(-0.5 * (pow(Rest.x / 12.5, 2.0) + pow((Rest.z - 134.0) / 11.5, 2.0)));
float sweatMask = saturate(SweatAmt) * chestSweat * (0.65 + 0.35 * ClothRA.b);
float wearNoise = 0.55 + 0.90 * ClothRA.b;
float mudMask = saturate(VC.r * MudAmt * 1.45 * wearNoise);

// Fabric030 micro-roughness modulation around athletic matte jersey roughness; embroidered crest slightly sleeker
float rough = BaseRough + (ClothRA.r - 0.5) * 0.16;
rough = lerp(rough, 0.54, badgeMask * 0.85);
rough = lerp(rough, 0.56, sweatMask * 0.70);
rough = lerp(rough, 0.86, mudMask * 0.80);
rough = clamp(rough, 0.40, 0.96);

float spec = lerp(0.22, 0.36, badgeMask);
float clothAmt = clamp(ClothFuzz * (1.0 - 0.65 * badgeMask) * (1.0 - 0.85 * mudMask) * (1.0 - 0.45 * sweatMask), 0.0, 1.0);
float ao = clamp(VC.b * lerp(0.55, 1.0, ClothRA.g), 0.22, 1.0);
return float4(rough, spec, clothAmt, ao);
""",
        {
            "Rest": (rest, ""),
            "ClothRA": (c_ra, "RGB"),
            "BaseRough": (rough_p, ""),
            "ClothFuzz": (fuzz_p, ""),
            "VC": (vc, ""),
            "MudAmt": (mud_p, ""),
            "SweatAmt": (sweat_p, ""),
        },
    )

    r_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 200, r=True, g=False, b=False, a=False)
    s_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 290, r=False, g=True, b=False, a=False)
    c_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 380, r=False, g=False, b=True, a=False)
    a_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 470, r=False, g=False, b=False, a=True)
    for ch in (r_ch, s_ch, c_ch, a_ch):
        wire(pbr_pack, "", ch, "")

    mma = make_node(m, unreal.MaterialExpressionMakeMaterialAttributes, 240, -40)
    connect_mma(m, mma, {
        "BaseColor": (jersey_bc, ""),
        "Roughness": (r_ch, ""),
        "Specular": (s_ch, ""),
        "SubsurfaceColor": (fuzz_col, ""),
        "ClearCoat": (c_ch, ""),  # CustomData0 == Cloth Amount in MSM_Cloth!
        "AmbientOcclusion": (a_ch, ""),
        "Normal": (c_n, "RGB"),
    })
    return finish_material(m)


# ====================================================================================================================
# 4. M_HurlerCloth (MSM_Cloth for Shorts, GAA Hooped Socks & JerseyTrim)
# ====================================================================================================================


def build_cloth_master(tex: dict):
    m = load_or_create("M_HurlerCloth", unreal.Material, unreal.MaterialFactoryNew)
    m.set_editor_property("used_with_skeletal_mesh", True)
    m.set_editor_property("use_material_attributes", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_CLOTH)
    MAT.delete_all_material_expressions(m)

    rest = make_rest_pos(m, -1650, -400)
    vc = make_node(m, unreal.MaterialExpressionVertexColor, -1400, 520)
    uv = make_scaled_uv(m, 1, "TileScale", 1.15, -1480, 100)

    colour = make_node(m, unreal.MaterialExpressionVectorParameter, -1100, -760,
                       parameter_name="Color", default_value=unreal.LinearColor(0.75, 0.76, 0.74, 1.0))
    accent = make_node(m, unreal.MaterialExpressionVectorParameter, -1100, -560,
                       parameter_name="SecondaryColor", default_value=unreal.LinearColor(0.83, 0.42, 0.04, 1.0))
    rough_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -380,
                        parameter_name="Roughness", default_value=0.84)
    fuzz_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -280,
                       parameter_name="ClothFuzz", default_value=0.75)
    hoop_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -180,
                       parameter_name="HoopAmount", default_value=0.0)
    mud_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 620,
                      parameter_name="MudAmount", default_value=0.0)
    grass_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 720,
                        parameter_name="GrassStainAmount", default_value=0.0)
    sweat_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 820,
                        parameter_name="SweatAmount", default_value=0.0)

    c_bc = make_node(m, unreal.MaterialExpressionTextureSample, -860, 40,
                     texture=tex["T_HurlerCloth_BC"], sampler_type=S.SAMPLERTYPE_COLOR)
    c_n = make_node(m, unreal.MaterialExpressionTextureSample, -860, 280,
                    texture=tex["T_HurlerCloth_N"], sampler_type=S.SAMPLERTYPE_NORMAL)
    c_ra = make_node(m, unreal.MaterialExpressionTextureSample, -860, 520,
                     texture=tex["T_HurlerCloth_RA"], sampler_type=S.SAMPLERTYPE_MASKS)
    for ts in (c_bc, c_n, c_ra):
        wire(uv, "", ts, "UVs")

    cloth_bc = make_custom(
        m, -320, -320, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
// Optional authentic GAA twin-hooped accent cuff bands on Socks (Rest.z in 38.2..40.2 and 41.8..43.6 cm)
float hoop1 = smoothstep(37.9, 38.3, Rest.z) * (1.0 - smoothstep(40.1, 40.5, Rest.z));
float hoop2 = smoothstep(41.6, 42.0, Rest.z) * (1.0 - smoothstep(43.4, 43.8, Rest.z));
float hoop = saturate(hoop1 + hoop2) * saturate(HoopAmt);
float3 baseTint = lerp(ClothCol, Accent, hoop);

float3 col = baseTint * lerp(1.0, Weave, 0.56);
col *= lerp(0.75, 1.0, saturate(VC.b));

// Dynamic sweat, grass stain (VC.G) & mud splatter (VC.R)
col *= (1.0 - 0.16 * saturate(SweatAmt));
float wearNoise = 0.55 + 0.90 * ClothRA.b;
float mudMask = saturate(VC.r * MudAmt * 1.50 * wearNoise);
float grassMask = saturate(VC.g * GrassAmt * 1.45 * wearNoise);
col = lerp(col, float3(0.052, 0.118, 0.030), grassMask * 0.74);
col = lerp(col, float3(0.044, 0.030, 0.019), mudMask * 0.90);
return saturate(col);
""",
        {
            "Rest": (rest, ""),
            "ClothCol": (colour, "RGB"),
            "Accent": (accent, "RGB"),
            "HoopAmt": (hoop_p, ""),
            "Weave": (c_bc, "R"),
            "ClothRA": (c_ra, "RGB"),
            "VC": (vc, ""),
            "MudAmt": (mud_p, ""),
            "GrassAmt": (grass_p, ""),
            "SweatAmt": (sweat_p, ""),
        },
    )

    fuzz_col = make_custom(
        m, -320, -20, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
return saturate(lerp(BaseCol * 1.42 + float3(0.04, 0.04, 0.04), float3(0.82, 0.82, 0.80), 0.30));
""",
        {"BaseCol": (cloth_bc, "")},
    )

    pbr_pack = make_custom(
        m, -320, 260, unreal.CustomMaterialOutputType.CMOT_FLOAT4,
        """
float wearNoise = 0.55 + 0.90 * ClothRA.b;
float mudMask = saturate(VC.r * MudAmt * 1.50 * wearNoise);
float rough = BaseRough + (ClothRA.r - 0.5) * 0.18;
rough = lerp(rough, max(0.55, rough - 0.18), saturate(SweatAmt) * 0.55);
rough = lerp(rough, 0.88, mudMask * 0.80);
rough = clamp(rough, 0.45, 0.97);
float spec = 0.20;
float clothAmt = clamp(ClothFuzz * (1.0 - 0.88 * mudMask) * (1.0 - 0.35 * saturate(SweatAmt)), 0.0, 1.0);
float ao = clamp(VC.b * lerp(0.55, 1.0, ClothRA.g), 0.20, 1.0);
return float4(rough, spec, clothAmt, ao);
""",
        {
            "ClothRA": (c_ra, "RGB"),
            "BaseRough": (rough_p, ""),
            "ClothFuzz": (fuzz_p, ""),
            "VC": (vc, ""),
            "MudAmt": (mud_p, ""),
            "SweatAmt": (sweat_p, ""),
        },
    )

    r_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 200, r=True, g=False, b=False, a=False)
    s_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 290, r=False, g=True, b=False, a=False)
    c_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 380, r=False, g=False, b=True, a=False)
    a_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 470, r=False, g=False, b=False, a=True)
    for ch in (r_ch, s_ch, c_ch, a_ch):
        wire(pbr_pack, "", ch, "")

    mma = make_node(m, unreal.MaterialExpressionMakeMaterialAttributes, 240, -40)
    connect_mma(m, mma, {
        "BaseColor": (cloth_bc, ""),
        "Roughness": (r_ch, ""),
        "Specular": (s_ch, ""),
        "SubsurfaceColor": (fuzz_col, ""),
        "ClearCoat": (c_ch, ""),  # CustomData0 == Cloth Amount in MSM_Cloth!
        "AmbientOcclusion": (a_ch, ""),
        "Normal": (c_n, "RGB"),
    })
    return finish_material(m)


# ====================================================================================================================
# 5. M_HurlerHelmet (MSM_ClearCoat Polycarbonate Mycro/Cooper Shell + Micro-Scuffs + Vent/Crown-Rib AO)
# ====================================================================================================================


def build_helmet_master(tex: dict):
    m = load_or_create("M_HurlerHelmet", unreal.Material, unreal.MaterialFactoryNew)
    m.set_editor_property("used_with_skeletal_mesh", True)
    m.set_editor_property("use_material_attributes", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_CLEAR_COAT)
    MAT.delete_all_material_expressions(m)

    vc = make_node(m, unreal.MaterialExpressionVertexColor, -1350, 460)
    uv = make_scaled_uv(m, 1, "TileScale", 0.90, -1450, 80)

    colour = make_node(m, unreal.MaterialExpressionVectorParameter, -1080, -680,
                       parameter_name="Color", default_value=unreal.LinearColor(0.85, 0.86, 0.84, 1.0))
    cc_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1080, -480,
                     parameter_name="ClearCoat", default_value=0.88)
    ccr_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1080, -380,
                      parameter_name="ClearCoatRoughness", default_value=0.08)
    rough_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1080, -280,
                        parameter_name="Roughness", default_value=0.22)
    mud_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1080, 520,
                      parameter_name="MudAmount", default_value=0.0)
    grass_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1080, 620,
                        parameter_name="GrassStainAmount", default_value=0.0)
    sweat_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1080, 720,
                        parameter_name="SweatAmount", default_value=0.0)

    h_n = make_node(m, unreal.MaterialExpressionTextureSample, -840, 60,
                    texture=tex["T_HurlerHelmet_N"], sampler_type=S.SAMPLERTYPE_NORMAL)
    h_r = make_node(m, unreal.MaterialExpressionTextureSample, -840, 300,
                    texture=tex["T_HurlerHelmet_R"], sampler_type=S.SAMPLERTYPE_MASKS)
    wire(uv, "", h_n, "UVs")
    wire(uv, "", h_r, "UVs")

    helm_bc = make_custom(
        m, -320, -280, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
// Subtle scuff whitening on polycarbonate clash streaks + vent/rib cavity AO
float3 col = ShellCol;
col = lerp(col, col * 0.82 + float3(0.14, 0.14, 0.14), HelmR.b * 0.22);
col *= lerp(0.80, 1.0, saturate(VC.b));

float mudMask = saturate(VC.r * MudAmt * 1.40);
float grassMask = saturate(VC.g * GrassAmt * 1.35);
col = lerp(col, float3(0.055, 0.125, 0.032), grassMask * 0.65);
col = lerp(col, float3(0.045, 0.032, 0.020), mudMask * 0.85);
return saturate(col);
""",
        {
            "ShellCol": (colour, "RGB"),
            "HelmR": (h_r, "RGB"),
            "VC": (vc, ""),
            "MudAmt": (mud_p, ""),
            "GrassAmt": (grass_p, ""),
        },
    )

    # Pack (BaseRoughness, ClearCoat, ClearCoatRoughness, AO)
    pbr_pack = make_custom(
        m, -320, 120, unreal.CustomMaterialOutputType.CMOT_FLOAT4,
        """
float mudMask = saturate(VC.r * MudAmt * 1.40);
float grassMask = saturate(VC.g * GrassAmt * 1.35);
float dirt = saturate(mudMask + grassMask * 0.5);

float baseRough = clamp(BaseRough + (HelmR.r - 0.22) * 0.75 + dirt * 0.45, 0.12, 0.88);
float cc = clamp(ClearCoatVal * (1.0 - 0.88 * dirt), 0.0, 1.0);
// ClearCoatRoughness ~ 0.08 with realistic subtle micro-scuff variation (slightly glossier when wet/sweaty!)
float ccr = clamp(CCRoughVal + (HelmR.g - 0.08) * 0.85 - saturate(SweatAmt) * 0.02 + dirt * 0.35, 0.04, 0.65);
float ao = clamp(VC.b, 0.25, 1.0);
return float4(baseRough, cc, ccr, ao);
""",
        {
            "HelmR": (h_r, "RGB"),
            "BaseRough": (rough_p, ""),
            "ClearCoatVal": (cc_p, ""),
            "CCRoughVal": (ccr_p, ""),
            "VC": (vc, ""),
            "MudAmt": (mud_p, ""),
            "GrassAmt": (grass_p, ""),
            "SweatAmt": (sweat_p, ""),
        },
    )

    metal_c = make_node(m, unreal.MaterialExpressionConstant, -60, -120, r=0.04)
    spec_c = make_node(m, unreal.MaterialExpressionConstant, -60, -40, r=0.58)
    r_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 80, r=True, g=False, b=False, a=False)
    cc_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 170, r=False, g=True, b=False, a=False)
    ccr_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 260, r=False, g=False, b=True, a=False)
    a_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 350, r=False, g=False, b=False, a=True)
    for ch in (r_ch, cc_ch, ccr_ch, a_ch):
        wire(pbr_pack, "", ch, "")

    mma = make_node(m, unreal.MaterialExpressionMakeMaterialAttributes, 240, -40)
    connect_mma(m, mma, {
        "BaseColor": (helm_bc, ""),
        "Metallic": (metal_c, ""),
        "Specular": (spec_c, ""),
        "Roughness": (r_ch, ""),
        "ClearCoat": (cc_ch, ""),
        "ClearCoatRoughness": (ccr_ch, ""),
        "AmbientOcclusion": (a_ch, ""),
        "Normal": (h_n, "RGB"),
    })
    return finish_material(m)


# ====================================================================================================================
# 6. M_HurlerHair (Anisotropic Directional Strand-Flow Hair, Beards, Brows & Lashes)
# ====================================================================================================================


def build_hair_master(tex: dict):
    m = load_or_create("M_HurlerHair", unreal.Material, unreal.MaterialFactoryNew)
    m.set_editor_property("used_with_skeletal_mesh", True)
    m.set_editor_property("use_material_attributes", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    MAT.delete_all_material_expressions(m)

    rest = make_rest_pos(m, -1700, -360)
    uv0 = make_node(m, unreal.MaterialExpressionTextureCoordinate, -1500, -140, coordinate_index=0)
    vc = make_node(m, unreal.MaterialExpressionVertexColor, -1420, 520)

    colour = make_node(m, unreal.MaterialExpressionVectorParameter, -1100, -760,
                       parameter_name="Color", default_value=unreal.LinearColor(0.06, 0.04, 0.025, 1.0))
    use_brow = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -560,
                         parameter_name="UseBrowFlow", default_value=0.0)
    strand_sc = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -460,
                          parameter_name="StrandScale", default_value=1.0)
    rough_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -360,
                        parameter_name="Roughness", default_value=0.44)
    aniso_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -260,
                        parameter_name="Anisotropy", default_value=0.64)
    col_sc = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -160,
                       parameter_name="ColorScale", default_value=1.0)
    mud_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 620,
                      parameter_name="MudAmount", default_value=0.0)
    grass_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 720,
                        parameter_name="GrassStainAmount", default_value=0.0)
    sweat_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 820,
                        parameter_name="SweatAmount", default_value=0.0)

    # Rest-space crown-to-tip & downward-beard strand flow UV (immune to UV0 packing rotation across all 6 archetypes!)
    # For Brows/Lashes (UseBrowFlow > 0.5), uses UV0 with swapped axes so strands flow along the brow curve.
    hair_uv = make_custom(
        m, -1160, 40, unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        """
// Scalp crown sits around UE (0, 2.5, 182.5); beard sits below z=168 on front face (y > 6).
float isBeard = smoothstep(168.5, 165.5, Rest.z) * smoothstep(5.0, 9.0, Rest.y);

// Scalp spherical azimuth (U across strands) + elevation arc from crown (V along strand growth)
float az = atan2(Rest.x, Rest.y - 4.5);
float scalpU = (0.5 + az * 0.15915494) * 3.6;
float scalpV = (183.5 - Rest.z) * 0.085;

// Beard grows downward along -Z around jaw/chin
float beardU = Rest.x * 0.16 + atan2(Rest.x, Rest.y - 4.5) * 0.55;
float beardV = (168.0 - Rest.z) * 0.14;

float2 scalpBeardUV = lerp(float2(scalpU, scalpV), float2(beardU, beardV), isBeard);
float2 browUV = float2(UV0.y * 2.2, UV0.x * 1.4);
return lerp(scalpBeardUV, browUV, saturate(UseBrow)) * max(StrandScale, 0.2);
""",
        {"Rest": (rest, ""), "UV0": (uv0, ""), "UseBrow": (use_brow, ""), "StrandScale": (strand_sc, "")},
    )

    h_bc = make_node(m, unreal.MaterialExpressionTextureSample, -860, 0,
                     texture=tex["T_HurlerHair_BC"], sampler_type=S.SAMPLERTYPE_COLOR)
    h_n = make_node(m, unreal.MaterialExpressionTextureSample, -860, 240,
                    texture=tex["T_HurlerHair_N"], sampler_type=S.SAMPLERTYPE_NORMAL)
    h_r = make_node(m, unreal.MaterialExpressionTextureSample, -860, 480,
                    texture=tex["T_HurlerHair_R"], sampler_type=S.SAMPLERTYPE_MASKS)
    for ts in (h_bc, h_n, h_r):
        wire(hair_uv, "", ts, "UVs")

    # Root-to-tip tonal variation + strand melanin richness + subtle sweat darkening
    hair_col = make_custom(
        m, -320, -280, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
// Subtle root-to-tip gradient: darker roots near hairline/nape/jaw, slightly warmer sunlit crown tips!
float tipGrad = smoothstep(161.0, 182.5, Rest.z);
float3 tipTint = lerp(float3(0.76, 0.74, 0.73), float3(1.16, 1.12, 1.06), tipGrad);
float3 baseCol = HairCol * ColorScale * tipTint;

// Multiply by directional strand BC (melanin variance & lock depth) + root AO
float3 col = baseCol * lerp(float3(1.0, 1.0, 1.0), StrandBC, 0.88);
col *= lerp(0.58, 1.0, saturate(VC.b));

// Damp athletic sweat slightly darkens hair strands
col *= (1.0 - 0.22 * saturate(SweatAmt));
col = lerp(col, float3(0.052, 0.118, 0.030), saturate(VC.g * GrassAmt * 0.30));
col = lerp(col, float3(0.042, 0.029, 0.018), saturate(VC.r * MudAmt * 0.45));
return saturate(col);
""",
        {
            "HairCol": (colour, "RGB"),
            "ColorScale": (col_sc, ""),
            "StrandBC": (h_bc, "RGB"),
            "Rest": (rest, ""),
            "VC": (vc, ""),
            "SweatAmt": (sweat_p, ""),
            "GrassAmt": (grass_p, ""),
            "MudAmt": (mud_p, ""),
        },
    )

    # Pack (Roughness, Specular, Anisotropy, AO)
    pbr_pack = make_custom(
        m, -320, 140, unreal.CustomMaterialOutputType.CMOT_FLOAT4,
        """
// Break up hair specular using strand roughness (R) + highlight shift jitter (B) -> silky anisotropic hair bands!
float shiftBreak = (StrandR.b - 0.5) * 0.16;
float rough = BaseRough + (StrandR.r - 0.46) * 0.55 + shiftBreak;
rough = lerp(rough, max(0.22, rough - 0.16), saturate(SweatAmt));
rough = clamp(rough, 0.20, 0.78);

// Realistic hair cuticle specular (IOR ~ 1.55 -> Specular ~ 0.48, modulated by strand depth!)
float spec = clamp(0.46 * (0.65 + 0.55 * StrandR.g) + 0.10 * saturate(SweatAmt), 0.15, 0.72);
float aniso = clamp(BaseAniso * (0.75 + 0.50 * StrandR.b), 0.10, 0.88);
float ao = clamp(VC.b * lerp(0.45, 1.0, StrandR.g), 0.20, 1.0);
return float4(rough, spec, aniso, ao);
""",
        {
            "StrandR": (h_r, "RGB"),
            "BaseRough": (rough_p, ""),
            "BaseAniso": (aniso_p, ""),
            "VC": (vc, ""),
            "SweatAmt": (sweat_p, ""),
        },
    )

    r_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 80, r=True, g=False, b=False, a=False)
    s_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 170, r=False, g=True, b=False, a=False)
    an_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 260, r=False, g=False, b=True, a=False)
    ao_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 350, r=False, g=False, b=False, a=True)
    for ch in (r_ch, s_ch, an_ch, ao_ch):
        wire(pbr_pack, "", ch, "")

    # Strand tangent aligned along V growth direction (0, 1, 0) in tangent space for true anisotropic highlight bands
    tang_c = make_node(m, unreal.MaterialExpressionConstant3Vector, -60, 460,
                       constant=unreal.LinearColor(0.0, 1.0, 0.0, 1.0))

    mma = make_node(m, unreal.MaterialExpressionMakeMaterialAttributes, 240, -40)
    connect_mma(m, mma, {
        "BaseColor": (hair_col, ""),
        "Roughness": (r_ch, ""),
        "Specular": (s_ch, ""),
        "Anisotropy": (an_ch, ""),
        "Tangent": (tang_c, ""),
        "AmbientOcclusion": (ao_ch, ""),
        "Normal": (h_n, "RGB"),
    })
    return finish_material(m)


# ====================================================================================================================
# 7. M_HurlerEyes (MSM_ClearCoat Wet Cornea + Exact PreSkinnedPosition Iris / Sclera / Limbal Ring / Pupil)
# ====================================================================================================================


def build_eyes_master(tex: dict):
    m = load_or_create("M_HurlerEyes", unreal.Material, unreal.MaterialFactoryNew)
    m.set_editor_property("used_with_skeletal_mesh", True)
    m.set_editor_property("use_material_attributes", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_CLEAR_COAT)
    MAT.delete_all_material_expressions(m)

    rest = make_rest_pos(m, -1650, -300)
    vc = make_node(m, unreal.MaterialExpressionVertexColor, -1380, 420)

    # Accepts Color (from TintPlayer, near-white) & optional IrisTint + standard wear/sweat params
    colour = make_node(m, unreal.MaterialExpressionVectorParameter, -1080, -640,
                       parameter_name="Color", default_value=unreal.LinearColor(0.89, 0.91, 0.87, 1.0))
    iris_tint = make_node(m, unreal.MaterialExpressionVectorParameter, -1080, -440,
                          parameter_name="IrisTint", default_value=unreal.LinearColor(1.0, 1.0, 1.0, 1.0))
    cc_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1080, -240,
                     parameter_name="ClearCoat", default_value=1.0)
    ccr_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1080, -140,
                      parameter_name="ClearCoatRoughness", default_value=0.035)

    # Exact verified eyeball projection across ALL 6 archetypes & SK_AshfieldHurler:
    # Left eye center UE (+3.09, +13.58, 170.75), Right eye (-3.09, +13.58, 170.75), radius = 1.46 cm.
    # Centered slightly at Z=170.66 to align cleanly inside the eyelid aperture!
    eye_uv = make_custom(
        m, -1140, 60, unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        """
float side = Rest.x >= 0.0 ? 1.0 : -1.0;
float3 center = float3(side * 3.09, 13.58, 170.68);
float3 rel = (Rest - center) / 1.46;
// Push back-hemisphere vertices to outer sclera corner so iris never repeats on back of sphere
float frontMask = smoothstep(-0.05, 0.25, rel.y);
float2 proj = float2(0.5 + rel.x * 0.48, 0.5 - rel.z * 0.48);
return clamp(lerp(float2(0.95, 0.50), proj, frontMask), 0.01, 0.99);
""",
        {"Rest": (rest, "")},
    )

    e_bc = make_node(m, unreal.MaterialExpressionTextureSample, -840, -60,
                     texture=tex["T_HurlerEye_BC"], sampler_type=S.SAMPLERTYPE_COLOR)
    e_n = make_node(m, unreal.MaterialExpressionTextureSample, -840, 180,
                    texture=tex["T_HurlerEye_N"], sampler_type=S.SAMPLERTYPE_NORMAL)
    e_r = make_node(m, unreal.MaterialExpressionTextureSample, -840, 420,
                    texture=tex["T_HurlerEye_R"], sampler_type=S.SAMPLERTYPE_MASKS)
    for ts in (e_bc, e_n, e_r):
        wire(eye_uv, "", ts, "UVs")

    eye_col = make_custom(
        m, -320, -240, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
// Gently balance sclera with Color while keeping rich iris colors untouched; apply optional IrisTint to iris only
float irisM = EyeR.b;
float3 scleraBalanced = EyeBC * lerp(float3(1.0, 1.0, 1.0), ScleraCol, 0.22);
float3 irisBalanced = EyeBC * IrisTint;
return saturate(lerp(scleraBalanced, irisBalanced, irisM));
""",
        {"EyeBC": (e_bc, "RGB"), "EyeR": (e_r, "RGB"), "ScleraCol": (colour, "RGB"), "IrisTint": (iris_tint, "RGB")},
    )

    eye_ao = make_custom(
        m, -320, 260, unreal.CustomMaterialOutputType.CMOT_FLOAT1,
        """
return clamp(VC.b * EyeR.g, 0.28, 1.0);
""",
        {"VC": (vc, ""), "EyeR": (e_r, "RGB")},
    )

    spec_c = make_node(m, unreal.MaterialExpressionConstant, -60, -80, r=0.68)
    mma = make_node(m, unreal.MaterialExpressionMakeMaterialAttributes, 240, -40)
    connect_mma(m, mma, {
        "BaseColor": (eye_col, ""),
        "Specular": (spec_c, ""),
        "Roughness": (e_r, "R"),
        "ClearCoat": (cc_p, ""),
        "ClearCoatRoughness": (ccr_p, ""),
        "AmbientOcclusion": (eye_ao, ""),
        "Normal": (e_n, "RGB"),
    })
    return finish_material(m)


# ====================================================================================================================
# 8. M_HurlerSurface (Upgraded Equipment: Boots, BootSole, Hurley, HurleyGrip, Cage, HurleyBand, HelmetTrim, Teeth)
# ====================================================================================================================


def build_surface_master(tex: dict):
    m = load_or_create("M_HurlerSurface", unreal.Material, unreal.MaterialFactoryNew)
    m.set_editor_property("used_with_skeletal_mesh", True)
    m.set_editor_property("use_material_attributes", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    MAT.delete_all_material_expressions(m)

    vc = make_node(m, unreal.MaterialExpressionVertexColor, -1420, 560)
    uv = make_scaled_uv(m, 1, "TileScale", 1.0, -1500, 40)

    tint = make_node(m, unreal.MaterialExpressionVectorParameter, -1100, -760,
                     parameter_name="Color", default_value=unreal.LinearColor(0.65, 0.65, 0.65, 1.0))
    d_bc = make_node(m, unreal.MaterialExpressionTextureSampleParameter2D, -860, -240,
                     parameter_name="DetailColor", texture=tex["T_HurlerLeather_BC"], sampler_type=S.SAMPLERTYPE_COLOR)
    d_n = make_node(m, unreal.MaterialExpressionTextureSampleParameter2D, -860, 20,
                    parameter_name="DetailNormal", texture=tex["T_HurlerLeather_N"], sampler_type=S.SAMPLERTYPE_NORMAL)
    d_r = make_node(m, unreal.MaterialExpressionTextureSampleParameter2D, -860, 280,
                    parameter_name="DetailRoughness", texture=tex["T_HurlerLeather_R"], sampler_type=S.SAMPLERTYPE_MASKS)
    for ts in (d_bc, d_n, d_r):
        wire(uv, "", ts, "UVs")

    det_amt = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -560,
                        parameter_name="DetailAmount", default_value=0.75)
    rough_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -460,
                        parameter_name="Roughness", default_value=0.50)
    r_con = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -360,
                      parameter_name="RoughnessContrast", default_value=0.22)
    metal_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -260,
                        parameter_name="Metallic", default_value=0.0)
    spec_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -160,
                       parameter_name="Specular", default_value=0.50)
    wear_sc = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 560,
                        parameter_name="WearMaskScale", default_value=0.80)
    mud_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 660,
                      parameter_name="MudAmount", default_value=0.0)
    grass_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 760,
                        parameter_name="GrassStainAmount", default_value=0.0)
    sweat_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 860,
                        parameter_name="SweatAmount", default_value=0.0)

    surf_bc = make_custom(
        m, -320, -280, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
float3 mod = lerp(float3(1.0, 1.0, 1.0), DetBC, saturate(DetAmt));
float3 col = Tint * mod;
// Wire VertexColor.B cavity AO subtly into albedo for lace channels, spiral grip valleys & band seams
col *= lerp(0.76, 1.0, saturate(VC.b));

float wearNoise = 0.55 + 0.90 * DetR.b;
float mudMask = saturate(VC.r * MudAmt * WearScale * 1.50 * wearNoise);
float grassMask = saturate(VC.g * GrassAmt * WearScale * 1.45 * wearNoise);
col = lerp(col, float3(0.052, 0.118, 0.030), grassMask * 0.72);
col = lerp(col, float3(0.042, 0.029, 0.018), mudMask * 0.90);
return saturate(col);
""",
        {
            "Tint": (tint, "RGB"),
            "DetBC": (d_bc, "RGB"),
            "DetR": (d_r, "RGB"),
            "DetAmt": (det_amt, ""),
            "VC": (vc, ""),
            "WearScale": (wear_sc, ""),
            "MudAmt": (mud_p, ""),
            "GrassAmt": (grass_p, ""),
        },
    )

    pbr_pack = make_custom(
        m, -320, 120, unreal.CustomMaterialOutputType.CMOT_FLOAT4,
        """
float wearNoise = 0.55 + 0.90 * DetR.b;
float mudMask = saturate(VC.r * MudAmt * WearScale * 1.50 * wearNoise);
float grassMask = saturate(VC.g * GrassAmt * WearScale * 1.45 * wearNoise);

// Real CC0 micro-roughness variation around target Roughness!
float rough = BaseRough + (DetR.r - 0.5) * RoughCon * saturate(DetAmt);
rough = lerp(rough, max(0.14, rough - 0.08), saturate(SweatAmt) * 0.45);
rough = lerp(rough, 0.72, grassMask * 0.45);
rough = lerp(rough, 0.84, mudMask * 0.85);
rough = clamp(rough, 0.10, 0.95);

// Mud & grass coat metallic surfaces, dropping metallic cleanly where dirty
float metal = clamp(BaseMetal * (1.0 - 0.90 * mudMask) * (1.0 - 0.50 * grassMask), 0.0, 1.0);
float spec = lerp(BaseSpec, 0.28, mudMask * 0.75);
float ao = clamp(VC.b * lerp(1.0, DetR.g, saturate(DetAmt) * 0.65), 0.20, 1.0);
return float4(rough, metal, spec, ao);
""",
        {
            "DetR": (d_r, "RGB"),
            "DetAmt": (det_amt, ""),
            "BaseRough": (rough_p, ""),
            "RoughCon": (r_con, ""),
            "BaseMetal": (metal_p, ""),
            "BaseSpec": (spec_p, ""),
            "VC": (vc, ""),
            "WearScale": (wear_sc, ""),
            "MudAmt": (mud_p, ""),
            "GrassAmt": (grass_p, ""),
            "SweatAmt": (sweat_p, ""),
        },
    )

    surf_n = make_custom(
        m, -320, 420, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
return normalize(lerp(float3(0.0, 0.0, 1.0), DetN, saturate(DetAmt)));
""",
        {"DetN": (d_n, "RGB"), "DetAmt": (det_amt, "")},
    )

    r_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 80, r=True, g=False, b=False, a=False)
    m_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 170, r=False, g=True, b=False, a=False)
    s_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 260, r=False, g=False, b=True, a=False)
    a_ch = make_node(m, unreal.MaterialExpressionComponentMask, -60, 350, r=False, g=False, b=False, a=True)
    for ch in (r_ch, m_ch, s_ch, a_ch):
        wire(pbr_pack, "", ch, "")

    mma = make_node(m, unreal.MaterialExpressionMakeMaterialAttributes, 240, -40)
    connect_mma(m, mma, {
        "BaseColor": (surf_bc, ""),
        "Roughness": (r_ch, ""),
        "Metallic": (m_ch, ""),
        "Specular": (s_ch, ""),
        "AmbientOcclusion": (a_ch, ""),
        "Normal": (surf_n, ""),
    })
    return finish_material(m)


# ====================================================================================================================
# 9. M_HurlerNumbers (BLEND_MASKED Inter.ttf Flush Athletic Numerals + Cloth Weave Relief + Dirt/AO)
# ====================================================================================================================


def build_numbers_master(tex: dict):
    m = load_or_create("M_HurlerNumbers", unreal.Material, unreal.MaterialFactoryNew)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    m.set_editor_property("used_with_skeletal_mesh", True)
    m.set_editor_property("use_material_attributes", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    MAT.delete_all_material_expressions(m)

    uv0 = make_node(m, unreal.MaterialExpressionTextureCoordinate, -1350, -160, coordinate_index=0)
    uv1 = make_node(m, unreal.MaterialExpressionTextureCoordinate, -1350, 260, coordinate_index=1)
    vc = make_node(m, unreal.MaterialExpressionVertexColor, -1350, 480)

    digit_a = make_node(m, unreal.MaterialExpressionScalarParameter, -1350, -40, parameter_name="DigitA", default_value=1.0)
    digit_b = make_node(m, unreal.MaterialExpressionScalarParameter, -1350, 80, parameter_name="DigitB", default_value=1.0)
    colour = make_node(m, unreal.MaterialExpressionVectorParameter, -1020, -420,
                       parameter_name="Color", default_value=unreal.LinearColor(0.88, 0.89, 0.86, 1.0))
    mud_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1020, 560, parameter_name="MudAmount", default_value=0.0)
    grass_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1020, 660, parameter_name="GrassStainAmount", default_value=0.0)
    sweat_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1020, 760, parameter_name="SweatAmount", default_value=0.0)

    # Pure-math Custom node computes (atlasU, atlasV, inBoundsMask) -> native TextureSampleParameter2D (zero raw .Sample()!)
    atlas_uv_mask = make_custom(
        m, -980, -80, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
bool twoDigits = DigitA >= 0.0;
float pick = -1.0;
float localU = 0.0;
float inBox = 1.0;
if (twoDigits)
{
    pick = UV.x < 0.5 ? DigitA : DigitB;
    localU = frac(UV.x * 2.0);
}
else
{
    inBox = (UV.x >= 0.25 && UV.x <= 0.75) ? 1.0 : 0.0;
    pick = DigitB;
    localU = saturate((UV.x - 0.25) * 2.0);
}
if (pick < 0.0)
{
    return float3(0.0, 0.0, 0.0);
}
float cell = clamp(round(pick), 0.0, 9.0);
float u = (cell + 0.02 + 0.96 * saturate(localU)) * 0.1;
float v = 0.02 + 0.96 * saturate(UV.y);
return float3(u, v, inBox);
""",
        {"UV": (uv0, ""), "DigitA": (digit_a, ""), "DigitB": (digit_b, "")},
    )

    atlas_uv = make_node(m, unreal.MaterialExpressionComponentMask, -700, -120, r=True, g=True, b=False, a=False)
    in_box = make_node(m, unreal.MaterialExpressionComponentMask, -700, 0, r=False, g=False, b=True, a=False)
    wire(atlas_uv_mask, "", atlas_uv, "")
    wire(atlas_uv_mask, "", in_box, "")

    num_sample = make_node(m, unreal.MaterialExpressionTextureSampleParameter2D, -480, -140,
                           parameter_name="NumberAtlas", texture=tex["T_HurlerNumbers_M"], sampler_type=S.SAMPLERTYPE_MASKS)
    wire(atlas_uv, "", num_sample, "UVs")

    cloth_n = make_node(m, unreal.MaterialExpressionTextureSample, -480, 220,
                        texture=tex["T_HurlerCloth_N"], sampler_type=S.SAMPLERTYPE_NORMAL)
    wire(uv1, "", cloth_n, "UVs")

    op_mask = make_custom(
        m, -180, -80, unreal.CustomMaterialOutputType.CMOT_FLOAT1,
        """
return smoothstep(0.35, 0.65, SampleR) * InBox;
""",
        {"SampleR": (num_sample, "R"), "InBox": (in_box, "")},
    )

    num_col = make_custom(
        m, -180, -320, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
float3 col = NumCol * lerp(0.82, 1.0, saturate(VC.b));
col *= (1.0 - 0.10 * saturate(SweatAmt));
float mudMask = saturate(VC.r * MudAmt * 1.35);
float grassMask = saturate(VC.g * GrassAmt * 1.30);
col = lerp(col, float3(0.052, 0.118, 0.030), grassMask * 0.68);
col = lerp(col, float3(0.044, 0.030, 0.019), mudMask * 0.85);
return saturate(col);
""",
        {"NumCol": (colour, "RGB"), "VC": (vc, ""), "MudAmt": (mud_p, ""), "GrassAmt": (grass_p, ""), "SweatAmt": (sweat_p, "")},
    )

    # Subtle fabric weave impression on heat-transfer vinyl numerals
    num_n = make_custom(
        m, -180, 220, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
return normalize(lerp(float3(0.0, 0.0, 1.0), ClothN, 0.38));
""",
        {"ClothN": (cloth_n, "RGB")},
    )

    rough_c = make_node(m, unreal.MaterialExpressionConstant, -180, 40, r=0.64)
    spec_c = make_node(m, unreal.MaterialExpressionConstant, -180, 120, r=0.32)
    ao_c = make_node(m, unreal.MaterialExpressionComponentMask, -180, 360, r=False, g=False, b=True, a=False)
    wire(vc, "", ao_c, "")

    # Flush 0.08 cm world-normal offset so numbers hug jersey folds cleanly without hovering
    wn = make_node(m, unreal.MaterialExpressionVertexNormalWS, -480, 480)
    lift = make_node(m, unreal.MaterialExpressionMultiply, -180, 480, const_b=0.08)
    wire(wn, "", lift, "A")

    mma = make_node(m, unreal.MaterialExpressionMakeMaterialAttributes, 240, -40)
    connect_mma(m, mma, {
        "BaseColor": (num_col, ""),
        "Roughness": (rough_c, ""),
        "Specular": (spec_c, ""),
        "OpacityMask": (op_mask, ""),
        "AmbientOcclusion": (ao_c, ""),
        "Normal": (num_n, ""),
        "WorldPositionOffset": (lift, ""),
    })
    return finish_material(m)


# ====================================================================================================================
# 10. REPARENT & TUNE ALL 20 MI_Hurler_* INSTANCES
# ====================================================================================================================


def configure_instance(slot_name: str, parent_mat, scalars: dict, textures: dict = None, vectors: dict = None):
    name = f"MI_Hurler_{slot_name}"
    inst = load_or_create(name, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew)
    MAT.set_material_instance_parent(inst, parent_mat)
    MAT.clear_all_material_instance_parameters(inst)
    for k, v in scalars.items():
        MAT.set_material_instance_scalar_parameter_value(inst, k, float(v))
    if textures:
        for k, t in textures.items():
            MAT.set_material_instance_texture_parameter_value(inst, k, t)
    if vectors:
        for k, col in vectors.items():
            MAT.set_material_instance_vector_parameter_value(inst, k, col)
    MAT.update_material_instance(inst)
    EDIT.save_loaded_asset(inst, only_if_is_dirty=False)
    log(f"Updated {name} -> parent {parent_mat.get_name()}")
    return inst


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.JPG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous([ROOT], True)

    raw_tex_dir = Path(os.environ["ASHFIELD_HURLER_SURFACES"])
    tex_dir = raw_tex_dir if raw_tex_dir.is_absolute() else (Path(__file__).resolve().parents[1] / raw_tex_dir)
    tex_dir = tex_dir.resolve()
    log(f"Importing 2K photoreal textures from {tex_dir}")

    # Import every 2K texture with exact color-space, compression, and wrap/clamp rules
    specs = [
        ("T_HurlerHeadAnat_BC", "color", True, False),
        ("T_HurlerHeadAnat_ARM", "mask", True, False),
        ("T_HurlerSkin_BC", "color", True, True),
        ("T_HurlerSkin_N", "normal", True, True),
        ("T_HurlerSkin_R", "mask", True, True),
        ("T_HurlerEye_BC", "color", False, False),
        ("T_HurlerEye_N", "normal", False, False),
        ("T_HurlerEye_R", "mask", False, False),
        ("T_HurlerHair_BC", "color", True, True),
        ("T_HurlerHair_N", "normal", True, True),
        ("T_HurlerHair_R", "mask", True, True),
        ("T_HurlerCloth_BC", "color", True, True),
        ("T_HurlerCloth_N", "normal", True, True),
        ("T_HurlerCloth_RA", "mask", True, True),
        ("T_HurlerHelmet_N", "normal", True, True),
        ("T_HurlerHelmet_R", "mask", True, True),
        ("T_HurlerLeather_BC", "color", True, True),
        ("T_HurlerLeather_N", "normal", True, True),
        ("T_HurlerLeather_R", "mask", True, True),
        ("T_HurlerAsh_BC", "color", True, True),
        ("T_HurlerAsh_N", "normal", True, True),
        ("T_HurlerAsh_R", "mask", True, True),
        ("T_HurlerMetal_BC", "color", True, True),
        ("T_HurlerMetal_N", "normal", True, True),
        ("T_HurlerMetal_R", "mask", True, True),
        ("T_HurlerNumbers_M", "mask", False, False),
    ]
    tex = {}
    for stem, kind, wx, wy in specs:
        tex[stem] = import_tex(tex_dir / f"{stem}.png", kind, wrap_x=wx, wrap_y=wy)

    # 1. Build USubsurfaceProfile + all 8 photoreal master materials
    sp_skin = build_subsurface_profile()
    m_skin = build_skin_master(sp_skin, tex)
    m_jersey = build_jersey_master(tex)
    m_cloth = build_cloth_master(tex)
    m_helmet = build_helmet_master(tex)
    m_hair = build_hair_master(tex)
    m_eyes = build_eyes_master(tex)
    m_surface = build_surface_master(tex)
    m_numbers = build_numbers_master(tex)

    # 2. Reparent & tune ALL 20 MI_Hurler_* MaterialInstanceConstant assets
    configure_instance("SkinHead", m_skin, {
        "IsHead": 1.0, "Roughness": 0.46, "NormalStrength": 0.62, "MicroTileScale": 2.10,
        "SubsurfaceOpacity": 0.92, "WearMaskScale": 0.18,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    })
    configure_instance("SkinBody", m_skin, {
        "IsHead": 0.0, "Roughness": 0.56, "NormalStrength": 0.46, "MicroTileScale": 1.65,
        "SubsurfaceOpacity": 0.85, "WearMaskScale": 0.85,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    })

    configure_instance("Jersey", m_jersey, {
        "Roughness": 0.84, "ClothFuzz": 0.76, "TileScale": 1.15,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    })
    configure_instance("Shorts", m_cloth, {
        "Roughness": 0.82, "ClothFuzz": 0.72, "TileScale": 1.10, "HoopAmount": 0.0,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    })
    configure_instance("Socks", m_cloth, {
        "Roughness": 0.90, "ClothFuzz": 0.92, "TileScale": 1.45, "HoopAmount": 1.0,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    })
    configure_instance("JerseyTrim", m_cloth, {
        "Roughness": 0.80, "ClothFuzz": 0.68, "TileScale": 1.35, "HoopAmount": 0.0,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    })

    configure_instance("Helmet", m_helmet, {
        "ClearCoat": 0.88, "ClearCoatRoughness": 0.08, "Roughness": 0.22, "TileScale": 0.90,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    })

    configure_instance("Hair", m_hair, {
        "UseBrowFlow": 0.0, "StrandScale": 1.0, "Roughness": 0.44, "Anisotropy": 0.64, "ColorScale": 1.0,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    })
    configure_instance("Brows", m_hair, {
        "UseBrowFlow": 1.0, "StrandScale": 1.5, "Roughness": 0.54, "Anisotropy": 0.45, "ColorScale": 0.86,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    })
    configure_instance("Lashes", m_hair, {
        "UseBrowFlow": 1.0, "StrandScale": 1.8, "Roughness": 0.46, "Anisotropy": 0.35, "ColorScale": 0.26,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    })

    configure_instance("Eyes", m_eyes, {
        "ClearCoat": 1.0, "ClearCoatRoughness": 0.035,
    })

    configure_instance("Boots", m_surface, {
        "Roughness": 0.34, "RoughnessContrast": 0.26, "Metallic": 0.0, "Specular": 0.52,
        "DetailAmount": 0.78, "TileScale": 1.0, "WearMaskScale": 1.0,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    }, textures={
        "DetailColor": tex["T_HurlerLeather_BC"],
        "DetailNormal": tex["T_HurlerLeather_N"],
        "DetailRoughness": tex["T_HurlerLeather_R"],
    })
    configure_instance("BootSole", m_surface, {
        "Roughness": 0.76, "RoughnessContrast": 0.22, "Metallic": 0.0, "Specular": 0.38,
        "DetailAmount": 0.65, "TileScale": 1.2, "WearMaskScale": 1.0,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    }, textures={
        "DetailColor": tex["T_HurlerLeather_BC"],
        "DetailNormal": tex["T_HurlerLeather_N"],
        "DetailRoughness": tex["T_HurlerLeather_R"],
    })
    configure_instance("Hurley", m_surface, {
        "Roughness": 0.42, "RoughnessContrast": 0.26, "Metallic": 0.0, "Specular": 0.48,
        "DetailAmount": 0.86, "TileScale": 0.68, "WearMaskScale": 0.85,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    }, textures={
        "DetailColor": tex["T_HurlerAsh_BC"],
        "DetailNormal": tex["T_HurlerAsh_N"],
        "DetailRoughness": tex["T_HurlerAsh_R"],
    })
    configure_instance("HurleyGrip", m_surface, {
        "Roughness": 0.78, "RoughnessContrast": 0.20, "Metallic": 0.0, "Specular": 0.34,
        "DetailAmount": 0.76, "TileScale": 1.35, "WearMaskScale": 0.45,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    }, textures={
        "DetailColor": tex["T_HurlerLeather_BC"],
        "DetailNormal": tex["T_HurlerLeather_N"],
        "DetailRoughness": tex["T_HurlerLeather_R"],
    })
    configure_instance("Cage", m_surface, {
        "Roughness": 0.32, "RoughnessContrast": 0.24, "Metallic": 0.90, "Specular": 0.62,
        "DetailAmount": 0.76, "TileScale": 1.60, "WearMaskScale": 0.12,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    }, textures={
        "DetailColor": tex["T_HurlerMetal_BC"],
        "DetailNormal": tex["T_HurlerMetal_N"],
        "DetailRoughness": tex["T_HurlerMetal_R"],
    })
    configure_instance("HurleyBand", m_surface, {
        "Roughness": 0.36, "RoughnessContrast": 0.22, "Metallic": 0.88, "Specular": 0.58,
        "DetailAmount": 0.72, "TileScale": 1.40, "WearMaskScale": 0.22,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    }, textures={
        "DetailColor": tex["T_HurlerMetal_BC"],
        "DetailNormal": tex["T_HurlerMetal_N"],
        "DetailRoughness": tex["T_HurlerMetal_R"],
    })
    configure_instance("HelmetTrim", m_surface, {
        "Roughness": 0.66, "RoughnessContrast": 0.16, "Metallic": 0.0, "Specular": 0.36,
        "DetailAmount": 0.42, "TileScale": 1.60, "WearMaskScale": 0.35,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    }, textures={
        "DetailColor": tex["T_HurlerLeather_BC"],
        "DetailNormal": tex["T_HurlerLeather_N"],
        "DetailRoughness": tex["T_HurlerLeather_R"],
    })
    configure_instance("Teeth", m_surface, {
        "Roughness": 0.18, "RoughnessContrast": 0.0, "Metallic": 0.0, "Specular": 0.58,
        "DetailAmount": 0.0, "TileScale": 1.0, "WearMaskScale": 0.0,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    })
    configure_instance("Numbers", m_numbers, {
        "DigitA": 1.0, "DigitB": 1.0,
        "MudAmount": 0.0, "GrassStainAmount": 0.0, "SweatAmount": 0.0,
    })

    if not EDIT.save_directory(ROOT, only_if_is_dirty=False):
        raise RuntimeError(f"Failed to save directory {ROOT}")

    # Strict contract audit: verify every single one of the 20 contract materials + SP_HurlerSkin + 8 masters exist
    required = [
        "SP_HurlerSkin",
        "M_HurlerSkin", "M_HurlerJersey", "M_HurlerCloth", "M_HurlerHelmet",
        "M_HurlerHair", "M_HurlerEyes", "M_HurlerSurface", "M_HurlerNumbers",
        "MI_Hurler_SkinBody", "MI_Hurler_SkinHead", "MI_Hurler_Jersey", "MI_Hurler_Shorts",
        "MI_Hurler_Socks", "MI_Hurler_Numbers", "MI_Hurler_HurleyBand", "MI_Hurler_HurleyGrip",
        "MI_Hurler_Hurley", "MI_Hurler_Cage", "MI_Hurler_HelmetTrim", "MI_Hurler_Helmet",
        "MI_Hurler_BootSole", "MI_Hurler_Boots", "MI_Hurler_JerseyTrim", "MI_Hurler_Teeth",
        "MI_Hurler_Hair", "MI_Hurler_Brows", "MI_Hurler_Lashes", "MI_Hurler_Eyes",
    ]
    missing = [a for a in required if not EDIT.does_asset_exist(f"{ROOT}/{a}")]
    if missing:
        raise RuntimeError(f"Missing required surface assets after upgrade: {missing}")

    log(f"SUCCESS: Upgraded all {len(required)} assets + {len(tex)} 2K textures in {ROOT}.")


if __name__ == "__main__":
    main()
