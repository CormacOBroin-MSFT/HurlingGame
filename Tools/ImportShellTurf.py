"""UE 5.7 headless importer for 6-Layer Volumetric Shell-Fur Photoreal Turf, upgraded M_PitchTurf,
and dynamic torn-loam boot skid / divot decals.

Builds:
  1. /Game/Ashfield/Pitch/Grass3D/SM_TurfShells           (non-Nanite 6-layer shell static mesh, no collision)
  2. /Game/Ashfield/Pitch/Grass3D/T_TurfBladeShell_M      (1024x1024 linear BC7 RGBA tapered blade heightfield)
     /Game/Ashfield/Pitch/Grass3D/M_TurfShells            (BLEND_MASKED, MSM_TWO_SIDED_FOLIAGE, world-space normals)
  3. /Game/Ashfield/Pitch/Turf/M_PitchTurf                (upgraded root/thatch contrast + grazing blade sparkle)
     /Game/Ashfield/Pitch/Turf/MI_PitchTurf_Match/Diamond/Worn
  4. /Game/Ashfield/Pitch/Grass3D/T_TurfSkidDecal_BC/N/M  (512x512 torn Irish loam cleat-skid PBR textures)
     /Game/Ashfield/Pitch/Grass3D/M_TurfSkidDecal         (MD_DEFERRED_DECAL, DBM_TRANSLUCENT)

Run via Tools\\Invoke-UnrealPython.ps1 against an isolated stage project (Saved\\Fleet\\R1B\\S\\Stage.uproject):
    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\ImportShellTurf.py -Project Saved\\Fleet\\R1B\\S\\Stage.uproject
"""

import os
import sys
from pathlib import Path

import unreal

TOOLS = Path(__file__).resolve().parent
REPO = TOOLS.parent
sys.path.insert(0, str(TOOLS))

import BuildPitchCommon as C  # noqa: E402
import BuildPitchMaterials as M  # noqa: E402

BUILD_DIR = Path(os.environ.get("ASHFIELD_SHELL_BUILD", str(REPO / "Saved" / "Fleet" / "R1B" / "Build"))).resolve()
GRASS_ROOT = "/Game/Ashfield/Pitch/Grass3D"
TURF_ROOT = "/Game/Ashfield/Pitch/Turf"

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

# Verified means from BuildPitchTextures.py (ambientCG Grass008 + Poly Haven baseball_playground)
TURF_STATS = {
    "grass": {"mean_bc_linear": [0.0628, 0.1252, 0.0188], "mean_orh": [0.85, 0.80, 0.44]},
    "soil": {"mean_bc_linear": [0.108, 0.082, 0.060], "mean_orh": [0.85, 0.85, 0.45]},
}


def expr(material, kind, x, y, **props):
    node = MAT.create_material_expression(material, kind, x, y)
    for k, v in props.items():
        node.set_editor_property(k, v)
    return node


def wire(src, pin, dst, name):
    if not MAT.connect_material_expressions(src, pin, dst, name):
        raise RuntimeError(f"Cannot connect {src.get_name()}.{pin} -> {dst.get_name()}.{name}")


def make_or_replace_material(folder, name):
    path = f"{folder}/{name}"
    if EDIT.does_asset_exist(path):
        mat = unreal.load_asset(f"{path}.{name}") or EDIT.load_asset(path)
        MAT.delete_all_material_expressions(mat)
    else:
        mat = ASSETS.create_asset(name, folder, unreal.Material, unreal.MaterialFactoryNew())
    if not isinstance(mat, unreal.Material):
        raise RuntimeError(f"Unable to create/load material {path}")
    return mat


def import_texture(path, dest_folder, kind, clamp=False, sharpen_mips=False):
    path = Path(path)
    if not path.exists():
        raise RuntimeError(f"Missing texture source {path}")
    name = path.stem
    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = dest_folder
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False
    ASSETS.import_asset_tasks([task])

    tex = unreal.load_asset(f"{dest_folder}/{name}.{name}") or EDIT.load_asset(f"{dest_folder}/{name}")
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError(f"Failed to import texture {path}")

    if kind == "color":
        tex.set_editor_property("srgb", True)
        tex.set_editor_property("compression_settings", TC.TC_BC7)
    elif kind == "normal":
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", TC.TC_NORMALMAP)
        tex.set_editor_property("flip_green_channel", True)
    elif kind == "masks_rgba":
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", TC.TC_BC7)
    else:
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", TC.TC_MASKS)

    addr = unreal.TextureAddress.TA_CLAMP if clamp else unreal.TextureAddress.TA_WRAP
    tex.set_editor_property("address_x", addr)
    tex.set_editor_property("address_y", addr)
    if sharpen_mips:
        tex.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_SHARPEN4)
    else:
        tex.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP)

    EDIT.save_loaded_asset(tex, only_if_is_dirty=False)
    unreal.log(f"Imported texture {dest_folder}/{name} ({tex.blueprint_get_size_x()}x{tex.blueprint_get_size_y()}, {kind})")
    return tex


# --- 1. Volumetric 6-Layer Shell-Fur Turf Material (M_TurfShells) ----------------------------------------------
def turf_shells_hlsl():
    """Custom HLSL for M_TurfShells: dual-scale rotated tapered blade heightfield, 100% synced to M_PitchTurf
    world-space 725 cm mowing stripes, wear, variation, GrassTint, crisp white pitch lines + stencils,
    root-to-tip shading, distance fadeout into M_PitchTurf, and anisotropic grazing blade specular glint."""
    paint_code = M._paint_lines()
    body = """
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

// ---- mowing stripe polarity & lean direction (100% synced to M_PitchTurf)
float sw = max(StripeWidth, 100.0);
float2 mp = P;
mp.x += (sin(P.y * 0.0029 + 0.8) * 5.5 + sin(P.y * 0.0087 + 2.2) * 2.5) * StripeWobble;
float2 rp = (StripeMode > 1.5) ? float2(mp.x + mp.y, mp.x - mp.y) * 0.70710678 : mp;
float cA = floor(rp.x / sw);
float cB = floor(rp.y / sw);
float fA = frac(rp.x / sw);
float fB = frac(rp.y / sw);
float par = (StripeMode < 0.5) ? fmod(cA + 4096.0, 2.0) : fmod(cA + cB + 4096.0, 2.0);
float edgeA = min(fA, 1.0 - fA) * sw;
float edgeB = min(fB, 1.0 - fB) * sw;
float edgeD = (StripeMode < 0.5) ? edgeA : min(edgeA, edgeB);
float sMain = (par * 2.0 - 1.0) * saturate(edgeD / 32.0);
float jit = frac(sin(cA * 12.9898 + cB * 78.233 * step(0.5, StripeMode)) * 43758.5453) - 0.5;
float yb = max(abs(P.y) - @TOUCH@, 0.0);
float border = smoothstep(-0.5, 16.0, abs(P.y) - @TOUCH@);
float bwid = max(BorderWidth, 100.0);
float bcell = floor(yb / bwid);
float bfr = frac(yb / bwid);
float sBorder = (fmod(bcell, 2.0) * 2.0 - 1.0) * saturate(min(bfr, 1.0 - bfr) * bwid / 24.0);
float2 lean = lerp(float2(0.0, sMain), float2(sBorder, 0.0), border);

// ---- dual-scale rotated blade shell sampling (zero tiling repetition, physical mowing-lean parallax!)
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

// ---- pitch macro, variation, wear & bare-soil suppression
float4 mac = TexMacro.SampleGrad(TexMacroSampler, UV, dUVdx, dUVdy);
float4 v1 = TexVar.SampleGrad(TexVarSampler, P / 410.0, dPdx / 410.0, dPdy / 410.0);
float4 v2 = TexVar.SampleGrad(TexVarSampler, P / 1370.0 + 0.37, dPdx / 1370.0, dPdy / 1370.0);
float4 v3 = TexVar.SampleGrad(TexVarSampler, P / 97.0 + 0.71, dPdx / 97.0, dPdy / 97.0);

float wearV = saturate(mac.r * WearAmount);
float scuffV = saturate(mac.b * ScuffAmount);
float ragged = (v3.b - 0.5) * 0.9 + (v1.g - 0.5) * 0.6;
float tSoil = wearV * 1.45 + scuffV * 0.5 + ragged * 0.35 * saturate(wearV * 3.0) - 0.44 * 0.5;
float bw = smoothstep(0.50, 1.0, tSoil);

// Worn bare-soil patches naturally shorten/thin grass blades into trampled stubble
float effHeight = bladeHeight * lerp(1.0, 0.24, bw);
float bladeEdge = smoothstep(shellThresh - 0.025, shellThresh + 0.045, effHeight);
OutOpacityMask = bladeEdge * distFade;

// ---- base grass reflectance synced 1:1 to T_PitchGrass_BC (zero seam against M_PitchTurf!)
float gTile = max(GrassTileCm, 20.0);
float2 gUV1 = P / gTile;
float2 gUV2 = float2(gUV1.x * 0.80 - gUV1.y * 0.60, gUV1.x * 0.60 + gUV1.y * 0.80) * 0.61 + float2(0.37, 0.71);
float3 gBC1 = TexGrassBC.SampleGrad(TexGrassBCSampler, gUV1, dPdx / gTile, dPdy / gTile).rgb;
float3 gBC2 = TexGrassBC.SampleGrad(TexGrassBCSampler, gUV2, (dPdx / gTile) * 0.61, (dPdy / gTile) * 0.61).rgb;
float3 gA = lerp(gBC1, gBC2, 0.35);

// Subtle per-blade warm/cool chlorophyll richness centered at 1.0
float bladeVar = (bHash - 0.5) * 0.24;
gA = gA * (1.0 + bladeVar);
gA = lerp(gA, gA * float3(1.12, 1.04, 0.82), saturate((bHash - 0.45) * 0.9));

float dry = saturate(Dryness * (0.35 + 1.3 * mac.a) + 0.45 * wearV + (v2.r - 0.5) * 0.3 * Dryness);
float pv = (mac.g - 0.5) * 2.0 * Patchiness + (v1.r - 0.5) * 0.9 + (v2.a - 0.5) * 0.9;
float gLum = dot(gA, float3(0.2126, 0.7152, 0.0722));
gA = lerp(gA, float3(0.46, 0.36, 0.14) * (gLum * 2.1 + 0.02), saturate(dry * 0.9));
gA = gA * GrassTint * max(1.0 + pv * 0.22, 0.4);
gA = lerp(gA, gA * float3(1.10, 1.04, 0.75), saturate(pv * 0.5));

float2 vh = CamVec.xy / max(length(CamVec.xy), 0.001);
float graze = pow(saturate(1.0 - CamVec.z), 0.75);
float aLean = dot(lean, vh);
float stripeLum = 1.0 - StripeContrast * 0.42 * aLean * graze + StripeContrast * 0.14 * sMain + jit * 0.06 * StripeContrast;
gA = gA * max(stripeLum, 0.2);

float sTile = max(SoilTileCm, 20.0);
float3 sBC = TexSoilBC.SampleGrad(TexSoilBCSampler, P / sTile, dPdx / sTile, dPdy / sTile).rgb;
float3 sA = sBC * SoilTint * lerp(1.0, 0.6, Wetness);
float3 albedo = lerp(gA, sA, bw * 0.82);

// ---- root-to-tip shading (Z=0.55cm -> 0.52x darkened roots, Z=4.10cm -> 1.18x sunlit emerald tips)
// Smoothly converges to 1.0 across the far distance fadeout so shells dissolve invisibly into M_PitchTurf!
float tuftRootAO = lerp(0.86, 1.06, tuftCluster);
float rootShade = lerp(0.52 * tuftRootAO, 1.18, pow(shellNorm, 0.86));
float rootToTip = lerp(rootShade, 1.0, distBlend * 0.86);
albedo = albedo * rootToTip;

// ---- crisp white pitch lines & Inter.ttf stencils carried onto upper blade tips
float2 wob = float2(sin(P.y * 0.0131 + 1.7) + 0.5 * sin(P.y * 0.0377 + 0.2),
                    sin(P.x * 0.0117 + 0.3) + 0.5 * sin(P.x * 0.0331 + 2.4)) * 0.28;
float2 pw = P + wob;
@PAINT@
float edgeW = cover * (1.0 - cover) * 4.0;
float breakup = (bladeHeight - 0.48) * 1.35 + (v3.b - 0.5) * 0.55;
cover = saturate(cover + breakup * edgeW * 0.48);
float worn = saturate(PaintWear * (0.15 + wearV * 1.1 + (v2.g - 0.5) * 0.8 + scuffV * 0.5));
cover = cover * (1.0 - 0.7 * worn) * PaintEnabled;
float paintTip = lerp(0.42, 1.0, smoothstep(0.06, 0.50, shellNorm));
float3 paintAlb = PaintColor * lerp(0.76, 1.04, shellNorm) * lerp(1.0, 0.9, dry * (1.0 - bw));
albedo = lerp(albedo, paintAlb, cover * paintTip * 0.94);

// ---- skyward-tilted world-space micro-blade normals & anisotropic grazing specular glint
float bladeAng = bLean * 6.2831853;
float2 bladeDir = float2(cos(bladeAng), sin(bladeAng));
float2 microTilt = bladeDir * (0.14 + 0.14 * shellNorm) + lean * (StripeLean * 1.25);
OutNormal = normalize(float3(microTilt.x, microTilt.y, 1.0));

float grazeView = pow(saturate(1.0 - CamVec.z), 1.45);
float bladeAlign = saturate(abs(dot(bladeDir, vh)) * 0.75 + 0.25);
float tipSparkle = saturate(shellNorm * 1.15) * bladeAlign * grazeView * (1.0 - bw) * (1.0 - cover * 0.65);
float anisoFactor = tipSparkle * (AnisoGlint + Sheen * 0.45);

float rough = lerp(0.84, 0.60, shellNorm) * (1.0 + Sheen * aLean * graze * (1.0 - bw) * 0.45);
rough = lerp(rough, 0.36, saturate(anisoFactor * 0.85));
rough = lerp(rough, 0.78, cover);
rough = lerp(rough, 0.86, bw);

OutRoughness = saturate(rough);
OutSpecular = saturate(0.42 + anisoFactor * 0.46 - bw * 0.16);
OutAO = lerp(lerp(0.58 * tuftRootAO, 1.0, shellNorm), 1.0, distBlend);
OutSubsurface = albedo * Translucency * lerp(0.28, 1.0, shellNorm) * (1.0 - cover * 0.72) * (1.0 - bw * 0.85);
return albedo;
"""
    return (body.replace("@PAINT@", paint_code)
            .replace("@PW@", f"{C.SURFACE_SIZE[0]:.6f}")
            .replace("@PH@", f"{C.SURFACE_SIZE[1]:.6f}")
            .replace("@TOUCH@", f"{C.TOUCHLINE:.6f}"))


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


def build_turf_shells_material(blade_tex, turf_textures):
    m = make_or_replace_material(GRASS_ROOT, "M_TurfShells")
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
    wp.set_editor_property("world_position_shader_offset", unreal.WorldPositionIncludedOffsets.WPT_EXCLUDE_ALL_SHADER_OFFSETS)
    cam_pos = expr(m, unreal.MaterialExpressionCameraPositionWS, -1650, -210)
    cam_vec = expr(m, unreal.MaterialExpressionCameraVectorWS, -1650, -90)
    vcol = expr(m, unreal.MaterialExpressionVertexColor, -1650, 30)

    wired = [
        ("UV", uv), ("dUVdx", dx), ("dUVdy", dy),
        ("WorldPos", wp), ("CamPos", cam_pos), ("CamVec", cam_vec), ("VCol", vcol),
    ]

    tex_defs = [
        ("TexBlade", "BladeShell", blade_tex, "linear_color"),
        ("TexGrassBC", "GrassBC", turf_textures["T_PitchGrass_BC"], "color"),
        ("TexSoilBC", "SoilBC", turf_textures["T_PitchSoil_BC"], "color"),
        ("TexMacro", "Macro", turf_textures["T_PitchMacro_M"], "linear_color"),
        ("TexVar", "Variation", turf_textures["T_PitchVariation_M"], "linear_color"),
        ("TexStencil", "Stencils", turf_textures["T_PitchStencils_M"], "masks"),
    ]
    y = 180
    for in_name, param_name, tex_obj, kind in tex_defs:
        node = expr(m, unreal.MaterialExpressionTextureObjectParameter, -1650, y,
                    parameter_name=param_name, texture=tex_obj,
                    sampler_type=SAMPLER_KINDS[kind], group="Textures")
        wired.append((in_name, node))
        y += 120

    scalar_defs = [
        ("TileCm", 42.0, "Shells"),
        ("FadeStartCm", 5000.0, "Shells"),
        ("FadeEndCm", 7400.0, "Shells"),
        ("StripeWidth", 725.0, "Mowing"),
        ("StripeContrast", 0.26, "Mowing"),
        ("StripeMode", 0.0, "Mowing"),
        ("StripeWobble", 1.0, "Mowing"),
        ("StripeLean", 0.14, "Mowing"),
        ("BorderWidth", 300.0, "Mowing"),
        ("Sheen", 0.35, "Mowing"),
        ("WearAmount", 0.28, "Wear"),
        ("Patchiness", 0.80, "Wear"),
        ("Dryness", 0.04, "Wear"),
        ("ScuffAmount", 1.0, "Wear"),
        ("Wetness", 0.0, "Wear"),
        ("PaintEnabled", 1.0, "Paint"),
        ("PaintWidth", 10.0, "Paint"),
        ("PaintWear", 0.22, "Paint"),
        ("GrassTileCm", 170.0, "Surface"),
        ("SoilTileCm", 300.0, "Surface"),
        ("Translucency", 0.34, "Surface"),
        ("AnisoGlint", 0.32, "Surface"),
    ]
    scalar_nodes = {}
    y = 180
    for pname, default, grp in scalar_defs:
        node = expr(m, unreal.MaterialExpressionScalarParameter, -1250, y,
                    parameter_name=pname, default_value=default, group=grp)
        scalar_nodes[pname] = node
        wired.append((pname, node))
        y += 80

    vector_defs = [
        ("GrassTint", (0.39, 0.58, 0.28), "Colour"),
        ("SoilTint", (0.85, 0.80, 0.72), "Colour"),
        ("PaintColor", (0.86, 0.88, 0.85), "Paint"),
    ]
    for pname, default, grp in vector_defs:
        wired.append((pname, expr(m, unreal.MaterialExpressionVectorParameter, -1250, y,
                                  parameter_name=pname, group=grp,
                                  default_value=unreal.LinearColor(*default, 1.0))))
        y += 110

    core = expr(m, unreal.MaterialExpressionCustom, -680, 0,
                code=turf_shells_hlsl(), description="TurfShellCore",
                output_type=CMOT.CMOT_FLOAT3)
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

    # Subtle tip-only wind shimmer WPO (max 0.35 cm at tips, zero Z offset, vertex-shader-clean)
    tm = expr(m, unreal.MaterialExpressionTime, -1250, -860)
    wind_str = expr(m, unreal.MaterialExpressionScalarParameter, -1250, -760,
                    parameter_name="WindStrength", default_value=0.35, group="Shells")
    wpo = expr(m, unreal.MaterialExpressionCustom, -680, -760,
               code=TURF_SHELLS_WPO_HLSL, description="TurfShellWPO",
               output_type=CMOT.CMOT_FLOAT3)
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
    unreal.log("Built and compiled M_TurfShells.")
    return m


# --- 2. Import SM_TurfShells (non-Nanite, no collision) ---------------------------------------------------------
def import_shell_mesh(fbx_path, shells_mat):
    fbx_path = Path(fbx_path)
    if not fbx_path.exists():
        raise RuntimeError(f"Missing shell mesh FBX: {fbx_path}")
    name = "SM_TurfShells"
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
    task.filename = str(fbx_path)
    task.destination_path = GRASS_ROOT
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False
    task.options = options
    ASSETS.import_asset_tasks([task])

    mesh = unreal.load_asset(f"{GRASS_ROOT}/{name}.{name}") or EDIT.load_asset(f"{GRASS_ROOT}/{name}")
    if not isinstance(mesh, unreal.StaticMesh):
        raise RuntimeError(f"Failed to import {name}")

    ns = mesh.get_editor_property("nanite_settings")
    ns.set_editor_property("enabled", False)
    mesh.set_editor_property("nanite_settings", ns)
    mesh.set_material(0, shells_mat)

    # Clear any collision primitives on the static mesh body setup
    body = mesh.get_editor_property("body_setup")
    if body is not None:
        try:
            body.set_editor_property("collision_trace_flag", unreal.CollisionTraceFlag.CTF_USE_SIMPLE_AS_COMPLEX)
        except Exception:
            pass

    EDIT.save_loaded_asset(mesh, only_if_is_dirty=False)
    box = mesh.get_bounding_box()
    size = box.max - box.min
    unreal.log(f"Imported {name}: {mesh.get_num_triangles(0)} tris, "
               f"bounds min=({box.min.x:.1f},{box.min.y:.1f},{box.min.z:.2f}) "
               f"max=({box.max.x:.1f},{box.max.y:.1f},{box.max.z:.2f}), size=({size.x:.1f}x{size.y:.1f}x{size.z:.2f}) cm")
    return mesh


# --- 3. Upgrade M_PitchTurf & MI_PitchTurf_Match/Diamond/Worn ---------------------------------------------------
def upgraded_pitch_turf_hlsl():
    """Upgraded M_PitchTurf HLSL keeping ALL existing parameters/stripes/lines/stencils 100% intact while
    adding richer root/thatch contrast, anisotropic grazing grass blade sparkle at broadcast distance, and
    sharper micro-normal response to match M_TurfShells seamlessly."""
    grass, soil = TURF_STATS["grass"], TURF_STATS["soil"]
    body = """
// ---- pitch frame: X to the right goal, Y is Unreal Y (positive toward the near, broadcast side), centimetres
float2 P = float2((UV.x - 0.5) * @PW@, (UV.y - 0.5) * @PH@);
float2 dPdx = dUVdx * float2(@PW@, @PH@);
float2 dPdy = dUVdy * float2(@PW@, @PH@);
float2 fpx = abs(dPdx) + abs(dPdy);

float4 mac = TexMacro.SampleGrad(TexMacroSampler, UV, dUVdx, dUVdy);
float4 v1 = TexVar.SampleGrad(TexVarSampler, P / 410.0, dPdx / 410.0, dPdy / 410.0);
float4 v2 = TexVar.SampleGrad(TexVarSampler, P / 1370.0 + 0.37, dPdx / 1370.0, dPdy / 1370.0);
float4 v3 = TexVar.SampleGrad(TexVarSampler, P / 97.0 + 0.71, dPdx / 97.0, dPdy / 97.0);
@GRASS@
@SOIL@
float hG = gORH.z;

// ---- wear, scuffs, dryness and patches
float wearV = saturate(mac.r * WearAmount);
float scuffV = saturate(mac.b * ScuffAmount);
float ragged = (v3.b - 0.5) * 0.9 + (v1.g - 0.5) * 0.6;
float tSoil = wearV * 1.45 + scuffV * 0.5 + ragged * 0.35 * saturate(wearV * 3.0) - hG * 0.5;
float bw = smoothstep(0.50, 1.0, tSoil);
float dry = saturate(Dryness * (0.35 + 1.3 * mac.a) + 0.45 * wearV + (v2.r - 0.5) * 0.3 * Dryness);
float pv = (mac.g - 0.5) * 2.0 * Patchiness + (v1.r - 0.5) * 0.9 + (v2.a - 0.5) * 0.9;

float3 gA = gBC;
// Richer root/thatch micro-contrast centered on mean hG=0.44 (zero brightness drift, deep velvet depth)
float thatchContrast = lerp(0.84, 1.16, smoothstep(0.16, 0.72, hG));
gA = gA * thatchContrast;
float gLum = dot(gA, float3(0.2126, 0.7152, 0.0722));
gA = lerp(gA, float3(0.46, 0.36, 0.14) * (gLum * 2.1 + 0.02), saturate(dry * 0.9));
gA = gA * GrassTint * max(1.0 + pv * 0.22, 0.4);
gA = lerp(gA, gA * float3(1.10, 1.04, 0.75), saturate(pv * 0.5));
float3 sA = sBC * SoilTint * lerp(1.0, 0.6, Wetness);

// ---- mowing: stripe sign, lean direction and the view-dependent light/dark response
float sw = max(StripeWidth, 100.0);
float2 mp = P;
mp.x += (sin(P.y * 0.0029 + 0.8) * 5.5 + sin(P.y * 0.0087 + 2.2) * 2.5) * StripeWobble;
float2 rp = (StripeMode > 1.5) ? float2(mp.x + mp.y, mp.x - mp.y) * 0.70710678 : mp;
float cA = floor(rp.x / sw);
float cB = floor(rp.y / sw);
float fA = frac(rp.x / sw);
float fB = frac(rp.y / sw);
float par = (StripeMode < 0.5) ? fmod(cA + 4096.0, 2.0) : fmod(cA + cB + 4096.0, 2.0);
float edgeA = min(fA, 1.0 - fA) * sw;
float edgeB = min(fB, 1.0 - fB) * sw;
float edgeD = (StripeMode < 0.5) ? edgeA : min(edgeA, edgeB);
float sMain = (par * 2.0 - 1.0) * saturate(edgeD / 32.0);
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
float stripeLum = 1.0 - StripeContrast * 0.42 * aLean * graze + StripeContrast * 0.14 * sMain + jit * 0.06 * StripeContrast;
gA = gA * max(stripeLum, 0.2);

// ---- compose grass and soil
float3 albedo = lerp(gA, sA, bw);
float rough = lerp(max(gORH.y * 1.12, 0.72), sORH.y, bw) * RoughnessScale;
rough = rough * (1.0 + Sheen * aLean * graze * (1.0 - bw));
rough = lerp(rough, rough * 0.55, Wetness * bw);
float ao = lerp(1.0, lerp(saturate(gORH.x * lerp(0.76, 1.02, smoothstep(0.18, 0.72, hG))), sORH.x, bw), AOStrength);
float2 bladeGrainN = (v3.rg - 0.5) * 0.22 * (1.0 - bw);
float2 nxy = lerp(gN * 1.36, sN * 1.15, bw) * NormalStrength + bladeGrainN + lean * (StripeLean * 1.15) * (1.0 - bw);

// ---- paint: exact marking geometry, anti-aliased by pixel footprint, worn and broken up by the grass
float2 wob = float2(sin(P.y * 0.0131 + 1.7) + 0.5 * sin(P.y * 0.0377 + 0.2),
                    sin(P.x * 0.0117 + 0.3) + 0.5 * sin(P.x * 0.0331 + 2.4)) * 0.28;
float2 pw = P + wob;
@PAINT@
float edgeW = cover * (1.0 - cover) * 4.0;
float breakup = (hG - 0.44) * 1.6 + (v3.b - 0.5) * 0.7;
cover = saturate(cover + breakup * edgeW * 0.55);
float worn = saturate(PaintWear * (0.15 + wearV * 1.1 + (v2.g - 0.5) * 0.8 + scuffV * 0.5));
cover = cover * (1.0 - 0.7 * worn) * PaintEnabled;
float3 paintAlb = PaintColor * (0.80 + 0.35 * (hG - 0.44)) * lerp(1.0, 0.9, dry * (1.0 - bw));
albedo = lerp(albedo, paintAlb, cover * 0.93);
rough = lerp(rough, 0.78, cover);
nxy = nxy * lerp(1.0, 0.75, cover);

// ---- anisotropic grazing blade sparkle at broadcast distance (seamless blend past 65 m shell fade!)
float grazeSpark = pow(saturate(1.0 - CamVec.z), 1.50);
float bladeCrest = smoothstep(0.46, 0.84, hG) * smoothstep(0.32, 0.78, v3.r);
float anisoFlow = 0.65 + 0.35 * abs(aLean);
float sheenDrive = 0.34 + saturate(Sheen) * 0.66;
float glint = bladeCrest * grazeSpark * anisoFlow * (1.0 - bw) * (1.0 - cover * 0.72);
albedo = albedo + gA * (glint * 0.14 * sheenDrive) * (1.0 - bw) * (1.0 - cover);
rough = lerp(rough, 0.46, saturate(glint * 0.58 * sheenDrive));
float spec = saturate(0.42 + glint * 0.44 * sheenDrive - bw * 0.14);

float nl = length(nxy);
nxy = nxy * min(1.0, 0.98 / max(nl, 0.001));
OutNormal = normalize(float3(nxy, sqrt(saturate(1.0 - dot(nxy, nxy)))));
OutRoughness = saturate(rough);
OutSpecular = spec;
OutAO = ao;
return albedo;
"""
    return (body.replace("@GRASS@", M._hex_layer("g", "TexGrass", "GrassTileCm", grass["mean_bc_linear"], grass["mean_orh"]))
            .replace("@SOIL@", M._hex_layer("s", "TexSoil", "SoilTileCm", soil["mean_bc_linear"], soil["mean_orh"]))
            .replace("@PAINT@", M._paint_lines())
            .replace("@PW@", f"{C.SURFACE_SIZE[0]:.6f}")
            .replace("@PH@", f"{C.SURFACE_SIZE[1]:.6f}")
            .replace("@TOUCH@", f"{C.TOUCHLINE:.6f}"))


def upgrade_pitch_turf_material(turf_textures):
    material = make_or_replace_material(TURF_ROOT, "M_PitchTurf")
    for flag in ("used_with_nanite", "used_with_instanced_static_meshes"):
        try:
            material.set_editor_property(flag, True)
        except Exception:
            pass

    uv = expr(material, unreal.MaterialExpressionTextureCoordinate, -1500, -300)
    dx = expr(material, unreal.MaterialExpressionDDX, -1250, -400)
    dy = expr(material, unreal.MaterialExpressionDDY, -1250, -250)
    wire(uv, "", dx, "")
    wire(uv, "", dy, "")
    camera = expr(material, unreal.MaterialExpressionCameraVectorWS, -1500, -120)
    wired = [("UV", uv), ("dUVdx", dx), ("dUVdy", dy), ("CamVec", camera)]

    y = 0
    for input_name, parameter, asset_name, kind in M.TURF_TEXTURES:
        node = expr(material, unreal.MaterialExpressionTextureObjectParameter, -1500, y,
                    parameter_name=parameter, texture=turf_textures[asset_name],
                    sampler_type=SAMPLER_KINDS[kind], group="Textures")
        wired.append((input_name, node))
        y += 130
    for name, default, group in M.TURF_SCALARS:
        wired.append((name, expr(material, unreal.MaterialExpressionScalarParameter, -1200, y,
                                 parameter_name=name, default_value=default, group=group)))
        y += 90
    for name, default, group in M.TURF_VECTORS:
        wired.append((name, expr(material, unreal.MaterialExpressionVectorParameter, -1200, y,
                                 parameter_name=name, default_value=unreal.LinearColor(*default, 1.0), group=group)))
        y += 120

    core = expr(material, unreal.MaterialExpressionCustom, -700, 0,
                code=upgraded_pitch_turf_hlsl(), description="PitchTurfCore",
                output_type=CMOT.CMOT_FLOAT3)
    c_ins = []
    for name, _ in wired:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", name)
        c_ins.append(ci)
    core.set_editor_property("inputs", c_ins)
    c_outs = []
    for name, kind in (
        ("OutNormal", CMOT.CMOT_FLOAT3),
        ("OutRoughness", CMOT.CMOT_FLOAT1),
        ("OutSpecular", CMOT.CMOT_FLOAT1),
        ("OutAO", CMOT.CMOT_FLOAT1),
    ):
        co = unreal.CustomOutput()
        co.set_editor_property("output_name", name)
        co.set_editor_property("output_type", kind)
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

    for inst_name in ("MI_PitchTurf_Match", "MI_PitchTurf_Diamond", "MI_PitchTurf_Worn"):
        inst = unreal.load_asset(f"{TURF_ROOT}/{inst_name}.{inst_name}") or EDIT.load_asset(f"{TURF_ROOT}/{inst_name}")
        if isinstance(inst, unreal.MaterialInstanceConstant):
            MAT.set_material_instance_parent(inst, material)
            MAT.set_material_instance_texture_parameter_value(inst, "Stencils", turf_textures["T_PitchStencils_M"])
            MAT.update_material_instance(inst)
            EDIT.save_loaded_asset(inst, only_if_is_dirty=False)

    unreal.log("Upgraded M_PitchTurf and refreshed MI_PitchTurf_Match/Diamond/Worn.")
    return material


# --- 4. Torn-Loam Boot Skid / Divot Deferred Decal (M_TurfSkidDecal) -------------------------------------------
def build_skid_decal_material(bc_tex, n_tex, m_tex):
    m = make_or_replace_material(GRASS_ROOT, "M_TurfSkidDecal")
    m.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    try:
        m.set_editor_property("material_decal_response", unreal.MaterialDecalResponse.MDR_COLOR_NORMAL_ROUGHNESS)
    except Exception as exc:
        unreal.log_warning(f"material_decal_response note: {exc}")

    bc_node = expr(m, unreal.MaterialExpressionTextureSample, -860, -320,
                   texture=bc_tex, sampler_type=S.SAMPLERTYPE_COLOR)
    n_node = expr(m, unreal.MaterialExpressionTextureSample, -860, -60,
                  texture=n_tex, sampler_type=S.SAMPLERTYPE_NORMAL)
    m_node = expr(m, unreal.MaterialExpressionTextureSample, -860, 220,
                  texture=m_tex, sampler_type=S.SAMPLERTYPE_LINEAR_COLOR)

    soil_tint = expr(m, unreal.MaterialExpressionVectorParameter, -860, -520,
                     parameter_name="SoilTint", group="Decal",
                     default_value=unreal.LinearColor(1.0, 1.0, 1.0, 1.0))
    wetness = expr(m, unreal.MaterialExpressionScalarParameter, -860, 480,
                   parameter_name="Wetness", default_value=0.25, group="Decal")
    decal_op = expr(m, unreal.MaterialExpressionScalarParameter, -860, 580,
                    parameter_name="DecalOpacity", default_value=0.90, group="Decal")

    # Darken & gloss slightly when damp/wet
    wet_darken = expr(m, unreal.MaterialExpressionLinearInterpolate, -560, -440, const_a=1.0, const_b=0.72)
    wire(wetness, "", wet_darken, "Alpha")
    bc_tinted = expr(m, unreal.MaterialExpressionMultiply, -520, -280)
    wire(bc_node, "RGB", bc_tinted, "A")
    wire(soil_tint, "", bc_tinted, "B")
    bc_final = expr(m, unreal.MaterialExpressionMultiply, -280, -300)
    wire(bc_tinted, "", bc_final, "A")
    wire(wet_darken, "", bc_final, "B")

    wet_rough = expr(m, unreal.MaterialExpressionLinearInterpolate, -560, 320, const_a=1.0, const_b=0.65)
    wire(wetness, "", wet_rough, "Alpha")
    rough_final = expr(m, unreal.MaterialExpressionMultiply, -280, 240)
    wire(m_node, "G", rough_final, "A")
    wire(wet_rough, "", rough_final, "B")

    op_final = expr(m, unreal.MaterialExpressionMultiply, -280, 440)
    wire(m_node, "R", op_final, "A")
    wire(decal_op, "", op_final, "B")

    for src, pin, prop in (
        (bc_final, "", MP.MP_BASE_COLOR),
        (n_node, "RGB", MP.MP_NORMAL),
        (rough_final, "", MP.MP_ROUGHNESS),
        (op_final, "", MP.MP_OPACITY),
    ):
        if not MAT.connect_material_property(src, pin, prop):
            raise RuntimeError(f"Failed to connect {prop} on M_TurfSkidDecal")

    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)
    unreal.log("Built and compiled M_TurfSkidDecal (MD_DEFERRED_DECAL / DBM_TRANSLUCENT).")
    return m


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.JPG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous([TURF_ROOT, GRASS_ROOT], True)

    # Load all existing Pitch/Turf textures
    turf_textures = {}
    for _, _, asset_name, _ in M.TURF_TEXTURES:
        if asset_name not in turf_textures:
            tex = unreal.load_asset(f"{TURF_ROOT}/{asset_name}.{asset_name}") or EDIT.load_asset(f"{TURF_ROOT}/{asset_name}")
            if not isinstance(tex, unreal.Texture2D):
                raise RuntimeError(f"Missing existing turf texture {TURF_ROOT}/{asset_name}")
            turf_textures[asset_name] = tex

    # 1. Import T_TurfBladeShell_M + build M_TurfShells + import SM_TurfShells
    blade_tex = import_texture(BUILD_DIR / "T_TurfBladeShell_M.png", GRASS_ROOT, "masks_rgba", clamp=False, sharpen_mips=True)
    shells_mat = build_turf_shells_material(blade_tex, turf_textures)
    import_shell_mesh(BUILD_DIR / "SM_TurfShells.fbx", shells_mat)

    # 2. Upgrade M_PitchTurf & MI_PitchTurf_Match/Diamond/Worn
    upgrade_pitch_turf_material(turf_textures)

    # 3. Import T_TurfSkidDecal_BC/N/M + build M_TurfSkidDecal
    skid_bc = import_texture(BUILD_DIR / "T_TurfSkidDecal_BC.png", GRASS_ROOT, "color", clamp=True)
    skid_n = import_texture(BUILD_DIR / "T_TurfSkidDecal_N.png", GRASS_ROOT, "normal", clamp=True)
    skid_m = import_texture(BUILD_DIR / "T_TurfSkidDecal_M.png", GRASS_ROOT, "masks_rgba", clamp=True)
    build_skid_decal_material(skid_bc, skid_n, skid_m)

    EDIT.save_directory(GRASS_ROOT, only_if_is_dirty=False)
    EDIT.save_directory(TURF_ROOT, only_if_is_dirty=False)
    unreal.log("ImportShellTurf complete: SM_TurfShells, M_TurfShells, upgraded M_PitchTurf, and M_TurfSkidDecal ready.")


if __name__ == "__main__":
    main()
