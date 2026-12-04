"""Import the baked presentation into an Unreal project via -run=pythonscript."""

import os
from pathlib import Path

import unreal


ROOT = "/Game/Ashfield"
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary
MAT = unreal.MaterialEditingLibrary


def import_asset(source, name, folder, kind=None):
    task = unreal.AssetImportTask()
    task.filename = str(source)
    task.destination_path = f"{ROOT}/{folder}"
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.save = True
    if kind == "mesh":
        ui = unreal.FbxImportUI()
        ui.automated_import_should_detect_type = False
        ui.mesh_type_to_import = unreal.FBXImportType.FBXIT_STATIC_MESH
        ui.import_as_skeletal = False
        ui.import_materials = False
        ui.import_textures = False
        options = ui.static_mesh_import_data
        options.auto_generate_collision = False
        options.generate_lightmap_u_vs = False
        task.options = ui
    ASSETS.import_asset_tasks([task])
    asset = EDIT.load_asset(f"{ROOT}/{folder}/{name}")
    if not asset:
        raise RuntimeError(f"Unable to import {name} as {kind or source.suffix}")
    unreal.log(f"Ashfield asset: {asset.get_path_name()}")
    return asset


def make_material(name, folder="Materials", create_only=False):
    path = f"{ROOT}/{folder}"
    existing = EDIT.load_asset(f"{path}/{name}") if EDIT.does_asset_exist(f"{path}/{name}") else None
    if existing and create_only:
        raise RuntimeError(f"Bake {name} in a staging project without the generated material package")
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


def connect(source, target, input_name=""):
    if not MAT.connect_material_expressions(source, "", target, input_name):
        raise RuntimeError(f"Could not connect material input {input_name}")


def finish(material, channels):
    for node, prop in channels:
        if not MAT.connect_material_property(node, "", prop):
            raise RuntimeError(f"Could not connect material property {prop}")
    MAT.recompile_material(material)
    EDIT.save_loaded_asset(material, only_if_is_dirty=False)


def color(material, x, y):
    return expr(material, unreal.MaterialExpressionVectorParameter, x, y,
                parameter_name="Color", default_value=unreal.LinearColor(1, 1, 1, 1))


def scalar(material, parameter, value, x, y):
    return expr(material, unreal.MaterialExpressionScalarParameter, x, y,
                parameter_name=parameter, default_value=value)


def make_kit():
    material = make_material("M_Kit")
    material.set_editor_property("used_with_instanced_static_meshes", True)
    finish(material, [
        (color(material, -290, 0), unreal.MaterialProperty.MP_BASE_COLOR),
        (scalar(material, "Roughness", .71, -290, 140), unreal.MaterialProperty.MP_ROUGHNESS),
        (scalar(material, "Metallic", 0.0, -290, 280), unreal.MaterialProperty.MP_METALLIC),
    ])


def make_turf(grass=None, high_res=False):
    textures = {}
    source_resolution = "4K" if high_res else "1K"
    for name, file_name in (("T_TurfColor", "Color"), ("T_TurfNormal", "NormalDX"), ("T_TurfRoughness", "Roughness")):
        destination = f"{name}_4K" if high_res else name
        tex = (import_asset(grass / f"Grass001_{source_resolution}-JPG_{file_name}.jpg", destination, "Turf")
               if grass else EDIT.load_asset(f"{ROOT}/Turf/{name}"))
        if not tex:
            raise RuntimeError(f"Missing turf texture {name}")
        if high_res and (tex.blueprint_get_size_x(), tex.blueprint_get_size_y()) != (4096, 4096):
            raise RuntimeError(f"{destination} is not native 4096 x 4096")
        if grass and file_name != "Color":
            tex.srgb = False
            tex.compression_settings = (unreal.TextureCompressionSettings.TC_NORMALMAP if file_name == "NormalDX"
                                        else unreal.TextureCompressionSettings.TC_MASKS)
            EDIT.save_loaded_asset(tex, only_if_is_dirty=False)
        textures[name] = tex

    material = make_material("M_MatchTurf4K" if high_res else "M_MatchTurf", create_only=True)
    material.set_editor_property("used_with_instanced_static_meshes", True)
    position = expr(material, unreal.MaterialExpressionWorldPosition, -950, 30)
    xy = expr(material, unreal.MaterialExpressionComponentMask, -760, 30, r=True, g=True, b=False, a=False)
    scale = expr(material, unreal.MaterialExpressionMultiply, -590, 30, const_b=1.0 / 140.0)
    connect(position, xy)
    connect(xy, scale)
    samples = []
    for i, (name, sample_type) in enumerate((
        ("T_TurfColor", unreal.MaterialSamplerType.SAMPLERTYPE_COLOR),
        ("T_TurfNormal", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL),
        ("T_TurfRoughness", unreal.MaterialSamplerType.SAMPLERTYPE_MASKS),
    )):
        sample = expr(material, unreal.MaterialExpressionTextureSample, -385, i * 230,
                      texture=textures[name], sampler_type=sample_type)
        connect(scale, sample)
        samples.append(sample)
    tint = color(material, -360, -148)
    albedo = expr(material, unreal.MaterialExpressionMultiply, -100, 0)
    rough = expr(material, unreal.MaterialExpressionComponentMask, -100, 410, r=True, g=False, b=False, a=False)
    connect(samples[0], albedo)
    connect(tint, albedo, "B")
    connect(samples[2], rough)
    macro_uv = expr(material, unreal.MaterialExpressionMultiply, -590, -370, const_b=1.0 / 1320.0)
    macro_sample = expr(material, unreal.MaterialExpressionTextureSample, -380, -410,
                        texture=textures["T_TurfColor"], sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
    macro_tone = expr(material, unreal.MaterialExpressionMultiply, -120, -400, const_b=.58)
    macro_base = expr(material, unreal.MaterialExpressionAdd, 70, -400, const_b=.90)
    varied = expr(material, unreal.MaterialExpressionMultiply, 280, 0)
    connect(xy, macro_uv)
    connect(macro_uv, macro_sample)
    connect(macro_sample, macro_tone)
    connect(macro_tone, macro_base)
    connect(albedo, varied)
    connect(macro_base, varied, "B")
    finish(material, [(varied, unreal.MaterialProperty.MP_BASE_COLOR),
                      (samples[1], unreal.MaterialProperty.MP_NORMAL),
                      (rough, unreal.MaterialProperty.MP_ROUGHNESS)])


def make_local_face(source):
    texture = import_asset(source, "T_Portrait", "LocalLikeness")
    import_asset(source.with_name("SM_LocalHead.fbx"), "SM_LocalHead", "LocalLikeness", "mesh")
    pores = import_asset(source.with_name("T_PortraitNormal.png"), "T_PortraitNormal", "LocalLikeness")
    pores.srgb = False
    pores.compression_settings = unreal.TextureCompressionSettings.TC_NORMALMAP
    pores.flip_green_channel = True
    EDIT.save_loaded_asset(pores, only_if_is_dirty=False)
    material = make_material("M_LocalFace", "LocalLikeness")
    albedo = expr(material, unreal.MaterialExpressionTextureSample, -320, 0, texture=texture)
    detail = expr(material, unreal.MaterialExpressionTextureSample, -320, 440,
                  texture=pores, sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    finish(material, [(albedo, unreal.MaterialProperty.MP_BASE_COLOR),
                      (scalar(material, "Roughness", .65, -320, 260), unreal.MaterialProperty.MP_ROUGHNESS),
                      (detail, unreal.MaterialProperty.MP_NORMAL)])


def enable_crowd_nanite():
    source = f"{ROOT}/Meshes/SM_Spectator"
    destination = f"{ROOT}/Meshes/SM_MatchSpectator"
    crowd = (EDIT.load_asset(destination) if EDIT.does_asset_exist(destination)
             else EDIT.duplicate_asset(source, destination))
    if not isinstance(crowd, unreal.StaticMesh):
        raise RuntimeError("Missing spectator static mesh")
    settings = crowd.get_editor_property("nanite_settings")
    settings.set_editor_property("enabled", True)
    crowd.set_editor_property("nanite_settings", settings)
    if not EDIT.save_loaded_asset(crowd, only_if_is_dirty=False):
        raise RuntimeError("Could not save spectator Nanite data")


def main():
    turf_4k = os.environ.get("ASHFIELD_TURF_4K")
    if turf_4k:
        unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
        make_turf(Path(turf_4k), high_res=True)
        unreal.log("Ashfield native 4K turf bake finished.")
        return
    if os.environ.get("ASHFIELD_REFRESH_GRAPHICS") == "1":
        if not EDIT.does_asset_exist(f"{ROOT}/Materials/M_MatchTurf"):
            make_turf()
        enable_crowd_nanite()
        unreal.log("Ashfield graphics refresh finished.")
        return
    baked = Path(os.environ["ASHFIELD_BAKE"])
    grass = Path(os.environ["ASHFIELD_TURF"])
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    for name in ("SM_Jersey", "SM_Shorts", "SM_Sleeve", "SM_Limb", "SM_Sock", "SM_Boot",
                 "SM_Helmet", "SM_Grille", "SM_Blade", "SM_Head", "SM_Spectator"):
        asset = import_asset(baked / f"{name}.fbx", name, "Meshes", "mesh")
        if not isinstance(asset, unreal.StaticMesh):
            raise RuntimeError(f"{name} must be a static mesh")
    for name in ("SW_Hurley", "SW_Bounce", "SW_Post", "SW_GrassStep", "SW_CrowdBed", "SW_ScoreCrowd"):
        wave_asset = import_asset(baked / f"{name}.wav", name, "Audio")
        if not isinstance(wave_asset, unreal.SoundWave):
            raise RuntimeError(f"{name} must be a sound wave")
        wave_asset.set_sound_asset_compression_type(unreal.SoundAssetCompressionType.PCM)
        if name == "SW_CrowdBed":
            wave_asset.set_editor_property("looping", True)
        EDIT.save_loaded_asset(wave_asset, only_if_is_dirty=False)
    make_kit()
    make_turf(grass)
    enable_crowd_nanite()
    private = os.environ.get("ASHFIELD_PRIVATE_FACE")
    if private:
        make_local_face(Path(private))
    unreal.log("Ashfield presentation import finished.")


main()
