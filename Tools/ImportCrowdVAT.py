"""Import the GPU VAT animated crowd kit and sideline cast assets into an isolated Unreal project.

Run inside UnrealEditor-Cmd via Tools\\Invoke-UnrealPython.ps1 against Saved\\Fleet\\W1F_Crowd\\Stage.uproject:

    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\ImportCrowdVAT.py -Project Saved\\Fleet\\W1F_Crowd\\Stage.uproject `
        -Env "ASHFIELD_VAT_BUILD=Saved\\Fleet\\W1F_Crowd\\Build" `
        -Show "LogPython|LogMaterial|LogShaderCompilers|Failed to compile|Error:|Fatal"

Produces under /Game/Ashfield/Crowd/VAT/:
  * Textures/T_CrowdVAT_Motion (64x16 linear uncompressed motion LUT)
  * Materials/M_SpectatorVAT + MI_SpectatorVAT_* (non-Nanite ISM GPU VAT shader + instances)
  * Materials/M_SidelineRole + MI_Sideline_* (4K-atlas role-tinted sideline cast materials)
  * Materials/M_UmpireFlag + MI_UmpireFlag_White / _Green + M_SidelineProp
  * Meshes/SM_SpectatorVAT_* (8 non-Nanite 3-LOD meshes)
  * Meshes/SM_Sideline_FlagPole, SM_Sideline_FlagCloth, SM_Sideline_Tripod, SM_Sideline_BroadcastCamera
"""

import json
import os
from pathlib import Path

import unreal

REPO = Path(__file__).resolve().parent.parent
CROWD_TEX_ROOT = "/Game/Ashfield/Crowd/Textures"
ROOT = "/Game/Ashfield/Crowd/VAT"
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary
MAT = unreal.MaterialEditingLibrary
SM_SUB = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem) or unreal.StaticMeshEditorSubsystem.get_default_object()
S = unreal.MaterialSamplerType
TC = unreal.TextureCompressionSettings
MP = unreal.MaterialProperty

PALETTE_HLSL = """
float r = Seed;
float4 seeds = frac(sin(r * float4(12.99, 20.29, 27.59, 34.89) + float4(78.23, 156.47, 234.70, 312.93)) * 43758.55);
float county = step(1.0 - CountyShare, frac(r * 5.61));
float3 top = Palette.SampleLevel(PaletteSampler, float2(seeds.x, (2.5 + 2.0 * county) / 16.0), 0).rgb;
float3 accent = Palette.SampleLevel(PaletteSampler, float2(seeds.x, (3.5 + 2.0 * county) / 16.0), 0).rgb;
float3 skin = Palette.SampleLevel(PaletteSampler, float2(lerp(SkinRange.x, SkinRange.y, seeds.y), 0.5 / 16.0), 0).rgb;
float3 hair = Palette.SampleLevel(PaletteSampler, float2(lerp(HairRange.x, HairRange.y, seeds.z), 1.5 / 16.0), 0).rgb;
float3 trousers = Palette.SampleLevel(PaletteSampler, float2(seeds.w, 6.5 / 16.0), 0).rgb;
float remaining = saturate(1.0 - TopMask - dot(Masks, float4(1.0, 1.0, 1.0, 1.0)));
return Colour * (remaining + (TopMask * top + Masks.r * accent + Masks.b * hair + Masks.a * trousers) / 0.74
                 + Masks.g * skin / float3(0.5428, 0.2747, 0.1878));
"""

VAT_WPO_HLSL = """
float h = saturate(RigUV.x * 1.4);
float sideX = (RigUV.y - 0.5) * 2.0;
float armW = Weights.g;
float torsoW = Weights.b;
float headW = HeadMask;

float bodyAnchor = smoothstep(0.04, 0.28, h);
float torsoMask = torsoW * bodyAnchor;
float armMask = armW * smoothstep(0.08, 0.25, h);

float h1 = frac(sin(Seed * 78.233 + 12.989) * 43758.5453);
float h2 = frac(sin(Seed * 193.41 + 47.113) * 28461.1731);
float rate = lerp(0.19, 0.27, h1);
float uBase = frac(Seed + Seconds * rate);
float uCheer = frac(Seed * 0.37 + Seconds * lerp(0.32, 0.42, h2));

float rawDist = abs(WorldPos.x - WaveOriginX);
float blockDist = lerp(rawDist, floor(rawDist / 800.0) * 800.0, 0.45);
float waveEnv = 0.0;
if (WaveElapsed >= 0.0)
{
    float front = WaveElapsed * 5200.0;
    float d = (front - blockDist) / 2800.0;
    float crest = saturate(1.0 - abs(d - 0.5) * 1.45) * step(0.0, front - blockDist + 900.0);
    waveEnv = saturate(0.35 + 0.85 * crest);
}
else
{
    float travel = frac(Seconds * 0.32 - blockDist / 16500.0);
    float crest = pow(saturate(sin(travel * 3.14159265)), 1.5);
    waveEnv = saturate(0.38 + 0.78 * crest);
}
float excite = saturate(Excitement) * waveEnv;

float zeroBias = 128.0 / 255.0;
float normScale = 255.0 / 127.0;

float seatedClapShare = step(0.66, h2);
float baseRow0 = lerp(lerp(0.0, 4.0, seatedClapShare), 8.0, saturate(IsStanding));

float4 bTorso = (MotionLUT.SampleLevel(MotionLUTSampler, float2(uBase, (baseRow0 + 0.5) / 16.0), 0) - zeroBias) * normScale;
float4 bArms  = (MotionLUT.SampleLevel(MotionLUTSampler, float2(uBase, (baseRow0 + 1.5) / 16.0), 0) - zeroBias) * normScale;
float4 bHead  = (MotionLUT.SampleLevel(MotionLUTSampler, float2(uBase, (baseRow0 + 2.5) / 16.0), 0) - zeroBias) * normScale;
float4 bWave  = (MotionLUT.SampleLevel(MotionLUTSampler, float2(uBase, (baseRow0 + 3.5) / 16.0), 0) - zeroBias) * normScale;

float4 cTorso = (MotionLUT.SampleLevel(MotionLUTSampler, float2(uCheer, 12.5 / 16.0), 0) - zeroBias) * normScale;
float4 cArms  = (MotionLUT.SampleLevel(MotionLUTSampler, float2(uCheer, 13.5 / 16.0), 0) - zeroBias) * normScale;
float4 cHead  = (MotionLUT.SampleLevel(MotionLUTSampler, float2(uCheer, 14.5 / 16.0), 0) - zeroBias) * normScale;
float4 cWave  = (MotionLUT.SampleLevel(MotionLUTSampler, float2(uCheer, 15.5 / 16.0), 0) - zeroBias) * normScale;

float4 torso = lerp(bTorso, cTorso, excite);
float4 arms  = lerp(bArms,  cArms,  excite);
float4 head  = lerp(bHead,  cHead,  excite);
float4 wave  = lerp(bWave,  cWave,  excite);

float3 disp = float3(0.0, 0.0, 0.0);

float swayAmp = lerp(2.2, 3.6, saturate(IsStanding)) + 1.8 * excite;
float leanAmp = 3.2 + 2.6 * excite;
disp.x += torso.x * swayAmp * torsoMask;
disp.y += torso.y * leanAmp * torsoMask + torso.w * sideX * 1.8 * torsoMask;
disp.z += torso.z * (1.2 + 2.2 * excite) * torsoMask;

float clapPull = max(0.0, arms.x) * (4.8 + 1.5 * excite);
disp.x += (-sideX * clapPull + arms.w * (1.6 + 3.8 * excite)) * armMask;
disp.y += arms.y * (2.2 + 2.4 * excite) * armMask;
disp.z += (arms.z * (2.6 + 8.5 * excite) + max(0.0, wave.w) * 4.5 * excite) * armMask;

disp.x += head.z * 0.9 * headW;
disp.y += (head.x * sideX * 2.1 + head.y * 1.1) * headW;
disp.z += head.y * 0.8 * headW;

float jumpMask = lerp(smoothstep(0.02, 0.20, h), 0.35 + 0.65 * smoothstep(0.0, 0.18, h), saturate(IsStanding));
float riseCm = lerp(12.5, 15.5, saturate(IsStanding));
disp.x += wave.y * 2.2 * excite * bodyAnchor;
disp.y += wave.x * 2.8 * excite * bodyAnchor;
disp.z += max(0.0, wave.z) * riseCm * excite * jumpMask;

return disp * MotionScale;
"""

SIDELINE_ROLE_HLSL = """
float remaining = saturate(1.0 - TopMask - dot(Masks, float4(1.0, 1.0, 1.0, 1.0)));
float3 tint = remaining
    + (TopMask * TopColor + Masks.r * AccentColor + Masks.b * HairColor + Masks.a * TrousersColor) / 0.74
    + Masks.g * SkinColor / float3(0.5428, 0.2747, 0.1878);
return saturate(Colour * tint);
"""

SIDELINE_IDLE_WPO_HLSL = """
float h = saturate(RigUV.x * 1.4);
float anchor = smoothstep(0.08, 0.35, h);
float ph = Seconds * 1.45 + PhaseOffset;
float3 d = float3(
    sin(ph * 0.72) * 0.85 * Weights.b,
    cos(ph * 0.54) * 0.70 * Weights.b,
    sin(ph * 1.35) * 0.45 * Weights.b + sin(ph * 0.95 + 1.1) * 0.55 * Weights.g
);
return d * anchor * IdleAmplitude;
"""

FLAG_CLOTH_WPO_HLSL = """
float pin = saturate(ClothUV.x);
float pinSq = pin * pin;
float p = Seconds * WaveSpeed - ClothUV.x * 7.8 + ClothUV.y * 2.1 + PhaseOffset;
float rippleY = (sin(p) * 5.2 + sin(p * 1.9 + 0.8) * 1.9) * pin * WaveIntensity;
float flutterZ = (cos(p * 0.85) * 2.1 - 1.2 * pin) * pinSq * WaveIntensity;
float pullX = -0.35 * abs(sin(p)) * pinSq * WaveIntensity;
return float3(pullX, rippleY, flutterZ);
"""


def srgb_to_linear(r, g, b):
    def c(v):
        return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4
    return unreal.LinearColor(c(r), c(g), c(b), 1.0)


def get_or_create_asset(cls, factory, subdir, name):
    dest = f"{ROOT}/{subdir}"
    path = f"{dest}/{name}"
    if EDIT.does_asset_exist(path):
        asset = EDIT.load_asset(path)
        if isinstance(asset, cls):
            return asset
        EDIT.delete_asset(path)
    asset = ASSETS.create_asset(name, dest, cls, factory())
    if not isinstance(asset, cls):
        raise RuntimeError(f"Could not create {path}")
    return asset


def import_file(path, subdir, dest_name=None, options=None):
    name = dest_name or Path(path).stem
    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = f"{ROOT}/{subdir}"
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False
    if options is not None:
        task.options = options
    ASSETS.import_asset_tasks([task])
    asset = EDIT.load_asset(f"{ROOT}/{subdir}/{name}")
    if not asset:
        raise RuntimeError(f"Asset failed to import: {path} -> {ROOT}/{subdir}/{name}")
    return asset


def load_shared_crowd_textures():
    unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous([CROWD_TEX_ROOT], True)
    tex = {}
    for key in ("BC", "N", "M", "ORM", "Palette"):
        asset = unreal.load_asset(f"{CROWD_TEX_ROOT}/T_Spectator_{key}.T_Spectator_{key}")
        if not isinstance(asset, unreal.Texture2D):
            raise RuntimeError(f"Missing shared crowd texture: {CROWD_TEX_ROOT}/T_Spectator_{key}")
        tex[key] = asset
    return tex


def import_motion_lut(path):
    tex = import_file(path, "Textures", "T_CrowdVAT_Motion")
    if (tex.blueprint_get_size_x(), tex.blueprint_get_size_y()) != (64, 16):
        raise RuntimeError(f"T_CrowdVAT_Motion must be 64x16, got {tex.blueprint_get_size_x()}x{tex.blueprint_get_size_y()}")
    tex.set_editor_property("srgb", False)
    tex.set_editor_property("compression_settings", TC.TC_VECTOR_DISPLACEMENTMAP)
    tex.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
    tex.set_editor_property("never_stream", True)
    tex.set_editor_property("filter", unreal.TextureFilter.TF_BILINEAR)
    tex.set_editor_property("address_x", unreal.TextureAddress.TA_WRAP)
    tex.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
    EDIT.save_loaded_asset(tex, only_if_is_dirty=False)
    return tex


def _node(material, kind, x, y, **props):
    expr = MAT.create_material_expression(material, kind, x, y)
    for k, v in props.items():
        expr.set_editor_property(k, v)
    return expr


def _wire(source, target, param):
    expr, pin = source if isinstance(source, tuple) else (source, "")
    if not MAT.connect_material_expressions(expr, pin, target, param):
        raise RuntimeError(f"Shader connection failed -> {target.get_name()}.{param}")


def _custom(material, code, inputs, x, y, desc=""):
    expr = _node(
        material,
        unreal.MaterialExpressionCustom,
        x,
        y,
        code=code,
        output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        description=desc,
    )
    custom_inputs = []
    for name in inputs:
        item = unreal.CustomInput()
        item.set_editor_property("input_name", name)
        custom_inputs.append(item)
    expr.set_editor_property("inputs", custom_inputs)
    for key, value in inputs.items():
        _wire(value, expr, key)
    return expr


def _local_to_world(material, local_vec, x, y):
    xform = _node(
        material,
        unreal.MaterialExpressionTransform,
        x,
        y,
        transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL,
        transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD,
    )
    _wire(local_vec, xform, "")
    return xform


def _verify_compiled(material):
    MAT.recompile_material(material)
    expr_count = MAT.get_num_material_expressions(material)
    stats = MAT.get_statistics(material)
    vs_inst = stats.num_vertex_shader_instructions
    ps_inst = stats.num_pixel_shader_instructions
    unreal.log(
        f"Built {material.get_name()}: expressions={expr_count}, VS={vs_inst}, PS={ps_inst}, "
        f"samplers={stats.num_pixel_texture_samples}"
    )
    if expr_count <= 0:
        raise RuntimeError(f"Material {material.get_name()} has no expressions")
    EDIT.save_loaded_asset(material, only_if_is_dirty=False)


def build_spectator_vat_master(tex, motion_lut):
    material = get_or_create_asset(unreal.Material, unreal.MaterialFactoryNew, "Materials", "M_SpectatorVAT")
    material.set_editor_property("used_with_instanced_static_meshes", True)
    material.set_editor_property("used_with_nanite", False)
    material.set_editor_property("two_sided", False)
    MAT.delete_all_material_expressions(material)

    def tex2d(key, sampler, y):
        return _node(
            material,
            unreal.MaterialExpressionTextureSampleParameter2D,
            -950,
            y,
            parameter_name=key,
            texture=tex[key],
            sampler_type=sampler,
        )

    def scalar(name, value, x, y):
        return _node(material, unreal.MaterialExpressionScalarParameter, x, y, parameter_name=name, default_value=float(value))

    # --- Surface PBR + Palette (reusing exact calibrated 4K crowd atlas and .74 calm normalization) ---
    bc = tex2d("BC", S.SAMPLERTYPE_COLOR, -220)
    masks = tex2d("M", S.SAMPLERTYPE_MASKS, 40)
    orm = tex2d("ORM", S.SAMPLERTYPE_MASKS, 300)
    normal = tex2d("N", S.SAMPLERTYPE_NORMAL, 560)
    palette = _node(
        material,
        unreal.MaterialExpressionTextureObjectParameter,
        -950,
        820,
        parameter_name="Palette",
        texture=tex["Palette"],
        sampler_type=S.SAMPLERTYPE_COLOR,
    )
    seed = _node(material, unreal.MaterialExpressionPerInstanceRandom, -620, -140)
    vc = _node(material, unreal.MaterialExpressionVertexColor, -620, 440)

    skin_range = _node(
        material,
        unreal.MaterialExpressionVectorParameter,
        -620,
        60,
        parameter_name="SkinRange",
        default_value=unreal.LinearColor(0.0, 0.34, 0.0, 0.0),
    )
    hair_range = _node(
        material,
        unreal.MaterialExpressionVectorParameter,
        -620,
        240,
        parameter_name="HairRange",
        default_value=unreal.LinearColor(0.0, 0.62, 0.0, 0.0),
    )

    color = _custom(
        material,
        PALETTE_HLSL,
        dict(
            Colour=(bc, "RGB"),
            TopMask=(bc, "A"),
            Masks=(masks, "RGBA"),
            Palette=palette,
            Seed=seed,
            CountyShare=scalar("CountyShare", 0.15, -620, -40),
            SkinRange=(skin_range, "RGB"),
            HairRange=(hair_range, "RGB"),
        ),
        -80,
        -120,
        desc="CrowdPalette",
    )

    occlusion = _node(material, unreal.MaterialExpressionMultiply, -40, 340)
    _wire((orm, "R"), occlusion, "A")
    _wire((vc, "R"), occlusion, "B")

    # --- GPU VAT Vertex Animation (Local -> World) ---
    lut_obj = _node(
        material,
        unreal.MaterialExpressionTextureObjectParameter,
        -950,
        1120,
        parameter_name="MotionLUT",
        texture=motion_lut,
        sampler_type=S.SAMPLERTYPE_LINEAR_COLOR,
    )
    rig_uv = _node(material, unreal.MaterialExpressionTextureCoordinate, -620, 1080, coordinate_index=1)
    world_pos = _node(material, unreal.MaterialExpressionWorldPosition, -620, 1180)
    time_node = _node(material, unreal.MaterialExpressionTime, -620, 1280)

    local_wpo = _custom(
        material,
        VAT_WPO_HLSL,
        dict(
            MotionLUT=lut_obj,
            Weights=(vc, ""),
            HeadMask=(vc, "A"),
            RigUV=rig_uv,
            WorldPos=world_pos,
            Seed=seed,
            Seconds=time_node,
            Excitement=scalar("Excitement", 0.0, -620, 1380),
            WaveOriginX=scalar("WaveOriginX", 7250.0, -620, 1460),
            WaveElapsed=scalar("WaveElapsed", -1.0, -620, 1540),
            IsStanding=scalar("IsStanding", 0.0, -620, 1620),
            MotionScale=scalar("MotionScale", 1.0, -620, 1700),
        ),
        -80,
        1260,
        desc="CrowdVAT_LocalWPO",
    )
    world_wpo = _local_to_world(material, local_wpo, 180, 1260)

    for src, prop in (
        (color, MP.MP_BASE_COLOR),
        ((normal, "RGB"), MP.MP_NORMAL),
        (occlusion, MP.MP_AMBIENT_OCCLUSION),
        ((orm, "G"), MP.MP_ROUGHNESS),
        ((orm, "B"), MP.MP_METALLIC),
        (world_wpo, MP.MP_WORLD_POSITION_OFFSET),
    ):
        expr, pin = src if isinstance(src, tuple) else (src, "")
        if not MAT.connect_material_property(expr, pin, prop):
            raise RuntimeError(f"M_SpectatorVAT property failed: {prop}")

    _verify_compiled(material)
    return material


def build_sideline_role_master(tex):
    """4K-atlas spectator material with explicit role colour parameters (white umpire coat, black referee, hi-vis bibs)."""
    material = get_or_create_asset(unreal.Material, unreal.MaterialFactoryNew, "Materials", "M_SidelineRole")
    material.set_editor_property("used_with_instanced_static_meshes", True)
    material.set_editor_property("used_with_nanite", False)
    MAT.delete_all_material_expressions(material)

    def tex2d(key, sampler, y):
        return _node(
            material,
            unreal.MaterialExpressionTextureSampleParameter2D,
            -920,
            y,
            parameter_name=key,
            texture=tex[key],
            sampler_type=sampler,
        )

    def vec(name, color, y):
        return _node(material, unreal.MaterialExpressionVectorParameter, -600, y, parameter_name=name, default_value=color)

    def scalar(name, val, y):
        return _node(material, unreal.MaterialExpressionScalarParameter, -600, y, parameter_name=name, default_value=float(val))

    bc = tex2d("BC", S.SAMPLERTYPE_COLOR, -220)
    masks = tex2d("M", S.SAMPLERTYPE_MASKS, 40)
    orm = tex2d("ORM", S.SAMPLERTYPE_MASKS, 300)
    normal = tex2d("N", S.SAMPLERTYPE_NORMAL, 560)
    vc = _node(material, unreal.MaterialExpressionVertexColor, -600, 740)

    color = _custom(
        material,
        SIDELINE_ROLE_HLSL,
        dict(
            Colour=(bc, "RGB"),
            TopMask=(bc, "A"),
            Masks=(masks, "RGBA"),
            TopColor=(vec("TopColor", srgb_to_linear(0.92, 0.93, 0.91), -240), "RGB"),
            AccentColor=(vec("AccentColor", srgb_to_linear(0.86, 0.87, 0.84), -60), "RGB"),
            TrousersColor=(vec("TrousersColor", srgb_to_linear(0.11, 0.12, 0.14), 120), "RGB"),
            SkinColor=(vec("SkinColor", srgb_to_linear(0.84, 0.65, 0.54), 300), "RGB"),
            HairColor=(vec("HairColor", srgb_to_linear(0.24, 0.18, 0.14), 480), "RGB"),
        ),
        -80,
        -60,
        desc="SidelineRoleColor",
    )

    occlusion = _node(material, unreal.MaterialExpressionMultiply, -40, 340)
    _wire((orm, "R"), occlusion, "A")
    _wire((vc, "R"), occlusion, "B")

    # Gentle breathing / idle sway so sideline officials and managers feel alive.
    rig_uv = _node(material, unreal.MaterialExpressionTextureCoordinate, -600, 960, coordinate_index=1)
    time_node = _node(material, unreal.MaterialExpressionTime, -600, 1060)
    local_wpo = _custom(
        material,
        SIDELINE_IDLE_WPO_HLSL,
        dict(
            Weights=(vc, ""),
            RigUV=rig_uv,
            Seconds=time_node,
            IdleAmplitude=scalar("IdleAmplitude", 1.0, 1140),
            PhaseOffset=scalar("PhaseOffset", 0.0, 1220),
        ),
        -80,
        1040,
        desc="SidelineIdleBreath",
    )
    world_wpo = _local_to_world(material, local_wpo, 180, 1040)

    for src, prop in (
        (color, MP.MP_BASE_COLOR),
        ((normal, "RGB"), MP.MP_NORMAL),
        (occlusion, MP.MP_AMBIENT_OCCLUSION),
        ((orm, "G"), MP.MP_ROUGHNESS),
        ((orm, "B"), MP.MP_METALLIC),
        (world_wpo, MP.MP_WORLD_POSITION_OFFSET),
    ):
        expr, pin = src if isinstance(src, tuple) else (src, "")
        if not MAT.connect_material_property(expr, pin, prop):
            raise RuntimeError(f"M_SidelineRole property failed: {prop}")

    _verify_compiled(material)
    return material


def build_sideline_role_instances(role_master):
    presets = {
        "MI_Sideline_Umpire": dict(
            TopColor=srgb_to_linear(0.94, 0.95, 0.93),
            AccentColor=srgb_to_linear(0.88, 0.90, 0.88),
            TrousersColor=srgb_to_linear(0.11, 0.12, 0.14),
            SkinColor=srgb_to_linear(0.84, 0.66, 0.56),
            HairColor=srgb_to_linear(0.68, 0.67, 0.64),
            IdleAmplitude=0.85,
        ),
        "MI_Sideline_Referee": dict(
            TopColor=srgb_to_linear(0.055, 0.060, 0.068),
            AccentColor=srgb_to_linear(0.84, 0.85, 0.83),
            TrousersColor=srgb_to_linear(0.045, 0.048, 0.055),
            SkinColor=srgb_to_linear(0.82, 0.62, 0.50),
            HairColor=srgb_to_linear(0.16, 0.12, 0.10),
            IdleAmplitude=0.65,
        ),
        "MI_Sideline_ManagerHome": dict(
            TopColor=srgb_to_linear(0.13, 0.39, 0.48),
            AccentColor=srgb_to_linear(0.95, 0.67, 0.15),
            TrousersColor=srgb_to_linear(0.09, 0.11, 0.15),
            SkinColor=srgb_to_linear(0.85, 0.66, 0.54),
            HairColor=srgb_to_linear(0.32, 0.24, 0.18),
            IdleAmplitude=1.0,
        ),
        "MI_Sideline_ManagerAway": dict(
            TopColor=srgb_to_linear(0.60, 0.17, 0.14),
            AccentColor=srgb_to_linear(0.92, 0.86, 0.72),
            TrousersColor=srgb_to_linear(0.10, 0.11, 0.13),
            SkinColor=srgb_to_linear(0.81, 0.61, 0.49),
            HairColor=srgb_to_linear(0.18, 0.14, 0.11),
            IdleAmplitude=1.0,
        ),
        "MI_Sideline_SubHomeBib": dict(
            TopColor=srgb_to_linear(0.82, 0.96, 0.12),
            AccentColor=srgb_to_linear(0.13, 0.39, 0.48),
            TrousersColor=srgb_to_linear(0.10, 0.13, 0.17),
            SkinColor=srgb_to_linear(0.84, 0.64, 0.52),
            HairColor=srgb_to_linear(0.24, 0.17, 0.12),
            IdleAmplitude=0.95,
        ),
        "MI_Sideline_SubAwayBib": dict(
            TopColor=srgb_to_linear(0.98, 0.38, 0.05),
            AccentColor=srgb_to_linear(0.60, 0.17, 0.14),
            TrousersColor=srgb_to_linear(0.10, 0.11, 0.14),
            SkinColor=srgb_to_linear(0.79, 0.58, 0.46),
            HairColor=srgb_to_linear(0.15, 0.11, 0.09),
            IdleAmplitude=0.95,
        ),
        "MI_Sideline_CameraOp": dict(
            TopColor=srgb_to_linear(0.14, 0.16, 0.19),
            AccentColor=srgb_to_linear(0.88, 0.64, 0.12),
            TrousersColor=srgb_to_linear(0.10, 0.12, 0.15),
            SkinColor=srgb_to_linear(0.83, 0.63, 0.52),
            HairColor=srgb_to_linear(0.20, 0.15, 0.12),
            IdleAmplitude=0.60,
        ),
        "MI_Sideline_Official": dict(
            TopColor=srgb_to_linear(0.11, 0.15, 0.24),
            AccentColor=srgb_to_linear(0.88, 0.89, 0.87),
            TrousersColor=srgb_to_linear(0.09, 0.10, 0.12),
            SkinColor=srgb_to_linear(0.85, 0.66, 0.55),
            HairColor=srgb_to_linear(0.54, 0.52, 0.49),
            IdleAmplitude=0.70,
        ),
    }
    created = {}
    for name, params in presets.items():
        inst = get_or_create_asset(unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew, "Materials", name)
        MAT.set_material_instance_parent(inst, role_master)
        for key, value in params.items():
            if isinstance(value, unreal.LinearColor):
                MAT.set_material_instance_vector_parameter_value(inst, key, value)
            else:
                MAT.set_material_instance_scalar_parameter_value(inst, key, float(value))
        MAT.update_material_instance(inst)
        EDIT.save_loaded_asset(inst, only_if_is_dirty=False)
        created[name] = inst
    return created


def build_umpire_flag_materials():
    material = get_or_create_asset(unreal.Material, unreal.MaterialFactoryNew, "Materials", "M_UmpireFlag")
    material.set_editor_property("two_sided", True)
    material.set_editor_property("used_with_nanite", False)
    MAT.delete_all_material_expressions(material)

    flag_col = _node(
        material,
        unreal.MaterialExpressionVectorParameter,
        -520,
        -120,
        parameter_name="FlagColor",
        default_value=srgb_to_linear(0.94, 0.95, 0.92),
    )
    rough = _node(material, unreal.MaterialExpressionScalarParameter, -520, 80, parameter_name="Roughness", default_value=0.78)
    uv0 = _node(material, unreal.MaterialExpressionTextureCoordinate, -520, 260, coordinate_index=0)
    time_node = _node(material, unreal.MaterialExpressionTime, -520, 360)
    wave_int = _node(material, unreal.MaterialExpressionScalarParameter, -520, 440, parameter_name="WaveIntensity", default_value=0.35)
    wave_spd = _node(material, unreal.MaterialExpressionScalarParameter, -520, 520, parameter_name="WaveSpeed", default_value=5.8)
    phase = _node(material, unreal.MaterialExpressionScalarParameter, -520, 600, parameter_name="PhaseOffset", default_value=0.0)

    local_wpo = _custom(
        material,
        FLAG_CLOTH_WPO_HLSL,
        dict(ClothUV=uv0, Seconds=time_node, WaveIntensity=wave_int, WaveSpeed=wave_spd, PhaseOffset=phase),
        -120,
        360,
        desc="UmpireFlagClothWave",
    )
    world_wpo = _local_to_world(material, local_wpo, 160, 360)

    MAT.connect_material_property(flag_col, "RGB", MP.MP_BASE_COLOR)
    MAT.connect_material_property(rough, "", MP.MP_ROUGHNESS)
    MAT.connect_material_property(world_wpo, "", MP.MP_WORLD_POSITION_OFFSET)
    _verify_compiled(material)

    white = get_or_create_asset(unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew, "Materials", "MI_UmpireFlag_White")
    MAT.set_material_instance_parent(white, material)
    MAT.set_material_instance_vector_parameter_value(white, "FlagColor", srgb_to_linear(0.95, 0.96, 0.94))
    MAT.set_material_instance_scalar_parameter_value(white, "WaveIntensity", 0.35)
    MAT.update_material_instance(white)
    EDIT.save_loaded_asset(white, only_if_is_dirty=False)

    green = get_or_create_asset(unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew, "Materials", "MI_UmpireFlag_Green")
    MAT.set_material_instance_parent(green, material)
    MAT.set_material_instance_vector_parameter_value(green, "FlagColor", srgb_to_linear(0.06, 0.50, 0.16))
    MAT.set_material_instance_scalar_parameter_value(green, "WaveIntensity", 0.35)
    MAT.update_material_instance(green)
    EDIT.save_loaded_asset(green, only_if_is_dirty=False)
    return material, white, green


def build_prop_material():
    material = get_or_create_asset(unreal.Material, unreal.MaterialFactoryNew, "Materials", "M_SidelineProp")
    material.set_editor_property("used_with_nanite", False)
    MAT.delete_all_material_expressions(material)

    vc = _node(material, unreal.MaterialExpressionVertexColor, -520, -100)
    tint = _node(
        material,
        unreal.MaterialExpressionVectorParameter,
        -520,
        80,
        parameter_name="TintColor",
        default_value=unreal.LinearColor(1.0, 1.0, 1.0, 1.0),
    )
    mul = _node(material, unreal.MaterialExpressionMultiply, -200, -40)
    _wire((vc, ""), mul, "A")
    _wire((tint, ""), mul, "B")
    rough = _node(material, unreal.MaterialExpressionScalarParameter, -520, 260, parameter_name="Roughness", default_value=0.42)
    metal = _node(material, unreal.MaterialExpressionScalarParameter, -520, 340, parameter_name="Metallic", default_value=0.25)

    MAT.connect_material_property(mul, "", MP.MP_BASE_COLOR)
    MAT.connect_material_property(rough, "", MP.MP_ROUGHNESS)
    MAT.connect_material_property(metal, "", MP.MP_METALLIC)
    _verify_compiled(material)
    return material


def fbx_static_options():
    options = unreal.FbxImportUI()
    options.automated_import_should_detect_type = False
    options.import_materials = False
    options.import_textures = False
    options.mesh_type_to_import = unreal.FBXImportType.FBXIT_STATIC_MESH
    data = options.static_mesh_import_data
    data.set_editor_property("build_nanite", False)
    data.set_editor_property("auto_generate_collision", False)
    data.set_editor_property("vertex_color_import_option", unreal.VertexColorImportOption.REPLACE)
    data.set_editor_property("generate_lightmap_u_vs", False)
    data.set_editor_property("combine_meshes", True)
    return options


def import_vat_meshes(build_dir, palette_doc, vat_master):
    options = fbx_static_options()
    instances = {}

    for entry in palette_doc["meshes"]:
        mi_name = entry["material_instance"]
        if mi_name not in instances:
            inst = get_or_create_asset(unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew, "Materials", mi_name)
            MAT.set_material_instance_parent(inst, vat_master)
            MAT.set_material_instance_scalar_parameter_value(inst, "CountyShare", float(entry["county_share"]))
            MAT.set_material_instance_scalar_parameter_value(inst, "IsStanding", 0.0 if entry["seated"] else 1.0)
            MAT.set_material_instance_scalar_parameter_value(inst, "MotionScale", 1.0)
            for param, key in (("SkinRange", "skin_range"), ("HairRange", "hair_range")):
                lo, hi = entry[key]
                MAT.set_material_instance_vector_parameter_value(inst, param, unreal.LinearColor(float(lo), float(hi), 0.0, 0.0))
            MAT.update_material_instance(inst)
            EDIT.save_loaded_asset(inst, only_if_is_dirty=False)
            instances[mi_name] = inst

        lod_files = entry["lod_files"]
        mesh = import_file(build_dir / lod_files[0], "Meshes", entry["name"], options)

        # Enforce non-Nanite so HISM + WPO never triggers Nanite VSM page invalidation.
        nanite = mesh.get_editor_property("nanite_settings")
        nanite.set_editor_property("enabled", False)
        mesh.set_editor_property("nanite_settings", nanite)

        # Import explicit LOD1 & LOD2 FBX files (preserving UV0, UV1 VAT_Rig, and VertexColor).
        for lod_idx in (1, 2):
            lod_path = str((build_dir / lod_files[lod_idx]).resolve())
            imported_idx = SM_SUB.import_lod(mesh, lod_idx, lod_path)
            if imported_idx != lod_idx:
                raise RuntimeError(f"{entry['name']}: import_lod({lod_idx}) returned {imported_idx}")

        screen_sizes = [float(x) for x in entry.get("lod_screen_sizes", [1.0, 0.22, 0.08])]
        if not SM_SUB.set_lod_screen_sizes(mesh, screen_sizes):
            raise RuntimeError(f"{entry['name']}: failed to set LOD screen sizes")

        mesh.set_material(0, instances[mi_name])
        lod_count = SM_SUB.get_lod_count(mesh)
        if lod_count != 3:
            raise RuntimeError(f"{entry['name']}: expected 3 LODs, got {lod_count}")
        if mesh.get_editor_property("nanite_settings").get_editor_property("enabled"):
            raise RuntimeError(f"{entry['name']}: Nanite must be disabled for VAT crowd mesh")

        tri_counts = [mesh.get_num_triangles(i) for i in range(lod_count)]
        EDIT.save_loaded_asset(mesh, only_if_is_dirty=False)
        unreal.log(f"Imported non-Nanite VAT mesh {entry['name']}: LODs={lod_count} tris={tri_counts} MI={mi_name}")


def import_sideline_props(build_dir, prop_mat, white_flag_mat):
    options = fbx_static_options()
    specs = [
        ("SM_Sideline_FlagPole", prop_mat),
        ("SM_Sideline_FlagCloth", white_flag_mat),
        ("SM_Sideline_Tripod", prop_mat),
        ("SM_Sideline_BroadcastCamera", prop_mat),
    ]
    for name, mat in specs:
        fbx = build_dir / "Meshes" / f"{name}.fbx"
        mesh = import_file(fbx, "Meshes", name, options)
        nanite = mesh.get_editor_property("nanite_settings")
        nanite.set_editor_property("enabled", False)
        mesh.set_editor_property("nanite_settings", nanite)
        mesh.set_material(0, mat)
        EDIT.save_loaded_asset(mesh, only_if_is_dirty=False)
        unreal.log(f"Imported sideline prop {name}: tris={mesh.get_num_triangles(0)}")


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")

    raw_build = os.environ.get("ASHFIELD_VAT_BUILD", str(REPO / "Saved" / "Fleet" / "W1F_Crowd" / "Build"))
    build_dir = Path(raw_build)
    if not build_dir.is_absolute():
        build_dir = (REPO / build_dir).resolve()
    else:
        build_dir = build_dir.resolve()
    palette_doc = json.loads((build_dir / "crowd_vat_palette.json").read_text(encoding="utf-8"))

    shared_tex = load_shared_crowd_textures()
    motion_lut = import_motion_lut(build_dir / "Textures" / "T_CrowdVAT_Motion.png")

    vat_master = build_spectator_vat_master(shared_tex, motion_lut)
    import_vat_meshes(build_dir, palette_doc, vat_master)

    role_master = build_sideline_role_master(shared_tex)
    build_sideline_role_instances(role_master)
    _, white_flag_mat, _ = build_umpire_flag_materials()
    prop_mat = build_prop_material()
    import_sideline_props(build_dir, prop_mat, white_flag_mat)

    if not EDIT.save_directory(ROOT, only_if_is_dirty=False):
        raise RuntimeError(f"Could not save packages under {ROOT}")
    unreal.log(f"Ashfield Crowd VAT + Sideline Kit ready under {ROOT}")


if __name__ == "__main__":
    main()
