"""Import 3D turf tufts (SM_TurfClump_A/B), build M_TurfClump3D, M_ScoreboardLive, M_TurfDivot, M_NetDust,
and import 3 additional CC0 Poly Haven woodland species (SM_Tree_Broadleaf_C, SM_Tree_Conifer_A, SM_Shrub_Fern_A).

Run via Tools\\Invoke-UnrealPython.ps1 against an isolated stage project (e.g. Saved\\Fleet\\W1D\\ImportStage):
    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\ImportTurfAndFoliageAAA.py -Project Saved\\Fleet\\W1D\\ImportStage\\ImportStage.uproject
"""

import os
from pathlib import Path

import unreal

REPO = Path(__file__).resolve().parents[1]
W1D_STAGE = Path(os.environ.get("ASHFIELD_W1D_DIR", str(REPO / "Saved" / "Fleet" / "W1D"))).resolve()
GRASS_BUILD = W1D_STAGE / "Grass3D"
FOLIAGE_BUILD = W1D_STAGE / "Foliage"

GRASS_ROOT = "/Game/Ashfield/Pitch/Grass3D"
TURF_ROOT = "/Game/Ashfield/Pitch/Turf"
FOLIAGE_ROOT = "/Game/Ashfield/Stadium/Foliage"

ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary
MAT = unreal.MaterialEditingLibrary
S = unreal.MaterialSamplerType
MP = unreal.MaterialProperty
TC = unreal.TextureCompressionSettings


def expr(material, kind, x, y, **props):
    node = MAT.create_material_expression(material, kind, x, y)
    for k, v in props.items():
        node.set_editor_property(k, v)
    return node


def wire(src, pin, dst, name):
    if not MAT.connect_material_expressions(src, pin, dst, name):
        raise RuntimeError(f"Cannot connect {src.get_name()}.{pin} -> {dst.get_name()}.{name}")


def make_mat(folder, name, nanite=False, ism=True):
    path = f"{folder}/{name}"
    mat = EDIT.load_asset(path) if EDIT.does_asset_exist(path) else ASSETS.create_asset(
        name, folder, unreal.Material, unreal.MaterialFactoryNew())
    if not isinstance(mat, unreal.Material):
        raise RuntimeError(f"Unable to create material {path}")
    MAT.delete_all_material_expressions(mat)
    mat.set_editor_property("used_with_instanced_static_meshes", ism)
    mat.set_editor_property("used_with_nanite", nanite)
    return mat


def import_tex(path, dest_folder, kind):
    name = path.stem
    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = dest_folder
    task.destination_name = name
    task.automated = task.replace_existing = task.replace_existing_settings = True
    task.save = False
    ASSETS.import_asset_tasks([task])
    tex = EDIT.load_asset(f"{dest_folder}/{name}")
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError(f"Failed to import texture {path}")
    tex.set_editor_property("max_texture_size", 1024)
    if kind == "color":
        tex.set_editor_property("srgb", True)
        tex.set_editor_property("compression_settings", TC.TC_DEFAULT)
    elif kind == "normal":
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", TC.TC_NORMALMAP)
        tex.set_editor_property("flip_green_channel", True)
    else:
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", TC.TC_MASKS)
    EDIT.save_loaded_asset(tex, only_if_is_dirty=False)
    return tex


# --- 1. 3D Grass Material (M_TurfClump3D) ------------------------------------------------------------------------
TURF_CLUMP_COLOR_HLSL = """
float2 P = WorldPos.xy;
float2 macroUV = saturate(P / float2(16200.0, 10200.0) + 0.5);
float4 mac = TexMacro.SampleGrad(TexMacroSampler, macroUV, float2(0.0, 0.0), float2(0.0, 0.0));
float4 v1 = TexVar.SampleGrad(TexVarSampler, P / 410.0, float2(0.0, 0.0), float2(0.0, 0.0));
float4 v2 = TexVar.SampleGrad(TexVarSampler, P / 1370.0 + 0.37, float2(0.0, 0.0), float2(0.0, 0.0));

// Base grass reflectance matched to T_Grass_BC linear mean (pre-GrassTint!) + subtle per-blade warmth
float bladeVar = (VCol.b - 0.5) * 0.16;
float3 gA = float3(0.245, 0.345, 0.115) * (1.0 + bladeVar);
gA = lerp(gA, gA * float3(1.08, 1.03, 0.86), saturate(VCol.b * 0.45));

float wearV = saturate(mac.r * WearAmount);
float dry = saturate(Dryness * (0.35 + 1.3 * mac.a) + 0.45 * wearV + (v2.r - 0.5) * 0.3 * Dryness);
float pv = (mac.g - 0.5) * 2.0 * Patchiness + (v1.r - 0.5) * 0.9 + (v2.a - 0.5) * 0.9;

float gLum = dot(gA, float3(0.2126, 0.7152, 0.0722));
gA = lerp(gA, float3(0.46, 0.36, 0.14) * (gLum * 2.1 + 0.02), saturate(dry * 0.9));
gA = gA * GrassTint * max(1.0 + pv * 0.22, 0.4);
gA = lerp(gA, gA * float3(1.10, 1.04, 0.75), saturate(pv * 0.5));

// Exact world-space mowing stripe polarity matching M_PitchTurf (StripeWidth = 725 cm)
float sw = max(StripeWidth, 100.0);
float2 mp = P;
mp.x += (sin(P.y * 0.0029 + 0.8) * 5.5 + sin(P.y * 0.0087 + 2.2) * 2.5) * StripeWobble;
float cA = floor(mp.x / sw);
float fA = frac(mp.x / sw);
float par = fmod(cA + 4096.0, 2.0);
float edgeA = min(fA, 1.0 - fA) * sw;
float sMain = (par * 2.0 - 1.0) * saturate(edgeA / 32.0);
float jit = frac(sin(cA * 12.9898) * 43758.5453) - 0.5;
float2 lean = float2(0.0, sMain);
float2 vh = CamVec.xy / max(length(CamVec.xy), 0.001);
float graze = pow(saturate(1.0 - CamVec.z), 0.75);
float aLean = dot(lean, vh);
float stripeLum = 1.0 - StripeContrast * 0.42 * aLean * graze + StripeContrast * 0.14 * sMain + jit * 0.06 * StripeContrast;
gA = gA * max(stripeLum, 0.2);

// Paint lines carry onto upper blade tips so white markings stay razor-sharp
float2 pa = abs(P);
float dLine = min(abs(pa.y - 4250.0), abs(pa.x));
dLine = min(dLine, abs(pa.x - 750.0));
dLine = min(dLine, abs(pa.x - 2750.0));
dLine = min(dLine, abs(pa.x - 5250.0));
dLine = min(dLine, abs(pa.x - 5950.0));
dLine = min(dLine, abs(pa.x - 7250.0));
float paintMask = (1.0 - smoothstep(4.0, 9.5, dLine)) * step(pa.x, 7258.0) * step(pa.y, 4258.0);
gA = lerp(gA, PaintColor * (0.85 + 0.15 * VCol.g), paintMask * smoothstep(0.15, 0.75, VCol.g) * 0.85);

// Root-to-tip shading: soft emerald blend into pitch plane with zero dark root blobs
float rootToTip = lerp(0.94, 1.15, VCol.r);
float3 albedo = gA * rootToTip;

OutSubsurface = albedo * Translucency * lerp(0.45, 1.0, VCol.g);
OutRoughness = saturate(lerp(RoughnessBase + 0.04, RoughnessBase - 0.06, VCol.g));
OutAO = lerp(0.86, 1.0, VCol.r);
return albedo;
"""

TURF_CLUMP_WPO_HLSL = """
float fade = saturate(Fade);
float tip = VCol.g;
// Smooth sink into the pitch plane between StartCull (18 m) and EndCull (34 m)
float sinkZ = -(1.0 - fade) * 6.8;
// Gentle match-day breeze on upper blade tips
float phase = Time * 2.1 + WorldPos.x * 0.011 + WorldPos.y * 0.008;
float gust = sin(phase) * 0.65 + sin(phase * 1.73 + 1.4) * 0.35;
float sway = gust * 0.42 * tip * fade;
return float3(sway, sway * 0.55, sinkZ);
"""


def build_turf_clump_material():
    m = make_mat(GRASS_ROOT, "M_TurfClump3D", nanite=False, ism=True)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("tangent_space_normal", False)

    tex_macro = EDIT.load_asset(f"{TURF_ROOT}/T_PitchMacro_M")
    tex_var = EDIT.load_asset(f"{TURF_ROOT}/T_PitchVariation_M")
    if not isinstance(tex_macro, unreal.Texture2D) or not isinstance(tex_var, unreal.Texture2D):
        raise RuntimeError("Missing T_PitchMacro_M or T_PitchVariation_M in /Game/Ashfield/Pitch/Turf")

    wp = expr(m, unreal.MaterialExpressionWorldPosition, -1400, -420)
    wp.set_editor_property("world_position_shader_offset", unreal.WorldPositionIncludedOffsets.WPT_EXCLUDE_ALL_SHADER_OFFSETS)
    cam = expr(m, unreal.MaterialExpressionCameraVectorWS, -1400, -280)
    vcol = expr(m, unreal.MaterialExpressionVertexColor, -1400, -140)
    t_mac = expr(m, unreal.MaterialExpressionTextureObjectParameter, -1400, 0,
                 parameter_name="Macro", texture=tex_macro, sampler_type=S.SAMPLERTYPE_MASKS, group="Textures")
    t_var = expr(m, unreal.MaterialExpressionTextureObjectParameter, -1400, 140,
                 parameter_name="Variation", texture=tex_var, sampler_type=S.SAMPLERTYPE_MASKS, group="Textures")

    scalars = [
        ("StripeWidth", 725.0, "Mowing"),
        ("StripeContrast", 0.26, "Mowing"),
        ("StripeWobble", 1.0, "Mowing"),
        ("WearAmount", 0.28, "Wear"),
        ("Patchiness", 0.80, "Wear"),
        ("Dryness", 0.04, "Wear"),
        ("RoughnessBase", 0.78, "Surface"),
        ("Translucency", 0.34, "Surface"),
    ]
    wired = [
        ("WorldPos", wp),
        ("CamVec", cam),
        ("VCol", vcol),
        ("TexMacro", t_mac),
        ("TexVar", t_var),
    ]
    y = 280
    for pname, default, grp in scalars:
        wired.append((pname, expr(m, unreal.MaterialExpressionScalarParameter, -1200, y,
                                  parameter_name=pname, default_value=default, group=grp)))
        y += 80

    wired.append(("GrassTint", expr(m, unreal.MaterialExpressionVectorParameter, -1200, y,
                                    parameter_name="GrassTint", group="Colour",
                                    default_value=unreal.LinearColor(0.39, 0.58, 0.28, 1.0))))
    y += 120
    wired.append(("PaintColor", expr(m, unreal.MaterialExpressionVectorParameter, -1200, y,
                                     parameter_name="PaintColor", group="Colour",
                                     default_value=unreal.LinearColor(0.86, 0.88, 0.85, 1.0))))

    core = expr(m, unreal.MaterialExpressionCustom, -650, 0,
                code=TURF_CLUMP_COLOR_HLSL, description="TurfClumpColorCore",
                output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    c_ins = []
    for name, _ in wired:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", name)
        c_ins.append(ci)
    core.set_editor_property("inputs", c_ins)
    c_outs = []
    for oname, otype in (
        ("OutSubsurface", unreal.CustomMaterialOutputType.CMOT_FLOAT3),
        ("OutRoughness", unreal.CustomMaterialOutputType.CMOT_FLOAT1),
        ("OutAO", unreal.CustomMaterialOutputType.CMOT_FLOAT1),
    ):
        co = unreal.CustomOutput()
        co.set_editor_property("output_name", oname)
        co.set_editor_property("output_type", otype)
        c_outs.append(co)
    core.set_editor_property("additional_outputs", c_outs)
    for name, node in wired:
        wire(node, "", core, name)

    # WorldPositionOffset custom node (smooth distance sink + gentle breeze)
    fade = expr(m, unreal.MaterialExpressionPerInstanceFadeAmount, -1100, -680)
    tm = expr(m, unreal.MaterialExpressionTime, -1100, -560)
    wpo = expr(m, unreal.MaterialExpressionCustom, -650, -580,
               code=TURF_CLUMP_WPO_HLSL, description="TurfClumpWPO",
               output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    wpo_ins = []
    for name in ("WorldPos", "VCol", "Fade", "Time"):
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", name)
        wpo_ins.append(ci)
    wpo.set_editor_property("inputs", wpo_ins)
    wire(wp, "", wpo, "WorldPos")
    wire(vcol, "", wpo, "VCol")
    wire(fade, "", wpo, "Fade")
    wire(tm, "", wpo, "Time")

    up_nrm = expr(m, unreal.MaterialExpressionConstant3Vector, -650, 280,
                  constant=unreal.LinearColor(0.0, 0.0, 1.0, 1.0))

    for src, pin, prop in (
        (core, "", MP.MP_BASE_COLOR),
        (core, "OutSubsurface", MP.MP_SUBSURFACE_COLOR),
        (core, "OutRoughness", MP.MP_ROUGHNESS),
        (core, "OutAO", MP.MP_AMBIENT_OCCLUSION),
        (up_nrm, "", MP.MP_NORMAL),
        (wpo, "", MP.MP_WORLD_POSITION_OFFSET),
    ):
        if not MAT.connect_material_property(src, pin, prop):
            raise RuntimeError(f"Failed to connect {prop} on M_TurfClump3D")

    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)
    unreal.log("Built and compiled M_TurfClump3D.")
    return m


# --- 2. Live Scoreboard & Tactile Burst Materials ----------------------------------------------------------------
def build_scoreboard_live_material():
    m = make_mat(GRASS_ROOT, "M_ScoreboardLive", nanite=False, ism=False)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    m.set_editor_property("two_sided", False)

    default_tex = EDIT.load_asset("/Engine/EngineResources/DefaultTexture")
    tex = expr(m, unreal.MaterialExpressionTextureSampleParameter2D, -600, -100,
               parameter_name="ScreenTex", group="Scoreboard", sampler_type=S.SAMPLERTYPE_COLOR)
    if default_tex:
        tex.set_editor_property("texture", default_tex)
    boost = expr(m, unreal.MaterialExpressionScalarParameter, -600, 140,
                 parameter_name="EmissiveBoost", default_value=1.45, group="Scoreboard")
    mul = expr(m, unreal.MaterialExpressionMultiply, -260, 0)
    wire(tex, "RGB", mul, "A")
    wire(boost, "", mul, "B")
    MAT.connect_material_property(mul, "", MP.MP_EMISSIVE_COLOR)
    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)
    unreal.log("Built and compiled M_ScoreboardLive.")
    return m


def build_turf_divot_material():
    m = make_mat(GRASS_ROOT, "M_TurfDivot", nanite=False, ism=True)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    m.set_editor_property("two_sided", True)

    rnd = expr(m, unreal.MaterialExpressionPerInstanceRandom, -700, -240)
    soil = expr(m, unreal.MaterialExpressionConstant3Vector, -700, -100,
                constant=unreal.LinearColor(0.055, 0.038, 0.022, 1.0))
    grass = expr(m, unreal.MaterialExpressionConstant3Vector, -700, 80,
                 constant=unreal.LinearColor(0.045, 0.115, 0.022, 1.0))
    mix = expr(m, unreal.MaterialExpressionLinearInterpolate, -380, -60)
    wire(soil, "", mix, "A")
    wire(grass, "", mix, "B")
    wire(rnd, "", mix, "Alpha")

    rough = expr(m, unreal.MaterialExpressionConstant, -380, 160, r=0.88)
    MAT.connect_material_property(mix, "", MP.MP_BASE_COLOR)
    MAT.connect_material_property(rough, "", MP.MP_ROUGHNESS)
    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)
    unreal.log("Built and compiled M_TurfDivot.")
    return m


def build_net_dust_material():
    m = make_mat(GRASS_ROOT, "M_NetDust", nanite=False, ism=True)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    m.set_editor_property("two_sided", True)

    col = expr(m, unreal.MaterialExpressionConstant3Vector, -480, -80,
               constant=unreal.LinearColor(0.84, 0.87, 0.85, 1.0))
    op = expr(m, unreal.MaterialExpressionScalarParameter, -480, 120,
              parameter_name="Opacity", default_value=0.38, group="VFX")
    MAT.connect_material_property(col, "", MP.MP_EMISSIVE_COLOR)
    MAT.connect_material_property(op, "", MP.MP_OPACITY)
    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)
    unreal.log("Built and compiled M_NetDust.")
    return m


# --- 3. Import Turf Clump Static Meshes --------------------------------------------------------------------------
def import_turf_mesh(path, turf_mat):
    name = path.stem
    options = unreal.FbxImportUI()
    options.set_editor_property("automated_import_should_detect_type", False)
    options.set_editor_property("mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
    options.set_editor_property("import_materials", False)
    options.set_editor_property("import_textures", False)
    data = options.get_editor_property("static_mesh_import_data")
    data.set_editor_property("auto_generate_collision", False)
    data.set_editor_property("generate_lightmap_u_vs", False)
    data.set_editor_property("build_nanite", False)
    data.set_editor_property("combine_meshes", True)
    data.set_editor_property("normal_import_method", unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS)
    data.set_editor_property("vertex_color_import_option", unreal.VertexColorImportOption.REPLACE)

    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = GRASS_ROOT
    task.destination_name = name
    task.automated = task.replace_existing = task.replace_existing_settings = True
    task.save = False
    task.options = options
    ASSETS.import_asset_tasks([task])

    mesh = EDIT.load_asset(f"{GRASS_ROOT}/{name}")
    if not isinstance(mesh, unreal.StaticMesh):
        raise RuntimeError(f"Failed to import {name}")
    mesh.set_material(0, turf_mat)
    EDIT.save_loaded_asset(mesh, only_if_is_dirty=False)
    box = mesh.get_bounding_box()
    size = box.max - box.min
    unreal.log(f"Imported turf mesh {name}: {mesh.get_num_triangles(0)} tris, {size.x:.1f}x{size.y:.1f}x{size.z:.1f} cm")
    return mesh


# --- 4. Additional CC0 Woodland Materials & Meshes ---------------------------------------------------------------
def build_bark_mat(name, bc_tex, n_tex=None, r_tex=None, tint=(0.64, 0.60, 0.54)):
    m = make_mat(f"{FOLIAGE_ROOT}/Materials", name, nanite=True, ism=True)
    bc = expr(m, unreal.MaterialExpressionTextureSample, -600, -160,
              texture=bc_tex, sampler_type=S.SAMPLERTYPE_COLOR)
    mul = expr(m, unreal.MaterialExpressionMultiply, -300, -160)
    col = expr(m, unreal.MaterialExpressionConstant3Vector, -600, -320,
               constant=unreal.LinearColor(*tint, 1.0))
    wire(bc, "RGB", mul, "A")
    wire(col, "", mul, "B")
    MAT.connect_material_property(mul, "", MP.MP_BASE_COLOR)
    if n_tex:
        n = expr(m, unreal.MaterialExpressionTextureSample, -600, 120,
                 texture=n_tex, sampler_type=S.SAMPLERTYPE_NORMAL)
        MAT.connect_material_property(n, "RGB", MP.MP_NORMAL)
    if r_tex:
        r = expr(m, unreal.MaterialExpressionTextureSample, -600, 340,
                 texture=r_tex, sampler_type=S.SAMPLERTYPE_MASKS)
        MAT.connect_material_property(r, "R", MP.MP_ROUGHNESS)
    else:
        rc = expr(m, unreal.MaterialExpressionConstant, -300, 340, r=0.88)
        MAT.connect_material_property(rc, "", MP.MP_ROUGHNESS)
    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)
    return m


def build_foliage_leaf_mat(name, bc_tex, n_tex, r_tex, a_tex, tint_a, tint_b, clip=0.36):
    m = make_mat(f"{FOLIAGE_ROOT}/Materials", name, nanite=True, ism=True)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("opacity_mask_clip_value", clip)

    bc = expr(m, unreal.MaterialExpressionTextureSample, -700, -240,
              texture=bc_tex, sampler_type=S.SAMPLERTYPE_COLOR)
    rnd = expr(m, unreal.MaterialExpressionPerInstanceRandom, -920, -420)
    ca = expr(m, unreal.MaterialExpressionConstant3Vector, -920, -560,
              constant=unreal.LinearColor(*tint_a, 1.0))
    cb = expr(m, unreal.MaterialExpressionConstant3Vector, -920, -280,
              constant=unreal.LinearColor(*tint_b, 1.0))
    lerp = expr(m, unreal.MaterialExpressionLinearInterpolate, -660, -440)
    wire(ca, "", lerp, "A")
    wire(cb, "", lerp, "B")
    wire(rnd, "", lerp, "Alpha")

    col = expr(m, unreal.MaterialExpressionMultiply, -340, -260)
    wire(bc, "RGB", col, "A")
    wire(lerp, "", col, "B")
    MAT.connect_material_property(col, "", MP.MP_BASE_COLOR)

    sss = expr(m, unreal.MaterialExpressionMultiply, -340, -60, const_b=0.34)
    wire(col, "", sss, "A")
    MAT.connect_material_property(sss, "", MP.MP_SUBSURFACE_COLOR)

    n = expr(m, unreal.MaterialExpressionTextureSample, -700, 80,
             texture=n_tex, sampler_type=S.SAMPLERTYPE_NORMAL)
    MAT.connect_material_property(n, "RGB", MP.MP_NORMAL)

    r = expr(m, unreal.MaterialExpressionTextureSample, -700, 320,
             texture=r_tex, sampler_type=S.SAMPLERTYPE_MASKS)
    r_bias = expr(m, unreal.MaterialExpressionLinearInterpolate, -340, 320, const_a=0.56, const_b=0.86)
    wire(r, "R", r_bias, "Alpha")
    MAT.connect_material_property(r_bias, "", MP.MP_ROUGHNESS)

    a = expr(m, unreal.MaterialExpressionTextureSample, -700, 560,
             texture=a_tex, sampler_type=S.SAMPLERTYPE_MASKS)
    MAT.connect_material_property(a, "R", MP.MP_OPACITY_MASK)

    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)
    return m


def import_foliage_mesh(path, slot_mats, fallback_mat):
    name = path.stem
    options = unreal.FbxImportUI()
    options.set_editor_property("automated_import_should_detect_type", False)
    options.set_editor_property("mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
    options.set_editor_property("import_materials", False)
    options.set_editor_property("import_textures", False)
    data = options.get_editor_property("static_mesh_import_data")
    data.set_editor_property("auto_generate_collision", False)
    data.set_editor_property("generate_lightmap_u_vs", False)
    data.set_editor_property("build_nanite", True)
    data.set_editor_property("combine_meshes", True)

    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = f"{FOLIAGE_ROOT}/Meshes"
    task.destination_name = name
    task.automated = task.replace_existing = task.replace_existing_settings = True
    task.save = False
    task.options = options
    ASSETS.import_asset_tasks([task])

    mesh = EDIT.load_asset(f"{FOLIAGE_ROOT}/Meshes/{name}")
    if not isinstance(mesh, unreal.StaticMesh):
        raise RuntimeError(f"Failed to import {name}")
    for i, entry in enumerate(mesh.get_editor_property("static_materials")):
        slot = str(entry.get_editor_property("material_slot_name"))
        mesh.set_material(i, slot_mats.get(slot, fallback_mat))
    ns = mesh.get_editor_property("nanite_settings")
    ns.set_editor_property("enabled", True)
    try:
        ns.set_editor_property("shape_preservation", unreal.NaniteShapePreservation.PRESERVE_AREA)
    except Exception:
        pass
    mesh.set_editor_property("nanite_settings", ns)
    EDIT.save_loaded_asset(mesh, only_if_is_dirty=False)
    box = mesh.get_bounding_box()
    size = box.max - box.min
    unreal.log(f"Imported Nanite foliage {name}: {mesh.get_num_triangles(0)} tris, {size.x:.0f}x{size.y:.0f}x{size.z:.0f} cm")


def inspect_scoreboard_bounds():
    sb = EDIT.load_asset("/Game/Ashfield/Stadium/Meshes/SM_Stadium_Scoreboard")
    if isinstance(sb, unreal.StaticMesh):
        box = sb.get_bounding_box()
        unreal.log(f"SM_Stadium_Scoreboard bounds: min=({box.min.x:.1f}, {box.min.y:.1f}, {box.min.z:.1f}) "
                   f"max=({box.max.x:.1f}, {box.max.y:.1f}, {box.max.z:.1f})")
    plane = EDIT.load_asset("/Engine/BasicShapes/Plane")
    if isinstance(plane, unreal.StaticMesh):
        pbox = plane.get_bounding_box()
        unreal.log(f"BasicShapes/Plane bounds: min=({pbox.min.x:.1f}, {pbox.min.y:.1f}, {pbox.min.z:.1f}) "
                   f"max=({pbox.max.x:.1f}, {pbox.max.y:.1f}, {pbox.max.z:.1f})")


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.JPG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous(
        [TURF_ROOT, GRASS_ROOT, FOLIAGE_ROOT, "/Game/Ashfield/Stadium/Meshes"], True)

    inspect_scoreboard_bounds()

    # 1. Turf 3D material + tufts + live props materials + scoreboard screen quad
    turf_mat = build_turf_clump_material()
    sb_mat = build_scoreboard_live_material()
    build_turf_divot_material()
    build_net_dust_material()

    for fbx_name in ("SM_TurfClump_A.fbx", "SM_TurfClump_B.fbx"):
        import_turf_mesh(GRASS_BUILD / fbx_name, turf_mat)
    sb_screen_fbx = GRASS_BUILD / "SM_ScoreboardScreen.fbx"
    if sb_screen_fbx.exists():
        import_turf_mesh(sb_screen_fbx, sb_mat)

    # 2. Additional 3 CC0 woodland species (leave existing SM_Tree_Broadleaf_A/B untouched!)
    tdir = FOLIAGE_BUILD / "Textures"
    tdest = f"{FOLIAGE_ROOT}/Textures"
    tex = {
        "c_bark_bc": import_tex(tdir / "T_TreeC_Bark_BC.jpg", tdest, "color"),
        "c_br_bc": import_tex(tdir / "T_TreeC_Branch_BC.png", tdest, "color"),
        "c_br_n": import_tex(tdir / "T_TreeC_Branch_N.png", tdest, "normal"),
        "c_br_r": import_tex(tdir / "T_TreeC_Branch_R.png", tdest, "mask"),
        "c_lf_bc": import_tex(tdir / "T_TreeC_Leaf_BC.png", tdest, "color"),
        "c_lf_n": import_tex(tdir / "T_TreeC_Leaf_N.png", tdest, "normal"),
        "c_lf_r": import_tex(tdir / "T_TreeC_Leaf_R.png", tdest, "mask"),
        "c_lf_a": import_tex(tdir / "T_TreeC_Leaf_A.png", tdest, "mask"),
        "con_br_bc": import_tex(tdir / "T_Conifer_Branch_BC.png", tdest, "color"),
        "con_br_n": import_tex(tdir / "T_Conifer_Branch_N.png", tdest, "normal"),
        "con_br_r": import_tex(tdir / "T_Conifer_Branch_R.png", tdest, "mask"),
        "con_nd_bc": import_tex(tdir / "T_Conifer_Needle_BC.png", tdest, "color"),
        "con_nd_n": import_tex(tdir / "T_Conifer_Needle_N.png", tdest, "normal"),
        "con_nd_r": import_tex(tdir / "T_Conifer_Needle_R.png", tdest, "mask"),
        "con_nd_a": import_tex(tdir / "T_Conifer_Needle_A.png", tdest, "mask"),
        "fern_bc": import_tex(tdir / "T_Fern_Leaf_BC.jpg", tdest, "color"),
        "fern_n": import_tex(tdir / "T_Fern_Leaf_N.png", tdest, "normal"),
        "fern_r": import_tex(tdir / "T_Fern_Leaf_R.png", tdest, "mask"),
        "fern_a": import_tex(tdir / "T_Fern_Leaf_A.png", tdest, "mask"),
    }

    mats_c = {
        "TreeC_Bark": build_bark_mat("M_TreeC_Bark", tex["c_bark_bc"], tint=(0.58, 0.54, 0.48)),
        "TreeC_Branch": build_bark_mat("M_TreeC_Branch", tex["c_br_bc"], tex["c_br_n"], tex["c_br_r"], tint=(0.60, 0.56, 0.50)),
        "TreeC_Leaf": build_foliage_leaf_mat("M_TreeC_Leaf", tex["c_lf_bc"], tex["c_lf_n"], tex["c_lf_r"], tex["c_lf_a"],
                                             tint_a=(0.35, 0.47, 0.22), tint_b=(0.56, 0.64, 0.32), clip=0.36),
    }
    mats_conifer = {
        "Conifer_Branch": build_bark_mat("M_Conifer_Branch", tex["con_br_bc"], tex["con_br_n"], tex["con_br_r"], tint=(0.52, 0.44, 0.36)),
        "Conifer_Needle": build_foliage_leaf_mat("M_Conifer_Needle", tex["con_nd_bc"], tex["con_nd_n"], tex["con_nd_r"], tex["con_nd_a"],
                                                 tint_a=(0.18, 0.32, 0.20), tint_b=(0.30, 0.44, 0.28), clip=0.34),
    }
    mats_fern = {
        "Fern_Leaf": build_foliage_leaf_mat("M_Fern_Leaf", tex["fern_bc"], tex["fern_n"], tex["fern_r"], tex["fern_a"],
                                            tint_a=(0.24, 0.42, 0.16), tint_b=(0.44, 0.58, 0.26), clip=0.38),
    }

    import_foliage_mesh(FOLIAGE_BUILD / "Meshes" / "SM_Tree_Broadleaf_C.fbx", mats_c, mats_c["TreeC_Bark"])
    import_foliage_mesh(FOLIAGE_BUILD / "Meshes" / "SM_Tree_Conifer_A.fbx", mats_conifer, mats_conifer["Conifer_Branch"])
    import_foliage_mesh(FOLIAGE_BUILD / "Meshes" / "SM_Shrub_Fern_A.fbx", mats_fern, mats_fern["Fern_Leaf"])

    EDIT.save_directory(GRASS_ROOT, only_if_is_dirty=False)
    EDIT.save_directory(FOLIAGE_ROOT, only_if_is_dirty=False)
    unreal.log("ImportTurfAndFoliageAAA complete: 3D turf tufts, live props materials, and 3 extra CC0 woodland species imported.")


if __name__ == "__main__":
    main()
