"""Import the authored spectator atlas and catalogue into a disposable Unreal project."""

import json
import os
from pathlib import Path

import unreal


ROOT = "/Game/Ashfield/Crowd"
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary
MAT = unreal.MaterialEditingLibrary
S = unreal.MaterialSamplerType
TC = unreal.TextureCompressionSettings

PALETTE = """
float r = Seed;
float4 seeds = frac(sin(r * float4(12.99, 20.29, 27.59, 34.89) + float4(78.23, 156.47, 234.70, 312.93)) * 43758.55);
float county = step(1 - CountyShare, frac(r * 5.61));
float3 top = Palette.SampleLevel(PaletteSampler, float2(seeds.x, (2.5 + 2 * county) / 16), 0).rgb;
float3 accent = Palette.SampleLevel(PaletteSampler, float2(seeds.x, (3.5 + 2 * county) / 16), 0).rgb;
float3 skin = Palette.SampleLevel(PaletteSampler, float2(lerp(SkinRange.x, SkinRange.y, seeds.y), .5 / 16), 0).rgb;
float3 hair = Palette.SampleLevel(PaletteSampler, float2(lerp(HairRange.x, HairRange.y, seeds.z), 1.5 / 16), 0).rgb;
float3 trousers = Palette.SampleLevel(PaletteSampler, float2(seeds.w, 6.5 / 16), 0).rgb;
float remaining = saturate(1 - TopMask - dot(Masks, float4(1,1,1,1)));
return Colour * (remaining + (TopMask * top + Masks.r * accent + Masks.b * hair + Masks.a * trousers) / .55
                 + Masks.g * skin / float3(.5428,.2747,.1878));
"""

MOVEMENT = """
float cycle = 6.28318 * Phase + Seconds * (2.0 + 1.8 * Phase);
float cheer = saturate(Excitement);
return float3(sin(cycle) * Weights.g * (1.0 + 3.5 * cheer),
              cos(.8 * cycle) * Weights.b * (0.7 + 1.5 * cheer),
              sin(1.3 * cycle) * Weights.b * (0.6 + 4.0 * cheer));
"""


def build_asset(cls, factory, name):
    dest = f"{ROOT}/Materials"
    path = f"{dest}/{name}"
    asset = EDIT.load_asset(path) if EDIT.does_asset_exist(path) else ASSETS.create_asset(name, dest, cls, factory())
    if not isinstance(asset, cls):
        raise RuntimeError(f"Could not create {path}")
    return asset


def import_file(path, subdir, options=None):
    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = f"{ROOT}/{subdir}"
    task.destination_name = path.stem
    task.automated = True
    task.replace_existing = True
    if options:
        task.options = options
    ASSETS.import_asset_tasks([task])
    asset = EDIT.load_asset(f"{ROOT}/{subdir}/{path.stem}")
    if not asset:
        raise RuntimeError(f"Crowd asset failed to import: {path}")
    return asset


def textures(root):
    result = {}
    for key, compression in (("BC", TC.TC_DEFAULT), ("N", TC.TC_NORMALMAP), ("M", TC.TC_MASKS),
                             ("ORM", TC.TC_MASKS), ("Palette", TC.TC_DEFAULT)):
        tex = import_file(root / f"T_Spectator_{key}.png", "Textures")
        expected = (128, 16) if key == "Palette" else (4096, 4096)
        if (tex.blueprint_get_size_x(), tex.blueprint_get_size_y()) != expected:
            raise RuntimeError(f"{tex.get_name()} must be {expected}")
        tex.set_editor_property("compression_settings", compression)
        tex.set_editor_property("srgb", key in ("BC", "Palette"))
        tex.set_editor_property("flip_green_channel", key == "N")
        tex.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
        tex.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
        if key == "Palette":
            tex.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
            tex.set_editor_property("filter", unreal.TextureFilter.TF_NEAREST)
        result[key] = tex
    return result


def build_master(tex):
    material = build_asset(unreal.Material, unreal.MaterialFactoryNew, "M_Spectator")
    for flag in ("used_with_nanite", "used_with_instanced_static_meshes"):
        material.set_editor_property(flag, True)
    MAT.delete_all_material_expressions(material)

    def node(kind, x, y, **settings):
        expression = MAT.create_material_expression(material, kind, x, y)
        for key, value in settings.items():
            expression.set_editor_property(key, value)
        return expression

    def wire(source, target, param):
        expression, pin = source if isinstance(source, tuple) else (source, "")
        if not MAT.connect_material_expressions(expression, pin, target, param):
            raise RuntimeError(f"Crowd shader connection failed: {param}")

    def custom(code, inputs, y):
        expr = node(unreal.MaterialExpressionCustom, 0, y, code=code, output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3)
        custom_inputs = []
        for name in inputs:
            item = unreal.CustomInput()
            item.set_editor_property("input_name", name)
            custom_inputs.append(item)
        expr.set_editor_property("inputs", custom_inputs)
        for key, value in inputs.items():
            wire(value, expr, key)
        return expr

    def texture(key, sampler, y):
        return node(unreal.MaterialExpressionTextureSampleParameter2D, -900, y, parameter_name=key,
                    texture=tex[key], sampler_type=sampler)

    def scalar(name, value, y):
        return node(unreal.MaterialExpressionScalarParameter, -530, y, parameter_name=name, default_value=value)

    bc = texture("BC", S.SAMPLERTYPE_COLOR, 0)
    masks = texture("M", S.SAMPLERTYPE_MASKS, 250)
    orm = texture("ORM", S.SAMPLERTYPE_MASKS, 500)
    normal = texture("N", S.SAMPLERTYPE_NORMAL, 740)
    palette = node(unreal.MaterialExpressionTextureObjectParameter, -860, 985, parameter_name="Palette",
                   texture=tex["Palette"], sampler_type=S.SAMPLERTYPE_COLOR)
    seed = node(unreal.MaterialExpressionPerInstanceRandom, -570, 0)
    clock = node(unreal.MaterialExpressionTime, -550, 940)
    vc = node(unreal.MaterialExpressionVertexColor, -550, 820)
    zones = {}
    for index, name in enumerate(("SkinRange", "HairRange")):
        zones[name] = (node(unreal.MaterialExpressionVectorParameter, -530, 380 + index * 190,
                            parameter_name=name, default_value=unreal.LinearColor(0, 1, 0, 0)), "RGB")
    color = custom(PALETTE, dict(Colour=(bc, "RGB"), TopMask=(bc, "A"), Masks=(masks, "RGBA"), Palette=palette,
                                 Seed=seed, CountyShare=scalar("CountyShare", .15, 195), **zones), -160)
    movement = custom(MOVEMENT, dict(Weights=vc, Phase=seed, Seconds=clock,
                                     Excitement=scalar("Excitement", 0.0, 1090)), 780)
    occlusion = node(unreal.MaterialExpressionMultiply, 10, 620)
    wire((orm, "R"), occlusion, "A")
    wire((vc, "R"), occlusion, "B")
    for expression, pin, prop in ((color, "", "BASE_COLOR"), (movement, "", "WORLD_POSITION_OFFSET"),
                                  (normal, "RGB", "NORMAL"), (occlusion, "", "AMBIENT_OCCLUSION"),
                                  (orm, "G", "ROUGHNESS"), (orm, "B", "METALLIC")):
        if not MAT.connect_material_property(expression, pin, getattr(unreal.MaterialProperty, f"MP_{prop}")):
            raise RuntimeError(f"Crowd shader property failed: {prop}")
    MAT.recompile_material(material)
    return material


def import_meshes(staging, catalogue, material):
    options = unreal.FbxImportUI()
    options.automated_import_should_detect_type = False
    options.import_materials = False
    options.import_textures = False
    options.mesh_type_to_import = unreal.FBXImportType.FBXIT_STATIC_MESH
    options.static_mesh_import_data.set_editor_property("build_nanite", True)
    options.static_mesh_import_data.set_editor_property("auto_generate_collision", False)
    options.static_mesh_import_data.set_editor_property("vertex_color_import_option", unreal.VertexColorImportOption.REPLACE)
    options.static_mesh_import_data.set_editor_property("generate_lightmap_u_vs", False)
    for entry in catalogue["meshes"]:
        instance = build_asset(unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew, entry["material_instance"])
        MAT.set_material_instance_parent(instance, material)
        MAT.set_material_instance_scalar_parameter_value(instance, "CountyShare", entry["county_share"])
        for param, key in (("SkinRange", "skin_range"), ("HairRange", "hair_range")):
            lo, hi = entry[key]
            MAT.set_material_instance_vector_parameter_value(instance, param, unreal.LinearColor(lo, hi, 0))
        MAT.update_material_instance(instance)
        mesh = import_file(staging / "Meshes" / f'{entry["name"]}.fbx', "Meshes", options)
        if not mesh.get_editor_property("nanite_settings").get_editor_property("enabled"):
            raise RuntimeError(f"Missing Nanite data on {entry['name']}")
        mesh.set_material(0, instance)


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    root = Path(os.environ["ASHFIELD_CROWD_BUILD"]).resolve()
    staging = root / "spectators"
    catalog = json.loads((staging / "crowd_palette.json").read_text())
    material = build_master(textures(root / "textures"))
    import_meshes(staging, catalog, material)
    if not EDIT.save_directory(ROOT, only_if_is_dirty=False):
        raise RuntimeError("Could not save spectator packages")
    unreal.log(f"Ashfield crowd ready: {len(catalog['meshes'])} Nanite spectators")


main()
