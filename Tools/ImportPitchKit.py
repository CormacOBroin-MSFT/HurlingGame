"""Import the PitchKit (meshes, textures, master materials and instances) into an Unreal project.

Run from a disposable project, never the live editor:

    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 -Script Tools\\ImportPitchKit.py `
        -Project Saved\\StagePitch\\StagePitch.uproject -Env "ASHFIELD_PITCHKIT=<repo>\\Saved\\PitchKit\\LATEST" `
        -Show 'LogPython|Error:'

``ASHFIELD_PITCHKIT`` defaults to ``Saved/PitchKit/LATEST`` of this repository. The import is idempotent
(``replace_existing``), deterministic, and finishes with ``save_directory``. Assets land in ``/Game/Ashfield/Pitch/``
(subfolders Turf, Goals, Sliotar, Environment, Furniture).
"""

import json
import os
import struct
import sys
from pathlib import Path

import unreal

HERE = Path(globals().get("__file__") or os.environ.get("ASHFIELD_TOOLS", "")).resolve().parent \
    if (globals().get("__file__") or os.environ.get("ASHFIELD_TOOLS")) else None
if HERE is None:
    HERE = Path(os.environ.get("ASHFIELD_REPO", ".")).resolve() / "Tools"
sys.path.insert(0, str(HERE))

import BuildPitchCommon as C  # noqa: E402
import BuildPitchMaterials as M  # noqa: E402

ROOT = "/Game/Ashfield/Pitch"
KIT = Path(os.environ.get("ASHFIELD_PITCHKIT") or (C.KIT / "LATEST"))
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary
MAT = unreal.MaterialEditingLibrary
TC = unreal.TextureCompressionSettings


def note(message):
    unreal.log(f"PITCHKIT: {message}")


# --- textures --------------------------------------------------------------------------------------------------
# name -> (subfolder, kind). kinds: color (sRGB BC7), normal (OpenGL, green flipped), masks (linear BC1),
# masks_rgba (linear BC7 with alpha), color_alpha (sRGB with alpha).
TEXTURES = {
    "T_PitchGrass_BC": ("Turf", "color"), "T_PitchGrass_N": ("Turf", "normal"), "T_PitchGrass_ORH": ("Turf", "masks"),
    "T_PitchSoil_BC": ("Turf", "color"), "T_PitchSoil_N": ("Turf", "normal"), "T_PitchSoil_ORH": ("Turf", "masks"),
    "T_PitchMacro_M": ("Turf", "masks_rgba"), "T_PitchVariation_M": ("Turf", "masks_rgba"),
    "T_PitchStencils_M": ("Turf", "masks"),
    "T_GoalPaint_BC": ("Goals", "color_alpha"), "T_GoalPaint_N": ("Goals", "normal"), "T_GoalPaint_ORM": ("Goals", "masks"),
    "T_GoalPad_BC": ("Goals", "color"), "T_GoalPad_N": ("Goals", "normal"), "T_GoalPad_ORM": ("Goals", "masks"),
    "T_NetGoal_BC": ("Goals", "color_alpha_coverage"), "T_NetGoal_N": ("Goals", "normal"),
    "T_NetBackstop_BC": ("Goals", "color_alpha_coverage"), "T_NetBackstop_N": ("Goals", "normal"),
    "T_Sliotar_BC": ("Sliotar", "color"), "T_Sliotar_N": ("Sliotar", "normal"), "T_Sliotar_ORM": ("Sliotar", "masks"),
    "T_Sliotar_Wear_M": ("Sliotar", "masks_rgba"),
}


def png_size(path):
    with open(path, "rb") as handle:
        header = handle.read(24)
    return struct.unpack(">II", header[16:24])


def import_texture(name, folder, kind):
    source = KIT / "Textures" / f"{name}.png"
    if not source.exists():
        note(f"skip texture {name}: not in kit")
        return None
    task = unreal.AssetImportTask()
    task.filename = str(source)
    task.destination_path = f"{ROOT}/{folder}"
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False
    ASSETS.import_asset_tasks([task])
    texture = EDIT.load_asset(f"{ROOT}/{folder}/{name}")
    if not texture:
        raise RuntimeError(f"Unable to import texture {name}")
    width, height = png_size(source)
    if (texture.blueprint_get_size_x(), texture.blueprint_get_size_y()) != (width, height):
        raise RuntimeError(f"{name} imported at {texture.blueprint_get_size_x()}x{texture.blueprint_get_size_y()}, "
                           f"expected {width}x{height}")
    texture.set_editor_property("max_texture_size", max(width, height))
    texture.set_editor_property("never_stream", False)
    texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP)
    if kind in ("color", "color_alpha", "color_alpha_coverage"):
        texture.set_editor_property("srgb", True)
        texture.set_editor_property("compression_settings", TC.TC_BC7)
        if kind == "color_alpha_coverage":
            # keep the cord coverage of masked netting constant down the mip chain
            try:
                thresholds = unreal.Vector4(x=0.0, y=0.0, z=0.0, w=0.3)
                texture.set_editor_property("do_scale_mips_for_alpha_coverage", True)
                texture.set_editor_property("alpha_coverage_thresholds", thresholds)
            except Exception as error:  # noqa: BLE001
                note(f"alpha coverage mips not settable on {name}: {error}")
    elif kind == "normal":
        texture.set_editor_property("srgb", False)
        texture.set_editor_property("compression_settings", TC.TC_NORMALMAP)
        texture.set_editor_property("flip_green_channel", True)
    elif kind == "masks":
        texture.set_editor_property("srgb", False)
        texture.set_editor_property("compression_settings", TC.TC_MASKS)
    elif kind == "masks_rgba":
        texture.set_editor_property("srgb", False)
        texture.set_editor_property("compression_settings", TC.TC_BC7)
    EDIT.save_loaded_asset(texture, only_if_is_dirty=False)
    note(f"texture {name}: {width}x{height} {kind}")
    return texture


# --- meshes ----------------------------------------------------------------------------------------------------
def import_static_mesh(name, folder, nanite=True):
    source = KIT / "Meshes" / f"{name}.fbx"
    if not source.exists():
        note(f"skip mesh {name}: not in kit")
        return None
    task = unreal.AssetImportTask()
    task.filename = str(source)
    task.destination_path = f"{ROOT}/{folder}"
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False
    ui = unreal.FbxImportUI()
    ui.automated_import_should_detect_type = False
    ui.mesh_type_to_import = unreal.FBXImportType.FBXIT_STATIC_MESH
    ui.import_as_skeletal = False
    ui.import_materials = False
    ui.import_textures = False
    options = ui.static_mesh_import_data
    options.auto_generate_collision = False
    options.generate_lightmap_u_vs = False
    options.combine_meshes = True
    task.options = ui
    ASSETS.import_asset_tasks([task])
    mesh = EDIT.load_asset(f"{ROOT}/{folder}/{name}")
    if not isinstance(mesh, unreal.StaticMesh):
        raise RuntimeError(f"{name} must import as a static mesh")
    if nanite:
        settings = mesh.get_editor_property("nanite_settings")
        settings.set_editor_property("enabled", True)
        mesh.set_editor_property("nanite_settings", settings)
    box = mesh.get_bounding_box()
    size = box.max - box.min
    note(f"mesh {name}: size ({size.x:.2f}, {size.y:.2f}, {size.z:.2f}) cm, min ({box.min.x:.1f}, {box.min.y:.1f}, "
         f"{box.min.z:.1f}), max ({box.max.x:.1f}, {box.max.y:.1f}, {box.max.z:.1f}), nanite={nanite}, "
         f"slots={[str(s.material_slot_name) for s in mesh.static_materials]}")
    return mesh


def assign_materials(mesh, mapping):
    """mapping: slot name -> material interface. Slots are the Blender material names."""
    if mesh is None:
        return
    for index, slot in enumerate(mesh.static_materials):
        name = str(slot.material_slot_name)
        if name in mapping and mapping[name] is not None:
            mesh.set_material(index, mapping[name])
    EDIT.save_loaded_asset(mesh, only_if_is_dirty=False)


# --- material graph helpers --------------------------------------------------------------------------------------
def make_material(name, folder):
    path = f"{ROOT}/{folder}"
    existing = EDIT.load_asset(f"{path}/{name}") if EDIT.does_asset_exist(f"{path}/{name}") else None
    asset = existing or ASSETS.create_asset(name, path, unreal.Material, unreal.MaterialFactoryNew())
    if not asset:
        raise RuntimeError(f"Unable to create {path}/{name}")
    MAT.delete_all_material_expressions(asset)
    return asset


def expr(material, kind, x, y, **settings):
    node = MAT.create_material_expression(material, kind, x, y)
    for key, value in settings.items():
        node.set_editor_property(key, value)
    return node


def connect(source, target, input_name="", output_name=""):
    if not MAT.connect_material_expressions(source, output_name, target, input_name):
        raise RuntimeError(f"Could not connect {source.get_name()}[{output_name}] -> {target.get_name()}[{input_name}]")


def custom_node(material, code, inputs, outputs, x, y, description="Custom"):
    node = expr(material, unreal.MaterialExpressionCustom, x, y)
    node.set_editor_property("code", code)
    node.set_editor_property("description", description)
    node.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    node.set_editor_property("inputs", [_custom_input(name) for name in inputs])
    node.set_editor_property("additional_outputs", [_custom_output(name, kind) for name, kind in outputs])
    return node


def _custom_input(name):
    item = unreal.CustomInput()
    item.set_editor_property("input_name", name)
    return item


def _custom_output(name, kind):
    item = unreal.CustomOutput()
    item.set_editor_property("output_name", name)
    item.set_editor_property("output_type", kind)
    return item


def scalar_param(material, name, value, group, x, y):
    return expr(material, unreal.MaterialExpressionScalarParameter, x, y, parameter_name=name, default_value=value,
                group=group)


def vector_param(material, name, value, group, x, y):
    return expr(material, unreal.MaterialExpressionVectorParameter, x, y, parameter_name=name, group=group,
                default_value=unreal.LinearColor(value[0], value[1], value[2], 1.0))


SAMPLER = unreal.MaterialSamplerType
SAMPLER_KINDS = {"color": SAMPLER.SAMPLERTYPE_COLOR, "normal": SAMPLER.SAMPLERTYPE_NORMAL,
                 "masks": SAMPLER.SAMPLERTYPE_MASKS, "linear_color": SAMPLER.SAMPLERTYPE_LINEAR_COLOR}


def texture_param(material, name, texture, kind, group, x, y):
    return expr(material, unreal.MaterialExpressionTextureObjectParameter, x, y, parameter_name=name,
                texture=texture, sampler_type=SAMPLER_KINDS[kind], group=group)


def finish_material(material, outputs):
    """outputs: list of (expression, output_name, MaterialProperty)."""
    for node, output_name, prop in outputs:
        if not MAT.connect_material_property(node, output_name, prop):
            raise RuntimeError(f"Could not connect material property {prop} from {output_name!r}")
    MAT.recompile_material(material)
    EDIT.save_loaded_asset(material, only_if_is_dirty=False)


def make_instance(name, parent, folder, scalars=None, vectors=None, textures=None):
    path = f"{ROOT}/{folder}"
    existing = EDIT.load_asset(f"{path}/{name}") if EDIT.does_asset_exist(f"{path}/{name}") else None
    instance = existing or ASSETS.create_asset(name, path, unreal.MaterialInstanceConstant,
                                                unreal.MaterialInstanceConstantFactoryNew())
    if not instance:
        raise RuntimeError(f"Unable to create instance {name}")
    MAT.set_material_instance_parent(instance, parent)
    for key, value in (scalars or {}).items():
        MAT.set_material_instance_scalar_parameter_value(instance, key, value)
    for key, value in (vectors or {}).items():
        MAT.set_material_instance_vector_parameter_value(instance, key, unreal.LinearColor(*value, 1.0))
    for key, value in (textures or {}).items():
        MAT.set_material_instance_texture_parameter_value(instance, key, value)
    MAT.update_material_instance(instance)
    EDIT.save_loaded_asset(instance, only_if_is_dirty=False)
    return instance


def build_from_spec(name, spec, textures):
    """Build a master material from M.SPECS: one Custom HLSL node fed by parameter nodes."""
    material = make_material(name, spec["folder"])
    for flag, value in spec.get("props", {}).items():
        try:
            material.set_editor_property(flag, value)
        except Exception as error:  # noqa: BLE001
            note(f"{name}: property {flag} not settable: {error}")
    if "blend" in spec:
        material.set_editor_property("blend_mode", getattr(unreal.BlendMode, spec["blend"]))
    if "shading" in spec:
        material.set_editor_property("shading_model", getattr(unreal.MaterialShadingModel, spec["shading"]))
    wired, y = [], 0
    shared = {}
    for item in spec["inputs"]:
        input_name, kind = item[0], item[1]
        if kind == "uv":
            node = shared.setdefault("uv", expr(material, unreal.MaterialExpressionTextureCoordinate, -1500, -300))
        elif kind == "ddx":
            node = expr(material, unreal.MaterialExpressionDDX, -1250, -400)
            connect(shared.setdefault("uv", expr(material, unreal.MaterialExpressionTextureCoordinate, -1500, -300)), node)
        elif kind == "ddy":
            node = expr(material, unreal.MaterialExpressionDDY, -1250, -250)
            connect(shared.setdefault("uv", expr(material, unreal.MaterialExpressionTextureCoordinate, -1500, -300)), node)
        elif kind == "camera":
            node = expr(material, unreal.MaterialExpressionCameraVectorWS, -1500, -120)
        elif kind == "worldpos":
            node = expr(material, unreal.MaterialExpressionWorldPosition, -1250, -100)
        elif kind == "objpos":
            node = expr(material, unreal.MaterialExpressionObjectPositionWS, -1250, 0)
        elif kind == "texture":
            _, _, parameter, asset, sampler = item
            node = texture_param(material, parameter, textures[asset], sampler, "Textures", -1500, y)
            y += 130
        elif kind == "scalar":
            node = scalar_param(material, input_name, item[2], item[3], -1200, y)
            y += 90
        elif kind == "vector":
            node = vector_param(material, input_name, item[2], item[3], -1200, y)
            y += 120
        else:
            raise RuntimeError(f"unknown input kind {kind}")
        wired.append((input_name, node))
    kinds = {"float1": unreal.CustomMaterialOutputType.CMOT_FLOAT1, "float3": unreal.CustomMaterialOutputType.CMOT_FLOAT3}
    outputs = [(n, kinds[t]) for n, _prop, t in spec["outputs"] if n]
    core = custom_node(material, spec["hlsl"], [n for n, _ in wired], outputs, -700, 0, name + "Core")
    for input_name, node in wired:
        connect(node, core, input_name)
    finish_material(material, [(core, n, getattr(unreal.MaterialProperty, prop)) for n, prop, _t in spec["outputs"]])
    note(f"material {name} compiled graph")
    return material


def build_masters(textures):
    masters = {}
    for name, spec in M.SPECS.items():
        masters[name] = build_from_spec(name, spec, textures)
    instances = {}
    for name, parent, folder, scalars, vectors, overrides in M.INSTANCES:
        tex = {key: textures[asset] for key, asset in overrides.items()}
        instances[name] = make_instance(name, masters[parent], folder, scalars, vectors, tex)
    return masters, instances


def import_goals_and_ball(textures):
    masters, instances = build_masters(textures)
    for mesh_name, (folder, nanite, slots) in M.MESH_SLOTS.items():
        mesh = import_static_mesh(mesh_name, folder, nanite=nanite)
        assign_materials(mesh, {slot: instances[slot] for slot in slots})
    check_scale()


def check_scale():
    """Scale checks after import for the uprights, ball-stop frame and sliotar."""
    def box(name, folder):
        mesh = EDIT.load_asset(f"{ROOT}/{folder}/{name}")
        if not mesh:
            return None
        bounds = mesh.get_bounding_box()
        return bounds.min, bounds.max
    posts = box("SM_GoalPosts", "Goals")
    if posts:
        lo, hi = posts
        height = hi.z
        if abs(height - C.POST_HEIGHT) > 0.5:
            raise RuntimeError(f"SM_GoalPosts is {height:.2f} cm tall; expected {C.POST_HEIGHT:g}")
        note(f"scale OK: SM_GoalPosts top at {height:.2f} cm, y extent {lo.y:.1f}..{hi.y:.1f}")
    ball = box("SM_Sliotar", "Sliotar")
    if ball:
        lo, hi = ball
        diameter = hi.z - lo.z
        if abs(diameter - 7.0) > 0.05:
            raise RuntimeError(f"SM_Sliotar polar diameter is {diameter:.3f} cm; expected 7.0")
        note(f"scale OK: SM_Sliotar polar diameter {diameter:.3f} cm, rib span {hi.x - lo.x:.3f} cm")
    stop = box("SM_BackstopFrame", "Goals")
    if stop:
        note(f"scale OK: SM_BackstopFrame height {stop[1].z:.1f} cm, y {stop[0].y:.0f}..{stop[1].y:.0f}")


# --- the pitch turf master material ------------------------------------------------------------------------------
def build_turf(stats, textures):
    material = make_material("M_PitchTurf", "Turf")
    for flag in ("used_with_nanite", "used_with_instanced_static_meshes"):
        try:
            material.set_editor_property(flag, True)
        except Exception as error:  # noqa: BLE001
            note(f"material flag {flag} not settable: {error}")
    uv = expr(material, unreal.MaterialExpressionTextureCoordinate, -1500, -300)
    dx = expr(material, unreal.MaterialExpressionDDX, -1250, -400)
    dy = expr(material, unreal.MaterialExpressionDDY, -1250, -250)
    connect(uv, dx)
    connect(uv, dy)
    camera = expr(material, unreal.MaterialExpressionCameraVectorWS, -1500, -120)
    wired = [("UV", uv), ("dUVdx", dx), ("dUVdy", dy), ("CamVec", camera)]
    y = 0
    for input_name, parameter, asset_name, kind in M.TURF_TEXTURES:
        node = texture_param(material, parameter, textures[asset_name], kind, "Textures", -1500, y)
        wired.append((input_name, node))
        y += 130
    for name, default, group in M.TURF_SCALARS:
        wired.append((name, scalar_param(material, name, default, group, -1200, y)))
        y += 90
    for name, default, group in M.TURF_VECTORS:
        wired.append((name, vector_param(material, name, default, group, -1200, y)))
        y += 120
    core = custom_node(material, M.turf_hlsl(stats), [name for name, _ in wired],
                       [("OutNormal", unreal.CustomMaterialOutputType.CMOT_FLOAT3),
                        ("OutRoughness", unreal.CustomMaterialOutputType.CMOT_FLOAT1),
                        ("OutAO", unreal.CustomMaterialOutputType.CMOT_FLOAT1)], -700, 0, "PitchTurfCore")
    for input_name, node in wired:
        connect(node, core, input_name)
    finish_material(material, [(core, "", unreal.MaterialProperty.MP_BASE_COLOR),
                               (core, "OutNormal", unreal.MaterialProperty.MP_NORMAL),
                               (core, "OutRoughness", unreal.MaterialProperty.MP_ROUGHNESS),
                               (core, "OutAO", unreal.MaterialProperty.MP_AMBIENT_OCCLUSION)])
    note("material M_PitchTurf compiled graph")
    return material


def import_all_textures():
    textures = {}
    for name, (folder, kind) in TEXTURES.items():
        texture = import_texture(name, folder, kind)
        if texture is not None:
            textures[name] = texture
    return textures


def import_turf(textures):
    stats = json.loads((KIT / "Data" / "texture_stats.json").read_text())
    turf = build_turf(stats, textures)
    match = make_instance("MI_PitchTurf_Match", turf, "Turf")
    make_instance("MI_PitchTurf_Diamond", turf, "Turf", scalars={"StripeMode": 2.0, "StripeWidth": 600.0})
    make_instance("MI_PitchTurf_Worn", turf, "Turf", scalars={"WearAmount": 1.5, "Dryness": 0.6, "StripeContrast": 0.3,
                                                              "PaintWear": 0.9, "Patchiness": 1.4})
    surface = import_static_mesh("SM_PitchSurface", "Turf", nanite=True)
    assign_materials(surface, {"M_PitchTurf": match})
    if surface is not None:
        box = surface.get_bounding_box()
        size = box.max - box.min
        expected = (C.SURFACE_SIZE[0], C.SURFACE_SIZE[1])
        if abs(size.x - expected[0]) > 0.5 or abs(size.y - expected[1]) > 0.5 or abs(size.z) > 0.3:
            raise RuntimeError(f"SM_PitchSurface is {size.x:.1f} x {size.y:.1f} x {size.z:.2f}, expected {expected}")


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    parts = os.environ.get("ASHFIELD_PITCH_PARTS", "all").split(",")
    note(f"kit {KIT}; parts {parts}")
    textures = import_all_textures()
    if "turf" in parts or "all" in parts:
        import_turf(textures)
    if "goals" in parts or "all" in parts:
        import_goals_and_ball(textures)
    EDIT.save_directory(ROOT, only_if_is_dirty=False)
    note("import finished")


main()
