"""Upgrade T_Spectator_Palette and M_SpectatorVAT for crisp, photorealistic Irish match-day daylight crowds.

Run inside UnrealEditor-Cmd via Tools\\Invoke-UnrealPython.ps1 against an isolated stage project:

    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\UpgradeCrowdPhotoreal.py -Project Saved\\Fleet\\R1C\\S\\Stage.uproject `
        -Show "LogPython|LogMaterial|LogShaderCompilers|Failed to compile|Error:|Fatal"

Upgrades:
  1. /Game/Ashfield/Crowd/Textures/T_Spectator_Palette (128x16 point-sampled sRGB palette LUT):
     - Rebalanced Irish GAA match-day daylight separation: varied realistic county jerseys, crisp off-whites,
       rain jackets, washed denim, hoodies, slate/navy/burgundy/forest/mustard — calibrated cleanly to
       realistic PBR albedo 0.08..0.62 linear (never neon, never crushed black!).
  2. /Game/Ashfield/Crowd/VAT/Materials/M_SpectatorVAT (deleted & recreated cleanly) + all MI_SpectatorVAT_* reparented:
     - Upper-body-to-lower-body seating AO using UV1.x height + VertexColor.R AO
     - Softer realistic fabric roughness (0.78..0.90) with natural skin/hair response
     - Subtle grazing sky rim fill so seated rows separate crisply under the Main Stand roof
     - Preserves ALL VAT animation parameters (Excitement, WaveOriginX, WaveElapsed, MotionScale, IsStanding,
       CountyShare, SkinRange, HairRange) and used_with_nanite=False, used_with_instanced_static_meshes=True.
"""

import os
import random
import struct
import zlib
from pathlib import Path

import unreal

REPO = Path(__file__).resolve().parents[1]
CROWD_TEX_ROOT = "/Game/Ashfield/Crowd/Textures"
VAT_ROOT = "/Game/Ashfield/Crowd/VAT"
VAT_MAT_ROOT = f"{VAT_ROOT}/Materials"
VAT_TEX_ROOT = f"{VAT_ROOT}/Textures"

ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EAL = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
S = unreal.MaterialSamplerType
TC = unreal.TextureCompressionSettings
MP = unreal.MaterialProperty


# ---- 1. Rebalanced Daylight Irish Match-Day Crowd Palette (128 x 16, linear PBR 0.08..0.62) -------------------
PALETTE_WIDTH = 128
ROWS = {
    "skin": 0,
    "hair": 1,
    "casual_a": 2,
    "casual_b": 3,
    "county_a": 4,
    "county_b": 5,
    "bottoms": 6,
    "accent": 7,
    "hat": 8,
}

# Warm natural skin tones readable even under Main Stand roof shadow
SKIN_STOPS = [
    "#ecc4ac", "#e5b89e", "#dca98e", "#cfa382", "#c89270",
    "#b87e5c", "#9e6847", "#835238", "#653f2b", "#4c2e1f",
]

# Natural hair ramp (0.00-0.30 dark/brown, 0.30-0.55 brown/blond, 0.55-0.65 ginger, 0.65-1.00 grey/white)
# Darkest stop lifted from crushed #0e0a08 to #2b211b so heads keep crisp silhouette detail
HAIR_STOPS = [
    ("#2b211b", 8), ("#382920", 8), ("#473326", 10), ("#5c402c", 10), ("#7a5637", 8),
    ("#a37c4e", 6), ("#cca86e", 6), ("#dcc68e", 4), ("#964324", 6), ("#b05128", 3),
    ("#6d6660", 6), ("#87837d", 8), ("#b2afa9", 8), ("#d6d3cd", 7), ("#eceae4", 4),
    ("#473326", 4), ("#5c402c", 5), ("#2f241e", 5),
]

# Casual match-day outerwear (rain jackets, hoodies, denim, fleeces, crisp whites, navy/grey/burgundy/forest/mustard)
# Calibrated so after shader normalization (0.55/0.62 = 0.887x), every garment sits cleanly in 0.08..0.60 linear PBR!
CASUAL_A = [
    "#535d6e", "#5b697e", "#6a7585", "#7f8a96", "#9ca4ad", "#bbc1c7", "#cfd2ce", "#d9d7cf",
    "#4f6a8e", "#5d7ba3", "#4c6c56", "#5e7f63", "#88454f", "#9e4f4b", "#57606b", "#6e7782",
    "#4e6378", "#748596", "#959fa8", "#c2c7cc", "#4a7c8c", "#5c88ab", "#596e59", "#9e7d4a",
    "#ba9649", "#b06848", "#6e5c6b", "#8a8576", "#b6afa0", "#c8cfd4", "#4d5e73", "#647a6e",
]

CASUAL_B = [
    "#576170", "#737d8a", "#c4c8cc", "#d1d3cf", "#647285", "#8a949e", "#b59654", "#9e4f4b",
]

# Authentic GAA match-day county pairs (home Ashfield teal/gold, away crimson/white, Galway maroon, Kilkenny slate/amber,
# Tipperary royal/gold, Limerick emerald/white, Cork red/white, Dublin sky/navy, Wexford purple/gold, Waterford white/blue)
COUNTY_PAIRS = [
    ("#3b7e91", "#d4a644"),  # Ashfield teal & gold
    ("#9c3e3c", "#d3d4cf"),  # Away crimson & white
    ("#4a74a8", "#d3d4cf"),  # Royal blue & white
    ("#8e4250", "#d3d4cf"),  # Galway maroon & white
    ("#3c8556", "#d3d4cf"),  # Limerick emerald & white
    ("#596069", "#d4a23d"),  # Kilkenny charcoal-slate & amber (never crushed black!)
    ("#4670a6", "#d6b044"),  # Tipperary blue & gold
    ("#d1d3ce", "#3b7e91"),  # Crisp white & Ashfield teal
    ("#6f4e94", "#d6ae46"),  # Wexford purple & gold
    ("#6c9ec4", "#546582"),  # Dublin sky blue & navy
    ("#3f8254", "#d4b246"),  # Offaly green & gold
    ("#a34340", "#596069"),  # Cork red & slate
]

# Washed denim, slate jeans, stone/khaki chinos, charcoal joggers (linear 0.08..0.24 — crisp seated leg separation)
BOTTOMS = [
    "#57677e", "#556378", "#61738c", "#708199", "#575f6b", "#7a828c",
    "#5a6b82", "#666e78", "#586578", "#747c87", "#8a8272", "#68645a",
]

ACCENT = [
    "#d8d5cc", "#b34448", "#4874b0", "#d4aa40", "#428a58", "#545d69", "#c97c42", "#8bb0cc",
]


def srgb_to_linear_scalar(c):
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def linear_to_srgb_scalar(c):
    c = max(0.0, min(1.0, c))
    return c * 12.92 if c <= 0.0031308 else 1.055 * (c ** (1.0 / 2.4)) - 0.055


def hex_to_linear(value):
    h = value.lstrip("#")
    return [srgb_to_linear_scalar(int(h[i:i + 2], 16) / 255.0) for i in (0, 2, 4)]


def smooth_ramp(stops, width):
    cols = [hex_to_linear(s) for s in stops]
    n = len(cols)
    row = []
    for x in range(width):
        t = (x / max(width - 1, 1)) * (n - 1)
        i0 = min(int(t), n - 1)
        i1 = min(i0 + 1, n - 1)
        f = t - i0
        row.append([cols[i0][c] * (1.0 - f) + cols[i1][c] * f for c in range(3)])
    return row


def discrete_row(hex_list, width, jitter=0.06, seed=0):
    rng = random.Random(seed)
    cols = [hex_to_linear(h) for h in hex_list]
    row = []
    for x in range(width):
        idx = (x * len(cols)) // width
        scale = 1.0 + jitter * (rng.random() * 2.0 - 1.0)
        row.append([max(0.0, min(1.0, cols[idx][c] * scale)) for c in range(3)])
    return row


def write_rgb_png(path, rows_linear):
    """Write an 8-bit sRGB PNG from a HxWx3 nested list of linear RGB floats (pure Python stdlib)."""
    height = len(rows_linear)
    width = len(rows_linear[0])
    raw = bytearray()
    for y in range(height):
        raw.append(0)  # PNG filter type 0 (None)
        for x in range(width):
            r, g, b = rows_linear[y][x]
            raw.append(int(linear_to_srgb_scalar(r) * 255.0 + 0.5))
            raw.append(int(linear_to_srgb_scalar(g) * 255.0 + 0.5))
            raw.append(int(linear_to_srgb_scalar(b) * 255.0 + 0.5))

    def chunk(tag, data):
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_bytes(png)


def generate_palette_png(out_path):
    grid = [[[0.0, 0.0, 0.0] for _ in range(PALETTE_WIDTH)] for _ in range(16)]
    grid[ROWS["skin"]] = smooth_ramp(SKIN_STOPS, PALETTE_WIDTH)
    hair = []
    for stop, count in HAIR_STOPS:
        hair.extend([stop] * count)
    grid[ROWS["hair"]] = discrete_row(hair, PALETTE_WIDTH, 0.08, 1)
    grid[ROWS["casual_a"]] = discrete_row(CASUAL_A, PALETTE_WIDTH, 0.07, 2)
    grid[ROWS["casual_b"]] = discrete_row(CASUAL_B, PALETTE_WIDTH, 0.05, 3)
    grid[ROWS["county_a"]] = discrete_row([a for a, _ in COUNTY_PAIRS], PALETTE_WIDTH, 0.03, 4)
    grid[ROWS["county_b"]] = discrete_row([b for _, b in COUNTY_PAIRS], PALETTE_WIDTH, 0.03, 4)
    grid[ROWS["bottoms"]] = discrete_row(BOTTOMS, PALETTE_WIDTH, 0.08, 5)
    grid[ROWS["accent"]] = discrete_row(ACCENT, PALETTE_WIDTH, 0.03, 6)
    grid[ROWS["hat"]] = discrete_row(CASUAL_A[8:] + CASUAL_A[:8], PALETTE_WIDTH, 0.07, 7)

    # Log exact calibrated PBR linear luminance stats for garment rows (accounting for BC neutral 0.55 / 0.62)
    norm_factor = 0.55 / 0.62
    for row_name in ("casual_a", "casual_b", "county_a", "county_b", "bottoms"):
        lums = [(0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]) * norm_factor for c in grid[ROWS[row_name]]]
        unreal.log(
            f"CrowdPhotoreal palette row '{row_name}' effective linear lum: "
            f"min={min(lums):.3f}, mean={sum(lums) / len(lums):.3f}, max={max(lums):.3f}"
        )

    write_rgb_png(out_path, grid)
    return out_path


# ---- 2. Upgraded M_SpectatorVAT Surface & Preserved GPU VAT WPO Shaders ----------------------------------------
CROWD_PHOTOREAL_HLSL = """
float r = Seed;
float4 seeds = frac(sin(r * float4(12.99, 20.29, 27.59, 34.89) + float4(78.23, 156.47, 234.70, 312.93)) * 43758.55);
float county = step(1.0 - CountyShare, frac(r * 5.61));
float3 top = Palette.SampleLevel(PaletteSampler, float2(seeds.x, (2.5 + 2.0 * county) / 16.0), 0).rgb;
float3 accent = Palette.SampleLevel(PaletteSampler, float2(seeds.x, (3.5 + 2.0 * county) / 16.0), 0).rgb;
float3 skin = Palette.SampleLevel(PaletteSampler, float2(lerp(SkinRange.x, SkinRange.y, seeds.y), 0.5 / 16.0), 0).rgb;
float3 hair = Palette.SampleLevel(PaletteSampler, float2(lerp(HairRange.x, HairRange.y, seeds.z), 1.5 / 16.0), 0).rgb;
float3 trousers = Palette.SampleLevel(PaletteSampler, float2(seeds.w, 6.5 / 16.0), 0).rgb;

float remaining = saturate(1.0 - TopMask - dot(Masks, float4(1.0, 1.0, 1.0, 1.0)));
float instVar = lerp(0.93, 1.07, frac(r * 17.31));

// Calibrated 0.62 fabric divisor (T_Spectator_BC neutral grey = 0.55 linear -> 0.887x natural cloth reflectance)
float3 rawAlbedo = Colour * (
    remaining
    + (TopMask * top * instVar + Masks.r * accent + Masks.b * hair + Masks.a * trousers) / 0.62
    + Masks.g * skin / float3(0.5428, 0.2747, 0.1878)
);

// Upper-body-to-lower-body seating AO using UV1.x height (RigUV.x * 1.4) + baked VertexColor.R AO
float h = saturate(RigUV.x * 1.4);
float tierAO = lerp(0.56, 1.04, smoothstep(0.05, 0.72, h));
float bodyGrad = lerp(0.78, 1.06, smoothstep(0.06, 0.76, h));
float bakedAO = ORM.r * lerp(0.62, 1.0, VCol.r);
float3 finalAlbedo = saturate(rawAlbedo * bodyGrad);

// Softer matte fabric roughness (0.78..0.90) with subtle natural skin & hair sheen
float fabricRough = lerp(0.78, 0.90, ORM.g);
float finalRough = lerp(lerp(fabricRough, 0.68, saturate(Masks.b * 0.7)), 0.58, saturate(Masks.g));

// Subtle grazing sky rim fill on upper shoulders & heads so every seated row separates crisply under stand roof
float fres = pow(1.0 - saturate(dot(NormalWS, CamVec)), 3.2);
float upperMask = smoothstep(0.32, 0.84, h) * saturate(NormalWS.z * 0.45 + 0.55);

OutRoughness = saturate(finalRough);
OutAO = saturate(bakedAO * tierAO);
OutEmissive = finalAlbedo * float3(0.74, 0.80, 0.88) * fres * upperMask * 0.11;
return finalAlbedo;
"""

# Preserved verbatim from Tools/ImportCrowdVAT.py so all 11,156 VAT spectators animate identically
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


def _node(mat, kind, x, y, **props):
    n = MEL.create_material_expression(mat, kind, x, y)
    for k, v in props.items():
        n.set_editor_property(k, v)
    return n


def _wire(src, dst, param):
    node, pin = src if isinstance(src, tuple) else (src, "")
    if not MEL.connect_material_expressions(node, pin, dst, param):
        raise RuntimeError(f"Shader wire failed -> {dst.get_name()}.{param}")


def _to_prop(src, prop):
    node, pin = src if isinstance(src, tuple) else (src, "")
    if not MEL.connect_material_property(node, pin, prop):
        raise RuntimeError(f"Material property wire failed -> {prop}")


def _local_to_world(mat, local_vec, x, y):
    xf = _node(
        mat,
        unreal.MaterialExpressionTransform,
        x,
        y,
        transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL,
        transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD,
    )
    _wire(local_vec, xf, "")
    return xf


def import_palette_texture(png_path):
    task = unreal.AssetImportTask()
    task.filename = str(png_path)
    task.destination_path = CROWD_TEX_ROOT
    task.destination_name = "T_Spectator_Palette"
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False
    ASSETS.import_asset_tasks([task])

    pal = unreal.load_asset(f"{CROWD_TEX_ROOT}/T_Spectator_Palette.T_Spectator_Palette")
    if not isinstance(pal, unreal.Texture2D):
        raise RuntimeError("Failed to import T_Spectator_Palette")
    if (pal.blueprint_get_size_x(), pal.blueprint_get_size_y()) != (128, 16):
        raise RuntimeError(f"Expected 128x16 palette, got {pal.blueprint_get_size_x()}x{pal.blueprint_get_size_y()}")
    pal.set_editor_property("srgb", True)
    pal.set_editor_property("compression_settings", TC.TC_DEFAULT)
    pal.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
    pal.set_editor_property("filter", unreal.TextureFilter.TF_NEAREST)
    pal.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
    pal.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
    pal.set_editor_property("never_stream", True)
    EAL.save_loaded_asset(pal, only_if_is_dirty=False)
    unreal.log("Imported calibrated 128x16 daylight T_Spectator_Palette.")
    return pal


def snapshot_vat_children():
    fallback = unreal.load_asset("/Engine/EngineMaterials/WorldGridMaterial.WorldGridMaterial")
    children = []
    for asset_path in sorted(EAL.list_assets(VAT_MAT_ROOT, recursive=False)):
        asset = unreal.load_asset(asset_path)
        if not isinstance(asset, unreal.MaterialInstanceConstant):
            continue
        parent = asset.get_editor_property("parent")
        if (parent and parent.get_name() == "M_SpectatorVAT") or asset.get_name().startswith("MI_SpectatorVAT_"):
            scalars = {str(p.parameter_info.name): float(p.parameter_value) for p in asset.get_editor_property("scalar_parameter_values")}
            vectors = {str(p.parameter_info.name): p.parameter_value for p in asset.get_editor_property("vector_parameter_values")}
            textures = {str(p.parameter_info.name): p.parameter_value for p in asset.get_editor_property("texture_parameter_values")}
            children.append((asset, scalars, vectors, textures))
            if fallback:
                MEL.set_material_instance_parent(asset, fallback)
                MEL.update_material_instance(asset)
                EAL.save_loaded_asset(asset, only_if_is_dirty=False)
    return children


def rebuild_spectator_vat(shared_tex, motion_lut):
    children = snapshot_vat_children()
    mat_path = f"{VAT_MAT_ROOT}/M_SpectatorVAT"
    if EAL.does_asset_exist(mat_path):
        if not EAL.delete_asset(mat_path):
            raise RuntimeError(f"Could not delete {mat_path} before clean recreation")

    m = ASSETS.create_asset("M_SpectatorVAT", VAT_MAT_ROOT, unreal.Material, unreal.MaterialFactoryNew())
    if not isinstance(m, unreal.Material):
        raise RuntimeError(f"Could not create {mat_path}")
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    m.set_editor_property("used_with_instanced_static_meshes", True)
    m.set_editor_property("used_with_nanite", False)
    m.set_editor_property("two_sided", False)

    def tex2d(key, sampler, y):
        return _node(
            m,
            unreal.MaterialExpressionTextureSampleParameter2D,
            -1100,
            y,
            parameter_name=key,
            texture=shared_tex[key],
            sampler_type=sampler,
        )

    def scalar(name, value, x, y):
        return _node(m, unreal.MaterialExpressionScalarParameter, x, y, parameter_name=name, default_value=float(value))

    bc = tex2d("BC", S.SAMPLERTYPE_COLOR, -280)
    masks = tex2d("M", S.SAMPLERTYPE_MASKS, -40)
    orm = tex2d("ORM", S.SAMPLERTYPE_MASKS, 200)
    normal = tex2d("N", S.SAMPLERTYPE_NORMAL, 440)
    palette = _node(
        m,
        unreal.MaterialExpressionTextureObjectParameter,
        -1100,
        680,
        parameter_name="Palette",
        texture=shared_tex["Palette"],
        sampler_type=S.SAMPLERTYPE_COLOR,
    )

    seed = _node(m, unreal.MaterialExpressionPerInstanceRandom, -740, -200)
    vc = _node(m, unreal.MaterialExpressionVertexColor, -740, 320)
    rig_uv = _node(m, unreal.MaterialExpressionTextureCoordinate, -740, 460, coordinate_index=1)
    nrm_ws = _node(m, unreal.MaterialExpressionVertexNormalWS, -740, 560)
    cam_vec = _node(m, unreal.MaterialExpressionCameraVectorWS, -740, 660)

    skin_range = _node(
        m,
        unreal.MaterialExpressionVectorParameter,
        -740,
        -20,
        parameter_name="SkinRange",
        default_value=unreal.LinearColor(0.0, 0.34, 0.0, 0.0),
    )
    hair_range = _node(
        m,
        unreal.MaterialExpressionVectorParameter,
        -740,
        140,
        parameter_name="HairRange",
        default_value=unreal.LinearColor(0.0, 0.62, 0.0, 0.0),
    )

    surf_inputs = [
        ("Colour", (bc, "RGB")),
        ("TopMask", (bc, "A")),
        ("Masks", (masks, "RGBA")),
        ("ORM", (orm, "RGB")),
        ("VCol", vc),
        ("RigUV", rig_uv),
        ("NormalWS", nrm_ws),
        ("CamVec", cam_vec),
        ("Palette", palette),
        ("Seed", seed),
        ("CountyShare", scalar("CountyShare", 0.15, -740, -110)),
        ("SkinRange", (skin_range, "RGB")),
        ("HairRange", (hair_range, "RGB")),
    ]
    surf = _node(
        m,
        unreal.MaterialExpressionCustom,
        -160,
        -20,
        code=CROWD_PHOTOREAL_HLSL,
        description="CrowdPhotorealCore",
        output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3,
    )
    s_ins = []
    for iname, _ in surf_inputs:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", iname)
        s_ins.append(ci)
    surf.set_editor_property("inputs", s_ins)

    s_outs = []
    for oname, otype in (
        ("OutRoughness", unreal.CustomMaterialOutputType.CMOT_FLOAT1),
        ("OutAO", unreal.CustomMaterialOutputType.CMOT_FLOAT1),
        ("OutEmissive", unreal.CustomMaterialOutputType.CMOT_FLOAT3),
    ):
        co = unreal.CustomOutput()
        co.set_editor_property("output_name", oname)
        co.set_editor_property("output_type", otype)
        s_outs.append(co)
    surf.set_editor_property("additional_outputs", s_outs)

    for iname, src in surf_inputs:
        _wire(src, surf, iname)

    # --- GPU VAT Vertex Animation (Local -> World, identical parameters & kinematics) ---
    lut_obj = _node(
        m,
        unreal.MaterialExpressionTextureObjectParameter,
        -1100,
        1040,
        parameter_name="MotionLUT",
        texture=motion_lut,
        sampler_type=S.SAMPLERTYPE_LINEAR_COLOR,
    )
    world_pos = _node(m, unreal.MaterialExpressionWorldPosition, -740, 1100)
    time_node = _node(m, unreal.MaterialExpressionTime, -740, 1200)

    wpo_inputs = [
        ("MotionLUT", lut_obj),
        ("Weights", (vc, "")),
        ("HeadMask", (vc, "A")),
        ("RigUV", rig_uv),
        ("WorldPos", world_pos),
        ("Seed", seed),
        ("Seconds", time_node),
        ("Excitement", scalar("Excitement", 0.0, -740, 1300)),
        ("WaveOriginX", scalar("WaveOriginX", 7250.0, -740, 1380)),
        ("WaveElapsed", scalar("WaveElapsed", -1.0, -740, 1460)),
        ("IsStanding", scalar("IsStanding", 0.0, -740, 1540)),
        ("MotionScale", scalar("MotionScale", 1.0, -740, 1620)),
    ]
    local_wpo = _node(
        m,
        unreal.MaterialExpressionCustom,
        -160,
        1220,
        code=VAT_WPO_HLSL,
        description="CrowdVAT_LocalWPO",
        output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3,
    )
    w_ins = []
    for iname, _ in wpo_inputs:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", iname)
        w_ins.append(ci)
    local_wpo.set_editor_property("inputs", w_ins)
    for iname, src in wpo_inputs:
        _wire(src, local_wpo, iname)

    world_wpo = _local_to_world(m, local_wpo, 140, 1220)

    _to_prop((surf, ""), MP.MP_BASE_COLOR)
    _to_prop((surf, "OutRoughness"), MP.MP_ROUGHNESS)
    _to_prop((surf, "OutAO"), MP.MP_AMBIENT_OCCLUSION)
    _to_prop((surf, "OutEmissive"), MP.MP_EMISSIVE_COLOR)
    _to_prop((normal, "RGB"), MP.MP_NORMAL)
    _to_prop((orm, "B"), MP.MP_METALLIC)
    _to_prop(world_wpo, MP.MP_WORLD_POSITION_OFFSET)

    MEL.recompile_material(m)
    expr_count = MEL.get_num_material_expressions(m)
    stats = MEL.get_statistics(m)
    unreal.log(
        f"CrowdPhotoreal built M_SpectatorVAT: expr={expr_count}, "
        f"VS={stats.num_vertex_shader_instructions}, PS={stats.num_pixel_shader_instructions}, "
        f"samplers={stats.num_pixel_texture_samples}, nanite={m.get_editor_property('used_with_nanite')}, "
        f"ism={m.get_editor_property('used_with_instanced_static_meshes')}"
    )
    if expr_count <= 0:
        raise RuntimeError("M_SpectatorVAT compiled with 0 expressions")
    EAL.save_loaded_asset(m, only_if_is_dirty=False)

    for inst, old_s, old_v, old_t in children:
        MEL.set_material_instance_parent(inst, m)
        for k, v in old_s.items():
            MEL.set_material_instance_scalar_parameter_value(inst, k, float(v))
        for k, v in old_v.items():
            MEL.set_material_instance_vector_parameter_value(inst, k, v)
        for k, v in old_t.items():
            if v:
                if k == "Palette":
                    MEL.set_material_instance_texture_parameter_value(inst, k, shared_tex["Palette"])
                else:
                    MEL.set_material_instance_texture_parameter_value(inst, k, v)
        MEL.update_material_instance(inst)
        EAL.save_loaded_asset(inst, only_if_is_dirty=False)
        unreal.log(f"Reparented {inst.get_name()} -> M_SpectatorVAT (scalars={old_s})")

    unreal.log(f"CrowdPhotoreal updated {len(children)} MI_SpectatorVAT_* instances.")
    return m


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.JPG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous(
        [CROWD_TEX_ROOT, VAT_MAT_ROOT, VAT_TEX_ROOT], True
    )

    palette_png = Path(
        os.environ.get("ASHFIELD_PALETTE_OUT", str(REPO / "Saved" / "Fleet" / "R1C" / "T_Spectator_Palette.png"))
    ).resolve()
    generate_palette_png(palette_png)
    pal = import_palette_texture(palette_png)

    shared_tex = {"Palette": pal}
    for key in ("BC", "N", "M", "ORM"):
        asset = unreal.load_asset(f"{CROWD_TEX_ROOT}/T_Spectator_{key}.T_Spectator_{key}")
        if not isinstance(asset, unreal.Texture2D):
            raise RuntimeError(f"Missing shared crowd texture {CROWD_TEX_ROOT}/T_Spectator_{key}")
        shared_tex[key] = asset

    motion_lut = unreal.load_asset(f"{VAT_TEX_ROOT}/T_CrowdVAT_Motion.T_CrowdVAT_Motion")
    if not isinstance(motion_lut, unreal.Texture2D):
        raise RuntimeError(f"Missing VAT motion LUT {VAT_TEX_ROOT}/T_CrowdVAT_Motion")

    rebuild_spectator_vat(shared_tex, motion_lut)

    EAL.save_directory(CROWD_TEX_ROOT, only_if_is_dirty=False)
    EAL.save_directory(VAT_MAT_ROOT, only_if_is_dirty=False)
    unreal.log("UpgradeCrowdPhotoreal complete.")


if __name__ == "__main__":
    main()
