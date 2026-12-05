"""Update T_Spectator_Palette and rebuild M_Spectator without Nanite WPO in /Game/Ashfield/Crowd."""

import os
import sys
from pathlib import Path
import unreal

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
import ImportCrowd as IC  # noqa: E402

ROOT = "/Game/Ashfield/Crowd"
EDIT = unreal.EditorAssetLibrary
MAT = unreal.MaterialEditingLibrary


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous([ROOT], True)

    pal_path = Path(os.environ["ASHFIELD_CROWD_PALETTE"]).resolve()
    pal = IC.import_file(pal_path, "Textures")
    pal.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
    pal.set_editor_property("srgb", True)
    pal.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
    pal.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
    pal.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
    pal.set_editor_property("filter", unreal.TextureFilter.TF_NEAREST)
    EDIT.save_loaded_asset(pal, only_if_is_dirty=False)

    tex = {"Palette": pal}
    for key in ("BC", "N", "M", "ORM"):
        asset = unreal.load_asset(f"{ROOT}/Textures/T_Spectator_{key}.T_Spectator_{key}")
        if not isinstance(asset, unreal.Texture2D):
            raise RuntimeError(f"Missing crowd texture T_Spectator_{key}")
        tex[key] = asset

    # Rebuild M_Spectator from scratch so no orphaned WPO custom node remains connected,
    # then reparent every MI_Spectator_* instance to the clean master material.
    mat_path = f"{ROOT}/Materials/M_Spectator"
    instances = []
    for asset_path in EDIT.list_assets(f"{ROOT}/Materials", recursive=False):
        inst = unreal.load_asset(asset_path)
        if isinstance(inst, unreal.MaterialInstanceConstant):
            instances.append(inst)
    if EDIT.does_asset_exist(mat_path):
        EDIT.delete_asset(mat_path)
    master = IC.build_master(tex)
    EDIT.save_loaded_asset(master, only_if_is_dirty=False)
    for inst in instances:
        MAT.set_material_instance_parent(inst, master)
        MAT.set_material_instance_texture_parameter_value(inst, "Palette", pal)
        MAT.update_material_instance(inst)
        EDIT.save_loaded_asset(inst, only_if_is_dirty=False)
    EDIT.save_directory(ROOT, only_if_is_dirty=False)
    unreal.log(f"Crowd palette rebalanced, Nanite WPO removed, {len(instances)} instances updated.")


if __name__ == "__main__":
    main()
