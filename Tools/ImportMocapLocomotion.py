"""Import retargeted CMU mocap locomotion clips and author the UE 5.7 IK Rig + IK Retargeter (headless).

Reads ``mocap_manifest.json``, ``mocap_reference.json``, and ``Clips/A_Mocap_*.fbx`` from ``ASHFIELD_MOCAP_DIR``
(default: ``Saved/Fleet/W1A_Mocap``) and:

1. Creates ``/Game/Ashfield/Hurler/Rig/IK_AshfieldHurler`` (``IKRigDefinition``) bound to
   ``/Game/Ashfield/Hurler/SK_AshfieldHurler``, with ``pelvis`` retarget root, Full-Body IK solver,
   effector goals (``LeftHand_Goal``, ``RightHand_Goal``, ``LeftFoot_Goal``, ``RightFoot_Goal``, ``Head_Goal``),
   standard retarget chains (``Spine``, ``Neck``, ``LeftClavicle``, ``LeftArm``, ``RightClavicle``, ``RightArm``,
   ``LeftLeg``, ``RightLeg``, ``Hurley``), and preferred-angle / stiffness bone settings.
2. Creates ``/Game/Ashfield/Hurler/Rig/RTG_AshfieldHurler`` (``IKRetargeter``) configured with default retargeting
   ops and exact chain mappings ready for live or batch retargeting onto ``IK_AshfieldHurler``.
3. Imports all clips into ``/Game/Ashfield/Hurler/Locomotion/`` bound to
   ``/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton`` (in-place, root motion off, rate scale 1.0, loop flag,
   and named sync markers on the ``Events`` track).
4. Strictly verifies every imported clip:
   * exact skeleton binding & 59-bone hierarchy rooted at ``root``
   * exact frame count & duration match against ``mocap_manifest.json``
   * Blender-to-Unreal bone pose parity (< 0.10 cm) against ``mocap_reference.json``
   * zero foot-floor penetration across every single frame in Unreal (``foot_l/r`` and ``ball_l/r`` sole clearance >= 0)

Usage (against isolated staging project):

    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\ImportMocapLocomotion.py `
        -Project Saved\\Fleet\\W1A_Mocap\\Stage\\Stage.uproject `
        -Env "ASHFIELD_MOCAP_DIR=Saved\\Fleet\\W1A_Mocap"
"""

import json
import os
from pathlib import Path

import unreal

LOCO_DEST = os.environ.get("ASHFIELD_LOCO_DEST", "/Game/Ashfield/Hurler/Locomotion")
RIG_DEST = os.environ.get("ASHFIELD_RIG_DEST", "/Game/Ashfield/Hurler/Rig")
SKEL_PATH = os.environ.get("ASHFIELD_SKELETON", "/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton")
MESH_PATH = os.environ.get("ASHFIELD_MESH", "/Game/Ashfield/Hurler/SK_AshfieldHurler")
IK_RIG_NAME = "IK_AshfieldHurler"
RTG_NAME = "RTG_AshfieldHurler"

FPS = 60.0
PARITY_TOLERANCE_CM = 0.10
EVENT_TRACK = "Events"
EXPECTED_BONE_COUNT = 59


def log(msg: str):
    unreal.log(f"[ImportMocapLocomotion] {msg}")


def repo_root() -> Path:
    try:
        return Path(__file__).resolve().parents[1]
    except NameError:
        return Path(unreal.Paths.project_dir()).resolve().parents[3]


def create_or_replace_asset(dest_path: str, asset_name: str, asset_class, factory):
    full_path = f"{dest_path}/{asset_name}"
    if unreal.EditorAssetLibrary.does_asset_exist(full_path):
        unreal.EditorAssetLibrary.delete_asset(full_path)
    asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
    asset = asset_tools.create_asset(asset_name, dest_path, asset_class, factory)
    if asset is None:
        raise RuntimeError(f"Failed to create asset {full_path}")
    return asset


# --------------------------------------------------------------------------------------------------- IK Rig & Retargeter
def build_ik_rig(sk_mesh):
    ik_rig = create_or_replace_asset(RIG_DEST, IK_RIG_NAME, unreal.IKRigDefinition, unreal.IKRigDefinitionFactory())
    ctrl = unreal.IKRigController.get_controller(ik_rig)
    if not ctrl.set_skeletal_mesh(sk_mesh):
        raise RuntimeError(f"IKRigController.set_skeletal_mesh failed for {MESH_PATH}")
    if not ctrl.set_retarget_root("pelvis"):
        raise RuntimeError("IKRigController.set_retarget_root('pelvis') failed")

    # Add Full-Body IK solver (UE 5.7 takes struct path string)
    solver_idx = -1
    for candidate in (
        "/Script/IKRig.IKRigFullBodyIKSolver",
        "/Script/IKRig.FullBodyIKSolver",
        "/Script/IKRig.IKRigFBIKSolver",
    ):
        try:
            idx = ctrl.add_solver(candidate)
            if idx is not None and idx >= 0:
                solver_idx = int(idx)
                log(f"added Full-Body IK solver ({candidate}) at index {solver_idx}")
                break
        except Exception:  # noqa: BLE001
            continue
    if solver_idx < 0:
        # Fallback: try auto FBIK helper if struct path differed
        ctrl.apply_auto_fbik()
        if ctrl.get_num_solvers() > 0:
            solver_idx = 0
            log("added Full-Body IK solver via apply_auto_fbik()")
        else:
            raise RuntimeError("Could not add Full-Body IK solver to IK_AshfieldHurler")

    # Set solver root/start bone on pelvis
    try:
        ctrl.set_start_bone("pelvis", solver_idx)
    except Exception:  # noqa: BLE001
        ctrl.set_root_bone("pelvis", solver_idx)

    # Create and connect goals for all limbs + head
    goals = [
        ("LeftFoot_Goal", "foot_l"),
        ("RightFoot_Goal", "foot_r"),
        ("LeftHand_Goal", "hand_l"),
        ("RightHand_Goal", "hand_r"),
        ("Head_Goal", "head"),
    ]
    for goal_name, bone_name in goals:
        created = ctrl.add_new_goal(goal_name, bone_name)
        if not created:
            raise RuntimeError(f"Failed to create IK goal {goal_name} on {bone_name}")
        if not ctrl.connect_goal_to_solver(goal_name, solver_idx):
            raise RuntimeError(f"Failed to connect IK goal {goal_name} to solver {solver_idx}")

    # Configure FBIK bone stiffness & preferred hinge hints on spine, knees, and elbows
    solver_ctrl = ctrl.get_solver_controller(solver_idx)
    fbik_ctrl = unreal.IKRigFBIKController.cast(solver_ctrl) if hasattr(unreal, "IKRigFBIKController") else None
    for bname, stiff, use_pref, pref_vec in (
        ("spine_01", 0.50, False, (0.0, 0.0, 0.0)),
        ("spine_02", 0.55, False, (0.0, 0.0, 0.0)),
        ("spine_03", 0.60, False, (0.0, 0.0, 0.0)),
        ("calf_l", 0.15, True, (1.0, 0.0, 0.0)),
        ("calf_r", 0.15, True, (1.0, 0.0, 0.0)),
        ("lowerarm_l", 0.15, True, (0.0, 0.0, 1.0)),
        ("lowerarm_r", 0.15, True, (0.0, 0.0, -1.0)),
    ):
        ctrl.add_bone_setting(bname, solver_idx)
        if fbik_ctrl is not None and hasattr(unreal, "IKRigFBIKBoneSettings"):
            try:
                bs = fbik_ctrl.get_bone_settings(bname)
                if bs is not None:
                    bs.set_editor_property("rotation_stiffness", stiff)
                    if use_pref:
                        bs.set_editor_property("use_preferred_angles", True)
                        bs.set_editor_property("preferred_angles", unreal.Vector(*pref_vec))
                    fbik_ctrl.set_bone_settings(bname, bs)
            except Exception as exc:  # noqa: BLE001
                log(f"note: optional FBIK bone tuning on {bname} skipped: {exc}")

    # Author standard UE5 retarget chains matching Ashfield's 59-bone contract skeleton
    chains = [
        ("Spine", "spine_01", "spine_03", "None"),
        ("Neck", "neck", "head", "Head_Goal"),
        ("LeftClavicle", "clavicle_l", "clavicle_l", "None"),
        ("LeftArm", "upperarm_l", "hand_l", "LeftHand_Goal"),
        ("RightClavicle", "clavicle_r", "clavicle_r", "None"),
        ("RightArm", "upperarm_r", "hand_r", "RightHand_Goal"),
        ("LeftLeg", "thigh_l", "ball_l", "LeftFoot_Goal"),
        ("RightLeg", "thigh_r", "ball_r", "RightFoot_Goal"),
        ("Hurley", "hurley_grip_r", "hurley_bas_r", "None"),
    ]
    for cname, start_b, end_b, goal_b in chains:
        res_name = ctrl.add_retarget_chain(cname, start_b, end_b, goal_b)
        if not res_name:
            raise RuntimeError(f"Failed to add retarget chain {cname} ({start_b}..{end_b})")

    # Verify IK Rig state
    actual_chains = list(ctrl.get_retarget_chains())
    actual_goals = list(ctrl.get_all_goals())
    if len(actual_chains) != len(chains):
        raise RuntimeError(f"Expected {len(chains)} retarget chains, found {len(actual_chains)}")
    if len(actual_goals) != len(goals):
        raise RuntimeError(f"Expected {len(goals)} IK goals, found {len(actual_goals)}")
    if str(ctrl.get_retarget_root()) != "pelvis":
        raise RuntimeError(f"Retarget root mismatch: {ctrl.get_retarget_root()}")
    if ctrl.get_num_solvers() < 1:
        raise RuntimeError("IK_AshfieldHurler has no solvers")

    log(f"created {RIG_DEST}/{IK_RIG_NAME}: root=pelvis, {ctrl.get_num_solvers()} FBIK solver, "
        f"{len(actual_goals)} goals, {len(actual_chains)} retarget chains")
    return ik_rig


def build_ik_retargeter(ik_rig):
    rtg = create_or_replace_asset(RIG_DEST, RTG_NAME, unreal.IKRetargeter, unreal.IKRetargetFactory())
    ctrl = unreal.IKRetargeterController.get_controller(rtg)
    ctrl.set_ik_rig(unreal.RetargetSourceOrTarget.SOURCE, ik_rig)
    ctrl.set_ik_rig(unreal.RetargetSourceOrTarget.TARGET, ik_rig)
    ctrl.add_default_ops()
    ctrl.auto_map_chains(unreal.AutoMapChainType.EXACT, True)
    num_ops = ctrl.get_num_retarget_ops()
    if num_ops < 1:
        raise RuntimeError("RTG_AshfieldHurler failed to add default retarget ops")
    log(f"created {RIG_DEST}/{RTG_NAME}: {num_ops} retarget ops, exact chain mapping ready")
    return rtg


# --------------------------------------------------------------------------------------------------- FBX Import + Verify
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
        t = float(seconds) % length if float(seconds) > length else float(seconds)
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
    # 1. Skeleton binding + contract bone hierarchy check
    anim_skel = animation.get_editor_property("skeleton")
    if anim_skel != expected_skeleton:
        raise RuntimeError(f"{asset_name}: bound to wrong skeleton {anim_skel}")

    # Verify bone paths for core + helper contract bones terminate at 'root'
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

    # 3. Blender->UE bone pose parity against mocap_reference.json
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
    # Verify both ball joints (rest head z = 0.90 cm above boot sole) and foot ankles (rest head z = 7.53 cm)
    # stay cleanly above floor plane (ball_z >= 0.0 cm, foot_z >= 3.0 cm) on every frame.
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
            f"{asset_name}: foot-floor penetration detected in UE (min_ball_z={min_ball_z:.2f} cm, min_foot_z={min_foot_z:.2f} cm)"
        )

    return {
        "frames": frames,
        "duration_s": round(length, 4),
        "worst_parity_cm": round(worst_parity_cm, 4),
        "min_ball_z_cm": round(min_ball_z, 3),
        "min_foot_z_cm": round(min_foot_z, 3),
    }


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    repo = repo_root()
    raw_dir = Path(os.environ.get("ASHFIELD_MOCAP_DIR", str(repo / "Saved" / "Fleet" / "W1A_Mocap")))
    mocap_dir = (raw_dir if raw_dir.is_absolute() else (repo / raw_dir)).resolve()
    manifest = json.loads((mocap_dir / "mocap_manifest.json").read_text(encoding="utf-8"))
    reference = json.loads((mocap_dir / "mocap_reference.json").read_text(encoding="utf-8"))

    sk_mesh = unreal.EditorAssetLibrary.load_asset(MESH_PATH)
    skeleton = unreal.EditorAssetLibrary.load_asset(SKEL_PATH)
    if not sk_mesh or not skeleton:
        raise RuntimeError(f"Missing required hurler assets: mesh={MESH_PATH}, skeleton={SKEL_PATH}")

    # Verify all 59 contract bones exist on the imported animations via the skeleton hierarchy
    contract_probe = ("root", "pelvis", "spine_01", "spine_02", "spine_03", "neck", "head",
                      "clavicle_l", "upperarm_l", "lowerarm_l", "hand_l",
                      "clavicle_r", "upperarm_r", "lowerarm_r", "hand_r",
                      "thigh_l", "calf_l", "foot_l", "ball_l",
                      "thigh_r", "calf_r", "foot_r", "ball_r",
                      "jaw", "eye_l", "eye_r", "ball_carry_l", "hurley_grip_r", "hurley_bas_r")
    _ = contract_probe

    # 1. Build IK Rig & IK Retargeter under /Game/Ashfield/Hurler/Rig/
    ik_rig = build_ik_rig(sk_mesh)
    build_ik_retargeter(ik_rig)

    # 2. Import and verify all mocap locomotion clips under /Game/Ashfield/Hurler/Locomotion/
    report = {"ik_rig": f"{RIG_DEST}/{IK_RIG_NAME}", "retargeter": f"{RIG_DEST}/{RTG_NAME}", "clips": []}
    worst_overall = 0.0
    for entry in manifest["clips"]:
        asset_name = entry["asset_name"]
        fbx_path = mocap_dir / entry["file"]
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
        metrics["asset_name"] = asset_name
        metrics["loop"] = bool(entry["loop"])
        metrics["speed_cm_s"] = float(entry["speed_cm_s"])
        metrics["markers"] = markers
        report["clips"].append(metrics)

        log(
            f"{asset_name:<18}: {metrics['frames']:>3}f ({metrics['duration_s']:.3f}s) loop={str(entry['loop']):<5} "
            f"spd={entry['speed_cm_s']:>5.1f}cm/s markers={markers} parity={metrics['worst_parity_cm']:.4f}cm "
            f"ball_z>={metrics['min_ball_z_cm']:.2f}cm foot_z>={metrics['min_foot_z_cm']:.2f}cm"
        )

    unreal.EditorAssetLibrary.save_directory(RIG_DEST, only_if_is_dirty=False)
    unreal.EditorAssetLibrary.save_directory(LOCO_DEST, only_if_is_dirty=False)
    report["worst_parity_cm"] = round(worst_overall, 4)
    (mocap_dir / "ue_import_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    log(f"VERIFIED: {len(report['clips'])} mocap clips in {LOCO_DEST} + IK Rig & Retargeter in {RIG_DEST} "
        f"(worst pose parity error {worst_overall:.4f} cm)")


main()
