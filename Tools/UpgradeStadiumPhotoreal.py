"""Upgrade Ashfield stadium perimeter hoardings & architectural bounce materials for photorealistic RTX Lumen broadcast quality.

Run inside UnrealEditor-Cmd via Tools\\Invoke-UnrealPython.ps1 against an isolated stage project:

    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\UpgradeStadiumPhotoreal.py -Project Saved\\Fleet\\R1C\\S\\Stage.uproject `
        -Show "LogPython|LogMaterial|LogShaderCompilers|Failed to compile|Error:|Fatal"

Upgrades under /Game/Ashfield/Stadium/Materials/:
  1. M_Stadium_Atlas (deleted & recreated cleanly) + reparented MI_Stadium_Hoarding & MI_Stadium_SignAtlas:
     - Realistic daytime GAA LED / printed stadium board shading controlled by scalar parameter LEDIntensity
       (1.0 on MI_Stadium_Hoarding, 0.0 on MI_Stadium_SignAtlas):
       * Distance-faded micro-LED RGB sub-pixel diode triad & anti-glare horizontal louver texture up close
       * Physical vertical LED cabinet seam lines every 160 cm + subtle per-cabinet calibration variance
       * Top/bottom anodized aluminum bezel darkening & metallic lip
       * Bottom damp turf-splash & grass-fleck dirt gradient over the lower ~20 cm on pitch-side boards
       * Grazing Fresnel acrylic/polycarbonate sheen (Roughness 0.28..0.42) + restrained daytime LED lift (0.14)
  2. M_Stadium_Flag / MI_Stadium_Flag kept clean matte fabric (LEDIntensity = 0.0, EmissiveStrength = 0.0).
  3. Architectural bounce & weathering lift on MI_Stadium_Soffit, MI_Stadium_ConcreteWall, MI_Stadium_ConcreteTread,
     MI_Stadium_RoofSheet, MI_Stadium_SteelDark, MI_Stadium_FasciaPaint, and MI_Stadium_Seat so RTX Lumen GI bounces
     bright Irish sky & turf light naturally into the Main Stand instead of crushing it into a black void.
"""

import unreal

ROOT = "/Game/Ashfield/Stadium"
MAT_ROOT = f"{ROOT}/Materials"
TEX_ROOT = f"{ROOT}/Textures"

ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EAL = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
SAMPLER = unreal.MaterialSamplerType
MP = unreal.MaterialProperty


STADIUM_ATLAS_LED_HLSL = """
float led = saturate(LEDIntensity);

// Clean matte baseline (used directly by MI_Stadium_SignAtlas when LEDIntensity == 0)
float3 matteBase = AtlasRGB * BaseScale;
float3 matteEmit = AtlasRGB * EmissiveStrength;
float matteRough = saturate(BaseRoughness);
float matteMetal = 0.0;
float matteSpec = 0.45;
float matteAO = 1.0;
float3 matteNrm = float3(0.0, 0.0, 1.0);

// Horizontal axis along whichever vertical stadium wall this hoarding sits on
float along = (abs(NormalWS.x) > abs(NormalWS.y)) ? WorldPos.y : WorldPos.x;

// Atlas has 4096 / 320 = 12.8 board rows vertically; frac(UV0.y * 12.8) runs 0..1 across every board height
float cellV = frac(UV0.y * 12.8);
float edgeV = min(cellV, 1.0 - cellV);

// Physical vertical LED panel cabinet seam lines every 160 cm + subtle per-cabinet calibration tolerance
float cabW = max(CabinetWidthCm, 40.0);
float cabIdx = floor(along / cabW);
float cabPhase = frac(along / cabW);
float cabDistCm = min(cabPhase, 1.0 - cabPhase) * cabW;
float seamGap = smoothstep(0.55, 2.0, cabDistCm);
float seamBevel = smoothstep(1.2, 4.5, cabDistCm);
float cabVar = lerp(0.955, 1.045, frac(sin(cabIdx * 91.7 + 17.3) * 43758.5453));

// Top & bottom anodized aluminum bezel darkening and inner hood lip shadow
float bezelInner = smoothstep(0.022, 0.068, edgeV);
float bezelLip = 1.0 - smoothstep(0.014, 0.038, edgeV);
float topHoodShade = lerp(0.76, 1.0, smoothstep(0.03, 0.14, cellV));
float activeMask = seamGap * bezelInner;

// Distance-faded micro-LED RGB sub-pixel grid & horizontal anti-glare louvers (zero moire at broadcast range)
float microFade = 1.0 - smoothstep(1200.0, 3800.0, CamDist);
float midFade = 1.0 - smoothstep(3200.0, 7200.0, CamDist);
float px = frac(along / 1.6);
float py = frac(WorldPos.z / 1.6);
float louver = smoothstep(0.08, 0.24, py) * smoothstep(0.96, 0.78, py);
float rDot = exp(-pow((px - 0.20) / 0.17, 2.0));
float gDot = exp(-pow((px - 0.50) / 0.17, 2.0));
float bDot = exp(-pow((px - 0.80) / 0.17, 2.0));
float3 subPixel = float3(rDot, gDot, bDot) * 1.48 * louver;
float midRib = lerp(1.0, 0.94 + 0.06 * sin(WorldPos.z * 1.96), midFade * 0.65);
float3 ledMod = lerp(float3(0.86, 0.86, 0.86) * midRib, lerp(float3(0.20, 0.21, 0.23), subPixel, 0.85), microFade);

// Bottom damp turf-splash & grass-fleck dirt gradient on lower ~20 cm of pitch-side boards (Z = 12..34 cm)
// Ground zone mask cleanly excludes the elevated upper-tier fascia ribbon (Z > 600 cm)
float groundZone = 1.0 - smoothstep(130.0, 175.0, WorldPos.z);
float n1 = sin(along * 0.031) * cos(along * 0.017 + 1.3) * 0.5 + 0.5;
float n2 = frac(sin(dot(floor(float2(along, WorldPos.z) / 3.5), float2(127.1, 311.7))) * 43758.5453);
float n3 = sin(along * 0.14 + WorldPos.z * 0.18) * 0.5 + 0.5;
float splashTop = (12.0 + DirtHeightCm) + (n1 * 8.5 - 3.0) + (n3 * 3.0);
float baseGrad = 1.0 - smoothstep(12.5, splashTop, WorldPos.z);
float flecks = smoothstep(0.62, 0.92, n2) * (1.0 - smoothstep(12.5, splashTop + 14.0, WorldPos.z)) * 0.52;
float dirtMask = saturate((baseGrad * (0.68 + 0.32 * n1) + flecks) * groundZone * DirtStrength);
float3 dirtCol = lerp(float3(0.058, 0.048, 0.034), float3(0.072, 0.088, 0.036), smoothstep(0.55, 0.90, n3));

// Grazing Fresnel protective acrylic/glass sheen & restrained daytime broadcast LED lift
float ndotv = saturate(dot(NormalWS, CamVec));
float fresnel = pow(1.0 - ndotv, 3.0);

float3 bezelCol = float3(0.055, 0.060, 0.068);
float3 boardAlbedo = AtlasRGB * BaseScale * cabVar * lerp(0.88, 1.0, seamBevel) * topHoodShade;
boardAlbedo = lerp(bezelCol, boardAlbedo * lerp(float3(1.0, 1.0, 1.0), ledMod, 0.45), activeMask);
boardAlbedo = lerp(boardAlbedo, dirtCol, dirtMask * 0.84);

// Restrained daytime LED emissive (attenuates softly at grazing angles where sky acrylic reflection dominates)
float3 boardEmit = AtlasRGB * ledMod * cabVar * EmissiveStrength * activeMask * (1.0 - dirtMask * 0.88);
boardEmit *= lerp(0.55, 1.0, pow(ndotv, 0.45));

// Clean acrylic face roughness 0.28..0.42 (smoother at grazing Fresnel angles), rougher on seams/bezels/mud
float acrylicRough = lerp(0.42, 0.28, fresnel);
float boardRough = lerp(0.54, acrylicRough, activeMask);
boardRough = lerp(0.78, boardRough, seamGap);
boardRough = lerp(boardRough, 0.86, dirtMask);

float boardMetal = bezelLip * 0.55 * (1.0 - dirtMask);
float boardSpec = lerp(0.54, 0.84, fresnel) * lerp(0.35, 1.0, activeMask) * (1.0 - dirtMask * 0.65);
float boardAO = lerp(0.28, 1.0, seamGap) * lerp(0.48, 1.0, bezelInner) * lerp(1.0, 0.65, dirtMask);

// Subtle tangent-space normal micro-relief for horizontal LED louvers up close + bezel chamfer
float louverSlope = cos(py * 6.2831853) * 0.16 * microFade * activeMask;
float bezelSlope = ((cellV < 0.05) ? -0.22 : ((cellV > 0.95) ? 0.22 : 0.0)) * (1.0 - bezelInner);
float3 boardNrm = normalize(float3(0.0, louverSlope + bezelSlope, 1.0));

OutEmissive = lerp(matteEmit, boardEmit, led);
OutRoughness = lerp(matteRough, boardRough, led);
OutMetallic = lerp(matteMetal, boardMetal, led);
OutSpecular = lerp(matteSpec, boardSpec, led);
OutAO = lerp(matteAO, boardAO, led);
OutNormal = normalize(lerp(matteNrm, boardNrm, led));
return lerp(matteBase, boardAlbedo, led);
"""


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
        raise RuntimeError(f"Missing stadium texture {TEX_ROOT}/{name}")
    return tex


def snapshot_children(parent_name):
    """Capture all MI_* assets under MAT_ROOT whose parent matches parent_name and temporarily unbind them."""
    fallback = unreal.load_asset("/Engine/EngineMaterials/WorldGridMaterial.WorldGridMaterial")
    children = []
    for asset_path in sorted(EAL.list_assets(MAT_ROOT, recursive=False)):
        asset = unreal.load_asset(asset_path)
        if not isinstance(asset, unreal.MaterialInstanceConstant):
            continue
        parent = asset.get_editor_property("parent")
        if parent and parent.get_name() == parent_name:
            scalars = {str(p.parameter_info.name): float(p.parameter_value) for p in asset.get_editor_property("scalar_parameter_values")}
            vectors = {str(p.parameter_info.name): p.parameter_value for p in asset.get_editor_property("vector_parameter_values")}
            textures = {str(p.parameter_info.name): p.parameter_value for p in asset.get_editor_property("texture_parameter_values")}
            children.append((asset, scalars, vectors, textures))
            if fallback:
                MEL.set_material_instance_parent(asset, fallback)
                MEL.update_material_instance(asset)
                EAL.save_loaded_asset(asset, only_if_is_dirty=False)
    return children


def recreate_master(name):
    path = f"{MAT_ROOT}/{name}"
    if EAL.does_asset_exist(path):
        if not EAL.delete_asset(path):
            raise RuntimeError(f"Could not delete existing {path} before clean recreation")
    mat = ASSETS.create_asset(name, MAT_ROOT, unreal.Material, unreal.MaterialFactoryNew())
    if not isinstance(mat, unreal.Material):
        raise RuntimeError(f"Could not create {path}")
    return mat


def verify_and_save_master(mat):
    MEL.recompile_material(mat)
    expr_count = MEL.get_num_material_expressions(mat)
    stats = MEL.get_statistics(mat)
    unreal.log(
        f"StadiumPhotoreal built {mat.get_name()}: expr={expr_count}, "
        f"VS={stats.num_vertex_shader_instructions}, PS={stats.num_pixel_shader_instructions}, "
        f"samplers={stats.num_pixel_texture_samples}"
    )
    if expr_count <= 0:
        raise RuntimeError(f"{mat.get_name()} compiled with 0 expressions")
    EAL.save_loaded_asset(mat, only_if_is_dirty=False)


def upgrade_atlas_and_hoardings():
    hoard_tex = load_tex("T_Stadium_Hoardings_BC")
    sign_tex = load_tex("T_Stadium_Signage_BC")
    children = snapshot_children("M_Stadium_Atlas")

    m = recreate_master("M_Stadium_Atlas")
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    m.set_editor_property("two_sided", False)
    m.set_editor_property("used_with_nanite", True)

    uv0 = _node(m, unreal.MaterialExpressionTextureCoordinate, -1300, -340, coordinate_index=0)
    atlas = _node(
        m,
        unreal.MaterialExpressionTextureSampleParameter2D,
        -1020,
        -340,
        parameter_name="AtlasTex",
        texture=hoard_tex,
        sampler_type=SAMPLER.SAMPLERTYPE_COLOR,
        group="Atlas",
    )
    _wire(uv0, atlas, "UVs")

    wp = _node(m, unreal.MaterialExpressionWorldPosition, -1300, -100)
    wp.set_editor_property("world_position_shader_offset", unreal.WorldPositionIncludedOffsets.WPT_EXCLUDE_ALL_SHADER_OFFSETS)
    cam_pos = _node(m, unreal.MaterialExpressionCameraPositionWS, -1300, 20)
    cam_dist = _node(m, unreal.MaterialExpressionDistance, -1020, -20)
    _wire(wp, cam_dist, "A")
    _wire(cam_pos, cam_dist, "B")

    nrm_ws = _node(m, unreal.MaterialExpressionVertexNormalWS, -1020, 110)
    cam_vec = _node(m, unreal.MaterialExpressionCameraVectorWS, -1020, 210)

    def scalar(name, default, y, group="LED"):
        return _node(m, unreal.MaterialExpressionScalarParameter, -1020, y, parameter_name=name, default_value=float(default), group=group)

    wired = [
        ("AtlasRGB", (atlas, "RGB")),
        ("UV0", uv0),
        ("WorldPos", wp),
        ("NormalWS", nrm_ws),
        ("CamVec", cam_vec),
        ("CamDist", cam_dist),
        ("BaseScale", scalar("BaseScale", 0.78, 320, "Atlas")),
        ("EmissiveStrength", scalar("EmissiveStrength", 0.14, 410, "Atlas")),
        ("BaseRoughness", scalar("Roughness", 0.36, 500, "Atlas")),
        ("LEDIntensity", scalar("LEDIntensity", 1.0, 590, "LED")),
        ("CabinetWidthCm", scalar("CabinetWidthCm", 160.0, 680, "LED")),
        ("DirtHeightCm", scalar("DirtHeightCm", 22.0, 770, "Weathering")),
        ("DirtStrength", scalar("DirtStrength", 0.85, 860, "Weathering")),
    ]

    core = _node(
        m,
        unreal.MaterialExpressionCustom,
        -480,
        140,
        code=STADIUM_ATLAS_LED_HLSL,
        description="StadiumAtlasLEDCore",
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
        ("OutEmissive", unreal.CustomMaterialOutputType.CMOT_FLOAT3),
        ("OutRoughness", unreal.CustomMaterialOutputType.CMOT_FLOAT1),
        ("OutMetallic", unreal.CustomMaterialOutputType.CMOT_FLOAT1),
        ("OutSpecular", unreal.CustomMaterialOutputType.CMOT_FLOAT1),
        ("OutAO", unreal.CustomMaterialOutputType.CMOT_FLOAT1),
        ("OutNormal", unreal.CustomMaterialOutputType.CMOT_FLOAT3),
    ):
        co = unreal.CustomOutput()
        co.set_editor_property("output_name", oname)
        co.set_editor_property("output_type", otype)
        c_outs.append(co)
    core.set_editor_property("additional_outputs", c_outs)

    for iname, src in wired:
        _wire(src, core, iname)

    _to_prop((core, ""), MP.MP_BASE_COLOR)
    _to_prop((core, "OutEmissive"), MP.MP_EMISSIVE_COLOR)
    _to_prop((core, "OutRoughness"), MP.MP_ROUGHNESS)
    _to_prop((core, "OutMetallic"), MP.MP_METALLIC)
    _to_prop((core, "OutSpecular"), MP.MP_SPECULAR)
    _to_prop((core, "OutAO"), MP.MP_AMBIENT_OCCLUSION)
    _to_prop((core, "OutNormal"), MP.MP_NORMAL)
    verify_and_save_master(m)

    # Reparent all children & set calibrated Hoarding vs SignAtlas overrides
    overrides = {
        "MI_Stadium_Hoarding": dict(
            scalars=dict(
                BaseScale=0.78,
                EmissiveStrength=0.14,
                Roughness=0.36,
                LEDIntensity=1.0,
                CabinetWidthCm=160.0,
                DirtHeightCm=22.0,
                DirtStrength=0.85,
            ),
            textures=dict(AtlasTex=hoard_tex),
        ),
        "MI_Stadium_SignAtlas": dict(
            scalars=dict(
                BaseScale=0.92,
                EmissiveStrength=0.0,
                Roughness=0.55,
                LEDIntensity=0.0,
            ),
            textures=dict(AtlasTex=sign_tex),
        ),
    }

    reparented = set()
    for inst, old_s, old_v, old_t in children:
        name = inst.get_name()
        MEL.set_material_instance_parent(inst, m)
        if name in overrides:
            spec = overrides[name]
            for k, v in spec.get("scalars", {}).items():
                MEL.set_material_instance_scalar_parameter_value(inst, k, float(v))
            for k, v in spec.get("textures", {}).items():
                MEL.set_material_instance_texture_parameter_value(inst, k, v)
        else:
            for k, v in old_s.items():
                MEL.set_material_instance_scalar_parameter_value(inst, k, float(v))
            for k, v in old_v.items():
                MEL.set_material_instance_vector_parameter_value(inst, k, v)
            for k, v in old_t.items():
                if v:
                    MEL.set_material_instance_texture_parameter_value(inst, k, v)
        MEL.update_material_instance(inst)
        EAL.save_loaded_asset(inst, only_if_is_dirty=False)
        reparented.add(name)
        unreal.log(f"Updated {name} (parent=M_Stadium_Atlas)")

    for required in ("MI_Stadium_Hoarding", "MI_Stadium_SignAtlas"):
        if required not in reparented:
            raise RuntimeError(f"Expected {required} under {MAT_ROOT}")


def verify_clean_matte_flag():
    """Keep M_Stadium_Flag / MI_Stadium_Flag clean matte fabric with LEDIntensity=0.0 and zero emissive."""
    flag_tex = load_tex("T_Stadium_Flags_BC")
    children = snapshot_children("M_Stadium_Flag")

    m = recreate_master("M_Stadium_Flag")
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    m.set_editor_property("used_with_nanite", True)

    uv0 = _node(m, unreal.MaterialExpressionTextureCoordinate, -1100, -240, coordinate_index=0)
    atlas = _node(
        m,
        unreal.MaterialExpressionTextureSampleParameter2D,
        -820,
        -240,
        parameter_name="AtlasTex",
        texture=flag_tex,
        sampler_type=SAMPLER.SAMPLERTYPE_COLOR,
        group="Atlas",
    )
    _wire(uv0, atlas, "UVs")
    base_scale = _node(m, unreal.MaterialExpressionScalarParameter, -820, -20, parameter_name="BaseScale", default_value=0.95, group="Atlas")
    emissive_str = _node(m, unreal.MaterialExpressionScalarParameter, -820, 70, parameter_name="EmissiveStrength", default_value=0.0, group="Atlas")
    led_int = _node(m, unreal.MaterialExpressionScalarParameter, -820, 160, parameter_name="LEDIntensity", default_value=0.0, group="LED")
    rough = _node(m, unreal.MaterialExpressionScalarParameter, -820, 250, parameter_name="Roughness", default_value=0.78, group="Atlas")

    base_mul = _node(m, unreal.MaterialExpressionMultiply, -460, -180)
    _wire((atlas, "RGB"), base_mul, "A")
    _wire(base_scale, base_mul, "B")

    emit_gain = _node(m, unreal.MaterialExpressionMultiply, -560, 110)
    _wire(emissive_str, emit_gain, "A")
    _wire(led_int, emit_gain, "B")
    emit_mul = _node(m, unreal.MaterialExpressionMultiply, -340, 80)
    _wire((atlas, "RGB"), emit_mul, "A")
    _wire(emit_gain, emit_mul, "B")

    bend = _node(
        m,
        unreal.MaterialExpressionCustom,
        -460,
        360,
        description="Pin cloth at the pole",
        output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3,
        code="""
float flap = saturate(ClothUV.x);
float phase = Time * 4.1 - ClothUV.x * 8.5 + ClothUV.y * 1.8;
return flap * flap * float3(2 * cos(phase), 18 * sin(phase), 6 * cos(phase * .82));
""",
    )
    uv1 = _node(m, unreal.MaterialExpressionTextureCoordinate, -820, 350, coordinate_index=1)
    tm = _node(m, unreal.MaterialExpressionTime, -820, 440)
    b_ins = []
    for iname in ("ClothUV", "Time"):
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", iname)
        b_ins.append(ci)
    bend.set_editor_property("inputs", b_ins)
    _wire(uv1, bend, "ClothUV")
    _wire(tm, bend, "Time")

    _to_prop(base_mul, MP.MP_BASE_COLOR)
    _to_prop(emit_mul, MP.MP_EMISSIVE_COLOR)
    _to_prop(rough, MP.MP_ROUGHNESS)
    _to_prop(bend, MP.MP_WORLD_POSITION_OFFSET)
    verify_and_save_master(m)

    for inst, _, _, _ in children:
        MEL.set_material_instance_parent(inst, m)
        MEL.set_material_instance_scalar_parameter_value(inst, "BaseScale", 0.95)
        MEL.set_material_instance_scalar_parameter_value(inst, "EmissiveStrength", 0.0)
        MEL.set_material_instance_scalar_parameter_value(inst, "LEDIntensity", 0.0)
        MEL.set_material_instance_scalar_parameter_value(inst, "Roughness", 0.78)
        MEL.set_material_instance_texture_parameter_value(inst, "AtlasTex", flag_tex)
        MEL.update_material_instance(inst)
        EAL.save_loaded_asset(inst, only_if_is_dirty=False)
        unreal.log(f"Updated {inst.get_name()} (clean matte flag, LEDIntensity=0.0)")


def upgrade_architectural_bounce():
    """Lift crushed soffit, concrete, cladding, steel, fascia, and seat reflectance for natural RTX Lumen GI bounce."""
    roof_bc = load_tex("T_Stadium_RoofSheet_BC")
    roof_n = load_tex("T_Stadium_RoofSheet_N")
    roof_orm = load_tex("T_Stadium_RoofSheet_ORM")

    surface_updates = {
        # Lift pitch-black roof soffit (~0.05 linear) to bright architectural steel-grey decking (~0.24-0.27 linear)
        # so RTX Lumen bounces Irish sky and emerald pitch light down across the Main Stand bowl.
        "MI_Stadium_Soffit": dict(
            scalars=dict(
                TileWidthCm=120.0,
                TileAspect=1.0,
                NormalStrength=0.85,
                RoughScale=1.0,
                RoughBias=0.24,
                MetalScale=0.18,
                MetalBias=0.0,
                MacroAmount=0.35,
                DirtAmount=0.25,
                WearAmount=0.15,
                MossAmount=0.0,
                AOStrength=0.38,
            ),
            vectors=dict(
                Tint=(0.82, 0.85, 0.88),
                DirtColor=(0.14, 0.14, 0.14),
            ),
            textures=dict(
                BaseColorTex=roof_bc,
                NormalTex=roof_n,
                ORMTex=roof_orm,
            ),
        ),
        # Warm-neutral cast concrete retaining walls & vomitories (~0.48-0.51 linear clean, cleaner grime)
        "MI_Stadium_ConcreteWall": dict(
            scalars=dict(
                MacroAmount=0.42,
                DirtAmount=0.55,
                MossAmount=0.22,
                AOStrength=0.62,
                RoughBias=0.02,
            ),
            vectors=dict(
                Tint=(1.06, 1.05, 1.01),
                DirtColor=(0.14, 0.13, 0.115),
            ),
        ),
        # Stand bowl & terrace concrete treads (~0.40 linear bounce floor)
        "MI_Stadium_ConcreteTread": dict(
            scalars=dict(
                MacroAmount=0.42,
                DirtAmount=0.50,
                MossAmount=0.18,
                AOStrength=0.58,
                RoughBias=0.05,
            ),
            vectors=dict(
                Tint=(1.32, 1.31, 1.26),
                DirtColor=(0.14, 0.13, 0.115),
            ),
        ),
        # Corrugated cladding roof sheets (~0.29 linear weathered slate-grey with satin sky sheen)
        "MI_Stadium_RoofSheet": dict(
            scalars=dict(
                MacroAmount=0.45,
                DirtAmount=0.55,
                MossAmount=0.12,
                AOStrength=0.62,
                MetalScale=0.28,
                RoughBias=0.16,
            ),
            vectors=dict(
                Tint=(0.86, 0.89, 0.94),
                DirtColor=(0.12, 0.12, 0.125),
            ),
        ),
        # Structural steel trusses, columns & press-box frames (~0.23 linear architectural steel)
        "MI_Stadium_SteelDark": dict(
            scalars=dict(
                MacroAmount=0.35,
                DirtAmount=0.42,
                MossAmount=0.0,
                AOStrength=0.58,
                MetalScale=0.55,
                RoughBias=0.06,
            ),
            vectors=dict(
                Tint=(1.92, 1.98, 2.08),
                DirtColor=(0.11, 0.11, 0.115),
            ),
        ),
        # Deep architectural GAA slate-teal fascia cladding (~0.14 linear instead of 0.05 crushed black)
        "MI_Stadium_FasciaPaint": dict(
            scalars=dict(
                MacroAmount=0.35,
                DirtAmount=0.40,
                MossAmount=0.0,
                AOStrength=0.58,
                MetalScale=0.18,
                RoughBias=0.26,
            ),
            vectors=dict(
                Tint=(0.115, 0.145, 0.155),
                DirtColor=(0.10, 0.105, 0.105),
            ),
        ),
    }

    for name, spec in surface_updates.items():
        mi = unreal.load_asset(f"{MAT_ROOT}/{name}.{name}")
        if not isinstance(mi, unreal.MaterialInstanceConstant):
            raise RuntimeError(f"Missing stadium surface instance {name}")
        for k, v in spec.get("scalars", {}).items():
            MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
        for k, rgb in spec.get("vectors", {}).items():
            MEL.set_material_instance_vector_parameter_value(mi, k, unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0))
        for k, tex in spec.get("textures", {}).items():
            MEL.set_material_instance_texture_parameter_value(mi, k, tex)
        MEL.update_material_instance(mi)
        EAL.save_loaded_asset(mi, only_if_is_dirty=False)
        unreal.log(f"Upgraded architectural bounce on {name}")

    # Injection-molded HDPE stadium seats: brighter teal/gold/white club palette & realistic specular sheen
    seat = unreal.load_asset(f"{MAT_ROOT}/MI_Stadium_Seat.MI_Stadium_Seat")
    if not isinstance(seat, unreal.MaterialInstanceConstant):
        raise RuntimeError("Missing MI_Stadium_Seat")
    MEL.set_material_instance_scalar_parameter_value(seat, "Roughness", 0.38)
    MEL.set_material_instance_scalar_parameter_value(seat, "NormalStrength", 0.85)
    MEL.set_material_instance_scalar_parameter_value(seat, "DirtAmount", 0.35)
    MEL.set_material_instance_vector_parameter_value(seat, "ColorPrimary", unreal.LinearColor(0.095, 0.21, 0.25, 1.0))
    MEL.set_material_instance_vector_parameter_value(seat, "ColorSecondary", unreal.LinearColor(0.64, 0.48, 0.14, 1.0))
    MEL.set_material_instance_vector_parameter_value(seat, "ColorTertiary", unreal.LinearColor(0.70, 0.71, 0.69, 1.0))
    MEL.update_material_instance(seat)
    EAL.save_loaded_asset(seat, only_if_is_dirty=False)
    unreal.log("Upgraded MI_Stadium_Seat (lifted club palette & HDPE specular roughness=0.38)")


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.JPG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous([MAT_ROOT, TEX_ROOT], True)

    upgrade_atlas_and_hoardings()
    verify_clean_matte_flag()
    upgrade_architectural_bounce()

    EAL.save_directory(MAT_ROOT, only_if_is_dirty=False)
    unreal.log("UpgradeStadiumPhotoreal complete.")


if __name__ == "__main__":
    main()
