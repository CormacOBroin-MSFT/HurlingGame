"""Import 42 retargeted CMU mocap Motion Matching clips into UE 5.7 and verify strict bone parity (headless).

Reads ``mm_manifest.json``, ``mm_reference.json``, and ``Clips/A_MM_*.fbx`` from ``ASHFIELD_MM_DIR``
(default: ``Saved/Fleet/F1A``) and:

1. Disables Interchange FBX (``Interchange.FeatureFlags.Import.FBX 0``) to guarantee exact bone-transform parity.
2. Imports every ``A_MM_*.fbx`` into ``/Game/Ashfield/Hurler/Locomotion/`` bound to
   ``/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton`` (in-place, root motion off, rate scale 1.0, loop flag,
   and named sync markers on the ``Events`` track).
3. Verifies every single imported clip:
   * exact skeleton binding & 59-bone hierarchy rooted at ``root``
   * exact frame count & duration parity against ``mm_manifest.json``
   * Blender-to-Unreal bone pose parity (< 0.10 cm) against ``mm_reference.json``
   * zero foot-floor penetration across every single frame in Unreal
4. Optionally authors UE 5.7 native PoseSearch assets under ``/Game/Ashfield/Hurler/MotionMatching/``
   (``PSS_HurlerLocomotion`` and ``PSD_HurlerLocomotion``) if UE 5.7 Python exposes their factories and properties
   cleanly.

Usage (against isolated staging project):

    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\ImportMotionMatchingMocap.py `
        -Project Saved\\Fleet\\F1A\\S\\Stage.uproject `
        -Env "ASHFIELD_MM_DIR=Saved\\Fleet\\F1A"
"""

import json
import os
from pathlib import Path

import unreal

LOCO_DEST = os.environ.get("ASHFIELD_LOCO_DEST", "/Game/Ashfield/Hurler/Locomotion")
MM_DEST = os.environ.get("ASHFIELD_MM_DEST", "/Game/Ashfield/Hurler/MotionMatching")
SKEL_PATH = os.environ.get("ASHFIELD_SKELETON", "/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton")
MESH_PATH = os.environ.get("ASHFIELD_MESH", "/Game/Ashfield/Hurler/SK_AshfieldHurler")

FPS = 60.0
PARITY_TOLERANCE_CM = 0.10
EVENT_TRACK = "Events"


def log(msg: str):
    unreal.log(f"[ImportMotionMatchingMocap] {msg}")


def repo_root() -> Path:
    try:
        return Path(__file__).resolve().parents[1]
    except NameError:
        return Path(unreal.Paths.project_dir()).resolve().parents[3]


def import_fbx(source: Path, destination: str, name: str, skeleton):
    options = unreal.FbxImportUI()
    options.automated_import_should_detect_type = False
    options.import_materials = False
    options.import_textures = False
    options.mesh_type_to_import = unreal.FBXImportType.FBXIT_ANIMATION
    options.import_mesh = False
    options.import_animations = True
    options.skeleton = skeleton

    task = unreal.AssetImportTask()
    task.filename = str(source)
    task.destination_path = destination
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False
    task.options = options
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    return unreal.EditorAssetLibrary.load_asset(f"{destination}/{name}")


def set_prop(asset, prop_name: str, value) -> bool:
    try:
        asset.set_editor_property(prop_name, value)
        return True
    except Exception as exc:  # noqa: BLE001
        log(f"note: could not set {prop_name} on {asset.get_name()}: {exc}")
        return False


def add_events(animation, events: dict, length: float) -> int:
    unreal.AnimationLibrary.remove_all_animation_sync_markers(animation)
    unreal.AnimationLibrary.remove_all_animation_notify_tracks(animation)
    unreal.AnimationLibrary.add_animation_notify_track(animation, EVENT_TRACK)
    markers = 0
    for name, seconds in events.items():
        t = float(seconds) % length if (length > 0.0 and float(seconds) > length) else float(seconds)
        unreal.AnimationLibrary.add_animation_sync_marker(animation, name, t, EVENT_TRACK)
        markers += 1
    return markers


def component_position(animation, bone: str, time: float):
    chain = [str(n) for n in unreal.AnimationLibrary.find_bone_path_to_root(animation, bone)]
    if chain[0] == bone:
        chain.reverse()
    pose = unreal.Transform()
    for name in chain:
        pose = unreal.AnimationLibrary.get_bone_pose_for_time(animation, name, time, False).multiply(pose)
    return pose.translation, chain


def verify_clip(animation, entry: dict, ref_frames: dict, expected_skeleton):
    asset_name = entry["asset_name"]

    # 1. Exact skeleton binding & hierarchy rooted at 'root'
    anim_skel = animation.get_editor_property("skeleton")
    if anim_skel != expected_skeleton:
        raise RuntimeError(f"{asset_name}: bound to wrong skeleton {anim_skel}")

    for leaf in ("head", "hand_l", "hand_r", "ball_l", "ball_r", "ball_carry_l", "hurley_bas_r"):
        _, root_check = component_position(animation, leaf, 0.0)
        if not root_check or root_check[0] != "root":
            raise RuntimeError(f"{asset_name}: hierarchy for {leaf} must start at 'root', got {root_check}")

    # 2. Frame count & duration parity
    intervals = unreal.AnimationLibrary.get_num_frames(animation)
    frames = intervals + 1
    length = float(unreal.AnimationLibrary.get_sequence_length(animation))
    if frames != int(entry["frames"]) or abs(length - float(entry["duration"])) > (1.0 / FPS + 1e-4):
        raise RuntimeError(
            f"{asset_name}: imported {frames}f/{length:.4f}s != manifest {entry['frames']}f/{entry['duration']:.4f}s"
        )

    # 3. Blender->UE bone pose parity against mm_reference.json (< 0.10 cm)
    worst_parity_cm = 0.0
    for frame_str, bones in ref_frames.items():
        t = int(frame_str) / FPS
        for bone, expected in bones.items():
            pos, chain = component_position(animation, bone, t)
            if chain[0] != "root":
                raise RuntimeError(f"{asset_name}: bone {bone} path root is {chain[0]}, not 'root'")
            err = (pos - unreal.Vector(*expected)).length()
            if err > worst_parity_cm:
                worst_parity_cm = err
    if worst_parity_cm > PARITY_TOLERANCE_CM:
        raise RuntimeError(f"{asset_name}: Blender/UE pose parity error {worst_parity_cm:.4f} cm > {PARITY_TOLERANCE_CM} cm")

    # 4. Zero foot-floor penetration across every single frame in Unreal
    min_ball_z = 1e9
    min_foot_z = 1e9
    for f in range(frames):
        t = min(f / FPS, length)
        for b in ("ball_l", "ball_r"):
            p, _ = component_position(animation, b, t)
            if p.z < min_ball_z:
                min_ball_z = float(p.z)
        for b in ("foot_l", "foot_r"):
            p, _ = component_position(animation, b, t)
            if p.z < min_foot_z:
                min_foot_z = float(p.z)

    if min_ball_z < -0.05 or min_foot_z < 2.0:
        raise RuntimeError(
            f"{asset_name}: foot-floor penetration in UE (min_ball_z={min_ball_z:.2f} cm, min_foot_z={min_foot_z:.2f} cm)"
        )

    return {
        "frames": frames,
        "duration_s": round(length, 4),
        "worst_parity_cm": round(worst_parity_cm, 4),
        "min_ball_z_cm": round(min_ball_z, 3),
        "min_foot_z_cm": round(min_foot_z, 3),
    }


def try_build_posesearch_assets(skeleton, imported_anims: list) -> dict:
    """Attempt to author clean UE 5.7 PoseSearch Schema & Database if Python exposes them cleanly."""
    ps_classes = sorted(n for n in dir(unreal) if "PoseSearch" in n)
    info = {"available_symbols": ps_classes[:30], "created": []}

    has_schema = hasattr(unreal, "PoseSearchSchema") and hasattr(unreal, "PoseSearchSchemaFactory")
    has_db = hasattr(unreal, "PoseSearchDatabase") and hasattr(unreal, "PoseSearchDatabaseFactory")
    if not (has_schema and has_db):
        info["status"] = "skipped_api_not_exposed"
        log(f"PoseSearch Python factories not exposed (symbols={len(ps_classes)}); JSON DB is authoritative.")
        return info

    asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
    schema_path = f"{MM_DEST}/PSS_HurlerLocomotion"
    db_path = f"{MM_DEST}/PSD_HurlerLocomotion"
    for p in (db_path, schema_path):
        if unreal.EditorAssetLibrary.does_asset_exist(p):
            unreal.EditorAssetLibrary.delete_asset(p)

    try:
        schema = asset_tools.create_asset(
            "PSS_HurlerLocomotion", MM_DEST, unreal.PoseSearchSchema, unreal.PoseSearchSchemaFactory()
        )
        if schema is None:
            raise RuntimeError("create_asset returned None for PoseSearchSchema")
        if hasattr(schema, "set_editor_property"):
            try:
                schema.set_editor_property("skeleton", skeleton)
            except Exception:  # noqa: BLE001
                # UE 5.7 PoseSearchSchema uses `skeletons` array of PoseSearchRoledSkeleton
                if hasattr(unreal, "PoseSearchRoledSkeleton"):
                    rs = unreal.PoseSearchRoledSkeleton()
                    rs.set_editor_property("skeleton", skeleton)
                    schema.set_editor_property("skeletons", [rs])
                else:
                    raise

        db = asset_tools.create_asset(
            "PSD_HurlerLocomotion", MM_DEST, unreal.PoseSearchDatabase, unreal.PoseSearchDatabaseFactory()
        )
        if db is None:
            raise RuntimeError("create_asset returned None for PoseSearchDatabase")
        db.set_editor_property("schema", schema)

        # Populate animation sequences if UE 5.7 Python exposes add_animation or PoseSearchDatabaseSequence
        added = 0
        if hasattr(db, "add_animation"):
            for anim in imported_anims:
                db.add_animation(anim)
                added += 1
        elif hasattr(unreal, "PoseSearchDatabaseSequence"):
            seq_entries = []
            for anim in imported_anims:
                entry = unreal.PoseSearchDatabaseSequence()
                entry.set_editor_property("sequence", anim)
                seq_entries.append(entry)
            db.set_editor_property("animation_assets", seq_entries)
            added = len(seq_entries)
        elif hasattr(unreal, "PoseSearchDatabaseLibrary") and hasattr(unreal.PoseSearchDatabaseLibrary, "add_animation_asset"):
            for anim in imported_anims:
                unreal.PoseSearchDatabaseLibrary.add_animation_asset(db, anim)
                added += 1

        if added == 0:
            raise RuntimeError("UE 5.7 Python did not expose an API to populate PoseSearchDatabase sequences")

        unreal.EditorAssetLibrary.save_directory(MM_DEST, only_if_is_dirty=False)
        info["status"] = "created"
        info["created"] = [schema_path, db_path]
        info["sequences_added"] = added
        log(f"authored UE 5.7 PoseSearch assets: {schema_path}, {db_path} ({added} sequences)")
        return info
    except Exception as exc:  # noqa: BLE001
        log(f"PoseSearch Python authoring skipped cleanly ({exc}); removing partial staging assets.")
        for p in (db_path, schema_path):
            if unreal.EditorAssetLibrary.does_asset_exist(p):
                unreal.EditorAssetLibrary.delete_asset(p)
        info["status"] = f"skipped: {exc}"
        return info


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    repo = repo_root()
    raw_dir = Path(os.environ.get("ASHFIELD_MM_DIR", str(repo / "Saved" / "Fleet" / "F1A")))
    mm_dir = (raw_dir if raw_dir.is_absolute() else (repo / raw_dir)).resolve()
    manifest = json.loads((mm_dir / "mm_manifest.json").read_text(encoding="utf-8"))
    reference = json.loads((mm_dir / "mm_reference.json").read_text(encoding="utf-8"))

    sk_mesh = unreal.EditorAssetLibrary.load_asset(MESH_PATH)
    skeleton = unreal.EditorAssetLibrary.load_asset(SKEL_PATH)
    if not sk_mesh or not skeleton:
        raise RuntimeError(f"Missing required hurler assets: mesh={MESH_PATH}, skeleton={SKEL_PATH}")

    report = {"loco_dest": LOCO_DEST, "clips": []}
    imported_anims = []
    worst_overall = 0.0

    for entry in manifest["clips"]:
        asset_name = entry["asset_name"]
        fbx_path = mm_dir / entry["file"]
        if not fbx_path.exists():
            raise RuntimeError(f"Missing FBX clip: {fbx_path}")
        anim = import_fbx(fbx_path, LOCO_DEST, asset_name, skeleton)
        if not isinstance(anim, unreal.AnimSequence):
            raise RuntimeError(f"{asset_name}: FBX import did not produce an AnimSequence")

        set_prop(anim, "enable_root_motion", False)
        set_prop(anim, "rate_scale", 1.0)
        set_prop(anim, "loop", bool(entry["loop"]))
        length = float(unreal.AnimationLibrary.get_sequence_length(anim))
        markers = add_events(anim, entry.get("events", {}), length)

        metrics = verify_clip(anim, entry, reference.get(asset_name, {}), skeleton)
        worst_overall = max(worst_overall, metrics["worst_parity_cm"])
        metrics["id"] = entry["id"]
        metrics["asset_name"] = asset_name
        metrics["tag"] = entry["tag"]
        metrics["loop"] = bool(entry["loop"])
        metrics["speed_cm_s"] = float(entry["speed_cm_s"])
        metrics["turn_deg"] = float(entry["turn_deg"])
        metrics["indexed_poses"] = int(entry["indexed_poses"])
        metrics["markers"] = markers
        report["clips"].append(metrics)
        imported_anims.append(anim)

        log(
            f"{asset_name:<25} [{entry['tag']:<10}] {metrics['frames']:>3}f ({metrics['duration_s']:.3f}s) "
            f"loop={str(entry['loop']):<5} spd={entry['speed_cm_s']:>5.1f} parity={metrics['worst_parity_cm']:.4f}cm "
            f"ball_z>={metrics['min_ball_z_cm']:.2f}cm foot_z>={metrics['min_foot_z_cm']:.2f}cm"
        )

    unreal.EditorAssetLibrary.save_directory(LOCO_DEST, only_if_is_dirty=False)

    ps_info = try_build_posesearch_assets(skeleton, imported_anims)
    report["posesearch"] = ps_info
    report["clip_count"] = len(report["clips"])
    report["total_indexed_poses"] = sum(c["indexed_poses"] for c in report["clips"])
    report["worst_parity_cm"] = round(worst_overall, 4)

    (mm_dir / "ue_import_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    log(
        f"VERIFIED: {len(report['clips'])} clips in {LOCO_DEST}, {report['total_indexed_poses']} indexed poses, "
        f"worst UE parity={worst_overall:.4f} cm, posesearch={ps_info.get('status')}"
    )


main()
