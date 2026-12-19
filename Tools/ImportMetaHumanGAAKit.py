"""Import MetaHuman GAA Kit, Sculpted Hurling Helmet, Upgraded Hurley, Textures, Materials, and Phase 2.4 Sockets into UE 5.8.

Run via Invoke-UnrealPython.ps1 against an isolated staging project (e.g. Saved/Fleet/W2A/S/HurlingGame.uproject):
    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\ImportMetaHumanGAAKit.py `
        -Project Saved\\Fleet\\W2A\\S\\HurlingGame.uproject `
        -Engine "C:\\Program Files\\Epic Games\\UE_5.9"

Creates / Updates:
  - /Game/Ashfield/MetaHumanKit/T_JerseyNumbers_0_99        (2048x2048 10x10 0-99 white athletic numeral atlas)
  - /Game/Ashfield/MetaHumanKit/T_HurleyDetail_N            (2048x2048 tangent-space ash/grip-wrap/bas-band normal map)
  - /Game/Ashfield/MetaHumanKit/M_HurlerGAAKit              (MSM_Cloth master + 7 MI_GAAKit_* slot instances)
  - /Game/Ashfield/MetaHumanKit/M_HurlingHelmet_MH          (MSM_ClearCoat master + 3 MI_Helmet_* slot instances)
  - /Game/Ashfield/MetaHumanKit/MI_Hurley_{Ash,Tape,Band}   (upgraded hurley surface instances using T_HurleyDetail_N)
  - /Game/Ashfield/MetaHumanKit/SK_HurlerGAAKit             (bound to existing metahuman_base_skel, 4 LODs)
  - /Game/Ashfield/MetaHumanKit/SK_HurlerBodySkin           (exposed forearms/hands + knees/calves, metahuman_base_skel, 4 LODs)
  - /Game/Ashfield/MetaHumanKit/SM_HurlingHelmet_MH         (LOD0 <= 8k tris, LOD2 <= 1.5k tris)
  - /Game/Ashfield/Hurler/SM_AshfieldHurley                 (upgraded geometry + Ash/Tape/HurleyBand + Bas & GripL sockets)
  - /Game/MetaHumans/Common/Female/Medium/NormalWeight/Body/metahuman_base_skel (sockets: BallCarry_L, HurleyGrip_R, HelmetMount)
  - /Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Meshes/SK_UEFN_Mannequin    (sockets: BallCarry_L, HurleyGrip_R, HelmetMount)

Writes verified report JSON to Saved/Fleet/W2A/report.json (or W2A_REPORT_PATH env override).
"""

import json
import os
import subprocess
from pathlib import Path

import unreal

REPO = Path(__file__).resolve().parent.parent
EXPORTS_DIR = Path(os.environ.get("W2A_EXPORTS_DIR", str(REPO / "Saved" / "Fleet" / "W2A" / "Exports"))).resolve()
TEXTURES_DIR = Path(os.environ.get("W2A_TEXTURES_DIR", str(REPO / "Saved" / "Fleet" / "W2A" / "Textures"))).resolve()
REPORT_PATH = Path(os.environ.get("W2A_REPORT_PATH", str(REPO / "Saved" / "Fleet" / "W2A" / "report.json"))).resolve()

KIT_DEST = "/Game/Ashfield/MetaHumanKit"
HURLEY_DEST = "/Game/Ashfield/Hurler"
SURFACES_DIR = "/Game/Ashfield/Hurler/Surfaces"

MH_SKEL_PATH = "/Game/MetaHumans/Common/Female/Medium/NormalWeight/Body/metahuman_base_skel"
MH_BODY_PATH = "/Game/MetaHumans/Kellan/Male/Medium/NormalWeight/Body/m_med_nrw_body"
MH_PHYS_PATH = "/Game/MetaHumans/Common/Male/Medium/NormalWeight/Body/m_med_nrw_body_Physics"
MH_BODY_MAT_PATH = "/Game/MetaHumans/Kellan/Body/Materials/MI_BodySynthesized_Simplified"

UEFN_SKEL_PATH = "/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Meshes/SK_UEFN_Mannequin"
UEFN_MESH_PATH = "/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin"

KIT_SLOTS = ("Jersey", "JerseyTrim", "JerseyNumber", "Shorts", "Socks", "SocksHoop", "Boots")
HELMET_SLOTS = ("HelmetShell", "HelmetTrim", "FaceguardSteel")
HURLEY_SLOTS = ("Ash", "Tape", "HurleyBand")

ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary
MAT = unreal.MaterialEditingLibrary
S = unreal.MaterialSamplerType
MP = unreal.MaterialProperty
TA = unreal.TextureAddress


def log(msg: str):
    unreal.log(f"[ImportMHGAAKit] {msg}")


def disable_interchange():
    for cvar in (
        "Interchange.FeatureFlags.Import.FBX 0",
        "Interchange.FeatureFlags.Import.PNG 0",
        "Interchange.FeatureFlags.Import.JPG 0",
        "Interchange.FeatureFlags.Import.HDR 0",
        "Interchange.FeatureFlags.Import.SyncToBrowser 0",
    ):
        unreal.SystemLibrary.execute_console_command(None, cvar)


def load_required(path: str, cls):
    asset = EDIT.load_asset(path)
    if not isinstance(asset, cls):
        raise RuntimeError(f"Required asset missing or wrong class at {path} (expected {cls.__name__})")
    return asset


def load_or_create(dest: str, name: str, cls, factory):
    path = f"{dest}/{name}"
    existing = EDIT.load_asset(path) if EDIT.does_asset_exist(path) else None
    if isinstance(existing, cls):
        return existing
    asset = ASSETS.create_asset(name, dest, cls, factory())
    if not isinstance(asset, cls):
        raise RuntimeError(f"Failed to create {cls.__name__} at {path}")
    return asset


def make_node(mat, cls, x, y, **props):
    expr = MAT.create_material_expression(mat, cls, x, y)
    for k, v in props.items():
        expr.set_editor_property(k, v)
    return expr


def wire(src, src_pin, dst, dst_pin):
    if not MAT.connect_material_expressions(src, src_pin, dst, dst_pin):
        raise RuntimeError(f"Cannot connect {src.get_name()}.{src_pin} -> {dst.get_name()}.{dst_pin}")


def make_custom(mat, x, y, out_type, code, sources: dict):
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
    for dst_pin, (src, src_pin) in connections.items():
        wire(src, src_pin, mma, dst_pin)
    if not MAT.connect_material_property(mma, "", MP.MP_MATERIAL_ATTRIBUTES):
        raise RuntimeError(f"Cannot connect MakeMaterialAttributes on {mat.get_name()}")


# ====================================================================================================================
# 1. IMPORT TEXTURES (T_JerseyNumbers_0_99 & T_HurleyDetail_N)
# ====================================================================================================================


def import_texture_2d(png_path: Path, dest: str, asset_name: str, kind: str):
    if not png_path.exists():
        raise RuntimeError(f"Missing texture file: {png_path}")
    task = unreal.AssetImportTask()
    task.filename = str(png_path.resolve())
    task.destination_path = dest
    task.destination_name = asset_name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False
    ASSETS.import_asset_tasks([task])

    tex = EDIT.load_asset(f"{dest}/{asset_name}")
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError(f"Failed to import Texture2D {dest}/{asset_name}")

    if kind == "normal":
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        tex.set_editor_property("flip_green_channel", False)  # Generated directly in UE DirectX +G down convention
        tex.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER_NORMAL_MAP)
        tex.set_editor_property("address_x", TA.TA_WRAP)
        tex.set_editor_property("address_y", TA.TA_CLAMP)
    elif kind == "atlas_mask":
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
        tex.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER)
        tex.set_editor_property("address_x", TA.TA_CLAMP)
        tex.set_editor_property("address_y", TA.TA_CLAMP)
        tex.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_SHARPEN5)
    else:
        tex.set_editor_property("srgb", True)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
        tex.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER)
        tex.set_editor_property("address_x", TA.TA_WRAP)
        tex.set_editor_property("address_y", TA.TA_WRAP)

    EDIT.save_loaded_asset(tex, only_if_is_dirty=False)
    log(f"Imported texture {dest}/{asset_name} ({tex.blueprint_get_size_x()}x{tex.blueprint_get_size_y()}, kind={kind})")
    return tex


# ====================================================================================================================
# 2. MASTER MATERIAL: M_HurlerGAAKit (MSM_Cloth) + 7 SLOT INSTANCES
# ====================================================================================================================


def build_gaa_kit_materials(t_numbers: unreal.Texture2D):
    t_cloth_bc = load_required(f"{SURFACES_DIR}/T_HurlerCloth_BC", unreal.Texture2D)
    t_cloth_n = load_required(f"{SURFACES_DIR}/T_HurlerCloth_N", unreal.Texture2D)
    t_cloth_ra = load_required(f"{SURFACES_DIR}/T_HurlerCloth_RA", unreal.Texture2D)
    t_leather_bc = load_required(f"{SURFACES_DIR}/T_HurlerLeather_BC", unreal.Texture2D)
    t_leather_n = load_required(f"{SURFACES_DIR}/T_HurlerLeather_N", unreal.Texture2D)
    t_leather_r = load_required(f"{SURFACES_DIR}/T_HurlerLeather_R", unreal.Texture2D)
    t_white = load_required("/Game/MetaHumans/Common/Textures/T_Default_BaseColor_White", unreal.Texture2D)

    m = load_or_create(KIT_DEST, "M_HurlerGAAKit", unreal.Material, unreal.MaterialFactoryNew)
    m.set_editor_property("used_with_skeletal_mesh", True)
    m.set_editor_property("used_with_static_mesh", False)
    m.set_editor_property("use_material_attributes", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_CLOTH)
    MAT.delete_all_material_expressions(m)

    # Rest position (for stitched Ashfield shield crest on Jersey front left chest)
    pre_pos = make_node(m, unreal.MaterialExpressionPreSkinnedPosition, -1780, -480)
    rest = make_node(m, unreal.MaterialExpressionVertexInterpolator, -1520, -480)
    wire(pre_pos, "", rest, "")

    uv0 = make_node(m, unreal.MaterialExpressionTextureCoordinate, -1600, -140, coordinate_index=0)
    uv1 = make_node(m, unreal.MaterialExpressionTextureCoordinate, -1600, 140, coordinate_index=1)
    vc = make_node(m, unreal.MaterialExpressionVertexColor, -1480, 620)

    # Required Master Parameters + C++ UHurlMetaHumanRigComponent parameters
    primary_p = make_node(m, unreal.MaterialExpressionVectorParameter, -1200, -960,
                          parameter_name="PrimaryColor", default_value=unreal.LinearColor(0.018, 0.145, 0.215, 1.0))
    secondary_p = make_node(m, unreal.MaterialExpressionVectorParameter, -1200, -780,
                            parameter_name="SecondaryColor", default_value=unreal.LinearColor(0.86, 0.44, 0.04, 1.0))
    hoop_p = make_node(m, unreal.MaterialExpressionVectorParameter, -1200, -600,
                       parameter_name="HoopColor", default_value=unreal.LinearColor(0.86, 0.44, 0.04, 1.0))
    fuzz_p = make_node(m, unreal.MaterialExpressionVectorParameter, -1200, -420,
                       parameter_name="FuzzColor", default_value=unreal.LinearColor(0.86, 0.88, 0.86, 1.0))
    shorts_p = make_node(m, unreal.MaterialExpressionVectorParameter, -1200, -240,
                         parameter_name="ShortsColor", default_value=unreal.LinearColor(0.84, 0.86, 0.82, 1.0))
    socks_p = make_node(m, unreal.MaterialExpressionVectorParameter, -1200, -60,
                        parameter_name="SocksColor", default_value=unreal.LinearColor(0.018, 0.145, 0.215, 1.0))
    color_p = make_node(m, unreal.MaterialExpressionVectorParameter, -1200, 120,
                        parameter_name="Color", default_value=unreal.LinearColor(0.03, 0.035, 0.045, 1.0))

    # Scalars
    slot_mode = make_node(m, unreal.MaterialExpressionScalarParameter, -1200, 320,
                          parameter_name="SlotMode", default_value=0.0)
    num_idx = make_node(m, unreal.MaterialExpressionScalarParameter, -1200, 410,
                        parameter_name="NumberIndex", default_value=11.0)
    shirt_num = make_node(m, unreal.MaterialExpressionScalarParameter, -1200, 500,
                          parameter_name="ShirtNumber", default_value=-1.0)
    rough_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1200, 590,
                        parameter_name="Roughness", default_value=0.82)
    cloth_fuzz_amt = make_node(m, unreal.MaterialExpressionScalarParameter, -1200, 680,
                               parameter_name="ClothFuzz", default_value=0.74)
    tile_sc = make_node(m, unreal.MaterialExpressionScalarParameter, -1440, 260,
                        parameter_name="TileScale", default_value=1.0)
    mud_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1200, 770,
                      parameter_name="MudAmount", default_value=0.0)
    grass_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1200, 860,
                        parameter_name="GrassStainAmount", default_value=0.0)
    sweat_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1200, 950,
                        parameter_name="SweatAmount", default_value=0.0)

    # Scaled tiling UV1
    uv_tile = make_node(m, unreal.MaterialExpressionMultiply, -1260, 220)
    wire(uv1, "", uv_tile, "A")
    wire(tile_sc, "", uv_tile, "B")

    # Compute 10x10 0-99 atlas UV purely with math -> native TextureSampleParameter2D (zero raw HLSL .Sample() -> HWRT safe!)
    num_uv = make_custom(
        m, -980, -140, unreal.CustomMaterialOutputType.CMOT_FLOAT2,
        """
float idx = clamp(round(ShirtNum >= 0.0 ? ShirtNum : NumIdx), 0.0, 99.0);
float col = fmod(idx, 10.0);
float row = floor(idx / 10.0);
float u = (col + 0.02 + 0.96 * saturate(UV0.x)) * 0.1;
float v = (row + 0.02 + 0.96 * saturate(UV0.y)) * 0.1;
return float2(u, v);
""",
        {"UV0": (uv0, ""), "NumIdx": (num_idx, ""), "ShirtNum": (shirt_num, "")},
    )

    num_tex = make_node(m, unreal.MaterialExpressionTextureSampleParameter2D, -720, -180,
                        parameter_name="NumberAtlas", texture=t_numbers, sampler_type=S.SAMPLERTYPE_MASKS)
    wire(num_uv, "", num_tex, "UVs")

    sponsor_tex = make_node(m, unreal.MaterialExpressionTextureSampleParameter2D, -720, -440,
                            parameter_name="SponsorTexture", texture=t_white, sampler_type=S.SAMPLERTYPE_COLOR)
    wire(uv0, "", sponsor_tex, "UVs")

    c_bc = make_node(m, unreal.MaterialExpressionTextureSampleParameter2D, -720, 80,
                     parameter_name="DetailBC", texture=t_cloth_bc, sampler_type=S.SAMPLERTYPE_COLOR)
    c_n = make_node(m, unreal.MaterialExpressionTextureSampleParameter2D, -720, 320,
                    parameter_name="DetailN", texture=t_cloth_n, sampler_type=S.SAMPLERTYPE_NORMAL)
    c_ra = make_node(m, unreal.MaterialExpressionTextureSampleParameter2D, -720, 560,
                     parameter_name="DetailRA", texture=t_cloth_ra, sampler_type=S.SAMPLERTYPE_MASKS)
    for ts in (c_bc, c_n, c_ra):
        wire(uv_tile, "", ts, "UVs")

    # Unified BaseColor: selects slot palette (0=Jersey, 1=JerseyTrim, 2=JerseyNumber, 3=Shorts, 4=Socks, 5=SocksHoop, 6=Boots),
    # paints Ashfield shield crest on front left chest of MetaHuman jersey, blends crisp 0-99 back numeral, and applies AO/wear/sweat!
    kit_bc = make_custom(
        m, -260, -320, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
float mMode = round(SlotMode);
float3 baseTint = PrimaryCol;
if (mMode == 1.0) baseTint = SecondaryCol;
else if (mMode == 2.0) baseTint = PrimaryCol;
else if (mMode == 3.0) baseTint = ShortsCol;
else if (mMode == 4.0) baseTint = SocksCol;
else if (mMode == 5.0) baseTint = HoopCol;
else if (mMode == 6.0) baseTint = BootCol;

float weaveAmt = (mMode == 6.0) ? 0.65 : 0.52;
float3 col = baseTint * lerp(float3(1.0, 1.0, 1.0), DetBC, weaveAmt);

// Stitched fictional Ashfield crest on front left chest of Jersey (SlotMode == 0; MetaHuman UE rest space: +X left, +Y front, Z~125)
if (mMode < 0.5)
{
    float2 p = (Rest.xz - float2(7.6, 125.5)) / float2(3.6, 4.4);
    float d = max(abs(p.x) - (p.y > 0.0 ? 1.0 : 0.48 + 0.52 * saturate(p.y + 1.0)), abs(p.y) - 1.0);
    float aa = 0.032;
    float front = smoothstep(5.5, 9.5, Rest.y);
    float edge = (1.0 - smoothstep(-aa, aa, d)) * front;
    float inset = 1.0 - smoothstep(-0.18 - aa, -0.18 + aa, d);
    float2 v = abs(p);
    float sticks = (1.0 - smoothstep(0.055, 0.11 + aa, abs(v.x - v.y * 0.72))) * (1.0 - smoothstep(0.56, 0.72, v.y));
    float2 tip = abs(float2(v.x - 0.42, p.y - 0.52));
    float blades = (1.0 - smoothstep(0.10, 0.15 + aa, tip.x)) * (1.0 - smoothstep(0.08, 0.13 + aa, tip.y));
    float3 badge = lerp(SecondaryCol, lerp(float3(0.02, 0.04, 0.045), float3(0.84, 0.78, 0.60), max(sticks, blades)), inset);
    col = lerp(col, badge, edge);
}

// Crisp white 0-99 athletic numeral on JerseyNumber back quad (SlotMode == 2)
if (mMode > 1.5 && mMode < 2.5)
{
    float numMask = smoothstep(0.32, 0.68, NumSample);
    float3 vinylWhite = float3(0.92, 0.93, 0.91) * lerp(1.0, DetBC.r, 0.18);
    col = lerp(col, vinylWhite, numMask);
}

// Cavity AO from VertexColor.B
col *= lerp(0.74, 1.0, saturate(VC.b));

// Sweat darkening on chest/back/socks
float sweatMask = saturate(SweatAmt) * ((mMode <= 2.5) ? (0.55 + 0.45 * DetRA.b) : 0.35);
col *= (1.0 - 0.24 * sweatMask);

// Dynamic match mud splatter (VC.R) and turf chlorophyll stain (VC.G)
float wearNoise = 0.58 + 0.84 * DetRA.b;
float mudMask = saturate(VC.r * MudAmt * 1.45 * wearNoise);
float grassMask = saturate(VC.g * GrassAmt * 1.38 * wearNoise);
col = lerp(col, float3(0.052, 0.118, 0.030), grassMask * 0.72);
col = lerp(col, float3(0.042, 0.029, 0.018), mudMask * 0.88);
return saturate(col);
""",
        {
            "SlotMode": (slot_mode, ""),
            "PrimaryCol": (primary_p, "RGB"),
            "SecondaryCol": (secondary_p, "RGB"),
            "HoopCol": (hoop_p, "RGB"),
            "ShortsCol": (shorts_p, "RGB"),
            "SocksCol": (socks_p, "RGB"),
            "BootCol": (color_p, "RGB"),
            "DetBC": (c_bc, "RGB"),
            "DetRA": (c_ra, "RGB"),
            "NumSample": (num_tex, "R"),
            "Rest": (rest, ""),
            "VC": (vc, ""),
            "MudAmt": (mud_p, ""),
            "GrassAmt": (grass_p, ""),
            "SweatAmt": (sweat_p, ""),
        },
    )

    # Grazing microfiber fuzz color (uses explicit FuzzColor parameter blended with garment albedo!)
    fuzz_out = make_custom(
        m, -260, 0, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
return saturate(lerp(BaseCol * 1.35 + float3(0.03, 0.03, 0.03), FuzzCol, 0.35));
""",
        {"BaseCol": (kit_bc, ""), "FuzzCol": (fuzz_p, "RGB")},
    )

    # Pack (Roughness, Specular, ClothAmount, AO)
    pbr_pack = make_custom(
        m, -260, 260, unreal.CustomMaterialOutputType.CMOT_FLOAT4,
        """
float mMode = round(SlotMode);
float wearNoise = 0.58 + 0.84 * DetRA.b;
float mudMask = saturate(VC.r * MudAmt * 1.45 * wearNoise);
float sweatEff = saturate(SweatAmt) * ((mMode <= 2.5) ? 0.75 : 0.40);
float isNum = (mMode > 1.5 && mMode < 2.5) ? smoothstep(0.32, 0.68, NumSample) : 0.0;

float rough = BaseRough + (DetRA.r - 0.5) * 0.18;
rough = lerp(rough, 0.56, isNum * 0.65);
rough = lerp(rough, max(0.36, rough - 0.18), sweatEff);
rough = lerp(rough, 0.86, mudMask * 0.82);
rough = clamp(rough, 0.24, 0.96);

float spec = (mMode == 6.0) ? 0.44 : lerp(0.22, 0.34, isNum);
float clothAmt = clamp(ClothFuzz * (1.0 - 0.65 * isNum) * (1.0 - 0.85 * mudMask) * (1.0 - 0.35 * sweatEff), 0.0, 1.0);
float ao = clamp(VC.b * lerp(0.58, 1.0, DetRA.g), 0.22, 1.0);
return float4(rough, spec, clothAmt, ao);
""",
        {
            "SlotMode": (slot_mode, ""),
            "DetRA": (c_ra, "RGB"),
            "BaseRough": (rough_p, ""),
            "ClothFuzz": (cloth_fuzz_amt, ""),
            "NumSample": (num_tex, "R"),
            "VC": (vc, ""),
            "MudAmt": (mud_p, ""),
            "SweatAmt": (sweat_p, ""),
        },
    )

    r_ch = make_node(m, unreal.MaterialExpressionComponentMask, 20, 140, r=True, g=False, b=False, a=False)
    s_ch = make_node(m, unreal.MaterialExpressionComponentMask, 20, 230, r=False, g=True, b=False, a=False)
    c_ch = make_node(m, unreal.MaterialExpressionComponentMask, 20, 320, r=False, g=False, b=True, a=False)
    a_ch = make_node(m, unreal.MaterialExpressionComponentMask, 20, 410, r=False, g=False, b=False, a=True)
    for ch in (r_ch, s_ch, c_ch, a_ch):
        wire(pbr_pack, "", ch, "")

    mma = make_node(m, unreal.MaterialExpressionMakeMaterialAttributes, 300, -40)
    connect_mma(m, mma, {
        "BaseColor": (kit_bc, ""),
        "Roughness": (r_ch, ""),
        "Specular": (s_ch, ""),
        "SubsurfaceColor": (fuzz_out, ""),
        "ClearCoat": (c_ch, ""),  # CustomData0 == Cloth Amount in MSM_Cloth!
        "AmbientOcclusion": (a_ch, ""),
        "Normal": (c_n, "RGB"),
    })
    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)
    log("Compiled & saved M_HurlerGAAKit (MSM_Cloth)")

    # Build all 7 slot MaterialInstanceConstants
    slot_specs = {
        "Jersey":       (0.0, 0.82, 0.74, 1.15, None),
        "JerseyTrim":   (1.0, 0.78, 0.72, 1.15, None),
        "JerseyNumber": (2.0, 0.78, 0.64, 1.15, None),
        "Shorts":       (3.0, 0.82, 0.74, 1.15, None),
        "Socks":        (4.0, 0.86, 0.80, 1.35, None),
        "SocksHoop":    (5.0, 0.84, 0.78, 1.35, None),
        "Boots":        (6.0, 0.40, 0.04, 1.25, {"DetailBC": t_leather_bc, "DetailN": t_leather_n, "DetailRA": t_leather_r}),
    }
    mics = {}
    for slot, (mode, rough, fuzz, tile, tex_ov) in slot_specs.items():
        inst_name = f"MI_GAAKit_{slot}"
        inst = load_or_create(KIT_DEST, inst_name, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew)
        MAT.set_material_instance_parent(inst, m)
        MAT.clear_all_material_instance_parameters(inst)
        MAT.set_material_instance_scalar_parameter_value(inst, "SlotMode", mode)
        MAT.set_material_instance_scalar_parameter_value(inst, "Roughness", rough)
        MAT.set_material_instance_scalar_parameter_value(inst, "ClothFuzz", fuzz)
        MAT.set_material_instance_scalar_parameter_value(inst, "TileScale", tile)
        if tex_ov:
            for k, t in tex_ov.items():
                MAT.set_material_instance_texture_parameter_value(inst, k, t)
        MAT.update_material_instance(inst)
        EDIT.save_loaded_asset(inst, only_if_is_dirty=False)
        mics[slot] = inst
    log(f"Created 7 GAA kit slot MICs: {list(mics.keys())}")
    return m, mics


# ====================================================================================================================
# 3. MASTER MATERIAL: M_HurlingHelmet_MH (MSM_ClearCoat) + 3 SLOT INSTANCES
# ====================================================================================================================


def build_helmet_materials():
    t_helm_n = load_required(f"{SURFACES_DIR}/T_HurlerHelmet_N", unreal.Texture2D)
    t_helm_r = load_required(f"{SURFACES_DIR}/T_HurlerHelmet_R", unreal.Texture2D)
    t_metal_n = load_required(f"{SURFACES_DIR}/T_HurlerMetal_N", unreal.Texture2D)
    t_metal_r = load_required(f"{SURFACES_DIR}/T_HurlerMetal_R", unreal.Texture2D)

    m = load_or_create(KIT_DEST, "M_HurlingHelmet_MH", unreal.Material, unreal.MaterialFactoryNew)
    m.set_editor_property("used_with_skeletal_mesh", True)
    m.set_editor_property("use_material_attributes", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_CLEAR_COAT)
    MAT.delete_all_material_expressions(m)

    uv1 = make_node(m, unreal.MaterialExpressionTextureCoordinate, -1480, 120, coordinate_index=1)
    vc = make_node(m, unreal.MaterialExpressionVertexColor, -1380, 520)

    color_p = make_node(m, unreal.MaterialExpressionVectorParameter, -1100, -680,
                        parameter_name="Color", default_value=unreal.LinearColor(0.06, 0.22, 0.55, 1.0))
    primary_p = make_node(m, unreal.MaterialExpressionVectorParameter, -1100, -500,
                          parameter_name="PrimaryColor", default_value=unreal.LinearColor(0.06, 0.22, 0.55, 1.0))
    cc_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -320,
                     parameter_name="ClearCoat", default_value=0.90)
    ccr_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -230,
                      parameter_name="ClearCoatRoughness", default_value=0.07)
    metal_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -140,
                        parameter_name="Metallic", default_value=0.04)
    rough_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, -50,
                        parameter_name="Roughness", default_value=0.18)
    mud_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 560,
                      parameter_name="MudAmount", default_value=0.0)
    sweat_p = make_node(m, unreal.MaterialExpressionScalarParameter, -1100, 650,
                        parameter_name="SweatAmount", default_value=0.0)

    d_n = make_node(m, unreal.MaterialExpressionTextureSampleParameter2D, -860, 80,
                    parameter_name="DetailNormal", texture=t_helm_n, sampler_type=S.SAMPLERTYPE_NORMAL)
    d_r = make_node(m, unreal.MaterialExpressionTextureSampleParameter2D, -860, 320,
                    parameter_name="DetailMask", texture=t_helm_r, sampler_type=S.SAMPLERTYPE_MASKS)
    wire(uv1, "", d_n, "UVs")
    wire(uv1, "", d_r, "UVs")

    helm_bc = make_custom(
        m, -320, -280, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        """
float3 col = SlotCol;
// Subtle clash scuff whitening on polycarbonate shell; clean brushed steel on metallic faceguard
float scuff = (1.0 - saturate(BaseMetal)) * DetR.b * 0.20;
col = lerp(col, col * 0.82 + float3(0.14, 0.14, 0.14), scuff);
col *= lerp(0.78, 1.0, saturate(VC.b));
float mudMask = saturate(VC.r * MudAmt * 1.35);
col = lerp(col, float3(0.045, 0.032, 0.020), mudMask * 0.85);
return saturate(col);
""",
        {
            "SlotCol": (color_p, "RGB"),
            "BaseMetal": (metal_p, ""),
            "DetR": (d_r, "RGB"),
            "VC": (vc, ""),
            "MudAmt": (mud_p, ""),
        },
    )

    pbr_pack = make_custom(
        m, -320, 120, unreal.CustomMaterialOutputType.CMOT_FLOAT4,
        """
float mudMask = saturate(VC.r * MudAmt * 1.35);
float rough = clamp(BaseRough + (DetR.r - 0.35) * 0.30 + mudMask * 0.45, 0.10, 0.90);
float metal = clamp(BaseMetal * (1.0 - 0.85 * mudMask), 0.0, 1.0);
float cc = clamp(CCVal * (1.0 - 0.88 * mudMask), 0.0, 1.0);
float ccr = clamp(CCRVal + (DetR.g - 0.08) * 0.55 - saturate(SweatAmt) * 0.02 + mudMask * 0.35, 0.04, 0.65);
return float4(rough, metal, cc, ccr);
""",
        {
            "DetR": (d_r, "RGB"),
            "BaseRough": (rough_p, ""),
            "BaseMetal": (metal_p, ""),
            "CCVal": (cc_p, ""),
            "CCRVal": (ccr_p, ""),
            "VC": (vc, ""),
            "MudAmt": (mud_p, ""),
            "SweatAmt": (sweat_p, ""),
        },
    )

    spec_c = make_node(m, unreal.MaterialExpressionConstant, -40, -60, r=0.58)
    r_ch = make_node(m, unreal.MaterialExpressionComponentMask, -40, 60, r=True, g=False, b=False, a=False)
    m_ch = make_node(m, unreal.MaterialExpressionComponentMask, -40, 150, r=False, g=True, b=False, a=False)
    cc_ch = make_node(m, unreal.MaterialExpressionComponentMask, -40, 240, r=False, g=False, b=True, a=False)
    ccr_ch = make_node(m, unreal.MaterialExpressionComponentMask, -40, 330, r=False, g=False, b=False, a=True)
    ao_ch = make_node(m, unreal.MaterialExpressionComponentMask, -40, 420, r=False, g=False, b=True, a=False)
    for ch in (r_ch, m_ch, cc_ch, ccr_ch):
        wire(pbr_pack, "", ch, "")
    wire(vc, "", ao_ch, "")

    mma = make_node(m, unreal.MaterialExpressionMakeMaterialAttributes, 260, -40)
    connect_mma(m, mma, {
        "BaseColor": (helm_bc, ""),
        "Roughness": (r_ch, ""),
        "Metallic": (m_ch, ""),
        "Specular": (spec_c, ""),
        "ClearCoat": (cc_ch, ""),
        "ClearCoatRoughness": (ccr_ch, ""),
        "AmbientOcclusion": (ao_ch, ""),
        "Normal": (d_n, "RGB"),
    })
    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)
    log("Compiled & saved M_HurlingHelmet_MH (MSM_ClearCoat)")

    specs = {
        "HelmetShell":    ("MI_Helmet_Shell",     unreal.LinearColor(0.06, 0.22, 0.55, 1.0), 0.90, 0.07, 0.04, 0.18, t_helm_n,  t_helm_r),
        "HelmetTrim":     ("MI_Helmet_Trim",      unreal.LinearColor(0.03, 0.035, 0.045, 1.0), 0.06, 0.35, 0.02, 0.56, t_helm_n,  t_helm_r),
        "FaceguardSteel": ("MI_Helmet_Faceguard", unreal.LinearColor(0.60, 0.64, 0.68, 1.0), 0.00, 0.20, 0.90, 0.28, t_metal_n, t_metal_r),
    }
    mics = {}
    for slot, (iname, col, cc, ccr, met, rgh, tn, tr) in specs.items():
        inst = load_or_create(KIT_DEST, iname, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew)
        MAT.set_material_instance_parent(inst, m)
        MAT.clear_all_material_instance_parameters(inst)
        MAT.set_material_instance_vector_parameter_value(inst, "Color", col)
        MAT.set_material_instance_vector_parameter_value(inst, "PrimaryColor", col)
        MAT.set_material_instance_scalar_parameter_value(inst, "ClearCoat", cc)
        MAT.set_material_instance_scalar_parameter_value(inst, "ClearCoatRoughness", ccr)
        MAT.set_material_instance_scalar_parameter_value(inst, "Metallic", met)
        MAT.set_material_instance_scalar_parameter_value(inst, "Roughness", rgh)
        MAT.set_material_instance_texture_parameter_value(inst, "DetailNormal", tn)
        MAT.set_material_instance_texture_parameter_value(inst, "DetailMask", tr)
        MAT.update_material_instance(inst)
        EDIT.save_loaded_asset(inst, only_if_is_dirty=False)
        mics[slot] = inst
    log(f"Created 3 helmet slot MICs: {list(mics.keys())}")
    return m, mics


def build_hurley_materials(t_hurley_n: unreal.Texture2D):
    """Create upgraded hurley MaterialInstances using T_HurleyDetail_N (ash grain, grip-wrap ridges, steel bas band)."""
    m_surf = load_required(f"{SURFACES_DIR}/M_HurlerSurface", unreal.Material)
    t_ash_bc = load_required(f"{SURFACES_DIR}/T_HurlerAsh_BC", unreal.Texture2D)
    t_ash_r = load_required(f"{SURFACES_DIR}/T_HurlerAsh_R", unreal.Texture2D)
    t_leather_bc = load_required(f"{SURFACES_DIR}/T_HurlerLeather_BC", unreal.Texture2D)
    t_leather_r = load_required(f"{SURFACES_DIR}/T_HurlerLeather_R", unreal.Texture2D)
    t_metal_bc = load_required(f"{SURFACES_DIR}/T_HurlerMetal_BC", unreal.Texture2D)
    t_metal_r = load_required(f"{SURFACES_DIR}/T_HurlerMetal_R", unreal.Texture2D)

    specs = {
        "Ash":        ("MI_Hurley_Ash",  unreal.LinearColor(0.68, 0.50, 0.28, 1.0), 0.48, 0.00, 0.44, 0.85, t_ash_bc,     t_ash_r),
        "Tape":       ("MI_Hurley_Tape", unreal.LinearColor(0.05, 0.055, 0.065, 1.0), 0.68, 0.00, 0.34, 0.92, t_leather_bc, t_leather_r),
        "HurleyBand": ("MI_Hurley_Band", unreal.LinearColor(0.64, 0.68, 0.72, 1.0), 0.30, 0.88, 0.62, 0.85, t_metal_bc,   t_metal_r),
    }
    mics = {}
    for slot, (iname, col, rough, met, spec, det_amt, tbc, tr) in specs.items():
        inst = load_or_create(KIT_DEST, iname, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew)
        MAT.set_material_instance_parent(inst, m_surf)
        MAT.clear_all_material_instance_parameters(inst)
        MAT.set_material_instance_vector_parameter_value(inst, "Color", col)
        MAT.set_material_instance_scalar_parameter_value(inst, "Roughness", rough)
        MAT.set_material_instance_scalar_parameter_value(inst, "Metallic", met)
        MAT.set_material_instance_scalar_parameter_value(inst, "Specular", spec)
        MAT.set_material_instance_scalar_parameter_value(inst, "DetailAmount", det_amt)
        MAT.set_material_instance_scalar_parameter_value(inst, "TileScale", 1.0)
        MAT.set_material_instance_texture_parameter_value(inst, "DetailColor", tbc)
        MAT.set_material_instance_texture_parameter_value(inst, "DetailNormal", t_hurley_n)
        MAT.set_material_instance_texture_parameter_value(inst, "DetailRoughness", tr)
        MAT.update_material_instance(inst)
        EDIT.save_loaded_asset(inst, only_if_is_dirty=False)
        mics[slot] = inst
    log("Created 3 upgraded hurley MICs using T_HurleyDetail_N")
    return mics


# ====================================================================================================================
# 4. FBX IMPORTS + LOD GENERATION (SK_HurlerGAAKit, SK_HurlerBodySkin, SM_HurlingHelmet_MH, SM_AshfieldHurley)
# ====================================================================================================================


def import_skeletal_on_mh(fbx_path: Path, dest: str, asset_name: str, mh_skel: unreal.Skeleton, mh_phys: unreal.PhysicsAsset):
    if not fbx_path.exists():
        raise RuntimeError(f"Missing FBX: {fbx_path}")
    task = unreal.AssetImportTask()
    task.filename = str(fbx_path.resolve())
    task.destination_path = dest
    task.destination_name = asset_name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False

    options = unreal.FbxImportUI()
    options.automated_import_should_detect_type = False
    options.mesh_type_to_import = unreal.FBXImportType.FBXIT_SKELETAL_MESH
    options.import_as_skeletal = True
    options.import_animations = False
    options.import_materials = False
    options.import_textures = False
    options.skeleton = mh_skel
    options.create_physics_asset = False
    options.physics_asset = mh_phys

    data = options.skeletal_mesh_import_data
    data.set_editor_property("import_mesh_lods", False)
    data.set_editor_property("preserve_smoothing_groups", True)
    data.set_editor_property("import_morph_targets", False)
    data.set_editor_property("update_skeleton_reference_pose", False)
    data.set_editor_property("use_t0_as_ref_pose", True)
    data.set_editor_property("vertex_color_import_option", unreal.VertexColorImportOption.REPLACE)
    task.options = options

    ASSETS.import_asset_tasks([task])
    mesh = EDIT.load_asset(f"{dest}/{asset_name}")
    if not isinstance(mesh, unreal.SkeletalMesh):
        raise RuntimeError(f"Failed to import SkeletalMesh {dest}/{asset_name}")

    # Strictly verify NO duplicate skeleton was created!
    bound = mesh.get_editor_property("skeleton")
    if bound is None or bound.get_path_name() != mh_skel.get_path_name():
        raise RuntimeError(f"{asset_name} bound to wrong skeleton: {bound.get_path_name() if bound else None} != {mh_skel.get_path_name()}")
    dup_skel = f"{dest}/{asset_name}_Skeleton"
    if EDIT.does_asset_exist(dup_skel):
        raise RuntimeError(f"Forbidden duplicate skeleton created at {dup_skel}!")

    mesh.set_editor_property("physics_asset", mh_phys)
    return mesh


def generate_skeletal_lods(mesh: unreal.SkeletalMesh, lod_count: int = 4):
    subsys = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
    ok = bool(subsys.regenerate_lod(mesh, lod_count))
    if not ok:
        raise RuntimeError(f"regenerate_lod({mesh.get_name()}, {lod_count}) failed")
    actual = int(subsys.get_lod_count(mesh))
    if actual != lod_count:
        raise RuntimeError(f"{mesh.get_name()} LOD count {actual} != {lod_count}")
    stats = []
    for li in range(actual):
        stats.append({
            "lod": li,
            "verts": int(subsys.get_num_verts(mesh, li)),
            "sections": int(subsys.get_num_sections(mesh, li)),
        })
    return actual, stats


def import_static_mesh(fbx_path: Path, dest: str, asset_name: str):
    if not fbx_path.exists():
        raise RuntimeError(f"Missing FBX: {fbx_path}")
    task = unreal.AssetImportTask()
    task.filename = str(fbx_path.resolve())
    task.destination_path = dest
    task.destination_name = asset_name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False

    options = unreal.FbxImportUI()
    options.automated_import_should_detect_type = False
    options.mesh_type_to_import = unreal.FBXImportType.FBXIT_STATIC_MESH
    options.import_as_skeletal = False
    options.import_animations = False
    options.import_materials = False
    options.import_textures = False

    data = options.static_mesh_import_data
    data.set_editor_property("auto_generate_collision", False)
    data.set_editor_property("generate_lightmap_u_vs", False)
    data.set_editor_property("combine_meshes", True)
    data.set_editor_property("vertex_color_import_option", unreal.VertexColorImportOption.REPLACE)
    task.options = options

    ASSETS.import_asset_tasks([task])
    sm = EDIT.load_asset(f"{dest}/{asset_name}")
    if not isinstance(sm, unreal.StaticMesh):
        raise RuntimeError(f"Failed to import StaticMesh {dest}/{asset_name}")
    return sm


def generate_static_lods(sm: unreal.StaticMesh, specs):
    """specs: list of (percent_triangles, screen_size) for LOD0, LOD1, LOD2..."""
    opts = unreal.StaticMeshReductionOptions()
    opts.auto_compute_lod_screen_size = False
    red_list = []
    for pct, ss in specs:
        rs = unreal.StaticMeshReductionSettings()
        rs.percent_triangles = float(pct)
        rs.screen_size = float(ss)
        red_list.append(rs)
    opts.reduction_settings = red_list
    sm_sub = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
    if sm_sub is None:
        sm_sub = unreal.StaticMeshEditorSubsystem.get_default_object()
    lod_count = int(sm_sub.set_lods(sm, opts))
    if lod_count < len(specs):
        # Fallback to built-in SmallProp LOD group if subsystem reduction was unavailable
        sm.set_editor_property("lod_group", "SmallProp")
        lod_count = int(sm.get_num_lods())
    tris = [int(sm.get_num_triangles(i)) for i in range(lod_count)]
    return lod_count, tris


def assign_static_materials(sm: unreal.StaticMesh, mat_by_slot: dict):
    mats = list(sm.get_editor_property("static_materials"))
    assigned = []
    for entry in mats:
        slot = str(entry.get_editor_property("material_slot_name"))
        if slot in mat_by_slot:
            entry.set_editor_property("material_interface", mat_by_slot[slot])
            assigned.append(slot)
    sm.set_editor_property("static_materials", mats)
    return assigned


# ====================================================================================================================
# 5. PHASE 2.4 SOCKETS: StaticMesh (Bas, GripL) & Skeleton (BallCarry_L, HurleyGrip_R, HelmetMount)
# ====================================================================================================================


def add_or_replace_static_socket(sm: unreal.StaticMesh, name: str, loc, rot=(0.0, 0.0, 0.0), scale=(1.0, 1.0, 1.0)):
    existing = sm.find_socket(name)
    if existing is not None:
        sm.remove_socket(existing)
    sock = unreal.StaticMeshSocket(sm)
    sock.set_editor_property("socket_name", name)
    sock.set_editor_property("relative_location", unreal.Vector(*loc))
    sock.set_editor_property("relative_rotation", unreal.Rotator(*rot))
    sock.set_editor_property("relative_scale", unreal.Vector(*scale))
    sm.add_socket(sock)
    verified = sm.find_socket(name)
    if verified is None:
        raise RuntimeError(f"Failed to verify StaticMeshSocket '{name}' on {sm.get_name()}")
    rl = verified.get_editor_property("relative_location")
    rr = verified.get_editor_property("relative_rotation")
    return {
        "name": name,
        "relative_location": [round(float(rl.x), 4), round(float(rl.y), 4), round(float(rl.z), 4)],
        "relative_rotation_pyr": [round(float(rr.pitch), 4), round(float(rr.yaw), 4), round(float(rr.roll), 4)],
    }


def v_norm(v: unreal.Vector) -> unreal.Vector:
    ln = v.length()
    return v / ln if ln > 1e-8 else unreal.Vector(0.0, 0.0, 1.0)


def compute_and_install_skeleton_sockets(sk_mesh: unreal.SkeletalMesh, skel: unreal.Skeleton, label: str, head_z_offset: float = 0.0, head_y_offset: float = 0.0):
    """Compute exact mathematically verified local transforms for BallCarry_L, HurleyGrip_R, and HelmetMount
    from the reference pose of sk_mesh, and install them directly on the USkeleton asset (add_to_skeleton=True).
    """
    mod = unreal.SkeletonModifier()
    mod.set_skeletal_mesh(sk_mesh)

    def b_tx(bname: str) -> unreal.Transform:
        return mod.get_bone_transform(bname, True)

    # 1. HelmetMount on 'head': aligns socket world axes cleanly to character upright space (+X Left, +Y Forward, +Z Up)
    head_tx = b_tx("head")
    helmet_world_loc = head_tx.translation + unreal.Vector(0.0, head_y_offset, head_z_offset)
    helmet_world = unreal.Transform(location=helmet_world_loc, rotation=unreal.Rotator(0.0, 0.0, 0.0), scale=unreal.Vector(1.0, 1.0, 1.0))
    helmet_rel = helmet_world.make_relative(head_tx)

    # 2. BallCarry_L on 'hand_l': palm centre ~3.0 cm out from palm along verified inward palm normal
    hand_l_tx = b_tx("hand_l")
    mid_l_loc = b_tx("middle_01_l").translation
    idx_l_loc = b_tx("index_01_l").translation
    pnk_l_loc = b_tx("pinky_01_l").translation
    fingers_l = v_norm(mid_l_loc - hand_l_tx.translation)
    radial_l = v_norm(idx_l_loc - pnk_l_loc)
    palm_n_l = v_norm(radial_l.cross(fingers_l))
    if palm_n_l.x > 0.0:  # Left hand at +X -> palm normal points inward (-X) toward body/chest
        palm_n_l = palm_n_l * -1.0
    palm_center_l = hand_l_tx.translation * 0.45 + mid_l_loc * 0.55
    ball_carry_loc = palm_center_l + palm_n_l * 3.0
    ball_carry_rot = unreal.MathLibrary.make_rot_from_xz(fingers_l, palm_n_l)
    ball_carry_world = unreal.Transform(location=ball_carry_loc, rotation=ball_carry_rot, scale=unreal.Vector(1.0, 1.0, 1.0))
    ball_carry_rel = ball_carry_world.make_relative(hand_l_tx)

    # 3. HurleyGrip_R on 'hand_r': grip centre inside cupped right palm; +Z = shaft forward-down (~25 deg below horiz),
    #    +X = bas curved toe pointing upward, +Y = flat bas hitting face normal!
    hand_r_tx = b_tx("hand_r")
    mid_r_loc = b_tx("middle_01_r").translation
    idx_r_loc = b_tx("index_01_r").translation
    pnk_r_loc = b_tx("pinky_01_r").translation
    fingers_r = v_norm(mid_r_loc - hand_r_tx.translation)
    radial_r = v_norm(idx_r_loc - pnk_r_loc)
    palm_n_r = v_norm(radial_r.cross(fingers_r))
    if palm_n_r.x < 0.0:  # Right hand at -X -> palm normal points inward (+X) toward body/chest
        palm_n_r = palm_n_r * -1.0
    palm_center_r = hand_r_tx.translation * 0.45 + mid_r_loc * 0.55
    grip_r_loc = palm_center_r + palm_n_r * 1.6
    # Natural athletic hurling grip orientation in character component space (+Y forward, +Z up, +X left):
    shaft_z = v_norm(unreal.Vector(0.06, 0.90, -0.43))
    toe_x_hint = unreal.Vector(0.0, 0.0, 1.0)  # curved bas toe curls UPWARD
    grip_r_rot = unreal.MathLibrary.make_rot_from_zx(shaft_z, toe_x_hint)
    grip_r_world = unreal.Transform(location=grip_r_loc, rotation=grip_r_rot, scale=unreal.Vector(1.0, 1.0, 1.0))
    grip_r_rel = grip_r_world.make_relative(hand_r_tx)

    socket_specs = [
        ("BallCarry_L",  "hand_l", ball_carry_rel, ball_carry_world),
        ("HurleyGrip_R", "hand_r", grip_r_rel,     grip_r_world),
        ("HelmetMount",  "head",   helmet_rel,     helmet_world),
    ]

    results = {}
    for sname, bname, rel_tx, expected_world in socket_specs:
        # Remove any existing socket of same name only if present (keeps script 100% idempotent & zero-error)
        if sk_mesh.find_socket(sname) is not None:
            sk_mesh.remove_socket(sname)

        sock = unreal.SkeletalMeshSocket(sk_mesh)
        sock.set_socket_parent(sk_mesh, bname)
        sock.set_socket_local_transform(rel_tx)
        sock.set_editor_property("force_always_animated", True)

        # add_to_skeleton=True registers the socket directly into USkeleton::Sockets
        sk_mesh.add_socket(sock, True)
        auto_name = sock.get_editor_property("socket_name")
        if str(auto_name) != sname:
            if not sk_mesh.rename_socket(auto_name, sname):
                raise RuntimeError(f"Failed to rename socket '{auto_name}' -> '{sname}' on {label}")

        found, out_tx, out_bidx, out_idx = sk_mesh.find_socket_info(sname)
        if found is None:
            raise RuntimeError(f"Failed to verify skeleton socket '{sname}' on {label}")
        rl = found.get_editor_property("relative_location")
        rr = found.get_editor_property("relative_rotation")
        # Verify composed world transform matches expected_world within 0.05 cm & 0.1 deg!
        composed = found.get_socket_local_transform().multiply(b_tx(bname))
        pos_err = (composed.translation - expected_world.translation).length()
        if pos_err > 0.05:
            raise RuntimeError(f"Socket '{sname}' on {label} verification error {pos_err:.4f} cm > 0.05 cm")
        cq = composed.rotation
        ax_x = cq.rotate_vector(unreal.Vector(1.0, 0.0, 0.0))
        ax_y = cq.rotate_vector(unreal.Vector(0.0, 1.0, 0.0))
        ax_z = cq.rotate_vector(unreal.Vector(0.0, 0.0, 1.0))
        results[sname] = {
            "bone": bname,
            "bone_index": int(out_bidx),
            "relative_location": [round(float(rl.x), 4), round(float(rl.y), 4), round(float(rl.z), 4)],
            "relative_rotation_pyr": [round(float(rr.pitch), 4), round(float(rr.yaw), 4), round(float(rr.roll), 4)],
            "ref_component_location": [round(float(composed.translation.x), 4), round(float(composed.translation.y), 4), round(float(composed.translation.z), 4)],
            "ref_component_axes": {
                "x": [round(float(ax_x.x), 4), round(float(ax_x.y), 4), round(float(ax_x.z), 4)],
                "y": [round(float(ax_y.x), 4), round(float(ax_y.y), 4), round(float(ax_y.z), 4)],
                "z": [round(float(ax_z.x), 4), round(float(ax_z.y), 4), round(float(ax_z.z), 4)],
            },
            "verify_err_cm": round(float(pos_err), 5),
        }
        log(f"[{label}] Installed skeleton socket '{sname}' on '{bname}': rel_loc={results[sname]['relative_location']} rel_rot={results[sname]['relative_rotation_pyr']} comp_loc={results[sname]['ref_component_location']} (err={pos_err:.4f} cm)")

    # Save USkeleton cleanly (only the USkeleton asset; do not modify m_med_nrw_body or SKM_UEFN_Mannequin)
    EDIT.save_loaded_asset(skel, only_if_is_dirty=False)
    log(f"Saved skeleton {skel.get_path_name()}")
    return results


# ====================================================================================================================
# 6. MAIN
# ====================================================================================================================


def main():
    disable_interchange()

    mh_skel = load_required(MH_SKEL_PATH, unreal.Skeleton)
    mh_body = load_required(MH_BODY_PATH, unreal.SkeletalMesh)
    mh_phys = load_required(MH_PHYS_PATH, unreal.PhysicsAsset)
    mh_body_mat = load_required(MH_BODY_MAT_PATH, unreal.MaterialInterface)
    uefn_skel = load_required(UEFN_SKEL_PATH, unreal.Skeleton)
    uefn_mesh = load_required(UEFN_MESH_PATH, unreal.SkeletalMesh)

    # 1. Import textures
    t_numbers = import_texture_2d(TEXTURES_DIR / "T_JerseyNumbers_0_99.png", KIT_DEST, "T_JerseyNumbers_0_99", "atlas_mask")
    t_hurley_n = import_texture_2d(TEXTURES_DIR / "T_HurleyDetail_N.png", KIT_DEST, "T_HurleyDetail_N", "normal")

    # 2. Build master materials + slot instances
    m_kit, kit_mics = build_gaa_kit_materials(t_numbers)
    m_helm, helm_mics = build_helmet_materials()
    hurley_mics = build_hurley_materials(t_hurley_n)

    # 3. Import SK_HurlerGAAKit onto existing metahuman_base_skel + 4 LODs
    kit_mesh = import_skeletal_on_mh(EXPORTS_DIR / "SK_HurlerGAAKit.fbx", KIT_DEST, "SK_HurlerGAAKit", mh_skel, mh_phys)
    sk_mats = list(kit_mesh.get_editor_property("materials"))
    kit_slots_found = []
    for sm in sk_mats:
        slot = str(sm.get_editor_property("material_slot_name"))
        kit_slots_found.append(slot)
        if slot not in kit_mics:
            raise RuntimeError(f"SK_HurlerGAAKit unexpected slot '{slot}'")
        sm.set_editor_property("material_interface", kit_mics[slot])
    missing_kit = [s for s in KIT_SLOTS if s not in kit_slots_found]
    if missing_kit:
        raise RuntimeError(f"SK_HurlerGAAKit missing contract slots: {missing_kit}")
    kit_mesh.set_editor_property("materials", sk_mats)
    kit_lods, kit_lod_stats = generate_skeletal_lods(kit_mesh, 4)
    EDIT.save_loaded_asset(kit_mesh, only_if_is_dirty=False)
    kb = kit_mesh.get_imported_bounds()
    log(f"SK_HurlerGAAKit saved: skeleton={mh_skel.get_path_name()}, lods={kit_lods}, slots={kit_slots_found}, "
        f"z={kb.origin.z - kb.box_extent.z:.2f}..{kb.origin.z + kb.box_extent.z:.2f} cm")

    # 4. Import companion SK_HurlerBodySkin onto existing metahuman_base_skel + 4 LODs
    skin_mesh = import_skeletal_on_mh(EXPORTS_DIR / "SK_HurlerBodySkin.fbx", KIT_DEST, "SK_HurlerBodySkin", mh_skel, mh_phys)
    skin_mats = list(skin_mesh.get_editor_property("materials"))
    for sm in skin_mats:
        sm.set_editor_property("material_interface", mh_body_mat)
    skin_mesh.set_editor_property("materials", skin_mats)
    skin_lods, skin_lod_stats = generate_skeletal_lods(skin_mesh, 4)
    EDIT.save_loaded_asset(skin_mesh, only_if_is_dirty=False)
    log(f"SK_HurlerBodySkin saved: skeleton={mh_skel.get_path_name()}, lods={skin_lods}")

    # 5. Import SM_HurlingHelmet_MH + auto LODs (strict LOD0 <= 8k, LOD2 <= 1.5k)
    helm_sm = import_static_mesh(EXPORTS_DIR / "SM_HurlingHelmet_MH.fbx", KIT_DEST, "SM_HurlingHelmet_MH")
    helm_assigned = assign_static_materials(helm_sm, helm_mics)
    missing_helm = [s for s in HELMET_SLOTS if s not in helm_assigned]
    if missing_helm:
        raise RuntimeError(f"SM_HurlingHelmet_MH missing slots: {missing_helm} (got {helm_assigned})")
    helm_lod_cnt, helm_tris = generate_static_lods(helm_sm, [(1.0, 1.0), (0.48, 0.35), (0.21, 0.14)])
    EDIT.save_loaded_asset(helm_sm, only_if_is_dirty=False)
    hb = helm_sm.get_bounding_box()
    log(f"SM_HurlingHelmet_MH saved: lods={helm_lod_cnt}, tris={helm_tris}, slots={helm_assigned}, "
        f"bounds=[{hb.min.x:.2f},{hb.min.y:.2f},{hb.min.z:.2f}]..[{hb.max.x:.2f},{hb.max.y:.2f},{hb.max.z:.2f}]")
    if helm_tris[0] > 8000:
        raise RuntimeError(f"SM_HurlingHelmet_MH LOD0 tris {helm_tris[0]} > 8,000 budget!")
    if len(helm_tris) < 3 or helm_tris[2] > 1500:
        raise RuntimeError(f"SM_HurlingHelmet_MH LOD2 tris {helm_tris} > 1,500 budget!")

    # 6. Upgrade /Game/Ashfield/Hurler/SM_AshfieldHurley + Bas & GripL sockets
    hurley_sm = import_static_mesh(EXPORTS_DIR / "SM_AshfieldHurley_Upgraded.fbx", HURLEY_DEST, "SM_AshfieldHurley")
    hurley_assigned = assign_static_materials(hurley_sm, hurley_mics)
    missing_hurley = [s for s in HURLEY_SLOTS if s not in hurley_assigned]
    if missing_hurley:
        raise RuntimeError(f"SM_AshfieldHurley missing slots: {missing_hurley} (got {hurley_assigned})")
    hurley_lod_cnt, hurley_tris = generate_static_lods(hurley_sm, [(1.0, 1.0), (0.50, 0.30), (0.22, 0.12)])
    hurley_box = hurley_sm.get_bounding_box()
    hurley_len = float(hurley_box.max.z - hurley_box.min.z)
    if not (90.5 <= hurley_len <= 93.0):
        raise RuntimeError(f"SM_AshfieldHurley length {hurley_len:.2f} cm out of preserved bounds (~91.8 cm)")

    # Bas: exact centre of the bas hitting face; GripL: 40% along shaft measured from grip/butt end (-22 + 0.40 * 91.8 = +14.72)
    grip_l_z = round(float(hurley_box.min.z + 0.40 * hurley_len), 4)
    hurley_sockets = {
        "Bas": add_or_replace_static_socket(hurley_sm, "Bas", (1.80, 0.0, 60.5), (0.0, 0.0, 0.0)),
        "GripL": add_or_replace_static_socket(hurley_sm, "GripL", (0.0, 0.0, grip_l_z), (0.0, 0.0, 0.0)),
    }
    EDIT.save_loaded_asset(hurley_sm, only_if_is_dirty=False)
    log(f"SM_AshfieldHurley saved: len={hurley_len:.2f} cm, lods={hurley_lod_cnt}, tris={hurley_tris}, slots={hurley_assigned}, sockets={hurley_sockets}")

    # 7. Install & verify Skeleton sockets on BOTH metahuman_base_skel and SK_UEFN_Mannequin!
    mh_sockets = compute_and_install_skeleton_sockets(mh_body, mh_skel, "metahuman_base_skel", head_z_offset=0.0, head_y_offset=0.0)
    uefn_sockets = compute_and_install_skeleton_sockets(uefn_mesh, uefn_skel, "SK_UEFN_Mannequin", head_z_offset=-3.5, head_y_offset=0.7)

    # Double-verify that SK_HurlerGAAKit inherits all 3 sockets via metahuman_base_skel!
    for sname in ("BallCarry_L", "HurleyGrip_R", "HelmetMount"):
        if kit_mesh.find_socket(sname) is None:
            raise RuntimeError(f"SK_HurlerGAAKit cannot resolve inherited skeleton socket '{sname}'!")

    report = {
        "status": "OK",
        "zero_duplicate_skeletons_verified": True,
        "assets": {
            "SK_HurlerGAAKit": {
                "path": f"{KIT_DEST}/SK_HurlerGAAKit",
                "skeleton": mh_skel.get_path_name(),
                "slots": kit_slots_found,
                "lod_count": kit_lods,
                "lods": kit_lod_stats,
                "bounds_z_cm": [round(float(kb.origin.z - kb.box_extent.z), 2), round(float(kb.origin.z + kb.box_extent.z), 2)],
            },
            "SK_HurlerBodySkin": {
                "path": f"{KIT_DEST}/SK_HurlerBodySkin",
                "skeleton": mh_skel.get_path_name(),
                "lod_count": skin_lods,
                "lods": skin_lod_stats,
            },
            "SM_HurlingHelmet_MH": {
                "path": f"{KIT_DEST}/SM_HurlingHelmet_MH",
                "slots": helm_assigned,
                "lod_count": helm_lod_cnt,
                "tris_per_lod": helm_tris,
                "lod0_budget_ok": helm_tris[0] <= 8000,
                "lod2_budget_ok": helm_tris[2] <= 1500,
                "bounds_min_cm": [round(float(hb.min.x), 2), round(float(hb.min.y), 2), round(float(hb.min.z), 2)],
                "bounds_max_cm": [round(float(hb.max.x), 2), round(float(hb.max.y), 2), round(float(hb.max.z), 2)],
            },
            "SM_AshfieldHurley": {
                "path": f"{HURLEY_DEST}/SM_AshfieldHurley",
                "slots": hurley_assigned,
                "length_cm": round(hurley_len, 2),
                "bounds_min_cm": [round(float(hurley_box.min.x), 2), round(float(hurley_box.min.y), 2), round(float(hurley_box.min.z), 2)],
                "bounds_max_cm": [round(float(hurley_box.max.x), 2), round(float(hurley_box.max.y), 2), round(float(hurley_box.max.z), 2)],
                "lod_count": hurley_lod_cnt,
                "tris_per_lod": hurley_tris,
                "sockets": hurley_sockets,
            },
            "materials": [
                f"{KIT_DEST}/M_HurlerGAAKit",
                f"{KIT_DEST}/M_HurlingHelmet_MH",
                *[f"{KIT_DEST}/MI_GAAKit_{s}" for s in KIT_SLOTS],
                f"{KIT_DEST}/MI_Helmet_Shell",
                f"{KIT_DEST}/MI_Helmet_Trim",
                f"{KIT_DEST}/MI_Helmet_Faceguard",
                f"{KIT_DEST}/MI_Hurley_Ash",
                f"{KIT_DEST}/MI_Hurley_Tape",
                f"{KIT_DEST}/MI_Hurley_Band",
            ],
            "textures": [
                f"{KIT_DEST}/T_JerseyNumbers_0_99",
                f"{KIT_DEST}/T_HurleyDetail_N",
            ],
        },
        "skeleton_sockets": {
            "metahuman_base_skel": mh_sockets,
            "SK_UEFN_Mannequin": uefn_sockets,
        },
    }

    REPORT_PATH.parent.mkdir(parents=True, exist_ok=True)
    REPORT_PATH.write_text(json.dumps(report, indent=2), encoding="utf-8")
    log(f"ALL IMPORTS, MATERIALS, LODS & SOCKETS VERIFIED! Report -> {REPORT_PATH}")


if __name__ == "__main__":
    main()
