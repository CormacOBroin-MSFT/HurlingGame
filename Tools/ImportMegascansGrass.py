"""UE 5.8 headless importer for Cormac's 4K Quixel Megascans Grass sets, upgraded M_PitchTurf / M_TurfShells,
and M_HurlingHelmet_MH / MI_Helmet_Shell vivid team-colour polish.

Imports into /Game/ThirdParty/Megascans/Grass/:
  - Grass_Cut_pjxmH0 (4K BaseColor, Normal, Roughness, AO, Cavity, Displacement) — manicured GAA playing pitch
  - Grass_pe1j3ds0   (4K BaseColor, Normal, Roughness, AO, Cavity, Displacement) — lush damp outer verges & micro-variation

Upgrades:
  - /Game/Ashfield/Pitch/Turf/M_PitchTurf          (4K Megascans hex anti-tiling, 5.8 m mowing stripes +/-4%,
                                                    goalmouth / 20 m / 65 m pitch wear, chalky painted line roughness 0.55-0.75,
                                                    outer verge blend with Grass_pe1j3ds0, 100% SampleGrad HWRT-safe)
  - /Game/Ashfield/Pitch/Grass3D/M_TurfShells      (synced 4K Megascans albedo, 5.8 m stripes, goalmouth/20m/65m wear,
                                                    chalky line roughness, outer verge blend, 100% SampleGrad HWRT-safe)
  - /Game/Ashfield/MetaHumanKit/M_HurlingHelmet_MH (exposes & wires Color / PrimaryColor / HelmetColor with vivid
                                                    polycarbonate shell response, ClearCoat=0.85, CCR=0.08, Roughness=0.22)
  - /Game/Ashfield/MetaHumanKit/MI_Helmet_Shell    (IsShellSlot=1.0, ClearCoat=0.85, CCR=0.08, Roughness=0.22)

Run via Tools\\Invoke-UnrealPython.ps1 against isolated stage Saved\\Fleet\\W8B\\S\\HurlingGame.uproject:
    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\ImportMegascansGrass.py -Project Saved\\Fleet\\W8B\\S\\HurlingGame.uproject
"""

import os
import re
import sys
from pathlib import Path

import unreal

TOOLS = Path(__file__).resolve().parent
REPO = TOOLS.parent
sys.path.insert(0, str(TOOLS))

import BuildPitchCommon as C  # noqa: E402
import BuildPitchMaterials as M  # noqa: E402

STAGING_ROOT = Path(
    os.environ.get("ASHFIELD_MEGASCANS_GRASS", str(REPO / "Saved" / "ThirdPartyStaging" / "MegascansGrass"))
).resolve()

MS_GRASS_DEST = "/Game/ThirdParty/Megascans/Grass"
TURF_ROOT = "/Game/Ashfield/Pitch/Turf"
GRASS3D_ROOT = "/Game/Ashfield/Pitch/Grass3D"
HELMET_ROOT = "/Game/Ashfield/MetaHumanKit"
SURFACES_ROOT = "/Game/Ashfield/Hurler/Surfaces"

ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary
MAT = unreal.MaterialEditingLibrary
S = unreal.MaterialSamplerType
MP = unreal.MaterialProperty
TC = unreal.TextureCompressionSettings
CMOT = unreal.CustomMaterialOutputType

SAMPLER_KINDS = {
    "color": S.SAMPLERTYPE_COLOR,
    "normal": S.SAMPLERTYPE_NORMAL,
    "masks": S.SAMPLERTYPE_MASKS,
    "linear_color": S.SAMPLERTYPE_LINEAR_COLOR,
}

# Verified linear means from pjxmH0.json, pe1j3ds0.json, and BuildPitchTextures.py
# pjxmH0 BaseColor #6F6E34 -> linear (0.1590, 0.1559, 0.0343); Roughness 0.800, AO 0.820, Cavity 0.675, Disp 0.486
# pe1j3ds0 BaseColor #283306 -> linear (0.0212, 0.0331, 0.0018); Roughness 0.831, AO 0.741, Cavity 0.882, Disp 0.502
CUT_MEAN_BC = (0.1590, 0.1559, 0.0343)
CUT_MEAN_R = 0.800
CUT_MEAN_DISP = 0.486
CUT_MEAN_CAV = 0.675
CUT_MEAN_AO = 0.820

VERGE_MEAN_BC = (0.0212, 0.0331, 0.0018)
VERGE_MEAN_R = 0.831

SOIL_MEAN_BC = (0.108, 0.082, 0.060)
SOIL_MEAN_ORH = (0.85, 0.85, 0.45)

MEGASCANS_SOURCES = [
    # (folder, file_prefix, asset_prefix)
    ("grass_cut_pjxmh0", "Grass_Cut_pjxmH0_4K", "T_GrassCut_pjxmH0"),
    ("grass_pe1j3ds0", "Grass_pe1j3ds0_4K", "T_Grass_pe1j3ds0"),
]

MAP_SPECS = [
    # (file_suffix, kind)
    ("BaseColor", "color"),
    ("Normal", "normal"),
    ("Roughness", "masks"),
    ("AO", "masks"),
    ("Cavity", "masks"),
    ("Displacement", "masks"),
]


def log(msg: str) -> None:
    unreal.log(f"[MegascansGrass] {msg}")


def assert_hwrt_safe(code: str, label: str) -> None:
    """Enforce UE 5.8 RTX HWRT rule: Custom HLSL texture samples MUST use .SampleGrad(...), NEVER .Sample(...)."""
    if re.search(r"\.Sample\s*\(", code):
        raise RuntimeError(f"HWRT violation in {label}: found forbidden .Sample(...) call; must use .SampleGrad(...)!")


def expr(material, kind, x, y, **props):
    node = MAT.create_material_expression(material, kind, x, y)
    for k, v in props.items():
        node.set_editor_property(k, v)
    return node


def wire(src, pin, dst, name):
    if not MAT.connect_material_expressions(src, pin, dst, name):
        raise RuntimeError(f"Cannot connect {src.get_name()}[{pin}] -> {dst.get_name()}[{name}]")


def load_required(path: str, cls):
    name = path.rsplit("/", 1)[-1]
    obj = unreal.load_asset(f"{path}.{name}") or EDIT.load_asset(path)
    if not isinstance(obj, cls):
        raise RuntimeError(f"Missing required {cls.__name__} at {path}")
    return obj


def make_or_replace_material(folder: str, name: str):
    path = f"{folder}/{name}"
    if EDIT.does_asset_exist(path):
        mat = unreal.load_asset(f"{path}.{name}") or EDIT.load_asset(path)
        MAT.delete_all_material_expressions(mat)
    else:
        mat = ASSETS.create_asset(name, folder, unreal.Material, unreal.MaterialFactoryNew())
    if not isinstance(mat, unreal.Material):
        raise RuntimeError(f"Unable to load/create material {path}")
    return mat


def log_mat_stats(label: str, mat: unreal.Material) -> None:
    expr_count = MAT.get_num_material_expressions(mat)
    stats = MAT.get_statistics(mat)
    samples = getattr(stats, "num_pixel_texture_samples", getattr(stats, "num_samplers", -1))
    pix_inst = getattr(stats, "num_pixel_shader_instructions", -1)
    vtx_inst = getattr(stats, "num_vertex_shader_instructions", -1)
    log(
        f"Compiled & saved {label} "
        f"(expressions={expr_count}, pixel_samples={samples}, pixel_inst={pix_inst}, vertex_inst={vtx_inst})"
    )
    if expr_count <= 0:
        raise RuntimeError(f"Material {label} has no material expressions!")


def _vec3(vals) -> str:
    return "float3(" + ", ".join(f"{v:.6f}" for v in vals) + ")"


# ====================================================================================================================
# 1. IMPORT 4K QUIXEL MEGASCANS GRASS TEXTURES
# ====================================================================================================================


def import_megascans_texture(src_path: Path, asset_name: str, kind: str) -> unreal.Texture2D:
    if not src_path.exists():
        raise RuntimeError(f"Missing Megascans source texture: {src_path}")

    task = unreal.AssetImportTask()
    task.filename = str(src_path)
    task.destination_path = MS_GRASS_DEST
    task.destination_name = asset_name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False
    ASSETS.import_asset_tasks([task])

    tex = unreal.load_asset(f"{MS_GRASS_DEST}/{asset_name}.{asset_name}") or EDIT.load_asset(f"{MS_GRASS_DEST}/{asset_name}")
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError(f"Failed to import {src_path} -> {MS_GRASS_DEST}/{asset_name}")

    if kind == "color":
        tex.set_editor_property("srgb", True)
        tex.set_editor_property("compression_settings", TC.TC_BC7)
    elif kind == "normal":
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", TC.TC_NORMALMAP)
        # Quixel Megascans JPG normal maps are OpenGL (+Y up); flip green channel for UE DirectX tangent space.
        tex.set_editor_property("flip_green_channel", True)
    else:
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", TC.TC_MASKS)

    tex.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP)
    tex.set_editor_property("address_x", unreal.TextureAddress.TA_WRAP)
    tex.set_editor_property("address_y", unreal.TextureAddress.TA_WRAP)
    tex.set_editor_property("never_stream", False)

    EDIT.save_loaded_asset(tex, only_if_is_dirty=False)
    log(
        f"Imported {MS_GRASS_DEST}/{asset_name} "
        f"({tex.blueprint_get_size_x()}x{tex.blueprint_get_size_y()}, kind={kind}, sRGB={tex.get_editor_property('srgb')})"
    )
    return tex


def import_all_megascans_grass() -> dict:
    if not EDIT.does_directory_exist(MS_GRASS_DEST):
        EDIT.make_directory(MS_GRASS_DEST)

    imported = {}
    for folder, file_prefix, asset_prefix in MEGASCANS_SOURCES:
        folder_path = STAGING_ROOT / folder
        if not folder_path.exists():
            raise RuntimeError(f"Missing Megascans staging directory: {folder_path}")
        for suffix, kind in MAP_SPECS:
            src = folder_path / f"{file_prefix}_{suffix}.jpg"
            asset_name = f"{asset_prefix}_{suffix}"
            imported[asset_name] = import_megascans_texture(src, asset_name, kind)

    EDIT.save_directory(MS_GRASS_DEST, only_if_is_dirty=False)
    log(f"Imported & saved {len(imported)} 4K Megascans grass textures under {MS_GRASS_DEST}.")
    return imported


# ====================================================================================================================
# 2. SHARED PITCH WEAR & MOWING HELPERS FOR M_PitchTurf & M_TurfShells
# ====================================================================================================================


PITCH_WEAR_ZONES_HLSL = """
// ---- realistic GAA pitch wear zones: BOTH goalmouths (|X|>6400, |Y|<900), 20m lines (|X|~5250), 65m lines (|X|~750)
float2 absP = abs(P);
float wearNoiseLo = saturate(v1.g * 0.55 + v2.r * 0.45);
float wearNoiseHi = saturate(v3.b * 0.60 + v1.r * 0.40);

// 1. Goalmouth keeper box & small rectangle (|X| in [6400..7350], |Y| < 900)
float gmX = smoothstep(6320.0, 6820.0, absP.x) * (1.0 - smoothstep(7260.0, 7440.0, absP.x));
float gmY = 1.0 - smoothstep(320.0, 920.0, absP.y);
float gmCore = smoothstep(6760.0, 7180.0, absP.x) * (1.0 - smoothstep(180.0, 620.0, absP.y)) * (1.0 - smoothstep(7240.0, 7360.0, absP.x));
float goalmouthWear = saturate((gmX * gmY * (0.48 + 0.65 * wearNoiseLo) + gmCore * (0.55 + 0.45 * wearNoiseHi)) * 1.10);

// 2. 20m free-taking / penalty arc corridors (|X| ~ 5250)
float d20 = abs(absP.x - 5250.0);
float y20 = 1.0 - smoothstep(950.0, 2600.0, absP.y);
float line20Wear = (1.0 - smoothstep(90.0, 340.0, d20)) * (0.28 + 0.72 * y20) * (0.36 + 0.64 * wearNoiseLo) * 0.62;

// 3. 65m midfield / puck-out contest corridors (|X| ~ 750)
float d65 = abs(absP.x - 750.0);
float y65 = 1.0 - smoothstep(1400.0, 3700.0, absP.y);
float line65Wear = (1.0 - smoothstep(110.0, 420.0, d65)) * (0.30 + 0.70 * y65) * (0.34 + 0.66 * wearNoiseLo) * 0.56;

// Outer pitch apron / surround verge mask (|X| > 7250 or |Y| > 4250)
float outFieldDist = max(absP.x - 7250.0, absP.y - 4250.0);
float vergeMask = smoothstep(-30.0, 180.0, outFieldDist);

float zoneWear = saturate(max(goalmouthWear, max(line20Wear, line65Wear))) * (1.0 - vergeMask * 0.85);
"""


# ====================================================================================================================
# 3. UPGRADE M_PitchTurf (4K MEGASCANS CUT GRASS + VERGE GRASS + WEAR + CHALKY LINES)
# ====================================================================================================================


def megascans_pitch_turf_hlsl() -> str:
    """Custom HLSL for M_PitchTurf using 4K Megascans Grass_Cut_pjxmH0 + Grass_pe1j3ds0 with:
    - Mikkelsen hex-grid stochastic tiling + rotated macro anti-tiling (.SampleGrad ONLY — HWRT-safe!)
    - Shared samplers (TexGrassBCSampler for wrap maps, TexMacroSampler for clamped maps) to stay well within SM6 limits
    - Clean 5.8 m pitch-aligned mowing stripes (+/-4% brightness)
    - Goalmouth (|X|>6400, |Y|<900), 20m (|X|~5250), and 65m (|X|~750) pitch wear masks
    - Outer verge blend using Grass_pe1j3ds0 lush damp grass
    - White painted pitch line roughness variation (0.55-0.75 chalky paint look)
    """
    soil_hex = M._hex_layer("s", "TexSoil", "SoilTileCm", SOIL_MEAN_BC, SOIL_MEAN_ORH)
    # Replace soil samplers with shared wrap sampler TexGrassBCSampler to stay far below 16 samplers
    soil_hex = (
        soil_hex.replace("TexSoilBCSampler", "TexGrassBCSampler")
        .replace("TexSoilNSampler", "TexGrassBCSampler")
        .replace("TexSoilORHSampler", "TexGrassBCSampler")
    )

    paint_code = M._paint_lines().replace("TexStencilSampler", "TexMacroSampler")

    cut_hex = f"""
// ---- 4K Megascans Grass_Cut_pjxmH0 Mikkelsen hex-grid stochastic anti-tiling (zero repeat at any altitude!)
float3 gBC = 0; float2 gN = 0; float gR = 0; float gH = 0; float gCav = 0; float gAO = 0;
{{
    float tileCm = max(GrassTileCm, 25.0);
    float2 st = P / tileCm;
    float2 dsx = dPdx / tileCm;
    float2 dsy = dPdy / tileCm;
    float2 hs = st * 3.46410162;
    float2 sk = float2(hs.x, hs.y * 1.15470054 - hs.x * 0.57735027);
    float2 idb = floor(sk);
    float3 tp = float3(frac(sk), 0.0);
    tp.z = 1.0 - tp.x - tp.y;
    float sg = step(0.0, -tp.z);
    float sd = 2.0 * sg - 1.0;
    float3 w = float3(-tp.z * sd, sg - tp.y * sd, sg - tp.x * sd);
    w = pow(max(w, 0.0001), 3.0);
    w = w / (w.x + w.y + w.z);
    float2 vx[3];
    vx[0] = idb + float2(sg, sg);
    vx[1] = idb + float2(sg, 1.0 - sg);
    vx[2] = idb + float2(1.0 - sg, sg);
    float3 accB = 0; float2 accN = 0; float accR = 0; float accH = 0; float accC = 0; float accA = 0; float wsq = 0;
    const float3 cMeanBC = {_vec3(CUT_MEAN_BC)};
    [unroll]
    for (int k = 0; k < 3; k++)
    {{
        float2 v = vx[k];
        float2 cen = float2(v.x + 0.5 * v.y, v.y / 1.15470054) / 3.46410162;
        float ang = abs(v.x * v.y) + abs(v.x + v.y) + 3.14159265;
        ang = fmod(ang, 6.2831853);
        if (ang > 3.14159265) ang -= 6.2831853;
        float cs = cos(ang); float sn = sin(ang);
        float2x2 rot = float2x2(cs, -sn, sn, cs);
        float2 ofs = float2(frac(sin(dot(v, float2(127.1, 311.7))) * 43758.5453),
                            frac(sin(dot(v, float2(269.5, 183.3))) * 43758.5453));
        float2 uvk = mul(st - cen, rot) + cen + ofs;
        float2 gx = mul(dsx, rot);
        float2 gy = mul(dsy, rot);
        float wk = (k == 0) ? w.x : ((k == 1) ? w.y : w.z);
        float3 b = TexGrassBC.SampleGrad(TexGrassBCSampler, uvk, gx, gy).rgb;
        float2 n = TexGrassN.SampleGrad(TexGrassBCSampler, uvk, gx, gy).rg * 2.0 - 1.0;
        n = mul(rot, n);
        float r = TexGrassRough.SampleGrad(TexGrassBCSampler, uvk, gx, gy).r;
        float h = TexGrassDisp.SampleGrad(TexGrassBCSampler, uvk, gx, gy).r;
        float c = TexGrassCavity.SampleGrad(TexGrassBCSampler, uvk, gx, gy).r;
        float a = TexGrassAO.SampleGrad(TexGrassBCSampler, uvk, gx, gy).r;
        accB += wk * (b - cMeanBC);
        accN += wk * n;
        accR += wk * (r - {CUT_MEAN_R:.6f});
        accH += wk * (h - {CUT_MEAN_DISP:.6f});
        accC += wk * (c - {CUT_MEAN_CAV:.6f});
        accA += wk * (a - {CUT_MEAN_AO:.6f});
        wsq += wk * wk;
    }}
    float inv = rsqrt(wsq);
    gBC = max(cMeanBC + accB * inv, 0.002);
    gN = accN * inv;
    gR = saturate({CUT_MEAN_R:.6f} + accR * inv);
    gH = saturate({CUT_MEAN_DISP:.6f} + accH * inv);
    gCav = saturate({CUT_MEAN_CAV:.6f} + accC * inv);
    gAO = saturate({CUT_MEAN_AO:.6f} + accA * inv);

    // Secondary rotated macro anti-tiling pass (3.17x larger physical scale) to eliminate any distant banding
    float macroTile = tileCm * 3.17;
    float2x2 rot37 = float2x2(0.7986355, -0.6018150, 0.6018150, 0.7986355);
    float2 muv = mul(P / macroTile, rot37) + float2(0.37, 0.61);
    float2 mgx = mul(dPdx / macroTile, rot37);
    float2 mgy = mul(dPdy / macroTile, rot37);
    float3 mBC = TexGrassBC.SampleGrad(TexGrassBCSampler, muv, mgx, mgy).rgb;
    float mR = TexGrassRough.SampleGrad(TexGrassBCSampler, muv, mgx, mgy).r;
    gBC = lerp(gBC, max(mBC, 0.002), 0.24);
    gR = lerp(gR, mR, 0.20);
}}

// ---- 4K Megascans Grass_pe1j3ds0 lush damp grass for outer verges & subtle pitch micro-variation
float3 vGrassBC = 0; float2 vGrassN = 0; float vGrassR = 0;
{{
    float vTile = max(VergeTileCm, 25.0);
    float2x2 rot23 = float2x2(0.9205049, -0.3907311, 0.3907311, 0.9205049);
    float2 uvA = P / vTile;
    float2 gxA = dPdx / vTile;
    float2 gyA = dPdy / vTile;
    float2 uvB = mul(P / (vTile * 2.23), rot23) + float2(0.53, 0.19);
    float2 gxB = mul(dPdx / (vTile * 2.23), rot23);
    float2 gyB = mul(dPdy / (vTile * 2.23), rot23);
    float3 bA = TexVergeBC.SampleGrad(TexGrassBCSampler, uvA, gxA, gyA).rgb;
    float3 bB = TexVergeBC.SampleGrad(TexGrassBCSampler, uvB, gxB, gyB).rgb;
    vGrassBC = lerp(bA, bB, 0.38);
    float2 nA = TexVergeN.SampleGrad(TexGrassBCSampler, uvA, gxA, gyA).rg * 2.0 - 1.0;
    float2 nB = mul(rot23, TexVergeN.SampleGrad(TexGrassBCSampler, uvB, gxB, gyB).rg * 2.0 - 1.0);
    vGrassN = lerp(nA, nB, 0.35);
    float rA = TexVergeRough.SampleGrad(TexGrassBCSampler, uvA, gxA, gyA).r;
    float rB = TexVergeRough.SampleGrad(TexGrassBCSampler, uvB, gxB, gyB).r;
    vGrassR = lerp(rA, rB, 0.35);
}}
"""

    body = f"""
// ---- pitch frame: X to the right goal (+7250), Y toward near broadcast side (+4250), centimetres
float2 P = float2((UV.x - 0.5) * @PW@, (UV.y - 0.5) * @PH@);
float2 dPdx = dUVdx * float2(@PW@, @PH@);
float2 dPdy = dUVdy * float2(@PW@, @PH@);
float2 fpx = abs(dPdx) + abs(dPdy);

float4 mac = TexMacro.SampleGrad(TexMacroSampler, UV, dUVdx, dUVdy);
float4 v1 = TexVar.SampleGrad(TexGrassBCSampler, P / 410.0, dPdx / 410.0, dPdy / 410.0);
float4 v2 = TexVar.SampleGrad(TexGrassBCSampler, P / 1370.0 + 0.37, dPdx / 1370.0, dPdy / 1370.0);
float4 v3 = TexVar.SampleGrad(TexGrassBCSampler, P / 97.0 + 0.71, dPdx / 97.0, dPdy / 97.0);
float4 v4 = TexVar.SampleGrad(TexGrassBCSampler, P / 2950.0 + 0.19, dPdx / 2950.0, dPdy / 2950.0);
{cut_hex}
{soil_hex}
{PITCH_WEAR_ZONES_HLSL}

// ---- balance Mediterranean Grass_Cut_pjxmH0 & dark damp Grass_pe1j3ds0 into lush Irish GAA emerald turf
float3 cutBalanced = gBC * float3(0.62, 1.06, 0.90);
float3 vergeBalanced = vGrassBC * float3(2.15, 3.25, 2.95);

// Subtle damp-grass micro-variation inside pitch (10-18%) + rich verge transition outside touchlines/endlines
float microVerge = saturate((v2.a * 0.55 + v4.r * 0.45 - 0.35) * 0.65) * 0.18;
float vergeAmt = saturate(max(microVerge, vergeMask * VergeBlend));

float3 gA = lerp(cutBalanced, vergeBalanced, vergeAmt);
float2 grassN = lerp(gN, vGrassN, vergeAmt * 0.85);
float grassR = lerp(gR, vGrassR, vergeAmt * 0.80);
float hG = gH;

// Cavity & displacement blade depth contrast (keeps 4K blade structure crisp from broadcast to close-up)
float bladeDepth = lerp(0.84, 1.15, smoothstep(0.28, 0.82, gCav * 0.60 + hG * 0.40));
gA = gA * bladeDepth;

// ---- combine authored macro wear + goalmouth / 20m / 65m wear masks
float effWearScale = max(WearAmount, 0.0) * max(WearIntensity, 0.0);
float wearBase = saturate(max(mac.r * effWearScale, zoneWear * saturate(effWearScale * 1.45 + 0.35)));
float scuffV = saturate(mac.b * ScuffAmount + zoneWear * 0.45);
float ragged = (v3.b - 0.5) * 0.85 + (v1.g - 0.5) * 0.55;
float tSoil = wearBase * 1.38 + scuffV * 0.42 + ragged * 0.34 * saturate(wearBase * 2.8) - hG * 0.44;
float bw = smoothstep(0.46, 0.96, tSoil);
// Partial trampled-turf yellowing/scuffing around worn earth edges (especially 20m / 65m / goalmouths)
float trampled = saturate(wearBase * 1.15 - bw * 0.55);

float dry = saturate(Dryness * (0.35 + 1.3 * mac.a) + 0.48 * wearBase + (v2.r - 0.5) * 0.28 * Dryness);
float pv = (mac.g - 0.5) * 1.8 * Patchiness + (v1.r - 0.5) * 0.72 + (v2.a - 0.5) * 0.68 + (v4.g - 0.5) * 0.55;

float gLum = dot(gA, float3(0.2126, 0.7152, 0.0722));
gA = lerp(gA, float3(0.46, 0.37, 0.15) * (gLum * 2.0 + 0.02), saturate(dry * 0.85 + trampled * 0.38));
gA = gA * GrassTint * max(1.0 + pv * 0.20, 0.45);
gA = lerp(gA, gA * float3(1.08, 1.04, 0.78), saturate(pv * 0.42));
float3 sA = sBC * SoilTint * lerp(1.0, 0.60, Wetness);

// ---- mowing: crisp 5.8 m pitch-aligned stripes (+/-4% brightness) + roller lean response
float sw = max(StripeWidth, 100.0);
float2 mp = P;
mp.x += (sin(P.y * 0.0029 + 0.8) * 4.5 + sin(P.y * 0.0087 + 2.2) * 2.0) * StripeWobble;
float2 rp = (StripeMode > 1.5) ? float2(mp.x + mp.y, mp.x - mp.y) * 0.70710678 : mp;
float cA = floor(rp.x / sw);
float cB = floor(rp.y / sw);
float fA = frac(rp.x / sw);
float fB = frac(rp.y / sw);
float par = (StripeMode < 0.5) ? fmod(cA + 4096.0, 2.0) : fmod(cA + cB + 4096.0, 2.0);
float edgeA = min(fA, 1.0 - fA) * sw;
float edgeB = min(fB, 1.0 - fB) * sw;
float edgeD = (StripeMode < 0.5) ? edgeA : min(edgeA, edgeB);
float sMain = (par * 2.0 - 1.0) * saturate(edgeD / 28.0);
float jit = frac(sin(cA * 12.9898 + cB * 78.233 * step(0.5, StripeMode)) * 43758.5453) - 0.5;
float yb = max(abs(P.y) - @TOUCH@, 0.0);
float border = smoothstep(-0.5, 16.0, abs(P.y) - @TOUCH@);
float bwid = max(BorderWidth, 100.0);
float bcell = floor(yb / bwid);
float bfr = frac(yb / bwid);
float sBorder = (fmod(bcell, 2.0) * 2.0 - 1.0) * saturate(min(bfr, 1.0 - bfr) * bwid / 24.0);
float2 lean = lerp(float2(0.0, sMain), float2(sBorder, 0.0), border);
float2 vh = CamVec.xy / max(length(CamVec.xy), 0.001);
float graze = pow(saturate(1.0 - CamVec.z), 0.75);
float aLean = dot(lean, vh);
// Calibrated for clean +/-4% brightness mowing stripes at default StripeContrast=0.14 (and fades gently on worn earth/verges)
float stripeMask = (1.0 - vergeMask * 0.72) * (1.0 - bw * 0.85);
float stripeLum = 1.0 + (-StripeContrast * 0.26 * aLean * graze + StripeContrast * 0.28 * sMain + jit * 0.05 * StripeContrast) * stripeMask;
gA = gA * max(stripeLum, 0.35);

// ---- compose 4K Megascans grass and worn earth
float3 albedo = lerp(gA, sA, bw);
float grassRough = clamp(grassR * lerp(0.95, 1.08, trampled), 0.72, 0.94);
float soilRough = clamp(max(sORH.y, 0.85) + trampled * 0.06, 0.80, 0.96);
float rough = lerp(grassRough, soilRough, bw) * RoughnessScale;
rough = rough * (1.0 + Sheen * 0.25 * aLean * graze * (1.0 - bw));
rough = lerp(rough, rough * 0.55, Wetness * bw);
float grassAO = saturate(gAO * lerp(0.80, 1.02, gCav));
float ao = lerp(1.0, lerp(grassAO, sORH.x, bw), AOStrength);
float2 bladeGrainN = (v3.rg - 0.5) * 0.16 * (1.0 - bw);
float2 nxy = lerp(grassN * 1.22, sN * 1.15, bw) * NormalStrength + bladeGrainN + lean * (StripeLean * 0.28) * (1.0 - bw) * (1.0 - vergeMask * 0.7);

// ---- paint: exact GAA markings + stencils, worn organically with chalky roughness variation (0.55-0.75)
float2 wob = float2(sin(P.y * 0.0131 + 1.7) + 0.5 * sin(P.y * 0.0377 + 0.2),
                    sin(P.x * 0.0117 + 0.3) + 0.5 * sin(P.x * 0.0331 + 2.4)) * 0.28;
float2 pw = P + wob;
{paint_code}
float edgeW = cover * (1.0 - cover) * 4.0;
float breakup = (hG - 0.48) * 1.55 + (v3.b - 0.5) * 0.65;
cover = saturate(cover + breakup * edgeW * 0.52);
float worn = saturate(PaintWear * (0.14 + wearBase * 1.05 + (v2.g - 0.5) * 0.75 + scuffV * 0.45));
cover = cover * (1.0 - 0.68 * worn) * PaintEnabled;
float chalkNoise = saturate(v3.r * 0.48 + v1.b * 0.30 + (1.0 - gCav) * 0.22);
float3 paintAlb = PaintColor * (0.84 + 0.28 * (hG - 0.48) - 0.06 * chalkNoise) * lerp(1.0, 0.92, dry * (1.0 - bw));
float paintRough = lerp(0.55, 0.75, chalkNoise);
albedo = lerp(albedo, paintAlb, cover * 0.93);
rough = lerp(rough, paintRough, cover);
nxy = nxy * lerp(1.0, 0.72, cover);

// ---- subtle velvet grazing blade sheen (physically matte dielectric; zero silver glare under floodlights!)
float grazeSpark = pow(saturate(1.0 - CamVec.z), 1.65);
float bladeCrest = smoothstep(0.48, 0.86, hG) * smoothstep(0.35, 0.80, gCav);
float sheenDrive = 0.20 + saturate(Sheen) * 0.45;
float glint = bladeCrest * grazeSpark * (1.0 - bw) * (1.0 - cover * 0.75);
albedo = albedo + gA * (glint * 0.06 * sheenDrive) * (1.0 - bw) * (1.0 - cover);
rough = max(lerp(rough, 0.68, saturate(glint * 0.22 * sheenDrive)), lerp(0.68, 0.55, cover));
float spec = saturate(0.26 + glint * 0.08 * sheenDrive - bw * 0.08);

float nl = length(nxy);
nxy = nxy * min(1.0, 0.98 / max(nl, 0.001));
OutNormal = normalize(float3(nxy, sqrt(saturate(1.0 - dot(nxy, nxy)))));
OutRoughness = saturate(rough);
OutSpecular = spec;
OutAO = ao;
return albedo;
"""
    code = (
        body.replace("@PW@", f"{C.SURFACE_SIZE[0]:.6f}")
        .replace("@PH@", f"{C.SURFACE_SIZE[1]:.6f}")
        .replace("@TOUCH@", f"{C.TOUCHLINE:.6f}")
    )
    assert_hwrt_safe(code, "M_PitchTurf")
    return code


def upgrade_pitch_turf_material(ms_textures: dict, existing_turf: dict):
    material = make_or_replace_material(TURF_ROOT, "M_PitchTurf")
    for flag in ("used_with_nanite", "used_with_instanced_static_meshes"):
        try:
            material.set_editor_property(flag, True)
        except Exception:
            pass

    uv = expr(material, unreal.MaterialExpressionTextureCoordinate, -1700, -400)
    dx = expr(material, unreal.MaterialExpressionDDX, -1420, -480)
    dy = expr(material, unreal.MaterialExpressionDDY, -1420, -340)
    wire(uv, "", dx, "")
    wire(uv, "", dy, "")
    camera = expr(material, unreal.MaterialExpressionCameraVectorWS, -1700, -160)
    wired = [("UV", uv), ("dUVdx", dx), ("dUVdy", dy), ("CamVec", camera)]

    tex_defs = [
        ("TexGrassBC", "GrassBC", ms_textures["T_GrassCut_pjxmH0_BaseColor"], "color"),
        ("TexGrassN", "GrassN", ms_textures["T_GrassCut_pjxmH0_Normal"], "normal"),
        ("TexGrassRough", "GrassRough", ms_textures["T_GrassCut_pjxmH0_Roughness"], "masks"),
        ("TexGrassAO", "GrassAO", ms_textures["T_GrassCut_pjxmH0_AO"], "masks"),
        ("TexGrassCavity", "GrassCavity", ms_textures["T_GrassCut_pjxmH0_Cavity"], "masks"),
        ("TexGrassDisp", "GrassDisp", ms_textures["T_GrassCut_pjxmH0_Displacement"], "masks"),
        ("TexVergeBC", "VergeGrassBC", ms_textures["T_Grass_pe1j3ds0_BaseColor"], "color"),
        ("TexVergeN", "VergeGrassN", ms_textures["T_Grass_pe1j3ds0_Normal"], "normal"),
        ("TexVergeRough", "VergeGrassRough", ms_textures["T_Grass_pe1j3ds0_Roughness"], "masks"),
        ("TexSoilBC", "SoilBC", existing_turf["T_PitchSoil_BC"], "color"),
        ("TexSoilN", "SoilN", existing_turf["T_PitchSoil_N"], "normal"),
        ("TexSoilORH", "SoilORH", existing_turf["T_PitchSoil_ORH"], "masks"),
        ("TexMacro", "Macro", existing_turf["T_PitchMacro_M"], "masks"),
        ("TexVar", "Variation", existing_turf["T_PitchVariation_M"], "masks"),
        ("TexStencil", "Stencils", existing_turf["T_PitchStencils_M"], "masks"),
    ]
    y = 0
    for input_name, param_name, tex_obj, kind in tex_defs:
        node = expr(
            material,
            unreal.MaterialExpressionTextureObjectParameter,
            -1700,
            y,
            parameter_name=param_name,
            texture=tex_obj,
            sampler_type=SAMPLER_KINDS[kind],
            group="Textures",
        )
        wired.append((input_name, node))
        y += 120

    # Preserve ALL existing M_PitchTurf scalar parameters + add WearIntensity, VergeTileCm, VergeBlend
    scalar_defs = [
        ("StripeWidth", 580.0, "Mowing"),
        ("StripeContrast", 0.14, "Mowing"),
        ("StripeMode", 0.0, "Mowing"),
        ("StripeWobble", 1.0, "Mowing"),
        ("StripeLean", 0.14, "Mowing"),
        ("BorderWidth", 300.0, "Mowing"),
        ("Sheen", 0.35, "Mowing"),
        ("WearAmount", 0.28, "Wear"),
        ("WearIntensity", 1.0, "Wear"),
        ("Dryness", 0.04, "Wear"),
        ("Patchiness", 0.80, "Wear"),
        ("ScuffAmount", 1.0, "Wear"),
        ("Wetness", 0.0, "Wear"),
        ("PaintEnabled", 1.0, "Paint"),
        ("PaintWidth", 10.0, "Paint"),
        ("PaintWear", 0.22, "Paint"),
        ("NormalStrength", 1.0, "Surface"),
        ("RoughnessScale", 1.0, "Surface"),
        ("AOStrength", 1.0, "Surface"),
        ("GrassTileCm", 140.0, "Surface"),
        ("VergeTileCm", 115.0, "Surface"),
        ("VergeBlend", 0.65, "Surface"),
        ("SoilTileCm", 300.0, "Surface"),
    ]
    y = 0
    for pname, default, grp in scalar_defs:
        node = expr(
            material,
            unreal.MaterialExpressionScalarParameter,
            -1300,
            y,
            parameter_name=pname,
            default_value=default,
            group=grp,
        )
        wired.append((pname, node))
        y += 80

    vector_defs = [
        ("GrassTint", (0.25, 0.47, 0.14), "Colour"),
        ("SoilTint", (0.85, 0.80, 0.72), "Colour"),
        ("PaintColor", (0.86, 0.88, 0.85), "Paint"),
    ]
    for pname, default, grp in vector_defs:
        node = expr(
            material,
            unreal.MaterialExpressionVectorParameter,
            -1300,
            y,
            parameter_name=pname,
            default_value=unreal.LinearColor(*default, 1.0),
            group=grp,
        )
        wired.append((pname, node))
        y += 110

    core = expr(
        material,
        unreal.MaterialExpressionCustom,
        -700,
        0,
        code=megascans_pitch_turf_hlsl(),
        description="PitchTurfMegascans4K",
        output_type=CMOT.CMOT_FLOAT3,
    )
    c_ins = []
    for name, _ in wired:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", name)
        c_ins.append(ci)
    core.set_editor_property("inputs", c_ins)

    c_outs = []
    for oname, otype in (
        ("OutNormal", CMOT.CMOT_FLOAT3),
        ("OutRoughness", CMOT.CMOT_FLOAT1),
        ("OutSpecular", CMOT.CMOT_FLOAT1),
        ("OutAO", CMOT.CMOT_FLOAT1),
    ):
        co = unreal.CustomOutput()
        co.set_editor_property("output_name", oname)
        co.set_editor_property("output_type", otype)
        c_outs.append(co)
    core.set_editor_property("additional_outputs", c_outs)

    for input_name, node in wired:
        wire(node, "", core, input_name)

    for out_name, prop in (
        ("", MP.MP_BASE_COLOR),
        ("OutNormal", MP.MP_NORMAL),
        ("OutRoughness", MP.MP_ROUGHNESS),
        ("OutSpecular", MP.MP_SPECULAR),
        ("OutAO", MP.MP_AMBIENT_OCCLUSION),
    ):
        if not MAT.connect_material_property(core, out_name, prop):
            raise RuntimeError(f"Could not connect M_PitchTurf {prop}")

    MAT.recompile_material(material)
    EDIT.save_loaded_asset(material, only_if_is_dirty=False)
    log_mat_stats(f"{TURF_ROOT}/M_PitchTurf", material)
    return material


# ====================================================================================================================
# 4. UPGRADE M_TurfShells (SYNCED 4K MEGASCANS GRASS + 5.8 m STRIPES + WEAR + CHALKY LINES)
# ====================================================================================================================


def megascans_turf_shells_hlsl() -> str:
    paint_code = M._paint_lines().replace("TexStencilSampler", "TexMacroSampler")
    body = f"""
// Pitch coordinates matching SM_PitchSurface bit-for-bit (centimetres, X to +X goal, Y toward near broadcast side)
float2 P = float2((UV.x - 0.5) * @PW@, (UV.y - 0.5) * @PH@);
float2 dPdx = dUVdx * float2(@PW@, @PH@);
float2 dPdy = dUVdy * float2(@PW@, @PH@);
float2 fpx = abs(dPdx) + abs(dPdy);

float shellH = saturate(VCol.r);
float shellNorm = saturate((shellH - 0.14) / 0.86);
float shellThresh = shellH * 0.86;
float camDist = length(CamPos - WorldPos);
float distFade = 1.0 - smoothstep(FadeStartCm, FadeEndCm, camDist);
float distBlend = smoothstep(FadeStartCm * 0.82, FadeEndCm, camDist);

// ---- mowing stripe polarity & lean direction (100% synced to M_PitchTurf, 5.8 m default)
float sw = max(StripeWidth, 100.0);
float2 mp = P;
mp.x += (sin(P.y * 0.0029 + 0.8) * 4.5 + sin(P.y * 0.0087 + 2.2) * 2.0) * StripeWobble;
float2 rp = (StripeMode > 1.5) ? float2(mp.x + mp.y, mp.x - mp.y) * 0.70710678 : mp;
float cA = floor(rp.x / sw);
float cB = floor(rp.y / sw);
float fA = frac(rp.x / sw);
float fB = frac(rp.y / sw);
float par = (StripeMode < 0.5) ? fmod(cA + 4096.0, 2.0) : fmod(cA + cB + 4096.0, 2.0);
float edgeA = min(fA, 1.0 - fA) * sw;
float edgeB = min(fB, 1.0 - fB) * sw;
float edgeD = (StripeMode < 0.5) ? edgeA : min(edgeA, edgeB);
float sMain = (par * 2.0 - 1.0) * saturate(edgeD / 28.0);
float jit = frac(sin(cA * 12.9898 + cB * 78.233 * step(0.5, StripeMode)) * 43758.5453) - 0.5;
float yb = max(abs(P.y) - @TOUCH@, 0.0);
float border = smoothstep(-0.5, 16.0, abs(P.y) - @TOUCH@);
float bwid = max(BorderWidth, 100.0);
float bcell = floor(yb / bwid);
float bfr = frac(yb / bwid);
float sBorder = (fmod(bcell, 2.0) * 2.0 - 1.0) * saturate(min(bfr, 1.0 - bfr) * bwid / 24.0);
float2 lean = lerp(float2(0.0, sMain), float2(sBorder, 0.0), border);

// ---- dual-scale rotated blade shell sampling (shared wrap sampler TexBladeSampler)
float tile = max(TileCm, 12.0);
float2 P_shell = P + lean * (shellNorm * 1.45);
float2 uv1 = P_shell / tile;
float2 gx1 = (dPdx / tile) * 0.78;
float2 gy1 = (dPdy / tile) * 0.78;
float4 s1 = TexBlade.SampleGrad(TexBladeSampler, uv1, gx1, gy1);

float2x2 rot37 = float2x2(0.7986355, -0.6018150, 0.6018150, 0.7986355);
float tile2 = tile * 1.37;
float2 uv2 = mul(P_shell / tile2, rot37) + float2(0.31, 0.67);
float2 gx2 = mul((dPdx / tile2) * 0.78, rot37);
float2 gy2 = mul((dPdy / tile2) * 0.78, rot37);
float4 s2 = TexBlade.SampleGrad(TexBladeSampler, uv2, gx2, gy2);

float h1 = s1.r;
float h2 = s2.r * 0.90;
bool pick1 = (h1 >= h2);
float bladeHeight = pick1 ? h1 : h2;
float bHash = pick1 ? s1.g : s2.g;
float bLean = pick1 ? s1.b : s2.b;
float tuftCluster = saturate(s1.a * 0.65 + s2.a * 0.35);

// ---- pitch macro, variation, and realistic goalmouth / 20m / 65m wear
float4 mac = TexMacro.SampleGrad(TexMacroSampler, UV, dUVdx, dUVdy);
float4 v1 = TexVar.SampleGrad(TexBladeSampler, P / 410.0, dPdx / 410.0, dPdy / 410.0);
float4 v2 = TexVar.SampleGrad(TexBladeSampler, P / 1370.0 + 0.37, dPdx / 1370.0, dPdy / 1370.0);
float4 v3 = TexVar.SampleGrad(TexBladeSampler, P / 97.0 + 0.71, dPdx / 97.0, dPdy / 97.0);
float4 v4 = TexVar.SampleGrad(TexBladeSampler, P / 2950.0 + 0.19, dPdx / 2950.0, dPdy / 2950.0);
{PITCH_WEAR_ZONES_HLSL}

float effWearScale = max(WearAmount, 0.0) * max(WearIntensity, 0.0);
float wearBase = saturate(max(mac.r * effWearScale, zoneWear * saturate(effWearScale * 1.45 + 0.35)));
float scuffV = saturate(mac.b * ScuffAmount + zoneWear * 0.45);
float ragged = (v3.b - 0.5) * 0.85 + (v1.g - 0.5) * 0.55;
float tSoil = wearBase * 1.38 + scuffV * 0.42 + ragged * 0.34 * saturate(wearBase * 2.8) - 0.48 * 0.44;
float bw = smoothstep(0.46, 0.96, tSoil);
float trampled = saturate(wearBase * 1.15 - bw * 0.55);

// Worn goalmouths, 20m & 65m zones naturally thin/shorten grass blades into trampled stubble; outer verges stay slightly fuller
float effHeight = bladeHeight * lerp(1.0, 0.22, bw) * lerp(1.0, 0.76, trampled) * lerp(1.0, 1.08, vergeMask * 0.5);
float bladeEdge = smoothstep(shellThresh - 0.025, shellThresh + 0.045, effHeight);
OutOpacityMask = bladeEdge * distFade;

// ---- 4K Megascans Grass_Cut_pjxmH0 + Grass_pe1j3ds0 synced 1:1 to M_PitchTurf (zero seam!)
float gTile = max(GrassTileCm, 25.0);
float2 gUV1 = P / gTile;
float2 gUV2 = mul(P / (gTile * 3.17), rot37) + float2(0.37, 0.61);
float3 gBC1 = TexGrassBC.SampleGrad(TexBladeSampler, gUV1, dPdx / gTile, dPdy / gTile).rgb;
float3 gBC2 = TexGrassBC.SampleGrad(TexBladeSampler, gUV2, mul(dPdx / (gTile * 3.17), rot37), mul(dPdy / (gTile * 3.17), rot37)).rgb;
float3 cutBalanced = lerp(gBC1, gBC2, 0.32) * float3(0.62, 1.06, 0.90);

float vTile = max(VergeTileCm, 25.0);
float3 vBC1 = TexVergeBC.SampleGrad(TexBladeSampler, P / vTile, dPdx / vTile, dPdy / vTile).rgb;
float3 vergeBalanced = vBC1 * float3(2.15, 3.25, 2.95);

float microVerge = saturate((v2.a * 0.55 + v4.r * 0.45 - 0.35) * 0.65) * 0.18;
float vergeAmt = saturate(max(microVerge, vergeMask * VergeBlend));
float3 gA = lerp(cutBalanced, vergeBalanced, vergeAmt);

// Subtle per-blade warm/cool chlorophyll richness centered at 1.0
float bladeVar = (bHash - 0.5) * 0.22;
gA = gA * (1.0 + bladeVar);
gA = lerp(gA, gA * float3(1.10, 1.04, 0.84), saturate((bHash - 0.45) * 0.85));

float dry = saturate(Dryness * (0.35 + 1.3 * mac.a) + 0.48 * wearBase + (v2.r - 0.5) * 0.28 * Dryness);
float pv = (mac.g - 0.5) * 1.8 * Patchiness + (v1.r - 0.5) * 0.72 + (v2.a - 0.5) * 0.68 + (v4.g - 0.5) * 0.55;
float gLum = dot(gA, float3(0.2126, 0.7152, 0.0722));
gA = lerp(gA, float3(0.46, 0.37, 0.15) * (gLum * 2.0 + 0.02), saturate(dry * 0.85 + trampled * 0.38));
gA = gA * GrassTint * max(1.0 + pv * 0.20, 0.45);
gA = lerp(gA, gA * float3(1.08, 1.04, 0.78), saturate(pv * 0.42));

float2 vh = CamVec.xy / max(length(CamVec.xy), 0.001);
float graze = pow(saturate(1.0 - CamVec.z), 0.75);
float aLean = dot(lean, vh);
float stripeMask = (1.0 - vergeMask * 0.72) * (1.0 - bw * 0.85);
float stripeLum = 1.0 + (-StripeContrast * 0.26 * aLean * graze + StripeContrast * 0.28 * sMain + jit * 0.05 * StripeContrast) * stripeMask;
gA = gA * max(stripeLum, 0.35);

float sTile = max(SoilTileCm, 20.0);
float3 sBC = TexSoilBC.SampleGrad(TexBladeSampler, P / sTile, dPdx / sTile, dPdy / sTile).rgb;
float3 sA = sBC * SoilTint * lerp(1.0, 0.60, Wetness);
float3 albedo = lerp(gA, sA, bw * 0.82);

// ---- root-to-tip shading converging smoothly to 1.0 across shell distance fadeout
float tuftRootAO = lerp(0.86, 1.06, tuftCluster);
float rootShade = lerp(0.54 * tuftRootAO, 1.16, pow(shellNorm, 0.86));
float rootToTip = lerp(rootShade, 1.0, distBlend * 0.86);
albedo = albedo * rootToTip;

// ---- crisp white pitch lines & Inter.ttf stencils with chalky roughness (0.55-0.75)
float2 wob = float2(sin(P.y * 0.0131 + 1.7) + 0.5 * sin(P.y * 0.0377 + 0.2),
                    sin(P.x * 0.0117 + 0.3) + 0.5 * sin(P.x * 0.0331 + 2.4)) * 0.28;
float2 pw = P + wob;
{paint_code}
float edgeW = cover * (1.0 - cover) * 4.0;
float breakup = (bladeHeight - 0.48) * 1.35 + (v3.b - 0.5) * 0.55;
cover = saturate(cover + breakup * edgeW * 0.48);
float worn = saturate(PaintWear * (0.14 + wearBase * 1.05 + (v2.g - 0.5) * 0.75 + scuffV * 0.45));
cover = cover * (1.0 - 0.68 * worn) * PaintEnabled;
float paintTip = lerp(0.42, 1.0, smoothstep(0.06, 0.50, shellNorm));
float chalkNoise = saturate(v3.r * 0.50 + v1.b * 0.30 + (1.0 - bladeHeight) * 0.20);
float3 paintAlb = PaintColor * lerp(0.78, 1.03, shellNorm) * (1.0 - 0.05 * chalkNoise) * lerp(1.0, 0.92, dry * (1.0 - bw));
albedo = lerp(albedo, paintAlb, cover * paintTip * 0.94);

// ---- skyward-tilted world-space micro-blade normals & velvet matte-grass specular (zero floodlight glare!)
float bladeAng = bLean * 6.2831853;
float2 bladeDir = float2(cos(bladeAng), sin(bladeAng));
float2 microTilt = bladeDir * (0.12 + 0.10 * shellNorm) + lean * (StripeLean * 0.28) * (1.0 - vergeMask * 0.7);
OutNormal = normalize(float3(microTilt.x, microTilt.y, 1.0));

float grazeView = pow(saturate(1.0 - CamVec.z), 1.65);
float bladeAlign = saturate(abs(dot(bladeDir, vh)) * 0.65 + 0.35);
float tipSparkle = saturate(shellNorm * 1.05) * bladeAlign * grazeView * (1.0 - bw) * (1.0 - cover * 0.70);
float anisoFactor = tipSparkle * (AnisoGlint * 0.35 + Sheen * 0.25);

float rough = lerp(0.86, 0.72, shellNorm) * (1.0 + Sheen * 0.20 * aLean * graze * (1.0 - bw));
rough = max(lerp(rough, 0.66, saturate(anisoFactor * 0.40)), 0.66);
rough = lerp(rough, lerp(0.55, 0.75, chalkNoise), cover);
rough = lerp(rough, 0.90, saturate(bw + trampled * 0.45));

OutRoughness = saturate(rough);
OutSpecular = saturate(0.26 + anisoFactor * 0.08 - bw * 0.08);
OutAO = lerp(lerp(0.60 * tuftRootAO, 1.0, shellNorm), 1.0, distBlend);
OutSubsurface = albedo * Translucency * lerp(0.28, 1.0, shellNorm) * (1.0 - cover * 0.72) * (1.0 - bw * 0.85);
return albedo;
"""
    code = (
        body.replace("@PW@", f"{C.SURFACE_SIZE[0]:.6f}")
        .replace("@PH@", f"{C.SURFACE_SIZE[1]:.6f}")
        .replace("@TOUCH@", f"{C.TOUCHLINE:.6f}")
    )
    assert_hwrt_safe(code, "M_TurfShells")
    return code


TURF_SHELLS_WPO_HLSL = """
float shellH = saturate(VCol.r);
float shellNorm = saturate((shellH - 0.14) / 0.86);
float tipFactor = shellNorm * shellNorm;
float camDist = length(CamPos - WorldPos);
float distFade = 1.0 - smoothstep(FadeStartCm * 0.85, FadeEndCm, camDist);
float phase = Time * 1.95 + WorldPos.x * 0.0085 + WorldPos.y * 0.0062;
float gust = sin(phase) * 0.65 + sin(phase * 1.71 + 1.3) * 0.35;
float sway = gust * WindStrength * tipFactor * distFade;
return float3(sway, sway * 0.52, 0.0);
"""


def upgrade_turf_shells_material(ms_textures: dict, existing_turf: dict, blade_tex: unreal.Texture2D):
    m = make_or_replace_material(GRASS3D_ROOT, "M_TurfShells")
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("tangent_space_normal", False)
    m.set_editor_property("dither_opacity_mask", True)
    m.set_editor_property("opacity_mask_clip_value", 0.333)
    m.set_editor_property("used_with_nanite", False)
    m.set_editor_property("used_with_instanced_static_meshes", True)

    uv = expr(m, unreal.MaterialExpressionTextureCoordinate, -1650, -520)
    dx = expr(m, unreal.MaterialExpressionDDX, -1400, -600)
    dy = expr(m, unreal.MaterialExpressionDDY, -1400, -470)
    wire(uv, "", dx, "")
    wire(uv, "", dy, "")

    wp = expr(m, unreal.MaterialExpressionWorldPosition, -1650, -340)
    wp.set_editor_property(
        "world_position_shader_offset",
        unreal.WorldPositionIncludedOffsets.WPT_EXCLUDE_ALL_SHADER_OFFSETS,
    )
    cam_pos = expr(m, unreal.MaterialExpressionCameraPositionWS, -1650, -210)
    cam_vec = expr(m, unreal.MaterialExpressionCameraVectorWS, -1650, -90)
    vcol = expr(m, unreal.MaterialExpressionVertexColor, -1650, 30)

    wired = [
        ("UV", uv),
        ("dUVdx", dx),
        ("dUVdy", dy),
        ("WorldPos", wp),
        ("CamPos", cam_pos),
        ("CamVec", cam_vec),
        ("VCol", vcol),
    ]

    tex_defs = [
        ("TexBlade", "BladeShell", blade_tex, "linear_color"),
        ("TexGrassBC", "GrassBC", ms_textures["T_GrassCut_pjxmH0_BaseColor"], "color"),
        ("TexVergeBC", "VergeGrassBC", ms_textures["T_Grass_pe1j3ds0_BaseColor"], "color"),
        ("TexSoilBC", "SoilBC", existing_turf["T_PitchSoil_BC"], "color"),
        ("TexMacro", "Macro", existing_turf["T_PitchMacro_M"], "linear_color"),
        ("TexVar", "Variation", existing_turf["T_PitchVariation_M"], "linear_color"),
        ("TexStencil", "Stencils", existing_turf["T_PitchStencils_M"], "masks"),
    ]
    y = 180
    for in_name, param_name, tex_obj, kind in tex_defs:
        node = expr(
            m,
            unreal.MaterialExpressionTextureObjectParameter,
            -1650,
            y,
            parameter_name=param_name,
            texture=tex_obj,
            sampler_type=SAMPLER_KINDS[kind],
            group="Textures",
        )
        wired.append((in_name, node))
        y += 120

    scalar_defs = [
        ("TileCm", 42.0, "Shells"),
        ("FadeStartCm", 5000.0, "Shells"),
        ("FadeEndCm", 7400.0, "Shells"),
        ("StripeWidth", 580.0, "Mowing"),
        ("StripeContrast", 0.14, "Mowing"),
        ("StripeMode", 0.0, "Mowing"),
        ("StripeWobble", 1.0, "Mowing"),
        ("StripeLean", 0.14, "Mowing"),
        ("BorderWidth", 300.0, "Mowing"),
        ("Sheen", 0.35, "Mowing"),
        ("WearAmount", 0.28, "Wear"),
        ("WearIntensity", 1.0, "Wear"),
        ("Patchiness", 0.80, "Wear"),
        ("Dryness", 0.04, "Wear"),
        ("ScuffAmount", 1.0, "Wear"),
        ("Wetness", 0.0, "Wear"),
        ("PaintEnabled", 1.0, "Paint"),
        ("PaintWidth", 10.0, "Paint"),
        ("PaintWear", 0.22, "Paint"),
        ("GrassTileCm", 140.0, "Surface"),
        ("VergeTileCm", 115.0, "Surface"),
        ("VergeBlend", 0.65, "Surface"),
        ("SoilTileCm", 300.0, "Surface"),
        ("Translucency", 0.34, "Surface"),
        ("AnisoGlint", 0.32, "Surface"),
    ]
    scalar_nodes = {}
    y = 180
    for pname, default, grp in scalar_defs:
        node = expr(
            m,
            unreal.MaterialExpressionScalarParameter,
            -1250,
            y,
            parameter_name=pname,
            default_value=default,
            group=grp,
        )
        scalar_nodes[pname] = node
        wired.append((pname, node))
        y += 80

    vector_defs = [
        ("GrassTint", (0.25, 0.47, 0.14), "Colour"),
        ("SoilTint", (0.85, 0.80, 0.72), "Colour"),
        ("PaintColor", (0.86, 0.88, 0.85), "Paint"),
    ]
    for pname, default, grp in vector_defs:
        wired.append(
            (
                pname,
                expr(
                    m,
                    unreal.MaterialExpressionVectorParameter,
                    -1250,
                    y,
                    parameter_name=pname,
                    group=grp,
                    default_value=unreal.LinearColor(*default, 1.0),
                ),
            )
        )
        y += 110

    core = expr(
        m,
        unreal.MaterialExpressionCustom,
        -680,
        0,
        code=megascans_turf_shells_hlsl(),
        description="TurfShellMegascans4K",
        output_type=CMOT.CMOT_FLOAT3,
    )
    c_ins = []
    for name, _ in wired:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", name)
        c_ins.append(ci)
    core.set_editor_property("inputs", c_ins)

    c_outs = []
    for oname, otype in (
        ("OutNormal", CMOT.CMOT_FLOAT3),
        ("OutRoughness", CMOT.CMOT_FLOAT1),
        ("OutSpecular", CMOT.CMOT_FLOAT1),
        ("OutAO", CMOT.CMOT_FLOAT1),
        ("OutSubsurface", CMOT.CMOT_FLOAT3),
        ("OutOpacityMask", CMOT.CMOT_FLOAT1),
    ):
        co = unreal.CustomOutput()
        co.set_editor_property("output_name", oname)
        co.set_editor_property("output_type", otype)
        c_outs.append(co)
    core.set_editor_property("additional_outputs", c_outs)

    for name, node in wired:
        wire(node, "", core, name)

    tm = expr(m, unreal.MaterialExpressionTime, -1250, -860)
    wind_str = expr(
        m,
        unreal.MaterialExpressionScalarParameter,
        -1250,
        -760,
        parameter_name="WindStrength",
        default_value=0.35,
        group="Shells",
    )
    wpo = expr(
        m,
        unreal.MaterialExpressionCustom,
        -680,
        -760,
        code=TURF_SHELLS_WPO_HLSL,
        description="TurfShellWPO",
        output_type=CMOT.CMOT_FLOAT3,
    )
    wpo_wired = [
        ("WorldPos", wp),
        ("CamPos", cam_pos),
        ("VCol", vcol),
        ("Time", tm),
        ("WindStrength", wind_str),
        ("FadeStartCm", scalar_nodes["FadeStartCm"]),
        ("FadeEndCm", scalar_nodes["FadeEndCm"]),
    ]
    w_ins = []
    for name, _ in wpo_wired:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", name)
        w_ins.append(ci)
    wpo.set_editor_property("inputs", w_ins)
    for name, node in wpo_wired:
        wire(node, "", wpo, name)

    for src, pin, prop in (
        (core, "", MP.MP_BASE_COLOR),
        (core, "OutNormal", MP.MP_NORMAL),
        (core, "OutRoughness", MP.MP_ROUGHNESS),
        (core, "OutSpecular", MP.MP_SPECULAR),
        (core, "OutAO", MP.MP_AMBIENT_OCCLUSION),
        (core, "OutSubsurface", MP.MP_SUBSURFACE_COLOR),
        (core, "OutOpacityMask", MP.MP_OPACITY_MASK),
        (wpo, "", MP.MP_WORLD_POSITION_OFFSET),
    ):
        if not MAT.connect_material_property(src, pin, prop):
            raise RuntimeError(f"Failed to connect {prop} on M_TurfShells")

    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)
    log_mat_stats(f"{GRASS3D_ROOT}/M_TurfShells", m)
    return m


# ====================================================================================================================
# 5. HELMET SHELL TEAM-COLOUR POLISH (M_HurlingHelmet_MH + MI_Helmet_Shell)
# ====================================================================================================================


def polish_helmet_materials():
    """Upgrade M_HurlingHelmet_MH and MI_Helmet_Shell so team polycarbonate shells read vividly in royal blue /
    emerald / crimson / gold / white under sunlight, shadows, and stadium floodlights while preserving MI_Helmet_Trim
    (dark rubber) and MI_Helmet_Faceguard (brushed steel) via IsShellSlot=0.0 default."""
    t_helm_n = load_required(f"{SURFACES_ROOT}/T_HurlerHelmet_N", unreal.Texture2D)
    t_helm_r = load_required(f"{SURFACES_ROOT}/T_HurlerHelmet_R", unreal.Texture2D)

    m = make_or_replace_material(HELMET_ROOT, "M_HurlingHelmet_MH")
    m.set_editor_property("used_with_skeletal_mesh", True)
    m.set_editor_property("use_material_attributes", True)
    # SM_HurlingHelmet_MH's outer polycarbonate shell dome uses inward quad winding; two_sided=True ensures
    # the outer team-coloured shell always renders cleanly with flipped outward normals over the inner liner.
    m.set_editor_property("two_sided", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_CLEAR_COAT)

    uv1 = expr(m, unreal.MaterialExpressionTextureCoordinate, -1480, 120, coordinate_index=1)
    vc = expr(m, unreal.MaterialExpressionVertexColor, -1380, 520)

    default_royal = unreal.LinearColor(0.06, 0.24, 0.72, 1.0)
    color_p = expr(
        m, unreal.MaterialExpressionVectorParameter, -1100, -760,
        parameter_name="Color", default_value=default_royal, group="Team",
    )
    primary_p = expr(
        m, unreal.MaterialExpressionVectorParameter, -1100, -580,
        parameter_name="PrimaryColor", default_value=default_royal, group="Team",
    )
    helmet_col_p = expr(
        m, unreal.MaterialExpressionVectorParameter, -1100, -400,
        parameter_name="HelmetColor", default_value=default_royal, group="Team",
    )
    is_shell_p = expr(
        m, unreal.MaterialExpressionScalarParameter, -1100, -240,
        parameter_name="IsShellSlot", default_value=0.0, group="Team",
    )
    cc_p = expr(
        m, unreal.MaterialExpressionScalarParameter, -1100, -140,
        parameter_name="ClearCoat", default_value=0.85, group="Surface",
    )
    ccr_p = expr(
        m, unreal.MaterialExpressionScalarParameter, -1100, -50,
        parameter_name="ClearCoatRoughness", default_value=0.08, group="Surface",
    )
    metal_p = expr(
        m, unreal.MaterialExpressionScalarParameter, -1100, 40,
        parameter_name="Metallic", default_value=0.02, group="Surface",
    )
    rough_p = expr(
        m, unreal.MaterialExpressionScalarParameter, -1100, 130,
        parameter_name="Roughness", default_value=0.22, group="Surface",
    )
    mud_p = expr(
        m, unreal.MaterialExpressionScalarParameter, -1100, 560,
        parameter_name="MudAmount", default_value=0.0, group="Wear",
    )
    sweat_p = expr(
        m, unreal.MaterialExpressionScalarParameter, -1100, 650,
        parameter_name="SweatAmount", default_value=0.0, group="Wear",
    )

    d_n = expr(
        m, unreal.MaterialExpressionTextureSampleParameter2D, -860, 220,
        parameter_name="DetailNormal", texture=t_helm_n, sampler_type=S.SAMPLERTYPE_NORMAL,
    )
    d_r = expr(
        m, unreal.MaterialExpressionTextureSampleParameter2D, -860, 440,
        parameter_name="DetailMask", texture=t_helm_r, sampler_type=S.SAMPLERTYPE_MASKS,
    )
    wire(uv1, "", d_n, "UVs")
    wire(uv1, "", d_r, "UVs")

    helm_bc_code = """
float3 col = SlotCol;
if (IsShell > 0.5)
{
    // Respect HelmetColor, PrimaryColor, and Color (matching UHurlMetaHumanRigComponent::ApplyHelmetMaterials)
    float3 defCol = float3(0.06, 0.24, 0.72);
    float3 shellIn = SlotCol;
    if (length(PrimaryCol - defCol) > 0.002) shellIn = PrimaryCol;
    if (length(HelmetCol - defCol) > 0.002) shellIn = HelmetCol;

    // Glossy GAA polycarbonate pigment lift: keeps royal blue, emerald, crimson, and gold vivid under ACES Filmic
    // + clearcoat Fresnel + shadow/floodlight conditions, while keeping white pure and charcoal dark graphite.
    float maxC = max(shellIn.r, max(shellIn.g, shellIn.b));
    float minC = min(shellIn.r, min(shellIn.g, shellIn.b));
    float chroma = maxC - minC;
    float chromaWeight = smoothstep(0.02, 0.14, chroma);
    float3 vividLift = saturate(pow(max(shellIn, 0.0001), 0.72) * 1.12);
    float3 neutralLift = lerp(max(shellIn * 1.65, float3(0.036, 0.040, 0.046)), shellIn, smoothstep(0.25, 0.65, maxC));
    col = lerp(neutralLift, vividLift, chromaWeight);
}
// Subtle clash scuff whitening on polycarbonate shell; clean brushed steel on metallic faceguard
float scuff = (1.0 - saturate(BaseMetal)) * DetR.b * 0.14;
col = lerp(col, col * 0.86 + float3(0.11, 0.11, 0.11), scuff);
col *= lerp(IsShell > 0.5 ? 0.88 : 0.78, 1.0, saturate(VC.b));
float mudMask = saturate(VC.r * MudAmt * 1.35);
col = lerp(col, float3(0.045, 0.032, 0.020), mudMask * 0.85);
return saturate(col);
"""
    assert_hwrt_safe(helm_bc_code, "M_HurlingHelmet_MH_BC")

    helm_bc = expr(
        m, unreal.MaterialExpressionCustom, -320, -280,
        code=helm_bc_code, description="HelmetBaseColor", output_type=CMOT.CMOT_FLOAT3,
    )
    bc_inputs = [
        ("SlotCol", (color_p, "RGB")),
        ("PrimaryCol", (primary_p, "RGB")),
        ("HelmetCol", (helmet_col_p, "RGB")),
        ("IsShell", (is_shell_p, "")),
        ("BaseMetal", (metal_p, "")),
        ("DetR", (d_r, "RGB")),
        ("VC", (vc, "")),
        ("MudAmt", (mud_p, "")),
    ]
    c_ins = []
    for name, _ in bc_inputs:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", name)
        c_ins.append(ci)
    helm_bc.set_editor_property("inputs", c_ins)
    for name, (src, pin) in bc_inputs:
        wire(src, pin, helm_bc, name)

    pbr_code = """
float mudMask = saturate(VC.r * MudAmt * 1.35);
float rough = clamp(BaseRough + (DetR.r - 0.35) * 0.22 + mudMask * 0.45, 0.10, 0.90);
float metal = clamp(BaseMetal * (1.0 - 0.85 * mudMask), 0.0, 1.0);
float cc = clamp(CCVal * (1.0 - 0.88 * mudMask), 0.0, 1.0);
float ccr = clamp(CCRVal + (DetR.g - 0.08) * 0.40 - saturate(SweatAmt) * 0.02 + mudMask * 0.35, 0.04, 0.65);
return float4(rough, metal, cc, ccr);
"""
    assert_hwrt_safe(pbr_code, "M_HurlingHelmet_MH_PBR")

    pbr_pack = expr(
        m, unreal.MaterialExpressionCustom, -320, 120,
        code=pbr_code, description="HelmetPBR", output_type=CMOT.CMOT_FLOAT4,
    )
    pbr_inputs = [
        ("DetR", (d_r, "RGB")),
        ("BaseRough", (rough_p, "")),
        ("BaseMetal", (metal_p, "")),
        ("CCVal", (cc_p, "")),
        ("CCRVal", (ccr_p, "")),
        ("VC", (vc, "")),
        ("MudAmt", (mud_p, "")),
        ("SweatAmt", (sweat_p, "")),
    ]
    p_ins = []
    for name, _ in pbr_inputs:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", name)
        p_ins.append(ci)
    pbr_pack.set_editor_property("inputs", p_ins)
    for name, (src, pin) in pbr_inputs:
        wire(src, pin, pbr_pack, name)

    spec_c = expr(m, unreal.MaterialExpressionConstant, -40, -60, r=0.58)
    r_ch = expr(m, unreal.MaterialExpressionComponentMask, -40, 60, r=True, g=False, b=False, a=False)
    m_ch = expr(m, unreal.MaterialExpressionComponentMask, -40, 150, r=False, g=True, b=False, a=False)
    cc_ch = expr(m, unreal.MaterialExpressionComponentMask, -40, 240, r=False, g=False, b=True, a=False)
    ccr_ch = expr(m, unreal.MaterialExpressionComponentMask, -40, 330, r=False, g=False, b=False, a=True)
    ao_ch = expr(m, unreal.MaterialExpressionComponentMask, -40, 420, r=False, g=False, b=True, a=False)
    for ch in (r_ch, m_ch, cc_ch, ccr_ch):
        wire(pbr_pack, "", ch, "")
    wire(vc, "", ao_ch, "")

    mma = expr(m, unreal.MaterialExpressionMakeMaterialAttributes, 260, -40)
    for pin_name, (src, pin) in {
        "BaseColor": (helm_bc, ""),
        "Roughness": (r_ch, ""),
        "Metallic": (m_ch, ""),
        "Specular": (spec_c, ""),
        "ClearCoat": (cc_ch, ""),
        "ClearCoatRoughness": (ccr_ch, ""),
        "AmbientOcclusion": (ao_ch, ""),
        "Normal": (d_n, "RGB"),
    }.items():
        wire(src, pin, mma, pin_name)

    if not MAT.connect_material_property(mma, "", MP.MP_MATERIAL_ATTRIBUTES):
        raise RuntimeError("Failed to connect MaterialAttributes on M_HurlingHelmet_MH")

    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)
    log_mat_stats(f"{HELMET_ROOT}/M_HurlingHelmet_MH", m)

    inst = load_required(f"{HELMET_ROOT}/MI_Helmet_Shell", unreal.MaterialInstanceConstant)
    MAT.set_material_instance_parent(inst, m)
    MAT.clear_all_material_instance_parameters(inst)
    MAT.set_material_instance_vector_parameter_value(inst, "Color", default_royal)
    MAT.set_material_instance_vector_parameter_value(inst, "PrimaryColor", default_royal)
    MAT.set_material_instance_vector_parameter_value(inst, "HelmetColor", default_royal)
    MAT.set_material_instance_scalar_parameter_value(inst, "IsShellSlot", 1.0)
    MAT.set_material_instance_scalar_parameter_value(inst, "ClearCoat", 0.85)
    MAT.set_material_instance_scalar_parameter_value(inst, "ClearCoatRoughness", 0.08)
    MAT.set_material_instance_scalar_parameter_value(inst, "Metallic", 0.02)
    MAT.set_material_instance_scalar_parameter_value(inst, "Roughness", 0.22)
    MAT.set_material_instance_texture_parameter_value(inst, "DetailNormal", t_helm_n)
    MAT.set_material_instance_texture_parameter_value(inst, "DetailMask", t_helm_r)
    MAT.update_material_instance(inst)
    EDIT.save_loaded_asset(inst, only_if_is_dirty=False)
    log("Updated & saved MI_Helmet_Shell (IsShellSlot=1.0, ClearCoat=0.85, CCR=0.08, Roughness=0.22).")


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.JPG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")

    unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous(
        [TURF_ROOT, GRASS3D_ROOT, HELMET_ROOT, SURFACES_ROOT], True
    )

    # 1. Import all 12 4K Quixel Megascans grass textures
    ms_textures = import_all_megascans_grass()

    # 2. Load existing turf auxiliary textures
    existing_turf = {}
    for asset_name in (
        "T_PitchSoil_BC",
        "T_PitchSoil_N",
        "T_PitchSoil_ORH",
        "T_PitchMacro_M",
        "T_PitchVariation_M",
        "T_PitchStencils_M",
    ):
        existing_turf[asset_name] = load_required(f"{TURF_ROOT}/{asset_name}", unreal.Texture2D)
    blade_tex = load_required(f"{GRASS3D_ROOT}/T_TurfBladeShell_M", unreal.Texture2D)

    # 3. Upgrade M_PitchTurf & M_TurfShells with 4K Megascans cut/verge grass
    upgrade_pitch_turf_material(ms_textures, existing_turf)
    upgrade_turf_shells_material(ms_textures, existing_turf, blade_tex)

    # 4. Polish M_HurlingHelmet_MH & MI_Helmet_Shell vivid team colours
    polish_helmet_materials()

    log("SUCCESS: 4K Megascans grass imported, M_PitchTurf & M_TurfShells upgraded, helmet shell polished.")


if __name__ == "__main__":
    main()
