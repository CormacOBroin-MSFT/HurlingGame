"""Import the Ashfield hurler kit into an Unreal Engine 5.7 project (run with -run=pythonscript).

Environment:
    ASHFIELD_KIT_DIR      folder with SK_AshfieldHurler.fbx and SM_AshfieldHurley.fbx from BuildHurlerKit.py
    ASHFIELD_HURLER_SURFACES  directory of 4K textures baked by BuildHurlerSurfaces.py; omit for geometry-only QA
    ASHFIELD_RIG_OUTPUT   optional: folder with A_Proof.fbx + rig_reference.json (BuildHurlerRig.py --proof-fbx);
                          the proof animation is imported onto the new skeleton and compared with Blender

Assets are created under /Game/Ashfield/Hurler/ (SK_, SM_, T_, M_, MI_), idempotently (replace_existing).
The game assigns the skin and kit materials by the verified FBX slot names in UHurlAppearanceComponent::TintPlayer.
"""

import json
import os
from pathlib import Path

import unreal

DEST = "/Game/Ashfield/Hurler"
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary
FPS = 60.0

SLOT_CONTRACT = (
    "SkinBody", "SkinHead", "Eyes", "Lashes", "Brows", "Hair", "Teeth", "Jersey", "JerseyTrim", "Shorts", "Socks",
    "Boots", "BootSole", "Helmet", "HelmetTrim", "Cage", "Hurley", "HurleyGrip", "HurleyBand", "Numbers",
)
SURFACES = {
    "JerseyTrim": ("Cloth", .74, 0),
    "Shorts": ("Cloth", .71, 0), "Socks": ("Cloth", .82, 0),
    "Boots": ("Leather", .42, 0), "BootSole": ("Leather", .77, 0),
    "Hurley": ("Ash", .48, 0), "HurleyGrip": ("Leather", .72, 0),
    "SkinBody": ("Skin", .54, 0), "SkinHead": ("Skin", .50, 0),
    "Helmet": (None, .32, 0), "HelmetTrim": (None, .45, 0),
    "Cage": (None, .35, .7), "HurleyBand": (None, .39, .75),
    "Eyes": (None, .21, 0), "Teeth": (None, .31, 0),
}


def import_fbx(source, kind, skeleton=None, destination=DEST, name=None):
    task = unreal.AssetImportTask()
    task.filename = str(source)
    task.destination_path = destination
    task.destination_name = name or Path(source).stem
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = True
    options = unreal.FbxImportUI()
    options.automated_import_should_detect_type = False
    options.import_materials = False
    options.import_textures = False
    if kind == "skeletal":
        options.mesh_type_to_import = unreal.FBXImportType.FBXIT_SKELETAL_MESH
        options.import_as_skeletal = True
        options.import_animations = False
        data = options.skeletal_mesh_import_data
        data.set_editor_property("import_mesh_lods", False)
        data.set_editor_property("preserve_smoothing_groups", True)
        data.set_editor_property("import_morph_targets", False)
        data.set_editor_property("update_skeleton_reference_pose", False)
    elif kind == "static":
        options.mesh_type_to_import = unreal.FBXImportType.FBXIT_STATIC_MESH
        options.import_as_skeletal = False
        options.import_animations = False
        data = options.static_mesh_import_data
        data.set_editor_property("auto_generate_collision", False)
        data.set_editor_property("generate_lightmap_u_vs", False)
        data.set_editor_property("combine_meshes", True)
    else:
        options.mesh_type_to_import = unreal.FBXImportType.FBXIT_ANIMATION
        options.import_mesh = False
        options.import_animations = True
        options.skeleton = skeleton
    task.options = options
    ASSETS.import_asset_tasks([task])
    return EDIT.load_asset(f"{destination}/{name or Path(source).stem}")


def slot_names(mesh):
    return [str(m.get_editor_property("material_slot_name")) for m in mesh.get_editor_property("materials")]


def check_meshes(kit_dir):
    mesh = import_fbx(kit_dir / "SK_AshfieldHurler.fbx", "skeletal")
    if not isinstance(mesh, unreal.SkeletalMesh) or not mesh.get_editor_property("skeleton"):
        raise RuntimeError("SK_AshfieldHurler must import as one skeletal mesh with a skeleton")
    bounds = mesh.get_imported_bounds()
    top = bounds.origin.z + bounds.box_extent.z
    bottom = bounds.origin.z - bounds.box_extent.z
    slots = slot_names(mesh)
    missing = [s for s in SLOT_CONTRACT if s not in slots]
    extra = [s for s in slots if s not in SLOT_CONTRACT]
    unreal.log(f"Hurler kit mesh: bounds z {bottom:.2f}..{top:.2f} cm, {len(slots)} material slots {slots}")
    if missing:
        message = f"Missing contract material slots: {missing}"
        if os.environ.get("ASHFIELD_KIT_RELAX") == "1":
            unreal.log_warning(message)
        else:
            raise RuntimeError(message)
    if extra:
        unreal.log_warning(f"Extra material slots (not in the contract): {extra}")
    hurley_path = kit_dir / "SM_AshfieldHurley.fbx"
    if not hurley_path.exists() and os.environ.get("ASHFIELD_KIT_RELAX") == "1":
        return mesh, None
    hurley = import_fbx(hurley_path, "static")
    box = hurley.get_bounding_box()
    size = box.max - box.min
    longest = max(size.x, size.y, size.z)
    unreal.log(f"Hurley static mesh: {longest:.2f} cm long, origin-to-bounds min {box.min} max {box.max}")
    if not 91.0 <= longest <= 93.0:
        raise RuntimeError(f"Hurley length {longest:.2f} cm, expected about 91.8")
    return mesh, hurley


def component_position(animation, bone, time):
    chain = [str(name) for name in unreal.AnimationLibrary.find_bone_path_to_root(animation, bone)]
    if chain[0] == bone:
        chain.reverse()
    pose = unreal.Transform()
    for name in chain:
        pose = unreal.AnimationLibrary.get_bone_pose_for_time(animation, name, time, False).multiply(pose)
    return pose.translation, chain


def check_proof(mesh, rig_dir):
    proof = rig_dir / "A_Proof.fbx"
    reference = rig_dir / "rig_reference.json"
    if not proof.exists() or not reference.exists():
        unreal.log_warning("No A_Proof.fbx/rig_reference.json: skipping animation parity check")
        return
    animation = import_fbx(proof, "animation", mesh.get_editor_property("skeleton"), destination=DEST + "/Proof")
    data = json.loads(reference.read_text())
    worst = 0.0
    for frame, bones in data.items():
        for bone, item in bones.items():
            position, chain = component_position(animation, bone, (int(frame) - 1) / FPS)
            if chain[0] != "root":
                raise RuntimeError(f"Skeleton must start at root, not {chain[0]}")
            error = (position - unreal.Vector(*item["ue"])).length()
            worst = max(worst, error)
    unreal.log(f"Proof animation parity on the kit skeleton: worst bone error {worst:.3f} cm")
    if worst > 0.6:
        raise RuntimeError(f"Proof animation differs from Blender by {worst:.2f} cm")


def load_or_create(name, cls, factory):
    dest = f"{DEST}/Surfaces"
    path = f"{dest}/{name}"
    asset = EDIT.load_asset(path) if EDIT.does_asset_exist(path) else ASSETS.create_asset(name, dest, cls, factory())
    if not isinstance(asset, cls):
        raise RuntimeError(f"Could not create {path}")
    return asset


def import_surface_texture(path, normal):
    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = f"{DEST}/Surfaces"
    task.destination_name = path.stem
    task.automated = True
    task.replace_existing = True
    ASSETS.import_asset_tasks([task])
    texture = EDIT.load_asset(f"{DEST}/Surfaces/{path.stem}")
    if not isinstance(texture, unreal.Texture2D) or (texture.blueprint_get_size_x(), texture.blueprint_get_size_y()) != (4096, 4096):
        raise RuntimeError(f"Hurler texture must be 4096 x 4096: {path}")
    texture.set_editor_property("srgb", not normal)
    texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP
                                if normal else unreal.TextureCompressionSettings.TC_DEFAULT)
    texture.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER_NORMAL_MAP
                                if normal else unreal.TextureGroup.TEXTUREGROUP_CHARACTER)
    EDIT.save_loaded_asset(texture, only_if_is_dirty=False)
    return texture


def build_jersey_finish(cloth):
    """Original Ashfield patch and garment construction details, projected in the skinned mesh's rest space."""
    mat = load_or_create("M_HurlerJersey", unreal.Material, unreal.MaterialFactoryNew)
    graph = unreal.MaterialEditingLibrary
    mat.set_editor_property("used_with_skeletal_mesh", True)
    graph.delete_all_material_expressions(mat)

    def node(cls, x, y, **settings):
        expr = graph.create_material_expression(mat, cls, x, y)
        for key, value in settings.items():
            expr.set_editor_property(key, value)
        return expr

    def wire(source, target, name, pin=""):
        if not graph.connect_material_expressions(source, pin, target, name):
            raise RuntimeError(f"Ashfield jersey: cannot connect {name}")

    position = node(unreal.MaterialExpressionPreSkinnedPosition, -1230, -240)
    rest = node(unreal.MaterialExpressionVertexInterpolator, -950, -240)
    wire(position, rest, "")
    uv = node(unreal.MaterialExpressionTextureCoordinate, -970, 100, coordinate_index=1)
    colour = node(unreal.MaterialExpressionVectorParameter, -690, -540, parameter_name="Color",
                  default_value=unreal.LinearColor(.018, .15, .20))
    accent = node(unreal.MaterialExpressionVectorParameter, -690, -350, parameter_name="SecondaryColor",
                  default_value=unreal.LinearColor(.83, .42, .04))
    base = node(unreal.MaterialExpressionTextureSample, -645, 100, texture=cloth[0],
                sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
    detail = node(unreal.MaterialExpressionTextureSample, -645, 355, texture=cloth[1],
                  sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    wire(uv, base, "UVs")
    wire(uv, detail, "UVs")
    finish = node(unreal.MaterialExpressionCustom, -200, -360,
                  output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3, code="""
float sideX = abs(Rest.x);
float sidePanel = smoothstep(14, 21, sideX) * (1 - smoothstep(142, 149, Rest.z));
float seamX = 15.6 + 1.8 * cos((Rest.z - 103) * .063);
float seam = (1 - smoothstep(.1, .48, abs(sideX - seamX))) * (1 - smoothstep(141, 147, Rest.z));
float stitches = smoothstep(.12, .48, sin(Rest.z * 15.5));
float rally = (Rest.z - 121) + sin(Rest.x * .27) * 2.4 + (sideX - 10) * .24;
float fold = sin(.50 * rally) * .038 + sin(.91 * rally + Rest.x * .11) * .022;
float collarShadow = smoothstep(145, 153, Rest.z) * (1 - smoothstep(8, 15, sideX));
float3 textile = Shirt * Weave * (1 + fold - .22 * sidePanel - .11 * collarShadow);
textile = lerp(textile, lerp(Shirt * .47, Shirt * 1.31, stitches), seam * .78);

// Original Ashfield crest: a stitched shield with two crossed ash hurleys.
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
float thread = .86 + .14 * sin(18 * p.x + 19 * p.y);
float3 badge = lerp(Accent * thread, lerp(float3(.018,.035,.038), float3(.81,.75,.59), max(sticks, blades)), inset);
return lerp(textile, badge, edge);
""")
    inputs = []
    sources = {"Rest": (rest, ""), "Shirt": (colour, "RGB"), "Accent": (accent, "RGB"), "Weave": (base, "R")}
    for name in sources:
        item = unreal.CustomInput()
        item.set_editor_property("input_name", name)
        inputs.append(item)
    finish.set_editor_property("inputs", inputs)
    for name, (source, pin) in sources.items():
        wire(source, finish, name, pin)
    rough = node(unreal.MaterialExpressionConstant, -210, 170, r=.68)
    specular = node(unreal.MaterialExpressionConstant, -210, 290, r=.34)
    for expr, pin, prop in ((finish, "", "BASE_COLOR"), (detail, "RGB", "NORMAL"),
                            (rough, "", "ROUGHNESS"), (specular, "", "SPECULAR")):
        if not graph.connect_material_property(expr, pin, getattr(unreal.MaterialProperty, f"MP_{prop}")):
            raise RuntimeError(f"Ashfield jersey: cannot connect {prop}")
    graph.recompile_material(mat)
    EDIT.save_loaded_asset(mat, only_if_is_dirty=False)

    jersey = load_or_create("MI_Hurler_Jersey", unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew)
    graph.set_material_instance_parent(jersey, mat)
    graph.update_material_instance(jersey)
    EDIT.save_loaded_asset(jersey, only_if_is_dirty=False)
    return jersey


def build_surfaces(static_hurley, root):
    library = unreal.MaterialEditingLibrary
    textures = {family: tuple(import_surface_texture(root / f"T_Hurler{family}_{s}.png", s == "N") for s in ("BC", "N"))
                for family in ("Cloth", "Leather", "Ash", "Skin")}
    material = load_or_create("M_HurlerSurface", unreal.Material, unreal.MaterialFactoryNew)
    material.set_editor_property("used_with_skeletal_mesh", True)
    library.delete_all_material_expressions(material)

    def node(kind, x, y, **properties):
        expr = library.create_material_expression(material, kind, x, y)
        for key, value in properties.items():
            expr.set_editor_property(key, value)
        return expr

    def connect(source, target, name, output=""):
        if not library.connect_material_expressions(source, output, target, name):
            raise RuntimeError(f"Hurler surface: cannot connect {name}")

    uv = node(unreal.MaterialExpressionTextureCoordinate, -960, -160, coordinate_index=1)
    tint = node(unreal.MaterialExpressionVectorParameter, -690, -310, parameter_name="Color",
                default_value=unreal.LinearColor(.65, .65, .65))
    bc = node(unreal.MaterialExpressionTextureSampleParameter2D, -690, -160, parameter_name="DetailColor",
              texture=textures["Cloth"][0], sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
    normal = node(unreal.MaterialExpressionTextureSampleParameter2D, -690, 125, parameter_name="DetailNormal",
                  texture=textures["Cloth"][1], sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    detail = node(unreal.MaterialExpressionScalarParameter, -690, 420, parameter_name="DetailAmount", default_value=1.0)
    rough = node(unreal.MaterialExpressionScalarParameter, -265, 520, parameter_name="Roughness", default_value=.60)
    metal = node(unreal.MaterialExpressionScalarParameter, -260, 610, parameter_name="Metallic", default_value=0.0)
    color_detail = node(unreal.MaterialExpressionLinearInterpolate, -390, -155, const_a=1.0)
    normal_detail = node(unreal.MaterialExpressionLinearInterpolate, -375, 130)
    flat = node(unreal.MaterialExpressionConstant3Vector, -690, 345, constant=unreal.LinearColor(0, 0, 1))
    color = node(unreal.MaterialExpressionMultiply, -130, -260)
    connect(uv, bc, "UVs")
    connect(uv, normal, "UVs")
    connect(bc, color_detail, "B", "RGB")
    connect(detail, color_detail, "Alpha")
    connect(flat, normal_detail, "A")
    connect(normal, normal_detail, "B", "RGB")
    connect(detail, normal_detail, "Alpha")
    connect(color_detail, color, "A")
    connect(tint, color, "B", "RGB")
    for expr, prop in ((color, "BASE_COLOR"), (normal_detail, "NORMAL"), (rough, "ROUGHNESS"), (metal, "METALLIC")):
        if not library.connect_material_property(expr, "", getattr(unreal.MaterialProperty, f"MP_{prop}")):
            raise RuntimeError(f"Hurler surface: cannot connect {prop}")
    library.recompile_material(material)
    EDIT.save_loaded_asset(material, only_if_is_dirty=False)

    instances = {}
    for slot in SLOT_CONTRACT:
        if slot == "Numbers":
            instances[slot] = build_numbers()
            continue
        if slot == "Jersey":
            instances[slot] = build_jersey_finish(textures["Cloth"])
            continue
        family, roughness, metallic = SURFACES.get(slot, (None, .58, 0))
        instance = load_or_create(f"MI_Hurler_{slot}", unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew)
        library.set_material_instance_parent(instance, material)
        strength = .36 if family == "Skin" else .72 if family else 0.0
        for param, value in (("Roughness", roughness), ("Metallic", metallic), ("DetailAmount", strength)):
            library.set_material_instance_scalar_parameter_value(instance, param, value)
        if family:
            library.set_material_instance_texture_parameter_value(instance, "DetailColor", textures[family][0])
            library.set_material_instance_texture_parameter_value(instance, "DetailNormal", textures[family][1])
        library.update_material_instance(instance)
        EDIT.save_loaded_asset(instance, only_if_is_dirty=False)
        instances[slot] = instance

    if static_hurley:
        for index, part in enumerate(static_hurley.get_editor_property("static_materials")):
            slot = str(part.get_editor_property("material_slot_name"))
            if slot in instances:
                static_hurley.set_material(index, instances[slot])
    unreal.log(f"Hurler kit surfaces: {len(instances)} materials, {2 * len(textures)} verified 4K textures")


def build_numbers():
    mat = load_or_create("M_HurlerNumbers", unreal.Material, unreal.MaterialFactoryNew)
    graph = unreal.MaterialEditingLibrary
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    mat.set_editor_property("used_with_skeletal_mesh", True)
    graph.delete_all_material_expressions(mat)

    def node(cls, x, y, **settings):
        expr = graph.create_material_expression(mat, cls, x, y)
        for key, value in settings.items():
            expr.set_editor_property(key, value)
        return expr

    mask = node(unreal.MaterialExpressionCustom, -240, 0,
                output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT1, code="""
const uint segments[10] = {63, 6, 91, 79, 102, 109, 125, 7, 127, 111};
const float2 centres[7] = {float2(.5,.11), float2(.75,.31), float2(.75,.69), float2(.5,.89),
                          float2(.25,.69), float2(.25,.31), float2(.5,.50)};
float pick = UV.x < .5 ? DigitA : DigitB;
if (pick < 0) return 0;
uint glyph = segments[clamp((int)round(pick), 0, 9)];
float2 p = float2(frac(UV.x * 2), UV.y);
if (glyph == 6)
{
    float stem = step(abs(p.x - .52), .085) * step(abs(p.y - .51), .39);
    float crown = step(abs(p.x - .39), .15) * step(abs(p.y - .22 + (p.x - .39) * .55), .075);
    float base = step(abs(p.x - .52), .23) * step(abs(p.y - .86), .065);
    return max(stem, max(crown, base));
}
float coverage = 0;
for (int i = 0; i < 7; ++i)
{
    bool horizontal = i == 0 || i == 3 || i == 6;
    float2 d = abs(p - centres[i]) - (horizontal ? float2(.22,.072) : float2(.088,.20));
    coverage = max(coverage, ((glyph >> i) & 1u) * step(max(d.x,d.y), 0));
}
return coverage;
""")
    uv = node(unreal.MaterialExpressionTextureCoordinate, -680, -60)
    digit_a = node(unreal.MaterialExpressionScalarParameter, -680, 100, parameter_name="DigitA", default_value=1)
    digit_b = node(unreal.MaterialExpressionScalarParameter, -680, 260, parameter_name="DigitB", default_value=1)
    inputs = {"UV": uv, "DigitA": digit_a, "DigitB": digit_b}
    custom_inputs = []
    for name in inputs:
        item = unreal.CustomInput()
        item.set_editor_property("input_name", name)
        custom_inputs.append(item)
    mask.set_editor_property("inputs", custom_inputs)
    for key, source in inputs.items():
        if not graph.connect_material_expressions(source, "", mask, key):
            raise RuntimeError(f"Hurler number cannot connect {key}")
    colour = node(unreal.MaterialExpressionVectorParameter, -265, -240, parameter_name="Color",
                  default_value=unreal.LinearColor(.82, .84, .80))
    world_normal = node(unreal.MaterialExpressionVertexNormalWS, -655, 430)
    lift = node(unreal.MaterialExpressionMultiply, -250, 425, const_b=.85)
    if not graph.connect_material_expressions(world_normal, "", lift, "A"):
        raise RuntimeError("Hurler numbers could not be separated from the cloth")
    for expression, prop in ((mask, "OPACITY_MASK"), (colour, "BASE_COLOR"), (lift, "WORLD_POSITION_OFFSET")):
        if not graph.connect_material_property(expression, "", getattr(unreal.MaterialProperty, f"MP_{prop}")):
            raise RuntimeError(f"Hurler number cannot connect {prop}")
    graph.recompile_material(mat)
    return mat


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    kit_dir = Path(os.environ["ASHFIELD_KIT_DIR"])
    mesh, hurley = check_meshes(kit_dir)
    rig_dir = os.environ.get("ASHFIELD_RIG_OUTPUT")
    if rig_dir:
        check_proof(mesh, Path(rig_dir))
    if not unreal.SkeletalMeshEditorSubsystem.regenerate_lod(mesh, 4):
        raise RuntimeError("Could not generate Ashfield's three lower-detail skeletal LODs")
    surfaces = os.environ.get("ASHFIELD_HURLER_SURFACES")
    if surfaces:
        build_surfaces(hurley, Path(surfaces))
    if not EDIT.save_directory(DEST, only_if_is_dirty=False):
        raise RuntimeError("Could not save the authored hurler packages")
    unreal.log("Ashfield hurler kit import finished.")


main()
