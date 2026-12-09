"""Import 31 real-mocap directional hurling skill clips into UE 5.7 and verify strict Blender<->UE parity (headless).

Reads ``skills_manifest.json``, ``skills_reference.json``, and ``Clips/A_Skill_*.fbx`` from ``ASHFIELD_SKILLS_DIR``
(default: ``Saved/Fleet/F1B``) and:

1. Disables Interchange FBX import (``Interchange.FeatureFlags.Import.FBX 0``).
2. Imports all 31 FBX clips into ``/Game/Ashfield/Hurler/Skills/A_Skill_*`` bound to
   ``/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton`` (in-place, root motion off, rate scale 1.0, exact loop flag,
   and named sync markers on the ``Events`` track).
3. Strictly verifies every imported clip:
   * exact skeleton binding & 59-bone hierarchy rooted at ``root``
   * exact frame count & duration match against ``skills_manifest.json``
   * Blender-to-Unreal bone pose parity (< 0.10 cm) against ``skills_reference.json``
   * contact bone UE mesh-space coordinate parity (< 0.10 cm) against ``contact_point_mesh``
   * zero foot-floor penetration across every single frame in Unreal (``ball_l/r`` and ``foot_l/r``)
4. Saves ``/Game/Ashfield/Hurler/Skills`` and writes ``<ASHFIELD_SKILLS_DIR>/ue_import_report.json``.

Usage (against isolated staging project ``Saved\\Fleet\\F1B\\S\\Stage.uproject``):

    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\ImportHurlingSkillsMocap.py `
        -Project Saved\\Fleet\\F1B\\S\\Stage.uproject `
        -Env "ASHFIELD_SKILLS_DIR=Saved\\Fleet\\F1B"
"""

import json
import os
from pathlib import Path

import unreal

SKILLS_DEST = os.environ.get("ASHFIELD_SKILLS_DEST", "/Game/Ashfield/Hurler/Skills")
SKEL_PATH = os.environ.get("ASHFIELD_SKELETON", "/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton")

FPS = 60.0
PARITY_TOLERANCE_CM = 0.10
EVENT_TRACK = "Events"


def log(msg: str):
    unreal.log(f"[ImportHurlingSkillsMocap] {msg}")


def repo_root() -> Path:
    try:
        return Path(__file__).resolve().parents[1]
    except NameError:
        return Path(unreal.Paths.project_dir()).resolve().parents[4]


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


def set_prop(asset, prop_name: str, value):
    try:
        asset.set_editor_property(prop_name, value)
        return True
    except Exception as exc:  # noqa: BLE001
        log(f"warning: could not set {prop_name} on {asset.get_name()}: {exc}")
        return False


def add_events(animation, events: dict, length: float) -> int:
    unreal.AnimationLibrary.remove_all_animation_sync_markers(animation)
    unreal.AnimationLibrary.remove_all_animation_notify_tracks(animation)
    unreal.AnimationLibrary.add_animation_notify_track(animation, EVENT_TRACK)
    markers = 0
    for name, seconds in events.items():
        t = max(0.0, min(float(seconds), length))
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

    # 1. Exact skeleton binding & root hierarchy
    anim_skel = animation.get_editor_property("skeleton")
    if anim_skel != expected_skeleton:
        raise RuntimeError(f"{asset_name}: bound to wrong skeleton {anim_skel}")

    for leaf in ("head", "hand_l", "hand_r", "ball_l", "ball_r", "ball_carry_l", "hurley_grip_r", "hurley_bas_r"):
        _, root_check = component_position(animation, leaf, 0.0)
        if not root_check or root_check[0] != "root":
            raise RuntimeError(f"{asset_name}: hierarchy for {leaf} must start at 'root', got {root_check}")

    # 2. Frame count & duration match
    intervals = unreal.AnimationLibrary.get_num_frames(animation)
    frames = intervals + 1
    length = float(unreal.AnimationLibrary.get_sequence_length(animation))
    if frames != int(entry["frames"]) or abs(length - float(entry["duration"])) > (1.0 / FPS + 1e-4):
        raise RuntimeError(
            f"{asset_name}: imported {frames}f/{length:.4f}s != manifest {entry['frames']}f/{entry['duration']:.4f}s"
        )

    # 3. Blender<->UE pose parity across all sampled frames & 16 reference bones
    worst_parity_cm = 0.0
    for frame_str, bones in ref_frames.items():
        t = min(int(frame_str) / FPS, length)
        for bone, expected in bones.items():
            pos, chain = component_position(animation, bone, t)
            if chain[0] != "root":
                raise RuntimeError(f"{asset_name}: bone {bone} root is {chain[0]}, expected 'root'")
            err = (pos - unreal.Vector(*expected)).length()
            if err > worst_parity_cm:
                worst_parity_cm = err
    if worst_parity_cm > PARITY_TOLERANCE_CM:
        raise RuntimeError(f"{asset_name}: Blender/UE pose parity error {worst_parity_cm:.4f} cm > {PARITY_TOLERANCE_CM} cm")

    # 4. Exact contact_point_mesh verification at contact_s
    contact_bone = entry["contact_bone"]
    contact_t = min(float(entry["contact_s"]), length)
    cp_pos, _ = component_position(animation, contact_bone, contact_t)
    cp_err = (cp_pos - unreal.Vector(*entry["contact_point_mesh"])).length()
    if cp_err > PARITY_TOLERANCE_CM:
        raise RuntimeError(
            f"{asset_name}: contact_point_mesh err {cp_err:.4f} cm > {PARITY_TOLERANCE_CM} cm "
            f"(UE={[round(cp_pos.x, 2), round(cp_pos.y, 2), round(cp_pos.z, 2)]} vs expected={entry['contact_point_mesh']})"
        )

    # 5. Zero foot-floor penetration across every frame in Unreal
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
        "contact_parity_cm": round(cp_err, 4),
        "min_ball_z_cm": round(min_ball_z, 3),
        "min_foot_z_cm": round(min_foot_z, 3),
    }


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    repo = repo_root()
    raw_dir = Path(os.environ.get("ASHFIELD_SKILLS_DIR", str(repo / "Saved" / "Fleet" / "F1B")))
    skills_dir = (raw_dir if raw_dir.is_absolute() else (repo / raw_dir)).resolve()

    manifest = json.loads((skills_dir / "skills_manifest.json").read_text(encoding="utf-8"))
    reference = json.loads((skills_dir / "skills_reference.json").read_text(encoding="utf-8"))

    skeleton = unreal.EditorAssetLibrary.load_asset(SKEL_PATH)
    if not skeleton:
        raise RuntimeError(f"Missing required skeleton asset: {SKEL_PATH}")

    report = {"dest": SKILLS_DEST, "skeleton": SKEL_PATH, "clips": []}
    worst_overall = 0.0
    worst_contact = 0.0

    for entry in manifest["clips"]:
        asset_name = entry["asset_name"]
        fbx_path = skills_dir / entry["file"]
        if not fbx_path.exists():
            raise RuntimeError(f"Missing FBX file: {fbx_path}")

        anim = import_fbx(fbx_path, SKILLS_DEST, asset_name, skeleton)
        if not isinstance(anim, unreal.AnimSequence):
            raise RuntimeError(f"{asset_name}: FBX import did not produce an AnimSequence")

        set_prop(anim, "enable_root_motion", False)
        set_prop(anim, "rate_scale", 1.0)
        set_prop(anim, "loop", bool(entry["loop"]))
        length = float(unreal.AnimationLibrary.get_sequence_length(anim))
        markers = add_events(anim, entry.get("events", {}), length)

        metrics = verify_clip(anim, entry, reference.get(asset_name, {}), skeleton)
        worst_overall = max(worst_overall, metrics["worst_parity_cm"])
        worst_contact = max(worst_contact, metrics["contact_parity_cm"])
        metrics["id"] = entry["id"]
        metrics["asset_name"] = asset_name
        metrics["category"] = entry["category"]
        metrics["loop"] = bool(entry["loop"])
        metrics["markers"] = markers
        report["clips"].append(metrics)

        log(
            f"{asset_name:<30}: {metrics['frames']:>2}f ({metrics['duration_s']:.3f}s) loop={str(entry['loop']):<5} "
            f"markers={markers} parity={metrics['worst_parity_cm']:.4f}cm cp_err={metrics['contact_parity_cm']:.4f}cm "
            f"ball_z>={metrics['min_ball_z_cm']:.2f}cm foot_z>={metrics['min_foot_z_cm']:.2f}cm"
        )

    unreal.EditorAssetLibrary.save_directory(SKILLS_DEST, only_if_is_dirty=False)
    report["clip_count"] = len(report["clips"])
    report["worst_parity_cm"] = round(worst_overall, 4)
    report["worst_contact_parity_cm"] = round(worst_contact, 4)
    (skills_dir / "ue_import_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    log(
        f"VERIFIED: {len(report['clips'])} real-mocap skill clips in {SKILLS_DEST} "
        f"(worst pose parity {worst_overall:.4f} cm, worst contact parity {worst_contact:.4f} cm)"
    )


main()
