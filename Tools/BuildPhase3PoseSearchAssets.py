"""Phase 3A — Author UE 5.8 Pose Search Schema, Normalization Set, 12 Databases, and Chooser Table.

Reproducible UE 5.8 headless Python pipeline implementing Sections 3.2, 3.3, and 3.4 of
``AAA_Locomotion_Implementation_Plan (1).md``.

Run inside an isolated UE 5.8 staging project via ``Tools/Invoke-UnrealPython.ps1``:

    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\BuildPhase3PoseSearchAssets.py `
        -Project Saved\\Fleet\\W3A\\S\\Stage.uproject `
        -Engine "C:\\Program Files\\Epic Games\\UE_5.9"

Modes (controlled via ``ASHFIELD_P3A_MODE`` env var):
- ``build`` (default): Authors all assets under ``/Game/Ashfield/Anim/MM/``, saves them,
  validates them in-process, and writes ``Saved/Phase3/posesearch_assets_report.json``.
- ``verify``: Reloads all authored assets from disk in a fresh UE 5.8 process, runs strict
  integrity/root-motion/speed/T3D verification (including checking Pose Search schema
  finalization and zero legacy CMU ``A_MM_*`` references), and updates
  ``Saved/Phase3/posesearch_assets_report.json`` with fresh-reload verification status.

Owned outputs:
- ``/Game/Ashfield/Anim/MM/PSS_Hurler_Locomotion`` (``UPoseSearchSchema``)
- ``/Game/Ashfield/Anim/MM/PSN_Hurler_Locomotion`` (``UPoseSearchNormalizationSet``)
- ``/Game/Ashfield/Anim/MM/Databases/PSD_Idle``
- ``/Game/Ashfield/Anim/MM/Databases/PSD_Starts``
- ``/Game/Ashfield/Anim/MM/Databases/PSD_Loops``
- ``/Game/Ashfield/Anim/MM/Databases/PSD_Pivots``
- ``/Game/Ashfield/Anim/MM/Databases/PSD_Stops``
- ``/Game/Ashfield/Anim/MM/Databases/PSD_DefensiveShuffle``
- ``/Game/Ashfield/Anim/MM/Databases/PSD_Hurling_Solo`` (Phase 6 placeholder)
- ``/Game/Ashfield/Anim/MM/Databases/PSD_Hurling_ReadyRun`` (Phase 6 placeholder)
- ``/Game/Ashfield/Anim/MM/Databases/PSD_Hurling_SideStep`` (Phase 6 placeholder)
- ``/Game/Ashfield/Anim/MM/Databases/PSD_Hurling_Hook`` (Phase 6 placeholder)
- ``/Game/Ashfield/Anim/MM/Databases/PSD_Hurling_Shoulder`` (Phase 6 placeholder)
- ``/Game/Ashfield/Anim/MM/Databases/PSD_Hurling_Keeper`` (Phase 6 placeholder)
- ``/Game/Ashfield/Anim/MM/CHT_Locomotion`` (``UChooserTable``)
- ``Saved/Phase3/posesearch_assets_report.json``
"""

from __future__ import annotations

import json
import math
import os
import re
from pathlib import Path
from typing import Any

import unreal

# --------------------------------------------------------------------------------------------------- Paths & Constants
REPO_ROOT = Path(__file__).resolve().parents[1]
REPORT_PATH = Path(
    os.environ.get(
        "ASHFIELD_P3A_REPORT",
        str(REPO_ROOT / "Saved" / "Phase3" / "posesearch_assets_report.json"),
    )
)
T3D_SCRATCH_DIR = REPO_ROOT / "Saved" / "Fleet" / "W3A" / "verify_t3d"

GASP_ROOT = "/Game/ThirdParty/GASP/Characters/UEFN_Mannequin"
GASP_SCHEMA_DEFAULT = f"{GASP_ROOT}/Animations/MotionMatchingData/Schemas/PSS_Default"
GASP_DENSE_DB_DIR = f"{GASP_ROOT}/Animations/MotionMatchingData/Databases/Dense"
GASP_SKELETON_PATH = f"{GASP_ROOT}/Meshes/SK_UEFN_Mannequin"
GASP_PREVIEW_MESH_PATH = f"{GASP_ROOT}/Meshes/SKM_UEFN_Mannequin"
GASP_MIRROR_TABLE_PATH = f"{GASP_ROOT}/Rigs/MDT_UEFN_Mannequin"

MM_ROOT = "/Game/Ashfield/Anim/MM"
MM_DB_ROOT = f"{MM_ROOT}/Databases"

SCHEMA_NAME = "PSS_Hurler_Locomotion"
SCHEMA_PATH = f"{MM_ROOT}/{SCHEMA_NAME}"

NORM_SET_NAME = "PSN_Hurler_Locomotion"
NORM_SET_PATH = f"{MM_ROOT}/{NORM_SET_NAME}"

CHOOSER_NAME = "CHT_Locomotion"
CHOOSER_PATH = f"{MM_ROOT}/{CHOOSER_NAME}"

# EPoseSearchTrajectoryFlags bitmask constants (from UE 5.8 PoseSearchFeatureChannel_Trajectory.h)
TRAJ_VELOCITY = 1 << 0
TRAJ_POSITION = 1 << 1
TRAJ_VELOCITY_DIR = 1 << 2
TRAJ_FACING_DIR = 1 << 3
TRAJ_VELOCITY_XY = 1 << 4
TRAJ_POSITION_XY = 1 << 5
TRAJ_VELOCITY_DIR_XY = 1 << 6
TRAJ_FACING_DIR_XY = 1 << 7

TRAJ_PAST_FLAGS = TRAJ_POSITION_XY  # 32: PositionXY
TRAJ_FUTURE_FLAGS = TRAJ_POSITION_XY | TRAJ_VELOCITY_XY | TRAJ_FACING_DIR_XY  # 176: PosXY + VelXY + FacingXY

# EPoseSearchBoneFlags bitmask constants (from UE 5.8 PoseSearchFeatureChannel_Pose.h)
BONE_VELOCITY = 1 << 0
BONE_POSITION = 1 << 1
BONE_ROTATION = 1 << 2
BONE_PHASE = 1 << 3

# Section 3.2 Trajectory samples: past -0.4/-0.2 (position); future +0.2..+1.0 (position + velocity + facing)
TRAJECTORY_SAMPLES_SPEC = [
    {"offset": -0.4, "flags": TRAJ_PAST_FLAGS, "weight": 0.5, "color": (1.0, 0.15, 0.15, 1.0), "desc": "Past -0.4s PositionXY"},
    {"offset": -0.2, "flags": TRAJ_PAST_FLAGS, "weight": 0.7, "color": (1.0, 0.35, 0.15, 1.0), "desc": "Past -0.2s PositionXY"},
    {"offset": 0.2, "flags": TRAJ_FUTURE_FLAGS, "weight": 1.0, "color": (0.15, 0.45, 1.0, 1.0), "desc": "Future +0.2s PositionXY+VelocityXY+FacingXY"},
    {"offset": 0.4, "flags": TRAJ_FUTURE_FLAGS, "weight": 1.2, "color": (0.15, 0.65, 1.0, 1.0), "desc": "Future +0.4s PositionXY+VelocityXY+FacingXY"},
    {"offset": 0.6, "flags": TRAJ_FUTURE_FLAGS, "weight": 1.0, "color": (0.15, 0.80, 1.0, 1.0), "desc": "Future +0.6s PositionXY+VelocityXY+FacingXY"},
    {"offset": 0.8, "flags": TRAJ_FUTURE_FLAGS, "weight": 0.8, "color": (0.20, 0.90, 0.95, 1.0), "desc": "Future +0.8s PositionXY+VelocityXY+FacingXY"},
    {"offset": 1.0, "flags": TRAJ_FUTURE_FLAGS, "weight": 0.6, "color": (0.35, 0.95, 0.85, 1.0), "desc": "Future +1.0s PositionXY+VelocityXY+FacingXY"},
]

# Section 3.2 Pose channel bones: foot_l/foot_r (pos+vel), pelvis (vel), hand_r (pos, weight 0.3)
POSE_BONES_SPEC = [
    {"bone": "foot_l", "flags": BONE_POSITION | BONE_VELOCITY, "weight": 1.0, "norm_group": "Feet", "color": (0.1, 1.0, 0.2, 1.0)},
    {"bone": "foot_r", "flags": BONE_POSITION | BONE_VELOCITY, "weight": 1.0, "norm_group": "Feet", "color": (0.1, 1.0, 0.2, 1.0)},
    {"bone": "pelvis", "flags": BONE_VELOCITY, "weight": 0.8, "norm_group": "", "color": (0.1, 0.85, 1.0, 1.0)},
    {"bone": "hand_r", "flags": BONE_POSITION, "weight": 0.3, "norm_group": "", "color": (1.0, 0.85, 0.1, 1.0)},
]

# Section 3.3 Database definitions (6 populated GASP locomotion DBs + 6 empty Phase 6 placeholders)
POPULATED_DB_SPECS = [
    {
        "name": "PSD_Idle",
        "sources": [
            "PSD_Dense_Stand_Idles",
            "PSD_Dense_Stand_TurnInPlace",
        ],
        "base_cost_bias": -0.02,
        "continuing_pose_cost_bias": -0.02,
        "looping_cost_bias": -0.005,
        "trim_sec": 0.12,
        "trim_min_length": 0.45,
        "exclude_end_sec": -0.12,
        "tags": ["Idle"],
        "notes": "Stand idles and turn-in-place 45/90/135/180.",
    },
    {
        "name": "PSD_Starts",
        "sources": [
            "PSD_Dense_Stand_Walk_Starts",
            "PSD_Dense_Stand_Run_Starts",
            "PSD_Dense_Stand_Sprint_Starts",
        ],
        "base_cost_bias": 0.0,
        "continuing_pose_cost_bias": -0.02,
        "looping_cost_bias": -0.005,
        "trim_sec": 0.15,
        "trim_min_length": 0.50,
        "exclude_end_sec": -0.15,
        "tags": ["Starts"],
        "notes": "8-way starts from walk through sprint; first/last 0.15s trimmed on clips > 0.5s.",
    },
    {
        "name": "PSD_Loops",
        "sources": [
            "PSD_Dense_Stand_Walk_Loops",
            "PSD_Dense_Stand_Run_Loops",
            "PSD_Dense_Stand_Sprint_Loops",
            "PSD_Dense_Stand_Walk_SpinTransition",
            "PSD_Dense_Stand_Run_SpinTransition",
        ],
        "base_cost_bias": 0.0,
        "continuing_pose_cost_bias": -0.02,
        "looping_cost_bias": -0.005,
        "trim_sec": 0.12,
        "trim_min_length": 0.45,
        "exclude_end_sec": -0.12,
        "tags": ["Loops"],
        "notes": "Walk/run/sprint loops, curves, 8-way strafes, gait transitions, and spin transitions (150-770 cm/s).",
    },
    {
        "name": "PSD_Pivots",
        "sources": [
            "PSD_Dense_Stand_Walk_Pivots",
            "PSD_Dense_Stand_Run_Pivots",
            "PSD_Dense_Stand_Sprint_Pivots",
        ],
        "base_cost_bias": 0.0,
        "continuing_pose_cost_bias": -0.02,
        "looping_cost_bias": -0.005,
        "trim_sec": 0.12,
        "trim_min_length": 0.45,
        "exclude_end_sec": -0.12,
        "tags": ["Pivots"],
        "notes": "45/90/135/180 plant-and-push pivots across walk/run/sprint; first/last 0.12s trimmed.",
    },
    {
        "name": "PSD_Stops",
        "sources": [
            "PSD_Dense_Stand_Walk_Stops",
            "PSD_Dense_Stand_Run_Stops",
            "PSD_Dense_Stand_Sprint_Stops",
        ],
        "base_cost_bias": 0.0,
        "continuing_pose_cost_bias": -0.02,
        "looping_cost_bias": -0.005,
        "trim_sec": 0.12,
        "trim_min_length": 0.45,
        "exclude_end_sec": -0.12,
        "tags": ["Stops"],
        "notes": "Deceleration stops from walk/run/sprint; first/last 0.12s trimmed.",
    },
    {
        "name": "PSD_DefensiveShuffle",
        "sources": [
            "PSD_Dense_Crouch_Idles",
            "PSD_Dense_Crouch_TurnInPlace",
            "PSD_Dense_Crouch_Walk_Loops",
            "PSD_Dense_Crouch_Walk_Starts",
            "PSD_Dense_Crouch_Walk_Stops",
            "PSD_Dense_Crouch_Walk_Pivots",
        ],
        "base_cost_bias": 0.0,
        "continuing_pose_cost_bias": -0.02,
        "looping_cost_bias": -0.005,
        "trim_sec": 0.12,
        "trim_min_length": 0.45,
        "exclude_end_sec": -0.12,
        "tags": ["DefensiveShuffle", "Defending"],
        "notes": "Low athletic stance strafes, backpedal, turns, and crossovers for Defending context.",
    },
]

PLACEHOLDER_DB_SPECS = [
    {"name": "PSD_Hurling_Solo", "tags": ["Hurling", "Solo", "Phase6Placeholder"]},
    {"name": "PSD_Hurling_ReadyRun", "tags": ["Hurling", "ReadyRun", "Phase6Placeholder"]},
    {"name": "PSD_Hurling_SideStep", "tags": ["Hurling", "SideStep", "Phase6Placeholder"]},
    {"name": "PSD_Hurling_Hook", "tags": ["Hurling", "Hook", "Phase6Placeholder"]},
    {"name": "PSD_Hurling_Shoulder", "tags": ["Hurling", "Shoulder", "Phase6Placeholder"]},
    {"name": "PSD_Hurling_Keeper", "tags": ["Hurling", "Keeper", "Phase6Placeholder"]},
]

# Section 3.4 Chooser database references
CHOOSER_DB_NAMES = [
    "PSD_Idle",
    "PSD_Starts",
    "PSD_Loops",
    "PSD_Pivots",
    "PSD_Stops",
    "PSD_DefensiveShuffle",
    "PSD_Hurling_Solo",
    "PSD_Hurling_Keeper",
]


# --------------------------------------------------------------------------------------------------- Utilities
def get_editor_world() -> Any:
    sub = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    return sub.get_editor_world() if sub else None


def run_set_property_cmd(obj: Any, prop_name: str, value_text: str) -> None:
    """Invoke UE's native CoreUObject SET command to populate non-EditAnywhere UPROPERTY fields."""
    obj_path = obj.get_path_name()
    if len(obj_path) >= 250:
        raise ValueError(f"Object path too long for UE SET command (max 255): {obj_path}")
    cmd = f"SET {obj_path} {prop_name} {value_text}"
    unreal.SystemLibrary.execute_console_command(get_editor_world(), cmd)


def export_object_t3d(obj: Any, stem: str) -> str:
    """Export an in-memory UObject to T3D text for lossless inspection/verification."""
    T3D_SCRATCH_DIR.mkdir(parents=True, exist_ok=True)
    out_file = T3D_SCRATCH_DIR / f"{stem}.t3d"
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


def load_or_create_data_asset(package_dir: str, asset_name: str, asset_class: Any) -> Any:
    asset_path = f"{package_dir}/{asset_name}"
    if unreal.EditorAssetLibrary.does_asset_exist(asset_path):
        existing = unreal.load_asset(asset_path)
        if existing is not None:
            return existing
    asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
    factory = unreal.DataAssetFactory()
    factory.set_editor_property("data_asset_class", asset_class)
    obj = asset_tools.create_asset(asset_name, package_dir, asset_class, factory)
    if obj is None:
        raise RuntimeError(f"DataAssetFactory failed to create {asset_path} ({asset_class})")
    return obj


def make_bone_ref(bone_name: str) -> Any:
    br = unreal.BoneReference()
    if bone_name:
        br.set_editor_property("bone_name", bone_name)
    return br


def make_linear_color(rgba: tuple[float, float, float, float]) -> Any:
    c = unreal.LinearColor()
    c.r, c.g, c.b, c.a = rgba
    return c


def make_float_interval(lo: float, hi: float) -> Any:
    iv = unreal.FloatInterval()
    iv.set_editor_property("min", float(lo))
    iv.set_editor_property("max", float(hi))
    return iv


def save_asset_strict(obj: Any) -> None:
    ok = unreal.EditorAssetLibrary.save_loaded_asset(obj, only_if_is_dirty=False)
    if not ok:
        raise RuntimeError(f"Failed to save asset: {obj.get_path_name()}")


def measure_clip_speed_cm_s(seq: Any) -> dict[str, float]:
    """Compute average and peak planar root-motion speed (cm/s) of an AnimSequence via AnimationLibrary."""
    play_len = float(unreal.AnimationLibrary.get_sequence_length(seq))
    if play_len <= 1e-4:
        return {"avg_cm_s": 0.0, "peak_cm_s": 0.0, "net_cm_s": 0.0, "play_length": 0.0}

    n_steps = max(6, min(60, int(round(play_len * 15.0))))
    dt = play_len / float(n_steps)

    def sample_root_xy(t: float) -> tuple[float, float]:
        tf = unreal.AnimationLibrary.get_bone_pose_for_time(seq, "root", float(t), False)
        return float(tf.translation.x), float(tf.translation.y)

    x0, y0 = sample_root_xy(0.0)
    prev_x, prev_y = x0, y0
    path_len = 0.0
    peak_spd = 0.0
    for step in range(1, n_steps + 1):
        cx, cy = sample_root_xy(min(play_len, step * dt))
        seg = math.hypot(cx - prev_x, cy - prev_y)
        path_len += seg
        seg_spd = seg / dt
        if seg_spd > peak_spd:
            peak_spd = seg_spd
        prev_x, prev_y = cx, cy

    net_dist = math.hypot(prev_x - x0, prev_y - y0)
    return {
        "avg_cm_s": round(path_len / play_len, 1),
        "peak_cm_s": round(peak_spd, 1),
        "net_cm_s": round(net_dist / play_len, 1),
        "play_length": round(play_len, 4),
    }


def extract_gasp_db_entries(source_db_name: str) -> list[dict[str, Any]]:
    """Read every animation entry and its GASP bDisableReselection setting from a migrated GASP dense DB."""
    src_path = f"{GASP_DENSE_DB_DIR}/{source_db_name}"
    src_db = unreal.load_asset(src_path)
    if src_db is None:
        raise RuntimeError(f"Missing migrated GASP database: {src_path}")

    t3d = export_object_t3d(src_db, f"src_{source_db_name}")
    line_map: dict[int, str] = {}
    for line in t3d.splitlines():
        m = re.match(r"\s*DatabaseAnimationAssets\((\d+)\)=(.+)", line)
        if m:
            line_map[int(m.group(1))] = m.group(2).strip()

    entries: list[dict[str, Any]] = []
    num = int(src_db.get_num_animation_assets())
    for idx in range(num):
        anim = src_db.get_animation_asset(idx)
        if anim is None:
            continue
        raw_line = line_map.get(idx, "")
        if "bEnabled=False" in raw_line:
            continue
        anim_path = anim.get_path_name()
        # Strict ban on legacy CMU A_MM_* clips
        if "A_MM_" in anim_path or "/Ashfield/Hurler/Locomotion/" in anim_path:
            raise RuntimeError(f"Forbidden legacy CMU clip encountered: {anim_path}")
        entries.append(
            {
                "anim": anim,
                "anim_path": anim_path,
                "anim_name": anim.get_name(),
                "source_db": source_db_name,
                "disable_reselection": ("bDisableReselection=True" in raw_line),
            }
        )
    return entries


# --------------------------------------------------------------------------------------------------- Step 1: Schema
def build_schema() -> Any:
    unreal.log(f"[Phase3A] Building schema {SCHEMA_PATH} from {GASP_SCHEMA_DEFAULT}...")
    skeleton = unreal.load_asset(GASP_SKELETON_PATH)
    mirror_table = unreal.load_asset(GASP_MIRROR_TABLE_PATH)
    if skeleton is None:
        raise RuntimeError(f"Failed to load UE5 skeleton: {GASP_SKELETON_PATH}")
    if mirror_table is None:
        raise RuntimeError(f"Failed to load mirror data table: {GASP_MIRROR_TABLE_PATH}")

    # Verify MDT_UEFN_Mannequin skeleton binding
    mdt_skel = mirror_table.get_editor_property("skeleton")
    if mdt_skel is None:
        raise RuntimeError(f"MirrorDataTable {GASP_MIRROR_TABLE_PATH} has null Skeleton!")

    if unreal.EditorAssetLibrary.does_asset_exist(SCHEMA_PATH):
        schema = unreal.load_asset(SCHEMA_PATH)
    else:
        schema = unreal.EditorAssetLibrary.duplicate_asset(GASP_SCHEMA_DEFAULT, SCHEMA_PATH)
    if schema is None:
        raise RuntimeError(f"Failed to load or duplicate {GASP_SCHEMA_DEFAULT} -> {SCHEMA_PATH}")

    schema.modify()
    # Detach any existing channels before creating freshly named channels so names never collide
    old_channels = list(schema.get_editor_property("channels") or [])
    transient_pkg = unreal.new_object(unreal.PoseSearchSchema).get_outer()
    schema.set_editor_property("channels", [])
    for old_ch in old_channels:
        if old_ch is not None and transient_pkg is not None:
            try:
                old_ch.rename(outer=transient_pkg)
            except Exception:
                pass
    schema.set_editor_property("sample_rate", 30)
    schema.set_editor_property("data_preprocessor", unreal.PoseSearchDataPreprocessor.NORMALIZE)
    schema.set_editor_property("number_of_permutations", 1)
    schema.set_editor_property("add_data_padding", False)

    # Wire SK_UEFN_Mannequin + MDT_UEFN_Mannequin on DefaultRole
    roled = unreal.PoseSearchRoledSkeleton()
    roled.set_editor_property("skeleton", skeleton)
    roled.set_editor_property("mirror_data_table", mirror_table)
    roled.set_editor_property("role", "None")
    schema.set_editor_property("skeletons", [roled])

    # Channel 0: Trajectory channel (relative to root)
    traj_ch = unreal.new_object(
        unreal.PoseSearchFeatureChannel_Trajectory,
        outer=schema,
        name="PoseSearchFeatureChannel_Trajectory_Hurler",
    )
    traj_ch.set_editor_property("weight", 1.0)
    traj_samples = []
    for spec in TRAJECTORY_SAMPLES_SPEC:
        sample = unreal.PoseSearchTrajectorySample()
        sample.set_editor_property("offset", float(spec["offset"]))
        sample.set_editor_property("flags", int(spec["flags"]))
        sample.set_editor_property("weight", float(spec["weight"]))
        sample.set_editor_property("normalization_group", "None")
        sample.set_editor_property("debug_color", make_linear_color(spec["color"]))
        traj_samples.append(sample)
    traj_ch.set_editor_property("samples", traj_samples)

    # Channel 1: Pose channel (foot_l, foot_r pos+vel; pelvis vel; hand_r pos weight 0.3)
    pose_ch = unreal.new_object(
        unreal.PoseSearchFeatureChannel_Pose,
        outer=schema,
        name="PoseSearchFeatureChannel_Pose_Hurler",
    )
    pose_ch.set_editor_property("weight", 1.0)
    pose_ch.set_editor_property("input_query_pose", unreal.InputQueryPose.USE_CONTINUING_POSE)
    pose_ch.set_editor_property("use_character_space_velocities", True)
    sampled_bones = []
    for bspec in POSE_BONES_SPEC:
        pb = unreal.PoseSearchBone()
        pb.set_editor_property("reference", make_bone_ref(bspec["bone"]))
        pb.set_editor_property("flags", int(bspec["flags"]))
        pb.set_editor_property("weight", float(bspec["weight"]))
        pb.set_editor_property("normalization_group", bspec["norm_group"] if bspec["norm_group"] else "None")
        pb.set_editor_property("debug_color", make_linear_color(bspec["color"]))
        sampled_bones.append(pb)
    pose_ch.set_editor_property("sampled_bones", sampled_bones)

    # Channel 2: Heading channel (root facing at +0.4 s)
    heading_ch = unreal.new_object(
        unreal.PoseSearchFeatureChannel_Heading,
        outer=schema,
        name="PoseSearchFeatureChannel_Heading_RootFuture",
    )
    heading_ch.set_editor_property("default_with_root_bone", True)
    heading_ch.set_editor_property("bone", make_bone_ref(""))
    heading_ch.set_editor_property("origin_bone", make_bone_ref(""))
    heading_ch.set_editor_property("sample_time_offset", 0.4)
    heading_ch.set_editor_property("origin_time_offset", 0.0)
    heading_ch.set_editor_property("heading_axis", unreal.HeadingAxis.X)
    heading_ch.set_editor_property("component_stripping", unreal.ComponentStrippingVector.STRIP_Z)
    heading_ch.set_editor_property("input_query_pose", unreal.InputQueryPose.USE_CHARACTER_POSE)
    heading_ch.set_editor_property("weight", 1.0)
    heading_ch.set_editor_property("debug_color", make_linear_color((1.0, 0.5, 0.0, 1.0)))

    schema.set_editor_property("channels", [traj_ch, pose_ch, heading_ch])
    save_asset_strict(schema)
    unreal.log(f"[Phase3A] Saved schema {SCHEMA_PATH} (30 Hz, 3 channels, MDT_UEFN_Mannequin wired).")
    return schema


# --------------------------------------------------------------------------------------------------- Step 2: Normalization Set + Databases
def build_normalization_set_shell() -> Any:
    unreal.log(f"[Phase3A] Creating/updating normalization set {NORM_SET_PATH}...")
    psn = load_or_create_data_asset(MM_ROOT, NORM_SET_NAME, unreal.PoseSearchNormalizationSet)
    save_asset_strict(psn)
    return psn


def format_db_asset_entry_text(
    anim: Any,
    disable_reselection: bool,
    mirror_option_name: str,
    sampling_range: tuple[float, float] | None,
) -> str:
    """Format a compact FPoseSearchDatabaseAnimationAsset text literal for UE SET DatabaseAnimationAssets."""
    cls_path = anim.get_class().get_path_name()
    obj_path = anim.get_path_name()
    parts = [f'AnimAsset="{cls_path}\'{obj_path}\'"']
    if sampling_range is not None:
        parts.append(f"SamplingRange=(Min={sampling_range[0]:.6f},Max={sampling_range[1]:.6f})")
    parts.append("bEnabled=True")
    if disable_reselection:
        parts.append("bDisableReselection=True")
    parts.append(f"MirrorOption={mirror_option_name}")
    return "(" + ",".join(parts) + ")"


def build_populated_database(spec: dict[str, Any], schema: Any, norm_set: Any, preview_mesh: Any) -> Any:
    db_name = spec["name"]
    unreal.log(f"[Phase3A] Building database {MM_DB_ROOT}/{db_name}...")
    db = load_or_create_data_asset(MM_DB_ROOT, db_name, unreal.PoseSearchDatabase)
    db.modify()

    db.set_editor_property("schema", schema)
    db.set_editor_property("normalization_set", norm_set)
    if preview_mesh is not None:
        db.set_editor_property("preview_mesh", preview_mesh)
    db.set_editor_property("base_cost_bias", float(spec["base_cost_bias"]))
    db.set_editor_property("continuing_pose_cost_bias", float(spec["continuing_pose_cost_bias"]))
    db.set_editor_property("looping_cost_bias", float(spec["looping_cost_bias"]))
    db.set_editor_property(
        "exclude_from_database_parameters",
        make_float_interval(0.0, float(spec["exclude_end_sec"])),
    )
    db.set_editor_property("pose_search_mode", unreal.PoseSearchMode.PCAKD_TREE)
    db.set_editor_property("number_of_principal_components", 4)
    db.set_editor_property("kd_tree_max_leaf_size", 16)
    db.set_editor_property("kd_tree_query_num_neighbors", 200)
    db.set_editor_property("tags", [unreal.Name(t) for t in spec["tags"]])

    # Gather deduplicated clips across source GASP databases
    seen_paths: set[str] = set()
    entry_texts: list[str] = []
    trim_sec = float(spec["trim_sec"])
    trim_min_len = float(spec["trim_min_length"])

    for src_name in spec["sources"]:
        for item in extract_gasp_db_entries(src_name):
            anim = item["anim"]
            anim_path = item["anim_path"]
            if anim_path in seen_paths:
                continue
            seen_paths.add(anim_path)

            # Verify root motion enabled on every AnimSequence
            if anim.get_class().get_name() == "AnimSequence":
                if not bool(anim.get_editor_property("enable_root_motion")):
                    raise RuntimeError(f"Clip missing enable_root_motion=True: {anim_path}")

            is_looping = bool(unreal.PoseSearchLibrary.is_animation_asset_looping(anim))
            play_len = float(anim.get_play_length()) if hasattr(anim, "get_play_length") else 0.0

            # Looping clips MUST keep SamplingRange=(0,0) so UE PoseSearch preserves IsLooping()==True.
            # Non-looping clips exceeding trim_min_len get first/last trim_sec excluded via SamplingRange.
            sampling_range: tuple[float, float] | None = None
            if (not is_looping) and trim_sec > 0.0 and play_len > trim_min_len and (play_len - 2.0 * trim_sec) > 0.1:
                sampling_range = (trim_sec, play_len - trim_sec)

            entry_texts.append(
                format_db_asset_entry_text(
                    anim=anim,
                    disable_reselection=bool(item["disable_reselection"]),
                    mirror_option_name="UnmirroredAndMirrored",
                    sampling_range=sampling_range,
                )
            )

    if not entry_texts:
        raise RuntimeError(f"Database {db_name} collected 0 animation assets!")

    array_text = "(" + ",".join(entry_texts) + ")"
    run_set_property_cmd(db, "DatabaseAnimationAssets", array_text)

    actual_count = int(db.get_num_animation_assets())
    if actual_count != len(entry_texts):
        raise RuntimeError(
            f"Database {db_name} SET DatabaseAnimationAssets count mismatch: "
            f"expected {len(entry_texts)}, got {actual_count}"
        )

    save_asset_strict(db)
    unreal.log(f"[Phase3A] Saved {db_name}: {actual_count} clips (UnmirroredAndMirrored).")
    return db


def build_placeholder_database(spec: dict[str, Any], schema: Any, norm_set: Any, preview_mesh: Any) -> Any:
    db_name = spec["name"]
    unreal.log(f"[Phase3A] Building Phase 6 placeholder database {MM_DB_ROOT}/{db_name}...")
    db = load_or_create_data_asset(MM_DB_ROOT, db_name, unreal.PoseSearchDatabase)
    db.modify()
    db.set_editor_property("schema", schema)
    db.set_editor_property("normalization_set", norm_set)
    if preview_mesh is not None:
        db.set_editor_property("preview_mesh", preview_mesh)
    db.set_editor_property("base_cost_bias", 0.0)
    db.set_editor_property("continuing_pose_cost_bias", -0.02)
    db.set_editor_property("looping_cost_bias", -0.005)
    db.set_editor_property("exclude_from_database_parameters", make_float_interval(0.0, -0.12))
    db.set_editor_property("pose_search_mode", unreal.PoseSearchMode.PCAKD_TREE)
    db.set_editor_property("number_of_principal_components", 4)
    db.set_editor_property("kd_tree_max_leaf_size", 16)
    db.set_editor_property("kd_tree_query_num_neighbors", 200)
    db.set_editor_property("tags", [unreal.Name(t) for t in spec["tags"]])
    run_set_property_cmd(db, "DatabaseAnimationAssets", "()")
    save_asset_strict(db)
    return db


# --------------------------------------------------------------------------------------------------- Step 3: Chooser Table
def build_chooser_table(db_by_name: dict[str, Any]) -> Any:
    unreal.log(f"[Phase3A] Building Chooser Table {CHOOSER_PATH}...")
    if unreal.EditorAssetLibrary.does_asset_exist(CHOOSER_PATH):
        cht = unreal.load_asset(CHOOSER_PATH)
    else:
        asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
        cht = asset_tools.create_asset(CHOOSER_NAME, MM_ROOT, unreal.ChooserTable, unreal.ChooserTableFactory())
    if cht is None:
        raise RuntimeError(f"ChooserTableFactory failed to create {CHOOSER_PATH}")

    cht.modify()
    cht.set_editor_property("result_type", unreal.ObjectChooserResultType.OBJECT_RESULT)
    cht.set_editor_property("output_object_type", unreal.PoseSearchDatabase.static_class())

    # Populate ResultsStructs & FallbackResult via UE's native FInstancedStruct text format:
    # /Script/Chooser.AssetChooser(Asset="/Script/PoseSearch.PoseSearchDatabase'<path>'")
    result_items = []
    for name in CHOOSER_DB_NAMES:
        db = db_by_name[name]
        db_ref = f"/Script/PoseSearch.PoseSearchDatabase'{db.get_path_name()}'"
        result_items.append(f'/Script/Chooser.AssetChooser(Asset="{db_ref}")')

    results_text = "(" + ",".join(result_items) + ")"
    idle_ref = f"/Script/PoseSearch.PoseSearchDatabase'{db_by_name['PSD_Idle'].get_path_name()}'"
    fallback_text = f'/Script/Chooser.AssetChooser(Asset="{idle_ref}")'

    run_set_property_cmd(cht, "ResultsStructs", results_text)
    run_set_property_cmd(cht, "FallbackResult", fallback_text)

    save_asset_strict(cht)
    unreal.log(f"[Phase3A] Saved {CHOOSER_PATH} with {len(CHOOSER_DB_NAMES)} AssetChooser database rows.")
    return cht


# --------------------------------------------------------------------------------------------------- Verification & Reporting
def verify_and_report(mode_label: str) -> dict[str, Any]:
    unreal.log(f"[Phase3A] Verifying all authored assets (mode={mode_label})...")
    errors: list[str] = []

    # 1. Verify Schema
    schema = unreal.load_asset(SCHEMA_PATH)
    if schema is None:
        raise RuntimeError(f"Failed to load {SCHEMA_PATH}")

    sample_rate = int(schema.get_editor_property("sample_rate"))
    data_preproc = str(schema.get_editor_property("data_preprocessor"))
    skeletons = list(schema.get_editor_property("skeletons") or [])
    channels = list(schema.get_editor_property("channels") or [])

    if sample_rate != 30:
        errors.append(f"Schema sample_rate expected 30, got {sample_rate}")
    if len(skeletons) != 1:
        errors.append(f"Schema expected 1 roled skeleton, got {len(skeletons)}")

    skel_obj = skeletons[0].get_editor_property("skeleton") if skeletons else None
    mdt_obj = skeletons[0].get_editor_property("mirror_data_table") if skeletons else None
    if skel_obj is None or skel_obj.get_name() != "SK_UEFN_Mannequin":
        errors.append(f"Schema skeleton mismatch: {skel_obj}")
    if mdt_obj is None or mdt_obj.get_name() != "MDT_UEFN_Mannequin":
        errors.append(f"Schema mirror_data_table mismatch: {mdt_obj}")

    schema_t3d = export_object_t3d(schema, "verify_PSS_Hurler_Locomotion")
    channel_summary = []
    for ch in channels:
        cname = ch.get_class().get_name()
        entry: dict[str, Any] = {
            "class": cname,
            "name": ch.get_name(),
            "weight": round(float(ch.get_editor_property("weight")), 4),
        }
        if cname == "PoseSearchFeatureChannel_Trajectory":
            samps = []
            for s in ch.get_editor_property("samples"):
                samps.append(
                    {
                        "offset": round(float(s.get_editor_property("offset")), 3),
                        "flags": int(s.get_editor_property("flags")),
                        "weight": round(float(s.get_editor_property("weight")), 3),
                    }
                )
            entry["samples"] = samps
            if len(samps) != 7:
                errors.append(f"Trajectory channel expected 7 samples, got {len(samps)}")
        elif cname == "PoseSearchFeatureChannel_Pose":
            bones = []
            for b in ch.get_editor_property("sampled_bones"):
                br = b.get_editor_property("reference")
                bones.append(
                    {
                        "bone": str(br.get_editor_property("bone_name")),
                        "flags": int(b.get_editor_property("flags")),
                        "weight": round(float(b.get_editor_property("weight")), 3),
                        "normalization_group": str(b.get_editor_property("normalization_group")),
                    }
                )
            entry["sampled_bones"] = bones
            entry["use_character_space_velocities"] = bool(ch.get_editor_property("use_character_space_velocities"))
            if len(bones) != 4:
                errors.append(f"Pose channel expected 4 bones, got {len(bones)}")
        elif cname == "PoseSearchFeatureChannel_Heading":
            entry["bone"] = str(ch.get_editor_property("bone").get_editor_property("bone_name"))
            entry["origin_bone"] = str(ch.get_editor_property("origin_bone").get_editor_property("bone_name"))
            entry["default_with_root_bone"] = bool(ch.get_editor_property("default_with_root_bone"))
            entry["sample_time_offset"] = round(float(ch.get_editor_property("sample_time_offset")), 3)
            entry["heading_axis"] = str(ch.get_editor_property("heading_axis"))
            entry["component_stripping"] = str(ch.get_editor_property("component_stripping"))
            entry["input_query_pose"] = str(ch.get_editor_property("input_query_pose"))
        channel_summary.append(entry)

    if len(channels) != 3:
        errors.append(f"Schema expected 3 channels, got {len(channels)}")

    # 2. Verify Normalization Set
    norm_set = unreal.load_asset(NORM_SET_PATH)
    if norm_set is None:
        raise RuntimeError(f"Failed to load {NORM_SET_PATH}")
    psn_dbs = [d.get_name() for d in (norm_set.get_editor_property("databases") or []) if d is not None]
    expected_psn_dbs = [s["name"] for s in POPULATED_DB_SPECS]
    if psn_dbs != expected_psn_dbs:
        errors.append(f"NormalizationSet databases mismatch: expected {expected_psn_dbs}, got {psn_dbs}")

    # 3. Verify all 12 Databases
    db_reports: dict[str, Any] = {}
    total_populated_clips = 0
    total_root_motion_ok = 0
    total_root_motion_false = 0
    legacy_cmu_hits: list[str] = []

    all_specs = [(s, True) for s in POPULATED_DB_SPECS] + [(s, False) for s in PLACEHOLDER_DB_SPECS]
    for spec, is_populated in all_specs:
        db_name = spec["name"]
        db_path = f"{MM_DB_ROOT}/{db_name}"
        db = unreal.load_asset(db_path)
        if db is None:
            errors.append(f"Failed to load database: {db_path}")
            continue

        db_schema = db.get_editor_property("schema")
        db_norm = db.get_editor_property("normalization_set")
        if db_schema is None or db_schema.get_path_name() != schema.get_path_name():
            errors.append(f"{db_name}: Schema != PSS_Hurler_Locomotion ({db_schema})")
        if db_norm is None or db_norm.get_path_name() != norm_set.get_path_name():
            errors.append(f"{db_name}: NormalizationSet != PSN_Hurler_Locomotion ({db_norm})")

        t3d = export_object_t3d(db, f"verify_{db_name}")
        entry_lines = [ln.strip() for ln in t3d.splitlines() if "DatabaseAnimationAssets(" in ln]
        num = int(db.get_num_animation_assets())

        if is_populated and num <= 0:
            errors.append(f"{db_name}: expected > 0 clips, got {num}")
        if (not is_populated) and num != 0:
            errors.append(f"{db_name}: Phase 6 placeholder expected 0 clips, got {num}")
        if len(entry_lines) != num:
            errors.append(f"{db_name}: T3D entry count ({len(entry_lines)}) != get_num_animation_assets ({num})")

        rm_true = 0
        rm_false = 0
        loop_count = 0
        trimmed_count = 0
        mirrored_both_count = 0
        avg_speeds: list[float] = []
        peak_speeds: list[float] = []
        lengths: list[float] = []

        for idx in range(num):
            anim = db.get_animation_asset(idx)
            line = entry_lines[idx] if idx < len(entry_lines) else ""
            if anim is None:
                errors.append(f"{db_name}[{idx}]: null animation asset")
                continue
            apath = anim.get_path_name()
            if "A_MM_" in apath or "/Ashfield/Hurler/Locomotion/" in apath:
                legacy_cmu_hits.append(f"{db_name}:{apath}")

            if anim.get_class().get_name() == "AnimSequence":
                if bool(anim.get_editor_property("enable_root_motion")):
                    rm_true += 1
                else:
                    rm_false += 1
                    errors.append(f"{db_name}: clip missing enable_root_motion=True: {apath}")

            is_loop = bool(unreal.PoseSearchLibrary.is_animation_asset_looping(anim))
            has_trim = "SamplingRange=" in line
            if is_loop and not has_trim:
                loop_count += 1
            if is_loop and has_trim:
                errors.append(f"{db_name}: looping clip incorrectly has SamplingRange trim: {apath}")
            if has_trim:
                trimmed_count += 1
            if "MirrorOption=UnmirroredAndMirrored" in line:
                mirrored_both_count += 1

            # Measure root motion speeds on all clips in smaller DBs and representative full sweep on Loops
            if anim.get_class().get_name() == "AnimSequence":
                plen = float(anim.get_play_length())
                lengths.append(plen)
                spd = measure_clip_speed_cm_s(anim)
                avg_speeds.append(spd["avg_cm_s"])
                peak_speeds.append(spd["peak_cm_s"])

        total_populated_clips += num
        total_root_motion_ok += rm_true
        total_root_motion_false += rm_false

        db_reports[db_name] = {
            "asset_path": db_path,
            "populated": is_populated,
            "clip_count": num,
            "indexed_mirror_variants_count": num + mirrored_both_count,
            "mirrored_both_count": mirrored_both_count,
            "looping_clips_count": loop_count,
            "trimmed_clips_count": trimmed_count,
            "root_motion_enabled_count": rm_true,
            "root_motion_disabled_count": rm_false,
            "schema": db_schema.get_path_name() if db_schema else None,
            "normalization_set": db_norm.get_path_name() if db_norm else None,
            "base_cost_bias": round(float(db.get_editor_property("base_cost_bias")), 4),
            "continuing_pose_cost_bias": round(float(db.get_editor_property("continuing_pose_cost_bias")), 4),
            "looping_cost_bias": round(float(db.get_editor_property("looping_cost_bias")), 4),
            "exclude_from_database_min": round(float(db.get_editor_property("exclude_from_database_parameters").get_editor_property("min")), 3),
            "exclude_from_database_max": round(float(db.get_editor_property("exclude_from_database_parameters").get_editor_property("max")), 3),
            "tags": [str(t) for t in (db.get_editor_property("tags") or [])],
            "sources": spec.get("sources", []),
            "play_length_range_s": [round(min(lengths), 3), round(max(lengths), 3)] if lengths else [],
            "speed_avg_range_cm_s": [round(min(avg_speeds), 1), round(max(avg_speeds), 1)] if avg_speeds else [],
            "speed_peak_range_cm_s": [round(min(peak_speeds), 1), round(max(peak_speeds), 1)] if peak_speeds else [],
        }

    if legacy_cmu_hits:
        errors.append(f"Found {len(legacy_cmu_hits)} forbidden legacy CMU A_MM_* clip references!")

    # Verify PSD_Loops covers locomotion speed band (walk ~150 cm/s through sprint ~700+ cm/s)
    loops_peak = db_reports.get("PSD_Loops", {}).get("speed_peak_range_cm_s", [])
    if len(loops_peak) == 2 and loops_peak[1] < 600.0:
        errors.append(f"PSD_Loops peak speed ({loops_peak[1]} cm/s) below sprint threshold 600 cm/s!")

    # 4. Verify Chooser Table CHT_Locomotion
    cht = unreal.load_asset(CHOOSER_PATH)
    if cht is None:
        errors.append(f"Failed to load ChooserTable: {CHOOSER_PATH}")
        cht_report: dict[str, Any] = {"loaded": False}
    else:
        cht_t3d = export_object_t3d(cht, "verify_CHT_Locomotion")
        out_cls = cht.get_editor_property("output_object_type")
        res_type = cht.get_editor_property("result_type")
        if out_cls is None or out_cls.get_name() != "PoseSearchDatabase":
            errors.append(f"CHT_Locomotion OutputObjectType mismatch: {out_cls}")
        if res_type != unreal.ObjectChooserResultType.OBJECT_RESULT:
            errors.append(f"CHT_Locomotion ResultType mismatch: {res_type}")

        row_refs = re.findall(
            r'ResultsStructs\(\d+\)=/Script/Chooser\.AssetChooser\(Asset="([^"]+)"\)',
            cht_t3d,
        )
        cooked_refs = re.findall(
            r'CookedResults\(\d+\)=/Script/Chooser\.AssetChooser\(Asset="([^"]+)"\)',
            cht_t3d,
        )
        fb_match = re.search(
            r'FallbackResult=/Script/Chooser\.AssetChooser\(Asset="([^"]+)"\)',
            cht_t3d,
        )
        if len(row_refs) != len(CHOOSER_DB_NAMES):
            errors.append(
                f"CHT_Locomotion expected {len(CHOOSER_DB_NAMES)} ResultsStructs rows, found {len(row_refs)}"
            )
        if len(cooked_refs) != len(CHOOSER_DB_NAMES):
            errors.append(
                f"CHT_Locomotion expected {len(CHOOSER_DB_NAMES)} CookedResults rows, found {len(cooked_refs)}"
            )

        cht_report = {
            "loaded": True,
            "asset_path": CHOOSER_PATH,
            "result_type": str(res_type),
            "output_object_type": out_cls.get_path_name() if out_cls else None,
            "results_count": len(row_refs),
            "cooked_results_count": len(cooked_refs),
            "referenced_databases": row_refs,
            "fallback_result": fb_match.group(1) if fb_match else None,
            "python_api_boundary": (
                "UE 5.8 Python does not expose EditAnywhere/Blueprint setters for UChooserTable::ResultsStructs "
                "or FallbackResult, and the code-free asset stage does not load C++ UHurlerAnimInstance for "
                "ContextData/ColumnsStructs property bindings. BuildPhase3PoseSearchAssets.py populates all 8 "
                "FAssetChooser ResultsStructs + FallbackResult via UE CoreUObject SET (which Serialize cooks into "
                "CookedResults cleanly). Context parameter columns (MovementState, Context, Speed, StickDeltaAngle, "
                "Archetype) and deterministic rule evaluation are wired in C++/ABP by Worker 3B."
            ),
        }

    report = {
        "phase": "3A",
        "mode": mode_label,
        "engine_version": str(unreal.SystemLibrary.get_engine_version()),
        "status": "PASS" if not errors else "FAIL",
        "error_count": len(errors),
        "errors": errors,
        "schema": {
            "asset_path": SCHEMA_PATH,
            "sample_rate_hz": sample_rate,
            "data_preprocessor": data_preproc,
            "skeleton": skel_obj.get_path_name() if skel_obj else None,
            "mirror_data_table": mdt_obj.get_path_name() if mdt_obj else None,
            "channel_count": len(channels),
            "channels": channel_summary,
        },
        "normalization_set": {
            "asset_path": NORM_SET_PATH,
            "database_count": len(psn_dbs),
            "databases": psn_dbs,
        },
        "summary": {
            "total_databases": len(all_specs),
            "populated_databases": len(POPULATED_DB_SPECS),
            "placeholder_databases": len(PLACEHOLDER_DB_SPECS),
            "total_populated_clips": total_populated_clips,
            "total_root_motion_enabled": total_root_motion_ok,
            "total_root_motion_disabled": total_root_motion_false,
            "legacy_cmu_clip_count": len(legacy_cmu_hits),
        },
        "databases": db_reports,
        "chooser": cht_report,
    }

    REPORT_PATH.parent.mkdir(parents=True, exist_ok=True)
    with open(REPORT_PATH, "w", encoding="utf-8") as f:
        json.dump(report, f, indent=2)

    unreal.log(f"[Phase3A] Report written to {REPORT_PATH} (status={report['status']}, errors={len(errors)}).")
    if errors:
        for err in errors:
            unreal.log_error(f"[Phase3A] VALIDATION ERROR: {err}")
        raise RuntimeError(f"Phase 3A validation failed with {len(errors)} error(s).")
    return report


# --------------------------------------------------------------------------------------------------- Main
def main() -> None:
    mode = os.environ.get("ASHFIELD_P3A_MODE", "build").strip().lower()
    unreal.log(f"[Phase3A] Starting BuildPhase3PoseSearchAssets.py (mode={mode})")

    if mode == "build":
        preview_mesh = unreal.load_asset(GASP_PREVIEW_MESH_PATH)
        schema = build_schema()
        norm_set = build_normalization_set_shell()

        db_by_name: dict[str, Any] = {}
        populated_dbs: list[Any] = []
        for spec in POPULATED_DB_SPECS:
            db = build_populated_database(spec, schema, norm_set, preview_mesh)
            db_by_name[spec["name"]] = db
            populated_dbs.append(db)

        for spec in PLACEHOLDER_DB_SPECS:
            db = build_placeholder_database(spec, schema, norm_set, preview_mesh)
            db_by_name[spec["name"]] = db

        # Populate PSN_Hurler_Locomotion with all 6 populated locomotion databases
        norm_set.modify()
        norm_set.set_editor_property("databases", populated_dbs)
        save_asset_strict(norm_set)
        unreal.log(f"[Phase3A] Saved {NORM_SET_PATH} referencing {len(populated_dbs)} populated databases.")

        # Re-save populated databases after PSN_Hurler_Locomotion is finalized so references are clean
        for db in populated_dbs:
            save_asset_strict(db)

        build_chooser_table(db_by_name)
        verify_and_report("build")
    elif mode == "verify":
        verify_and_report("verify_fresh_reload")
    else:
        raise ValueError(f"Unknown ASHFIELD_P3A_MODE: {mode!r} (expected 'build' or 'verify')")

    unreal.log(f"[Phase3A] BuildPhase3PoseSearchAssets.py completed cleanly (mode={mode}).")


if __name__ == "__main__":
    main()
