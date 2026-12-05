"""Update only the goal and ball-stop netting textures and material instances in /Game/Ashfield/Pitch/Goals."""

import os
from pathlib import Path
import unreal

ROOT = "/Game/Ashfield/Pitch/Goals"
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary
MAT = unreal.MaterialEditingLibrary


def import_net_tex(path, is_normal):
    name = path.stem
    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = ROOT
    task.destination_name = name
    task.automated = task.replace_existing = task.replace_existing_settings = True
    task.save = False
    ASSETS.import_asset_tasks([task])
    tex = EDIT.load_asset(f"{ROOT}/{name}")
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError(f"Failed to import {path}")
    tex.set_editor_property("max_texture_size", 2048)
    if is_normal:
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        tex.set_editor_property("flip_green_channel", True)
    else:
        tex.set_editor_property("srgb", True)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_BC7)
    EDIT.save_loaded_asset(tex, only_if_is_dirty=False)
    return tex


def update_instance(name, scalars, vectors, textures):
    inst = unreal.load_asset(f"{ROOT}/{name}.{name}") or EDIT.load_asset(f"{ROOT}/{name}")
    if not isinstance(inst, unreal.MaterialInstanceConstant):
        raise RuntimeError(f"Missing material instance {ROOT}/{name}")
    for k, v in scalars.items():
        MAT.set_material_instance_scalar_parameter_value(inst, k, float(v))
    for k, v in vectors.items():
        MAT.set_material_instance_vector_parameter_value(inst, k, unreal.LinearColor(*v, 1.0))
    for k, v in textures.items():
        MAT.set_material_instance_texture_parameter_value(inst, k, v)
    MAT.update_material_instance(inst)
    EDIT.save_loaded_asset(inst, only_if_is_dirty=False)
    unreal.log(f"Updated {name}")


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous([ROOT], True)
    tex_dir = Path(os.environ["ASHFIELD_NET_DIR"]).resolve()
    goal_bc = import_net_tex(tex_dir / "T_NetGoal_BC.png", False)
    goal_n = import_net_tex(tex_dir / "T_NetGoal_N.png", True)
    stop_bc = import_net_tex(tex_dir / "T_NetBackstop_BC.png", False)
    stop_n = import_net_tex(tex_dir / "T_NetBackstop_N.png", True)
    update_instance("MI_NetGoal_White", {"NetTiling": 1.0, "OpacityScale": 0.95}, {"NetTint": (0.96, 0.96, 0.93)},
                    {"NetBC": goal_bc, "NetN": goal_n})
    update_instance("MI_NetBackstop_Green", {"NetTiling": 1.0, "OpacityScale": 0.54, "Translucency": 0.70},
                    {"NetTint": (0.85, 0.88, 0.86)}, {"NetBC": stop_bc, "NetN": stop_n})
    EDIT.save_directory(ROOT, only_if_is_dirty=False)
    unreal.log("Ashfield nets updated.")


if __name__ == "__main__":
    main()
