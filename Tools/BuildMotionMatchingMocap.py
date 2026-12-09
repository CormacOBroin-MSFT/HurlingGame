"""Build a dense 42-clip real 120 Hz optical mocap locomotion & agility library for FIFA-grade Motion Matching.

Run headless inside Blender 4.5.17 with ``Art/AshfieldHurlerRig.blend``:

    blender --background --python-exit-code 1 Art/AshfieldHurlerRig.blend --python Tools/BuildMotionMatchingMocap.py -- \
        --out Saved/Fleet/F1A [--sheet]

Produces:
* ``<out>/bvh/*.bvh``                             cached source CMU BVH files (pinned commit + SHA-256)
* ``<out>/Clips/A_MM_<Name>.fbx``                 60 fps in-place FBX clips on 59-bone ``SK_AshfieldHurler``
* ``<out>/mm_manifest.json``                      clip metadata, source hashes, events, and QA metrics
* ``<out>/mm_reference.json``                     sampled UE mesh-space bone positions for UE 5.7 parity checks
* ``Content/Ashfield/Data/motion_matching_db.json`` Motion Matching pose-feature database (schema v1, 20 Hz stride=3)

Sources: Carnegie Mellon University Graphics Lab Motion Capture Database (unrestricted free research & commercial use,
NSF EIA-0196217), 2010 MotionBuilder-friendly BVH release by Bruce Hahne (cgspeed.com, no additional restrictions),
mirrored at ``una-dinosauria/cmu-mocap`` pinned to commit ``09a07f54f3bbb58797325f009282d0b2048a2871``.
"""

import argparse
import json
import math
import shutil
import sys
from pathlib import Path

import bpy
import numpy as np

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "Tools"))
import FetchAndRetargetMocap as frm  # noqa: E402
import HurlerCommon as common  # noqa: E402
import HurlerMotionClip as mc  # noqa: E402
import HurlerMotionLib as lib  # noqa: E402

TARGET_FPS = float(common.FRAME_RATE)  # 60.0
SAMPLE_STRIDE = 3                      # 20 Hz index over 60 Hz clips
HORIZONS_S = (0.15, 0.35, 0.60)
LOCO_ASSET_PREFIX = "/Game/Ashfield/Hurler/Locomotion"

# 42 curated real 120 Hz optical mocap takes covering Idles, Explosive Starts, Steady Gaits, Banked Curves,
# Sharp Cuts/Side-Steps/Spins, Evasive Feints, Hard Stops, and Defensive Jockey/Backpedal/Strafe/Pivot.
CLIP_CATALOG = [
    # 1. Idle & Ready (2 clips, tag=Idle, loop=True)
    dict(id="MM_Idle_Relaxed", tag="Idle", loop=True, mode="idle", bvh_rel="082/82_08.bvh", cmu_id="82_08",
         cmu_desc="stand still; casual walk forward (standing segment)", window=(120, 360),
         hurley_swing_scale=0.35, hurley_pitch_bias_deg=-8.0, hurley_carry_bias=(-4.0, -4.0, -2.0), finger_l_curl=0.20),
    dict(id="MM_Idle_Athletic", tag="Idle", loop=True, mode="idle", bvh_rel="077/77_03.bvh", cmu_id="77_03",
         cmu_desc="ready stance (athletic standing poise)", window=(660, 900),
         hurley_swing_scale=0.35, hurley_pitch_bias_deg=-6.0, hurley_carry_bias=(-4.5, -4.5, -1.0), finger_l_curl=0.30),

    # 2. Explosive Starts / Accelerations (5 clips, tag=Start, loop=False)
    dict(id="MM_Start_Drive", tag="Start", loop=False, mode="start", bvh_rel="102/102_30.bvh", cmu_id="102_30",
         cmu_desc="SraightDriveFromStop",
         hurley_swing_scale=0.50, hurley_pitch_bias_deg=-4.0, hurley_carry_bias=(-4.5, -4.0, 2.0), finger_l_curl=0.55),
    dict(id="MM_Start_Run", tag="Start", loop=False, mode="start", bvh_rel="143/143_03.bvh", cmu_id="143_03",
         cmu_desc="Start to Run",
         hurley_swing_scale=0.52, hurley_pitch_bias_deg=-4.0, hurley_carry_bias=(-4.5, -3.5, 3.0), finger_l_curl=0.60),
    dict(id="MM_Start_WalkToRun", tag="Start", loop=False, mode="start", bvh_rel="127/127_04.bvh", cmu_id="127_04",
         cmu_desc="Walk to Run",
         hurley_swing_scale=0.48, hurley_pitch_bias_deg=-4.0, hurley_carry_bias=(-4.5, -4.5, 1.5), finger_l_curl=0.45),
    dict(id="MM_Start_RightDrive", tag="Start", loop=False, mode="start", bvh_rel="102/102_31.bvh", cmu_id="102_31",
         cmu_desc="RightDrive (left then right)",
         hurley_swing_scale=0.48, hurley_pitch_bias_deg=-4.0, hurley_carry_bias=(-5.0, -4.0, 2.0), finger_l_curl=0.55),
    dict(id="MM_Start_LeftDrive", tag="Start", loop=False, mode="start", bvh_rel="102/102_32.bvh", cmu_id="102_32",
         cmu_desc="LeftDrive (right then left)",
         hurley_swing_scale=0.48, hurley_pitch_bias_deg=-4.0, hurley_carry_bias=(-5.0, -4.0, 2.0), finger_l_curl=0.55),

    # 3. Steady Gaits & Speeds (5 clips, tag=Locomotion, loop=True)
    dict(id="MM_Walk_Fwd", tag="Locomotion", loop=True, mode="gait", bvh_rel="007/07_01.bvh", cmu_id="07_01",
         cmu_desc="walk", cycle=(54, 185), l_contact_src=54, r_contact_src=120,
         hurley_swing_scale=0.45, hurley_pitch_bias_deg=-6.0, hurley_carry_bias=(-4.5, -5.0, -1.0), finger_l_curl=0.25),
    dict(id="MM_Jog_Fwd", tag="Locomotion", loop=True, mode="gait", bvh_rel="035/35_18.bvh", cmu_id="35_18",
         cmu_desc="run/jog", cycle=(23, 115), l_contact_src=23, r_contact_src=69,
         hurley_swing_scale=0.50, hurley_pitch_bias_deg=-2.0, hurley_carry_bias=(-4.5, -5.0, 2.0), finger_l_curl=0.45),
    dict(id="MM_Run_Fwd", tag="Locomotion", loop=True, mode="gait", bvh_rel="102/102_05.bvh", cmu_id="102_05",
         cmu_desc="RunningStraight", cycle=(14, 94), l_contact_src=53, r_contact_src=14,
         hurley_swing_scale=0.52, hurley_pitch_bias_deg=-2.0, hurley_carry_bias=(-4.5, -4.0, 3.0), finger_l_curl=0.55),
    dict(id="MM_Run_Fast", tag="Locomotion", loop=True, mode="gait", bvh_rel="016/16_45.bvh", cmu_id="16_45",
         cmu_desc="run/jog (fast steady run)", cycle=(7, 91), l_contact_src=49, r_contact_src=7,
         hurley_swing_scale=0.55, hurley_pitch_bias_deg=2.0, hurley_carry_bias=(-5.0, -5.0, 3.0), finger_l_curl=0.55),
    dict(id="MM_Sprint_Fwd", tag="Locomotion", loop=True, mode="gait", bvh_rel="127/127_08.bvh", cmu_id="127_08",
         cmu_desc="Run (high-speed sprint)", cycle=(39, 115), l_contact_src=76, r_contact_src=39,
         hurley_swing_scale=0.52, hurley_pitch_bias_deg=-8.0, hurley_carry_bias=(-3.5, -2.0, 5.0), finger_l_curl=0.65),

    # 4. Banked Curves & Arcs (8 clips, tag=Locomotion, loop=False)
    dict(id="MM_Jog_VeerLeft", tag="Locomotion", loop=False, mode="curve", bvh_rel="016/16_37.bvh", cmu_id="16_37",
         cmu_desc="run/jog, veer left",
         hurley_swing_scale=0.50, hurley_pitch_bias_deg=-2.0, hurley_carry_bias=(-4.5, -4.5, 2.0), finger_l_curl=0.45),
    dict(id="MM_Jog_VeerRight", tag="Locomotion", loop=False, mode="curve", bvh_rel="016/16_39.bvh", cmu_id="16_39",
         cmu_desc="run/jog, veer right",
         hurley_swing_scale=0.50, hurley_pitch_bias_deg=-2.0, hurley_carry_bias=(-4.5, -4.5, 2.0), finger_l_curl=0.45),
    dict(id="MM_Run_VeerLeft", tag="Locomotion", loop=False, mode="curve", bvh_rel="016/16_48.bvh", cmu_id="16_48",
         cmu_desc="run, veer left",
         hurley_swing_scale=0.52, hurley_pitch_bias_deg=0.0, hurley_carry_bias=(-5.0, -4.5, 2.5), finger_l_curl=0.55),
    dict(id="MM_Run_VeerRight", tag="Locomotion", loop=False, mode="curve", bvh_rel="016/16_49.bvh", cmu_id="16_49",
         cmu_desc="run, veer right",
         hurley_swing_scale=0.52, hurley_pitch_bias_deg=0.0, hurley_carry_bias=(-5.0, -4.5, 2.5), finger_l_curl=0.55),
    dict(id="MM_Run_WideLeft", tag="Locomotion", loop=False, mode="curve", bvh_rel="102/102_07.bvh", cmu_id="102_07",
         cmu_desc="RunningWideLeft",
         hurley_swing_scale=0.52, hurley_pitch_bias_deg=-2.0, hurley_carry_bias=(-5.0, -4.0, 3.0), finger_l_curl=0.55),
    dict(id="MM_Run_WideRight", tag="Locomotion", loop=False, mode="curve", bvh_rel="102/102_06.bvh", cmu_id="102_06",
         cmu_desc="RunningWideRight",
         hurley_swing_scale=0.52, hurley_pitch_bias_deg=-2.0, hurley_carry_bias=(-5.0, -4.0, 3.0), finger_l_curl=0.55),
    dict(id="MM_Run_TightLeft", tag="Locomotion", loop=False, mode="curve", bvh_rel="102/102_03.bvh", cmu_id="102_03",
         cmu_desc="SuperTightLeft",
         hurley_swing_scale=0.48, hurley_pitch_bias_deg=-4.0, hurley_carry_bias=(-5.0, -4.0, 2.5), finger_l_curl=0.50),
    dict(id="MM_Run_TightRight", tag="Locomotion", loop=False, mode="curve", bvh_rel="102/102_04.bvh", cmu_id="102_04",
         cmu_desc="SuperTightRight",
         hurley_swing_scale=0.48, hurley_pitch_bias_deg=-4.0, hurley_carry_bias=(-5.0, -4.0, 2.5), finger_l_curl=0.50),

    # 5. Sharp Cuts, Side-Steps & Spins (8 clips, tag=Cut, loop=False)
    dict(id="MM_Cut_90Left", tag="Cut", loop=False, mode="curve", bvh_rel="016/16_51.bvh", cmu_id="16_51",
         cmu_desc="run, 90-degree left turn", window=(10, 166),
         hurley_swing_scale=0.50, hurley_pitch_bias_deg=0.0, hurley_carry_bias=(-5.0, -5.0, 2.0), finger_l_curl=0.50),
    dict(id="MM_Cut_90Right", tag="Cut", loop=False, mode="curve", bvh_rel="016/16_53.bvh", cmu_id="16_53",
         cmu_desc="run, 90-degree right turn",
         hurley_swing_scale=0.50, hurley_pitch_bias_deg=-2.0, hurley_carry_bias=(-4.5, -4.0, 2.0), finger_l_curl=0.50),
    dict(id="MM_Cut_RunLeft", tag="Cut", loop=False, mode="curve", bvh_rel="127/127_11.bvh", cmu_id="127_11",
         cmu_desc="Run Left",
         hurley_swing_scale=0.50, hurley_pitch_bias_deg=-2.0, hurley_carry_bias=(-5.0, -4.5, 2.5), finger_l_curl=0.55),
    dict(id="MM_Cut_RunRight", tag="Cut", loop=False, mode="curve", bvh_rel="127/127_09.bvh", cmu_id="127_09",
         cmu_desc="Run Right",
         hurley_swing_scale=0.50, hurley_pitch_bias_deg=-2.0, hurley_carry_bias=(-5.0, -4.5, 2.5), finger_l_curl=0.55),
    dict(id="MM_Cut_SideStepLeft", tag="Cut", loop=False, mode="sidestep", bvh_rel="127/127_13.bvh", cmu_id="127_13",
         cmu_desc="Run Side Step Left",
         hurley_swing_scale=0.48, hurley_pitch_bias_deg=-2.0, hurley_carry_bias=(-5.0, -4.0, 2.5), finger_l_curl=0.50),
    dict(id="MM_Cut_SideStepRight", tag="Cut", loop=False, mode="sidestep", bvh_rel="127/127_14.bvh", cmu_id="127_14",
         cmu_desc="Run Side Step Right",
         hurley_swing_scale=0.48, hurley_pitch_bias_deg=-2.0, hurley_carry_bias=(-5.0, -4.0, 2.5), finger_l_curl=0.50),
    dict(id="MM_Cut_SpinLeft", tag="Cut", loop=False, mode="spin", bvh_rel="102/102_11.bvh", cmu_id="102_11",
         cmu_desc="OffensiveMoveSpinLeft",
         hurley_swing_scale=0.42, hurley_pitch_bias_deg=-6.0, hurley_carry_bias=(-5.0, -3.5, 3.0), finger_l_curl=0.50),
    dict(id="MM_Cut_SpinRight", tag="Cut", loop=False, mode="spin", bvh_rel="102/102_15.bvh", cmu_id="102_15",
         cmu_desc="OffensiveMoveSpinRight",
         hurley_swing_scale=0.42, hurley_pitch_bias_deg=-6.0, hurley_carry_bias=(-5.0, -3.5, 3.0), finger_l_curl=0.50),

    # 6. Feints & Evasive Dummies (4 clips, tag=Feint, loop=False)
    dict(id="MM_Feint_LeftGoRight", tag="Feint", loop=False, mode="feint", bvh_rel="102/102_18.bvh", cmu_id="102_18",
         cmu_desc="FeintLeftMoveRight",
         hurley_swing_scale=0.45, hurley_pitch_bias_deg=-5.0, hurley_carry_bias=(-5.0, -4.0, 2.5), finger_l_curl=0.50),
    dict(id="MM_Feint_RightGoLeft", tag="Feint", loop=False, mode="feint", bvh_rel="102/102_19.bvh", cmu_id="102_19",
         cmu_desc="FeintRightMoveLeft",
         hurley_swing_scale=0.45, hurley_pitch_bias_deg=-5.0, hurley_carry_bias=(-5.0, -4.0, 2.5), finger_l_curl=0.50),
    dict(id="MM_Feint_FakeShotRight", tag="Feint", loop=False, mode="feint", bvh_rel="102/102_20.bvh", cmu_id="102_20",
         cmu_desc="FakeShotBreakRight",
         hurley_swing_scale=0.45, hurley_pitch_bias_deg=-5.0, hurley_carry_bias=(-5.0, -4.0, 2.5), finger_l_curl=0.50),
    dict(id="MM_Feint_FakeShotLeft", tag="Feint", loop=False, mode="feint", bvh_rel="102/102_21.bvh", cmu_id="102_21",
         cmu_desc="FakeShotBreakLeft",
         hurley_swing_scale=0.45, hurley_pitch_bias_deg=-5.0, hurley_carry_bias=(-5.0, -4.0, 2.5), finger_l_curl=0.50),

    # 7. Hard Decelerations / Stops (3 clips, tag=Stop, loop=False)
    dict(id="MM_Stop_Quick", tag="Stop", loop=False, mode="stop", bvh_rel="127/127_05.bvh", cmu_id="127_05",
         cmu_desc="Run to Quick Stop",
         hurley_swing_scale=0.45, hurley_pitch_bias_deg=-4.0, hurley_carry_bias=(-5.0, -4.5, 2.0), finger_l_curl=0.45),
    dict(id="MM_Stop_Sudden", tag="Stop", loop=False, mode="stop", bvh_rel="016/16_57.bvh", cmu_id="16_57",
         cmu_desc="run/jog, sudden stop",
         hurley_swing_scale=0.48, hurley_pitch_bias_deg=-4.0, hurley_carry_bias=(-5.0, -5.0, 1.0), finger_l_curl=0.40),
    dict(id="MM_Stop_RunToStop", tag="Stop", loop=False, mode="stop", bvh_rel="143/143_02.bvh", cmu_id="143_02",
         cmu_desc="Run to Stop",
         hurley_swing_scale=0.48, hurley_pitch_bias_deg=-4.0, hurley_carry_bias=(-5.0, -4.5, 2.0), finger_l_curl=0.45),

    # 8. Defensive Jockey, Backpedal, Strafe & Pivot (7 clips, tag=Guard)
    dict(id="MM_Guard_Backpedal", tag="Guard", loop=True, mode="backpedal_gait", bvh_rel="143/143_39.bvh", cmu_id="143_39",
         cmu_desc="Walk Backwards (2-stride cyclic backpedal)", cycle=(778, 924), l_contact_src=778, r_contact_src=817,
         hurley_swing_scale=0.42, hurley_pitch_bias_deg=-6.0, hurley_carry_bias=(-5.0, -4.5, 1.0), finger_l_curl=0.35),
    dict(id="MM_Guard_StrafeSide", tag="Guard", loop=False, mode="guard", bvh_rel="143/143_40.bvh", cmu_id="143_40",
         cmu_desc="Walk Sideways (left strafe, reversal, right strafe)",
         hurley_swing_scale=0.40, hurley_pitch_bias_deg=-6.0, hurley_carry_bias=(-5.0, -4.5, 1.0), finger_l_curl=0.35),
    dict(id="MM_Guard_DefSideToSide", tag="Guard", loop=False, mode="guard", bvh_rel="102/102_27.bvh", cmu_id="102_27",
         cmu_desc="DefensiveMoveSideToSide",
         hurley_swing_scale=0.42, hurley_pitch_bias_deg=-6.0, hurley_carry_bias=(-5.5, -4.0, 2.0), finger_l_curl=0.40),
    dict(id="MM_Guard_DefZigZag", tag="Guard", loop=False, mode="guard", bvh_rel="102/102_26.bvh", cmu_id="102_26",
         cmu_desc="DefensiveMoveZigZag",
         hurley_swing_scale=0.42, hurley_pitch_bias_deg=-6.0, hurley_carry_bias=(-5.5, -4.0, 2.0), finger_l_curl=0.40),
    dict(id="MM_Guard_DefLeft", tag="Guard", loop=False, mode="guard", bvh_rel="102/102_25.bvh", cmu_id="102_25",
         cmu_desc="DefensiveLeftStopToStop",
         hurley_swing_scale=0.42, hurley_pitch_bias_deg=-6.0, hurley_carry_bias=(-5.5, -4.0, 2.0), finger_l_curl=0.40),
    dict(id="MM_Guard_DefRight", tag="Guard", loop=False, mode="guard", bvh_rel="102/102_24.bvh", cmu_id="102_24",
         cmu_desc="DefensiveRightStopToStop",
         hurley_swing_scale=0.42, hurley_pitch_bias_deg=-6.0, hurley_carry_bias=(-5.5, -4.0, 2.0), finger_l_curl=0.40),
    dict(id="MM_Guard_Pivot", tag="Guard", loop=False, mode="pivot", bvh_rel="102/102_29.bvh", cmu_id="102_29",
         cmu_desc="Pivoting (high-cadence defensive pivot window)",
         hurley_swing_scale=0.40, hurley_pitch_bias_deg=-6.0, hurley_carry_bias=(-5.5, -4.0, 2.0), finger_l_curl=0.40),
]


# --------------------------------------------------------------------------------------------------- BVH cache helper
def ensure_bvh_cached(bvh_dir: Path, rel_path: str) -> dict:
    bvh_dir.mkdir(parents=True, exist_ok=True)
    fname = Path(rel_path).name
    dst = bvh_dir / fname
    legacy = REPO / "Saved" / "Fleet" / "W1A_Mocap" / "bvh" / fname
    if (not dst.exists() or dst.stat().st_size < 1024) and legacy.exists() and legacy.stat().st_size >= 1024:
        shutil.copy2(legacy, dst)
    return frm.ensure_bvh(bvh_dir, rel_path)


# --------------------------------------------------------------------------------------------------- heading & windows
def _pelvis_psi_array(m_rot: np.ndarray, hips_idx: int) -> np.ndarray:
    """Continuous unwrapped pelvis heading psi(f) in radians where +psi = turning RIGHT (UE clockwise +Yaw).

    In Ashfield Blender space: canonical forward is -Y = (0, -1, 0), left is +X, right is -X.
    F(psi) = (-sin(psi), -cos(psi))  =>  psi = atan2(-fwd_x, -fwd_y).
    """
    fwd = m_rot[:, hips_idx] @ np.array([0.0, -1.0, 0.0])
    return np.unwrap(np.arctan2(-fwd[:, 0], -fwd[:, 1]))


def _smooth_linear_pad(arr: np.ndarray, sigma: float) -> np.ndarray:
    """Gaussian smooth with odd-reflection padding so velocity/slope at t=0 and t=end is never attenuated."""
    if sigma <= 0.1 or len(arr) < 5:
        return arr.copy()
    rad = min(len(arr) - 1, int(math.ceil(3.0 * sigma)))
    xs = np.arange(-rad, rad + 1, dtype=float)
    ker = np.exp(-0.5 * (xs / sigma) ** 2)
    ker /= ker.sum()
    if arr.ndim == 1:
        left = 2.0 * arr[0] - arr[rad:0:-1]
        right = 2.0 * arr[-1] - arr[-2:-(rad + 2):-1]
        pad = np.concatenate([left, arr, right])
        return np.convolve(pad, ker, mode="valid")
    out = np.empty_like(arr)
    for c in range(arr.shape[1]):
        col = arr[:, c]
        left = 2.0 * col[0] - col[rad:0:-1]
        right = 2.0 * col[-1] - col[-2:-(rad + 2):-1]
        pad = np.concatenate([left, col, right])
        out[:, c] = np.convolve(pad, ker, mode="valid")
    return out


def _travel_psi_array(hips_xy: np.ndarray, src_fps: float, smooth_sigma: float = 10.0) -> np.ndarray:
    vel_xy = np.gradient(hips_xy, 1.0 / src_fps, axis=0)
    vel_sm = frm._gaussian_smooth_1d(vel_xy, sigma=smooth_sigma)
    raw_psi = np.arctan2(-vel_sm[:, 0], -vel_sm[:, 1])
    return _smooth_linear_pad(np.unwrap(raw_psi), sigma=smooth_sigma)


def _auto_select_window(m_pos: np.ndarray, m_rot: np.ndarray, idx: dict, src_fps: float, mode: str) -> tuple[int, int]:
    """Automatically trim dead standing/T-pose frames using hip speed and pelvis yaw-rate curves."""
    F = len(m_pos)
    hips_xy = m_pos[:, idx["Hips"], :2]
    vel = np.gradient(hips_xy, 1.0 / src_fps, axis=0)
    spd = np.linalg.norm(vel, axis=1)
    spd_s = frm._gaussian_smooth_1d(spd, sigma=4.0)

    psi_p = _pelvis_psi_array(m_rot, idx["Hips"])
    yr_s = frm._gaussian_smooth_1d(np.abs(np.degrees(np.gradient(psi_p, 1.0 / src_fps))), sigma=4.0)

    act = np.where((spd_s > 40.0) | (yr_s > 40.0))[0]
    a0, a1 = (int(act[0]), int(act[-1])) if len(act) else (0, F - 1)

    if mode == "start":
        # Begin 18 frames (0.15 s) before first active drive so initial push-off is captured without dead idle.
        w0 = max(0, a0 - 18)
        w1 = F - 1
    elif mode == "curve" or mode == "sidestep" or mode == "spin":
        # Trim tiny 4-frame capture edge jitter while keeping full athletic curve/cut/spin.
        margin = min(4, F // 25)
        w0 = max(margin, a0)
        w1 = min(F - 1 - margin, a1)
        if w1 - w0 < 40:
            w0, w1 = 0, F - 1
    elif mode == "feint":
        # Backtrack from peak drive speed to the true feint onset (eliminating dead setup standing in 102_20/21).
        peak = int(np.argmax(spd_s))
        quiet_run = 0
        onset = 0
        for f in range(peak, -1, -1):
            if spd_s[f] < 40.0 and yr_s[f] < 35.0:
                quiet_run += 1
                if quiet_run >= 18:
                    onset = min(peak, f + 12)
                    break
            else:
                quiet_run = 0
        w0 = max(0, onset)
        w1 = min(F - 1, max(a1, peak + 24))
    elif mode == "stop":
        w0 = min(6, F // 25)
        peak = int(np.argmax(spd_s))
        settled = np.where((np.arange(F) > peak + 15) & (spd_s < 22.0))[0]
        if len(settled):
            w1 = min(F - 1, int(settled[0]) + 28)
        else:
            # Handle quick stop with slow balance recovery (e.g. 127_05): end ~0.6s after braking below 65 cm/s
            braked = np.where((np.arange(F) > peak + 25) & (spd_s < 65.0))[0]
            w1 = min(F - 1, int(braked[0]) + 105) if len(braked) else F - 1
    elif mode == "pivot":
        # Pick the 2.5 s (300-frame) window with maximum combined pivot angular velocity and footwork speed.
        win = min(int(round(2.5 * src_fps)), F - 1)
        best_s, best_sc = 0, -1.0
        for s in range(0, max(1, F - win), 6):
            sc = float(np.sum(yr_s[s:s + win]) + 0.45 * np.sum(spd_s[s:s + win]))
            if sc > best_sc:
                best_sc, best_s = sc, s
        w0, w1 = best_s, best_s + win
    elif mode == "guard":
        # Active defensive movement window (trim standing intro/outro).
        active_g = np.where((spd_s > 45.0) | (yr_s > 45.0))[0]
        if len(active_g):
            w0 = max(0, int(active_g[0]) - 12)
            w1 = min(F - 1, int(active_g[-1]) + 12)
        else:
            w0, w1 = 0, F - 1
    else:
        w0, w1 = 0, F - 1

    # Guarantee minimum 0.45 s clip duration
    if w1 - w0 < int(round(0.45 * src_fps)):
        w0, w1 = 0, F - 1
    return int(w0), int(w1)


# --------------------------------------------------------------------------------------------------- trajectory prep
def prepare_mm_trajectory(bvh: frm.BVHData, spec: dict, ash_leg_len: float):
    """Extract, scale, align into clean in-place heading frame, resample to 60 fps, AND return exact pre-treadmill
    world trajectory data for Motion Matching feature extraction.

    Returns (pos_60, rot_60, tpose_pos, tpose_rot, traj_world, meta).
    """
    idx = bvh.idx
    bvh_leg = (float(np.linalg.norm(bvh.offsets[idx["LeftLeg"]]))
               + float(np.linalg.norm(bvh.offsets[idx["LeftFoot"]])))
    scale = ash_leg_len / bvh_leg
    src_fps = round(1.0 / bvh.frame_time, 3)

    all_pos, all_rot = bvh.eval_fk(range(len(bvh.raw)))
    tpose_pos = all_pos[0] * scale
    tpose_rot = all_rot[0]
    m_pos = all_pos[1:] * scale
    m_rot = all_rot[1:]
    M_F = len(m_pos)

    mode = spec["mode"]
    meta = {
        "bvh_leg_units": round(bvh_leg, 4),
        "scale_cm_per_unit": round(scale, 5),
        "src_fps": src_fps,
        "mode": mode,
    }

    if mode in ("gait", "backpedal_gait"):
        c0, c1 = spec["cycle"]
        period = c1 - c0
        l0 = spec["l_contact_src"]
        r0 = spec["r_contact_src"]
        shift = (l0 - c0) % period

        hips_raw = m_pos[c0:c1 + 1, idx["Hips"]]
        disp_xy = hips_raw[-1, :2] - hips_raw[0, :2]
        stride_cm = float(np.linalg.norm(disp_xy))
        duration_s = period / src_fps

        if mode == "gait":
            # Forward travel direction aligns to Ashfield -Y
            u_fwd = disp_xy / max(stride_cm, 1e-6)
        else:
            # Backpedal: pelvis average facing aligns to Ashfield -Y (travel is along +Y, i.e. negative forward!)
            psi_seg = _pelvis_psi_array(m_rot[c0:c1 + 1], idx["Hips"])
            mean_psi = float(np.mean(psi_seg))
            u_fwd = np.array([-math.sin(mean_psi), -math.cos(mean_psi)], dtype=float)

        # Proper 2D rotation mapping u_fwd -> (0, -1): R = [[-uy, ux], [-ux, -uy]]
        R_align = np.array([
            [-u_fwd[1],  u_fwd[0], 0.0],
            [-u_fwd[0], -u_fwd[1], 0.0],
            [      0.0,       0.0, 1.0],
        ], dtype=float)

        seg_pos = np.einsum("ij,fkj->fki", R_align, m_pos[c0:c1 + 1])
        seg_rot = np.einsum("ij,fkjl->fkil", R_align, m_rot[c0:c1 + 1])

        # Record true pre-treadmill world hip XY in aligned frame (facing -Y) before removing constant belt velocity
        world_hips_raw = seg_pos[:, idx["Hips"], :2].copy()
        h0_xy = world_hips_raw[0].copy()
        h1_xy = world_hips_raw[-1].copy()
        stride_vec_xy = h1_xy - h0_xy

        ts = np.linspace(0.0, 1.0, period + 1)[:, None]
        belt_xy = h0_xy[None, :] + ts * stride_vec_xy[None, :]
        seg_pos[:, :, :2] -= belt_xy[:, None, :]
        mean_x = float(np.mean(seg_pos[:-1, idx["Hips"], 0]))
        seg_pos[:, :, 0] -= mean_x

        # Circular shift to frame 0 == Left Contact
        if shift != 0:
            body_pos = np.roll(seg_pos[:-1], -shift, axis=0)
            body_rot = np.roll(seg_rot[:-1], -shift, axis=0)
            seg_pos = np.concatenate([body_pos, body_pos[:1]], axis=0)
            seg_rot = np.concatenate([body_rot, body_rot[:1]], axis=0)
            # Reconstruct shifted continuous world root XY: local hip XY + constant belt progress
            belt_shifted = np.linspace(0.0, 1.0, period + 1)[:, None] * stride_vec_xy[None, :]
            world_xy_src = seg_pos[:, idx["Hips"], :2] + belt_shifted
        else:
            world_xy_src = world_hips_raw - h0_xy[None, :]
            world_xy_src[:, 0] -= mean_x

        out_n = max(16, int(round(duration_s * TARGET_FPS)))
        if out_n % 2 == 1:
            out_n += 1
        pos_60, rot_60 = frm._resample_frames(seg_pos, seg_rot, out_n, cyclic=True)

        # Resample pre-treadmill world XY and constant heading psi = 0 onto [0..out_n]
        u_grid = np.linspace(0.0, period, out_n + 1)
        world_xy_60 = np.column_stack([
            np.interp(u_grid, np.arange(period + 1), world_xy_src[:, 0]),
            np.interp(u_grid, np.arange(period + 1), world_xy_src[:, 1]),
        ])
        psi_60 = np.zeros(out_n + 1, dtype=float)
        # Keep exact cyclic stride vector (world_xy_60[-1] - world_xy_60[0] == stride_vec_xy)
        out_dur = out_n / TARGET_FPS
        avg_spd = stride_cm / out_dur

        r_phase = ((r0 - l0) % period) / float(period)
        meta.update({
            "source_frames": [int(c0), int(c1)],
            "phase_shift_src_frames": int(shift),
            "stride_cm": round(stride_cm, 2),
            "speed_cm_s": round(avg_spd, 1),
            "turn_deg": 0.0,
            "events": {
                "left_contact": 0.0,
                "right_contact": round(r_phase * out_dur, 4),
            },
        })
        traj_world = {
            "cyclic": True,
            "world_xy_60": world_xy_60,
            "psi_60": psi_60,
            "stride_xy": stride_vec_xy.copy(),
            "ext_xy_60": world_xy_60,
            "ext_psi_60": psi_60,
            "stop_clamp": False,
        }
        return pos_60, rot_60, tpose_pos, tpose_rot, traj_world, meta

    if mode == "idle":
        w0, w1 = spec["window"]
        seg_pos = m_pos[w0:w1 + 1].copy()
        seg_rot = m_rot[w0:w1 + 1].copy()

        left_vecs = seg_pos[:, idx["LeftUpLeg"], :2] - seg_pos[:, idx["RightUpLeg"], :2]
        mean_left = lib.unit(np.mean(left_vecs, axis=0))
        u_fwd = lib.unit(np.array([mean_left[1], -mean_left[0]]))
        R_align = np.array([
            [-u_fwd[1],  u_fwd[0], 0.0],
            [-u_fwd[0], -u_fwd[1], 0.0],
            [      0.0,       0.0, 1.0],
        ], dtype=float)
        seg_pos = np.einsum("ij,fkj->fki", R_align, seg_pos)
        seg_rot = np.einsum("ij,fkjl->fkil", R_align, seg_rot)

        foot_mid = 0.5 * (seg_pos[:, idx["LeftFoot"], :2] + seg_pos[:, idx["RightFoot"], :2])
        center_xy = np.mean(foot_mid, axis=0)
        seg_pos[:, :, :2] -= center_xy[None, None, :]

        duration_s = (w1 - w0) / src_fps
        out_n = max(30, int(round(duration_s * TARGET_FPS)))
        pos_60, rot_60 = frm._resample_frames(seg_pos, seg_rot, out_n, cyclic=False)
        world_xy_60 = np.zeros((out_n + 1, 2), dtype=float)
        psi_60 = np.zeros(out_n + 1, dtype=float)

        meta.update({
            "source_frames": [int(w0), int(w1)],
            "speed_cm_s": 0.0,
            "turn_deg": 0.0,
            "events": {},
        })
        traj_world = {
            "cyclic": True,
            "world_xy_60": world_xy_60,
            "psi_60": psi_60,
            "stride_xy": np.zeros(2, dtype=float),
            "ext_xy_60": world_xy_60,
            "ext_psi_60": psi_60,
            "stop_clamp": True,
        }
        return pos_60, rot_60, tpose_pos, tpose_rot, traj_world, meta

    # Non-cyclic athletic clips: start, curve, sidestep, spin, feint, stop, guard, pivot
    if "window" in spec:
        w0, w1 = spec["window"]
    else:
        w0, w1 = _auto_select_window(m_pos, m_rot, idx, src_fps, mode)

    # Extend lookahead slice up to +0.70 s beyond w1 if source BVH has real continuation frames!
    extra_src = int(math.ceil(0.75 * src_fps))
    w1_ext = min(M_F - 1, w1 + extra_src)
    ext_pos = m_pos[w0:w1_ext + 1].copy()
    ext_rot = m_rot[w0:w1_ext + 1].copy()
    F_seg = (w1 - w0) + 1
    F_ext = len(ext_pos)

    hips_ext_xy = ext_pos[:, idx["Hips"], :2].copy()
    vel_ext = np.gradient(hips_ext_xy, 1.0 / src_fps, axis=0)
    vel_ext_sm = frm._gaussian_smooth_1d(vel_ext, sigma=8.0)
    spd_ext_sm = np.linalg.norm(vel_ext_sm, axis=1)

    # Compute continuous character heading psi(f) (+psi = RIGHT in UE clockwise convention) on [w0..w1_ext]
    if mode in ("curve", "spin"):
        # Smooth travel velocity heading (preserves authentic inward lean, cut banking, and full 360-deg spin in place!)
        psi_ext = _travel_psi_array(hips_ext_xy, src_fps, smooth_sigma=10.0)
    elif mode == "stop":
        # Fixed heading aligned to initial approach direction (captures sideways hockey-brake flare cleanly!)
        k_init = min(F_seg - 1, max(12, F_seg // 5))
        d_init = hips_ext_xy[k_init] - hips_ext_xy[0]
        psi_const = math.atan2(-d_init[0], -d_init[1])
        psi_ext = np.full(F_ext, psi_const, dtype=float)
    elif mode in ("start", "feint", "sidestep", "guard", "pivot"):
        # Smooth pelvis facing heading: rock-solid at zero speed AND preserves authentic lateral/backward/evasive footwork!
        psi_raw = _pelvis_psi_array(ext_rot, idx["Hips"])
        sigma_h = 14.0 if mode in ("sidestep", "guard") else 11.0
        psi_ext = _smooth_linear_pad(psi_raw, sigma=sigma_h)
    else:
        raise ValueError(f"Unknown mode: {mode}")

    # Anchor world coordinate origin at frame 0 (world_xy[0] = 0, world heading aligned so initial heading = 0)
    psi0 = float(psi_ext[0])
    psi_rel_ext = psi_ext - psi0
    R0 = frm._rotate_z(psi0)
    world_xy_ext = ((hips_ext_xy - hips_ext_xy[0]) @ R0[:2, :2].T)
    # Lightly smooth root XY with linear-slope reflection so t=0/t=end velocity is exact (sigma=4f @ 120 Hz = 33 ms)
    world_xy_ext_sm = _smooth_linear_pad(world_xy_ext, sigma=4.0)

    # Convert active window [0..F_seg-1] into in-place canonical Ashfield frame (facing -Y)
    seg_pos = ext_pos[:F_seg].copy()
    seg_rot = ext_rot[:F_seg].copy()
    hips_seg_sm = _smooth_linear_pad(seg_pos[:, idx["Hips"], :2], sigma=10.0)
    for f in range(F_seg):
        seg_pos[f, :, :2] -= hips_seg_sm[f]
        R_f = frm._rotate_z(float(psi_ext[f]))
        seg_pos[f] = seg_pos[f] @ R_f.T
        seg_rot[f] = np.einsum("ij,kjl->kil", R_f, seg_rot[f])
    # Center mean lateral X near 0 (keeps natural sway without static lateral bias)
    seg_pos[:, :, 0] -= float(np.mean(seg_pos[:, idx["Hips"], 0]))

    duration_s = (w1 - w0) / src_fps
    out_n = max(24, int(round(duration_s * TARGET_FPS)))
    pos_60, rot_60 = frm._resample_frames(seg_pos, seg_rot, out_n, cyclic=False)
    out_dur = out_n / TARGET_FPS

    # Resample pre-treadmill world trajectory (both [0..out_n] and extended continuation [0..out_ext_n]) at 60 fps
    step_src = src_fps / TARGET_FPS
    out_ext_n = max(out_n, int(math.floor((F_ext - 1) / step_src)))
    src_grid_seg = np.linspace(0.0, F_seg - 1, out_n + 1)
    world_xy_60 = np.column_stack([
        np.interp(src_grid_seg, np.arange(F_ext), world_xy_ext_sm[:, 0]),
        np.interp(src_grid_seg, np.arange(F_ext), world_xy_ext_sm[:, 1]),
    ])
    psi_60 = np.interp(src_grid_seg, np.arange(F_ext), psi_rel_ext)

    # Build extended 60 Hz trajectory array (exact match on [0..out_n], plus real continuation frames after out_n!)
    if out_ext_n > out_n:
        extra_steps = np.arange(1, out_ext_n - out_n + 1) * ((F_seg - 1) / float(out_n))
        src_grid_extra = np.minimum(F_ext - 1, (F_seg - 1) + extra_steps)
        ext_xy_extra = np.column_stack([
            np.interp(src_grid_extra, np.arange(F_ext), world_xy_ext_sm[:, 0]),
            np.interp(src_grid_extra, np.arange(F_ext), world_xy_ext_sm[:, 1]),
        ])
        ext_psi_extra = np.interp(src_grid_extra, np.arange(F_ext), psi_rel_ext)
        ext_xy_60 = np.vstack([world_xy_60, ext_xy_extra])
        ext_psi_60 = np.concatenate([psi_60, ext_psi_extra])
    else:
        ext_xy_60 = world_xy_60
        ext_psi_60 = psi_60

    # Summary stats & sync markers
    spd_seg = spd_ext_sm[:F_seg]
    avg_spd = float(np.mean(spd_seg))
    turn_deg = math.degrees(float(psi_60[-1] - psi_60[0]))
    events = {}
    if mode == "curve" or mode == "sidestep" or mode == "spin":
        apex_f = int(np.argmin(spd_seg))
        events["cut_apex"] = round((apex_f / max(1, F_seg - 1)) * out_dur, 4)
    elif mode == "stop":
        decel = -np.gradient(spd_seg, 1.0 / src_fps)
        lo = min(5, F_seg // 4)
        hi = max(lo + 1, F_seg - 5)
        plant_f = int(np.argmax(decel[lo:hi]) + lo)
        events["brake_plant"] = round((plant_f / max(1, F_seg - 1)) * out_dur, 4)
    elif mode == "start":
        accel = np.gradient(spd_seg, 1.0 / src_fps)
        drive_f = int(np.argmax(accel))
        events["drive_peak"] = round((drive_f / max(1, F_seg - 1)) * out_dur, 4)
    elif mode == "feint":
        accel = np.gradient(spd_seg, 1.0 / src_fps)
        brk_f = int(np.argmax(accel))
        events["feint_break"] = round((brk_f / max(1, F_seg - 1)) * out_dur, 4)

    meta.update({
        "source_frames": [int(w0), int(w1)],
        "speed_cm_s": round(avg_spd, 1),
        "entry_speed_cm_s": round(float(np.mean(spd_seg[:max(4, F_seg // 10)])), 1),
        "exit_speed_cm_s": round(float(np.mean(spd_seg[-max(4, F_seg // 10):])), 1),
        "turn_deg": round(turn_deg, 1),
        "events": events,
    })
    traj_world = {
        "cyclic": False,
        "world_xy_60": world_xy_60,
        "psi_60": psi_60,
        "stride_xy": np.zeros(2, dtype=float),
        "ext_xy_60": ext_xy_60,
        "ext_psi_60": ext_psi_60,
        "stop_clamp": (mode == "stop"),
    }
    return pos_60, rot_60, tpose_pos, tpose_rot, traj_world, meta


# --------------------------------------------------------------------------------------------------- retargeting solver
def retarget_mm_clip(rig_model: lib.RigModel, bvh: frm.BVHData, pos_60: np.ndarray, rot_60: np.ndarray,
                     tpose_pos: np.ndarray, tpose_rot: np.ndarray, spec: dict):
    """Retarget 60 fps Ashfield-space BVH onto the frozen 59-bone Ashfield skeleton.

    Extends FetchAndRetargetMocap._retarget_clip with stronger hurley ground/body clearance guards
    (bas_min_z >= 40 cm, hurley_body_min_gap >= 10 cm) and guaranteed zero boot-sole penetration on every frame.
    """
    r = rig_model
    ix = r.idx
    bidx = bvh.idx
    F = len(pos_60)
    cyclic = bool(spec["loop"])

    def bvh_delta(f, joint_name):
        j = bidx[joint_name]
        return rot_60[f, j] @ tpose_rot[j].T

    tpose_pel_z = float(tpose_pos[bidx["Hips"], 2])
    ash_pel_z = float(r.head0[ix["pelvis"], 2])
    base_z_shift = ash_pel_z - tpose_pel_z

    hip_x_corr = {}
    for side, b_upleg in (("l", "LeftUpLeg"), ("r", "RightUpLeg")):
        ash_hx = float(r.head0[ix[f"thigh_{side}"], 0] - r.head0[ix["pelvis"], 0])
        bvh_hx = float(tpose_pos[bidx[b_upleg], 0] - tpose_pos[bidx["Hips"], 0])
        hip_x_corr[side] = ash_hx - bvh_hx

    hurley_rest_G, hurley_rest_H, hurley_rest_F = r.hurley_carry(
        flex=12.0, abd=-30.0, rot=6.0, elb=28.0, tilt=14.0, across=-4.0
    )
    hurley_rest_G = hurley_rest_G + np.asarray(spec.get("hurley_carry_bias", (0.0, 0.0, 0.0)), dtype=float)
    pitch_bias = lib.rx(float(spec.get("hurley_pitch_bias_deg", 0.0)))
    hurley_rest_H = lib.unit(pitch_bias @ hurley_rest_H)
    hurley_rest_F = lib.unit(pitch_bias @ hurley_rest_F)

    bvh_rw_chest = np.zeros((F, 3), dtype=float)
    for f in range(F):
        d_chest = bvh_delta(f, "Spine1")
        rel = pos_60[f, bidx["RightHand"]] - pos_60[f, bidx["Spine1"]]
        bvh_rw_chest[f] = d_chest.T @ rel
    bvh_rw_mean = np.mean(bvh_rw_chest, axis=0)

    bvh_leg_len = (float(np.linalg.norm(bvh.offsets[bidx["LeftLeg"]]))
                   + float(np.linalg.norm(bvh.offsets[bidx["LeftFoot"]])))
    bvh_arm_len = (float(np.linalg.norm(bvh.offsets[bidx["LeftForeArm"]]))
                   + float(np.linalg.norm(bvh.offsets[bidx["LeftHand"]]))) * ((r.l_thigh + r.l_calf) / bvh_leg_len)
    arm_scale = (r.l_upper + r.l_fore) / max(bvh_arm_len, 1e-3)

    def clamp_pitch(d_mat, max_deg=32.0):
        up_v = d_mat @ np.array([0.0, 0.0, 1.0])
        ang = math.degrees(math.acos(float(np.clip(up_v[2], -1.0, 1.0))))
        if ang > max_deg:
            excess = (ang - max_deg) * 0.60
            axis = lib.unit(np.cross(up_v, np.array([0.0, 0.0, 1.0])))
            return lib.axis_angle(axis, math.radians(excess)) @ d_mat
        return d_mat

    def solve_frame(f, global_z_shift: float, foot_z_lifts: dict = None, pel_z_extra: float = 0.0):
        st = lib._State(r)
        st.place_local(ix["root"], np.eye(3))

        # 1. Pelvis
        d_pel = bvh_delta(f, "Hips")
        pel_pos = pos_60[f, bidx["Hips"]].copy()
        pel_pos[2] += global_z_shift + pel_z_extra
        pb = ix["pelvis"]
        wr, hr = st.parent_frame(pb)
        st.loc[pb] = r.Rel[pb].T @ (wr.T @ (pel_pos - hr) - r.off[pb])
        st.place(pb, d_pel @ r.R0[pb])
        st.H[pb] = pel_pos

        # 2. Spine
        d_s1 = clamp_pitch(bvh_delta(f, "LowerBack"), 30.0)
        d_s2 = clamp_pitch(bvh_delta(f, "Spine"), 32.0)
        d_s3 = clamp_pitch(bvh_delta(f, "Spine1"), 32.0)
        st.place(ix["spine_01"], d_s1 @ r.R0[ix["spine_01"]])
        st.place(ix["spine_02"], d_s2 @ r.R0[ix["spine_02"]])
        st.place(ix["spine_03"], d_s3 @ r.R0[ix["spine_03"]])

        # 3. Neck & Head
        d_head = bvh_delta(f, "Head")
        fwd_chest = d_s3 @ np.array([0.0, -1.0, 0.0])
        yaw_chest = math.atan2(fwd_chest[0], -fwd_chest[1])
        d_level = frm._rotate_z(yaw_chest)
        d_head_clean = lib.rot_slerp(d_head, d_level, 0.45)
        d_neck_clean = lib.rot_slerp(d_s3, d_head_clean, 0.45)
        st.place(ix["neck"], d_neck_clean @ r.R0[ix["neck"]])
        st.place(ix["head"], d_head_clean @ r.R0[ix["head"]])

        s3 = ix["spine_03"]
        p3 = st.W[s3] @ r.R0[s3].T
        t_chest = st.H[s3] - p3 @ r.head0[s3]

        # 4. Legs
        for side, b_up, b_lo, b_ft, b_toe in (
            ("l", "LeftUpLeg", "LeftLeg", "LeftFoot", "LeftToeBase"),
            ("r", "RightUpLeg", "RightLeg", "RightFoot", "RightToeBase"),
        ):
            thigh, calf, foot, ball = (ix[f"{n}_{side}"] for n in ("thigh", "calf", "foot", "ball"))
            hip_w = st.head_of(thigh)

            bvh_ank_rel = pos_60[f, bidx[b_ft]] - pos_60[f, bidx["Hips"]]
            ankle_target = pel_pos + bvh_ank_rel
            pel_left = d_pel @ np.array([1.0, 0.0, 0.0])
            ankle_target = ankle_target + pel_left * (0.65 * hip_x_corr[side])
            if foot_z_lifts and side in foot_z_lifts:
                ankle_target[2] += foot_z_lifts[side]

            bvh_hip_p = pos_60[f, bidx[b_up]]
            bvh_knee_p = pos_60[f, bidx[b_lo]]
            bvh_foot_p = pos_60[f, bidx[b_ft]]
            leg_axis = lib.unit(bvh_foot_p - bvh_hip_p)
            knee_vec = bvh_knee_p - bvh_hip_p
            pole = knee_vec - leg_axis * float(knee_vec @ leg_axis)
            pole = d_pel @ np.array([0.0, -1.0, 0.0]) if np.linalg.norm(pole) < 1e-3 else lib.unit(pole)

            t_dir, f_dir, hinge, _, _ = lib.two_bone(hip_w, ankle_target, pole, r.l_thigh, r.l_calf, reach=0.996)
            st.place(thigh, lib.frame_from(t_dir, hinge, r.s_local[f"thigh_{side}"]))
            st.place(calf, lib.frame_from(f_dir, hinge, r.s_local[f"calf_{side}"]))
            st.place(foot, bvh_delta(f, b_ft) @ r.R0[foot])
            st.place(ball, bvh_delta(f, b_toe) @ r.R0[ball])

        # 5. Left Arm
        cl_l, up_l, lo_l, hd_l = (ix[f"{n}_l"] for n in ("clavicle", "upperarm", "lowerarm", "hand"))
        st.place(cl_l, lib.rot_slerp(p3, bvh_delta(f, "LeftShoulder"), 0.5) @ r.R0[cl_l])
        sh_l = st.head_of(up_l)
        wrist_l = sh_l + arm_scale * (pos_60[f, bidx["LeftHand"]] - pos_60[f, bidx["LeftArm"]])

        wl_c = p3.T @ (wrist_l - t_chest)
        if 95.0 < wl_c[2] < 155.0 and -22.0 < wl_c[1] < 15.0 and wl_c[0] < 19.0:
            wl_c[0] = 19.0
            wrist_l = p3 @ wl_c + t_chest

        elb_l_v = pos_60[f, bidx["LeftForeArm"]] - pos_60[f, bidx["LeftArm"]]
        arm_l_ax = lib.unit(pos_60[f, bidx["LeftHand"]] - pos_60[f, bidx["LeftArm"]])
        pole_l = elb_l_v - arm_l_ax * float(elb_l_v @ arm_l_ax)
        pole_l = p3 @ np.array([0.45, 0.65, -0.60]) if np.linalg.norm(pole_l) < 1e-3 else lib.unit(pole_l)

        tu, fl, hl, _, _ = lib.two_bone(sh_l, wrist_l, pole_l, r.l_upper, r.l_fore, reach=0.985)
        st.place(up_l, lib.frame_from(tu, hl, r.s_local["upperarm_l"]))
        w_lo_l0 = lib.frame_from(fl, hl, r.s_local["lowerarm_l"])
        w_hd_l = lib.rot_slerp(w_lo_l0 @ r.Rel[hd_l], bvh_delta(f, "LeftHand") @ r.R0[hd_l], 0.55)
        q_hl = r.Rel[hd_l].T @ w_lo_l0.T @ w_hd_l
        tw_l = max(-1.0, min(1.0, lib.twist_about_y(q_hl)))
        st.place(lo_l, w_lo_l0 @ lib.axis_angle([0.0, 1.0, 0.0], 0.5 * tw_l))
        st.place(hd_l, w_hd_l)

        # 6. Right Arm + Hurley Stabilization with strict ground (>= 48 cm) & body (>= 14 cm) clearance guards
        cl_r, up_r, lo_r, hd_r = (ix[f"{n}_r"] for n in ("clavicle", "upperarm", "lowerarm", "hand"))
        st.place(cl_r, lib.rot_slerp(p3, bvh_delta(f, "RightShoulder"), 0.35) @ r.R0[cl_r])
        sh_r = st.head_of(up_r)

        swing_scale = float(spec.get("hurley_swing_scale", 0.48))
        rw_delta_c = (bvh_rw_chest[f] - bvh_rw_mean) * swing_scale
        rw_delta_c[0] = float(np.clip(rw_delta_c[0], -7.0, 4.5))
        rw_delta_c[1] = float(np.clip(rw_delta_c[1], -15.0, 13.0))
        rw_delta_c[2] = float(np.clip(rw_delta_c[2], -7.0, 9.0))

        g_c = hurley_rest_G + rw_delta_c
        g_c[0] = min(g_c[0], -24.5)
        g_c[2] = max(g_c[2], 97.0)

        pump_pitch = float(np.clip(-rw_delta_c[1] * 0.75, -14.0, 14.0))
        pump_yaw = float(np.clip(-rw_delta_c[1] * 0.35, -8.0, 8.0))
        r_pump = lib.rz(pump_yaw) @ lib.rx(pump_pitch)
        h_c = lib.unit(r_pump @ hurley_rest_H)
        f_c = lib.unit(r_pump @ hurley_rest_F)

        g_w = p3 @ g_c + t_chest
        h_w, f_w = lib.orthonormal(p3 @ h_c, p3 @ f_c)

        # Keep hurley bas well above turf (>= 52 cm target, strictly above 40 cm QA contract)
        bas_w = g_w + h_w * lib.HURLEY_SWEET
        if bas_w[2] < 52.0:
            dz = (52.0 - bas_w[2]) / lib.HURLEY_SWEET
            h_w = lib.unit(h_w + np.array([0.0, 0.0, dz + 0.06]))
            h_w, f_w = lib.orthonormal(h_w, f_w)
            bas_w = g_w + h_w * lib.HURLEY_SWEET

        # Push grip slightly outward if deep crouch/lunge ever brings shaft close to right knee/thigh/torso
        for _ in range(3):
            ab = bas_w - g_w
            ab2 = max(float(ab @ ab), 1e-6)
            min_d = 1e9
            for jname in ("calf_r", "thigh_r", "spine_02"):
                pt = st.H[ix[jname]]
                t_seg = float(np.clip(((pt - g_w) @ ab) / ab2, 0.0, 1.0))
                d = float(np.linalg.norm(pt - (g_w + t_seg * ab)))
                if d < min_d:
                    min_d = d
            if min_d >= 16.0:
                break
            g_c[0] -= (18.0 - min_d)
            g_w = p3 @ g_c + t_chest
            bas_w = g_w + h_w * lib.HURLEY_SWEET

        o_t = np.column_stack([np.cross(f_w, h_w), f_w, h_w])
        w_hand_r = o_t @ r.hurley_C.T
        wrist_r = g_w - w_hand_r @ r.hurley_o

        elb_r_v = pos_60[f, bidx["RightForeArm"]] - pos_60[f, bidx["RightArm"]]
        arm_r_ax = lib.unit(pos_60[f, bidx["RightHand"]] - pos_60[f, bidx["RightArm"]])
        pole_r_mocap = elb_r_v - arm_r_ax * float(elb_r_v @ arm_r_ax)
        pole_r_base = p3 @ np.array([-0.55, 0.60, -0.58])
        pole_r = lib.unit(0.65 * pole_r_base + 0.35 * lib.unit(pole_r_mocap)) if np.linalg.norm(pole_r_mocap) > 1e-3 else lib.unit(pole_r_base)

        tu_r, fl_r, hl_r, _, _ = lib.two_bone(sh_r, wrist_r, pole_r, r.l_upper, r.l_fore, reach=0.985)
        st.place(up_r, lib.frame_from(tu_r, hl_r, r.s_local["upperarm_r"]))
        w_lo_r0 = lib.frame_from(fl_r, hl_r, r.s_local["lowerarm_r"])
        q_hr = r.Rel[hd_r].T @ w_lo_r0.T @ w_hand_r
        tw_r = max(-1.1, min(1.1, lib.twist_about_y(q_hr)))
        st.place(lo_r, w_lo_r0 @ lib.axis_angle([0.0, 1.0, 0.0], 0.5 * tw_r))
        st.place(hd_r, w_hand_r)

        # 7. Fingers
        curl_l = float(spec.get("finger_l_curl", 0.35))
        for side, curl_val in (("l", curl_l), ("r", 1.0)):
            for finger in lib.FINGER_NAMES:
                for link in (1, 2, 3):
                    fname = f"{finger}_{link:02}_{side}"
                    fb = ix[fname]
                    rel_a = lib.FINGER_RELAX[finger][link - 1]
                    grip_a = lib.FINGER_GRIP[finger][link - 1]
                    ang = rel_a + curl_val * (grip_a - rel_a)
                    st.place_local(fb, lib.axis_angle(r.finger_axes[fname], math.radians(ang)))

        st.finish()

        # Re-project local rotations onto exact SO(3) via unit quaternion round-trip
        st_clean = lib._State(r)
        st_clean.loc = st.loc.copy()
        for b in range(r.n):
            u_m, _, vt_m = np.linalg.svd(st.Q[b])
            q_so3 = u_m @ vt_m
            if np.linalg.det(q_so3) < 0:
                u_m[:, -1] *= -1.0
                q_so3 = u_m @ vt_m
            st_clean.place_local(b, lib.quat_to_mat(lib.mat_to_quat(q_so3)))

        sol = lib.Solution()
        sol.Q, sol.W, sol.H, sol.loc, sol.err, sol.targets = (
            st_clean.Q, st_clean.W, st_clean.H, st_clean.loc, {}, {}
        )
        return sol

    # Pass 1: Measure boot-sole floor offset
    raw_sols = [solve_frame(f, base_z_shift) for f in range(F)]
    frame_min_z = [
        min(
            min(p[2] for p in mc.sole_points(r, s, "l").values()),
            min(p[2] for p in mc.sole_points(r, s, "r").values()),
        )
        for s in raw_sols
    ]
    floor_ref = float(np.percentile(frame_min_z, 10))
    global_z_shift = base_z_shift - floor_ref + 0.25

    # Pass 2: Per-foot zero-floor-penetration guard (with fallback pelvis lift if needed)
    sols = []
    for f in range(F):
        sol = solve_frame(f, global_z_shift)
        lifts = {}
        pel_extra = 0.0
        for _ in range(4):
            changed = False
            for side in ("l", "r"):
                sp = mc.sole_points(r, sol, side)
                low = min(p[2] for p in sp.values())
                if low < 0.04:
                    lifts[side] = lifts.get(side, 0.0) + (0.09 - low)
                    changed = True
            if not changed:
                break
            sol = solve_frame(f, global_z_shift, foot_z_lifts=lifts, pel_z_extra=pel_extra)
            # If extreme ankle extension prevented foot lift from clearing ground, also nudge pelvis slightly
            still_low = min(
                min(p[2] for p in mc.sole_points(r, sol, "l").values()),
                min(p[2] for p in mc.sole_points(r, sol, "r").values()),
            )
            if still_low < 0.02:
                pel_extra += (0.06 - still_low)
                sol = solve_frame(f, global_z_shift, foot_z_lifts=lifts, pel_z_extra=pel_extra)
        sols.append(sol)

    # Pass 3: Exact SO(3) seamless cyclic loop closure
    if cyclic:
        locs = np.array([s.loc for s in sols])
        pel_gap = locs[-1, ix["pelvis"]] - locs[0, ix["pelvis"]]
        Q_start = sols[0].Q
        Q_end = sols[-1].Q
        bone_gaps = [lib.rot_axis_angle(Q_end[b].T @ Q_start[b]) for b in range(r.n)]

        closed_sols = []
        for f in range(F):
            u = f / float(F - 1)
            st = lib._State(r)
            if f == F - 1:
                st.loc = sols[0].loc.copy()
                for b in range(r.n):
                    st.place_local(b, lib.quat_to_mat(lib.mat_to_quat(Q_start[b])))
            else:
                st.loc = sols[f].loc.copy()
                st.loc[ix["pelvis"]] -= pel_gap * u
                for b in range(r.n):
                    ax, ang = bone_gaps[b]
                    q_mat = sols[f].Q[b] @ lib.axis_angle(ax, ang * u)
                    u_m, _, vt_m = np.linalg.svd(q_mat)
                    q_so3 = u_m @ vt_m
                    if np.linalg.det(q_so3) < 0:
                        u_m[:, -1] *= -1.0
                        q_so3 = u_m @ vt_m
                    st.place_local(b, lib.quat_to_mat(lib.mat_to_quat(q_so3)))
            sol_c = lib.Solution()
            sol_c.Q, sol_c.W, sol_c.H, sol_c.loc, sol_c.err, sol_c.targets = st.Q, st.W, st.H, st.loc, {}, {}
            closed_sols.append(sol_c)

        worst_z = min(
            min(
                min(p[2] for p in mc.sole_points(r, s, "l").values()),
                min(p[2] for p in mc.sole_points(r, s, "r").values()),
            )
            for s in closed_sols
        )
        if worst_z < 0.02:
            dz_pel = 0.06 - worst_z
            pel_idx = ix["pelvis"]
            pel_loc_dz = r.R0[pel_idx].T @ np.array([0.0, 0.0, dz_pel])
            rebuilt = []
            for s in closed_sols:
                st = lib._State(r)
                st.loc = s.loc.copy()
                st.loc[pel_idx] += pel_loc_dz
                for b in range(r.n):
                    st.place_local(b, lib.quat_to_mat(lib.mat_to_quat(s.Q[b])))
                sol_r = lib.Solution()
                sol_r.Q, sol_r.W, sol_r.H, sol_r.loc, sol_r.err, sol_r.targets = st.Q, st.W, st.H, st.loc, {}, {}
                rebuilt.append(sol_r)
            closed_sols = rebuilt
        sols = closed_sols

    return sols


# --------------------------------------------------------------------------------------------------- Motion Matching DB
def _sample_world_traj(traj_world: dict, n: int, t_query: float) -> tuple[np.ndarray, float]:
    """Query pre-treadmill world (xy, psi) at arbitrary future time t_query >= 0."""
    dt = 1.0 / TARGET_FPS
    if traj_world["cyclic"]:
        dur = n * dt
        if dur <= 1e-6:
            return traj_world["world_xy_60"][0].copy(), float(traj_world["psi_60"][0])
        cycles = math.floor(t_query / dur)
        t_mod = t_query - cycles * dur
        u = t_mod / dt
        i0 = min(int(math.floor(u)), n - 1)
        i1 = i0 + 1
        a = u - i0
        xy = (1.0 - a) * traj_world["world_xy_60"][i0] + a * traj_world["world_xy_60"][i1]
        xy = xy + cycles * traj_world["stride_xy"]
        psi = float((1.0 - a) * traj_world["psi_60"][i0] + a * traj_world["psi_60"][i1])
        return xy, psi

    ext_xy = traj_world["ext_xy_60"]
    ext_psi = traj_world["ext_psi_60"]
    max_idx = len(ext_xy) - 1
    u = t_query / dt
    if u <= max_idx:
        i0 = min(int(math.floor(u)), max_idx - 1) if max_idx > 0 else 0
        i1 = min(i0 + 1, max_idx)
        a = max(0.0, u - i0)
        xy = (1.0 - a) * ext_xy[i0] + a * ext_xy[i1]
        psi = float((1.0 - a) * ext_psi[i0] + a * ext_psi[i1])
        return xy, psi

    # Beyond available BVH continuation frames: hold at rest for stops, else smoothly continue exit velocity
    dt_over = (u - max_idx) * dt
    if traj_world.get("stop_clamp", False) or max_idx < 2:
        return ext_xy[-1].copy(), float(ext_psi[-1])
    k = min(6, max_idx)
    v_end = (ext_xy[-1] - ext_xy[-1 - k]) / (k * dt)
    yr_end = float((ext_psi[-1] - ext_psi[-1 - k]) / (k * dt))
    # Exponentially damp yaw rate past clip end so extrapolated path settles cleanly onto straight exit heading
    tau = 0.25
    dpsi = yr_end * tau * (1.0 - math.exp(-dt_over / tau))
    psi_out = float(ext_psi[-1] + dpsi)
    # Integrate velocity rotated by half the damped heading delta
    v_rot = frm._rotate_z(-0.5 * dpsi)[:2, :2] @ v_end
    return ext_xy[-1] + v_rot * dt_over, psi_out


def extract_mm_clip_record(rig_model: lib.RigModel, sols: list, traj_world: dict, spec: dict, meta: dict) -> dict:
    """Compute exact FIFA Motion Matching pose-feature records (schema v1, stride=3 -> 20 Hz)."""
    r = rig_model
    ix = r.idx
    n = len(sols) - 1
    dt = 1.0 / TARGET_FPS
    cyclic = bool(spec["loop"])
    world_xy = traj_world["world_xy_60"]
    psi_arr = traj_world["psi_60"]

    # Root world velocity and yaw rate at every 60 Hz frame
    v_root_w = np.zeros((n + 1, 2), dtype=float)
    yaw_rate_rad = np.zeros(n + 1, dtype=float)
    for f in range(n + 1):
        if cyclic and n >= 2:
            if f == 0:
                p_prev = world_xy[n - 1] - traj_world["stride_xy"]
                p_next = world_xy[1]
                psi_prev, psi_next = psi_arr[n - 1], psi_arr[1]
            elif f == n:
                p_prev = world_xy[n - 1]
                p_next = world_xy[1] + traj_world["stride_xy"]
                psi_prev, psi_next = psi_arr[n - 1], psi_arr[1]
            else:
                p_prev, p_next = world_xy[f - 1], world_xy[f + 1]
                psi_prev, psi_next = psi_arr[f - 1], psi_arr[f + 1]
            v_root_w[f] = (p_next - p_prev) / (2.0 * dt)
            yaw_rate_rad[f] = (psi_next - psi_prev) / (2.0 * dt)
        else:
            f0 = max(0, f - 1)
            f1 = min(n, f + 1)
            span = max(1, f1 - f0) * dt
            v_root_w[f] = (world_xy[f1] - world_xy[f0]) / span
            yaw_rate_rad[f] = (psi_arr[f1] - psi_arr[f0]) / span

    # World-space foot & ball positions in Ashfield cm (reconstructed from retargeted in-place pose + world root)
    foot_world = {}
    ball_world = {}
    for side in ("l", "r"):
        fi = ix[f"foot_{side}"]
        bi = ix[f"ball_{side}"]
        fw = np.zeros((n + 1, 3), dtype=float)
        bw = np.zeros((n + 1, 3), dtype=float)
        for f in range(n + 1):
            R_inv = frm._rotate_z(-float(psi_arr[f]))
            root3 = np.array([world_xy[f, 0], world_xy[f, 1], 0.0], dtype=float)
            fw[f] = R_inv @ sols[f].H[fi] + root3
            bw[f] = R_inv @ sols[f].H[bi] + root3
        foot_world[side] = fw
        ball_world[side] = bw

    def world_vel_at(arr3: np.ndarray, f: int) -> np.ndarray:
        if cyclic and n >= 2:
            s3 = np.array([traj_world["stride_xy"][0], traj_world["stride_xy"][1], 0.0])
            if f == 0:
                return (arr3[1] - (arr3[n - 1] - s3)) / (2.0 * dt)
            if f == n:
                return ((arr3[1] + s3) - arr3[n - 1]) / (2.0 * dt)
            return (arr3[f + 1] - arr3[f - 1]) / (2.0 * dt)
        f0 = max(0, f - 1)
        f1 = min(n, f + 1)
        return (arr3[f1] - arr3[f0]) / (max(1, f1 - f0) * dt)

    # Sample every SAMPLE_STRIDE frames (skip duplicate end frame on cyclic loops)
    frame_indices = list(range(0, n, SAMPLE_STRIDE)) if cyclic else list(range(0, n + 1, SAMPLE_STRIDE))
    # Precompute per-foot stance baseline height across the clip (absorbs minor CMU studio floor tilt cleanly)
    foot_z_thr = {}
    for side in ("l", "r"):
        fi = ix[f"foot_{side}"]
        zs = np.array([float(sols[f].H[fi, 2]) for f in range(n + 1)], dtype=float)
        foot_z_thr[side] = min(22.0, float(np.percentile(zs, 10)) + 5.0)
    est_clip_spd = float(meta["speed_cm_s"])
    contact_v_thr = 60.0 if spec["tag"] == "Idle" else (105.0 if est_clip_spd < 240.0 else 145.0)

    frames_out = []
    speeds_accum = []

    for f in frame_indices:
        t = f * dt
        psi = float(psi_arr[f])
        # Character local XY basis in Ashfield world space:
        # F = (-sin(psi), -cos(psi)) [Forward], R = (-cos(psi), +sin(psi)) [Right]
        F_vec = np.array([-math.sin(psi), -math.cos(psi)], dtype=float)
        R_vec = np.array([-math.cos(psi),  math.sin(psi)], dtype=float)

        vr = float(v_root_w[f] @ R_vec)
        vf = float(v_root_w[f] @ F_vec)
        spd = math.hypot(vr, vf)
        speeds_accum.append(spd)

        # Future trajectory samples at [0.15, 0.35, 0.60] s relative to current root & heading
        traj_xy = []
        traj_yaw = []
        p_now = world_xy[f]
        for h in HORIZONS_S:
            p_fut, psi_fut = _sample_world_traj(traj_world, n, t + h)
            dp = p_fut - p_now
            traj_xy.append([round(float(dp @ R_vec), 2), round(float(dp @ F_vec), 2)])
            traj_yaw.append(round(math.degrees(psi_fut - psi), 2))

        # Foot positions & velocities in UE Skeletal Mesh Space ([X_left, Y_fwd, Z_up])
        R_to_local = frm._rotate_z(psi)
        fpos_ue = {}
        fvel_ue = {}
        contacts = {}
        for side in ("l", "r"):
            fpos_ue[side] = [round(float(v), 2) for v in common.ue_position(sols[f].H[ix[f"foot_{side}"]])]
            vf_ash = R_to_local @ world_vel_at(foot_world[side], f)
            vb_ash = R_to_local @ world_vel_at(ball_world[side], f)
            vf_ue_vec = common.ue_position(vf_ash)
            fvel_ue[side] = [round(float(v), 2) for v in vf_ue_vec]

            ankle_z = float(sols[f].H[ix[f"foot_{side}"], 2])
            min_foot_spd = min(float(np.linalg.norm(vf_ash)), float(np.linalg.norm(vb_ash)))
            contacts[side] = 1 if (ankle_z <= foot_z_thr[side] and min_foot_spd <= contact_v_thr) else 0

        frames_out.append({
            "t": round(t, 4),
            "speed": round(spd, 2),
            "vel_local": [round(vr, 2), round(vf, 2)],
            "yaw_rate_deg_s": round(math.degrees(float(yaw_rate_rad[f])), 2),
            "traj_xy": traj_xy,
            "traj_yaw_deg": traj_yaw,
            "foot_l": fpos_ue["l"],
            "foot_r": fpos_ue["r"],
            "foot_l_vel": fvel_ue["l"],
            "foot_r_vel": fvel_ue["r"],
            "contact_l": contacts["l"],
            "contact_r": contacts["r"],
        })

    avg_speed = float(meta["speed_cm_s"]) if cyclic else (float(np.mean(speeds_accum)) if speeds_accum else 0.0)
    return {
        "id": spec["id"],
        "asset_path": f"{LOCO_ASSET_PREFIX}/A_{spec['id']}",
        "tag": spec["tag"],
        "loop": cyclic,
        "duration_s": round(n * dt, 4),
        "avg_speed_cm_s": round(avg_speed, 1),
        "turn_deg": round(float(meta.get("turn_deg", 0.0)), 1),
        "frames": frames_out,
    }


# --------------------------------------------------------------------------------------------------- main
def parse_args():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path, default=REPO / "Saved" / "Fleet" / "F1A")
    parser.add_argument("--only", default="", help="Comma-separated clip IDs to build (e.g. MM_Walk_Fwd,MM_Cut_90Left)")
    parser.add_argument("--sheet", action="store_true", help="Render visual QA contact sheet PNG")
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    args = parser.parse_args(argv)
    args.out = args.out.resolve()
    return args


def main():
    args = parse_args()
    common.use_centimetres()
    rig = bpy.data.objects[common.ARMATURE_OBJECT]
    body = bpy.data.objects.get(common.BODY_OBJECT)
    hurley = bpy.data.objects.get("SM_AshfieldHurley")
    common.verify_skeleton(rig)

    for act in list(bpy.data.actions):
        bpy.data.actions.remove(act)
    mc.prepare_rig(rig)

    rig_model = lib.RigModel(rig, body, hurley)
    ash_leg_len = rig_model.l_thigh + rig_model.l_calf
    only = {s.strip() for s in args.only.split(",") if s.strip()}

    bvh_dir = args.out / "bvh"
    clips_dir = args.out / "Clips"
    clips_dir.mkdir(parents=True, exist_ok=True)

    manifest_clips = []
    reference_data = {}
    mm_db_clips = []
    sheet_items = []
    source_ledger = {}

    for spec in CLIP_CATALOG:
        cid = spec["id"]
        if only and cid not in only:
            continue

        src_info = ensure_bvh_cached(bvh_dir, spec["bvh_rel"])
        source_ledger[spec["cmu_id"]] = {
            "cmu_id": spec["cmu_id"],
            "description": spec["cmu_desc"],
            "url": src_info["url"],
            "filename": src_info["filename"],
            "bytes": src_info["bytes"],
            "sha256": src_info["sha256"],
            "commit": frm.CMU_COMMIT,
            "used_for": f"A_{cid}",
        }

        bvh = frm.BVHData(Path(src_info["file"]))
        pos_60, rot_60, tpose_pos, tpose_rot, traj_world, traj_meta = prepare_mm_trajectory(bvh, spec, ash_leg_len)
        sols = retarget_mm_clip(rig_model, bvh, pos_60, rot_60, tpose_pos, tpose_rot, spec)

        n = len(sols) - 1
        asset_name = f"A_{cid}"
        dummy_clip = mc.Clip(
            name=asset_name,
            n=n,
            family="motion_matching",
            loop=bool(spec["loop"]),
            speed=float(traj_meta["speed_cm_s"]),
            carry=False,
            notes=f"Retargeted from CMU Mocap {spec['cmu_id']} ({spec['cmu_desc']})",
        )
        res = mc.Result(dummy_clip, sols, [{} for _ in sols])
        qa = frm.compute_qa(rig_model, res, bool(spec["loop"]), float(traj_meta["speed_cm_s"]))

        # Enforce hard QA contracts on every single clip
        if qa["sole_min_z_cm"] < 0.0:
            raise RuntimeError(f"{asset_name}: boot sole penetration ({qa['sole_min_z_cm']} cm < 0)")
        if qa["bas_min_z_cm"] < 40.0:
            raise RuntimeError(f"{asset_name}: hurley bas too low ({qa['bas_min_z_cm']} cm < 40)")
        if qa["hurley_body_min_gap_cm"] < 10.0:
            raise RuntimeError(f"{asset_name}: hurley clips body ({qa['hurley_body_min_gap_cm']} cm < 10)")

        action = mc.write_action(rig_model, rig, res, fake_user=True)
        mc.assign(rig, action)
        b_pos_err, b_ang_err = mc.verify_against_blender(rig_model, rig, res, frames=(0, n // 2, n))
        qa["blender_verify_pos_cm"] = round(b_pos_err, 4)
        qa["blender_verify_ang_deg"] = round(b_ang_err, 4)
        if b_pos_err > 0.05 or b_ang_err > 0.25:
            raise RuntimeError(f"{asset_name}: Blender pose mismatch ({b_pos_err:.4f} cm, {b_ang_err:.3f} deg)")

        fbx_path = clips_dir / f"{asset_name}.fbx"
        common.export_animation(fbx_path, rig, action, frame_range=(0, n))

        # Reference bone positions for strict UE 5.7 parity verification
        sample_frames = sorted({0, n // 4, n // 2, (3 * n) // 4, n})
        ref_frames = {}
        for sf in sample_frames:
            so = sols[sf]
            ref_frames[str(sf)] = {
                bname: [round(float(v), 4) for v in common.ue_position(so.H[rig_model.idx[bname]])]
                for bname in frm.REFERENCE_BONES
            }
        reference_data[asset_name] = ref_frames

        # Motion Matching DB clip entry
        mm_record = extract_mm_clip_record(rig_model, sols, traj_world, spec, traj_meta)
        mm_db_clips.append(mm_record)

        entry = {
            "id": cid,
            "asset_name": asset_name,
            "asset_path": mm_record["asset_path"],
            "file": f"Clips/{asset_name}.fbx",
            "tag": spec["tag"],
            "mode": spec["mode"],
            "frames": n + 1,
            "indexed_poses": len(mm_record["frames"]),
            "duration": round(n / TARGET_FPS, 6),
            "loop": bool(spec["loop"]),
            "speed_cm_s": float(mm_record["avg_speed_cm_s"]),
            "turn_deg": float(mm_record["turn_deg"]),
            "source_cmu_id": spec["cmu_id"],
            "source_desc": spec["cmu_desc"],
            "source_url": src_info["url"],
            "source_sha256": src_info["sha256"],
            "source_bytes": src_info["bytes"],
            "events": traj_meta.get("events", {}),
            "trajectory": {k: v for k, v in traj_meta.items() if k != "events"},
            "qa": qa,
        }
        manifest_clips.append(entry)
        sheet_items.append({"name": asset_name, "action": action.name, "frames": n + 1, "speed_cm_s": entry["speed_cm_s"]})

        c_l = sum(fr["contact_l"] for fr in mm_record["frames"])
        c_r = sum(fr["contact_r"] for fr in mm_record["frames"])
        nf = max(1, len(mm_record["frames"]))
        print(
            f"[BuildMM] {asset_name:<25} [{spec['tag']:<10}] {n+1:>3}f ({n/TARGET_FPS:>4.2f}s, {nf:>3}p) "
            f"loop={str(spec['loop']):<5} spd={entry['speed_cm_s']:>5.1f} turn={entry['turn_deg']:>+6.1f} "
            f"sole={qa['sole_min_z_cm']:>4.2f} bas={qa['bas_min_z_cm']:>5.1f} gap={qa['hurley_body_min_gap_cm']:>4.1f} "
            f"cnt={c_l}/{c_r}"
        )

    total_poses = sum(len(c["frames"]) for c in mm_db_clips)
    manifest = {
        "fps": int(TARGET_FPS),
        "sample_stride_frames": SAMPLE_STRIDE,
        "skeleton": "SK_AshfieldHurler_Skeleton",
        "bone_count": len(rig_model.names),
        "units": "centimetres",
        "axes": "Blender: -Y forward, +X left, +Z up (UE mesh space: +Y forward, +X left, +Z up)",
        "clip_count": len(manifest_clips),
        "total_indexed_poses": total_poses,
        "source_repository": f"https://github.com/{frm.CMU_REPO}",
        "source_commit": frm.CMU_COMMIT,
        "sources": list(source_ledger.values()),
        "clips": manifest_clips,
    }
    (args.out / "mm_manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    (args.out / "mm_reference.json").write_text(json.dumps(reference_data, indent=1), encoding="utf-8")

    if not only:
        mm_db = {
            "schema_version": 1,
            "fps": TARGET_FPS,
            "sample_stride_frames": SAMPLE_STRIDE,
            "trajectory_horizons_s": list(HORIZONS_S),
            "clips": mm_db_clips,
        }
        db_text = json.dumps(mm_db, indent=2)
        db_dst = REPO / "Content" / "Ashfield" / "Data" / "motion_matching_db.json"
        db_dst.parent.mkdir(parents=True, exist_ok=True)
        db_dst.write_text(db_text, encoding="utf-8")
        (args.out / "motion_matching_db.json").write_text(db_text, encoding="utf-8")
        print(f"[BuildMM] wrote {db_dst} ({len(mm_db_clips)} clips, {total_poses} indexed poses, {len(db_text):,} bytes)")

    print(f"[BuildMM] COMPLETE: {len(manifest_clips)} clips, {total_poses} indexed poses -> {args.out}")

    if args.sheet and sheet_items:
        frm.render_contact_sheet(rig, sheet_items[:12], args.out / "qa_contact_sheet.png")


if __name__ == "__main__":
    main()
