"""Phase 6.3 headless motion-capture ingest, root-motion extraction, foot-contact & quarantine pipeline.

Runs headless inside Blender 4.5.17 (default ``--skeleton ue5`` targeting ``SK_UEFN_Mannequin`` with
``--factory-startup``, OR ``--skeleton legacy`` with ``Art\\AshfieldHurlerRig.blend``) OR standalone with
``--validate-only``:

    # UE5 SK_UEFN_Mannequin ingest (default --skeleton ue5; no .blend required):
    blender --background --factory-startup --python-exit-code 1 --python Tools\\IngestCapture.py -- \\
        --in A_MM_HURL_Solo_Run_Take01.fbx --shot Solo --variant Run --take Take01 --out Saved\\CaptureIngest

    # Legacy 59-bone SK_AshfieldHurler_Skeleton ingest:
    blender --background --python-exit-code 1 Art\\AshfieldHurlerRig.blend --python Tools\\IngestCapture.py -- \\
        --skeleton legacy --in RawCapture.fbx --shot Solo --variant RunFwd --take 01 --out Saved\\CaptureIngest

    # Standalone report validation & quarantine enforcement (no Blender required):
    python Tools\\IngestCapture.py --validate-only --in Saved\\CaptureIngest --out Saved\\CaptureIngest

Pipeline steps per capture clip:
  1. Targets ``SK_UEFN_Mannequin`` (``--skeleton ue5``, default) or legacy 59-bone ``SK_AshfieldHurler_Skeleton``
     (``--skeleton legacy``), preserving native UE5 bone hierarchies (``root``, ``pelvis``, ``spine_01..05``,
     ``neck_01..02``, ``ik_foot_*``, ``ik_hand_*``, fingers, twists) or cross-retargeting from Mixamo / CMU /
     Rokoko / Move.ai / OptiTrack when ``--reference-fbx`` is supplied.
  2. Automatically trims leading/trailing static T-pose / A-pose calibration frames.
  3. Extracts TRUE root motion: ``root`` = pelvis projected onto ground plane ``Z = 0`` with smooth facing yaw
     derived from hips, aligning frame 0 to origin ``(0, 0, 0)`` facing canonical ``-Y`` (UE ``+Y``) while
     preserving exact child world-space poses.
  4. Generates calibrated foot-contact curves (``foot_contact_l``, ``foot_contact_r``) where
     ``sole_height < 4.0 cm`` AND ``|Vz| < 10.0 cm/s``, written as animated custom properties in the exported FBX
     and serialized into ``<clip>_report.json``.
  5. Exports ``A_MM_HURL_<Shot>_<Variant>_<Take>.fbx`` and ``A_MM_HURL_<Shot>_<Variant>_<Take>_report.json``.
  6. Validates raw foot skate (cm/s mean/p95), root speed range (min/max/mean cm/s), and max per-frame joint
     velocity (flagging glitches ``> 1800 cm/s``), automatically routing failing clips into ``<out>/_Quarantine/``
     with exact ``failure_reasons`` and ``quarantined: true``.
"""

from __future__ import annotations

import argparse
import json
import math
import re
import shutil
import sys
from pathlib import Path

try:
    import bpy  # type: ignore
    from mathutils import Matrix, Quaternion, Vector  # type: ignore
except ImportError:
    bpy = None
    Matrix = None
    Quaternion = None
    Vector = None

try:
    import numpy as np  # type: ignore
except ImportError:
    np = None

REPO_ROOT = Path(__file__).resolve().parents[1]
if str(REPO_ROOT / "Tools") not in sys.path:
    sys.path.insert(0, str(REPO_ROOT / "Tools"))

# Phase 6.3 / Phase 0.2 shared validation thresholds.
TARGET_FPS = 60.0
FOOT_CONTACT_HEIGHT_MAX_CM = 4.0
FOOT_CONTACT_VZ_MAX_CM_S = 10.0
DEFAULT_MAX_JOINT_VEL_CM_S = 1800.0
DEFAULT_MAX_SKATE_P95_CM_S = 45.0
DEFAULT_MAX_ROOT_SPEED_CM_S = 1400.0
DEFAULT_MIN_FRAMES = 12

UE5_SKELETON_ASSET = "/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Meshes/SK_UEFN_Mannequin"
LEGACY_SKELETON_ASSET = "/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton"

UE5_CONTRACT_BONES: tuple[str, ...] = (
    "root",
    "pelvis",
    "spine_01",
    "spine_02",
    "spine_03",
    "spine_04",
    "spine_05",
    "neck_01",
    "neck_02",
    "head",
    "clavicle_l",
    "upperarm_l",
    "lowerarm_l",
    "hand_l",
    "clavicle_r",
    "upperarm_r",
    "lowerarm_r",
    "hand_r",
    "thigh_l",
    "calf_l",
    "foot_l",
    "ball_l",
    "thigh_r",
    "calf_r",
    "foot_r",
    "ball_r",
)

CLIP_NAME_RE = re.compile(r"^A_MM_HURL_([A-Za-z0-9]+)_([A-Za-z0-9\-]+)_([A-Za-z0-9\-]+)$")

# Canonical mapping from UE5 / Ashfield skeleton names to common mocap FBX aliases (lowercased, stripped of prefixes).
BONE_ALIASES: dict[str, tuple[str, ...]] = {
    "root": ("root", "armature", "reference"),
    "pelvis": ("pelvis", "hips", "hip", "mixamorig:hips", "root_hips"),
    "spine_01": ("spine_01", "spine", "spine1", "lowerback", "abdomen"),
    "spine_02": ("spine_02", "spine1", "spine2", "upperback", "chest"),
    "spine_03": ("spine_03", "spine2", "spine3", "chest", "upperchest"),
    "spine_04": ("spine_04", "spine3", "spine_03", "upperchest", "chest"),
    "spine_05": ("spine_05", "spine4", "spine_03", "upperchest"),
    "neck": ("neck", "neck_01", "neck1"),
    "neck_01": ("neck_01", "neck", "neck1"),
    "neck_02": ("neck_02", "neck2", "neck_01", "neck"),
    "head": ("head", "head_01"),
    "clavicle_l": ("clavicle_l", "leftshoulder", "l_clavicle", "shoulder_l", "clavicle.l"),
    "upperarm_l": ("upperarm_l", "leftarm", "l_upperarm", "upper_arm_l", "upperarm.l", "arm_l"),
    "lowerarm_l": ("lowerarm_l", "leftforearm", "l_forearm", "forearm_l", "lowerarm.l"),
    "hand_l": ("hand_l", "lefthand", "l_hand", "wrist_l", "hand.l"),
    "clavicle_r": ("clavicle_r", "rightshoulder", "r_clavicle", "shoulder_r", "clavicle.r"),
    "upperarm_r": ("upperarm_r", "rightarm", "r_upperarm", "upper_arm_r", "upperarm.r", "arm_r"),
    "lowerarm_r": ("lowerarm_r", "rightforearm", "r_forearm", "forearm_r", "lowerarm.r"),
    "hand_r": ("hand_r", "righthand", "r_hand", "wrist_r", "hand.r"),
    "thigh_l": ("thigh_l", "leftupleg", "l_thigh", "upleg_l", "thigh.l", "hip_l"),
    "calf_l": ("calf_l", "leftleg", "l_calf", "shin_l", "knee_l", "calf.l", "leg_l"),
    "foot_l": ("foot_l", "leftfoot", "l_foot", "ankle_l", "foot.l"),
    "ball_l": ("ball_l", "lefttoebase", "lefttoe", "l_toe", "toe_l", "ball.l"),
    "thigh_r": ("thigh_r", "rightupleg", "r_thigh", "upleg_r", "thigh.r", "hip_r"),
    "calf_r": ("calf_r", "rightleg", "r_calf", "shin_r", "knee_r", "calf.r", "leg_r"),
    "foot_r": ("foot_r", "rightfoot", "r_foot", "ankle_r", "foot.r"),
    "ball_r": ("ball_r", "righttoebase", "righttoe", "r_toe", "toe_r", "ball.r"),
}

HELPER_BONES = frozenset({
    "jaw", "eye_l", "eye_r", "ball_carry_l", "hurley_grip_r", "hurley_bas_r",
    "attach", "weapon_l", "weapon_r",
})

UE5_FBX_EXPORT_COMMON = dict(
    axis_forward="-Y",
    axis_up="Z",
    apply_scale_options="FBX_SCALE_NONE",
    global_scale=1.0,
    apply_unit_scale=True,
    bake_space_transform=False,
    use_selection=True,
    add_leaf_bones=False,
    primary_bone_axis="Y",
    secondary_bone_axis="X",
    use_armature_deform_only=False,
    mesh_smooth_type="FACE",
    use_mesh_modifiers=True,
    path_mode="AUTO",
    embed_textures=False,
)


def log(msg: str) -> None:
    print(f"[IngestCapture] {msg}", flush=True)


def _percentile(values: list[float], pct: float) -> float:
    if not values:
        return 0.0
    ordered = sorted(values)
    if len(ordered) == 1:
        return float(ordered[0])
    idx = (pct / 100.0) * (len(ordered) - 1)
    lo = int(math.floor(idx))
    hi = min(len(ordered) - 1, lo + 1)
    frac = idx - lo
    return float(ordered[lo] * (1.0 - frac) + ordered[hi] * frac)


def _unwrap_angles(angles: list[float]) -> list[float]:
    if not angles:
        return []
    out = [float(angles[0])]
    for a in angles[1:]:
        diff = (float(a) - out[-1] + math.pi) % (2.0 * math.pi) - math.pi
        out.append(out[-1] + diff)
    return out


def _gaussian_smooth_list(vals: list[float], sigma: float) -> list[float]:
    n = len(vals)
    if sigma <= 0.15 or n < 5:
        return [float(v) for v in vals]
    rad = min(n - 1, int(math.ceil(3.0 * sigma)))
    weights = [math.exp(-0.5 * (k / sigma) ** 2) for k in range(-rad, rad + 1)]
    wsum = sum(weights)
    weights = [w / wsum for w in weights]
    out: list[float] = []
    for i in range(n):
        acc = 0.0
        for k, w in zip(range(-rad, rad + 1), weights):
            j = max(0, min(n - 1, i + k))
            acc += vals[j] * w
        out.append(acc)
    return out


def _normalize_bone_key(name: str) -> str:
    clean = name.strip().lower()
    if ":" in clean:
        clean = clean.split(":", 1)[1]
    return clean


def _build_bone_map(src_bone_names: list[str], target_bone_names: list[str]) -> tuple[dict[str, str], bool]:
    """Map target Ashfield bone name -> source bone name, plus flag indicating exact 59-bone native match."""
    src_exact = {n: n for n in src_bone_names}
    src_lower = {n.lower(): n for n in src_bone_names}
    src_stripped = {_normalize_bone_key(n): n for n in src_bone_names}

    mapping: dict[str, str] = {}
    for tgt in target_bone_names:
        if tgt in src_exact:
            mapping[tgt] = src_exact[tgt]
            continue
        if tgt.lower() in src_lower:
            mapping[tgt] = src_lower[tgt.lower()]
            continue
        if tgt.lower() in src_stripped:
            mapping[tgt] = src_stripped[tgt.lower()]
            continue
        for alias in BONE_ALIASES.get(tgt, ()):
            ak = _normalize_bone_key(alias)
            if alias in src_lower:
                mapping[tgt] = src_lower[alias]
                break
            if ak in src_stripped:
                mapping[tgt] = src_stripped[ak]
                break

    native_match = all(b in src_exact for b in target_bone_names)
    return mapping, native_match


def _sanitize_token(token: str) -> str:
    cleaned = "".join(ch for ch in token.strip() if ch.isalnum() or ch in ("_", "-"))
    if not cleaned:
        raise ValueError(f"Empty/invalid clip naming token: {token!r}")
    return cleaned


def build_clip_name(shot: str, variant: str, take: str) -> str:
    return f"A_MM_HURL_{_sanitize_token(shot)}_{_sanitize_token(variant)}_{_sanitize_token(take)}"


def evaluate_validation_report(
    report: dict,
    *,
    max_joint_vel_cm_s: float = DEFAULT_MAX_JOINT_VEL_CM_S,
    max_skate_p95_cm_s: float = DEFAULT_MAX_SKATE_P95_CM_S,
    max_root_speed_cm_s: float = DEFAULT_MAX_ROOT_SPEED_CM_S,
    min_frames: int = DEFAULT_MIN_FRAMES,
    allow_in_place_skate: bool = False,
) -> tuple[bool, list[str]]:
    """Apply Phase 6.3 quality & quarantine rules to a clip report dictionary."""
    failures: list[str] = []

    frames = int(report.get("final_frames", 0))
    if frames < min_frames:
        failures.append(f"frame_count ({frames}) < min_frames ({min_frames})")

    if report.get("has_non_finite", False):
        failures.append("non_finite_bone_transforms_detected")

    missing_bones = report.get("missing_contract_bones", [])
    if missing_bones:
        failures.append(f"missing_contract_bones ({len(missing_bones)}): {missing_bones[:6]}")

    root_max_abs_z = float(report.get("root_max_abs_z_cm", 0.0))
    if root_max_abs_z > 0.05:
        failures.append(f"root_not_on_ground_plane (max |root.z| = {root_max_abs_z:.3f} cm > 0.05 cm)")

    max_jvel = float(report.get("max_joint_velocity_cm_s", 0.0))
    if max_jvel > max_joint_vel_cm_s:
        jbone = report.get("max_joint_velocity_bone", "unknown")
        jframe = report.get("max_joint_velocity_frame", -1)
        failures.append(
            f"joint_velocity_glitch: {max_jvel:.1f} cm/s > {max_joint_vel_cm_s:.1f} cm/s "
            f"(bone={jbone}, frame={jframe})"
        )

    root_max_spd = float(report.get("root_speed_max_cm_s", 0.0))
    if root_max_spd > max_root_speed_cm_s:
        failures.append(
            f"root_speed_spike: max {root_max_spd:.1f} cm/s > {max_root_speed_cm_s:.1f} cm/s"
        )

    skate_p95 = float(report.get("foot_skate_p95_cm_s", 0.0))
    contact_samples = int(report.get("contact_samples_total", 0))
    detected_in_place = bool(report.get("detected_in_place_source", False))
    if contact_samples > 0 and skate_p95 > max_skate_p95_cm_s:
        if not (allow_in_place_skate and detected_in_place):
            suffix = " [in-place source without world root translation]" if detected_in_place else ""
            failures.append(
                f"foot_skate_p95: {skate_p95:.1f} cm/s > {max_skate_p95_cm_s:.1f} cm/s{suffix}"
            )

    passed = len(failures) == 0
    return passed, failures


def route_clip_artifacts(
    fbx_path: Path | None,
    report_path: Path,
    report: dict,
    out_dir: Path,
    *,
    preserve_source: bool = False,
) -> tuple[Path | None, Path]:
    """Route a failing clip + report into ``<out>/_Quarantine/`` (or keep in ``<out>/`` if passed)."""
    passed = bool(report.get("passed", False))
    target_dir = out_dir if passed else (out_dir / "_Quarantine")
    target_dir.mkdir(parents=True, exist_ok=True)

    final_fbx = fbx_path
    if fbx_path is not None and fbx_path.exists():
        dst_fbx = target_dir / fbx_path.name
        if fbx_path.resolve() != dst_fbx.resolve():
            if preserve_source:
                shutil.copy2(str(fbx_path), str(dst_fbx))
            else:
                shutil.move(str(fbx_path), str(dst_fbx))
        final_fbx = dst_fbx

    final_report = target_dir / report_path.name
    if not preserve_source and report_path.exists() and report_path.resolve() != final_report.resolve():
        report_path.unlink()

    report["output_fbx"] = str(final_fbx) if final_fbx is not None else None
    report["output_report"] = str(final_report)
    final_report.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8", newline="\n")
    return final_fbx, final_report


# --------------------------------------------------------------------------------------------- Blender ingest core
def _detect_static_calibration_pose(
    pelvis_pos: list[tuple[float, float, float]],
    joint_positions: dict[str, list[tuple[float, float, float]]],
    fps: float,
) -> tuple[int, int]:
    """Detect leading and trailing static T-pose / A-pose calibration frames.

    Returns ``(trim_start_idx, trim_end_inclusive_idx)``.
    """
    n = len(pelvis_pos)
    if n <= DEFAULT_MIN_FRAMES + 4:
        return 0, n - 1

    dt = 1.0 / max(fps, 1.0)
    key_joints = [
        j for j in ("pelvis", "hand_l", "hand_r", "foot_l", "foot_r", "upperarm_l", "upperarm_r", "lowerarm_l", "lowerarm_r")
        if j in joint_positions
    ]

    def _dist(a: tuple[float, float, float], b: tuple[float, float, float]) -> float:
        return math.sqrt((a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2 + (a[2] - b[2]) ** 2)

    def _is_t_or_a_pose(f: int) -> bool:
        f_prev = max(0, f - 1)
        f_next = min(n - 1, f + 1)
        span_dt = max(1, f_next - f_prev) * dt

        pel_spd = _dist(pelvis_pos[f_next], pelvis_pos[f_prev]) / span_dt
        if pel_spd > 15.0:
            return False

        mean_spd = sum(_dist(joint_positions[j][f_next], joint_positions[j][f_prev]) / span_dt for j in key_joints) / max(1, len(key_joints))
        if mean_spd > 25.0:
            return False

        # Must also resemble a symmetrical T-pose or A-pose calibration stance (not an athletic crouching idle).
        needed = ("upperarm_l", "lowerarm_l", "hand_l", "upperarm_r", "lowerarm_r", "hand_r", "foot_l", "foot_r")
        if not all(k in joint_positions for k in needed):
            return False

        def _vec(a: str, b: str) -> tuple[float, float, float]:
            pa, pb = joint_positions[a][f], joint_positions[b][f]
            return (pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2])

        def _norm(v: tuple[float, float, float]) -> float:
            return math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])

        def _angle_deg(u: tuple[float, float, float], v: tuple[float, float, float]) -> float:
            nu, nv = _norm(u), _norm(v)
            if nu < 1e-5 or nv < 1e-5:
                return 0.0
            dot = max(-1.0, min(1.0, (u[0] * v[0] + u[1] * v[1] + u[2] * v[2]) / (nu * nv)))
            return math.degrees(math.acos(dot))

        ua_l, fa_l = _vec("upperarm_l", "lowerarm_l"), _vec("lowerarm_l", "hand_l")
        ua_r, fa_r = _vec("upperarm_r", "lowerarm_r"), _vec("lowerarm_r", "hand_r")
        elbow_l = _angle_deg(ua_l, fa_l)
        elbow_r = _angle_deg(ua_r, fa_r)

        # Straight elbows (< 22 deg bend) + symmetrical wrist separation + level feet.
        if elbow_l > 22.0 or elbow_r > 22.0:
            return False

        wrist_sep = _dist(joint_positions["hand_l"][f], joint_positions["hand_r"][f])
        foot_l, foot_r = joint_positions["foot_l"][f], joint_positions["foot_r"][f]
        feet_level = abs(foot_l[2] - foot_r[2]) < 8.0 and abs(foot_l[1] - foot_r[1]) < 20.0
        if not feet_level:
            return False

        # T-pose: arms near horizontal (|z_component| < 0.35), wide wrist span (> 115 cm).
        # A-pose: arms angled outward & downward (~25-65 deg below horizontal), wrist span > 75 cm.
        uz_l = ua_l[2] / max(_norm(ua_l), 1e-5)
        uz_r = ua_r[2] / max(_norm(ua_r), 1e-5)
        is_t_pose = abs(uz_l) < 0.35 and abs(uz_r) < 0.35 and wrist_sep > 115.0
        is_a_pose = (-0.88 < uz_l < -0.30) and (-0.88 < uz_r < -0.30) and abs(uz_l - uz_r) < 0.25 and wrist_sep > 75.0
        return is_t_pose or is_a_pose

    start = 0
    while start < n - DEFAULT_MIN_FRAMES and _is_t_or_a_pose(start):
        start += 1
    end = n - 1
    while end > start + DEFAULT_MIN_FRAMES - 1 and _is_t_or_a_pose(end):
        end -= 1

    # Keep a tiny 1-frame lead-in margin when trimming so onset motion is never clipped.
    if start > 1:
        start -= 1
    if end < n - 2:
        end += 1
    return start, end


def _compute_hip_yaw_rad(
    pelvis_mat,
    thigh_l_pos: tuple[float, float, float] | None,
    thigh_r_pos: tuple[float, float, float] | None,
) -> float:
    """Compute world facing yaw (radians around +Z, 0 = canonical Ashfield -Y forward) from hips."""
    # Prefer lateral hip vector (thigh_l - thigh_r) when available, falling back to pelvis forward axis.
    if thigh_l_pos is not None and thigh_r_pos is not None:
        lx = thigh_l_pos[0] - thigh_r_pos[0]
        ly = thigh_l_pos[1] - thigh_r_pos[1]
        norm = math.hypot(lx, ly)
        if norm > 1.0:
            # In Ashfield (+X left, -Y forward, +Z up): fwd = left x up = (ly, -lx).
            fx, fy = ly / norm, -lx / norm
            # R_z(yaw) @ (0, -1) = (sin(yaw), -cos(yaw)) => yaw = atan2(fx, -fy).
            return math.atan2(fx, -fy)

    # Fallback: pelvis bone matrix forward vector in Blender world space.
    fwd = pelvis_mat.to_3x3() @ Vector((0.0, 0.0, 1.0))
    if math.hypot(fwd.x, fwd.y) > 1e-4:
        return math.atan2(fwd.x, -fwd.y)
    return 0.0


def _sample_fbx_world_poses(
    fbx_path: Path,
    target_arm,
    target_fps: float,
) -> tuple[list[dict[str, Matrix]], dict]:
    """Import an FBX into Blender, retarget/sample onto the 59 Ashfield bones at ``target_fps``, and clean up."""
    import HurlerCommon as common  # noqa: E402

    before_objs = set(bpy.data.objects)
    before_actions = set(bpy.data.actions)

    bpy.ops.import_scene.fbx(
        filepath=str(fbx_path),
        use_anim=True,
        ignore_leaf_bones=False,
        automatic_bone_orientation=False,
    )

    new_objs = [o for o in bpy.data.objects if o not in before_objs]
    new_actions = [a for a in bpy.data.actions if a not in before_actions]
    src_arms = [o for o in new_objs if o.type == "ARMATURE"]
    if not src_arms:
        for obj in new_objs:
            bpy.data.objects.remove(obj, do_unlink=True)
        raise RuntimeError(f"No armature found in imported FBX: {fbx_path}")

    src_arm = src_arms[0]
    src_action = src_arm.animation_data.action if (src_arm.animation_data and src_arm.animation_data.action) else None
    if src_action is None and new_actions:
        src_action = new_actions[0]
        if src_arm.animation_data is None:
            src_arm.animation_data_create()
        src_arm.animation_data.action = src_action
    if src_action is None:
        for obj in new_objs:
            bpy.data.objects.remove(obj, do_unlink=True)
        raise RuntimeError(f"No animation action found in imported FBX: {fbx_path}")

    scene = bpy.context.scene
    src_fps = float(scene.render.fps) / max(float(scene.render.fps_base), 1e-6)
    f_start = int(round(src_action.frame_range[0]))
    f_end = int(round(src_action.frame_range[1]))
    if f_end <= f_start:
        f_end = f_start + 1

    target_bones = list(common.SKELETON_BONES)
    src_bone_names = [b.name for b in src_arm.data.bones]
    bone_map, is_native_skeleton = _build_bone_map(src_bone_names, target_bones)

    # Detect metres vs centimetres on source pelvis rest height.
    pelvis_src_name = bone_map.get("pelvis")
    if not pelvis_src_name:
        for obj in new_objs:
            bpy.data.objects.remove(obj, do_unlink=True)
        raise RuntimeError(f"Could not find pelvis/hips bone in source skeleton: {src_bone_names[:20]}")

    scene.frame_set(f_start)
    bpy.context.view_layer.update()
    pelvis_h = abs((src_arm.matrix_world @ src_arm.pose.bones[pelvis_src_name].head).z)
    unit_scale = 100.0 if (0.2 < pelvis_h < 3.0) else 1.0

    # Compute leg-length proportion ratio for cross-skeleton retargeting.
    rest_mats_target = {b.name: b.matrix_local.copy() for b in target_arm.data.bones}
    ash_leg_len = (
        (rest_mats_target["thigh_l"].translation - rest_mats_target["calf_l"].translation).length
        + (rest_mats_target["calf_l"].translation - rest_mats_target["foot_l"].translation).length
    )
    leg_scale = 1.0
    if not is_native_skeleton and all(k in bone_map for k in ("thigh_l", "calf_l", "foot_l")):
        tl = (src_arm.matrix_world @ src_arm.data.bones[bone_map["thigh_l"]].head_local) * unit_scale
        cl = (src_arm.matrix_world @ src_arm.data.bones[bone_map["calf_l"]].head_local) * unit_scale
        fl = (src_arm.matrix_world @ src_arm.data.bones[bone_map["foot_l"]].head_local) * unit_scale
        src_leg_len = (tl - cl).length + (cl - fl).length
        if src_leg_len > 10.0:
            leg_scale = ash_leg_len / src_leg_len

    total_pos_scale = unit_scale * leg_scale

    # Capture source rest rotations for delta-rotation retargeting when source != native Ashfield skeleton.
    src_rest_world_rot: dict[str, Matrix] = {}
    src_arm_rot = src_arm.matrix_world.to_3x3().normalized()
    for tgt_name, src_name in bone_map.items():
        b_rest = src_arm.data.bones[src_name].matrix_local.to_3x3().normalized()
        src_rest_world_rot[tgt_name] = (src_arm_rot @ b_rest).to_4x4()

    # Sample source frames (resampling cleanly onto target_fps if source FPS differs).
    duration_s = (f_end - f_start) / max(src_fps, 1.0)
    out_frames = max(2, int(round(duration_s * target_fps)) + 1)
    sample_times = [f_start + (i / float(out_frames - 1)) * (f_end - f_start) for i in range(out_frames)]

    parent_of = {b.name: (b.parent.name if b.parent else None) for b in target_arm.data.bones}
    rel_rest = {}
    for b in target_arm.data.bones:
        if b.parent:
            rel_rest[b.name] = b.parent.matrix_local.inverted() @ b.matrix_local
        else:
            rel_rest[b.name] = b.matrix_local.copy()

    world_frames: list[dict[str, Matrix]] = []
    for sample_f in sample_times:
        f_int = int(math.floor(sample_f))
        subframe = float(sample_f - f_int)
        scene.frame_set(f_int, subframe=subframe)
        bpy.context.view_layer.update()

        mw = src_arm.matrix_world
        frame_mats: dict[str, Matrix] = {}

        if is_native_skeleton:
            for bname in target_bones:
                pb = src_arm.pose.bones[bone_map[bname]]
                m = mw @ pb.matrix
                loc, rot, _ = m.decompose()
                frame_mats[bname] = Matrix.Translation(loc * unit_scale) @ rot.to_matrix().to_4x4()
        else:
            # Hierarchical cross-skeleton retarget preserving Ashfield rest bone lengths & exact helper sockets.
            for bname in target_bones:
                if bname == "root":
                    frame_mats["root"] = rest_mats_target["root"].copy()
                    continue

                p_name = parent_of[bname]
                if bname == "pelvis":
                    pb = src_arm.pose.bones[bone_map["pelvis"]]
                    m_src = mw @ pb.matrix
                    p_loc = m_src.translation * total_pos_scale
                    r_src = m_src.to_3x3().normalized().to_4x4()
                    r_delta = r_src @ src_rest_world_rot["pelvis"].inverted()
                    r_tgt = r_delta @ rest_mats_target["pelvis"].to_3x3().to_4x4()
                    frame_mats["pelvis"] = Matrix.Translation(p_loc) @ r_tgt
                    continue

                parent_mat = frame_mats[p_name]
                default_mat = parent_mat @ rel_rest[bname]
                if bname in HELPER_BONES or bname not in bone_map:
                    frame_mats[bname] = default_mat
                else:
                    pb = src_arm.pose.bones[bone_map[bname]]
                    m_src = mw @ pb.matrix
                    r_src = m_src.to_3x3().normalized().to_4x4()
                    r_delta = r_src @ src_rest_world_rot[bname].inverted()
                    r_tgt = r_delta @ rest_mats_target[bname].to_3x3().to_4x4()
                    frame_mats[bname] = Matrix.Translation(default_mat.translation) @ r_tgt

        world_frames.append(frame_mats)

    # Clean up temporary imported objects/actions so Art/AshfieldHurlerRig.blend stays pristine.
    for obj in new_objs:
        if obj.name in bpy.data.objects:
            bpy.data.objects.remove(obj, do_unlink=True)
    for act in new_actions:
        if act.name in bpy.data.actions and act.users == 0:
            bpy.data.actions.remove(act)

    meta = {
        "source_fps": round(src_fps, 3),
        "source_frame_range": [f_start, f_end],
        "source_bone_count": len(src_bone_names),
        "mapped_bone_count": len(bone_map),
        "native_ashfield_skeleton": is_native_skeleton,
        "unit_scale_applied": round(unit_scale, 4),
        "leg_scale_applied": round(leg_scale, 4),
    }
    return world_frames, meta


def _extract_root_motion_and_align(
    world_frames: list[dict[str, Matrix]],
    target_arm,
) -> tuple[list[dict[str, Matrix]], list[tuple[float, float, float]], list[float], float]:
    """Extract true ground-plane root motion (``root`` = pelvis projected to Z=0, facing yaw from hips),
    align frame 0 to origin ``(0, 0, 0)`` facing canonical ``-Y``, and return updated world matrices.
    """
    rest_root = target_arm.data.bones["root"].matrix_local.copy()
    n = len(world_frames)

    # 1. Measure raw pelvis XY and hip yaw on every frame.
    raw_px = [float(fr["pelvis"].translation.x) for fr in world_frames]
    raw_py = [float(fr["pelvis"].translation.y) for fr in world_frames]
    raw_yaws = [
        _compute_hip_yaw_rad(
            fr["pelvis"],
            tuple(fr["thigh_l"].translation) if "thigh_l" in fr else None,
            tuple(fr["thigh_r"].translation) if "thigh_r" in fr else None,
        )
        for fr in world_frames
    ]
    unwrapped_yaws = _unwrap_angles(raw_yaws)
    smooth_yaws = _gaussian_smooth_list(unwrapped_yaws, sigma=1.5)

    # 2. Align frame 0 root XY to (0, 0) and initial facing yaw to 0 (Ashfield canonical -Y forward).
    origin_x, origin_y = raw_px[0], raw_py[0]
    yaw0 = smooth_yaws[0]
    align_rot = Matrix.Rotation(-yaw0, 4, "Z")

    # 3. Check for constant ground Z bias on lowest stance frames (keep Z=0 turf calibration clean).
    rest_foot_l_z = float(target_arm.data.bones["foot_l"].head_local.z)
    rest_ball_l_z = float(target_arm.data.bones["ball_l"].head_local.z)
    rest_foot_r_z = float(target_arm.data.bones["foot_r"].head_local.z)
    rest_ball_r_z = float(target_arm.data.bones["ball_r"].head_local.z)
    ankle_off_l = max(0.0, rest_foot_l_z - rest_ball_l_z)
    ankle_off_r = max(0.0, rest_foot_r_z - rest_ball_r_z)

    min_soles: list[float] = []
    for fr in world_frames:
        sl = min(float(fr["ball_l"].translation.z), float(fr["foot_l"].translation.z) - ankle_off_l)
        sr = min(float(fr["ball_r"].translation.z), float(fr["foot_r"].translation.z) - ankle_off_r)
        min_soles.append(min(sl, sr))
    p5_sole = _percentile(min_soles, 5.0)
    # Apply vertical ground alignment only when the entire capture sits noticeably below turf or floating above turf.
    ground_z_offset = -p5_sole if (p5_sole < -0.5 or p5_sole > 5.0) else 0.0

    # 4. Transform all bones into aligned space and author exact ground-plane root matrices.
    aligned_frames: list[dict[str, Matrix]] = []
    root_positions: list[tuple[float, float, float]] = []
    root_yaws_deg: list[float] = []

    for f in range(n):
        fr_in = world_frames[f]
        fr_out: dict[str, Matrix] = {}

        # Transform every non-root bone into frame-0-aligned world space.
        for bname, mat in fr_in.items():
            if bname == "root":
                continue
            shifted_loc = Vector((
                mat.translation.x - origin_x,
                mat.translation.y - origin_y,
                mat.translation.z + ground_z_offset,
            ))
            aligned_loc = align_rot @ shifted_loc
            aligned_rot = align_rot @ mat.to_3x3().to_4x4()
            fr_out[bname] = Matrix.Translation(aligned_loc) @ aligned_rot

        # True root motion: pelvis projected onto Z = 0, facing yaw from smoothed hips.
        pel_aligned = fr_out["pelvis"].translation
        root_loc = Vector((pel_aligned.x, pel_aligned.y, 0.0))
        rel_yaw = smooth_yaws[f] - yaw0
        fr_out["root"] = Matrix.Translation(root_loc) @ Matrix.Rotation(rel_yaw, 4, "Z") @ rest_root

        aligned_frames.append(fr_out)
        root_positions.append((float(root_loc.x), float(root_loc.y), 0.0))
        root_yaws_deg.append(math.degrees(rel_yaw))

    return aligned_frames, root_positions, root_yaws_deg, ground_z_offset


def _compute_metrics_and_contacts(
    aligned_frames: list[dict[str, Matrix]],
    root_positions: list[tuple[float, float, float]],
    root_yaws_deg: list[float],
    target_arm,
    fps: float,
) -> dict:
    """Compute foot-contact curves, raw foot skate (mean/p95), root speed range, and max joint velocity."""
    n = len(aligned_frames)
    dt = 1.0 / max(fps, 1.0)

    rest_foot_l_z = float(target_arm.data.bones["foot_l"].head_local.z)
    rest_ball_l_z = float(target_arm.data.bones["ball_l"].head_local.z)
    rest_foot_r_z = float(target_arm.data.bones["foot_r"].head_local.z)
    rest_ball_r_z = float(target_arm.data.bones["ball_r"].head_local.z)
    ankle_off_l = max(0.0, rest_foot_l_z - rest_ball_l_z)
    ankle_off_r = max(0.0, rest_foot_r_z - rest_ball_r_z)

    sole_l_z: list[float] = []
    sole_r_z: list[float] = []
    ball_l_xy: list[tuple[float, float]] = []
    ball_r_xy: list[tuple[float, float]] = []

    has_non_finite = False
    for fr in aligned_frames:
        for mat in fr.values():
            t = mat.translation
            if not (math.isfinite(t.x) and math.isfinite(t.y) and math.isfinite(t.z)):
                has_non_finite = True
        bl = fr["ball_l"].translation
        br = fr["ball_r"].translation
        fl = fr["foot_l"].translation
        fr_p = fr["foot_r"].translation
        sole_l_z.append(min(float(bl.z), float(fl.z) - ankle_off_l))
        sole_r_z.append(min(float(br.z), float(fr_p.z) - ankle_off_r))
        ball_l_xy.append((float(bl.x), float(bl.y)))
        ball_r_xy.append((float(br.x), float(br.y)))

    # Foot-contact curves: height < 4.0 cm AND |Vz| < 10.0 cm/s.
    contact_l: list[float] = []
    contact_r: list[float] = []
    skate_samples: list[float] = []
    skate_samples_l: list[float] = []
    skate_samples_r: list[float] = []

    for f in range(n):
        if f == 0:
            vz_l = (sole_l_z[min(1, n - 1)] - sole_l_z[0]) / dt if n > 1 else 0.0
            vz_r = (sole_r_z[min(1, n - 1)] - sole_r_z[0]) / dt if n > 1 else 0.0
        else:
            vz_l = (sole_l_z[f] - sole_l_z[f - 1]) / dt
            vz_r = (sole_r_z[f] - sole_r_z[f - 1]) / dt

        c_l = 1.0 if (sole_l_z[f] < FOOT_CONTACT_HEIGHT_MAX_CM and abs(vz_l) < FOOT_CONTACT_VZ_MAX_CM_S) else 0.0
        c_r = 1.0 if (sole_r_z[f] < FOOT_CONTACT_HEIGHT_MAX_CM and abs(vz_r) < FOOT_CONTACT_VZ_MAX_CM_S) else 0.0
        contact_l.append(c_l)
        contact_r.append(c_r)

        if f > 0:
            if c_l > 0.5:
                spd_l = math.hypot(ball_l_xy[f][0] - ball_l_xy[f - 1][0], ball_l_xy[f][1] - ball_l_xy[f - 1][1]) / dt
                skate_samples.append(spd_l)
                skate_samples_l.append(spd_l)
            if c_r > 0.5:
                spd_r = math.hypot(ball_r_xy[f][0] - ball_r_xy[f - 1][0], ball_r_xy[f][1] - ball_r_xy[f - 1][1]) / dt
                skate_samples.append(spd_r)
                skate_samples_r.append(spd_r)

    # Root horizontal speed stats (cm/s).
    root_speeds: list[float] = []
    total_root_dist = 0.0
    max_abs_root_z = 0.0
    for f in range(n):
        max_abs_root_z = max(max_abs_root_z, abs(root_positions[f][2]))
        if f > 0:
            step = math.hypot(
                root_positions[f][0] - root_positions[f - 1][0],
                root_positions[f][1] - root_positions[f - 1][1],
            )
            total_root_dist += step
            root_speeds.append(step / dt)

    root_spd_min = min(root_speeds) if root_speeds else 0.0
    root_spd_max = max(root_speeds) if root_speeds else 0.0
    root_spd_mean = (sum(root_speeds) / len(root_speeds)) if root_speeds else 0.0

    # Max per-frame joint velocity across all bones (flagging glitches > 1800 cm/s).
    max_jvel = 0.0
    max_jvel_bone = ""
    max_jvel_frame = 0
    glitches: list[dict] = []
    bone_names = list(aligned_frames[0].keys())
    for f in range(1, n):
        prev_fr = aligned_frames[f - 1]
        curr_fr = aligned_frames[f]
        for bname in bone_names:
            d = (curr_fr[bname].translation - prev_fr[bname].translation).length
            vel = d / dt
            if vel > max_jvel:
                max_jvel = vel
                max_jvel_bone = bname
                max_jvel_frame = f
            if vel > DEFAULT_MAX_JOINT_VEL_CM_S:
                glitches.append({
                    "frame": f,
                    "bone": bname,
                    "velocity_cm_s": round(vel, 2),
                })

    skate_mean = (sum(skate_samples) / len(skate_samples)) if skate_samples else 0.0
    skate_p95 = _percentile(skate_samples, 95.0)
    skate_max = max(skate_samples) if skate_samples else 0.0

    # Detect treadmill / in-place source (near-zero root speed while planted feet sweep backward fast).
    detected_in_place = (root_spd_mean < 40.0 and skate_mean > 120.0)

    return {
        "has_non_finite": has_non_finite,
        "root_max_abs_z_cm": round(max_abs_root_z, 5),
        "root_speed_min_cm_s": round(root_spd_min, 2),
        "root_speed_max_cm_s": round(root_spd_max, 2),
        "root_speed_mean_cm_s": round(root_spd_mean, 2),
        "root_total_distance_cm": round(total_root_dist, 2),
        "root_net_yaw_deg": round(root_yaws_deg[-1] - root_yaws_deg[0], 2) if root_yaws_deg else 0.0,
        "foot_skate_mean_cm_s": round(skate_mean, 2),
        "foot_skate_p95_cm_s": round(skate_p95, 2),
        "foot_skate_max_cm_s": round(skate_max, 2),
        "contact_samples_l": int(sum(1 for v in contact_l if v > 0.5)),
        "contact_samples_r": int(sum(1 for v in contact_r if v > 0.5)),
        "contact_samples_total": len(skate_samples),
        "sole_min_z_l_cm": round(min(sole_l_z), 3) if sole_l_z else 0.0,
        "sole_min_z_r_cm": round(min(sole_r_z), 3) if sole_r_z else 0.0,
        "max_joint_velocity_cm_s": round(max_jvel, 2),
        "max_joint_velocity_bone": max_jvel_bone,
        "max_joint_velocity_frame": max_jvel_frame,
        "joint_velocity_glitch_count": len(glitches),
        "joint_velocity_glitches": glitches[:25],
        "detected_in_place_source": detected_in_place,
        "foot_contact_curves": {
            "fps": fps,
            "height_threshold_cm": FOOT_CONTACT_HEIGHT_MAX_CM,
            "vz_threshold_cm_s": FOOT_CONTACT_VZ_MAX_CM_S,
            "foot_contact_l": contact_l,
            "foot_contact_r": contact_r,
        },
    }


def _bake_action_on_ashfield_rig(
    target_arm,
    action_name: str,
    aligned_frames: list[dict[str, Matrix]],
    contact_l: list[float],
    contact_r: list[float],
):
    """Write a sign-continuous 59-bone Blender Action with true root motion + foot-contact custom curves."""
    import HurlerCommon as common  # noqa: E402

    old = bpy.data.actions.get(action_name)
    if old is not None:
        bpy.data.actions.remove(old)

    action = bpy.data.actions.new(action_name)
    action.use_fake_user = True
    n = len(aligned_frames)

    if target_arm.animation_data is None:
        target_arm.animation_data_create()
    target_arm.animation_data.action = None

    # Ensure custom properties exist on the armature for FBX curve export.
    target_arm["foot_contact_l"] = 0.0
    target_arm["foot_contact_r"] = 0.0

    for pb in target_arm.pose.bones:
        pb.rotation_mode = "QUATERNION"
        pb.location = (0.0, 0.0, 0.0)
        pb.rotation_quaternion = (1.0, 0.0, 0.0, 0.0)
        pb.scale = (1.0, 1.0, 1.0)

    bones = list(common.SKELETON_BONES)
    rest_local = {b.name: b.matrix_local.copy() for b in target_arm.data.bones}
    parent_of = {b.name: (b.parent.name if b.parent else None) for b in target_arm.data.bones}
    rel_rest_inv = {}
    for b in target_arm.data.bones:
        if b.parent:
            rel_rest_inv[b.name] = (b.parent.matrix_local.inverted() @ b.matrix_local).inverted()
        else:
            rel_rest_inv[b.name] = b.matrix_local.inverted()

    # Pre-decompose basis transforms with sign-continuous quaternions per bone.
    bone_locs: dict[str, list[tuple[float, float, float]]] = {b: [] for b in bones}
    bone_quats: dict[str, list[tuple[float, float, float, float]]] = {b: [] for b in bones}
    prev_q: dict[str, Quaternion] = {}

    for fr in aligned_frames:
        for bname in bones:
            p_name = parent_of[bname]
            if p_name is None:
                basis = rel_rest_inv[bname] @ fr[bname]
            else:
                basis = rel_rest_inv[bname] @ (fr[p_name].inverted() @ fr[bname])
            loc, quat, _ = basis.decompose()
            quat.normalize()
            if bname in prev_q and prev_q[bname].dot(quat) < 0.0:
                quat = -quat
            prev_q[bname] = quat.copy()
            bone_locs[bname].append((float(loc.x), float(loc.y), float(loc.z)))
            bone_quats[bname].append((float(quat.w), float(quat.x), float(quat.y), float(quat.z)))

    def _put_fcurve(data_path: str, index: int, group: str | None, values: list[float]) -> None:
        fc = action.fcurves.new(data_path=data_path, index=index, action_group=group or "")
        span = (max(values) - min(values)) if values else 0.0
        key_count = n if span > 1e-7 else 1
        fc.keyframe_points.add(key_count)
        coords: list[float] = []
        for f in range(key_count):
            coords.append(float(f))
            coords.append(float(values[f]))
        fc.keyframe_points.foreach_set("co", coords)
        for kp in fc.keyframe_points:
            kp.interpolation = "LINEAR"
        fc.update()

    for bname in bones:
        qs = bone_quats[bname]
        for idx in range(4):
            _put_fcurve(f'pose.bones["{bname}"].rotation_quaternion', idx, bname, [q[idx] for q in qs])
        ls = bone_locs[bname]
        # Always write translation on root, pelvis, and any bone with non-trivial local translation.
        max_loc = max(max(abs(v[0]), abs(v[1]), abs(v[2])) for v in ls)
        if bname in ("root", "pelvis", "hurley_grip_r") or max_loc > 1e-4:
            for idx in range(3):
                _put_fcurve(f'pose.bones["{bname}"].location', idx, bname, [v[idx] for v in ls])

    # Write foot-contact custom animation curves onto the armature action.
    _put_fcurve('["foot_contact_l"]', 0, "FootContacts", contact_l)
    _put_fcurve('["foot_contact_r"]', 0, "FootContacts", contact_r)

    # Bind action AFTER fcurves exist so Blender 4.5 slotted actions attach slots[0] cleanly.
    target_arm.animation_data.action = action
    if hasattr(target_arm.animation_data, "action_slot") and hasattr(action, "slots") and len(action.slots) > 0:
        target_arm.animation_data.action_slot = action.slots[0]

    return action


def ingest_single_fbx_blender(
    fbx_path: Path,
    shot: str,
    variant: str,
    take: str,
    out_dir: Path,
    args: argparse.Namespace,
) -> dict:
    """Ingest, retarget, extract root motion, generate foot contacts, validate, and export/quarantine one FBX."""
    import HurlerCommon as common  # noqa: E402

    common.use_centimetres()
    target_arm = bpy.data.objects.get(common.ARMATURE_OBJECT)
    if target_arm is None or target_arm.type != "ARMATURE":
        raise RuntimeError(
            f'Expected armature "{common.ARMATURE_OBJECT}" in Art\\AshfieldHurlerRig.blend.'
        )
    common.verify_skeleton(target_arm)

    clip_name = build_clip_name(shot, variant, take)
    log(f"Ingesting {fbx_path.name} -> {clip_name}")

    world_frames, import_meta = _sample_fbx_world_poses(fbx_path, target_arm, args.fps)
    original_frames = len(world_frames)

    # Trim leading/trailing T-pose / A-pose calibration frames unless disabled.
    trim_start, trim_end = 0, original_frames - 1
    if not args.no_trim and original_frames > args.min_frames + 4:
        pelvis_series = [tuple(fr["pelvis"].translation) for fr in world_frames]
        joint_series = {
            j: [tuple(fr[j].translation) for fr in world_frames]
            for j in ("pelvis", "upperarm_l", "lowerarm_l", "hand_l", "upperarm_r", "lowerarm_r", "hand_r", "foot_l", "foot_r")
            if j in world_frames[0]
        }
        trim_start, trim_end = _detect_static_calibration_pose(pelvis_series, joint_series, args.fps)
        world_frames = world_frames[trim_start:trim_end + 1]

    trimmed_leading = trim_start
    trimmed_trailing = (original_frames - 1) - trim_end
    final_frames = len(world_frames)

    # Extract true ground-plane root motion (Z = 0, facing yaw from hips) & align frame 0.
    aligned_frames, root_positions, root_yaws_deg, ground_z_offset = _extract_root_motion_and_align(
        world_frames, target_arm
    )

    metrics = _compute_metrics_and_contacts(
        aligned_frames, root_positions, root_yaws_deg, target_arm, args.fps
    )

    missing_contract = [b for b in common.SKELETON_BONES if b not in aligned_frames[0]]
    report = {
        "schema_version": 1,
        "clip_name": clip_name,
        "shot": _sanitize_token(shot),
        "variant": _sanitize_token(variant),
        "take": _sanitize_token(take),
        "source_fbx": str(fbx_path.resolve()),
        "fps": args.fps,
        "original_frames": original_frames,
        "trimmed_leading_frames": trimmed_leading,
        "trimmed_trailing_frames": trimmed_trailing,
        "final_frames": final_frames,
        "duration_s": round(max(0, final_frames - 1) / max(args.fps, 1.0), 4),
        "ground_z_offset_applied_cm": round(ground_z_offset, 3),
        "skeleton_bone_count": len(common.SKELETON_BONES),
        "missing_contract_bones": missing_contract,
        "root_motion_extracted": True,
        "root_start_cm": [round(v, 3) for v in root_positions[0]],
        "root_end_cm": [round(v, 3) for v in root_positions[-1]],
        "import_meta": import_meta,
        **metrics,
    }

    passed, failures = evaluate_validation_report(
        report,
        max_joint_vel_cm_s=args.max_joint_vel_cm_s,
        max_skate_p95_cm_s=args.max_skate_p95_cm_s,
        max_root_speed_cm_s=args.max_root_speed_cm_s,
        min_frames=args.min_frames,
        allow_in_place_skate=args.allow_in_place_skate,
    )
    report["passed"] = passed
    report["quarantined"] = not passed
    report["status"] = "PASSED" if passed else "QUARANTINED"
    report["failure_reasons"] = failures
    report["skeleton"] = "legacy"
    report["target_skeleton_asset"] = LEGACY_SKELETON_ASSET

    out_dir.mkdir(parents=True, exist_ok=True)
    exported_fbx: Path | None = None
    if not args.validate_only:
        action = _bake_action_on_ashfield_rig(
            target_arm,
            clip_name,
            aligned_frames,
            metrics["foot_contact_curves"]["foot_contact_l"],
            metrics["foot_contact_curves"]["foot_contact_r"],
        )
        exported_fbx = out_dir / f"{clip_name}.fbx"
        common.check_units()
        scene = bpy.context.scene
        if target_arm.animation_data is None:
            target_arm.animation_data_create()
        target_arm.animation_data.action = action
        scene.frame_start, scene.frame_end = 0, final_frames - 1
        bpy.ops.object.select_all(action="DESELECT")
        target_arm.select_set(True)
        bpy.context.view_layer.objects.active = target_arm
        bpy.ops.export_scene.fbx(
            filepath=str(exported_fbx),
            object_types={"ARMATURE"},
            use_custom_props=True,
            bake_anim=True,
            bake_anim_use_all_actions=False,
            bake_anim_use_nla_strips=False,
            bake_anim_force_startend_keying=True,
            bake_anim_step=1.0,
            bake_anim_simplify_factor=0.0,
            **common._COMMON,
        )

    report_path = out_dir / f"{clip_name}_report.json"
    final_fbx, final_report = route_clip_artifacts(exported_fbx, report_path, report, out_dir)

    log(
        f"  [{report['status']:<11}] {clip_name} | {final_frames}f ({report['duration_s']:.2f}s) | "
        f"trim=(-{trimmed_leading}/-{trimmed_trailing}) | "
        f"root_spd={report['root_speed_min_cm_s']:.1f}/{report['root_speed_mean_cm_s']:.1f}/{report['root_speed_max_cm_s']:.1f} cm/s | "
        f"skate={report['foot_skate_mean_cm_s']:.1f}/p95={report['foot_skate_p95_cm_s']:.1f} cm/s "
        f"(contacts L:{report['contact_samples_l']} R:{report['contact_samples_r']}) | "
        f"max_jvel={report['max_joint_velocity_cm_s']:.1f} cm/s ({report['max_joint_velocity_bone']}@{report['max_joint_velocity_frame']})"
    )
    if failures:
        for reason in failures:
            log(f"    QUARANTINE REASON: {reason}")
    log(f"  Report: {final_report}")
    if final_fbx:
        log(f"  FBX:    {final_fbx}")

    return report


# --------------------------------------------------------------------------------------------- UE5 SK_UEFN_Mannequin ingest
def _configure_cm_scene(fps: float) -> None:
    scene = bpy.context.scene
    scene.unit_settings.system = "METRIC"
    scene.unit_settings.scale_length = 0.01
    scene.unit_settings.length_unit = "CENTIMETERS"
    scene.render.fps = max(1, int(round(fps)))
    scene.render.fps_base = 1.0


def _extract_root_motion_and_align_ue5(
    world_frames: list[dict[str, Matrix]],
    target_arm,
    has_root_bone: bool,
) -> tuple[list[dict[str, Matrix]], list[tuple[float, float, float]], list[float], float]:
    """Extract true ground-plane root motion on UE5 SK_UEFN_Mannequin (Z=0 pelvis projection + smoothed hip yaw)."""
    rest_root = target_arm.data.bones["root"].matrix_local.copy() if has_root_bone else Matrix.Identity(4)
    n = len(world_frames)

    raw_px = [float(fr["pelvis"].translation.x) for fr in world_frames]
    raw_py = [float(fr["pelvis"].translation.y) for fr in world_frames]
    raw_yaws = [
        _compute_hip_yaw_rad(
            fr["pelvis"],
            tuple(fr["thigh_l"].translation) if "thigh_l" in fr else None,
            tuple(fr["thigh_r"].translation) if "thigh_r" in fr else None,
        )
        for fr in world_frames
    ]
    unwrapped_yaws = _unwrap_angles(raw_yaws)
    smooth_yaws = _gaussian_smooth_list(unwrapped_yaws, sigma=1.5)

    origin_x, origin_y = raw_px[0], raw_py[0]
    yaw0 = smooth_yaws[0]
    align_rot = Matrix.Rotation(-yaw0, 4, "Z")

    rest_foot_l_z = float(target_arm.data.bones["foot_l"].head_local.z)
    rest_ball_l_z = float(target_arm.data.bones["ball_l"].head_local.z)
    rest_foot_r_z = float(target_arm.data.bones["foot_r"].head_local.z)
    rest_ball_r_z = float(target_arm.data.bones["ball_r"].head_local.z)
    ankle_off_l = max(0.0, rest_foot_l_z - rest_ball_l_z)
    ankle_off_r = max(0.0, rest_foot_r_z - rest_ball_r_z)

    min_soles: list[float] = []
    for fr in world_frames:
        sl = min(float(fr["ball_l"].translation.z), float(fr["foot_l"].translation.z) - ankle_off_l)
        sr = min(float(fr["ball_r"].translation.z), float(fr["foot_r"].translation.z) - ankle_off_r)
        min_soles.append(min(sl, sr))
    p5_sole = _percentile(min_soles, 5.0)
    ground_z_offset = -p5_sole if (p5_sole < -0.5 or p5_sole > 5.0) else 0.0

    aligned_frames: list[dict[str, Matrix]] = []
    root_positions: list[tuple[float, float, float]] = []
    root_yaws_deg: list[float] = []

    for f in range(n):
        fr_in = world_frames[f]
        fr_out: dict[str, Matrix] = {}

        for bname, mat in fr_in.items():
            if bname == "root":
                continue
            shifted_loc = Vector((
                mat.translation.x - origin_x,
                mat.translation.y - origin_y,
                mat.translation.z + ground_z_offset,
            ))
            aligned_loc = align_rot @ shifted_loc
            aligned_rot = align_rot @ mat.to_3x3().to_4x4()
            fr_out[bname] = Matrix.Translation(aligned_loc) @ aligned_rot

        pel_aligned = fr_out["pelvis"].translation
        root_loc = Vector((pel_aligned.x, pel_aligned.y, 0.0))
        rel_yaw = smooth_yaws[f] - yaw0
        fr_out["root"] = Matrix.Translation(root_loc) @ Matrix.Rotation(rel_yaw, 4, "Z") @ rest_root

        aligned_frames.append(fr_out)
        root_positions.append((float(root_loc.x), float(root_loc.y), 0.0))
        root_yaws_deg.append(math.degrees(rel_yaw))

    return aligned_frames, root_positions, root_yaws_deg, ground_z_offset


def _ensure_ue5_root_bone(target_arm) -> None:
    """Ensure ``target_arm`` is named ``Armature`` with an explicit identity ``root`` edit bone for UE5 FBX import.

    UE exports ``AnimSequence`` with ``root`` as the top FBX node, which Blender imports as an Armature object named
    ``root`` with no ``root`` edit bone. Re-exporting an Armature object named ``root`` causes UE's FBX importer to
    drop the Armature container and lose the ``root`` animation track. Naming the Armature object ``Armature`` and
    promoting an explicit identity ``root`` edit bone (parent of ``pelvis``, ``ik_foot_root``, ``ik_hand_root``, etc.)
    matches UE's canonical ``SK_UEFN_Mannequin`` skeleton contract bit-for-bit.
    """
    target_arm.name = "Armature"
    if "root" in target_arm.data.bones:
        target_arm.data.bones["root"].use_deform = True
        return

    bpy.ops.object.select_all(action="DESELECT")
    target_arm.select_set(True)
    bpy.context.view_layer.objects.active = target_arm
    bpy.ops.object.mode_set(mode="EDIT")
    edit_bones = target_arm.data.edit_bones
    top_level = [eb for eb in edit_bones if eb.parent is None]

    root_eb = edit_bones.new("root")
    root_eb.head = Vector((0.0, 0.0, 0.0))
    root_eb.tail = Vector((0.0, 10.0, 0.0))
    root_eb.roll = 0.0
    root_eb.use_deform = True

    for eb in top_level:
        eb.use_connect = False
        eb.parent = root_eb

    bpy.ops.object.mode_set(mode="OBJECT")


def _bake_action_on_ue5_rig(
    target_arm,
    action_name: str,
    aligned_frames: list[dict[str, Matrix]],
    root_positions: list[tuple[float, float, float]],
    root_yaws_deg: list[float],
    contact_l: list[float],
    contact_r: list[float],
):
    """Write a sign-continuous UE5 SK_UEFN_Mannequin Blender Action with true root motion + foot-contact curves."""
    _ensure_ue5_root_bone(target_arm)

    old = bpy.data.actions.get(action_name)
    if old is not None:
        bpy.data.actions.remove(old)

    action = bpy.data.actions.new(action_name)
    action.use_fake_user = True
    n = len(aligned_frames)

    if target_arm.animation_data is None:
        target_arm.animation_data_create()
    target_arm.animation_data.action = None

    target_arm["foot_contact_l"] = 0.0
    target_arm["foot_contact_r"] = 0.0

    target_arm.location = (0.0, 0.0, 0.0)
    target_arm.rotation_mode = "XYZ"
    target_arm.rotation_euler = (0.0, 0.0, 0.0)
    target_arm.scale = (1.0, 1.0, 1.0)

    for pb in target_arm.pose.bones:
        pb.rotation_mode = "QUATERNION"
        pb.location = (0.0, 0.0, 0.0)
        pb.rotation_quaternion = (1.0, 0.0, 0.0, 0.0)
        pb.scale = (1.0, 1.0, 1.0)

    bones = [b.name for b in target_arm.data.bones]
    parent_of = {b.name: (b.parent.name if b.parent else None) for b in target_arm.data.bones}
    rel_rest_inv: dict[str, Matrix] = {}
    for b in target_arm.data.bones:
        if b.parent:
            rel_rest_inv[b.name] = (b.parent.matrix_local.inverted() @ b.matrix_local).inverted()
        else:
            rel_rest_inv[b.name] = b.matrix_local.inverted()

    rest_root = target_arm.data.bones["root"].matrix_local.copy()
    bone_locs: dict[str, list[tuple[float, float, float]]] = {b: [] for b in bones}
    bone_quats: dict[str, list[tuple[float, float, float, float]]] = {b: [] for b in bones}
    prev_q: dict[str, Quaternion] = {}

    for f_idx, fr in enumerate(aligned_frames):
        # Author root matrix using target_arm's actual root rest matrix so basis aligns identically.
        rx, ry, rz = root_positions[f_idx]
        root_world = Matrix.Translation((rx, ry, rz)) @ Matrix.Rotation(math.radians(root_yaws_deg[f_idx]), 4, "Z") @ rest_root
        for bname in bones:
            if bname == "root":
                basis = rel_rest_inv["root"] @ root_world
            else:
                p_name = parent_of[bname]
                parent_mat = root_world if p_name == "root" else fr[p_name]
                basis = rel_rest_inv[bname] @ (parent_mat.inverted() @ fr[bname])
            loc, quat, _ = basis.decompose()
            quat.normalize()
            if bname in prev_q and prev_q[bname].dot(quat) < 0.0:
                quat = -quat
            prev_q[bname] = quat.copy()
            bone_locs[bname].append((float(loc.x), float(loc.y), float(loc.z)))
            bone_quats[bname].append((float(quat.w), float(quat.x), float(quat.y), float(quat.z)))

    def _put_fcurve(data_path: str, index: int, group: str | None, values: list[float]) -> None:
        fc = action.fcurves.new(data_path=data_path, index=index, action_group=group or "")
        span = (max(values) - min(values)) if values else 0.0
        key_count = n if span > 1e-7 else 1
        fc.keyframe_points.add(key_count)
        coords: list[float] = []
        for f in range(key_count):
            coords.append(float(f))
            coords.append(float(values[f]))
        fc.keyframe_points.foreach_set("co", coords)
        for kp in fc.keyframe_points:
            kp.interpolation = "LINEAR"
        fc.update()

    for bname in bones:
        qs = bone_quats[bname]
        for idx in range(4):
            _put_fcurve(f'pose.bones["{bname}"].rotation_quaternion', idx, bname, [q[idx] for q in qs])
        ls = bone_locs[bname]
        max_loc = max(max(abs(v[0]), abs(v[1]), abs(v[2])) for v in ls)
        if bname in ("root", "pelvis", "ik_foot_root", "ik_hand_root") or max_loc > 1e-4:
            for idx in range(3):
                _put_fcurve(f'pose.bones["{bname}"].location', idx, bname, [v[idx] for v in ls])

    _put_fcurve('["foot_contact_l"]', 0, "FootContacts", contact_l)
    _put_fcurve('["foot_contact_r"]', 0, "FootContacts", contact_r)

    # Bind action AFTER fcurves exist so Blender 4.5 slotted actions attach slots[0] cleanly.
    target_arm.animation_data.action = action
    if hasattr(target_arm.animation_data, "action_slot") and hasattr(action, "slots") and len(action.slots) > 0:
        target_arm.animation_data.action_slot = action.slots[0]
    bpy.context.scene.frame_set(0)
    bpy.context.view_layer.update()
    return action


def ingest_single_fbx_ue5_blender(
    fbx_path: Path,
    shot: str,
    variant: str,
    take: str,
    out_dir: Path,
    args: argparse.Namespace,
) -> dict:
    """Ingest, root-motion extract, foot-contact author, validate, and export/quarantine one FBX on SK_UEFN_Mannequin."""
    _configure_cm_scene(args.fps)
    clip_name = build_clip_name(shot, variant, take)
    log(f"Ingesting (UE5 SK_UEFN_Mannequin) {fbx_path.name} -> {clip_name}")

    before_objs = set(bpy.data.objects)
    before_actions = set(bpy.data.actions)

    bpy.ops.import_scene.fbx(
        filepath=str(fbx_path),
        use_anim=True,
        ignore_leaf_bones=False,
        automatic_bone_orientation=False,
    )

    new_objs = [o for o in bpy.data.objects if o not in before_objs]
    new_actions = [a for a in bpy.data.actions if a not in before_actions]
    src_arms = [o for o in new_objs if o.type == "ARMATURE"]
    if not src_arms:
        for obj in new_objs:
            bpy.data.objects.remove(obj, do_unlink=True)
        raise RuntimeError(f"No armature found in imported FBX: {fbx_path}")

    src_arm = src_arms[0]
    src_action = src_arm.animation_data.action if (src_arm.animation_data and src_arm.animation_data.action) else None
    if src_action is None and new_actions:
        src_action = new_actions[0]
        if src_arm.animation_data is None:
            src_arm.animation_data_create()
        src_arm.animation_data.action = src_action
    if src_action is None:
        for obj in new_objs:
            bpy.data.objects.remove(obj, do_unlink=True)
        raise RuntimeError(f"No animation action found in imported FBX: {fbx_path}")

    scene = bpy.context.scene
    src_fps = float(scene.render.fps) / max(float(scene.render.fps_base), 1e-6)
    f_start = int(round(src_action.frame_range[0]))
    f_end = int(round(src_action.frame_range[1]))
    if f_end <= f_start:
        f_end = f_start + 1

    src_bone_names = [b.name for b in src_arm.data.bones]
    ue5_non_root_contract = [b for b in UE5_CONTRACT_BONES if b != "root"]
    is_native_ue5 = all(b in src_bone_names for b in ue5_non_root_contract)

    ref_objs: list = []
    ref_actions: list = []
    if is_native_ue5:
        target_arm = src_arm
        target_bones = list(src_bone_names)
        bone_map = {b: b for b in target_bones}
    else:
        if args.reference_fbx is None or not Path(args.reference_fbx).is_file():
            for obj in new_objs:
                bpy.data.objects.remove(obj, do_unlink=True)
            raise RuntimeError(
                f"Input FBX {fbx_path.name} is not natively on SK_UEFN_Mannequin (missing UE5 contract bones). "
                "Supply --reference-fbx <SK_UEFN_Mannequin.fbx> for cross-skeleton UE5 retargeting, "
                "or pass --skeleton legacy for Art\\AshfieldHurlerRig.blend."
            )
        ref_before_objs = set(bpy.data.objects)
        ref_before_actions = set(bpy.data.actions)
        bpy.ops.import_scene.fbx(
            filepath=str(Path(args.reference_fbx).resolve()),
            use_anim=False,
            ignore_leaf_bones=False,
            automatic_bone_orientation=False,
        )
        ref_objs = [o for o in bpy.data.objects if o not in ref_before_objs]
        ref_actions = [a for a in bpy.data.actions if a not in ref_before_actions]
        ref_arms = [o for o in ref_objs if o.type == "ARMATURE"]
        if not ref_arms:
            raise RuntimeError(f"No armature found in --reference-fbx: {args.reference_fbx}")
        target_arm = ref_arms[0]
        target_bones = [b.name for b in target_arm.data.bones]
        bone_map, _ = _build_bone_map(src_bone_names, target_bones)

    has_root_bone = "root" in target_arm.data.bones

    pelvis_src_name = bone_map.get("pelvis")
    if not pelvis_src_name:
        raise RuntimeError(f"Could not find pelvis/hips bone in source skeleton: {src_bone_names[:20]}")

    scene.frame_set(f_start)
    bpy.context.view_layer.update()
    pelvis_h = abs((src_arm.matrix_world @ src_arm.pose.bones[pelvis_src_name].head).z)
    unit_scale = 100.0 if (0.2 < pelvis_h < 3.0) else 1.0

    rest_mats_target = {b.name: b.matrix_local.copy() for b in target_arm.data.bones}
    leg_scale = 1.0
    if not is_native_ue5 and all(k in bone_map for k in ("thigh_l", "calf_l", "foot_l")):
        ue5_leg_len = (
            (rest_mats_target["thigh_l"].translation - rest_mats_target["calf_l"].translation).length
            + (rest_mats_target["calf_l"].translation - rest_mats_target["foot_l"].translation).length
        )
        tl = (src_arm.matrix_world @ src_arm.data.bones[bone_map["thigh_l"]].head_local) * unit_scale
        cl = (src_arm.matrix_world @ src_arm.data.bones[bone_map["calf_l"]].head_local) * unit_scale
        fl = (src_arm.matrix_world @ src_arm.data.bones[bone_map["foot_l"]].head_local) * unit_scale
        src_leg_len = (tl - cl).length + (cl - fl).length
        if src_leg_len > 10.0:
            leg_scale = ue5_leg_len / src_leg_len

    total_pos_scale = unit_scale * leg_scale

    src_rest_world_rot: dict[str, Matrix] = {}
    if not is_native_ue5:
        src_arm_rot = src_arm.matrix_world.to_3x3().normalized()
        for tgt_name, src_name in bone_map.items():
            b_rest = src_arm.data.bones[src_name].matrix_local.to_3x3().normalized()
            src_rest_world_rot[tgt_name] = (src_arm_rot @ b_rest).to_4x4()

    parent_of = {b.name: (b.parent.name if b.parent else None) for b in target_arm.data.bones}
    rel_rest = {}
    for b in target_arm.data.bones:
        if b.parent:
            rel_rest[b.name] = b.parent.matrix_local.inverted() @ b.matrix_local
        else:
            rel_rest[b.name] = b.matrix_local.copy()

    duration_s = (f_end - f_start) / max(src_fps, 1.0)
    out_frames = max(2, int(round(duration_s * args.fps)) + 1)
    sample_times = [f_start + (i / float(out_frames - 1)) * (f_end - f_start) for i in range(out_frames)]

    world_frames: list[dict[str, Matrix]] = []
    for sample_f in sample_times:
        f_int = int(math.floor(sample_f))
        subframe = float(sample_f - f_int)
        scene.frame_set(f_int, subframe=subframe)
        bpy.context.view_layer.update()

        mw = src_arm.matrix_world
        frame_mats: dict[str, Matrix] = {}

        if is_native_ue5:
            for bname in target_bones:
                pb = src_arm.pose.bones[bname]
                m = mw @ pb.matrix
                loc, rot, _ = m.decompose()
                frame_mats[bname] = Matrix.Translation(loc * unit_scale) @ rot.to_matrix().to_4x4()
            if not has_root_bone:
                rm_loc, rm_rot, _ = mw.decompose()
                frame_mats["root"] = Matrix.Translation(rm_loc * unit_scale) @ rm_rot.to_matrix().to_4x4()
        else:
            for bname in target_bones:
                if bname == "root":
                    frame_mats["root"] = rest_mats_target["root"].copy()
                    continue
                p_name = parent_of[bname]
                if bname == "pelvis":
                    pb = src_arm.pose.bones[bone_map["pelvis"]]
                    m_src = mw @ pb.matrix
                    p_loc = m_src.translation * total_pos_scale
                    r_src = m_src.to_3x3().normalized().to_4x4()
                    r_delta = r_src @ src_rest_world_rot["pelvis"].inverted()
                    r_tgt = r_delta @ rest_mats_target["pelvis"].to_3x3().to_4x4()
                    frame_mats["pelvis"] = Matrix.Translation(p_loc) @ r_tgt
                    continue
                parent_mat = frame_mats[p_name] if p_name is not None else Matrix.Identity(4)
                default_mat = parent_mat @ rel_rest[bname]
                if bname in HELPER_BONES or bname not in bone_map:
                    frame_mats[bname] = default_mat
                else:
                    pb = src_arm.pose.bones[bone_map[bname]]
                    m_src = mw @ pb.matrix
                    r_src = m_src.to_3x3().normalized().to_4x4()
                    r_delta = r_src @ src_rest_world_rot[bname].inverted()
                    r_tgt = r_delta @ rest_mats_target[bname].to_3x3().to_4x4()
                    frame_mats[bname] = Matrix.Translation(default_mat.translation) @ r_tgt
            if not has_root_bone:
                frame_mats["root"] = Matrix.Identity(4)

        world_frames.append(frame_mats)

    import_meta = {
        "source_fps": round(src_fps, 3),
        "source_frame_range": [f_start, f_end],
        "source_bone_count": len(src_bone_names),
        "target_bone_count": len(target_bones) + (0 if has_root_bone else 1),
        "mapped_bone_count": len(bone_map),
        "native_ue5_skeleton": is_native_ue5,
        "root_is_armature_object": not has_root_bone,
        "unit_scale_applied": round(unit_scale, 4),
        "leg_scale_applied": round(leg_scale, 4),
    }

    original_frames = len(world_frames)
    trim_start, trim_end = 0, original_frames - 1
    if not args.no_trim and original_frames > args.min_frames + 4:
        pelvis_series = [tuple(fr["pelvis"].translation) for fr in world_frames]
        joint_series = {
            j: [tuple(fr[j].translation) for fr in world_frames]
            for j in ("pelvis", "upperarm_l", "lowerarm_l", "hand_l", "upperarm_r", "lowerarm_r", "hand_r", "foot_l", "foot_r")
            if j in world_frames[0]
        }
        trim_start, trim_end = _detect_static_calibration_pose(pelvis_series, joint_series, args.fps)
        world_frames = world_frames[trim_start:trim_end + 1]

    trimmed_leading = trim_start
    trimmed_trailing = (original_frames - 1) - trim_end
    final_frames = len(world_frames)

    aligned_frames, root_positions, root_yaws_deg, ground_z_offset = _extract_root_motion_and_align_ue5(
        world_frames, target_arm, has_root_bone
    )
    metrics = _compute_metrics_and_contacts(
        aligned_frames, root_positions, root_yaws_deg, target_arm, args.fps
    )

    missing_contract = [b for b in UE5_CONTRACT_BONES if b not in aligned_frames[0]]
    report = {
        "schema_version": 2,
        "skeleton": "ue5",
        "target_skeleton_asset": UE5_SKELETON_ASSET,
        "clip_name": clip_name,
        "shot": _sanitize_token(shot),
        "variant": _sanitize_token(variant),
        "take": _sanitize_token(take),
        "source_fbx": str(fbx_path.resolve()),
        "fps": args.fps,
        "original_frames": original_frames,
        "trimmed_leading_frames": trimmed_leading,
        "trimmed_trailing_frames": trimmed_trailing,
        "final_frames": final_frames,
        "duration_s": round(max(0, final_frames - 1) / max(args.fps, 1.0), 4),
        "ground_z_offset_applied_cm": round(ground_z_offset, 3),
        "skeleton_bone_count": len(target_bones) + (0 if has_root_bone else 1),
        "missing_contract_bones": missing_contract,
        "root_motion_extracted": True,
        "root_start_cm": [round(v, 3) for v in root_positions[0]],
        "root_end_cm": [round(v, 3) for v in root_positions[-1]],
        "import_meta": import_meta,
        **metrics,
    }

    passed, failures = evaluate_validation_report(
        report,
        max_joint_vel_cm_s=args.max_joint_vel_cm_s,
        max_skate_p95_cm_s=args.max_skate_p95_cm_s,
        max_root_speed_cm_s=args.max_root_speed_cm_s,
        min_frames=args.min_frames,
        allow_in_place_skate=args.allow_in_place_skate,
    )
    report["passed"] = passed
    report["quarantined"] = not passed
    report["status"] = "PASSED" if passed else "QUARANTINED"
    report["failure_reasons"] = failures

    out_dir.mkdir(parents=True, exist_ok=True)
    exported_fbx: Path | None = None
    baked_action = None
    if not args.validate_only:
        _configure_cm_scene(args.fps)
        baked_action = _bake_action_on_ue5_rig(
            target_arm,
            clip_name,
            aligned_frames,
            root_positions,
            root_yaws_deg,
            metrics["foot_contact_curves"]["foot_contact_l"],
            metrics["foot_contact_curves"]["foot_contact_r"],
        )
        exported_fbx = out_dir / f"{clip_name}.fbx"
        scene.frame_start, scene.frame_end = 0, final_frames - 1
        bpy.ops.object.select_all(action="DESELECT")
        target_arm.select_set(True)
        bpy.context.view_layer.objects.active = target_arm
        bpy.ops.export_scene.fbx(
            filepath=str(exported_fbx),
            object_types={"ARMATURE"},
            use_custom_props=True,
            bake_anim=True,
            bake_anim_use_all_actions=False,
            bake_anim_use_nla_strips=False,
            bake_anim_force_startend_keying=True,
            bake_anim_step=1.0,
            bake_anim_simplify_factor=0.0,
            **UE5_FBX_EXPORT_COMMON,
        )

    # Clean up temporary imported objects/actions so batch ingest runs cleanly.
    for obj in [*new_objs, *ref_objs]:
        if obj.name in bpy.data.objects:
            bpy.data.objects.remove(obj, do_unlink=True)
    for act in [*new_actions, *ref_actions, *([baked_action] if baked_action is not None else [])]:
        if act.name in bpy.data.actions and act.users == 0:
            bpy.data.actions.remove(act)

    report_path = out_dir / f"{clip_name}_report.json"
    final_fbx, final_report = route_clip_artifacts(exported_fbx, report_path, report, out_dir)

    log(
        f"  [{report['status']:<11}] {clip_name} (UE5) | {final_frames}f ({report['duration_s']:.2f}s) | "
        f"trim=(-{trimmed_leading}/-{trimmed_trailing}) | "
        f"root_spd={report['root_speed_min_cm_s']:.1f}/{report['root_speed_mean_cm_s']:.1f}/{report['root_speed_max_cm_s']:.1f} cm/s | "
        f"skate={report['foot_skate_mean_cm_s']:.1f}/p95={report['foot_skate_p95_cm_s']:.1f} cm/s "
        f"(contacts L:{report['contact_samples_l']} R:{report['contact_samples_r']}) | "
        f"max_jvel={report['max_joint_velocity_cm_s']:.1f} cm/s ({report['max_joint_velocity_bone']}@{report['max_joint_velocity_frame']})"
    )
    if failures:
        for reason in failures:
            log(f"    QUARANTINE REASON: {reason}")
    log(f"  Report: {final_report}")
    if final_fbx:
        log(f"  FBX:    {final_fbx}")

    return report


# --------------------------------------------------------------------------------------------- standalone validate-only
def validate_only_standalone(in_path: Path, out_dir: Path, args: argparse.Namespace) -> list[dict]:
    """Validate existing ``*_report.json`` files (and quarantine failing clips) without needing Blender."""
    in_path = in_path.resolve()
    out_dir = out_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    report_files: list[Path] = []
    if in_path.is_file():
        if in_path.name.endswith("_report.json"):
            report_files = [in_path]
        elif in_path.suffix.lower() == ".fbx":
            candidate = in_path.with_name(in_path.stem + "_report.json")
            if candidate.is_file():
                report_files = [candidate]
            else:
                raise FileNotFoundError(
                    f"Standalone --validate-only on raw FBX requires an accompanying {candidate.name} "
                    "or running inside Blender 4.5.17:\n"
                    f"  blender --background Art\\AshfieldHurlerRig.blend --python Tools\\IngestCapture.py -- "
                    f"--validate-only --in {in_path} --shot {args.shot} --variant {args.variant} --take {args.take} --out {out_dir}"
                )
        else:
            raise ValueError(f"Unsupported --in file for --validate-only: {in_path}")
    elif in_path.is_dir():
        report_files = sorted(
            p for p in in_path.rglob("*_report.json")
            if "_Quarantine" not in p.parts
        )
        if not report_files:
            raise FileNotFoundError(f"No *_report.json files found under {in_path}")
    else:
        raise FileNotFoundError(f"Input path not found: {in_path}")

    results: list[dict] = []
    for rep_path in report_files:
        report = json.loads(rep_path.read_text(encoding="utf-8"))
        passed, failures = evaluate_validation_report(
            report,
            max_joint_vel_cm_s=args.max_joint_vel_cm_s,
            max_skate_p95_cm_s=args.max_skate_p95_cm_s,
            max_root_speed_cm_s=args.max_root_speed_cm_s,
            min_frames=args.min_frames,
            allow_in_place_skate=args.allow_in_place_skate,
        )
        report["passed"] = passed
        report["quarantined"] = not passed
        report["status"] = "PASSED" if passed else "QUARANTINED"
        report["failure_reasons"] = failures

        clip_stem = rep_path.name[:-len("_report.json")]
        fbx_cand = rep_path.with_name(clip_stem + ".fbx")
        fbx_path = fbx_cand if fbx_cand.is_file() else None
        preserve_src = (rep_path.parent.resolve() != out_dir.resolve())
        route_clip_artifacts(fbx_path, rep_path, report, out_dir, preserve_source=preserve_src)
        log(f"[{report['status']:<11}] {clip_stem} (failures={len(failures)})")
        results.append(report)

    return results


def _resolve_clip_tokens(fbx_file: Path, idx: int, total_files: int, args: argparse.Namespace) -> tuple[str, str, str]:
    """Resolve ``(shot, variant, take)`` from explicit CLI args or an ``A_MM_HURL_<Shot>_<Variant>_<Take>`` stem."""
    match = CLIP_NAME_RE.match(fbx_file.stem)
    shot = args.shot if args.shot is not None else (match.group(1) if match else "Solo")
    variant = args.variant if args.variant is not None else (match.group(2) if match else "Base")
    if args.take is not None:
        base_take = args.take
    elif match:
        base_take = match.group(3)
    else:
        base_take = "Take01"

    if total_files == 1 or (match and args.take is None):
        return shot, variant, base_take

    try:
        base_num = int(base_take)
        take_label = f"{base_num + idx:02d}"
    except ValueError:
        take_label = f"{base_take}_{idx + 1:02d}"
    return shot, variant, take_label


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=(
            "Phase 6.3 headless capture ingest + root-motion extraction + foot-contact curve generator "
            "+ validation & quarantine pipeline for Ashfield Hurling (default: UE5 SK_UEFN_Mannequin)."
        )
    )
    parser.add_argument(
        "--skeleton",
        choices=("ue5", "legacy"),
        default="ue5",
        help="Target skeleton contract: 'ue5' (SK_UEFN_Mannequin, default) or 'legacy' (59-bone SK_AshfieldHurler_Skeleton).",
    )
    parser.add_argument(
        "--reference-fbx",
        type=Path,
        default=None,
        help="Optional UE5 SK_UEFN_Mannequin reference FBX when retargeting non-UE5 mocap with --skeleton ue5.",
    )
    parser.add_argument(
        "--in",
        dest="in_path",
        type=Path,
        required=True,
        help="Input FBX capture file, directory of FBX captures, or report JSON/dir (for --validate-only).",
    )
    parser.add_argument(
        "--shot",
        type=str,
        default=None,
        help="Hurling shot prefix (Solo, ReadyRun, SideStep, Hook, Shoulder, Keeper). Auto-parsed from A_MM_HURL_* if omitted.",
    )
    parser.add_argument(
        "--variant",
        type=str,
        default=None,
        help="Shot variant descriptor (e.g. Run, Cut90L, CatchHigh). Auto-parsed from A_MM_HURL_* if omitted.",
    )
    parser.add_argument(
        "--take",
        type=str,
        default=None,
        help="Take identifier (e.g. Take01). Auto-parsed from A_MM_HURL_* or auto-incremented for directories.",
    )
    parser.add_argument(
        "--out",
        type=Path,
        required=True,
        help="Output directory for validated A_MM_HURL_*.fbx + *_report.json (failures go to <out>/_Quarantine/).",
    )
    parser.add_argument(
        "--validate-only",
        action="store_true",
        help="Validate without exporting new FBX files (runs standalone on *_report.json or inside Blender on FBX).",
    )
    parser.add_argument("--fps", type=float, default=TARGET_FPS, help="Target sample rate in fps (default: 60.0).")
    parser.add_argument(
        "--max-joint-vel-cm-s",
        type=float,
        default=DEFAULT_MAX_JOINT_VEL_CM_S,
        help="Quarantine clips with any per-frame joint velocity exceeding this threshold (default: 1800 cm/s).",
    )
    parser.add_argument(
        "--max-skate-p95-cm-s",
        type=float,
        default=DEFAULT_MAX_SKATE_P95_CM_S,
        help="Quarantine clips with p95 foot skate exceeding this threshold (default: 45 cm/s).",
    )
    parser.add_argument(
        "--max-root-speed-cm-s",
        type=float,
        default=DEFAULT_MAX_ROOT_SPEED_CM_S,
        help="Quarantine clips with max root speed exceeding this threshold (default: 1400 cm/s).",
    )
    parser.add_argument(
        "--min-frames",
        type=int,
        default=DEFAULT_MIN_FRAMES,
        help="Minimum valid frame count after trimming (default: 12).",
    )
    parser.add_argument(
        "--allow-in-place-skate",
        action="store_true",
        help="Do not quarantine treadmill/in-place dry-run clips solely for high world-space foot skate.",
    )
    parser.add_argument(
        "--no-trim",
        action="store_true",
        help="Disable automatic leading/trailing T-pose and A-pose trimming.",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    in_path: Path = args.in_path.resolve()
    out_dir: Path = args.out.resolve()

    if bpy is None:
        if args.validate_only:
            results = validate_only_standalone(in_path, out_dir, args)
            passed_count = sum(1 for r in results if r.get("passed"))
            quarantined_count = len(results) - passed_count
            log(f"Standalone validation complete: {passed_count} passed, {quarantined_count} quarantined.")
            return 0
        raise RuntimeError(
            "IngestCapture.py requires Blender 4.5.17 for FBX retargeting & export (unless --validate-only is used).\n"
            "Run via:\n"
            "  blender --background --factory-startup --python-exit-code 1 --python Tools\\IngestCapture.py -- "
            "--skeleton ue5 --in <fbx_or_dir> --shot <Shot> --variant <Variant> --take <Take> --out <dir>"
        )

    if in_path.is_file():
        fbx_files = [in_path]
    elif in_path.is_dir():
        fbx_files = sorted(
            p for p in in_path.glob("*.fbx")
            if p.is_file()
        )
        if not fbx_files:
            raise FileNotFoundError(f"No .fbx files found in directory: {in_path}")
    else:
        raise FileNotFoundError(f"Input path does not exist: {in_path}")

    reports: list[dict] = []
    for idx, fbx_file in enumerate(fbx_files):
        shot_label, variant_label, take_label = _resolve_clip_tokens(fbx_file, idx, len(fbx_files), args)
        if args.skeleton == "ue5":
            rep = ingest_single_fbx_ue5_blender(fbx_file, shot_label, variant_label, take_label, out_dir, args)
        else:
            rep = ingest_single_fbx_blender(fbx_file, shot_label, variant_label, take_label, out_dir, args)
        reports.append(rep)

    passed_count = sum(1 for r in reports if r.get("passed"))
    quarantined_count = len(reports) - passed_count
    batch_summary = {
        "schema_version": 2,
        "skeleton": args.skeleton,
        "target_skeleton_asset": UE5_SKELETON_ASSET if args.skeleton == "ue5" else LEGACY_SKELETON_ASSET,
        "total_clips": len(reports),
        "passed": passed_count,
        "quarantined": quarantined_count,
        "clips": [
            {
                "clip_name": r["clip_name"],
                "status": r["status"],
                "quarantined": r["quarantined"],
                "frames": r["final_frames"],
                "foot_skate_mean_cm_s": r["foot_skate_mean_cm_s"],
                "foot_skate_p95_cm_s": r["foot_skate_p95_cm_s"],
                "root_speed_mean_cm_s": r["root_speed_mean_cm_s"],
                "root_speed_min_cm_s": r["root_speed_min_cm_s"],
                "root_speed_max_cm_s": r["root_speed_max_cm_s"],
                "max_joint_velocity_cm_s": r["max_joint_velocity_cm_s"],
                "failure_reasons": r["failure_reasons"],
                "output_fbx": r.get("output_fbx"),
                "output_report": r.get("output_report"),
            }
            for r in reports
        ],
    }
    summary_path = out_dir / "ingest_batch_summary.json"
    summary_path.write_text(json.dumps(batch_summary, indent=2) + "\n", encoding="utf-8", newline="\n")
    log(f"Batch complete: {passed_count}/{len(reports)} passed, {quarantined_count} quarantined. Summary: {summary_path}")
    return 0


if __name__ == "__main__":
    cli_argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    raise SystemExit(main(cli_argv))
