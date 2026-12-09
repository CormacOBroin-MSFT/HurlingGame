"""Phase 6.3 companion UE Python importer for validated ``A_MM_HURL_*.fbx`` capture clips.

Imports validated FBX clips produced by ``Tools\\IngestCapture.py`` (explicitly skipping ``_Quarantine/`` and any
clip whose sidecar ``*_report.json`` did not pass validation) into:
  * ``/Game/Ashfield/Anim/MM/Hurling/`` (bound to ``/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton``)

For each imported ``AnimSequence``:
  1. Sets ``bEnableRootMotion = True`` (``enable_root_motion = True``) and
     ``RootMotionRootLock = RefPose`` (``root_motion_root_lock = unreal.RootMotionRootLock.REF_POSE``).
  2. Imports/authors ``FootContact_L`` and ``FootContact_R`` float curves + stance onset sync markers when
     a companion ``<clip>_report.json`` provides ``foot_contact_curves``.
  3. Maps each shot prefix (``Solo``, ``ReadyRun``, ``SideStep``, ``Hook``, ``Shoulder``) to its target
     ``PSD_Hurling_*`` PoseSearchDatabase asset under ``/Game/Ashfield/Anim/MM/Databases/`` (adding the sequence
     automatically when the database exists in the project, or recording the planned mapping in
     ``ue_capture_import_report.json`` if the database has not been authored yet).

Usage (via UnrealEditor-Cmd headless):
    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\ImportHurlingCapture.py `
        -Project Saved\\Fleet\\Stage\\HurlingGame.uproject `
        -Env "ASHFIELD_CAPTURE_DIR=Saved\\CaptureIngest"
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
from pathlib import Path

try:
    import unreal  # type: ignore
except ImportError:
    unreal = None

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_ANIM_DEST = os.environ.get("ASHFIELD_HURL_CAPTURE_DEST", "/Game/Ashfield/Anim/MM/Hurling")
DEFAULT_PSD_DEST = os.environ.get("ASHFIELD_HURL_PSD_DEST", "/Game/Ashfield/Anim/MM/Databases")
DEFAULT_SKEL_PATH = os.environ.get("ASHFIELD_SKELETON", "/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton")

CLIP_NAME_PATTERN = re.compile(r"^A_MM_HURL_([A-Za-z0-9]+)_([A-Za-z0-9\-]+)_([A-Za-z0-9\-]+)$")
EVENT_TRACK = "FootContacts"

# Canonical mapping from capture shot prefix to target UE PoseSearchDatabase asset name.
SHOT_TO_PSD: dict[str, str] = {
    "solo": "PSD_Hurling_Solo",
    "readyrun": "PSD_Hurling_ReadyRun",
    "sidestep": "PSD_Hurling_SideStep",
    "hook": "PSD_Hurling_Hook",
    "shoulder": "PSD_Hurling_Shoulder",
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
            if not bool(report_data.get("passed", False)) or str(report_data.get("status", "")).upper() == "QUARANTINED":
                skipped.append({
                    "fbx": str(fbx_path),
                    "reason": "report_marked_quarantined",
                    "failure_reasons": report_data.get("failure_reasons", []),
                })
                continue

        accepted.append((fbx_path, report_data))

    return accepted, skipped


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
    return {"enable_root_motion": enabled_ok, "root_motion_root_lock_ref_pose": lock_ok}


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


def _assign_to_pose_search_database(psd_dir: str, psd_name: str, anim_sequence) -> dict:
    """Register ``anim_sequence`` into ``<psd_dir>/<psd_name>`` if the PoseSearchDatabase asset exists."""
    psd_path = f"{psd_dir}/{psd_name}"
    info = {"psd_name": psd_name, "psd_path": psd_path, "assigned": False, "status": "pending_database"}

    if not unreal.EditorAssetLibrary.does_asset_exist(psd_path):
        info["status"] = "database_not_yet_created"
        return info

    db = unreal.EditorAssetLibrary.load_asset(psd_path)
    if db is None:
        info["status"] = "database_load_failed"
        return info

    try:
        if hasattr(unreal, "PoseSearchDatabaseLibrary") and hasattr(unreal.PoseSearchDatabaseLibrary, "add_animation_asset"):
            unreal.PoseSearchDatabaseLibrary.add_animation_asset(db, anim_sequence)
            info["assigned"] = True
            info["status"] = "added_via_library"
        elif hasattr(db, "add_animation"):
            db.add_animation(anim_sequence)
            info["assigned"] = True
            info["status"] = "added_via_method"
        elif hasattr(unreal, "PoseSearchDatabaseSequence"):
            existing = list(db.get_editor_property("animation_assets") or [])
            already = False
            for item in existing:
                try:
                    if item.get_editor_property("sequence") == anim_sequence:
                        already = True
                        break
                except Exception:  # noqa: BLE001
                    pass
            if not already:
                entry = unreal.PoseSearchDatabaseSequence()
                entry.set_editor_property("sequence", anim_sequence)
                existing.append(entry)
                db.set_editor_property("animation_assets", existing)
            info["assigned"] = True
            info["status"] = "already_present" if already else "added_via_property"
        else:
            info["status"] = "posesearch_python_api_unavailable"
    except Exception as exc:  # noqa: BLE001
        info["status"] = f"assign_failed: {exc}"
        log_warn(f"Could not append {anim_sequence.get_name()} to {psd_path}: {exc}")

    if info["assigned"]:
        unreal.EditorAssetLibrary.save_asset(psd_path, only_if_is_dirty=False)
    return info


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=(
            "Phase 6.3 UE Python importer: imports validated A_MM_HURL_*.fbx captures into "
            "/Game/Ashfield/Anim/MM/Hurling/, enables Root Motion (RootMotionRootLock=RefPose), "
            "and maps each shot prefix (Solo, ReadyRun, SideStep, Hook, Shoulder) to PSD_Hurling_*."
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
                f"(bEnableRootMotion=True, RootMotionRootLock=RefPose, shot={shot}, target_db={psd_name or 'UNMAPPED'})"
            )
        return 0

    # Disable Interchange FBX so bone transforms match Blender's FBX exporter bit-for-bit.
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")

    skeleton = unreal.EditorAssetLibrary.load_asset(args.skeleton)
    if not skeleton:
        raise RuntimeError(f"Required Ashfield skeleton asset not found: {args.skeleton}")

    report = {
        "capture_dir": str(capture_dir),
        "anim_dest": args.dest,
        "psd_dir": args.psd_dir,
        "skeleton": args.skeleton,
        "shot_to_psd_map": dict(SHOT_TO_PSD),
        "imported": [],
        "skipped": skipped,
        "database_assignments": {db_name: [] for db_name in SHOT_TO_PSD.values()},
    }

    for fbx_path, sidecar_report in accepted:
        clip_name = fbx_path.stem
        shot, psd_name = resolve_target_psd_name(clip_name)

        anim = _import_fbx_anim(fbx_path, args.dest, clip_name, skeleton)
        if not isinstance(anim, unreal.AnimSequence):
            raise RuntimeError(f"{clip_name}: FBX import did not produce an AnimSequence.")

        rm_info = _configure_root_motion(anim)
        fc_info = _author_foot_contact_curves_and_markers(anim, sidecar_report)

        psd_info = None
        if psd_name:
            psd_info = _assign_to_pose_search_database(args.psd_dir, psd_name, anim)
            report["database_assignments"][psd_name].append(f"{args.dest}/{clip_name}")
        else:
            log_warn(f"{clip_name}: shot prefix {shot!r} not in SHOT_TO_PSD {list(SHOT_TO_PSD.keys())}.")

        entry = {
            "clip_name": clip_name,
            "asset_path": f"{args.dest}/{clip_name}",
            "source_fbx": str(fbx_path),
            "shot": shot,
            "target_psd": psd_name,
            "root_motion": rm_info,
            "foot_contacts": fc_info,
            "psd_assignment": psd_info,
        }
        report["imported"].append(entry)
        log(
            f"Imported {clip_name} -> {args.dest}/{clip_name} | "
            f"RootMotion=True/RefPose | target={psd_name or 'UNMAPPED'} "
            f"({psd_info['status'] if psd_info else 'unmapped'})"
        )

    unreal.EditorAssetLibrary.save_directory(args.dest, only_if_is_dirty=False, recursive=True)
    out_report = capture_dir / "ue_capture_import_report.json"
    out_report.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8", newline="\n")
    log(f"Saved {len(report['imported'])} capture animation(s) to {args.dest}. Report: {out_report}")
    return 0


if __name__ == "__main__":
    cli_argv = [] if (unreal is not None and "--" not in sys.argv) else (
        sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    )
    raise SystemExit(main(cli_argv))
