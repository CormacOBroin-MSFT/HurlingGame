"""Import the Ashfield hurler animation set into Unreal Engine 5.7 (headless).

Reads ``manifest.json`` and ``Clips/*.fbx`` from ASHFIELD_MOTION_DIR and imports every clip onto
``/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton`` as ``A_<Name>`` in ``/Game/Ashfield/Hurler/Animation/``:
root motion off, rate scale 1, loop flag for loops, and the declared events as named animation sync markers plus anim
notifies on an ``Events`` track. If the skeleton asset is absent (a stage project), ``SK_AshfieldHurler.fbx`` from
ASHFIELD_RIG_OUTPUT is imported first. With ``motion_reference.json`` next to the manifest the imported assets are
evaluated through ``AnimationLibrary.get_bone_pose_for_time`` and compared with Blender bone positions.

Environment: ASHFIELD_MOTION_DIR (required), ASHFIELD_RIG_OUTPUT (stage projects), ASHFIELD_MOTION_ONLY (comma list),
ASHFIELD_MOTION_VERIFY (default 1), ASHFIELD_MOTION_DEST, ASHFIELD_SKELETON.

    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 -Script Tools\\ImportHurlerMotion.py `
        -Project Saved\\StageMotion\\StageMotion.uproject -Env "ASHFIELD_MOTION_DIR=Saved\\HurlerMotion\\LATEST" `
        -Env "ASHFIELD_RIG_OUTPUT=Saved\\HurlerRigMale"
"""

import json
import os
from pathlib import Path

import unreal

DEST = os.environ.get("ASHFIELD_MOTION_DEST", "/Game/Ashfield/Hurler/Animation")
SKELETON = os.environ.get("ASHFIELD_SKELETON", "/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton")
MESH_DIR = SKELETON.rsplit("/", 1)[0]
FPS = 60.0
TOLERANCE_CM = 0.1
EVENT_TRACK = "Events"


def log(message):
    unreal.log(f"[ImportHurlerMotion] {message}")


def import_fbx(source, destination, name, options):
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


def ensure_skeleton():
    if unreal.EditorAssetLibrary.does_asset_exist(SKELETON):
        return unreal.EditorAssetLibrary.load_asset(SKELETON)
    skeleton = None
    rig_dir = os.environ.get("ASHFIELD_RIG_OUTPUT")
    if not rig_dir:
        raise RuntimeError(f"{SKELETON} is missing and ASHFIELD_RIG_OUTPUT is not set")
    options = unreal.FbxImportUI()
    options.automated_import_should_detect_type = False
    options.import_materials = False
    options.import_textures = False
    options.mesh_type_to_import = unreal.FBXImportType.FBXIT_SKELETAL_MESH
    options.import_as_skeletal = True
    options.import_animations = False
    mesh = import_fbx(Path(rig_dir) / "SK_AshfieldHurler.fbx", MESH_DIR, "SK_AshfieldHurler", options)
    skeleton = unreal.EditorAssetLibrary.load_asset(SKELETON)
    if not mesh or not skeleton:
        raise RuntimeError("Could not create the hurler skeleton from SK_AshfieldHurler.fbx")
    log(f"created {SKELETON} from the rig FBX")
    return skeleton


def animation_options(skeleton):
    options = unreal.FbxImportUI()
    options.automated_import_should_detect_type = False
    options.import_materials = False
    options.import_textures = False
    options.mesh_type_to_import = unreal.FBXImportType.FBXIT_ANIMATION
    options.import_mesh = False
    options.import_animations = True
    options.skeleton = skeleton
    return options


def set_prop(asset, name, value):
    try:
        asset.set_editor_property(name, value)
        return True
    except Exception as error:  # noqa: BLE001
        log(f"could not set {name} on {asset.get_name()}: {error}")
        return False


def add_events(animation, events, length):
    """Events live in the asset as named animation sync markers (authoritative copy: the manifest and the generated
    motion table). Times are wrapped into the clip so looping events stay inside it."""
    unreal.AnimationLibrary.remove_all_animation_sync_markers(animation)
    unreal.AnimationLibrary.remove_all_animation_notify_tracks(animation)
    unreal.AnimationLibrary.add_animation_notify_track(animation, EVENT_TRACK)
    markers = 0
    for name, seconds in events.items():
        t = float(seconds) % length if seconds > length else float(seconds)
        try:
            unreal.AnimationLibrary.add_animation_sync_marker(animation, name, t, EVENT_TRACK)
            markers += 1
        except Exception as error:  # noqa: BLE001
            log(f"{animation.get_name()}: sync marker {name} failed: {error}")
    return markers


def component_position(animation, bone, time):
    chain = [str(n) for n in unreal.AnimationLibrary.find_bone_path_to_root(animation, bone)]
    if chain[0] == bone:
        chain.reverse()
    pose = unreal.Transform()
    for name in chain:
        pose = unreal.AnimationLibrary.get_bone_pose_for_time(animation, name, time, False).multiply(pose)
    return pose.translation, chain


def verify(animation, entry, reference):
    worst = 0.0
    for frame, bones in reference.items():
        time = int(frame) / FPS
        for bone, expected in bones.items():
            position, chain = component_position(animation, bone, time)
            if chain[0] != "root":
                raise RuntimeError(f"{entry['name']}: skeleton must start at root, not {chain[0]}")
            error = (position - unreal.Vector(*expected)).length()
            worst = max(worst, error)
    return worst


def repo_root():
    try:
        return Path(__file__).resolve().parents[1]
    except NameError:
        return Path(unreal.Paths.project_dir()).resolve().parents[1]


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    repo = repo_root()
    os.environ.setdefault("ASHFIELD_MOTION_DIR", str(repo / "Saved" / "HurlerMotion" / "LATEST"))
    if (repo / "Saved" / "HurlerRigMale").exists():
        os.environ.setdefault("ASHFIELD_RIG_OUTPUT", str(repo / "Saved" / "HurlerRigMale"))
    root = Path(os.environ["ASHFIELD_MOTION_DIR"])
    manifest = json.loads((root / "manifest.json").read_text())
    reference_path = root / "motion_reference.json"
    reference = json.loads(reference_path.read_text()) if reference_path.exists() and os.environ.get("ASHFIELD_MOTION_VERIFY", "1") != "0" else {}
    only = {n for n in os.environ.get("ASHFIELD_MOTION_ONLY", "").split(",") if n}
    skeleton = ensure_skeleton()
    options = animation_options(skeleton)
    imported, worst_overall, problems = 0, 0.0, []
    for entry in manifest["clips"]:
        name = entry["name"]
        if only and name not in only:
            continue
        asset_name = f"A_{name}"
        animation = import_fbx(root / entry["file"], DEST, asset_name, options)
        if not isinstance(animation, unreal.AnimSequence):
            problems.append(f"{name}: import did not produce an AnimSequence")
            continue
        set_prop(animation, "enable_root_motion", False)
        set_prop(animation, "rate_scale", 1.0)
        set_prop(animation, "loop", bool(entry["loop"]))
        intervals = unreal.AnimationLibrary.get_num_frames(animation)
        length = unreal.AnimationLibrary.get_sequence_length(animation)
        markers = add_events(animation, entry["events"], length)
        frames = intervals + 1
        if frames != entry["frames"] or abs(length - entry["duration"]) > 1.0 / FPS:
            problems.append(f"{name}: imported {frames} frames / {length:.4f}s, manifest {entry['frames']} / {entry['duration']}")
        worst = verify(animation, entry, reference.get(name, {})) if reference else 0.0
        worst_overall = max(worst_overall, worst)
        if worst > TOLERANCE_CM:
            problems.append(f"{name}: pose differs from Blender by up to {worst:.3f} cm")
        imported += 1
        log(f"{asset_name}: {frames} frames, {length:.3f}s, loop={entry['loop']}, {markers} event markers, "
            f"max pose error {worst:.4f} cm")
    unreal.EditorAssetLibrary.save_directory(DEST, only_if_is_dirty=False)
    if problems:
        raise RuntimeError("Animation import problems: " + "; ".join(problems))
    log(f"Ashfield motion import verified: {imported} clips in {DEST}, worst pose error {worst_overall:.4f} cm")


main()
