"""Phase 2.5 — Author IKRig_AshfieldHurler_Legacy + RTG_Legacy_to_UE5 and batch-retarget legacy clips to UE5.

Runs headlessly in UE 5.8 Python inside an isolated staging project via ``Tools/Invoke-UnrealPython.ps1``:

    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\RetargetLegacyToUE5.py `
        -Project Saved\\Fleet\\W2B\\S\\Stage.uproject `
        -Engine "C:\\Program Files\\Epic Games\\UE_5.9"

What this script does:
1. Audits all authored AnimSequences under ``/Game/Ashfield/Hurler/Animation`` (57 gameplay/action/keeper clips)
   and ``/Game/Ashfield/Hurler/Skills`` (31 ``A_Skill_*`` clips). Explicitly excludes ``/Game/Ashfield/Hurler/Locomotion``
   (old CMU ``A_MM_*`` / ``A_Mocap_*`` clips replaced natively by GASP on the UE5 skeleton).
2. Authors ``/Game/Ashfield/Anim/Retarget/IKRig_AshfieldHurler_Legacy`` on ``/Game/Ashfield/Hurler/SK_AshfieldHurler``
   (59-bone ``SK_AshfieldHurler_Skeleton``) with exact Section 2.5 chains matching ``IK_UEFN_Mannequin`` 1:1
   (retarget root ``pelvis``; ``Spine`` 3->5, ``Neck`` 1->2, ``Head``, ``Left/RightClavicle``, ``Left/RightArm``,
   ``Left/RightLeg`` + ``Left/RightToe`` with Full-Body IK goals, and all 5 finger chains per hand). Explicitly
   excludes ``ball_carry_l``, ``hurley_grip_r``, ``hurley_bas_r``, ``jaw``, ``eye_l``, and ``eye_r`` from all chains.
3. Authors ``/Game/Ashfield/Anim/Retarget/RTG_Legacy_to_UE5`` targeting GASP's existing read-only
   ``/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Rigs/IK_UEFN_Mannequin`` (``SKM_UEFN_Mannequin``), with
   pelvis-height-scaled source motion (``Scale Source``), matched A-pose rest poses, FK+IK goals enabled on legs and
   arms, explicit ``root``->``root`` Root Motion op configuration, curve remapping, and ``ik_foot_*``/``ik_hand_*``
   bone pinning.
4. Batch-retargets all audited Action clips to ``/Game/Ashfield/Anim/UE5/Actions/A_UE5_<OrigName>`` and all Skill
   clips to ``/Game/Ashfield/Anim/UE5/Skills/A_UE5_<OrigName>``.
5. Applies a smooth per-frame rigid-bone clavicle protraction + closed-form 2-bone arm IK contact refinement pass
   (zero bone stretching; exact retargeted hand world orientation preserved; quaternion hemisphere continuity enforced;
   ``ik_hand_*`` re-pinned) to eliminate reach shortfalls caused by ``IK_UEFN_Mannequin``'s read-only 0.95 clavicle
   stiffness and ``lowerarm_r`` X/Y lock.
6. Validates contact-frame ``hand_l``/``hand_r`` accuracy (<= 3.0 cm tolerance accounting for pelvis height ratio),
   pelvis tracking, rigid bone lengths, frame-to-frame smoothness, sync-marker preservation, and foot-floor clearance
   across all 88 clips, writing ``Saved/Phase25/retarget_contact_report.json``.
"""

from __future__ import annotations

import json
import math
import os
from pathlib import Path

import unreal

# --------------------------------------------------------------------------------------------------- Paths & Contract
LEGACY_MESH_PATH = "/Game/Ashfield/Hurler/SK_AshfieldHurler"
UEFN_MESH_PATH = "/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin"
UEFN_IK_RIG_PATH = "/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Rigs/IK_UEFN_Mannequin"

RETARGET_DEST = "/Game/Ashfield/Anim/Retarget"
LEGACY_IK_RIG_NAME = "IKRig_AshfieldHurler_Legacy"
RETARGETER_NAME = "RTG_Legacy_to_UE5"

SRC_ACTIONS_DIR = "/Game/Ashfield/Hurler/Animation"
SRC_SKILLS_DIR = "/Game/Ashfield/Hurler/Skills"
DST_ACTIONS_DIR = "/Game/Ashfield/Anim/UE5/Actions"
DST_SKILLS_DIR = "/Game/Ashfield/Anim/UE5/Skills"

CONTACT_TOLERANCE_CM = 3.0
FOOT_FLOOR_MIN_Z_CM = -0.5
MAX_CLAVICLE_PROTRACTION_DEG = 26.0
ARM_REACH_MARGIN = 0.996

# Helper / face bones that MUST be excluded from every retarget chain so they stay clean children of their parents.
EXCLUDED_BONES = (
    "ball_carry_l",
    "hurley_grip_r",
    "hurley_bas_r",
    "jaw",
    "eye_l",
    "eye_r",
)

# Exact Section 2.5 chains on SK_AshfieldHurler_Skeleton, named 1:1 with IK_UEFN_Mannequin.
# Note: IK_UEFN_Mannequin splits legs into LeftLeg/RightLeg (thigh -> foot with LeftFootIK/RightFootIK)
# plus LeftToe/RightToe (ball -> ball), so matching that exact split retargets thigh -> ball cleanly 1:1.
LEGACY_CHAINS = (
    ("Root", "root", "root", "None"),
    ("Spine", "spine_01", "spine_03", "None"),
    ("Neck", "neck", "neck", "None"),
    ("Head", "head", "head", "None"),
    ("LeftClavicle", "clavicle_l", "clavicle_l", "None"),
    ("RightClavicle", "clavicle_r", "clavicle_r", "None"),
    ("LeftArm", "upperarm_l", "hand_l", "LeftHandIK"),
    ("RightArm", "upperarm_r", "hand_r", "RightHandIK"),
    ("LeftLeg", "thigh_l", "foot_l", "LeftFootIK"),
    ("RightLeg", "thigh_r", "foot_r", "RightFootIK"),
    ("LeftToe", "ball_l", "ball_l", "None"),
    ("RightToe", "ball_r", "ball_r", "None"),
    ("LeftThumb", "thumb_01_l", "thumb_03_l", "None"),
    ("LeftIndex", "index_01_l", "index_03_l", "None"),
    ("LeftMiddle", "middle_01_l", "middle_03_l", "None"),
    ("LeftRing", "ring_01_l", "ring_03_l", "None"),
    ("LeftPinky", "pinky_01_l", "pinky_03_l", "None"),
    ("RightThumb", "thumb_01_r", "thumb_03_r", "None"),
    ("RightIndex", "index_01_r", "index_03_r", "None"),
    ("RightMiddle", "middle_01_r", "middle_03_r", "None"),
    ("RightRing", "ring_01_r", "ring_03_r", "None"),
    ("RightPinky", "pinky_01_r", "pinky_03_r", "None"),
)

LEGACY_GOALS = (
    ("LeftFootIK", "foot_l"),
    ("RightFootIK", "foot_r"),
    ("LeftHandIK", "hand_l"),
    ("RightHandIK", "hand_r"),
)

# Keywords identifying key hurling gameplay contact clips for strict <= 3.0 cm contact validation.
CONTACT_CLIP_KEYWORDS = (
    "solo",
    "strike",
    "scoop",
    "jab",
    "roll",
    "pickup",
    "catch",
    "receive",
    "hit",
    "hand_pass",
    "handpass",
    "keeper",
    "hook",
    "block",
    "tackle",
    "shoulder",
    "nudge",
    "jostle",
    "feint",
)

CONTACT_MARKER_NAMES = frozenset({
    "contact",
    "catch",
    "scoop",
    "balance",
    "tap",
    "impact",
    "parry",
    "block",
    "dummy_peak",
})


def log(msg: str) -> None:
    unreal.log(f"[RetargetLegacyToUE5] {msg}")


def log_warn(msg: str) -> None:
    unreal.log_warning(f"[RetargetLegacyToUE5] {msg}")


def repo_root() -> Path:
    try:
        return Path(__file__).resolve().parents[1]
    except NameError:
        return Path(unreal.Paths.project_dir()).resolve().parents[3]


def create_or_replace_asset(dest_path: str, asset_name: str, asset_class, factory):
    full_path = f"{dest_path}/{asset_name}"
    if unreal.EditorAssetLibrary.does_asset_exist(full_path):
        unreal.EditorAssetLibrary.delete_asset(full_path)
        unreal.SystemLibrary.collect_garbage()
    if unreal.EditorAssetLibrary.does_asset_exist(full_path):
        existing = unreal.EditorAssetLibrary.load_asset(full_path)
        if isinstance(existing, asset_class):
            return existing
    asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(asset_name, dest_path, asset_class, factory)
    if asset is None:
        existing = unreal.EditorAssetLibrary.load_asset(full_path)
        if isinstance(existing, asset_class):
            return existing
        raise RuntimeError(f"Failed to create asset {full_path}")
    return asset


def collect_mesh_bones(mesh) -> list[str]:
    bones: list[str] = []
    visited: set[str] = set()

    def walk(bname: str) -> None:
        if bname in visited:
            return
        visited.add(bname)
        bones.append(bname)
        for child in mesh.get_bone_children(bname):
            walk(str(child))

    walk("root")
    return bones


def component_transform(anim, bone: str, time: float) -> unreal.Transform:
    chain = [str(n) for n in unreal.AnimationLibrary.find_bone_path_to_root(anim, bone)]
    if chain and chain[0] == bone:
        chain.reverse()
    pose = unreal.Transform()
    for name in chain:
        pose = unreal.AnimationLibrary.get_bone_pose_for_time(anim, name, time, False).multiply(pose)
    return pose


def component_transform_at_frame(anim, chain: list[str], frame: int) -> unreal.Transform:
    pose = unreal.Transform()
    for name in chain:
        pose = unreal.AnimationLibrary.get_bone_pose_for_frame(anim, name, frame, False).multiply(pose)
    return pose


def v_unit(v: unreal.Vector) -> unreal.Vector:
    n = float(v.length())
    if n < 1e-8:
        return unreal.Vector(0.0, 0.0, 1.0)
    return v * (1.0 / n)


def v_dot(a: unreal.Vector, b: unreal.Vector) -> float:
    return float(a.x * b.x + a.y * b.y + a.z * b.z)


def v_cross(a: unreal.Vector, b: unreal.Vector) -> unreal.Vector:
    return unreal.Vector(
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    )


def q_mul(a: unreal.Quat, b: unreal.Quat) -> unreal.Quat:
    q = unreal.Quat(
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
    )
    q.normalize()
    return q


def q_inv(q: unreal.Quat) -> unreal.Quat:
    inv = unreal.Quat(-q.x, -q.y, -q.z, q.w)
    inv.normalize()
    return inv


def q_dot(a: unreal.Quat, b: unreal.Quat) -> float:
    return float(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w)


def q_axis_angle(axis: unreal.Vector, rad: float) -> unreal.Quat:
    u = v_unit(axis)
    half = 0.5 * rad
    s = math.sin(half)
    q = unreal.Quat(u.x * s, u.y * s, u.z * s, math.cos(half))
    q.normalize()
    return q


def q_shortest_arc(u_from: unreal.Vector, u_to: unreal.Vector) -> unreal.Quat:
    a = v_unit(u_from)
    b = v_unit(u_to)
    d = max(-1.0, min(1.0, v_dot(a, b)))
    if d > 0.999999:
        return unreal.Quat(0.0, 0.0, 0.0, 1.0)
    if d < -0.999999:
        orth = v_cross(a, unreal.Vector(0.0, 0.0, 1.0))
        if orth.length() < 1e-4:
            orth = v_cross(a, unreal.Vector(1.0, 0.0, 0.0))
        return q_axis_angle(orth, math.pi)
    c = v_cross(a, b)
    ang = math.acos(d)
    return q_axis_angle(c, ang)


def ensure_quat_continuity(quats: list[unreal.Quat]) -> list[unreal.Quat]:
    if not quats:
        return quats
    out = [quats[0]]
    for q in quats[1:]:
        if q_dot(out[-1], q) < 0.0:
            out.append(unreal.Quat(-q.x, -q.y, -q.z, -q.w))
        else:
            out.append(q)
    return out


def is_contact_clip(clip_name: str) -> bool:
    low = clip_name.lower()
    return any(kw in low for kw in CONTACT_CLIP_KEYWORDS)


def audit_source_clips(folder: str) -> list[unreal.AssetData]:
    paths = sorted(unreal.EditorAssetLibrary.list_assets(folder, recursive=True, include_folder=False))
    result: list[unreal.AssetData] = []
    for path in paths:
        ad = unreal.EditorAssetLibrary.find_asset_data(path)
        if not ad or str(ad.asset_class_path.asset_name) != "AnimSequence":
            continue
        result.append(ad)
    return result


# --------------------------------------------------------------------------------------------------- IK Rig Authoring
def build_legacy_ik_rig(legacy_mesh):
    bones = collect_mesh_bones(legacy_mesh)
    bone_set = set(bones)
    if len(bones) != 59:
        log_warn(f"Expected 59 bones on SK_AshfieldHurler, found {len(bones)}")

    # Verify every chain start/end bone exists before authoring.
    for cname, start_b, end_b, _ in LEGACY_CHAINS:
        if start_b not in bone_set or end_b not in bone_set:
            raise RuntimeError(f"Chain {cname} references missing bone(s): {start_b} -> {end_b}")
    for ex_b in EXCLUDED_BONES:
        if ex_b not in bone_set:
            raise RuntimeError(f"Expected excluded helper bone missing on skeleton: {ex_b}")

    ik_rig = create_or_replace_asset(
        RETARGET_DEST, LEGACY_IK_RIG_NAME, unreal.IKRigDefinition, unreal.IKRigDefinitionFactory()
    )
    ctrl = unreal.IKRigController.get_controller(ik_rig)
    # Clear any existing state if reusing an existing asset
    for chain in list(ctrl.get_retarget_chains()):
        ctrl.remove_retarget_chain(str(chain.chain_name))
    for goal in list(ctrl.get_all_goals()):
        ctrl.remove_goal(str(goal.goal_name))
    while ctrl.get_num_solvers() > 0:
        ctrl.remove_solver(0)
    if not ctrl.set_skeletal_mesh(legacy_mesh):
        raise RuntimeError(f"set_skeletal_mesh failed for {LEGACY_MESH_PATH}")
    if not ctrl.set_retarget_root("pelvis"):
        raise RuntimeError("set_retarget_root('pelvis') failed")

    # Add Full-Body IK solver rooted at pelvis
    solver_idx = -1
    for candidate in (
        "/Script/IKRig.IKRigFBIKSolver",
        "/Script/IKRig.IKRigFullBodyIKSolver",
        "/Script/IKRig.FullBodyIKSolver",
    ):
        try:
            idx = ctrl.add_solver(candidate)
            if idx is not None and int(idx) >= 0:
                solver_idx = int(idx)
                break
        except Exception:  # noqa: BLE001
            continue
    if solver_idx < 0:
        ctrl.apply_auto_fbik()
        if ctrl.get_num_solvers() < 1:
            raise RuntimeError("Failed to add Full-Body IK solver to IKRig_AshfieldHurler_Legacy")
        solver_idx = 0

    try:
        ctrl.set_start_bone("pelvis", solver_idx)
    except Exception:  # noqa: BLE001
        ctrl.set_root_bone("pelvis", solver_idx)

    # Exclude non-retargeted gameplay/face helper bones from solver & verify they are absent from all chains
    for ex_b in EXCLUDED_BONES:
        try:
            ctrl.set_bone_excluded(ex_b, True)
        except Exception as exc:  # noqa: BLE001
            log_warn(f"set_bone_excluded({ex_b}) note: {exc}")

    # Create and connect limb goals
    for goal_name, bone_name in LEGACY_GOALS:
        if not ctrl.add_new_goal(goal_name, bone_name):
            raise RuntimeError(f"Failed to add IK goal {goal_name} on {bone_name}")
        if not ctrl.connect_goal_to_solver(goal_name, solver_idx):
            raise RuntimeError(f"Failed to connect IK goal {goal_name} to solver {solver_idx}")

    # Add all exact retarget chains
    for cname, start_b, end_b, goal_name in LEGACY_CHAINS:
        added = ctrl.add_retarget_chain(cname, start_b, end_b, goal_name)
        if not added:
            raise RuntimeError(f"Failed to add retarget chain {cname} ({start_b} -> {end_b})")

    # Verify excluded bones never appear in any chain
    excluded_set = set(EXCLUDED_BONES)
    for chain in ctrl.get_retarget_chains():
        cname = str(chain.chain_name)
        sb = str(ctrl.get_retarget_chain_start_bone(cname))
        eb = str(ctrl.get_retarget_chain_end_bone(cname))
        if sb in excluded_set or eb in excluded_set:
            raise RuntimeError(f"Excluded bone leaked into chain {cname}: {sb} -> {eb}")

    pelvis_z = float(ctrl.get_ref_pose_transform_of_bone("pelvis").translation.z)
    log(
        f"Authored {RETARGET_DEST}/{LEGACY_IK_RIG_NAME}: 59 bones, retarget_root=pelvis (z={pelvis_z:.3f} cm), "
        f"{len(LEGACY_GOALS)} FBIK goals, {len(LEGACY_CHAINS)} chains, {len(EXCLUDED_BONES)} excluded helper bones"
    )
    return ik_rig, pelvis_z


# --------------------------------------------------------------------------------------------------- Retargeter
def build_retargeter(legacy_ik_rig, uefn_ik_rig, pel_ratio: float):
    rtg = create_or_replace_asset(RETARGET_DEST, RETARGETER_NAME, unreal.IKRetargeter, unreal.IKRetargetFactory())
    rc = unreal.IKRetargeterController.get_controller(rtg)
    rc.remove_all_ops()
    rc.set_ik_rig(unreal.RetargetSourceOrTarget.SOURCE, legacy_ik_rig)
    rc.set_ik_rig(unreal.RetargetSourceOrTarget.TARGET, uefn_ik_rig)

    # Op stack:
    #   Scale Source (pelvis height ratio) -> Pelvis Motion -> FK Chains
    #   -> Run IK Rig (with Retarget IK Goals + Blend to Source) -> Root Motion -> Remap Curves -> Pin Bones
    rc.add_default_ops()
    ss_idx = rc.add_retarget_op("/Script/IKRig.IKRetargetScaleSourceOp")
    rc.move_retarget_op_in_stack(ss_idx, 0)
    rc.add_retarget_op("/Script/IKRig.IKRetargetIKChainsOp")
    rc.add_retarget_op("/Script/IKRig.IKRetargetBlendToSourceOp")
    rc.add_retarget_op("/Script/IKRig.IKRetargetPinBoneOp")

    # Map all matching chains 1:1 and auto-align target A-pose to source A-pose
    rc.auto_map_chains(unreal.AutoMapChainType.EXACT, True)
    rc.auto_align_all_bones(unreal.RetargetSourceOrTarget.TARGET, unreal.RetargetAutoAlignMethod.CHAIN_TO_CHAIN)

    # 0. Scale Source by exact pelvis height ratio (UEFN 93.12 cm / Legacy 98.45 cm)
    ss_ctrl = rc.get_op_controller(rc.get_index_of_op_by_name("Scale Source"))
    ss_set = ss_ctrl.get_settings()
    ss_set.set_editor_property("source_scale_factor", pel_ratio)
    ss_ctrl.set_settings(ss_set)

    # 1. Pelvis Motion: pelvis-height-scaled translation, explicit pelvis bones
    pm_idx = rc.get_index_of_op_by_name("Pelvis Motion")
    pm_ctrl = rc.get_op_controller(pm_idx)
    pm_ctrl.set_source_pelvis_bone("pelvis")
    pm_ctrl.set_target_pelvis_bone("pelvis")
    pm_set = pm_ctrl.get_settings()
    pm_set.set_editor_property("rotation_alpha", 1.0)
    pm_set.set_editor_property("translation_alpha", 1.0)
    pm_set.set_editor_property("scale_horizontal", 1.0)
    pm_set.set_editor_property("scale_vertical", 1.0)
    pm_set.set_editor_property("affect_ik_horizontal", 0.0)
    pm_set.set_editor_property("affect_ik_vertical", 0.0)
    pm_ctrl.set_settings(pm_set)

    # 2. FK Chains: Spine (3->5) and Neck (1->2) interpolated, limbs & fingers FK enabled, metacarpals left at rest
    fk_idx = rc.get_index_of_op_by_name("FK Chains")
    fk_ctrl = rc.get_op_controller(fk_idx)
    fk_set = fk_ctrl.get_settings()
    fk_chains = list(fk_set.get_editor_property("chains_to_retarget"))
    for ch in fk_chains:
        tname = str(ch.get_editor_property("target_chain_name"))
        if tname.endswith("Metacarpal"):
            ch.set_editor_property("enable_fk", False)
        else:
            ch.set_editor_property("enable_fk", True)
            ch.set_editor_property("rotation_mode", unreal.FKChainRotationMode.INTERPOLATED)
            ch.set_editor_property("rotation_alpha", 1.0)
            ch.set_editor_property("translation_mode", unreal.FKChainTranslationMode.NONE)
    fk_set.set_editor_property("chains_to_retarget", fk_chains)
    fk_ctrl.set_settings(fk_set)

    # 3. Retarget IK Goals: enable IK on LeftLeg, RightLeg, LeftArm, RightArm
    ik_idx = rc.get_index_of_op_by_name("Retarget IK Goals")
    ik_ctrl = rc.get_op_controller(ik_idx)
    ik_set = ik_ctrl.get_settings()
    ik_chains = list(ik_set.get_editor_property("chains_to_retarget"))
    for ch in ik_chains:
        ch.set_editor_property("enable_ik", True)
    ik_set.set_editor_property("chains_to_retarget", ik_chains)
    ik_ctrl.set_settings(ik_set)

    # 4. Blend to Source: track pelvis-scaled source limb effector positions
    b_idx = rc.get_index_of_op_by_name("Blend to Source")
    b_ctrl = rc.get_op_controller(b_idx)
    b_set = b_ctrl.get_settings()
    b_chains = list(b_set.get_editor_property("chains"))
    for ch in b_chains:
        ch.set_editor_property("blend_to_source", 1.0)
        ch.set_editor_property("translation_alpha", 1.0)
        ch.set_editor_property("rotation_alpha", 0.0)
    b_set.set_editor_property("chains", b_chains)
    b_ctrl.set_settings(b_set)

    # 5. Run IK Rig: full IK position & rotation authority on legs & arms
    run_idx = rc.get_index_of_op_by_name("Run IK Rig")
    run_ctrl = rc.get_op_controller(run_idx)
    run_set = run_ctrl.get_settings()
    run_chains = list(run_set.get_editor_property("chains"))
    for ch in run_chains:
        ch.set_editor_property("enable_ik", True)
        ch.set_editor_property("chain_position_alpha", 1.0)
        ch.set_editor_property("chain_rotation_alpha", 1.0)
    run_set.set_editor_property("chains", run_chains)
    run_ctrl.set_settings(run_set)

    # 6. Root Motion: CRITICAL — fix UE 5.8 default where target_root_bone defaults to 'pelvis'
    rm_idx = rc.get_index_of_op_by_name("Root Motion")
    rm_ctrl = rc.get_op_controller(rm_idx)
    rm_ctrl.set_source_root_bone("root")
    rm_ctrl.set_target_root_bone("root")
    rm_ctrl.set_target_pelvis_bone("pelvis")

    # 7. Pin Bones: keep GASP's ik_foot_* and ik_hand_* virtual/IK bones tracking target deform bones
    pin_idx = rc.get_index_of_op_by_name("Pin Bones")
    if pin_idx >= 0:
        pin_ctrl = rc.get_op_controller(pin_idx)
        pin_set = pin_ctrl.get_settings()
        pin_set.set_editor_property("skeleton_to_copy_from", unreal.RetargetSourceOrTarget.TARGET)
        pin_set.set_editor_property("translation_mode", unreal.PinBoneTranslationMode.COPY_GLOBAL_POSITION)
        pin_set.set_editor_property("rotation_mode", unreal.PinBoneRotationMode.COPY_GLOBAL_ROTATION)
        pin_ctrl.set_settings(pin_set)
        pin_ctrl.clear_all_bone_pairs()
        pin_doc = str(getattr(pin_ctrl.set_bone_pair, "__doc__", ""))
        copy_to_first = "bone_to_copy_to, bone_to_copy_from" in pin_doc
        pairs = (
            ("foot_l", "ik_foot_l"),
            ("foot_r", "ik_foot_r"),
            ("hand_r", "ik_hand_gun"),
            ("hand_r", "ik_hand_r"),
            ("hand_l", "ik_hand_l"),
        )
        for src_b, dst_b in pairs:
            if copy_to_first:
                pin_ctrl.set_bone_pair(dst_b, src_b)
            else:
                pin_ctrl.set_bone_pair(src_b, dst_b)

    mapped_count = 0
    uefn_ctrl = unreal.IKRigController.get_controller(uefn_ik_rig)
    for chain in uefn_ctrl.get_retarget_chains():
        tname = str(chain.chain_name)
        if str(rc.get_source_chain(tname)) != "None":
            mapped_count += 1

    log(
        f"Authored {RETARGET_DEST}/{RETARGETER_NAME}: {rc.get_num_retarget_ops()} ops, "
        f"{mapped_count} mapped chains, pel_ratio={pel_ratio:.5f}"
    )
    return rtg


# --------------------------------------------------------------------------------------------------- Batch Retarget
def run_batch(asset_datas: list, legacy_mesh, uefn_mesh, rtg, target_path: str) -> list:
    if not asset_datas:
        return []
    # Prefer UE 5.8's non-deprecated run_batch_retarget(IKRetargetBatchOperationInputs), with duplicate_and_retarget fallback
    if hasattr(unreal.IKRetargetBatchOperation, "run_batch_retarget"):
        inp = unreal.IKRetargetBatchOperationInputs()
        inp.set_editor_property("assets_to_retarget", asset_datas)
        inp.set_editor_property("source_mesh", legacy_mesh)
        inp.set_editor_property("target_mesh", uefn_mesh)
        inp.set_editor_property("ik_retarget_asset", rtg)
        inp.set_editor_property("search", "A_")
        inp.set_editor_property("replace", "A_UE5_")
        inp.set_editor_property("prefix", "")
        inp.set_editor_property("suffix", "")
        inp.set_editor_property("target_path", target_path)
        inp.set_editor_property("use_source_path", False)
        inp.set_editor_property("include_referenced_assets", False)
        inp.set_editor_property("overwrite_existing_files", True)
        return list(unreal.IKRetargetBatchOperation.run_batch_retarget(inp))
    return list(
        unreal.IKRetargetBatchOperation.duplicate_and_retarget(
            asset_datas,
            legacy_mesh,
            uefn_mesh,
            rtg,
            search="A_",
            replace="A_UE5_",
            prefix="",
            suffix="",
            target_path=target_path,
            use_source_path=False,
            include_referenced_assets=False,
            overwrite_existing_files=True,
        )
    )


# --------------------------------------------------------------------------------------------------- Rigid Arm Contact Refine
def refine_arm_contacts_rigid(src_anim, dst_anim, pel_ratio: float) -> dict:
    """Smooth per-frame rigid-bone clavicle protraction + closed-form 2-bone arm IK contact polish.

    Resolves residual reach error from GASP's read-only ``IK_UEFN_Mannequin`` (0.95 clavicle stiffness and
    ``lowerarm_r`` X/Y lock) without altering any bone translations (100% rigid UEFN skeleton bone lengths).
    Preserves exact retargeted hand world orientation and re-pins ``ik_hand_gun``/``ik_hand_r``/``ik_hand_l``.
    """
    ctrl = dst_anim.controller
    mi = ctrl.get_model_interface()
    num_keys = int(mi.get_number_of_keys())
    if num_keys <= 0:
        return {"refined": False, "max_clav_deg": 0.0}

    src_length = float(unreal.AnimationLibrary.get_sequence_length(src_anim))
    sp5_chain = [str(n) for n in unreal.AnimationLibrary.find_bone_path_to_root(dst_anim, "spine_05")]
    if sp5_chain and sp5_chain[0] == "spine_05":
        sp5_chain.reverse()

    src_hl_chain = [str(n) for n in unreal.AnimationLibrary.find_bone_path_to_root(src_anim, "hand_l")]
    if src_hl_chain and src_hl_chain[0] == "hand_l":
        src_hl_chain.reverse()
    src_hr_chain = [str(n) for n in unreal.AnimationLibrary.find_bone_path_to_root(src_anim, "hand_r")]
    if src_hr_chain and src_hr_chain[0] == "hand_r":
        src_hr_chain.reverse()

    ik_root_chain = [str(n) for n in unreal.AnimationLibrary.find_bone_path_to_root(dst_anim, "ik_hand_root")]
    if ik_root_chain and ik_root_chain[0] == "ik_hand_root":
        ik_root_chain.reverse()

    max_clav_rad = math.radians(MAX_CLAVICLE_PROTRACTION_DEG)
    peak_clav_deg = 0.0

    track_pos: dict[str, list[unreal.Vector]] = {}
    track_rot: dict[str, list[unreal.Quat]] = {}
    track_scl: dict[str, list[unreal.Vector]] = {}
    arm_bones = []
    for s in ("l", "r"):
        arm_bones.extend([f"clavicle_{s}", f"upperarm_{s}", f"lowerarm_{s}", f"hand_{s}"])
    for b in arm_bones + ["ik_hand_gun", "ik_hand_r", "ik_hand_l"]:
        track_pos[b] = []
        track_rot[b] = []
        track_scl[b] = []

    for k in range(num_keys):
        t = (src_length * float(k) / float(max(num_keys - 1, 1))) if num_keys > 1 else 0.0
        t_sp5 = component_transform_at_frame(dst_anim, sp5_chain, k)
        t_ik_root = component_transform_at_frame(dst_anim, ik_root_chain, k)

        refined_hand_cs: dict[str, unreal.Transform] = {}
        for s, src_h_chain in (("l", src_hl_chain), ("r", src_hr_chain)):
            b_cl, b_up, b_lo, b_hd = f"clavicle_{s}", f"upperarm_{s}", f"lowerarm_{s}", f"hand_{s}"
            l_cl = unreal.AnimationLibrary.get_bone_pose_for_frame(dst_anim, b_cl, k, False)
            l_up = unreal.AnimationLibrary.get_bone_pose_for_frame(dst_anim, b_up, k, False)
            l_lo = unreal.AnimationLibrary.get_bone_pose_for_frame(dst_anim, b_lo, k, False)
            l_hd = unreal.AnimationLibrary.get_bone_pose_for_frame(dst_anim, b_hd, k, False)

            c_cl = l_cl.multiply(t_sp5)
            c_up = l_up.multiply(c_cl)
            c_lo = l_lo.multiply(c_up)
            c_hd = l_hd.multiply(c_lo)

            src_hd = unreal.Transform()
            for name in src_h_chain:
                src_hd = unreal.AnimationLibrary.get_bone_pose_for_time(src_anim, name, t, False).multiply(src_hd)
            goal = src_hd.translation * pel_ratio

            q_hd_world = c_hd.rotation
            len_up = float(l_lo.translation.length())
            len_lo = float(l_hd.translation.length())
            max_reach = (len_up + len_lo) * ARM_REACH_MARGIN
            min_reach = abs(len_up - len_lo) + 1.0

            # Step A: Rigid clavicle protraction if target lies beyond max_reach from current shoulder
            s_pos = c_up.translation
            cl_pos = c_cl.translation
            l_cl_rot = l_cl.rotation
            d_sg = float((goal - s_pos).length())
            if d_sg > max_reach:
                v_clav = s_pos - cl_pos
                v_goal = goal - cl_pos
                len_c = float(v_clav.length())
                r_cg = float(v_goal.length())
                if len_c > 1e-4 and r_cg > 1e-4:
                    u_cur = v_clav * (1.0 / len_c)
                    u_goal = v_goal * (1.0 / r_cg)
                    alpha = math.acos(max(-1.0, min(1.0, v_dot(u_cur, u_goal))))
                    cos_des = (len_c * len_c + r_cg * r_cg - max_reach * max_reach) / (2.0 * len_c * r_cg)
                    alpha_des = math.acos(max(-1.0, min(1.0, cos_des)))
                    theta = max(0.0, min(max_clav_rad, alpha - alpha_des))
                    if theta > 1e-5:
                        axis = v_cross(u_cur, u_goal)
                        if axis.length() > 1e-5:
                            q_delta = q_axis_angle(axis, theta)
                            c_cl_new_rot = q_mul(q_delta, c_cl.rotation)
                            l_cl_rot = q_mul(q_inv(t_sp5.rotation), c_cl_new_rot)
                            l_cl_new = unreal.Transform(l_cl.translation, l_cl_rot.rotator(), l_cl.scale3d)
                            l_cl_new.rotation = l_cl_rot
                            c_cl = l_cl_new.multiply(t_sp5)
                            c_up = l_up.multiply(c_cl)
                            c_lo = l_lo.multiply(c_up)
                            c_hd = l_hd.multiply(c_lo)
                            peak_clav_deg = max(peak_clav_deg, math.degrees(theta))

            # Step B: Exact rigid 2-bone analytical arm IK preserving elbow pole plane & hand world orientation
            s_pos = c_up.translation
            e_pos = c_lo.translation
            w_pos = c_hd.translation
            to_goal = goal - s_pos
            d_raw = float(to_goal.length())
            if d_raw > 1e-5:
                u_g = to_goal * (1.0 / d_raw)
                d_tgt = max(min_reach, min(max_reach, d_raw))
                g_clamped = s_pos + u_g * d_tgt

                u_e0 = v_unit(e_pos - s_pos)
                u_w0 = v_unit(w_pos - s_pos)

                q_align = q_shortest_arc(u_w0, u_g)
                e_hint = q_align.rotate_vector(u_e0)
                pole = e_hint - u_g * v_dot(e_hint, u_g)
                if pole.length() < 1e-4:
                    pole = u_e0 - u_g * v_dot(u_e0, u_g)
                if pole.length() < 1e-4:
                    fallback = unreal.Vector(0.4 if s == "l" else -0.4, -0.7, -0.5)
                    pole = fallback - u_g * v_dot(fallback, u_g)
                pole = v_unit(pole)

                cos_a = max(-1.0, min(1.0, (len_up * len_up + d_tgt * d_tgt - len_lo * len_lo) / (2.0 * len_up * d_tgt)))
                ang_a = math.acos(cos_a)
                u_e_des = v_unit(u_g * math.cos(ang_a) + pole * math.sin(ang_a))
                e_des = s_pos + u_e_des * len_up
                u_f_des = v_unit(g_clamped - e_des)

                q_up_delta = q_shortest_arc(u_e0, u_e_des)
                c_up_new_rot = q_mul(q_up_delta, c_up.rotation)
                l_up_rot = q_mul(q_inv(c_cl.rotation), c_up_new_rot)

                c_up_new = unreal.Transform(s_pos, c_up_new_rot.rotator(), c_up.scale3d)
                c_up_new.rotation = c_up_new_rot
                c_lo_mid = l_lo.multiply(c_up_new)
                c_hd_mid = l_hd.multiply(c_lo_mid)
                u_f_mid = v_unit(c_hd_mid.translation - c_lo_mid.translation)

                q_lo_delta = q_shortest_arc(u_f_mid, u_f_des)
                c_lo_new_rot = q_mul(q_lo_delta, c_lo_mid.rotation)
                l_lo_rot = q_mul(q_inv(c_up_new_rot), c_lo_new_rot)

                l_hd_rot = q_mul(q_inv(c_lo_new_rot), q_hd_world)

                c_lo_new = unreal.Transform(c_lo_mid.translation, c_lo_new_rot.rotator(), c_lo_mid.scale3d)
                c_lo_new.rotation = c_lo_new_rot
                l_hd_new = unreal.Transform(l_hd.translation, l_hd_rot.rotator(), l_hd.scale3d)
                l_hd_new.rotation = l_hd_rot
                c_hd_new = l_hd_new.multiply(c_lo_new)
            else:
                l_up_rot = l_up.rotation
                l_lo_rot = l_lo.rotation
                l_hd_rot = l_hd.rotation
                c_hd_new = c_hd

            for bname, orig_tf, new_rot in (
                (b_cl, l_cl, l_cl_rot),
                (b_up, l_up, l_up_rot),
                (b_lo, l_lo, l_lo_rot),
                (b_hd, l_hd, l_hd_rot),
            ):
                track_pos[bname].append(orig_tf.translation)
                track_rot[bname].append(new_rot)
                track_scl[bname].append(orig_tf.scale3d)
            refined_hand_cs[s] = c_hd_new

        c_hr = refined_hand_cs["r"]
        c_hl = refined_hand_cs["l"]
        t_gun_local = c_hr.multiply(t_ik_root.inverse())
        t_ik_r_local = unreal.Transform()
        t_ik_l_local = c_hl.multiply(c_hr.inverse())

        for bname, tf in (
            ("ik_hand_gun", t_gun_local),
            ("ik_hand_r", t_ik_r_local),
            ("ik_hand_l", t_ik_l_local),
        ):
            track_pos[bname].append(tf.translation)
            track_rot[bname].append(tf.rotation)
            track_scl[bname].append(unreal.Vector(1.0, 1.0, 1.0))

    ctrl.open_bracket(unreal.Text("Phase 2.5 Rigid Arm Contact Refinement"), False)
    try:
        for bname in arm_bones + ["ik_hand_gun", "ik_hand_r", "ik_hand_l"]:
            if not mi.is_valid_bone_track_name(bname):
                continue
            rots = ensure_quat_continuity(track_rot[bname])
            ctrl.set_bone_track_keys(bname, track_pos[bname], rots, track_scl[bname], False)
    finally:
        ctrl.close_bracket(False)

    return {"refined": True, "max_clav_deg": round(peak_clav_deg, 2)}


def sync_clip_metadata(src_anim, dst_anim) -> bool:
    """Ensure rate_scale, loop, enable_root_motion, and sync markers match source clip cleanly."""
    for prop in ("enable_root_motion", "rate_scale"):
        try:
            dst_anim.set_editor_property(prop, src_anim.get_editor_property(prop))
        except Exception:  # noqa: BLE001
            pass

    src_markers = sorted(
        (str(m.marker_name), round(float(m.time), 4))
        for m in unreal.AnimationLibrary.get_animation_sync_markers(src_anim)
    )
    dst_markers = sorted(
        (str(m.marker_name), round(float(m.time), 4))
        for m in unreal.AnimationLibrary.get_animation_sync_markers(dst_anim)
    )
    return src_markers == dst_markers


# --------------------------------------------------------------------------------------------------- Contact Validation
def find_peak_wrist_velocity_time(anim, length: float, num_frames: int) -> tuple[float, float]:
    """Return (time_s, peak_speed_cm_s) of the frame with highest hand_l/hand_r wrist speed."""
    if num_frames <= 2 or length <= 0.0:
        return length * 0.5, 0.0
    dt = length / float(max(num_frames - 1, 1))
    prev_l = component_transform(anim, "hand_l", 0.0).translation
    prev_r = component_transform(anim, "hand_r", 0.0).translation
    best_t = length * 0.5
    best_spd = 0.0
    for f in range(1, num_frames):
        t = min(f * dt, length)
        cur_l = component_transform(anim, "hand_l", t).translation
        cur_r = component_transform(anim, "hand_r", t).translation
        spd = max((cur_l - prev_l).length(), (cur_r - prev_r).length()) / max(dt, 1e-4)
        if spd > best_spd:
            best_spd = spd
            best_t = t
        prev_l, prev_r = cur_l, cur_r
    return best_t, best_spd


def validate_clip_pair(
    src_anim, dst_anim, category: str, pel_ratio: float, refine_info: dict, uefn_arm_ref_len: float
) -> dict:
    src_name = src_anim.get_name()
    dst_name = dst_anim.get_name()
    length = float(unreal.AnimationLibrary.get_sequence_length(src_anim))
    num_frames = int(unreal.AnimationLibrary.get_num_frames(src_anim))
    dst_frames = int(unreal.AnimationLibrary.get_num_frames(dst_anim))

    markers_ok = sync_clip_metadata(src_anim, dst_anim)

    sample_points: list[tuple[str, float]] = [
        ("pct_25", length * 0.25),
        ("pct_50", length * 0.50),
        ("pct_75", length * 0.75),
    ]
    peak_t, peak_spd = find_peak_wrist_velocity_time(src_anim, length, num_frames)
    sample_points.append(("peak_wrist_vel", peak_t))

    for m in unreal.AnimationLibrary.get_animation_sync_markers(src_anim):
        mname = str(m.marker_name)
        if mname.lower() in CONTACT_MARKER_NAMES:
            sample_points.append((f"marker:{mname}", min(max(float(m.time), 0.0), length)))

    hand_l_errs: list[float] = []
    hand_r_errs: list[float] = []
    pelvis_errs: list[float] = []
    foot_l_errs: list[float] = []
    foot_r_errs: list[float] = []
    frame_samples: list[dict] = []
    max_bone_stretch_cm = 0.0

    for label, t in sample_points:
        sp_pel = component_transform(src_anim, "pelvis", t).translation
        dp_pel = component_transform(dst_anim, "pelvis", t).translation
        sp_hl = component_transform(src_anim, "hand_l", t).translation
        dp_hl = component_transform(dst_anim, "hand_l", t).translation
        sp_hr = component_transform(src_anim, "hand_r", t).translation
        dp_hr = component_transform(dst_anim, "hand_r", t).translation
        sp_fl = component_transform(src_anim, "foot_l", t).translation
        dp_fl = component_transform(dst_anim, "foot_l", t).translation
        sp_fr = component_transform(src_anim, "foot_r", t).translation
        dp_fr = component_transform(dst_anim, "foot_r", t).translation

        e_pel = float((dp_pel - sp_pel * pel_ratio).length())
        e_hl = float((dp_hl - sp_hl * pel_ratio).length())
        e_hr = float((dp_hr - sp_hr * pel_ratio).length())
        e_fl = float((dp_fl - sp_fl * pel_ratio).length())
        e_fr = float((dp_fr - sp_fr * pel_ratio).length())

        for s, hd_p in (("l", dp_hl), ("r", dp_hr)):
            up_p = component_transform(dst_anim, f"upperarm_{s}", t).translation
            lo_p = component_transform(dst_anim, f"lowerarm_{s}", t).translation
            cur_len = float((lo_p - up_p).length() + (hd_p - lo_p).length())
            max_bone_stretch_cm = max(max_bone_stretch_cm, abs(cur_len - uefn_arm_ref_len))

        pelvis_errs.append(e_pel)
        hand_l_errs.append(e_hl)
        hand_r_errs.append(e_hr)
        foot_l_errs.append(e_fl)
        foot_r_errs.append(e_fr)

        frame_samples.append({
            "label": label,
            "time_s": round(t, 4),
            "hand_l_err_cm": round(e_hl, 3),
            "hand_r_err_cm": round(e_hr, 3),
            "pelvis_err_cm": round(e_pel, 3),
            "foot_l_err_cm": round(e_fl, 3),
            "foot_r_err_cm": round(e_fr, 3),
        })

    # Sample foot-floor clearance and frame-to-frame hand smoothness across the clip
    min_ball_z = 999.0
    min_foot_z = 999.0
    max_hand_pop_excess_cm = 0.0
    dt = length / float(max(num_frames - 1, 1))
    prev_src_l = component_transform(src_anim, "hand_l", 0.0).translation * pel_ratio
    prev_src_r = component_transform(src_anim, "hand_r", 0.0).translation * pel_ratio
    prev_dst_l = component_transform(dst_anim, "hand_l", 0.0).translation
    prev_dst_r = component_transform(dst_anim, "hand_r", 0.0).translation
    for f in range(1, max(num_frames, 1)):
        t = min(f * dt, length)
        cur_src_l = component_transform(src_anim, "hand_l", t).translation * pel_ratio
        cur_src_r = component_transform(src_anim, "hand_r", t).translation * pel_ratio
        cur_dst_l = component_transform(dst_anim, "hand_l", t).translation
        cur_dst_r = component_transform(dst_anim, "hand_r", t).translation
        dl_src = float((cur_src_l - prev_src_l).length())
        dr_src = float((cur_src_r - prev_src_r).length())
        dl_dst = float((cur_dst_l - prev_dst_l).length())
        dr_dst = float((cur_dst_r - prev_dst_r).length())
        max_hand_pop_excess_cm = max(max_hand_pop_excess_cm, max(0.0, dl_dst - dl_src), max(0.0, dr_dst - dr_src))
        prev_src_l, prev_src_r, prev_dst_l, prev_dst_r = cur_src_l, cur_src_r, cur_dst_l, cur_dst_r

    step = max(1, num_frames // 20)
    check_frames = sorted(set(list(range(0, num_frames, step)) + [max(0, num_frames - 1)]))
    for f in check_frames:
        t = min(f * dt, length)
        for b in ("ball_l", "ball_r"):
            min_ball_z = min(min_ball_z, float(component_transform(dst_anim, b, t).translation.z))
        for b in ("foot_l", "foot_r"):
            min_foot_z = min(min_foot_z, float(component_transform(dst_anim, b, t).translation.z))

    t50 = length * 0.5
    ik_foot_pin_err = float(
        (component_transform(dst_anim, "ik_foot_l", t50).translation
         - component_transform(dst_anim, "foot_l", t50).translation).length()
    )
    ik_hand_pin_err = float(
        (component_transform(dst_anim, "ik_hand_r", t50).translation
         - component_transform(dst_anim, "hand_r", t50).translation).length()
    )

    all_hand = hand_l_errs + hand_r_errs
    max_hand = max(all_hand) if all_hand else 0.0
    mean_hand = sum(all_hand) / len(all_hand) if all_hand else 0.0
    max_pel = max(pelvis_errs) if pelvis_errs else 0.0
    max_foot = max(foot_l_errs + foot_r_errs) if (foot_l_errs or foot_r_errs) else 0.0
    contact_clip = is_contact_clip(src_name)

    return {
        "source_name": src_name,
        "target_name": dst_name,
        "category": category,
        "is_contact_clip": contact_clip,
        "frames": num_frames,
        "target_frames": dst_frames,
        "length_s": round(length, 4),
        "peak_wrist_vel_cm_s": round(peak_spd, 1),
        "markers_preserved": markers_ok,
        "max_clavicle_protraction_deg": refine_info.get("max_clav_deg", 0.0),
        "max_arm_bone_stretch_cm": round(max_bone_stretch_cm, 4),
        "max_hand_pop_excess_cm": round(max_hand_pop_excess_cm, 3),
        "mean_hand_err_cm": round(mean_hand, 3),
        "max_hand_err_cm": round(max_hand, 3),
        "max_hand_l_err_cm": round(max(hand_l_errs), 3),
        "max_hand_r_err_cm": round(max(hand_r_errs), 3),
        "max_pelvis_err_cm": round(max_pel, 3),
        "max_foot_err_cm": round(max_foot, 3),
        "min_ball_z_cm": round(min_ball_z, 3),
        "min_foot_z_cm": round(min_foot_z, 3),
        "ik_foot_pin_err_cm": round(ik_foot_pin_err, 3),
        "ik_hand_pin_err_cm": round(ik_hand_pin_err, 3),
        "passed_contact_tolerance": max_hand <= CONTACT_TOLERANCE_CM,
        "passed_floor_clearance": min_ball_z >= FOOT_FLOOR_MIN_Z_CM,
        "samples": frame_samples,
    }


def main() -> None:
    repo = repo_root()
    report_path = Path(
        os.environ.get("ASHFIELD_RETARGET_REPORT", str(repo / "Saved" / "Phase25" / "retarget_contact_report.json"))
    )
    if not report_path.is_absolute():
        report_path = (repo / report_path).resolve()

    legacy_mesh = unreal.EditorAssetLibrary.load_asset(LEGACY_MESH_PATH)
    uefn_mesh = unreal.EditorAssetLibrary.load_asset(UEFN_MESH_PATH)
    uefn_ik_rig = unreal.EditorAssetLibrary.load_asset(UEFN_IK_RIG_PATH)
    if not legacy_mesh or not uefn_mesh or not uefn_ik_rig:
        raise RuntimeError(
            f"Missing required assets: legacy={legacy_mesh}, uefn={uefn_mesh}, uefn_ik={uefn_ik_rig}"
        )

    uefn_ctrl = unreal.IKRigController.get_controller(uefn_ik_rig)
    uefn_pelvis_z = float(uefn_ctrl.get_ref_pose_transform_of_bone("pelvis").translation.z)
    u_sh = uefn_ctrl.get_ref_pose_transform_of_bone("upperarm_l").translation
    u_el = uefn_ctrl.get_ref_pose_transform_of_bone("lowerarm_l").translation
    u_hd = uefn_ctrl.get_ref_pose_transform_of_bone("hand_l").translation
    uefn_arm_ref_len = float((u_el - u_sh).length() + (u_hd - u_el).length())

    # 1. Audit source clips (Actions + Skills; explicitly excluding Locomotion/A_MM_*)
    action_ads = audit_source_clips(SRC_ACTIONS_DIR)
    skill_ads = audit_source_clips(SRC_SKILLS_DIR)
    log(f"Audited source clips: {len(action_ads)} Actions ({SRC_ACTIONS_DIR}), {len(skill_ads)} Skills ({SRC_SKILLS_DIR})")
    if not action_ads or not skill_ads:
        raise RuntimeError(f"Expected non-empty Action and Skill folders; got {len(action_ads)} and {len(skill_ads)}")

    # 2. Author IKRig_AshfieldHurler_Legacy & RTG_Legacy_to_UE5 (remove dependent retargeter first for idempotency)
    rtg_path = f"{RETARGET_DEST}/{RETARGETER_NAME}"
    if unreal.EditorAssetLibrary.does_asset_exist(rtg_path):
        unreal.EditorAssetLibrary.delete_asset(rtg_path)
    legacy_ik_rig, legacy_pelvis_z = build_legacy_ik_rig(legacy_mesh)
    pel_ratio = uefn_pelvis_z / legacy_pelvis_z
    rtg = build_retargeter(legacy_ik_rig, uefn_ik_rig, pel_ratio)
    unreal.EditorAssetLibrary.save_directory(RETARGET_DEST, only_if_is_dirty=False, recursive=True)

    # 3. Clean destination directories and batch-retarget
    for dst_dir in (DST_ACTIONS_DIR, DST_SKILLS_DIR):
        if unreal.EditorAssetLibrary.does_directory_exist(dst_dir):
            for existing in unreal.EditorAssetLibrary.list_assets(dst_dir, recursive=True, include_folder=False):
                unreal.EditorAssetLibrary.delete_asset(existing)

    ret_actions = run_batch(action_ads, legacy_mesh, uefn_mesh, rtg, DST_ACTIONS_DIR)
    ret_skills = run_batch(skill_ads, legacy_mesh, uefn_mesh, rtg, DST_SKILLS_DIR)
    log(f"Batch retargeted {len(ret_actions)} Action clips + {len(ret_skills)} Skill clips")

    if len(ret_actions) != len(action_ads) or len(ret_skills) != len(skill_ads):
        raise RuntimeError(
            f"Retarget count mismatch: actions {len(ret_actions)}/{len(action_ads)}, "
            f"skills {len(ret_skills)}/{len(skill_ads)}"
        )

    # 4. Refine rigid arm contacts (zero bone stretch) & validate every retargeted clip
    clip_reports: list[dict] = []
    for category, src_list, dst_list in (
        ("actions", action_ads, ret_actions),
        ("skills", skill_ads, ret_skills),
    ):
        for src_ad, dst_ad in zip(src_list, dst_list):
            src_anim = unreal.EditorAssetLibrary.load_asset(str(src_ad.package_name))
            dst_anim = unreal.EditorAssetLibrary.load_asset(str(dst_ad.package_name))
            if not isinstance(src_anim, unreal.AnimSequence) or not isinstance(dst_anim, unreal.AnimSequence):
                raise RuntimeError(f"Invalid AnimSequence pair: {src_ad.package_name} -> {dst_ad.package_name}")
            refine_info = refine_arm_contacts_rigid(src_anim, dst_anim, pel_ratio)
            clip_reports.append(validate_clip_pair(src_anim, dst_anim, category, pel_ratio, refine_info, uefn_arm_ref_len))

    # Save all retargeted assets
    unreal.EditorAssetLibrary.save_directory(DST_ACTIONS_DIR, only_if_is_dirty=False, recursive=True)
    unreal.EditorAssetLibrary.save_directory(DST_SKILLS_DIR, only_if_is_dirty=False, recursive=True)

    # 5. Aggregate summary metrics
    contact_clips = [c for c in clip_reports if c["is_contact_clip"]]
    all_hand_means = [c["mean_hand_err_cm"] for c in clip_reports]
    all_hand_maxes = [c["max_hand_err_cm"] for c in clip_reports]
    contact_hand_means = [c["mean_hand_err_cm"] for c in contact_clips]
    contact_hand_maxes = [c["max_hand_err_cm"] for c in contact_clips]

    over_tol_all = [c for c in clip_reports if not c["passed_contact_tolerance"]]
    over_tol_contact = [c for c in contact_clips if not c["passed_contact_tolerance"]]
    floor_failures = [c for c in clip_reports if not c["passed_floor_clearance"]]
    marker_failures = [c for c in clip_reports if not c["markers_preserved"]]

    worst_clip = max(clip_reports, key=lambda c: c["max_hand_err_cm"])
    worst_contact_clip = max(contact_clips, key=lambda c: c["max_hand_err_cm"])

    summary = {
        "source_ik_rig": f"{RETARGET_DEST}/{LEGACY_IK_RIG_NAME}",
        "target_ik_rig": UEFN_IK_RIG_PATH,
        "retargeter": f"{RETARGET_DEST}/{RETARGETER_NAME}",
        "pelvis_height_legacy_cm": round(legacy_pelvis_z, 4),
        "pelvis_height_uefn_cm": round(uefn_pelvis_z, 4),
        "pelvis_height_ratio": round(pel_ratio, 6),
        "uefn_arm_ref_len_cm": round(uefn_arm_ref_len, 3),
        "tolerance_cm": CONTACT_TOLERANCE_CM,
        "total_clips_retargeted": len(clip_reports),
        "action_clips_retargeted": len(ret_actions),
        "skill_clips_retargeted": len(ret_skills),
        "contact_clips_validated": len(contact_clips),
        "excluded_locomotion_folder": "/Game/Ashfield/Hurler/Locomotion (A_MM_* / A_Mocap_* NOT retargeted)",
        "excluded_helper_bones": list(EXCLUDED_BONES),
        "all_clips_mean_hand_err_cm": round(sum(all_hand_means) / len(all_hand_means), 3),
        "all_clips_max_hand_err_cm": round(max(all_hand_maxes), 3),
        "all_clips_worst_clip": worst_clip["source_name"],
        "contact_clips_mean_hand_err_cm": round(sum(contact_hand_means) / len(contact_hand_means), 3),
        "contact_clips_max_hand_err_cm": round(max(contact_hand_maxes), 3),
        "contact_clips_worst_clip": worst_contact_clip["source_name"],
        "max_pelvis_err_cm": round(max(c["max_pelvis_err_cm"] for c in clip_reports), 3),
        "max_foot_err_cm": round(max(c["max_foot_err_cm"] for c in clip_reports), 3),
        "min_ball_z_cm": round(min(c["min_ball_z_cm"] for c in clip_reports), 3),
        "max_arm_bone_stretch_cm": round(max(c["max_arm_bone_stretch_cm"] for c in clip_reports), 4),
        "max_clavicle_protraction_deg": round(max(c["max_clavicle_protraction_deg"] for c in clip_reports), 2),
        "max_hand_pop_excess_cm": round(max(c["max_hand_pop_excess_cm"] for c in clip_reports), 3),
        "max_ik_foot_pin_err_cm": round(max(c["ik_foot_pin_err_cm"] for c in clip_reports), 3),
        "max_ik_hand_pin_err_cm": round(max(c["ik_hand_pin_err_cm"] for c in clip_reports), 3),
        "clips_over_tolerance_all": [
            {"clip": c["source_name"], "max_hand_err_cm": c["max_hand_err_cm"], "is_contact": c["is_contact_clip"]}
            for c in sorted(over_tol_all, key=lambda x: -x["max_hand_err_cm"])
        ],
        "clips_over_tolerance_contact_count": len(over_tol_contact),
        "floor_clearance_failures": [c["source_name"] for c in floor_failures],
        "marker_mismatch_clips": [c["source_name"] for c in marker_failures],
        "all_contact_clips_passed": len(over_tol_contact) == 0 and len(floor_failures) == 0,
        "all_clips_passed": len(over_tol_all) == 0 and len(floor_failures) == 0,
    }

    report = {"summary": summary, "clips": clip_reports}
    report_path.parent.mkdir(parents=True, exist_ok=True)
    report_path.write_text(json.dumps(report, indent=2), encoding="utf-8")

    log(
        f"VALIDATION COMPLETE ({len(clip_reports)} clips: {len(ret_actions)} actions + {len(ret_skills)} skills): "
        f"contact_mean={summary['contact_clips_mean_hand_err_cm']:.3f} cm, "
        f"contact_max={summary['contact_clips_max_hand_err_cm']:.3f} cm ({summary['contact_clips_worst_clip']}), "
        f"all_max={summary['all_clips_max_hand_err_cm']:.3f} cm ({summary['all_clips_worst_clip']}), "
        f"pelvis_max={summary['max_pelvis_err_cm']:.3f} cm, min_ball_z={summary['min_ball_z_cm']:.3f} cm, "
        f"arm_stretch={summary['max_arm_bone_stretch_cm']:.4f} cm, max_clav={summary['max_clavicle_protraction_deg']:.1f} deg, "
        f"max_pop={summary['max_hand_pop_excess_cm']:.3f} cm, "
        f"ik_pin=({summary['max_ik_foot_pin_err_cm']:.3f}, {summary['max_ik_hand_pin_err_cm']:.3f}) cm, "
        f"over_3cm={len(over_tol_all)} (contact={len(over_tol_contact)})"
    )
    log(f"Wrote validation report -> {report_path}")
    if not summary["all_contact_clips_passed"] or marker_failures:
        raise RuntimeError(
            f"Retarget validation failed: contact_over_3cm={len(over_tol_contact)}, "
            f"floor_failures={len(floor_failures)}, marker_failures={len(marker_failures)}"
        )


if __name__ == "__main__":
    main()
