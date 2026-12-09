"""Upgrade all Ashfield woodland tree & shrub foliage materials to photorealistic canopy-shaded TwoSidedFoliage.

Run inside UnrealEditor-Cmd via Tools\\Invoke-UnrealPython.ps1 against an isolated stage project:

    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\UpgradeFoliagePhotoreal.py -Project Saved\\Fleet\\R1C\\S\\Stage.uproject `
        -Show "LogPython|LogMaterial|LogShaderCompilers|Failed to compile|Error:|Fatal"

Upgrades ALL leaf/needle materials covering all 5 woodland species under /Game/Ashfield/Stadium/Foliage/Materials/:
  * M_Tree_Leaf       (SM_Tree_Broadleaf_A & SM_Tree_Broadleaf_B — Irish oak / alder)
  * M_TreeC_Leaf      (SM_Tree_Broadleaf_C — tall Irish ash / sycamore)
  * M_Conifer_Needle  (SM_Tree_Conifer_A — Sitka spruce / Scots pine)
  * M_Fern_Leaf       (SM_Shrub_Fern_A — woodland bracken / fern)

Also enhances bark/branch materials (M_Tree_Bark, M_Tree_Branch, M_TreeC_Bark, M_TreeC_Branch, M_Conifer_Branch)
with matching vertical canopy-underside shading and per-instance organic tonal variation.

Because perimeter trees disable VSM shadow casting (SetCastShadow(false)) for performance, every leaf shader
computes analytical 3D canopy self-shadowing & interior crown AO (0.38..1.05x) using per-instance WorldPos - ObjectPos,
ObjectRadius, and VertexNormalWS, paired with warm backlit subsurface translucency (albedo * float3(0.55, 0.72, 0.28))
and per-instance organic hue/value variation while preserving Nanite and ISM compatibility.
"""

import unreal

FOLIAGE_ROOT = "/Game/Ashfield/Stadium/Foliage"
MAT_ROOT = f"{FOLIAGE_ROOT}/Materials"
TEX_ROOT = f"{FOLIAGE_ROOT}/Textures"

ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EAL = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
S = unreal.MaterialSamplerType
MP = unreal.MaterialProperty


CANOPY_LEAF_HLSL = """
// Per-instance organic hue & value variation (combining PerInstanceRandom with spatial instance-origin hash
// so neighbouring woodland trees read as distinct Irish oak/ash/alder/pine crowns rather than identical clones)
float spatialHash = frac(sin(dot(floor(ObjPos.xy * 0.01), float2(127.1, 311.7))) * 43758.5453);
float rHue = frac(Rand * 0.73 + spatialHash * 0.41);
float rVal = frac(Rand * 13.37 + spatialHash * 7.19);
float3 speciesTint = (rHue < 0.5)
    ? lerp(TintDeep, TintMid, rHue * 2.0)
    : lerp(TintMid, TintWarm, (rHue - 0.5) * 2.0);
speciesTint *= lerp(0.82, 1.14, rVal);

// Macro branch-cluster tonal richness across the crown
float clusterWave = sin(WorldPos.x * 0.0085 + WorldPos.z * 0.0062)
                  * cos(WorldPos.y * 0.0091 - WorldPos.z * 0.0054) * 0.5 + 0.5;
float clusterVar = lerp(0.90, 1.09, clusterWave);

// Analytical 3D canopy self-shadowing & interior crown AO (0.38..1.05x)
// RelPos = WorldPos - ObjectPositionWS (per-instance offset in cm, LWC-safe via MaterialExpressionSubtract)
float hNorm = saturate((RelPos.z - HeightMin) / max(HeightSpan, 50.0));
float effRadXY = max(min(ObjRad, RadiusXY) * lerp(1.0, 1.0 - ConicalTaper, hNorm), 60.0);
float effRadZ = max(min(ObjRad, RadiusZ), 50.0);

float3 crownVec = float3(RelPos.x / effRadXY, RelPos.y / effRadXY, (RelPos.z - CoreZ) / effRadZ);
float shellDist = saturate(length(crownVec));
float3 outDir = normalize(crownVec + float3(0.0001, 0.0001, 0.0001));

// Combine leaf normal sky-facing factor, outer crown dome direction, and soft match-day directional sun bias
float skyUp = saturate(NormalWS.z * 0.50 + 0.50);
float outerUp = saturate(outDir.z * 0.50 + 0.50);
float sunDome = saturate(dot(outDir, normalize(float3(0.42, -0.52, 0.74))) * 0.5 + 0.5);

float coreAO = lerp(0.38, 1.00, pow(shellDist, 1.15));
float heightShade = lerp(0.68, 1.08, pow(hNorm, 0.85));
float domeShade = lerp(0.76, 1.06, 0.45 * skyUp + 0.30 * outerUp + 0.25 * sunDome);
float canopyShade = clamp(coreAO * heightShade * domeShade * 1.12, 0.38, 1.05);

// Cool deep interior shadow shift vs warm sunlit upper/outer leaf crown
float3 tempShift = lerp(float3(0.86, 0.94, 1.04), float3(1.05, 1.03, 0.90), saturate(shellDist * hNorm));
float3 albedo = LeafBC * speciesTint * clusterVar * canopyShade * tempShift;

// Warm backlit subsurface translucency so Irish sky & sun filter naturally through outer leaf edges
float edgeTransmission = lerp(0.55, 1.15, shellDist * (0.45 + 0.55 * hNorm));
OutSubsurface = albedo * float3(0.55, 0.72, 0.28) * SubsurfaceScale * edgeTransmission;

// Waxy sunlit outer foliage catches soft sky highlights; deep interior leaves remain matte
OutRoughness = saturate(lerp(RoughMin, RoughMax, LeafR) + (1.0 - shellDist) * 0.08);
OutAO = saturate(lerp(0.32, 1.0, pow(shellDist, 1.1) * (0.45 + 0.55 * hNorm)));
return albedo;
"""


BARK_CANOPY_HLSL = """
float spatialHash = frac(sin(dot(floor(ObjPos.xy * 0.01), float2(127.1, 311.7))) * 43758.5453);
float rVal = frac(Rand * 9.13 + spatialHash * 5.71);
float hNorm = saturate(RelPos.z / max(TrunkHeight, 100.0));
// Subtle mossy dark root flare and shadowed upper under-canopy branches
float rootAO = lerp(0.58, 1.0, smoothstep(0.0, 0.16, hNorm));
float canopyUnder = lerp(1.0, 0.62, smoothstep(0.35, 0.85, hNorm));
float shade = rootAO * canopyUnder * lerp(0.86, 1.12, rVal);
OutAO = saturate(rootAO * canopyUnder);
return BarkBC * BarkTint * shade;
"""


LEAF_SPECS = [
    dict(
        name="M_Tree_Leaf",
        bc="T_Tree_Leaf_BC",
        n="T_Tree_Leaf_N",
        r="T_Tree_Leaf_R",
        a="T_Tree_Leaf_A",
        clip=0.36,
        # SM_Tree_Broadleaf_A & B (height ~1325 cm, scaled ~1.0-1.3x -> ~1500 cm)
        tint_deep=(0.20, 0.34, 0.14),
        tint_mid=(0.31, 0.45, 0.19),
        tint_warm=(0.44, 0.54, 0.23),
        core_z=820.0,
        radius_xy=740.0,
        radius_z=520.0,
        height_min=260.0,
        height_span=1140.0,
        conical_taper=0.08,
        sss_scale=1.0,
        rough_min=0.48,
        rough_max=0.80,
    ),
    dict(
        name="M_TreeC_Leaf",
        bc="T_TreeC_Leaf_BC",
        n="T_TreeC_Leaf_N",
        r="T_TreeC_Leaf_R",
        a="T_TreeC_Leaf_A",
        clip=0.36,
        # SM_Tree_Broadleaf_C (tall ash/oak ~1425 cm, scaled ~1.0-1.4x -> ~1650 cm)
        tint_deep=(0.24, 0.38, 0.16),
        tint_mid=(0.37, 0.50, 0.21),
        tint_warm=(0.52, 0.60, 0.26),
        core_z=880.0,
        radius_xy=820.0,
        radius_z=560.0,
        height_min=300.0,
        height_span=1220.0,
        conical_taper=0.10,
        sss_scale=1.0,
        rough_min=0.46,
        rough_max=0.78,
    ),
    dict(
        name="M_Conifer_Needle",
        bc="T_Conifer_Needle_BC",
        n="T_Conifer_Needle_N",
        r="T_Conifer_Needle_R",
        a="T_Conifer_Needle_A",
        clip=0.34,
        # SM_Tree_Conifer_A (height ~1133 cm, narrow conical spire XY ~350 cm)
        tint_deep=(0.12, 0.24, 0.14),
        tint_mid=(0.18, 0.33, 0.18),
        tint_warm=(0.26, 0.40, 0.21),
        core_z=560.0,
        radius_xy=370.0,
        radius_z=480.0,
        height_min=110.0,
        height_span=1080.0,
        conical_taper=0.72,
        sss_scale=0.88,
        rough_min=0.52,
        rough_max=0.84,
    ),
    dict(
        name="M_Fern_Leaf",
        bc="T_Fern_Leaf_BC",
        n="T_Fern_Leaf_N",
        r="T_Fern_Leaf_R",
        a="T_Fern_Leaf_A",
        clip=0.38,
        # SM_Shrub_Fern_A (low arching fern rosette height ~183 cm, XY ~225 cm)
        tint_deep=(0.19, 0.36, 0.12),
        tint_mid=(0.30, 0.48, 0.17),
        tint_warm=(0.44, 0.56, 0.22),
        core_z=48.0,
        radius_xy=220.0,
        radius_z=125.0,
        height_min=0.0,
        height_span=190.0,
        conical_taper=0.0,
        sss_scale=1.08,
        rough_min=0.45,
        rough_max=0.76,
    ),
]


BARK_SPECS = [
    dict(name="M_Tree_Bark", bc="T_Tree_Bark_BC", n=None, r=None, tint=(0.60, 0.56, 0.50), trunk_h=1200.0),
    dict(name="M_Tree_Branch", bc="T_Tree_Branch_BC", n="T_Tree_Branch_N", r="T_Tree_Branch_R", tint=(0.60, 0.56, 0.50), trunk_h=1200.0),
    dict(name="M_TreeC_Bark", bc="T_TreeC_Bark_BC", n=None, r=None, tint=(0.56, 0.52, 0.46), trunk_h=1300.0),
    dict(name="M_TreeC_Branch", bc="T_TreeC_Branch_BC", n="T_TreeC_Branch_N", r="T_TreeC_Branch_R", tint=(0.58, 0.54, 0.48), trunk_h=1300.0),
    dict(name="M_Conifer_Branch", bc="T_Conifer_Branch_BC", n="T_Conifer_Branch_N", r="T_Conifer_Branch_R", tint=(0.50, 0.42, 0.34), trunk_h=1050.0),
]


def _node(mat, kind, x, y, **props):
    n = MEL.create_material_expression(mat, kind, x, y)
    for k, v in props.items():
        n.set_editor_property(k, v)
    return n


def _wire(src, dst, param):
    node, pin = src if isinstance(src, tuple) else (src, "")
    if not MEL.connect_material_expressions(node, pin, dst, param):
        raise RuntimeError(f"Failed to wire {node.get_name()}.{pin} -> {dst.get_name()}.{param}")


def _to_prop(src, prop):
    node, pin = src if isinstance(src, tuple) else (src, "")
    if not MEL.connect_material_property(node, pin, prop):
        raise RuntimeError(f"Failed to connect {node.get_name()}.{pin} -> {prop}")


def load_tex(name):
    tex = unreal.load_asset(f"{TEX_ROOT}/{name}.{name}")
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError(f"Missing foliage texture {TEX_ROOT}/{name}")
    return tex


def recreate_mat(name):
    path = f"{MAT_ROOT}/{name}"
    if EAL.does_asset_exist(path):
        if not EAL.delete_asset(path):
            raise RuntimeError(f"Could not delete {path} before clean recreation (ensure referencing meshes are not locked)")
    mat = ASSETS.create_asset(name, MAT_ROOT, unreal.Material, unreal.MaterialFactoryNew())
    if not isinstance(mat, unreal.Material):
        raise RuntimeError(f"Could not create {path}")
    mat.set_editor_property("used_with_nanite", True)
    mat.set_editor_property("used_with_instanced_static_meshes", True)
    return mat


def verify_and_save(mat):
    MEL.recompile_material(mat)
    expr_count = MEL.get_num_material_expressions(mat)
    stats = MEL.get_statistics(mat)
    unreal.log(
        f"FoliagePhotoreal built {mat.get_name()}: expr={expr_count}, "
        f"VS={stats.num_vertex_shader_instructions}, PS={stats.num_pixel_shader_instructions}, "
        f"samplers={stats.num_pixel_texture_samples}, nanite={mat.get_editor_property('used_with_nanite')}, "
        f"ism={mat.get_editor_property('used_with_instanced_static_meshes')}"
    )
    if expr_count <= 0:
        raise RuntimeError(f"{mat.get_name()} compiled with 0 expressions")
    EAL.save_loaded_asset(mat, only_if_is_dirty=False)


def build_leaf_material(spec):
    m = recreate_mat(spec["name"])
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("opacity_mask_clip_value", float(spec["clip"]))

    bc_tex = load_tex(spec["bc"])
    n_tex = load_tex(spec["n"])
    r_tex = load_tex(spec["r"])
    a_tex = load_tex(spec["a"])

    bc = _node(m, unreal.MaterialExpressionTextureSample, -1200, -480, texture=bc_tex, sampler_type=S.SAMPLERTYPE_COLOR)
    r_smp = _node(m, unreal.MaterialExpressionTextureSample, -1200, -240, texture=r_tex, sampler_type=S.SAMPLERTYPE_MASKS)
    n_smp = _node(m, unreal.MaterialExpressionTextureSample, -620, 440, texture=n_tex, sampler_type=S.SAMPLERTYPE_NORMAL)
    a_smp = _node(m, unreal.MaterialExpressionTextureSample, -620, 680, texture=a_tex, sampler_type=S.SAMPLERTYPE_MASKS)

    wp = _node(m, unreal.MaterialExpressionWorldPosition, -1480, 0)
    wp.set_editor_property("world_position_shader_offset", unreal.WorldPositionIncludedOffsets.WPT_EXCLUDE_ALL_SHADER_OFFSETS)
    obj_pos = _node(m, unreal.MaterialExpressionObjectPositionWS, -1480, 120)
    rel_pos = _node(m, unreal.MaterialExpressionSubtract, -1180, 40)
    _wire(wp, rel_pos, "A")
    _wire(obj_pos, rel_pos, "B")

    obj_rad = _node(m, unreal.MaterialExpressionObjectRadius, -1200, 180)
    nrm_ws = _node(m, unreal.MaterialExpressionVertexNormalWS, -1200, 270)
    rand = _node(m, unreal.MaterialExpressionPerInstanceRandom, -1200, 360)

    def vec(pname, rgb, y):
        return _node(
            m,
            unreal.MaterialExpressionVectorParameter,
            -1200,
            y,
            parameter_name=pname,
            default_value=unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0),
            group="Foliage",
        )

    def scalar(pname, val, y):
        return _node(
            m,
            unreal.MaterialExpressionScalarParameter,
            -1200,
            y,
            parameter_name=pname,
            default_value=float(val),
            group="Canopy",
        )

    wired = [
        ("LeafBC", (bc, "RGB")),
        ("LeafR", (r_smp, "R")),
        ("RelPos", rel_pos),
        ("ObjPos", obj_pos),
        ("ObjRad", obj_rad),
        ("WorldPos", wp),
        ("NormalWS", nrm_ws),
        ("Rand", rand),
        ("TintDeep", (vec("TintDeep", spec["tint_deep"], 460), "RGB")),
        ("TintMid", (vec("TintMid", spec["tint_mid"], 620), "RGB")),
        ("TintWarm", (vec("TintWarm", spec["tint_warm"], 780), "RGB")),
        ("CoreZ", scalar("CoreZ", spec["core_z"], 940)),
        ("RadiusXY", scalar("RadiusXY", spec["radius_xy"], 1020)),
        ("RadiusZ", scalar("RadiusZ", spec["radius_z"], 1100)),
        ("HeightMin", scalar("HeightMin", spec["height_min"], 1180)),
        ("HeightSpan", scalar("HeightSpan", spec["height_span"], 1260)),
        ("ConicalTaper", scalar("ConicalTaper", spec["conical_taper"], 1340)),
        ("SubsurfaceScale", scalar("SubsurfaceScale", spec["sss_scale"], 1420)),
        ("RoughMin", scalar("RoughMin", spec["rough_min"], 1500)),
        ("RoughMax", scalar("RoughMax", spec["rough_max"], 1580)),
    ]

    core = _node(
        m,
        unreal.MaterialExpressionCustom,
        -520,
        40,
        code=CANOPY_LEAF_HLSL,
        description="CanopyPhotorealCore",
        output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3,
    )
    c_ins = []
    for iname, _ in wired:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", iname)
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

    for iname, src in wired:
        _wire(src, core, iname)

    _to_prop((core, ""), MP.MP_BASE_COLOR)
    _to_prop((core, "OutSubsurface"), MP.MP_SUBSURFACE_COLOR)
    _to_prop((core, "OutRoughness"), MP.MP_ROUGHNESS)
    _to_prop((core, "OutAO"), MP.MP_AMBIENT_OCCLUSION)
    _to_prop((n_smp, "RGB"), MP.MP_NORMAL)
    _to_prop((a_smp, "R"), MP.MP_OPACITY_MASK)

    verify_and_save(m)
    return m


def build_bark_material(spec):
    m = recreate_mat(spec["name"])
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    m.set_editor_property("two_sided", False)

    bc_tex = load_tex(spec["bc"])
    bc = _node(m, unreal.MaterialExpressionTextureSample, -1100, -260, texture=bc_tex, sampler_type=S.SAMPLERTYPE_COLOR)
    wp = _node(m, unreal.MaterialExpressionWorldPosition, -1350, -40)
    wp.set_editor_property("world_position_shader_offset", unreal.WorldPositionIncludedOffsets.WPT_EXCLUDE_ALL_SHADER_OFFSETS)
    obj_pos = _node(m, unreal.MaterialExpressionObjectPositionWS, -1350, 80)
    rel_pos = _node(m, unreal.MaterialExpressionSubtract, -1080, 0)
    _wire(wp, rel_pos, "A")
    _wire(obj_pos, rel_pos, "B")
    rand = _node(m, unreal.MaterialExpressionPerInstanceRandom, -1080, 140)
    tint = _node(
        m,
        unreal.MaterialExpressionVectorParameter,
        -1080,
        240,
        parameter_name="BarkTint",
        default_value=unreal.LinearColor(spec["tint"][0], spec["tint"][1], spec["tint"][2], 1.0),
        group="Bark",
    )
    trunk_h = _node(
        m,
        unreal.MaterialExpressionScalarParameter,
        -1080,
        400,
        parameter_name="TrunkHeight",
        default_value=float(spec["trunk_h"]),
        group="Bark",
    )

    wired = [
        ("BarkBC", (bc, "RGB")),
        ("BarkTint", (tint, "RGB")),
        ("RelPos", rel_pos),
        ("ObjPos", obj_pos),
        ("Rand", rand),
        ("TrunkHeight", trunk_h),
    ]
    core = _node(
        m,
        unreal.MaterialExpressionCustom,
        -540,
        0,
        code=BARK_CANOPY_HLSL,
        description="BarkCanopyAO",
        output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3,
    )
    c_ins = []
    for iname, _ in wired:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", iname)
        c_ins.append(ci)
    core.set_editor_property("inputs", c_ins)
    co = unreal.CustomOutput()
    co.set_editor_property("output_name", "OutAO")
    co.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    core.set_editor_property("additional_outputs", [co])
    for iname, src in wired:
        _wire(src, core, iname)

    _to_prop((core, ""), MP.MP_BASE_COLOR)
    _to_prop((core, "OutAO"), MP.MP_AMBIENT_OCCLUSION)

    if spec["n"]:
        n_smp = _node(m, unreal.MaterialExpressionTextureSample, -600, 260, texture=load_tex(spec["n"]), sampler_type=S.SAMPLERTYPE_NORMAL)
        _to_prop((n_smp, "RGB"), MP.MP_NORMAL)
    if spec["r"]:
        r_smp = _node(m, unreal.MaterialExpressionTextureSample, -860, 460, texture=load_tex(spec["r"]), sampler_type=S.SAMPLERTYPE_MASKS)
        r_lerp = _node(m, unreal.MaterialExpressionLinearInterpolate, -560, 460, const_a=0.72, const_b=0.94)
        _wire((r_smp, "R"), r_lerp, "Alpha")
        _to_prop(r_lerp, MP.MP_ROUGHNESS)
    else:
        rc = _node(m, unreal.MaterialExpressionConstant, -560, 460, r=0.88)
        _to_prop(rc, MP.MP_ROUGHNESS)

    verify_and_save(m)
    return m


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.JPG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous([MAT_ROOT, TEX_ROOT], True)

    for spec in LEAF_SPECS:
        build_leaf_material(spec)
    for spec in BARK_SPECS:
        build_bark_material(spec)

    EAL.save_directory(MAT_ROOT, only_if_is_dirty=False)
    unreal.log("UpgradeFoliagePhotoreal complete: 4 canopy leaf/needle materials + 5 bark/branch materials upgraded.")


if __name__ == "__main__":
    main()
