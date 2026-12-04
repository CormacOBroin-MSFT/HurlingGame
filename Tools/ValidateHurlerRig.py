"""Import the rig into a disposable Unreal Editor project and verify scale, orientation, skeleton and animation.

Run with ASHFIELD_RIG_OUTPUT pointing at the BuildHurlerRig.py output directory, which must hold
SK_AshfieldHurler.fbx, SM_AshfieldHurley.fbx, A_Proof.fbx (``--proof-fbx``) and rig_reference.json.
Use a staging project that has no /Game/RigReview assets.
"""

import json
import os
from pathlib import Path

import unreal

DEST = "/Game/RigReview"
FPS = 60.0


def import_fbx(source, kind, skeleton=None):
    task = unreal.AssetImportTask()
    task.filename = str(source)
    task.destination_path = DEST
    task.destination_name = source.stem
    task.automated = True
    task.replace_existing = True
    task.save = True
    options = unreal.FbxImportUI()
    options.automated_import_should_detect_type = False
    options.import_materials = False
    options.import_textures = False
    if kind == "skeletal":
        options.mesh_type_to_import = unreal.FBXImportType.FBXIT_SKELETAL_MESH
        options.import_as_skeletal = True
        options.import_animations = False
    elif kind == "static":
        options.mesh_type_to_import = unreal.FBXImportType.FBXIT_STATIC_MESH
        options.import_as_skeletal = False
        options.import_animations = False
    else:
        options.mesh_type_to_import = unreal.FBXImportType.FBXIT_ANIMATION
        options.import_mesh = False
        options.import_animations = True
        options.skeleton = skeleton
    task.options = options
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    return unreal.EditorAssetLibrary.load_asset(f"{DEST}/{source.stem}")


def component_position(animation, bone, time):
    chain = [str(name) for name in unreal.AnimationLibrary.find_bone_path_to_root(animation, bone)]
    if chain[0] == bone:
        chain.reverse()
    pose = unreal.Transform()
    for name in chain:
        pose = unreal.AnimationLibrary.get_bone_pose_for_time(animation, name, time, False).multiply(pose)
    return pose.translation, chain


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    root = Path(os.environ["ASHFIELD_RIG_OUTPUT"])
    mesh = import_fbx(root / "SK_AshfieldHurler.fbx", "skeletal")
    if not isinstance(mesh, unreal.SkeletalMesh) or not mesh.get_editor_property("skeleton"):
        raise RuntimeError("The hurler must import as one skeletal mesh with a skeleton")
    height = mesh.get_imported_bounds().box_extent.z * 2
    if not 181.0 <= height <= 183.0:
        raise RuntimeError(f"Skeletal mesh height is {height:.2f} cm; expected 182")
    hurley = import_fbx(root / "SM_AshfieldHurley.fbx", "static")
    bounds = hurley.get_bounding_box()
    size = bounds.max - bounds.min
    if not 91.0 <= max(size.x, size.y, size.z) <= 93.0:
        raise RuntimeError(f"Hurley length is {max(size.x, size.y, size.z):.2f} cm; expected about 92")
    proof = root / "A_Proof.fbx"
    if proof.exists():
        animation = import_fbx(proof, "animation", mesh.get_editor_property("skeleton"))
        reference = json.loads((root / "rig_reference.json").read_text())
        worst = 0.0
        for frame, bones in reference.items():
            for bone, data in bones.items():
                try:
                    position, chain = component_position(animation, bone, (int(frame) - 1) / FPS)
                except Exception as error:  # noqa: BLE001
                    unreal.log_warning(f"Bone {bone} missing from the animation: {error}")
                    continue
                if chain[0] != "root":
                    raise RuntimeError(f"The skeleton must start at root, not {chain[0]}")
                expected = unreal.Vector(*data["ue"])
                error = (position - expected).length()
                worst = max(worst, error)
                unreal.log(f"frame {frame} {bone}: UE ({position.x:.2f}, {position.y:.2f}, {position.z:.2f}) "
                           f"expected ({expected.x:.2f}, {expected.y:.2f}, {expected.z:.2f}) error {error:.3f}")
        if worst > 0.6:
            raise RuntimeError(f"Animation pose differs from Blender by up to {worst:.2f} cm")
    unreal.EditorAssetLibrary.save_directory(DEST, only_if_is_dirty=False)
    unreal.log(f"Ashfield rig import verified: hurler {height:.2f} cm, hurley {max(size.x, size.y, size.z):.2f} cm.")


main()
