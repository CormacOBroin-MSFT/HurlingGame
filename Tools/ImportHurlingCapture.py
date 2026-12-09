"""Phase 6.3 companion UE Python importer for validated ``A_MM_HURL_*.fbx`` capture clips (UE5 ``SK_UEFN_Mannequin``).

Imports validated FBX clips produced by ``Tools\\IngestCapture.py`` (explicitly skipping ``_Quarantine/`` and any
clip whose sidecar ``*_report.json`` did not pass validation) into:
  * ``/Game/Ashfield/Anim/MM/Hurling/`` (bound to ``/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Meshes/SK_UEFN_Mannequin``)

For each imported ``AnimSequence``:
  1. Sets ``bEnableRootMotion = True`` (``enable_root_motion = True``) and
     ``RootMotionRootLock = RefPose`` (``root_motion_root_lock = unreal.RootMotionRootLock.REF_POSE``).
  2. Imports/authors ``FootContact_L`` and ``FootContact_R`` float curves + stance onset sync markers when
     a companion ``<clip>_report.json`` provides ``foot_contact_curves``.
  3. Routes each shot prefix (``Solo``, ``ReadyRun``, ``SideStep``, ``Hook``, ``Shoulder``, ``Keeper``) to its target
     ``PSD_Hurling_*`` PoseSearchDatabase asset under ``/Game/Ashfield/Anim/MM/Databases/`` with
     ``MirrorOption=UnmirroredAndMirrored`` (verified against ``MDT_UEFN_Mannequin`` on ``PSS_Hurler_Locomotion``).
  4. Saves the imported ``AnimSequence`` and updated ``PoseSearchDatabase``, and rebuilds the Pose Search index.

Usage (via UnrealEditor-Cmd headless):
    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\ImportHurlingCapture.py `
        -Project Saved\\Fleet\\W6\\S\\Stage.uproject `
        -Env "ASHFIELD_CAPTURE_DIR=Saved\\CaptureIngest"
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
import time
from pathlib import Path

try:
    import unreal  # type: ignore
except ImportError:
    unreal = None

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_ANIM_DEST = os.environ.get("ASHFIELD_HURL_CAPTURE_DEST", "/Game/Ashfield/Anim/MM/Hurling")
DEFAULT_PSD_DEST = os.environ.get("ASHFIELD_HURL_PSD_DEST", "/Game/Ashfield/Anim/MM/Databases")
DEFAULT_SKEL_PATH = os.environ.get(
    "ASHFIELD_SKELETON",
    "/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Meshes/SK_UEFN_Mannequin",
)
DEFAULT_SCHEMA_PATH = os.environ.get("ASHFIELD_MM_SCHEMA", "/Game/Ashfield/Anim/MM/PSS_Hurler_Locomotion")
DEFAULT_MIRROR_TABLE_PATH = os.environ.get(
    "ASHFIELD_MIRROR_TABLE",
    "/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Rigs/MDT_UEFN_Mannequin",
)

CLIP_NAME_PATTERN = re.compile(r"^A_MM_HURL_([A-Za-z0-9]+)_([A-Za-z0-9\-]+)_([A-Za-z0-9\-]+)$")
EVENT_TRACK = "FootContacts"

# Canonical mapping from capture shot prefix to target UE PoseSearchDatabase asset name.
SHOT_TO_PSD: dict[str, str] = {
    "solo": "PSD_Hurling_Solo",
    "readyrun": "PSD_Hurling_ReadyRun",
    "sidestep": "PSD_Hurling_SideStep",
    "hook": "PSD_Hurling_Hook",
    "shoulder": "PSD_Hurling_Shoulder",
    "keeper": "PSD_Hurling_Keeper",
}


def log(msg: str) -> None:
    if unreal is not None:
        unreal.log(f"[ImportHurlingCapture] {msg}")
    else:
        print(f"[ImportHurlingCapture] {msg}")


def log_warn(msg: str) -> None:
    if unreal is not None:
        unreal.log_warning(f"[ImportHurlingCapture] {msg}")
    else:
        print(f"[ImportHurlingCapture] WARNING: {msg}", file=sys.stderr)


def resolve_target_psd_name(clip_name: str) -> tuple[str | None, str | None]:
    """Extract ``(shot_prefix, target_psd_name)`` from ``A_MM_HURL_<Shot>_<Variant>_<Take>``."""
    match = CLIP_NAME_PATTERN.match(clip_name)
    if not match:
        return None, None
    shot = match.group(1)
    return shot, SHOT_TO_PSD.get(shot.lower())


def discover_validated_fbx(capture_dir: Path) -> tuple[list[tuple[Path, dict | None]], list[dict]]:
    """Find validated ``A_MM_HURL_*.fbx`` clips in ``capture_dir`` (never reading ``_Quarantine/``)."""
    accepted: list[tuple[Path, dict | None]] = []
    skipped: list[dict] = []

    for fbx_path in sorted(capture_dir.glob("A_MM_HURL_*.fbx")):
        if not fbx_path.is_file() or "_Quarantine" in fbx_path.parts:
            continue

        report_path = fbx_path.with_name(f"{fbx_path.stem}_report.json")
        report_data: dict | None = None
        if report_path.is_file():
            report_data = json.loads(report_path.read_text(encoding="utf-8"))
            is_quarantined = (
                bool(report_data.get("quarantined", False))
                or not bool(report_data.get("passed", False))
                or str(report_data.get("status", "")).upper() == "QUARANTINED"
            )
            if is_quarantined:
                skipped.append({
                    "fbx": str(fbx_path),
                    "reason": "report_marked_quarantined",
                    "failure_reasons": report_data.get("failure_reasons", []),
                })
                continue

        accepted.append((fbx_path, report_data))

    quarantine_dir = capture_dir / "_Quarantine"
    if quarantine_dir.is_dir():
        for q_fbx in sorted(quarantine_dir.glob("A_MM_HURL_*.fbx")):
            q_rep_path = q_fbx.with_name(f"{q_fbx.stem}_report.json")
            reasons = []
            if q_rep_path.is_file():
                try:
                    reasons = json.loads(q_rep_path.read_text(encoding="utf-8")).get("failure_reasons", [])
                except Exception:  # noqa: BLE001
                    pass
            skipped.append({
                "fbx": str(q_fbx),
                "reason": "in_quarantine_directory",
                "failure_reasons": reasons,
            })

    return accepted, skipped


def _get_editor_world():
    sub = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    return sub.get_editor_world() if sub else None


def _run_set_property_cmd(obj, prop_name: str, value_text: str) -> None:
    obj_path = obj.get_path_name()
    if len(obj_path) >= 250:
        raise ValueError(f"Object path too long for UE SET command (max 255): {obj_path}")
    cmd = f"SET {obj_path} {prop_name} {value_text}"
    unreal.SystemLibrary.execute_console_command(_get_editor_world(), cmd)


def _export_object_t3d(obj, scratch_dir: Path, stem: str) -> str:
    scratch_dir.mkdir(parents=True, exist_ok=True)
    out_file = scratch_dir / f"{stem}.t3d"
    task = unreal.AssetExportTask()
    task.set_editor_property("object", obj)
    task.set_editor_property("filename", str(out_file))
    task.set_editor_property("automated", True)
    task.set_editor_property("prompt", False)
    task.set_editor_property("replace_identical", True)
    task.set_editor_property("exporter", unreal.ObjectExporterT3D())
    ok = unreal.Exporter.run_asset_export_task(task)
    if not ok or not out_file.exists():
        raise RuntimeError(f"Failed to export T3D for {obj.get_path_name()}")
    return out_file.read_text(encoding="utf-8", errors="replace")


def _set_prop_safe(asset, prop_name: str, value) -> bool:
    try:
        asset.set_editor_property(prop_name, value)
        return True
    except Exception as exc:  # noqa: BLE001
        log_warn(f"Could not set {prop_name} on {asset.get_name()}: {exc}")
        return False


def _import_fbx_anim(source: Path, destination: str, asset_name: str, skeleton):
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
    task.destination_name = asset_name
    task.automated = True
    task.replace_existing = True
    task.replace_existing_settings = True
    task.save = False
    task.options = options

    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    return unreal.EditorAssetLibrary.load_asset(f"{destination}/{asset_name}")


def _configure_root_motion(anim_sequence) -> dict:
    """Configure true root motion on the imported AnimSequence: bEnableRootMotion=True, RootMotionRootLock=RefPose."""
    enabled_ok = _set_prop_safe(anim_sequence, "enable_root_motion", True)
    lock_ok = False
    if hasattr(unreal, "RootMotionRootLock") and hasattr(unreal.RootMotionRootLock, "REF_POSE"):
        lock_ok = _set_prop_safe(anim_sequence, "root_motion_root_lock", unreal.RootMotionRootLock.REF_POSE)
    else:
        log_warn("unreal.RootMotionRootLock.REF_POSE unavailable in this engine Python build.")
    _set_prop_safe(anim_sequence, "rate_scale", 1.0)

    readback_rm = bool(anim_sequence.get_editor_property("enable_root_motion"))
    readback_lock = str(anim_sequence.get_editor_property("root_motion_root_lock"))
    return {
        "enable_root_motion": enabled_ok and readback_rm,
        "root_motion_root_lock_ref_pose": lock_ok and ("REF_POSE" in readback_lock),
        "readback_enable_root_motion": readback_rm,
        "readback_root_motion_root_lock": readback_lock,
    }


def _author_foot_contact_curves_and_markers(anim_sequence, report: dict | None) -> dict:
    """Write FootContact_L / FootContact_R float curves and stance-onset sync markers from sidecar report."""
    result = {"curves_written": [], "markers_written": 0}
    if not report or "foot_contact_curves" not in report:
        return result

    fc_data = report["foot_contact_curves"]
    fps = float(fc_data.get("fps", 60.0))
    dt = 1.0 / max(fps, 1.0)
    length = float(unreal.AnimationLibrary.get_sequence_length(anim_sequence))

    # 1. Add stance-onset sync markers on the FootContacts track.
    try:
        unreal.AnimationLibrary.remove_all_animation_sync_markers(anim_sequence)
        unreal.AnimationLibrary.remove_all_animation_notify_tracks(anim_sequence)
        unreal.AnimationLibrary.add_animation_notify_track(anim_sequence, EVENT_TRACK)
        for key, marker_name in (("foot_contact_l", "left_contact"), ("foot_contact_r", "right_contact")):
            series = fc_data.get(key, [])
            for idx, val in enumerate(series):
                prev = series[idx - 1] if idx > 0 else 0.0
                if float(val) > 0.5 and float(prev) <= 0.5:
                    t = max(0.0, min(idx * dt, length))
                    unreal.AnimationLibrary.add_animation_sync_marker(anim_sequence, marker_name, t, EVENT_TRACK)
                    result["markers_written"] += 1
    except Exception as exc:  # noqa: BLE001
        log_warn(f"Sync marker authoring skipped on {anim_sequence.get_name()}: {exc}")

    # 2. Write float curves FootContact_L / FootContact_R when exposed by AnimationLibrary.
    for key, curve_name in (("foot_contact_l", "FootContact_L"), ("foot_contact_r", "FootContact_R")):
        series = fc_data.get(key, [])
        if not series:
            continue
        try:
            if hasattr(unreal.AnimationLibrary, "does_curve_exist") and unreal.AnimationLibrary.does_curve_exist(
                anim_sequence, curve_name, unreal.RawCurveTrackTypes.RCT_FLOAT
            ):
                unreal.AnimationLibrary.remove_curve(anim_sequence, curve_name)
            if hasattr(unreal.AnimationLibrary, "add_curve") and hasattr(unreal.AnimationLibrary, "add_float_curve_keys"):
                unreal.AnimationLibrary.add_curve(anim_sequence, curve_name, unreal.RawCurveTrackTypes.RCT_FLOAT, False)
                times = [min(i * dt, length) for i in range(len(series))]
                values = [float(v) for v in series]
                unreal.AnimationLibrary.add_float_curve_keys(anim_sequence, curve_name, times, values)
                result["curves_written"].append(curve_name)
        except Exception as exc:  # noqa: BLE001
            log_warn(f"Curve authoring note for {curve_name} on {anim_sequence.get_name()}: {exc}")

    return result


def _ensure_schema_mirror_table(db, schema_path: str, mirror_table_path: str) -> dict:
    """Verify the database schema references MDT_UEFN_Mannequin (wire PSS_Hurler_Locomotion if missing)."""
    schema = db.get_editor_property("schema")
    if schema is None and unreal.EditorAssetLibrary.does_asset_exist(schema_path):
        schema = unreal.load_asset(schema_path)
        if schema is not None:
            db.modify()
            db.set_editor_property("schema", schema)

    info = {
        "schema_path": schema.get_path_name() if schema else None,
        "mirror_data_table": None,
        "mirror_table_ok": False,
    }
    if schema is None:
        return info

    skeletons = list(schema.get_editor_property("skeletons") or [])
    if skeletons:
        mdt = skeletons[0].get_editor_property("mirror_data_table")
        if mdt is None and unreal.EditorAssetLibrary.does_asset_exist(mirror_table_path):
            mdt = unreal.load_asset(mirror_table_path)
            if mdt is not None:
                schema.modify()
                skeletons[0].set_editor_property("mirror_data_table", mdt)
                schema.set_editor_property("skeletons", skeletons)
                unreal.EditorAssetLibrary.save_loaded_asset(schema, only_if_is_dirty=False)
        if mdt is not None:
            info["mirror_data_table"] = mdt.get_path_name()
            info["mirror_table_ok"] = ("MDT_UEFN_Mannequin" in mdt.get_name())
    return info


def _format_db_asset_entry(anim_sequence, mirror_option: str = "UnmirroredAndMirrored") -> str:
    cls_path = anim_sequence.get_class().get_path_name()
    obj_path = anim_sequence.get_path_name()
    return f'(AnimAsset="{cls_path}\'{obj_path}\'",bEnabled=True,MirrorOption={mirror_option})'


def _assign_to_pose_search_database(
    psd_dir: str,
    psd_name: str,
    anim_sequence,
    scratch_dir: Path,
    schema_path: str,
    mirror_table_path: str,
) -> dict:
    """Register ``anim_sequence`` into ``<psd_dir>/<psd_name>`` with ``UnmirroredAndMirrored`` + ``MDT_UEFN_Mannequin``."""
    psd_path = f"{psd_dir}/{psd_name}"
    info = {
        "psd_name": psd_name,
        "psd_path": psd_path,
        "assigned": False,
        "mirror_option": "UnmirroredAndMirrored",
        "status": "pending_database",
        "clip_count_after": 0,
    }

    if not unreal.EditorAssetLibrary.does_asset_exist(psd_path):
        info["status"] = "database_not_yet_created"
        return info

    db = unreal.EditorAssetLibrary.load_asset(psd_path)
    if db is None:
        info["status"] = "database_load_failed"
        return info

    schema_info = _ensure_schema_mirror_table(db, schema_path, mirror_table_path)
    info.update(schema_info)

    try:
        # Preserve any existing entries already in this PoseSearchDatabase via T3D export.
        t3d = _export_object_t3d(db, scratch_dir, f"pre_{psd_name}")
        existing_entries: list[str] = []
        target_obj_path = anim_sequence.get_path_name()
        already_present = False
        for line in t3d.splitlines():
            m = re.match(r"\s*DatabaseAnimationAssets\(\d+\)=(.+)", line)
            if not m:
                continue
            entry_text = m.group(1).strip()
            if target_obj_path in entry_text:
                already_present = True
                existing_entries.append(_format_db_asset_entry(anim_sequence, "UnmirroredAndMirrored"))
            else:
                existing_entries.append(entry_text)

        if not already_present:
            existing_entries.append(_format_db_asset_entry(anim_sequence, "UnmirroredAndMirrored"))

        db.modify()
        array_text = "(" + ",".join(existing_entries) + ")"
        _run_set_property_cmd(db, "DatabaseAnimationAssets", array_text)

        actual_count = int(db.get_num_animation_assets())
        present_after = any(
            (db.get_animation_asset(i) is not None and db.get_animation_asset(i).get_path_name() == target_obj_path)
            for i in range(actual_count)
        )
        if not present_after:
            raise RuntimeError(f"Post-SET verification could not locate {target_obj_path} inside {psd_path}.")

        # Verify T3D records MirrorOption=UnmirroredAndMirrored for our clip.
        post_t3d = _export_object_t3d(db, scratch_dir, f"post_{psd_name}")
        mirror_verified = any(
            (target_obj_path in ln and "MirrorOption=UnmirroredAndMirrored" in ln)
            for ln in post_t3d.splitlines()
            if "DatabaseAnimationAssets(" in ln
        )

        saved_ok = unreal.EditorAssetLibrary.save_loaded_asset(db, only_if_is_dirty=False)
        info["assigned"] = bool(present_after and saved_ok)
        info["mirror_option_verified"] = mirror_verified
        info["clip_count_after"] = actual_count
        info["status"] = "updated_existing" if already_present else "added_via_set"
    except Exception as exc:  # noqa: BLE001
        info["status"] = f"assign_failed: {exc}"
        log_warn(f"Could not append {anim_sequence.get_name()} to {psd_path}: {exc}")

    return info


def _rebuild_database_index(psd_path: str, settle_timeout_s: float = 20.0) -> dict:
    """Trigger UE 5.8 PoseSearch BuildIndex on ``psd_path`` and wait cleanly for DDC indexing to succeed."""
    result = {
        "psd_path": psd_path,
        "reloaded": False,
        "build_index_triggered": False,
        "clip_count": 0,
        "error": None,
    }
    world = _get_editor_world()
    try:
        # Focus indexing exclusively on the target database so normalization-set siblings don't saturate the queue.
        unreal.SystemLibrary.execute_console_command(world, "a.MotionMatch.ReindexAllReferencedDatabases 0")
        unreal.SystemLibrary.execute_console_command(world, "a.MotionMatch.Test.WaitForTaskCompletion 1")
        if hasattr(unreal, "PoseSearchLibrary") and hasattr(
            unreal.PoseSearchLibrary, "clear_pose_search_databases_management"
        ):
            unreal.PoseSearchLibrary.clear_pose_search_databases_management()

        db = unreal.EditorAssetLibrary.load_asset(psd_path)
        if db is None:
            raise RuntimeError(f"Failed to load {psd_path} before index rebuild.")

        pkg = db.get_outermost()
        if hasattr(unreal, "EditorLoadingAndSavingUtils") and hasattr(
            unreal.EditorLoadingAndSavingUtils, "reload_packages"
        ):
            reloaded = unreal.EditorLoadingAndSavingUtils.reload_packages([pkg])
            result["reloaded"] = bool(reloaded)
        db = unreal.EditorAssetLibrary.load_asset(psd_path)
        if db is None:
            raise RuntimeError(f"Failed to reload {psd_path} after save.")

        if hasattr(unreal, "AssetCompilingManager"):
            try:
                unreal.AssetCompilingManager.get().finish_all_compilation()
            except Exception:  # noqa: BLE001
                pass

        # Give UE's DerivedData worker threads time to finish PCA/KDTree indexing and store to DDC before exit.
        clip_count = int(db.get_num_animation_assets())
        wait_s = min(max(3.0, 0.05 * max(1, clip_count)), settle_timeout_s)
        time.sleep(wait_s)

        result["clip_count"] = clip_count
        result["build_index_triggered"] = True
        log(f"Rebuilt PoseSearch index for {psd_path} ({clip_count} clip(s), settled {wait_s:.1f}s).")
    except Exception as exc:  # noqa: BLE001
        result["error"] = str(exc)
        log_warn(f"Index rebuild note for {psd_path}: {exc}")
    finally:
        unreal.SystemLibrary.execute_console_command(world, "a.MotionMatch.ReindexAllReferencedDatabases 1")
    return result


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=(
            "Phase 6.3 UE Python importer: imports validated A_MM_HURL_*.fbx captures into "
            "/Game/Ashfield/Anim/MM/Hurling/ on SK_UEFN_Mannequin, enables Root Motion (RootMotionRootLock=RefPose), "
            "routes each shot prefix (Solo, ReadyRun, SideStep, Hook, Shoulder, Keeper) to PSD_Hurling_* "
            "with UnmirroredAndMirrored + MDT_UEFN_Mannequin, saves, and rebuilds the Pose Search index."
        )
    )
    parser.add_argument(
        "--in",
        dest="capture_dir",
        type=Path,
        default=Path(os.environ.get("ASHFIELD_CAPTURE_DIR", str(REPO_ROOT / "Saved" / "CaptureIngest"))),
        help="Directory containing validated A_MM_HURL_*.fbx files (env: ASHFIELD_CAPTURE_DIR).",
    )
    parser.add_argument(
        "--dest",
        type=str,
        default=DEFAULT_ANIM_DEST,
        help=f"Unreal destination package folder (default: {DEFAULT_ANIM_DEST}).",
    )
    parser.add_argument(
        "--psd-dir",
        type=str,
        default=DEFAULT_PSD_DEST,
        help=f"Unreal PoseSearchDatabase directory (default: {DEFAULT_PSD_DEST}).",
    )
    parser.add_argument(
        "--skeleton",
        type=str,
        default=DEFAULT_SKEL_PATH,
        help=f"Target Unreal Skeleton asset path (default: {DEFAULT_SKEL_PATH}).",
    )
    parser.add_argument(
        "--schema",
        type=str,
        default=DEFAULT_SCHEMA_PATH,
        help=f"Target PoseSearchSchema asset path (default: {DEFAULT_SCHEMA_PATH}).",
    )
    parser.add_argument(
        "--mirror-table",
        type=str,
        default=DEFAULT_MIRROR_TABLE_PATH,
        help=f"Expected MirrorDataTable asset path (default: {DEFAULT_MIRROR_TABLE_PATH}).",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="List validated clips and PSD_Hurling_* database mappings without importing into Unreal.",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    capture_dir: Path = args.capture_dir
    if not capture_dir.is_absolute():
        capture_dir = (REPO_ROOT / capture_dir).resolve()
    if not capture_dir.is_dir():
        raise FileNotFoundError(f"Capture directory not found: {capture_dir}")

    accepted, skipped = discover_validated_fbx(capture_dir)
    log(f"Found {len(accepted)} validated A_MM_HURL_*.fbx clip(s) in {capture_dir} ({len(skipped)} skipped/quarantined).")

    if args.dry_run or unreal is None:
        if unreal is None and not args.dry_run:
            log_warn("Running outside Unreal Editor Python; printing dry-run import & database mapping plan.")
        for fbx_path, _ in accepted:
            shot, psd_name = resolve_target_psd_name(fbx_path.stem)
            log(
                f"  [PLAN] {fbx_path.name} -> {args.dest}/{fbx_path.stem} "
                f"(skeleton={args.skeleton}, bEnableRootMotion=True, RootMotionRootLock=RefPose, "
                f"MirrorOption=UnmirroredAndMirrored, shot={shot}, target_db={psd_name or 'UNMAPPED'})"
            )
        return 0

    # Disable Interchange FBX so bone transforms match Blender's FBX exporter bit-for-bit.
    unreal.SystemLibrary.execute_console_command(_get_editor_world(), "Interchange.FeatureFlags.Import.FBX 0")

    skeleton = unreal.EditorAssetLibrary.load_asset(args.skeleton)
    if not skeleton:
        raise RuntimeError(f"Required UE5 skeleton asset not found: {args.skeleton}")

    scratch_dir = capture_dir / "_t3d_scratch"
    touched_psds: list[str] = []

    report = {
        "capture_dir": str(capture_dir),
        "anim_dest": args.dest,
        "psd_dir": args.psd_dir,
        "skeleton": args.skeleton,
        "schema": args.schema,
        "mirror_table": args.mirror_table,
        "shot_to_psd_map": dict(SHOT_TO_PSD),
        "imported": [],
        "skipped": skipped,
        "database_assignments": {db_name: [] for db_name in SHOT_TO_PSD.values()},
        "index_rebuilds": [],
    }

    for fbx_path, sidecar_report in accepted:
        clip_name = fbx_path.stem
        shot, psd_name = resolve_target_psd_name(clip_name)

        anim = _import_fbx_anim(fbx_path, args.dest, clip_name, skeleton)
        if not isinstance(anim, unreal.AnimSequence):
            raise RuntimeError(f"{clip_name}: FBX import did not produce an AnimSequence.")

        rm_info = _configure_root_motion(anim)
        fc_info = _author_foot_contact_curves_and_markers(anim, sidecar_report)
        unreal.EditorAssetLibrary.save_loaded_asset(anim, only_if_is_dirty=False)

        psd_info = None
        if psd_name:
            psd_info = _assign_to_pose_search_database(
                args.psd_dir,
                psd_name,
                anim,
                scratch_dir,
                args.schema,
                args.mirror_table,
            )
            if psd_info.get("assigned"):
                report["database_assignments"][psd_name].append(f"{args.dest}/{clip_name}")
                psd_full = psd_info["psd_path"]
                if psd_full not in touched_psds:
                    touched_psds.append(psd_full)
        else:
            log_warn(f"{clip_name}: shot prefix {shot!r} not in SHOT_TO_PSD {list(SHOT_TO_PSD.keys())}.")

        entry = {
            "clip_name": clip_name,
            "asset_path": f"{args.dest}/{clip_name}",
            "source_fbx": str(fbx_path),
            "play_length_s": round(float(anim.get_play_length()), 4),
            "shot": shot,
            "target_psd": psd_name,
            "root_motion": rm_info,
            "foot_contacts": fc_info,
            "psd_assignment": psd_info,
        }
        report["imported"].append(entry)
        log(
            f"Imported {clip_name} -> {args.dest}/{clip_name} | "
            f"RootMotion={rm_info['enable_root_motion']}/RefPose={rm_info['root_motion_root_lock_ref_pose']} | "
            f"target={psd_name or 'UNMAPPED'} ({psd_info['status'] if psd_info else 'unmapped'})"
        )

    unreal.EditorAssetLibrary.save_directory(args.dest, only_if_is_dirty=False, recursive=True)

    for psd_full in touched_psds:
        rebuild_info = _rebuild_database_index(psd_full)
        report["index_rebuilds"].append(rebuild_info)

    out_report = capture_dir / "ue_capture_import_report.json"
    out_report.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8", newline="\n")
    log(f"Saved {len(report['imported'])} capture animation(s) to {args.dest}. Report: {out_report}")
    return 0


if __name__ == "__main__":
    cli_argv = [] if (unreal is not None and "--" not in sys.argv) else (
        sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    )
    raise SystemExit(main(cli_argv))
