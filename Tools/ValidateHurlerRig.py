"""Import the rig proof into a disposable Unreal Editor project."""

import os
from pathlib import Path

import unreal


def import_fbx(source, skeletal):
    task = unreal.AssetImportTask()
    task.filename = str(source)
    task.destination_path = "/Game/RigReview"
    task.destination_name = source.stem
    task.automated = True
    task.replace_existing = False
    task.save = True
    settings = unreal.FbxImportUI()
    settings.automated_import_should_detect_type = False
    settings.mesh_type_to_import = (unreal.FBXImportType.FBXIT_SKELETAL_MESH if skeletal
                                    else unreal.FBXImportType.FBXIT_STATIC_MESH)
    settings.import_as_skeletal = skeletal
    settings.import_animations = False
    settings.import_materials = False
    settings.import_textures = False
    task.options = settings
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    return unreal.EditorAssetLibrary.load_asset(f"/Game/RigReview/{source.stem}")


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    root = Path(os.environ["ASHFIELD_RIG_OUTPUT"])
    player = import_fbx(root / "SK_AshfieldHurler.fbx", True)
    if not isinstance(player, unreal.SkeletalMesh) or not player.get_editor_property("skeleton"):
        raise RuntimeError("The hurler must import as one skeletal mesh with a skeleton")
    height = player.get_imported_bounds().box_extent.z * 2
    if not 181.0 <= height <= 183.0:
        raise RuntimeError(f"Skeletal mesh height is {height:.2f} cm; expected 182")
    hurley = import_fbx(root / "SM_AshfieldHurley.fbx", False)
    if not isinstance(hurley, unreal.StaticMesh):
        raise RuntimeError("The hurley must import as a static mesh")
    bounds = hurley.get_bounding_box()
    size = bounds.max - bounds.min
    length = max(size.x, size.y, size.z)
    if not 91.0 <= length <= 93.0:
        raise RuntimeError(f"Hurley length is {length:.2f} cm; expected about 92")
    unreal.log(f"Ashfield rig import verified: hurler {height:.2f} cm, hurley {length:.2f} cm.")


main()
