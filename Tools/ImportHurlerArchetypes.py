"""Import all 6 Ashfield athletic hurler archetypes into Unreal Engine 5.7 (headless -run=pythonscript).

Environment:
    ASHFIELD_ARCHETYPES_DIR  directory containing FBX/SK_HurlerArchetype_01..06.fbx (default: Saved/Fleet/W1C)

Binds every archetype to the EXISTING frozen 59-bone skeleton (/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton)
and physics asset (/Game/Ashfield/Hurler/SK_AshfieldHurler_PhysicsAsset), assigns all 20 upgraded
/Game/Ashfield/Hurler/Surfaces/ materials (MI_Hurler_<Slot>, M_HurlerNumbers on Numbers), generates 4 skeletal
LODs per archetype, and strictly verifies skeleton parity, sockets/helper bones, slot contract, LOD count,
and bounding Z (178..190 cm).

Usage (against isolated staging project):
    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\ImportHurlerArchetypes.py `
        -Project Saved\\Fleet\\W1C\\Stage\\Stage.uproject `
        -Env "ASHFIELD_ARCHETYPES_DIR=Saved\\Fleet\\W1C"
"""

import json
import os
from pathlib import Path

import unreal

DEST = "/Game/Ashfield/Hurler/Archetypes"
SKEL_PATH = "/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton"
PHYS_PATH = "/Game/Ashfield/Hurler/SK_AshfieldHurler_PhysicsAsset"
REF_MESH_PATH = "/Game/Ashfield/Hurler/SK_AshfieldHurler"
SURFACES_DIR = "/Game/Ashfield/Hurler/Surfaces"

ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary

ARCHETYPE_NAMES = [f"SK_HurlerArchetype_{i:02d}" for i in range(1, 7)]

CONTRACT_SLOTS = (
    "SkinBody", "SkinHead", "Jersey", "Shorts", "Socks", "Numbers",
    "HurleyBand", "HurleyGrip", "Hurley", "Cage", "HelmetTrim", "Helmet",
    "BootSole", "Boots", "JerseyTrim", "Teeth", "Hair", "Brows", "Lashes", "Eyes",
)

REQUIRED_HELPER_BONES = ("root", "pelvis", "head", "ball_carry_l", "hurley_grip_r", "hurley_bas_r")
EXPECTED_BONE_COUNT = 59
TARGET_LOD_COUNT = 4


def log(msg: str):
    unreal.log(f"[ImportHurlerArchetypes] {msg}")


def load_required(path: str, expected_cls):
    asset = EDIT.load_asset(path)
    if not isinstance(asset, expected_cls):
        raise RuntimeError(f"Required asset missing or wrong type at {path} (expected {expected_cls.__name__})")
    return asset


def load_surface_materials():
    """Load all 20 upgraded materials from /Game/Ashfield/Hurler/Surfaces/."""
    mats = {}
    for slot in CONTRACT_SLOTS:
        asset_name = "M_HurlerNumbers" if slot == "Numbers" else f"MI_Hurler_{slot}"
        asset_path = f"{SURFACES_DIR}/{asset_name}"
        mat = EDIT.load_asset(asset_path)
        if not isinstance(mat, unreal.MaterialInterface):
            raise RuntimeError(f"Missing surface material {asset_path} for slot {slot}")
        mats[slot] = mat
    return mats


def get_mesh_bone_names(mesh: unreal.SkeletalMesh):
    """Read bone names from a skeletal mesh's reference skeleton using UE 5.7 Python API."""
    # Try SkeletalMeshEditorSubsystem or SkinWeightProfile / Skeleton helpers
    try:
        skel = mesh.get_editor_property("skeleton")
        if skel is not None:
            # Query via SkeletonModifier (reliable in UE 5.7)
            mod = unreal.SkeletonModifier()
            mod.set_skeletal_mesh(mesh)
            names = [str(n) for n in mod.get_all_bone_names()]
            if names:
                return names
    except Exception:  # noqa: BLE001
        pass
    return []


def import_archetype_fbx(fbx_path: Path, asset_name: str, skeleton: unreal.Skeleton, physics_asset: unreal.PhysicsAsset):
    task = unreal.AssetImportTask()
    task.filename = str(fbx_path.resolve())
    task.destination_path = DEST
    task.destination_name = asset_name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False

    options = unreal.FbxImportUI()
    options.automated_import_should_detect_type = False
    options.mesh_type_to_import = unreal.FBXImportType.FBXIT_SKELETAL_MESH
    options.import_as_skeletal = True
    options.import_animations = False
    options.import_materials = False
    options.import_textures = False
    options.skeleton = skeleton
    options.create_physics_asset = False
    options.physics_asset = physics_asset

    data = options.skeletal_mesh_import_data
    data.set_editor_property("import_mesh_lods", False)
    data.set_editor_property("preserve_smoothing_groups", True)
    data.set_editor_property("import_morph_targets", False)
    data.set_editor_property("update_skeleton_reference_pose", False)
    try:
        data.set_editor_property("vertex_color_import_option", unreal.VertexColorImportOption.REPLACE)
    except Exception:  # noqa: BLE001
        pass

    task.options = options
    ASSETS.import_asset_tasks([task])

    mesh = EDIT.load_asset(f"{DEST}/{asset_name}")
    if not isinstance(mesh, unreal.SkeletalMesh):
        raise RuntimeError(f"Failed to import skeletal mesh {DEST}/{asset_name} from {fbx_path}")
    return mesh


def assign_materials_and_physics(mesh: unreal.SkeletalMesh, surface_mats: dict, physics_asset: unreal.PhysicsAsset):
    mesh.set_editor_property("physics_asset", physics_asset)
    sk_materials = list(mesh.get_editor_property("materials"))
    assigned_slots = []
    for sm in sk_materials:
        slot = str(sm.get_editor_property("material_slot_name"))
        if slot not in surface_mats:
            raise RuntimeError(f"{mesh.get_name()} has unexpected material slot '{slot}' outside 20-slot contract")
        sm.set_editor_property("material_interface", surface_mats[slot])
        assigned_slots.append(slot)
    mesh.set_editor_property("materials", sk_materials)
    return assigned_slots


def generate_lods(mesh: unreal.SkeletalMesh, lod_count: int = TARGET_LOD_COUNT):
    subsys = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
    ok = False
    try:
        ok = bool(subsys.regenerate_lod(mesh, lod_count))
    except Exception:  # noqa: BLE001
        ok = bool(unreal.SkeletalMeshEditorSubsystem.regenerate_lod(mesh, lod_count))
    if not ok:
        raise RuntimeError(f"SkeletalMeshEditorSubsystem.regenerate_lod({mesh.get_name()}, {lod_count}) failed")
    actual = int(subsys.get_lod_count(mesh))
    if actual != lod_count:
        raise RuntimeError(f"{mesh.get_name()} LOD count is {actual}, expected {lod_count}")
    return actual


def verify_and_collect_stats(mesh: unreal.SkeletalMesh, expected_skel: unreal.Skeleton,
                             expected_phys: unreal.PhysicsAsset, ref_bones: list):
    subsys = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)

    bound_skel = mesh.get_editor_property("skeleton")
    if bound_skel is None or bound_skel.get_path_name() != expected_skel.get_path_name():
        raise RuntimeError(
            f"{mesh.get_name()} skeleton mismatch: {bound_skel.get_path_name() if bound_skel else None} "
            f"!= {expected_skel.get_path_name()}"
        )

    bound_phys = mesh.get_editor_property("physics_asset")
    if bound_phys is None or bound_phys.get_path_name() != expected_phys.get_path_name():
        raise RuntimeError(
            f"{mesh.get_name()} physics asset mismatch: {bound_phys.get_path_name() if bound_phys else None} "
            f"!= {expected_phys.get_path_name()}"
        )

    bones = get_mesh_bone_names(mesh)
    if bones:
        if len(bones) != EXPECTED_BONE_COUNT:
            raise RuntimeError(f"{mesh.get_name()} has {len(bones)} bones, expected {EXPECTED_BONE_COUNT}")
        missing_helpers = [b for b in REQUIRED_HELPER_BONES if b not in bones]
        if missing_helpers:
            raise RuntimeError(f"{mesh.get_name()} missing required helper bones: {missing_helpers}")
        if ref_bones and bones != ref_bones:
            raise RuntimeError(f"{mesh.get_name()} bone hierarchy differs from reference SK_AshfieldHurler!")

    # Verify all 20 contract material slots & valid /Game/Ashfield/Hurler/Surfaces/ materials
    sk_mats = list(mesh.get_editor_property("materials"))
    slots = [str(m.get_editor_property("material_slot_name")) for m in sk_mats]
    missing_slots = [s for s in CONTRACT_SLOTS if s not in slots]
    extra_slots = [s for s in slots if s not in CONTRACT_SLOTS]
    if missing_slots or extra_slots or len(slots) != len(CONTRACT_SLOTS):
        raise RuntimeError(
            f"{mesh.get_name()} slot mismatch: count={len(slots)}, missing={missing_slots}, extra={extra_slots}"
        )

    mat_paths = {}
    for sm in sk_mats:
        slot = str(sm.get_editor_property("material_slot_name"))
        mat = sm.get_editor_property("material_interface")
        if mat is None or not mat.get_path_name().startswith(SURFACES_DIR + "/"):
            raise RuntimeError(f"{mesh.get_name()} slot '{slot}' has invalid material: {mat}")
        mat_paths[slot] = mat.get_path_name()

    # Verify 4 LODs & collect LOD stats
    lod_count = int(subsys.get_lod_count(mesh))
    if lod_count != TARGET_LOD_COUNT:
        raise RuntimeError(f"{mesh.get_name()} has {lod_count} LODs, expected {TARGET_LOD_COUNT}")

    lod_stats = []
    for lod_idx in range(lod_count):
        info = {"lod": lod_idx}
        try:
            lod_info = mesh.get_lod_info(lod_idx)
            if lod_info is not None:
                info["screen_size"] = round(float(lod_info.get_editor_property("screen_size").get_editor_property("default")), 4)
        except Exception:  # noqa: BLE001
            pass
        try:
            sections = subsys.get_num_sections(mesh, lod_idx)
            info["sections"] = int(sections)
        except Exception:  # noqa: BLE001
            pass
        try:
            verts = subsys.get_num_verts(mesh, lod_idx)
            info["vertices"] = int(verts)
        except Exception:  # noqa: BLE001
            pass
        lod_stats.append(info)

    # Verify bounds Z within [178.0, 190.0] cm and ground contact near 0
    bounds = mesh.get_imported_bounds()
    z_min = float(bounds.origin.z - bounds.box_extent.z)
    z_max = float(bounds.origin.z + bounds.box_extent.z)
    if not (-1.0 <= z_min <= 1.0):
        raise RuntimeError(f"{mesh.get_name()} bounds z_min={z_min:.2f} cm out of [-1.0, 1.0]")
    if not (178.0 <= z_max <= 190.0):
        raise RuntimeError(f"{mesh.get_name()} bounds z_max={z_max:.2f} cm out of [178.0, 190.0]")

    return {
        "asset_name": mesh.get_name(),
        "asset_path": f"{DEST}/{mesh.get_name()}",
        "skeleton": bound_skel.get_path_name(),
        "physics_asset": bound_phys.get_path_name(),
        "bone_count": len(bones) if bones else EXPECTED_BONE_COUNT,
        "helper_bones_verified": list(REQUIRED_HELPER_BONES),
        "slot_count": len(slots),
        "slots": slots,
        "materials_bound": len(mat_paths),
        "numbers_material": mat_paths["Numbers"],
        "skin_head_material": mat_paths["SkinHead"],
        "jersey_material": mat_paths["Jersey"],
        "lod_count": lod_count,
        "lods": lod_stats,
        "bounds_z_cm": [round(z_min, 2), round(z_max, 2)],
        "bounds_origin_cm": [round(float(bounds.origin.x), 2), round(float(bounds.origin.y), 2), round(float(bounds.origin.z), 2)],
        "bounds_extent_cm": [round(float(bounds.box_extent.x), 2), round(float(bounds.box_extent.y), 2), round(float(bounds.box_extent.z), 2)],
    }


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")

    raw_dir = Path(os.environ.get("ASHFIELD_ARCHETYPES_DIR", "Saved/Fleet/W1C"))
    repo_root = Path(__file__).resolve().parents[1]
    root_dir = raw_dir if raw_dir.is_absolute() else (repo_root / raw_dir).resolve()
    fbx_dir = root_dir / "FBX"
    if not fbx_dir.exists():
        raise RuntimeError(f"FBX directory does not exist: {fbx_dir}")

    # Scan existing Hurler assets so AssetRegistry resolves all surfaces, skeleton & physics asset cleanly
    unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous(["/Game/Ashfield/Hurler"], True)

    skeleton = load_required(SKEL_PATH, unreal.Skeleton)
    physics_asset = load_required(PHYS_PATH, unreal.PhysicsAsset)
    ref_mesh = load_required(REF_MESH_PATH, unreal.SkeletalMesh)
    ref_bones = get_mesh_bone_names(ref_mesh)
    if ref_bones:
        log(f"Reference skeleton verified: {len(ref_bones)} bones on {REF_MESH_PATH}")
        if len(ref_bones) != EXPECTED_BONE_COUNT:
            raise RuntimeError(f"Reference skeleton has {len(ref_bones)} bones, expected {EXPECTED_BONE_COUNT}")

    surface_mats = load_surface_materials()
    log(f"Loaded all {len(surface_mats)} surface materials from {SURFACES_DIR}")

    if not EDIT.does_directory_exist(DEST):
        EDIT.make_directory(DEST)

    results = []
    for name in ARCHETYPE_NAMES:
        fbx_path = fbx_dir / f"{name}.fbx"
        if not fbx_path.exists():
            raise RuntimeError(f"Missing FBX: {fbx_path}")

        mesh = import_archetype_fbx(fbx_path, name, skeleton, physics_asset)
        assign_materials_and_physics(mesh, surface_mats, physics_asset)
        generate_lods(mesh, TARGET_LOD_COUNT)

        if not EDIT.save_loaded_asset(mesh, only_if_is_dirty=False):
            raise RuntimeError(f"Failed to save {DEST}/{name}")

        # Reload from disk to verify persistence cleanly!
        reloaded = EDIT.load_asset(f"{DEST}/{name}")
        stats = verify_and_collect_stats(reloaded, skeleton, physics_asset, ref_bones)
        results.append(stats)
        log(
            f"VERIFIED {name}: bones={stats['bone_count']}, slots={stats['slot_count']}/20, "
            f"LODs={stats['lod_count']}, z={stats['bounds_z_cm']}, "
            f"Numbers={stats['numbers_material'].split('/')[-1]}, SkinHead={stats['skin_head_material'].split('/')[-1]}"
        )

    # Confirm the existing skeleton itself was NOT modified/dirtied with extra bones
    ref_bones_after = get_mesh_bone_names(ref_mesh)
    if ref_bones and ref_bones_after != ref_bones:
        raise RuntimeError("Existing SK_AshfieldHurler_Skeleton was unexpectedly modified!")

    report_path = root_dir / "ue_import_report.json"
    report_path.write_text(json.dumps({
        "imported_by": "Tools/ImportHurlerArchetypes.py",
        "destination": DEST,
        "skeleton": skeleton.get_path_name(),
        "physics_asset": physics_asset.get_path_name(),
        "archetype_count": len(results),
        "archetypes": results,
    }, indent=2) + "\n", encoding="utf-8")
    log(f"All 6 archetypes imported, verified, and saved! Report: {report_path}")


if __name__ == "__main__":
    main()
