"""Retarget 60 Hz 3D video/BVH pose JSON onto Ashfield's 59-bone SK_AshfieldHurler_Skeleton.

Run headless inside Blender 4.5.17 with ``Art/AshfieldHurlerRig.blend``:

    blender --background --python-exit-code 1 Art/AshfieldHurlerRig.blend --python Tools/RetargetVideoPoseToHurler.py -- \\
        --pose Saved/Fleet/F1C/Out/pose3d.json \\
        --name VideoTest_Strike \\
        --skill strike \\
        --out Saved/Fleet/F1C/Out

Produces:
  * ``<out>/A_<Name>.fbx``          60 fps in-place FBX on the 59-bone deform skeleton
  * ``<out>/video_manifest.json``   events, contact timing, floor clearance, hurley grip QA, pose confidence stats
  * ``<out>/video_reference.json``  UE mesh-space bone checkpoints for strict < 0.10 cm parity verification
  * ``<out>/manifest.json`` & ``<out>/motion_reference.json``  (direct ImportHurlerMotion.py compatibility)
  * ``<out>/qa_retarget_frames/``   optional Workbench renders of retargeted keyframes when ``--render-qa-frames`` is set
"""

import argparse
import json
import math
import sys
from pathlib import Path

import bpy
import numpy as np

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "Tools"))
import HurlerCommon as common  # noqa: E402
import HurlerMotionClip as mc  # noqa: E402
import HurlerMotionLib as lib  # noqa: E402

TARGET_FPS = float(common.FRAME_RATE)  # 60.0

SKILLS = (
    "strike", "strike_left", "hand_pass",
    "catch", "high_catch", "jab_lift", "solo",
    "free_run", "tackle", "hook",
)

REFERENCE_BONES = (
    "pelvis", "spine_03", "head",
    "hand_l", "hand_r", "foot_l", "foot_r", "ball_l", "ball_r",
    "calf_l", "calf_r", "lowerarm_r", "hurley_grip_r", "hurley_bas_r",
    "ball_carry_l", "index_02_r",
)


# --------------------------------------------------------------------------------------------------- math helpers
def _smoothstep(x: float) -> float:
    t = max(0.0, min(1.0, float(x)))
    return t * t * (3.0 - 2.0 * t)


def _gauss_1d(arr: np.ndarray, sigma: float) -> np.ndarray:
    if sigma <= 0.15 or len(arr) < 5:
        return arr.copy()
    rad = int(math.ceil(3.0 * sigma))
    xs = np.arange(-rad, rad + 1, dtype=float)
    ker = np.exp(-0.5 * (xs / sigma) ** 2)
    ker /= ker.sum()
    if arr.ndim == 1:
        return np.convolve(np.pad(arr, (rad, rad), mode="edge"), ker, mode="valid")
    out = np.empty_like(arr, dtype=float)
    for c in range(arr.shape[1]):
        out[:, c] = np.convolve(np.pad(arr[:, c], (rad, rad), mode="edge"), ker, mode="valid")
    return out


def _rot_z(theta_rad: float) -> np.ndarray:
    c, s = math.cos(theta_rad), math.sin(theta_rad)
    return np.array([[c, -s, 0.0], [s, c, 0.0], [0.0, 0.0, 1.0]], dtype=float)


def _project_so3(m: np.ndarray) -> np.ndarray:
    u, _, vt = np.linalg.svd(m)
    q = u @ vt
    if np.linalg.det(q) < 0:
        u[:, -1] *= -1.0
        q = u @ vt
    return lib.quat_to_mat(lib.mat_to_quat(q))


def _clamp_up_tilt(d_mat: np.ndarray, max_deg: float) -> np.ndarray:
    up_v = d_mat @ np.array([0.0, 0.0, 1.0])
    ang = math.degrees(math.acos(float(np.clip(up_v[2], -1.0, 1.0))))
    if ang > max_deg:
        excess = (ang - max_deg) * 0.72
        axis = lib.unit(np.cross(up_v, np.array([0.0, 0.0, 1.0])))
        if np.linalg.norm(axis) > 1e-6:
            return lib.axis_angle(axis, math.radians(excess)) @ d_mat
    return d_mat


def _build_frame_left_up(left_v: np.ndarray, up_v: np.ndarray) -> np.ndarray:
    """Build Ashfield delta rotation (+X left, +Y back, +Z up) from observed left and up vectors."""
    left = lib.unit(left_v)
    up = lib.unit(up_v)
    if np.linalg.norm(left) < 1e-6:
        left = np.array([1.0, 0.0, 0.0])
    if np.linalg.norm(up) < 1e-6:
        up = np.array([0.0, 0.0, 1.0])
    # In Ashfield (+X left, -Y fwd, +Z up): up x left = +Y (back)
    back = np.cross(up, left)
    if np.linalg.norm(back) < 1e-6:
        back = np.array([0.0, 1.0, 0.0])
    back = lib.unit(back)
    up = lib.unit(np.cross(left, back))
    left = lib.unit(np.cross(back, up))
    return np.column_stack([left, back, up])


def _window_weight(f: int, f_start: int, f_end: int, ramp: int = 5) -> float:
    if f_end < f_start:
        return 0.0
    if f < f_start - ramp or f > f_end + ramp:
        return 0.0
    if f_start <= f <= f_end:
        return 1.0
    if f < f_start:
        return _smoothstep((f - (f_start - ramp)) / float(max(1, ramp)))
    return _smoothstep(((f_end + ramp) - f) / float(max(1, ramp)))


def _push_outside_torso_ellipsoid(pt_chest: np.ndarray, margin_scale: float = 1.0) -> np.ndarray:
    """Keep a wrist/grip point in chest space comfortably outside the ribcage/helmet."""
    p = pt_chest.copy()
    # Torso ellipsoid in rest Ashfield chest space: centre=(0, 0, 124), radii=(20, 14, 26)
    c_torso = np.array([0.0, -1.0, 124.0])
    r_torso = np.array([20.5, 14.5, 25.0]) * margin_scale
    rel = (p - c_torso) / r_torso
    n = float(np.linalg.norm(rel))
    if n < 1.0:
        if n < 1e-4:
            rel = np.array([0.0, -1.0, 0.0])
        else:
            rel = rel / n
        p = c_torso + rel * r_torso * 1.04
    # Head/helmet clearance sphere: centre=(0, -1, 169), radius=19 cm
    c_head = np.array([0.0, -1.0, 169.0])
    dh = p - c_head
    nh = float(np.linalg.norm(dh))
    if nh < 20.0:
        d_dir = lib.unit(dh) if nh > 1e-4 else np.array([-0.5, -0.8, 0.2])
        p = c_head + d_dir * 20.5
    return p


# --------------------------------------------------------------------------------------------------- load pose3d
def load_pose3d(path: Path):
    data = json.loads(path.read_text(encoding="utf-8"))
    jnames = list(data["joint_names"])
    jidx = {n: i for i, n in enumerate(jnames)}
    frames = data["frames"]
    F = len(frames)
    J = len(jnames)
    pos = np.zeros((F, J, 3), dtype=float)
    vis = np.zeros((F, J), dtype=float)
    contact_l = np.zeros(F, dtype=bool)
    contact_r = np.zeros(F, dtype=bool)
    root_vel = np.zeros((F, 3), dtype=float)
    for f, fr in enumerate(frames):
        contact_l[f] = bool(fr.get("contact_l", False))
        contact_r[f] = bool(fr.get("contact_r", False))
        rv = fr.get("root_vel_cm_s", [0.0, 0.0, 0.0])
        root_vel[f] = np.asarray(rv, dtype=float)
        jd = fr["joints"]
        vd = fr.get("visibility", {})
        for i, nm in enumerate(jnames):
            pos[f, i] = jd[nm]
            vis[f, i] = float(vd.get(nm, 1.0))
    return data, jidx, pos, vis, contact_l, contact_r, root_vel


# --------------------------------------------------------------------------------------------------- skill analysis
def analyze_video_skill(pos: np.ndarray, jidx: dict, fps: float, skill: str,
                        contact_l: np.ndarray, contact_r: np.ndarray) -> dict:
    """Detect key biomechanical events directly from the video's 3D kinematics."""
    F = len(pos)
    dt = 1.0 / max(fps, 1.0)

    # Hip & chest yaw trajectories (radians, 0 = facing Ashfield -Y)
    hip_l = pos[:, jidx["hip_l"], :2]
    hip_r = pos[:, jidx["hip_r"], :2]
    sh_l = pos[:, jidx["shoulder_l"], :2]
    sh_r = pos[:, jidx["shoulder_r"], :2]
    pel_yaw = np.unwrap(np.arctan2(hip_l[:, 1] - hip_r[:, 1], hip_l[:, 0] - hip_r[:, 0]))
    sh_yaw = np.unwrap(np.arctan2(sh_l[:, 1] - sh_r[:, 1], sh_l[:, 0] - sh_r[:, 0]))
    hip_w = np.abs(np.degrees(np.gradient(pel_yaw, dt)))
    sh_w = np.abs(np.degrees(np.gradient(sh_yaw, dt)))

    chest = pos[:, jidx["chest"]]
    wr_l_rel = pos[:, jidx["wrist_l"]] - chest
    wr_r_rel = pos[:, jidx["wrist_r"]] - chest
    spd_l = np.linalg.norm(np.gradient(wr_l_rel, dt, axis=0), axis=1)
    spd_r = np.linalg.norm(np.gradient(wr_r_rel, dt, axis=0), axis=1)
    hand_sep = np.linalg.norm(pos[:, jidx["wrist_l"]] - pos[:, jidx["wrist_r"]], axis=1)

    # Smooth curves slightly so peak detection ignores single-frame spikes
    comb_swing = _gauss_1d(
        0.40 * (sh_w / max(float(sh_w.max()), 1.0))
        + 0.25 * (hip_w / max(float(hip_w.max()), 1.0))
        + 0.25 * (spd_r / max(float(spd_r.max()), 1.0))
        + 0.10 * (spd_l / max(float(spd_l.max()), 1.0)),
        sigma=2.0,
    )
    # Ignore edge 10% frames when locating peak strike/action if clip is long enough
    margin = max(2, min(6, F // 8))
    inner = slice(margin, max(margin + 1, F - margin))

    info = {"skill": skill, "events": {}}

    if skill in ("strike", "strike_left"):
        f_contact = int(np.argmax(comb_swing[inner]) + margin)
        # Windup load sits ~0.18-0.25s before contact, follow-through ~0.22-0.28s after
        pre_f = max(4, min(15, int(round(0.22 * fps))))
        post_f = max(5, min(17, int(round(0.25 * fps))))
        f_lock = max(2, f_contact - pre_f)
        f_unlock = min(F - 2, f_contact + post_f)
        f_windup = max(0, f_lock - max(3, int(round(0.10 * fps))))
        info.update({
            "f_windup": f_windup,
            "f_lock": f_lock,
            "f_contact": f_contact,
            "f_unlock": f_unlock,
            "sh_yaw_rad": sh_yaw,
            "peak_sh_ang_vel_deg_s": round(float(sh_w[f_contact]), 1),
            "peak_hand_r_spd_cm_s": round(float(spd_r[f_contact]), 1),
            "min_hand_sep_cm": round(float(hand_sep[f_lock:f_unlock + 1].min()), 1),
        })
        info["events"] = {
            "windup": round(f_windup / fps, 4),
            "lock_grip": round(f_lock / fps, 4),
            "contact": round(f_contact / fps, 4),
            "unlock_grip": round(f_unlock / fps, 4),
        }

    elif skill == "hand_pass":
        sm_l = _gauss_1d(spd_l, sigma=1.8)
        f_strike = int(np.argmax(sm_l[inner]) + margin)
        f_load = max(0, f_strike - max(4, int(round(0.18 * fps))))
        f_follow = min(F - 1, f_strike + max(4, int(round(0.18 * fps))))
        info.update({"f_load": f_load, "f_strike": f_strike, "f_follow": f_follow})
        info["events"] = {
            "hand_pass_load": round(f_load / fps, 4),
            "hand_pass_contact": round(f_strike / fps, 4),
            "hand_pass_follow": round(f_follow / fps, 4),
        }

    elif skill in ("catch", "high_catch"):
        lh_z = pos[:, jidx["wrist_l"], 2]
        pel_z = pos[:, jidx["pelvis"], 2]
        score = _gauss_1d(0.65 * (lh_z - lh_z.min()) + 0.35 * (pel_z - pel_z.min()), sigma=2.0)
        f_apex = int(np.argmax(score[inner]) + margin)
        # Detect takeoff / landing from contact_l & contact_r if airborne exists
        air = (~contact_l) & (~contact_r)
        f_takeoff = max(0, f_apex - max(4, int(round(0.20 * fps))))
        f_land = min(F - 1, f_apex + max(4, int(round(0.22 * fps))))
        if air[f_apex]:
            a0 = f_apex
            while a0 > 0 and air[a0 - 1]:
                a0 -= 1
            a1 = f_apex
            while a1 < F - 1 and air[a1 + 1]:
                a1 += 1
            f_takeoff, f_land = a0, a1
        info.update({"f_takeoff": f_takeoff, "f_apex": f_apex, "f_land": f_land})
        info["events"] = {
            "takeoff": round(f_takeoff / fps, 4),
            "catch_apex": round(f_apex / fps, 4),
            "landing": round(f_land / fps, 4),
        }

    elif skill == "jab_lift":
        pel_z = _gauss_1d(pos[:, jidx["pelvis"], 2], sigma=2.0)
        f_scoop = int(np.argmin(pel_z[inner]) + margin)
        f_catch = min(F - 1, f_scoop + max(6, int(round(0.22 * fps))))
        info.update({"f_scoop": f_scoop, "f_catch": f_catch})
        info["events"] = {
            "scoop": round(f_scoop / fps, 4),
            "catch": round(f_catch / fps, 4),
        }

    elif skill == "solo":
        pel_z = _gauss_1d(pos[:, jidx["pelvis"], 2], sigma=1.5)
        f_tap = int(np.argmin(pel_z[inner]) + margin)
        info.update({"f_tap": f_tap})
        # Also detect first L and R contacts
        ev = {"solo_tap": round(f_tap / fps, 4)}
        for side, cmask in (("left_contact", contact_l), ("right_contact", contact_r)):
            onsets = np.where(np.diff(cmask.astype(int)) > 0)[0] + 1
            if len(onsets):
                ev[side] = round(int(onsets[0]) / fps, 4)
        info["events"] = ev

    else:  # free_run, tackle, hook
        f_peak = int(np.argmax(comb_swing[inner]) + margin)
        info.update({"f_peak": f_peak})
        ev = {"peak_action": round(f_peak / fps, 4)}
        for side, cmask in (("left_contact", contact_l), ("right_contact", contact_r)):
            onsets = np.where(np.diff(cmask.astype(int)) > 0)[0] + 1
            if len(onsets):
                ev[side] = round(int(onsets[0]) / fps, 4)
        info["events"] = ev

    return info


# --------------------------------------------------------------------------------------------------- retargeting solver
def _best_hand_roll(r: lib.RigModel, st_body: lib._State, side: str, shoulder: np.ndarray,
                    wrist_fn, w_hand_fn, pole: np.ndarray, prev_roll: float | None = None,
                    span: int = 84, step: int = 12) -> float:
    """Search ergonomic handle roll angle (degrees) minimizing wrist bend + reach error + jump from prev_roll."""
    ix = r.idx
    lo_b = ix[f"lowerarm_{side}"]
    hd_b = ix[f"hand_{side}"]
    best = (1e12, 0.0)
    for dr in range(-span, span + 1, step):
        w_hand = w_hand_fn(float(dr))
        wrist = wrist_fn(w_hand)
        t_dir, f_dir, hinge, _, reached = lib.two_bone(shoulder, wrist, pole, r.l_upper, r.l_fore, reach=0.992)
        reach_err = float(np.linalg.norm(reached - wrist))
        w_lo0 = lib.frame_from(f_dir, hinge, r.s_local[f"lowerarm_{side}"])
        bend = math.degrees(math.acos(float(np.clip(w_lo0[:, 1] @ w_hand[:, 1], -1.0, 1.0))))
        elbow = math.degrees(math.acos(float(np.clip(t_dir @ f_dir, -1.0, 1.0))))
        jump = 0.0 if prev_roll is None else abs(((dr - prev_roll + 180.0) % 360.0) - 180.0)
        cost = bend * bend + 120.0 * reach_err * reach_err + 4.0 * max(0.0, elbow - 132.0) ** 2 + 0.06 * dr * dr + 0.35 * jump * jump
        if cost < best[0]:
            best = (cost, float(dr))
    return best[1]


def retarget_video_pose(rig_model: lib.RigModel, pose_data: dict, jidx: dict,
                        pos_raw: np.ndarray, contact_l: np.ndarray, contact_r: np.ndarray,
                        skill: str, loop: bool):
    """Retarget 60 Hz video 3D joints onto Ashfield's 59-bone RigModel with skill-specific hurley & ball IK."""
    r = rig_model
    ix = r.idx
    F = len(pos_raw)
    fps = float(pose_data.get("fps", TARGET_FPS))

    # 1. Anatomical leg-length scaling -> Ashfield 182 cm proportions
    ash_leg = r.l_thigh + r.l_calf
    leg_l = (np.linalg.norm(pos_raw[:, jidx["knee_l"]] - pos_raw[:, jidx["hip_l"]], axis=1)
             + np.linalg.norm(pos_raw[:, jidx["ankle_l"]] - pos_raw[:, jidx["knee_l"]], axis=1))
    leg_r = (np.linalg.norm(pos_raw[:, jidx["knee_r"]] - pos_raw[:, jidx["hip_r"]], axis=1)
             + np.linalg.norm(pos_raw[:, jidx["ankle_r"]] - pos_raw[:, jidx["knee_r"]], axis=1))
    src_leg = float(np.median(np.concatenate([leg_l, leg_r])))
    leg_scale = ash_leg / max(src_leg, 10.0)
    pos = pos_raw * leg_scale

    # Proportional arm scale for faithful arm reach
    ash_arm = r.l_upper + r.l_fore
    arm_l = (np.linalg.norm(pos[:, jidx["elbow_l"]] - pos[:, jidx["shoulder_l"]], axis=1)
             + np.linalg.norm(pos[:, jidx["wrist_l"]] - pos[:, jidx["elbow_l"]], axis=1))
    arm_r = (np.linalg.norm(pos[:, jidx["elbow_r"]] - pos[:, jidx["shoulder_r"]], axis=1)
             + np.linalg.norm(pos[:, jidx["wrist_r"]] - pos[:, jidx["elbow_r"]], axis=1))
    arm_scale_l = ash_arm / max(float(np.median(arm_l)), 10.0)
    arm_scale_r = ash_arm / max(float(np.median(arm_r)), 10.0)

    # 2. In-place horizontal root centering (preserves athletic step-in / sway up to +-24 cm!)
    pel_xy = pos[:, jidx["pelvis"], :2].copy()
    if loop:
        # Remove linear treadmill travel across loop cycle
        ts = np.linspace(0.0, 1.0, F)[:, None]
        belt = pel_xy[0:1] + ts * (pel_xy[-1:] - pel_xy[0:1])
        pos[:, :, :2] -= belt[:, None, :]
        pos[:, :, 0] -= float(np.mean(pos[:, jidx["pelvis"], 0]))
    else:
        # Center around median hip XY; gently remove long-range linear drift if actor crossed whole screen
        pel_med_xy = np.median(pel_xy, axis=0)
        rel_xy = pel_xy - pel_med_xy
        max_exc = float(np.max(np.linalg.norm(rel_xy, axis=1)))
        if max_exc > 38.0:
            # Subtract heavily smoothed travel path so athletic step-in & lateral cuts remain alive in-place
            drift = _gauss_1d(pel_xy, sigma=max(6.0, 0.20 * fps))
            pos[:, :, :2] -= drift[:, None, :]
        else:
            pos[:, :, :2] -= pel_med_xy[None, None, :]

    # Analyze skill-specific biomechanics & timing from scaled video kinematics
    skill_info = analyze_video_skill(pos, jidx, fps, skill, contact_l, contact_r)

    # Precompute pelvis, chest, and hip-width offsets
    ash_hip_half = 0.5 * float(np.linalg.norm(r.head0[ix["thigh_l"]] - r.head0[ix["thigh_r"]]))
    src_hip_half = 0.5 * float(np.median(np.linalg.norm(pos[:, jidx["hip_l"]] - pos[:, jidx["hip_r"]], axis=1)))
    hip_x_corr = ash_hip_half - src_hip_half

    # Baseline Ashfield hurley carry frame in chest space (matches HurlerMotionStrike / HurlerMotionPickup)
    carry_G, carry_H, carry_F = r.hurley_carry(flex=6.0, abd=-33.0, rot=0.0, elb=-8.0, tilt=18.0, across=0.0)
    # Safe low hurley carry for high catch / hand pass (matches HurlerMotionAerial)
    safe_G, safe_H, safe_F = r.hurley_carry(flex=-4.0, abd=-34.0, rot=0.0, elb=12.0, tilt=36.0, across=12.0)

    # Precompute per-frame body orientations (pelvis, chest, head) for smooth derivative & swing-plane computation
    d_pel_all = np.zeros((F, 3, 3), dtype=float)
    d_chest_all = np.zeros((F, 3, 3), dtype=float)
    d_head_all = np.zeros((F, 3, 3), dtype=float)
    max_spine_pitch = 48.0 if skill == "jab_lift" else 36.0

    for f in range(F):
        up_torso = pos[f, jidx["chest"]] - pos[f, jidx["pelvis"]]
        if np.linalg.norm(up_torso) < 5.0:
            up_torso = np.array([0.0, 0.0, 1.0])
        pel_left = pos[f, jidx["hip_l"]] - pos[f, jidx["hip_r"]]
        d_pel = _build_frame_left_up(pel_left, 0.55 * up_torso + 0.45 * np.array([0.0, 0.0, 1.0]))
        d_pel = _clamp_up_tilt(d_pel, 26.0)

        sh_left = pos[f, jidx["shoulder_l"]] - pos[f, jidx["shoulder_r"]]
        d_ch = _build_frame_left_up(sh_left, up_torso)
        d_ch = _clamp_up_tilt(d_ch, max_spine_pitch)

        # Head frame from neck->head + nose direction, blended 40% toward level chest yaw for steady pitch vision
        up_h = pos[f, jidx["head"]] - pos[f, jidx["neck"]]
        if np.linalg.norm(up_h) < 2.0:
            up_h = d_ch @ np.array([0.0, 0.0, 1.0])
        fwd_h = pos[f, jidx["nose"]] - pos[f, jidx["head"]]
        left_h = np.cross(up_h, -fwd_h)
        if np.linalg.norm(left_h) < 1e-3:
            left_h = d_ch @ np.array([1.0, 0.0, 0.0])
        d_h_raw = _build_frame_left_up(left_h, up_h)
        fwd_ch = d_ch @ np.array([0.0, -1.0, 0.0])
        yaw_ch = math.atan2(fwd_ch[0], -fwd_ch[1])
        d_level = _rot_z(yaw_ch)
        d_h = lib.rot_slerp(d_h_raw, d_level, 0.45)

        d_pel_all[f] = d_pel
        d_chest_all[f] = d_ch
        d_head_all[f] = d_h

    # Precompute video right-wrist position in chest space for smooth carry deltas
    rw_chest = np.zeros((F, 3), dtype=float)
    lw_chest = np.zeros((F, 3), dtype=float)
    for f in range(F):
        rw_chest[f] = d_chest_all[f].T @ (pos[f, jidx["wrist_r"]] - pos[f, jidx["chest"]])
        lw_chest[f] = d_chest_all[f].T @ (pos[f, jidx["wrist_l"]] - pos[f, jidx["chest"]])
    rw_chest_mean = np.mean(rw_chest, axis=0)

    # Precompute smooth strike swing trajectory (if skill is strike / strike_left)
    strike_plan = None
    if skill in ("strike", "strike_left"):
        f_lock = skill_info["f_lock"]
        f_contact = skill_info["f_contact"]
        f_unlock = skill_info["f_unlock"]
        left_hand_dom = (skill == "strike_left")
        sgn = -1.0 if left_hand_dom else 1.0

        # Build continuous swing shaft azimuth/elevation guided by the video's real chest yaw progression
        # and two-hand vector across [f_lock..f_unlock], so the hurley sweeps cleanly across the body!
        sh_yaw = skill_info["sh_yaw_rad"]
        yaw_c = float(sh_yaw[f_contact])
        swing_g_chest = np.zeros((F, 3), dtype=float)
        swing_h_chest = np.zeros((F, 3), dtype=float)
        swing_f_chest = np.zeros((F, 3), dtype=float)
        lock_weights = np.zeros(F, dtype=float)
        ext_track = np.zeros(F, dtype=float)

        for f in range(F):
            lw = _window_weight(f, f_lock, f_unlock, ramp=5)
            lock_weights[f] = lw
            # Hurley extension smoothly slides right fist to butt (5.0 cm overhang) well before lock
            ext_w = _window_weight(f, max(0, f_lock - 3), min(F - 1, f_unlock + 3), ramp=5)
            ext_track[f] = lib.HURLEY_STRIKE_EXTENSION * ext_w

            # Phase u in [-1 (windup load), 0 (contact), +1 (follow-through)] driven by video timeline
            if f <= f_contact:
                u = -min(1.0, (f_contact - f) / float(max(1, f_contact - f_lock)))
            else:
                u = min(1.0, (f - f_contact) / float(max(1, f_unlock - f_contact)))
            # Modulate phase slightly by actual video chest yaw progress for authentic timing feel
            yaw_delta = float(np.clip((sh_yaw[f] - yaw_c) / math.radians(38.0), -1.2, 1.2))
            u_eff = float(np.clip(0.70 * u + 0.30 * sgn * yaw_delta, -1.15, 1.15))

            # Dominant fist target in Ashfield chest space: blends real video dominant wrist with reachable strike arc!
            # Real video wrist in chest space (offset to Ashfield chest origin head0[spine_03] ~ [0, 0, 128])
            ch0 = r.head0[ix["spine_03"]]
            vid_dom = ch0 + (lw_chest[f] if left_hand_dom else rw_chest[f]) * (arm_scale_l if left_hand_dom else arm_scale_r)
            vid_guide = ch0 + (rw_chest[f] if left_hand_dom else lw_chest[f]) * (arm_scale_r if left_hand_dom else arm_scale_l)

            # Canonical reachable two-hand strike arc in chest space (ensures both arms comfortably reach!)
            # Load (u=-1): beside dominant shoulder (-36*sgn, -14, 130)
            # Contact (u=0): crisp front-side hitting zone (-12*sgn, -40, 114)
            # Follow (u=+1): carried across lead shoulder (+28*sgn, -34, 130)
            arc_x = sgn * (-12.0 + 32.0 * u_eff + 6.0 * (u_eff * u_eff))
            arc_y = -40.0 + 22.0 * (u_eff * u_eff)
            arc_z = 114.0 + 16.0 * (u_eff * u_eff)
            arc_pt = np.array([arc_x, arc_y, arc_z], dtype=float)

            # Blend 45% real video wrist trajectory + 55% reachable strike arc (clamped outside torso/helmet)
            g_c = 0.45 * vid_dom + 0.55 * arc_pt
            g_c = _push_outside_torso_ellipsoid(g_c, margin_scale=1.08)

            # Shaft direction: azimuth sweeps from back-loaded (-130*sgn deg) through horizontal impact (-68*sgn deg)
            # across to follow-through (+65*sgn deg), blended with real video two-hand axis when hands are near!
            az_deg = sgn * (-68.0 + 96.0 * u_eff + 22.0 * (u_eff * u_eff) * (1.0 if u_eff > 0 else -0.4))
            el_deg = -14.0 + 62.0 * (u_eff * u_eff)
            az, el = math.radians(az_deg), math.radians(el_deg)
            h_arc = np.array([math.sin(az) * math.cos(el), -math.cos(az) * math.cos(el), math.sin(el)], dtype=float)
            f_arc = np.array([math.cos(az), math.sin(az), 0.0], dtype=float)

            hand_v = vid_guide - vid_dom
            if np.linalg.norm(hand_v) > 5.0 and np.linalg.norm(hand_v) < 42.0:
                h_vid = lib.unit(hand_v)
                # Blend only when video hand axis agrees loosely with swing hemisphere
                if float(h_vid @ h_arc) > 0.25:
                    h_arc = lib.unit(0.75 * h_arc + 0.25 * h_vid)
            h_c, f_c = lib.orthonormal(h_arc, f_arc)

            swing_g_chest[f] = g_c
            swing_h_chest[f] = h_c
            swing_f_chest[f] = f_c

        # Smooth chest-space swing targets so shaft never jitters frame-to-frame
        swing_g_chest = _gauss_1d(swing_g_chest, sigma=1.4)
        swing_h_chest = _gauss_1d(swing_h_chest, sigma=1.4)
        swing_f_chest = _gauss_1d(swing_f_chest, sigma=1.4)
        for f in range(F):
            swing_h_chest[f], swing_f_chest[f] = lib.orthonormal(swing_h_chest[f], swing_f_chest[f])

        strike_plan = {
            "g_c": swing_g_chest,
            "h_c": swing_h_chest,
            "f_c": swing_f_chest,
            "lock_w": lock_weights,
            "ext": ext_track,
            "left_dom": left_hand_dom,
        }

    # Baseline pelvis Z shift aligning source median pelvis Z near Ashfield standing height
    ash_pel_z = float(r.head0[ix["pelvis"], 2])
    src_pel_z_med = float(np.median(pos[:, jidx["pelvis"], 2]))
    base_z_shift = ash_pel_z - src_pel_z_med

    # Precompute smooth wrist roll memory across frames
    roll_mem = {"r": None, "l": None}

    def solve_frame(f: int, global_z_shift: float, foot_z_lifts: dict | None = None,
                    pel_z_extra: float = 0.0, use_roll_opt: bool = True):
        st = lib._State(r)
        st.place_local(ix["root"], np.eye(3))

        # 1. Pelvis
        d_pel = d_pel_all[f]
        pel_pos = pos[f, jidx["pelvis"]].copy()
        pel_pos[2] += global_z_shift + pel_z_extra
        pb = ix["pelvis"]
        wr, hr = st.parent_frame(pb)
        st.loc[pb] = r.Rel[pb].T @ (wr.T @ (pel_pos - hr) - r.off[pb])
        st.place(pb, d_pel @ r.R0[pb])
        st.H[pb] = pel_pos

        # 2. Spine chain (pelvis -> chest via SPINE_SHARE)
        d_ch = d_chest_all[f]
        d_s1 = lib.rot_slerp(d_pel, d_ch, 0.25)
        d_s2 = lib.rot_slerp(d_pel, d_ch, 0.60)
        st.place(ix["spine_01"], d_s1 @ r.R0[ix["spine_01"]])
        st.place(ix["spine_02"], d_s2 @ r.R0[ix["spine_02"]])
        st.place(ix["spine_03"], d_ch @ r.R0[ix["spine_03"]])

        # 3. Neck & Head
        d_h = d_head_all[f]
        d_nk = lib.rot_slerp(d_ch, d_h, 0.45)
        st.place(ix["neck"], d_nk @ r.R0[ix["neck"]])
        st.place(ix["head"], d_h @ r.R0[ix["head"]])

        # Chest world rigid transform (p3, t_chest)
        s3 = ix["spine_03"]
        p3 = st.W[s3] @ r.R0[s3].T
        t_chest = st.H[s3] - p3 @ r.head0[s3]

        # 4. Legs: Analytic two-bone IK + real knee poles + video foot orientation + stance flattening
        for side, cmask in (("l", contact_l), ("r", contact_r)):
            sgn_s = 1.0 if side == "l" else -1.0
            thigh, calf, foot, ball = (ix[f"{n}_{side}"] for n in ("thigh", "calf", "foot", "ball"))
            hip_w = st.head_of(thigh)

            ank_rel = pos[f, jidx[f"ankle_{side}"]] - pos[f, jidx["pelvis"]]
            ankle_target = pel_pos + ank_rel + (d_pel @ np.array([sgn_s * 0.65 * hip_x_corr, 0.0, 0.0]))
            if foot_z_lifts and side in foot_z_lifts:
                ankle_target[2] += foot_z_lifts[side]

            # Real video knee pole
            hp_v = pos[f, jidx[f"hip_{side}"]]
            kn_v = pos[f, jidx[f"knee_{side}"]]
            an_v = pos[f, jidx[f"ankle_{side}"]]
            leg_ax = lib.unit(an_v - hp_v)
            kn_off = kn_v - hp_v
            pole = kn_off - leg_ax * float(kn_off @ leg_ax)
            pel_fwd = d_pel @ np.array([0.0, -1.0, 0.0])
            if np.linalg.norm(pole) < 3.0 or float(pole @ pel_fwd) < -2.0:
                pole = lib.unit(0.70 * pel_fwd + 0.30 * (d_pel @ np.array([sgn_s * 0.15, -1.0, 0.0])))
            else:
                pole = lib.unit(0.75 * lib.unit(pole) + 0.25 * pel_fwd)

            t_dir, f_dir, hinge, _, _ = lib.two_bone(hip_w, ankle_target, pole, r.l_thigh, r.l_calf, reach=0.996)
            st.place(thigh, lib.frame_from(t_dir, hinge, r.s_local[f"thigh_{side}"]))
            st.place(calf, lib.frame_from(f_dir, hinge, r.s_local[f"calf_{side}"]))

            # Foot yaw & pitch from video heel->toe vector
            ft_vec = pos[f, jidx[f"toe_{side}"]] - pos[f, jidx[f"heel_{side}"]]
            if np.linalg.norm(ft_vec) < 4.0:
                ft_vec = pel_fwd
            ft_u = lib.unit(ft_vec)
            foot_yaw = math.degrees(math.atan2(ft_u[0], -ft_u[1]))
            # Keep foot yaw within +-45 deg of pelvis heading to filter monocular toe depth flips
            pel_yaw_deg = math.degrees(math.atan2(pel_fwd[0], -pel_fwd[1]))
            dyaw = ((foot_yaw - pel_yaw_deg + 180.0) % 360.0) - 180.0
            foot_yaw = pel_yaw_deg + float(np.clip(dyaw, -42.0, 42.0))

            raw_pitch = math.degrees(math.asin(float(np.clip(ft_u[2], -0.7, 0.7))))
            # Flatten stance feet cleanly so boot soles kiss the turf without toe-dipping
            if cmask[f]:
                foot_pitch = float(np.clip(raw_pitch * 0.20, -6.0, 6.0))
                toe_bend = -foot_pitch
            else:
                foot_pitch = float(np.clip(raw_pitch * 0.65, -26.0, 18.0))
                toe_bend = float(np.clip(-foot_pitch * 0.4, -12.0, 14.0))

            d_foot = lib.rz(foot_yaw) @ lib.rx(-foot_pitch)
            d_ball = lib.rz(foot_yaw) @ lib.rx(-(foot_pitch + toe_bend))
            st.place(foot, d_foot @ r.R0[foot])
            st.place(ball, d_ball @ r.R0[ball])

        # 5. Skill-specific Arms, Hurley & Left Hand IK
        cl_l, up_l, lo_l, hd_l = (ix[f"{n}_l"] for n in ("clavicle", "upperarm", "lowerarm", "hand"))
        cl_r, up_r, lo_r, hd_r = (ix[f"{n}_r"] for n in ("clavicle", "upperarm", "lowerarm", "hand"))

        # Helper to place clavicle shrugging naturally toward a world wrist target
        def place_clavicle(side: str, target_w: np.ndarray):
            s = 1.0 if side == "l" else -1.0
            cl = ix[f"clavicle_{side}"]
            up = ix[f"upperarm_{side}"]
            w_cl0 = p3 @ r.R0[cl]
            h_cl = st.H[s3] + st.W[s3] @ r.off[cl]
            s_neut = h_cl + w_cl0 @ r.off[up]
            rc = p3.T @ lib.unit(target_w - s_neut)
            up_deg = min(20.0, max(0.0, 32.0 * (rc[2] + 0.25)))
            fwd_deg = min(15.0, max(-6.0, 20.0 * (-rc[1] - 0.35) + 8.0 * max(0.0, -s * rc[0] - 0.1)))
            st.place(cl, p3 @ lib.rz(-s * fwd_deg) @ lib.ry(-s * up_deg) @ r.R0[cl])
            return st.head_of(up)

        # Video elbow poles in world space
        def video_arm_pole(side: str) -> np.ndarray:
            s = 1.0 if side == "l" else -1.0
            sh_p = pos[f, jidx[f"shoulder_{side}"]]
            el_p = pos[f, jidx[f"elbow_{side}"]]
            wr_p = pos[f, jidx[f"wrist_{side}"]]
            ax = lib.unit(wr_p - sh_p)
            ev = el_p - sh_p
            pole_v = ev - ax * float(ev @ ax)
            base_pole = p3 @ np.array([s * 0.55, 0.58, -0.60])
            if np.linalg.norm(pole_v) < 3.0:
                return lib.unit(base_pole)
            return lib.unit(0.55 * lib.unit(pole_v) + 0.45 * lib.unit(base_pole))

        # Default finger states: right firmly grips hurley, left relaxed athletic
        fing_r_curl, fing_r_style = 1.0, 0.0
        fing_l_curl, fing_l_style = 0.35, 0.0
        hurley_ext = 0.0

        # Compute base stabilized hurley carry target from video right-arm rhythm
        rw_delta = (rw_chest[f] - rw_chest_mean) * 0.45
        rw_delta[0] = float(np.clip(rw_delta[0], -8.0, 6.0))
        rw_delta[1] = float(np.clip(rw_delta[1], -18.0, 16.0))
        rw_delta[2] = float(np.clip(rw_delta[2], -10.0, 12.0))
        base_g_c = carry_G + rw_delta
        base_g_c[0] = min(base_g_c[0], -23.0)
        base_g_c[2] = max(base_g_c[2], 95.0)
        r_pump = lib.rz(float(np.clip(-rw_delta[1] * 0.35, -10.0, 10.0))) @ lib.rx(float(np.clip(-rw_delta[1] * 0.65, -14.0, 14.0)))
        base_h_c = lib.unit(r_pump @ carry_H)
        base_f_c = lib.unit(r_pump @ carry_F)

        # ---- Skill branching ----
        if skill in ("strike", "strike_left"):
            sp = strike_plan
            lw = float(sp["lock_w"][f])
            hurley_ext = float(sp["ext"][f])
            g_c = (1.0 - lw) * base_g_c + lw * sp["g_c"][f]
            h_c, f_c = lib.orthonormal((1.0 - lw) * base_h_c + lw * sp["h_c"][f],
                                       (1.0 - lw) * base_f_c + lw * sp["f_c"][f])
            g_w = p3 @ g_c + t_chest
            h_w, f_w = lib.orthonormal(p3 @ h_c, p3 @ f_c)

            # Pull g_w smoothly inside mutual two-hand reach sphere before placing arms!
            sh_r_est = place_clavicle("r", g_w)
            sh_l_est = place_clavicle("l", g_w + h_w * lib.HURLEY_LEFT_GRIP)
            max_reach_r = (r.l_upper + r.l_fore) * 0.94
            max_reach_l = (r.l_upper + r.l_fore) * 0.94
            for _ in range(5):
                vr = g_w - sh_r_est
                if np.linalg.norm(vr) > max_reach_r:
                    g_w = sh_r_est + lib.unit(vr) * max_reach_r
                if lw > 0.25:
                    l_tgt_est = g_w + h_w * lib.HURLEY_LEFT_GRIP
                    vl = l_tgt_est - sh_l_est
                    if np.linalg.norm(vl) > max_reach_l:
                        pull = vl - lib.unit(vl) * max_reach_l
                        g_w = g_w - pull * lw
            # Re-place clavicles with final reachable targets
            sh_r = place_clavicle("r", g_w)
            pole_r = video_arm_pole("r")

            # Optimize right wrist roll along shaft
            def w_hand_r_of(dr_deg: float) -> np.ndarray:
                f_r = lib.axis_angle(h_w, math.radians(dr_deg)) @ f_w
                o_mat = np.column_stack([np.cross(f_r, h_w), f_r, h_w])
                return o_mat @ r.hurley_C.T

            dr_r = _best_hand_roll(
                r, st, "r", sh_r,
                lambda wh: g_w - wh @ r.hurley_o,
                w_hand_r_of, pole_r,
                prev_roll=roll_mem["r"] if use_roll_opt else None,
                span=72 if lw > 0.5 else 48, step=12,
            ) if use_roll_opt else 0.0
            if use_roll_opt:
                roll_mem["r"] = dr_r
            f_w_opt = lib.axis_angle(h_w, math.radians(dr_r)) @ f_w
            o_t = np.column_stack([np.cross(f_w_opt, h_w), f_w_opt, h_w])
            w_hand_r = o_t @ r.hurley_C.T
            wrist_r = g_w - w_hand_r @ r.hurley_o

            tu_r, fl_r, hl_r, _, _ = lib.two_bone(sh_r, wrist_r, pole_r, r.l_upper, r.l_fore, reach=0.992)
            st.place(up_r, lib.frame_from(tu_r, hl_r, r.s_local["upperarm_r"]))
            w_lo_r0 = lib.frame_from(fl_r, hl_r, r.s_local["lowerarm_r"])
            tw_r = max(-1.1, min(1.1, lib.twist_about_y(r.Rel[hd_r].T @ w_lo_r0.T @ w_hand_r)))
            st.place(lo_r, w_lo_r0 @ lib.axis_angle([0.0, 1.0, 0.0], 0.5 * tw_r))
            st.place(hd_r, w_hand_r)

            # Recompute actual solved dominant fist & shaft from hand_r so guide hand locks with <0.5 cm precision!
            fist_r_actual = st.H[hd_r] + st.W[hd_r] @ r.hurley_o
            o_actual = st.W[hd_r] @ r.hurley_C
            shaft_actual = o_actual[:, 2]

            # Left arm: outside swing tracks real video left wrist; inside swing locks 10 cm toward bas!
            sh_l_vid_est = place_clavicle("l", fist_r_actual + shaft_actual * lib.HURLEY_LEFT_GRIP)
            wrist_l_vid = sh_l_vid_est + arm_scale_l * (pos[f, jidx["wrist_l"]] - pos[f, jidx["shoulder_l"]])
            wl_c = _push_outside_torso_ellipsoid(p3.T @ (wrist_l_vid - t_chest), margin_scale=1.0)
            wrist_l_vid = p3 @ wl_c + t_chest

            # Guide-hand exact handle grip target (from HurlerMotionLib._left_target!)
            mirror_v = np.array([-1.0, 1.0, 1.0])
            pal_l = r.palm["l"]
            basis_0l = np.column_stack([pal_l["t"], pal_l["a"], pal_l["n"]])

            def left_guide_hand(dr_l_deg: float):
                grip_roll = lib.axis_angle(shaft_actual, math.radians(dr_l_deg))
                ta = grip_roll @ o_actual @ (mirror_v * r.palm_in_hurley["a"])
                cant = lib.axis_angle(np.cross(ta, shaft_actual), math.radians(14.0))
                ta = cant @ ta
                tn = cant @ grip_roll @ o_actual @ (mirror_v * r.palm_in_hurley["n"])
                basis_t = np.column_stack([np.cross(tn, ta), ta, tn])
                rot = basis_t @ basis_0l.T
                wh_l = rot @ r.R0[hd_l]
                centre = fist_r_actual + shaft_actual * lib.HURLEY_LEFT_GRIP - tn * lib.GRIP_DEPTH
                wr_l = centre - rot @ (pal_l["c"] - r.head0[hd_l])
                return wh_l, wr_l

            pole_l = video_arm_pole("l")
            if lw > 0.05:
                dr_l = 0.0
                if use_roll_opt:
                    best_l = (1e12, 0.0)
                    for d_cand in range(-108, 109, 12):
                        wh_c, wr_c = left_guide_hand(float(d_cand))
                        tu_c, fl_c, hl_c, _, rc_c = lib.two_bone(sh_l_vid_est, wr_c, pole_l, r.l_upper, r.l_fore, reach=0.992)
                        r_err = float(np.linalg.norm(rc_c - wr_c))
                        w_lo_c = lib.frame_from(fl_c, hl_c, r.s_local["lowerarm_l"])
                        bend_c = math.degrees(math.acos(float(np.clip(w_lo_c[:, 1] @ wh_c[:, 1], -1.0, 1.0))))
                        jump_c = 0.0 if roll_mem["l"] is None else abs(((d_cand - roll_mem["l"] + 180.0) % 360.0) - 180.0)
                        sc = bend_c * bend_c + 150.0 * r_err * r_err + 0.04 * d_cand * d_cand + 0.35 * jump_c * jump_c
                        if sc < best_l[0]:
                            best_l = (sc, float(d_cand))
                    dr_l = best_l[1]
                    roll_mem["l"] = dr_l
                wh_l_lock, wr_l_lock = left_guide_hand(dr_l)
                wrist_l = (1.0 - lw) * wrist_l_vid + lw * wr_l_lock
                sh_l = place_clavicle("l", wrist_l)
                tu_l, fl_l, hl_l, _, _ = lib.two_bone(sh_l, wrist_l, pole_l, r.l_upper, r.l_fore, reach=0.994)
                st.place(up_l, lib.frame_from(tu_l, hl_l, r.s_local["upperarm_l"]))
                w_lo_l0 = lib.frame_from(fl_l, hl_l, r.s_local["lowerarm_l"])
                w_hd_l_neut = w_lo_l0 @ r.Rel[hd_l]
                w_hand_l = lib.rot_slerp(w_hd_l_neut, wh_l_lock, lw)
                tw_l = max(-1.1, min(1.1, lib.twist_about_y(r.Rel[hd_l].T @ w_lo_l0.T @ w_hand_l)))
                st.place(lo_l, w_lo_l0 @ lib.axis_angle([0.0, 1.0, 0.0], 0.5 * tw_l))
                st.place(hd_l, w_hand_l)
                fing_l_curl = 0.30 * (1.0 - lw) + 1.0 * lw
                fing_l_style = 0.0
            else:
                sh_l = place_clavicle("l", wrist_l_vid)
                tu_l, fl_l, hl_l, _, _ = lib.two_bone(sh_l, wrist_l_vid, pole_l, r.l_upper, r.l_fore, reach=0.985)
                st.place(up_l, lib.frame_from(tu_l, hl_l, r.s_local["upperarm_l"]))
                w_lo_l0 = lib.frame_from(fl_l, hl_l, r.s_local["lowerarm_l"])
                st.place(lo_l, w_lo_l0)
                st.place(hd_l, w_lo_l0 @ r.Rel[hd_l])
                fing_l_curl, fing_l_style = 0.45, 1.0

        else:
            # Non-two-hand-strike skills: right hand hurley carry/scoop/hook + left hand skill IK
            if skill in ("catch", "high_catch"):
                g_c = safe_G + rw_delta * 0.45
                g_c[0] = min(g_c[0], -24.0)
                h_c, f_c = safe_H, safe_F
                g_w = p3 @ g_c + t_chest
                h_w, f_w = lib.orthonormal(p3 @ h_c, p3 @ f_c)

            elif skill == "jab_lift":
                f_sc = skill_info["f_scoop"]
                f_ca = skill_info["f_catch"]
                w_sc = math.exp(-0.5 * ((f - f_sc) / max(3.0, 0.09 * fps)) ** 2)
                w_lift = math.exp(-0.5 * ((f - f_ca) / max(3.5, 0.11 * fps)) ** 2)
                h_scoop = lib.unit(np.array([0.08, -0.74, -0.66]))
                f_scoop = lib.unit(np.cross(np.array([1.0, 0.0, 0.0]), h_scoop))
                bas_ground = np.array([pel_pos[0] - 18.0, pel_pos[1] - 64.0, 11.0])
                g_scoop = bas_ground - h_scoop * 56.0
                g_carry_w = p3 @ base_g_c + t_chest
                h_carry_w, f_carry_w = lib.orthonormal(p3 @ base_h_c, p3 @ base_f_c)
                g_w = (1.0 - w_sc) * g_carry_w + w_sc * g_scoop
                h_w, f_w = lib.orthonormal((1.0 - w_sc) * h_carry_w + w_sc * h_scoop,
                                           (1.0 - w_sc) * f_carry_w + w_sc * f_scoop)
                # Flick bas up cleanly toward left palm at f_catch
                if w_lift > 0.05:
                    h_up = lib.unit(p3 @ np.array([0.22, -0.94, 0.24]))
                    h_w, f_w = lib.orthonormal((1.0 - 0.7 * w_lift) * h_w + 0.7 * w_lift * h_up, f_w)

            elif skill == "solo":
                # Flat upward-facing bas in front with subtle tap-bounce synchronized to stride
                tap_osc = 3.5 * math.sin(2.0 * math.pi * (f / max(12.0, 0.36 * fps)))
                g_c = np.array([-16.0, -24.0, 102.0 + tap_osc]) + rw_delta * 0.25
                h_c = lib.unit(np.array([0.34, -0.93, 0.06 + 0.04 * math.sin(2.0 * math.pi * (f / max(12.0, 0.36 * fps)))]))
                f_c = lib.unit(np.array([0.0, 0.0, -1.0]))  # flat bas face up!
                g_w = p3 @ g_c + t_chest
                h_w, f_w = lib.orthonormal(p3 @ h_c, p3 @ f_c)

            elif skill in ("tackle", "hook"):
                # Follow real video right-arm reach/thrust while keeping hurley clear of body & ground
                sh_r_tmp = place_clavicle("r", pos[f, jidx["wrist_r"]])
                vid_wr_r = sh_r_tmp + arm_scale_r * (pos[f, jidx["wrist_r"]] - pos[f, jidx["shoulder_r"]])
                wr_rc = _push_outside_torso_ellipsoid(p3.T @ (vid_wr_r - t_chest), margin_scale=1.0)
                g_w = p3 @ wr_rc + t_chest
                fore_r = lib.unit(pos[f, jidx["wrist_r"]] - pos[f, jidx["elbow_r"]])
                h_w_raw = lib.unit(0.55 * fore_r + 0.45 * (p3 @ np.array([0.12, -0.92, 0.36 if skill == "hook" else -0.10])))
                h_w, f_w = lib.orthonormal(h_w_raw, p3 @ carry_F)

            else:  # hand_pass, free_run
                g_w = p3 @ base_g_c + t_chest
                h_w, f_w = lib.orthonormal(p3 @ base_h_c, p3 @ base_f_c)

            # Ground clearance guard on hurley bas (except jab_lift where bas scoops near 9 cm)
            min_bas_z = 8.0 if skill == "jab_lift" else 30.0
            bas_w = g_w + h_w * lib.HURLEY_SWEET
            if bas_w[2] < min_bas_z:
                dz = (min_bas_z - bas_w[2]) / lib.HURLEY_SWEET
                h_w, f_w = lib.orthonormal(h_w + np.array([0.0, 0.0, dz + 0.04]), f_w)

            sh_r = place_clavicle("r", g_w)
            pole_r = video_arm_pole("r")
            o_t = np.column_stack([np.cross(f_w, h_w), f_w, h_w])
            w_hand_r = o_t @ r.hurley_C.T
            wrist_r = g_w - w_hand_r @ r.hurley_o
            tu_r, fl_r, hl_r, _, _ = lib.two_bone(sh_r, wrist_r, pole_r, r.l_upper, r.l_fore, reach=0.988)
            st.place(up_r, lib.frame_from(tu_r, hl_r, r.s_local["upperarm_r"]))
            w_lo_r0 = lib.frame_from(fl_r, hl_r, r.s_local["lowerarm_r"])
            tw_r = max(-1.1, min(1.1, lib.twist_about_y(r.Rel[hd_r].T @ w_lo_r0.T @ w_hand_r)))
            st.place(lo_r, w_lo_r0 @ lib.axis_angle([0.0, 1.0, 0.0], 0.5 * tw_r))
            st.place(hd_r, w_hand_r)

            # Left arm driven from real video left wrist + skill-specific palm orientation & fingers
            sh_l_est = place_clavicle("l", pos[f, jidx["wrist_l"]])
            wrist_l = sh_l_est + arm_scale_l * (pos[f, jidx["wrist_l"]] - pos[f, jidx["shoulder_l"]])
            wl_c = _push_outside_torso_ellipsoid(p3.T @ (wrist_l - t_chest), margin_scale=1.0)
            wrist_l = p3 @ wl_c + t_chest
            sh_l = place_clavicle("l", wrist_l)
            pole_l = video_arm_pole("l")
            tu_l, fl_l, hl_l, _, _ = lib.two_bone(sh_l, wrist_l, pole_l, r.l_upper, r.l_fore, reach=0.988)
            st.place(up_l, lib.frame_from(tu_l, hl_l, r.s_local["upperarm_l"]))
            w_lo_l0 = lib.frame_from(fl_l, hl_l, r.s_local["lowerarm_l"])
            w_hand_l = w_lo_l0 @ r.Rel[hd_l]

            if skill == "hand_pass":
                f_st = skill_info["f_strike"]
                w_hp = math.exp(-0.5 * ((f - f_st) / max(3.0, 0.08 * fps)) ** 2)
                # Open palm facing forward/along left-hand velocity through hand-pass strike!
                v_lh = pos[min(F - 1, f + 1), jidx["wrist_l"]] - pos[max(0, f - 1), jidx["wrist_l"]]
                palm_n = lib.unit(v_lh) if np.linalg.norm(v_lh) > 0.5 else (p3 @ np.array([0.0, -1.0, 0.1]))
                palm_a, palm_n = lib.orthonormal(fl_l, palm_n)
                pal = r.palm["l"]
                rot_l = np.column_stack([np.cross(palm_n, palm_a), palm_a, palm_n]) @ np.column_stack([pal["t"], pal["a"], pal["n"]]).T
                w_hand_l = lib.rot_slerp(w_hand_l, rot_l @ r.R0[hd_l], 0.75 * w_hp)
                fing_l_style = 2.0 * w_hp + 0.5 * (1.0 - w_hp)
                fing_l_curl = 0.08 * w_hp + 0.35 * (1.0 - w_hp)
            elif skill in ("catch", "high_catch"):
                f_ap = skill_info["f_apex"]
                w_open = math.exp(-0.5 * ((f - f_ap) / max(3.5, 0.10 * fps)) ** 2)
                fing_l_style = 2.0 if f <= f_ap + 2 else 1.0
                fing_l_curl = 0.08 * w_open + (0.72 if f > f_ap + 2 else 0.20) * (1.0 - w_open)
            elif skill == "jab_lift":
                f_ca = skill_info["f_catch"]
                fing_l_style = 1.0
                fing_l_curl = 0.72 if f >= f_ca else 0.18
            elif skill == "solo":
                fing_l_style, fing_l_curl = 1.0, 0.50

            tw_l = max(-1.1, min(1.1, lib.twist_about_y(r.Rel[hd_l].T @ w_lo_l0.T @ w_hand_l)))
            st.place(lo_l, w_lo_l0 @ lib.axis_angle([0.0, 1.0, 0.0], 0.5 * tw_l))
            st.place(hd_l, w_hand_l)

        # 6. Fingers
        for side, curl_v, style_v in (("l", fing_l_curl, fing_l_style), ("r", fing_r_curl, fing_r_style)):
            for finger in lib.FINGER_NAMES:
                for link in (1, 2, 3):
                    fname = f"{finger}_{link:02}_{side}"
                    fb = ix[fname]
                    grip = lib.FINGER_GRIP[finger][link - 1]
                    cup = lib.FINGER_CUP[finger][link - 1]
                    rel = lib.FINGER_RELAX[finger][link - 1]
                    opn = lib.FINGER_OPEN[finger][link - 1]
                    full = grip * (1.0 - min(style_v, 1.0)) + cup * min(style_v, 1.0)
                    if style_v > 1.0:
                        full = cup * (2.0 - style_v) + opn * (style_v - 1.0)
                    ang = rel + curl_v * (full - rel)
                    st.place_local(fb, lib.axis_angle(r.finger_axes[fname], math.radians(ang)))

        # 7. Hurley butt-extension offset & remaining helper bones
        st.loc[ix["hurley_grip_r"], 1] = hurley_ext
        st.finish()

        # Re-project all local rotations onto exact SO(3)
        st_clean = lib._State(r)
        st_clean.loc = st.loc.copy()
        for b in range(r.n):
            st_clean.place_local(b, _project_so3(st.Q[b]))

        sol = lib.Solution()
        sol.Q, sol.W, sol.H, sol.loc, sol.err, sol.targets = st_clean.Q, st_clean.W, st_clean.H, st_clean.loc, {}, {}
        return sol

    # Pass 1: Measure baseline boot-sole floor offset
    raw_sols = [solve_frame(f, base_z_shift, use_roll_opt=False) for f in range(F)]
    frame_min_z = [
        min(
            min(p[2] for p in mc.sole_points(r, so, "l").values()),
            min(p[2] for p in mc.sole_points(r, so, "r").values()),
        )
        for so in raw_sols
    ]
    floor_ref = float(np.percentile(frame_min_z, 8))
    global_z_shift = base_z_shift - floor_ref + 0.18

    # Pass 2: Full solve with continuous roll optimization + strict zero-floor-penetration guard!
    roll_mem["r"] = None
    roll_mem["l"] = None
    sols = []
    for f in range(F):
        sol = solve_frame(f, global_z_shift, use_roll_opt=True)
        lifts = {}
        for side in ("l", "r"):
            low = min(p[2] for p in mc.sole_points(r, sol, side).values())
            if low < 0.04:
                lifts[side] = 0.08 - low
        if lifts:
            sol = solve_frame(f, global_z_shift, foot_z_lifts=lifts, use_roll_opt=False)
            for _ in range(3):
                changed = False
                for side in ("l", "r"):
                    low = min(p[2] for p in mc.sole_points(r, sol, side).values())
                    if low < 0.02:
                        lifts[side] = lifts.get(side, 0.0) + (0.06 - low)
                        changed = True
                if not changed:
                    break
                sol = solve_frame(f, global_z_shift, foot_z_lifts=lifts, use_roll_opt=False)

        # Final safety pelvis Z nudge if an extreme reach still dipped a sole below 0.0
        worst_f = min(
            min(p[2] for p in mc.sole_points(r, sol, "l").values()),
            min(p[2] for p in mc.sole_points(r, sol, "r").values()),
        )
        if worst_f < 0.0:
            sol = solve_frame(f, global_z_shift, foot_z_lifts=lifts, pel_z_extra=(-worst_f + 0.08), use_roll_opt=False)
        sols.append(sol)

    # Pass 3: Optional cyclic loop closure
    if loop and F >= 4:
        pel_gap = sols[-1].loc[ix["pelvis"]] - sols[0].loc[ix["pelvis"]]
        Q_start = sols[0].Q
        Q_end = sols[-1].Q
        bone_gaps = [lib.rot_axis_angle(Q_end[b].T @ Q_start[b]) for b in range(r.n)]
        closed = []
        for f in range(F):
            u = f / float(F - 1)
            st = lib._State(r)
            if f == F - 1:
                st.loc = sols[0].loc.copy()
                for b in range(r.n):
                    st.place_local(b, _project_so3(Q_start[b]))
            else:
                st.loc = sols[f].loc.copy()
                st.loc[ix["pelvis"]] -= pel_gap * u
                for b in range(r.n):
                    ax, ang = bone_gaps[b]
                    st.place_local(b, _project_so3(sols[f].Q[b] @ lib.axis_angle(ax, ang * u)))
            so_c = lib.Solution()
            so_c.Q, so_c.W, so_c.H, so_c.loc, so_c.err, so_c.targets = st.Q, st.W, st.H, st.loc, {}, {}
            closed.append(so_c)
        # Constant global pelvis lift if closure dipped any sole below 0
        worst_z = min(
            min(
                min(p[2] for p in mc.sole_points(r, s, "l").values()),
                min(p[2] for p in mc.sole_points(r, s, "r").values()),
            )
            for s in closed
        )
        if worst_z < 0.0:
            pel_idx = ix["pelvis"]
            pel_loc_dz = r.R0[pel_idx].T @ np.array([0.0, 0.0, -worst_z + 0.06])
            rebuilt = []
            for s in closed:
                st = lib._State(r)
                st.loc = s.loc.copy()
                st.loc[pel_idx] += pel_loc_dz
                for b in range(r.n):
                    st.place_local(b, _project_so3(s.Q[b]))
                so_r = lib.Solution()
                so_r.Q, so_r.W, so_r.H, so_r.loc, so_r.err, so_r.targets = st.Q, st.W, st.H, st.loc, {}, {}
                rebuilt.append(so_r)
            closed = rebuilt
        sols = closed

    return sols, skill_info, leg_scale


# --------------------------------------------------------------------------------------------------- QA metrics
def compute_qa_metrics(r: lib.RigModel, res: mc.Result, skill_info: dict, loop: bool) -> dict:
    ix = r.idx
    sols = res.sols
    F = len(sols)
    m = {}

    sole_min = 1e9
    for side in ("l", "r"):
        for so in sols:
            for pt in mc.sole_points(r, so, side).values():
                sole_min = min(sole_min, float(pt[2]))
    m["sole_min_z_cm"] = round(sole_min, 3)

    knee = [mc.joint_flex(r, so, f"thigh_{s}", f"calf_{s}") for s in ("l", "r") for so in sols]
    elbow = [mc.joint_flex(r, so, f"upperarm_{s}", f"lowerarm_{s}") for s in ("l", "r") for so in sols]
    m["knee_flex_deg"] = [round(min(knee), 1), round(max(knee), 1)]
    m["elbow_flex_deg"] = [round(min(elbow), 1), round(max(elbow), 1)]
    m["wrist_bend_r_max_deg"] = round(max(mc.wrist_bend(r, so, "r") for so in sols), 1)
    m["wrist_bend_l_max_deg"] = round(max(mc.wrist_bend(r, so, "l") for so in sols), 1)

    pel = np.array([so.H[ix["pelvis"]] for so in sols])
    m["pelvis_z_range_cm"] = [round(float(pel[:, 2].min()), 1), round(float(pel[:, 2].max()), 1)]

    bas = np.array([so.H[ix["hurley_bas_r"]] for so in sols])
    grip = np.array([so.H[ix["hurley_grip_r"]] for so in sols])
    palm_l = np.array([so.H[ix["ball_carry_l"]] for so in sols])
    axis = (bas - grip) / lib.HURLEY_SWEET
    fist = np.array([so.H[ix["hand_r"]] + so.W[ix["hand_r"]] @ r.hurley_o for so in sols])
    butt = grip + axis * lib.HURLEY_BUTT
    overhang = np.einsum("ij,ij->i", fist - butt, axis)

    m["bas_min_z_cm"] = round(float(bas[:, 2].min()), 1)
    m["bas_max_z_cm"] = round(float(bas[:, 2].max()), 1)
    bas_spd = np.linalg.norm(np.diff(bas, axis=0), axis=1) * TARGET_FPS
    m["bas_peak_speed_cm_s"] = round(float(bas_spd.max()), 1) if len(bas_spd) else 0.0

    if skill_info["skill"] in ("strike", "strike_left"):
        f0 = skill_info["f_lock"]
        f1 = skill_info["f_unlock"]
        guide_target = fist + axis * lib.HURLEY_LEFT_GRIP
        grip_gaps = np.linalg.norm(palm_l[f0:f1 + 1] - guide_target[f0:f1 + 1], axis=1)
        # Also compute exact left-palm grip axis point error (removing BALL_OFFSET - GRIP_DEPTH palm normal offset)
        pal_l_local_c = r.R0[ix["hand_l"]].T @ (r.palm["l"]["c"] - r.head0[ix["hand_l"]])
        pal_l_local_n = r.R0[ix["hand_l"]].T @ r.palm["l"]["n"]
        grip_l_actual = np.array([
            so.H[ix["hand_l"]] + so.W[ix["hand_l"]] @ (pal_l_local_c + pal_l_local_n * lib.GRIP_DEPTH)
            for so in sols
        ])
        handle_errs = np.linalg.norm(grip_l_actual[f0:f1 + 1] - guide_target[f0:f1 + 1], axis=1)
        m["butt_to_right_fist_cm"] = [
            round(float(overhang[f0:f1 + 1].min()), 2),
            round(float(overhang[f0:f1 + 1].max()), 2),
        ]
        m["locked_grip_handle_err_cm"] = round(float(handle_errs.max()), 2)
        m["locked_grip_gap_cm"] = round(float(grip_gaps.max()), 2)
        m["locked_grip_mean_gap_cm"] = round(float(grip_gaps.mean()), 2)
        m["swing_window_frames"] = [int(f0), int(skill_info["f_contact"]), int(f1)]
    else:
        m["butt_to_right_fist_cm"] = [round(float(overhang.min()), 2), round(float(overhang.max()), 2)]

    if loop:
        pos_err = float(np.max(np.linalg.norm(sols[0].H - sols[-1].H, axis=1)))
        ang_err = max(
            math.degrees(2.0 * math.acos(min(1.0, abs(float(res.quats[0][b] @ res.quats[-1][b])))))
            for b in range(r.n)
        )
        m["loop_pos_cm"] = round(pos_err, 4)
        m["loop_deg"] = round(ang_err, 4)

    return m


# --------------------------------------------------------------------------------------------------- QA frame renders
def render_retarget_keyframes(rig, action, frame_indices: list[int], out_dir: Path, tile_w: int = 320, tile_h: int = 320):
    from mathutils import Vector

    out_dir.mkdir(parents=True, exist_ok=True)
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_WORKBENCH"
    scene.render.image_settings.file_format = "PNG"
    scene.display.shading.light = "STUDIO"
    scene.display.shading.color_type = "MATERIAL"
    scene.display.shading.show_shadows = True
    scene.display.shading.background_type = "WORLD"
    scene.render.resolution_x = tile_w
    scene.render.resolution_y = tile_h
    scene.render.resolution_percentage = 100
    scene.render.film_transparent = False
    scene.view_settings.view_transform = "Standard"
    scene.view_settings.look = "None"

    world = scene.world or bpy.data.worlds.new("_VideoQA_World")
    scene.world = world
    world.use_nodes = False
    world.color = (0.36, 0.42, 0.48)

    bpy.ops.mesh.primitive_plane_add(size=550.0, location=(0.0, 0.0, -0.15))
    ground = bpy.context.active_object
    gmat = bpy.data.materials.new("_VideoQA_Turf")
    gmat.diffuse_color = (0.16, 0.32, 0.14, 1.0)
    ground.data.materials.append(gmat)

    cam_data = bpy.data.cameras.new("_VideoQA_Cam")
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = 245.0
    cam_data.clip_start, cam_data.clip_end = 5.0, 40000.0
    cam = bpy.data.objects.new("_VideoQA_Cam", cam_data)
    bpy.context.collection.objects.link(cam)
    scene.camera = cam

    cloc = Vector((-250.0, -255.0, 128.0))
    target = Vector((0.0, -5.0, 96.0))
    cam.location = cloc
    cam.rotation_euler = (target - cloc).to_track_quat("-Z", "Y").to_euler()

    mc.assign(rig, action)
    saved = []
    for k_i, sf in enumerate(frame_indices):
        scene.frame_set(int(sf))
        bpy.context.view_layer.update()
        out_p = out_dir / f"frame_{k_i:02d}.png"
        scene.render.filepath = str(out_p)
        bpy.ops.render.render(write_still=True)
        saved.append(str(out_p))

    bpy.data.objects.remove(cam, do_unlink=True)
    bpy.data.objects.remove(ground, do_unlink=True)
    return saved


# --------------------------------------------------------------------------------------------------- main
def parse_args():
    p = argparse.ArgumentParser(description="Retarget pose3d.json onto Ashfield 59-bone hurler rig.")
    p.add_argument("--pose", required=True, type=Path, help="Input pose3d.json from ExtractVideoPose3D.py.")
    p.add_argument("--name", required=True, help="Clip name without 'A_' prefix (e.g. VideoTest_Strike).")
    p.add_argument("--skill", choices=SKILLS, default="free_run", help="Hurling skill IK refinement preset.")
    p.add_argument("--out", required=True, type=Path, help="Output directory for FBX, manifest, and reference JSON.")
    p.add_argument("--loop", action="store_true", help="Enable cyclic loop closure (for running/solo loops).")
    p.add_argument("--render-qa-frames", action="store_true",
                   help="Render matching Blender Workbench frames into <out>/qa_retarget_frames/.")
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    args = p.parse_args(argv)
    args.pose = args.pose.resolve()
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
    pose_data, jidx, pos_raw, vis_raw, contact_l, contact_r, root_vel = load_pose3d(args.pose)

    sols, skill_info, leg_scale = retarget_video_pose(
        rig_model, pose_data, jidx, pos_raw, contact_l, contact_r, args.skill, args.loop
    )

    n = len(sols) - 1
    clip_name = args.name[2:] if args.name.startswith("A_") else args.name
    asset_name = f"A_{clip_name}"
    speed_cm_s = float(pose_data.get("diagnostics", {}).get("mean_speed_cm_s", 0.0))

    dummy_clip = mc.Clip(
        name=asset_name,
        n=n,
        family=f"video_{args.skill}",
        loop=bool(args.loop),
        speed=speed_cm_s,
        carry=args.skill in ("hand_pass", "catch", "high_catch", "jab_lift", "solo", "strike", "strike_left"),
        notes=f"Video-extracted ({args.skill}) from {pose_data.get('source', {}).get('path', '')}",
    )
    res = mc.Result(dummy_clip, sols, [{} for _ in sols])
    qa = compute_qa_metrics(rig_model, res, skill_info, args.loop)

    action = mc.write_action(rig_model, rig, res, fake_user=True)
    mc.assign(rig, action)
    b_pos_err, b_ang_err = mc.verify_against_blender(rig_model, rig, res, frames=(0, n // 2, n))
    qa["blender_verify_pos_cm"] = round(b_pos_err, 4)
    qa["blender_verify_ang_deg"] = round(b_ang_err, 4)
    if b_pos_err > 0.05 or b_ang_err > 0.25:
        raise RuntimeError(f"{asset_name}: Blender pose verification mismatch ({b_pos_err:.4f} cm, {b_ang_err:.3f} deg)")

    args.out.mkdir(parents=True, exist_ok=True)
    fbx_path = args.out / f"{asset_name}.fbx"
    common.export_animation(fbx_path, rig, action, frame_range=(0, n))

    # Build UE bone parity reference checkpoints
    check_frames = sorted({
        0, n // 6, n // 3, n // 2, (2 * n) // 3, (5 * n) // 6, n,
        *[int(round(t * TARGET_FPS)) for t in skill_info.get("events", {}).values()],
    })
    check_frames = [max(0, min(n, f)) for f in check_frames]
    check_frames = sorted(set(check_frames))

    ref_frames = {}
    for sf in check_frames:
        so = sols[sf]
        ref_frames[str(sf)] = {
            bname: [round(float(v), 4) for v in common.ue_position(so.H[rig_model.idx[bname]])]
            for bname in REFERENCE_BONES
        }

    entry = {
        "name": clip_name,
        "asset_name": asset_name,
        "skill": args.skill,
        "file": fbx_path.name,
        "frames": n + 1,
        "duration": round(n / TARGET_FPS, 6),
        "fps": int(TARGET_FPS),
        "loop": bool(args.loop),
        "speed_cm_s": round(speed_cm_s, 1),
        "leg_scale_factor": round(float(leg_scale), 4),
        "events": skill_info.get("events", {}),
        "source": pose_data.get("source", {}),
        "pose_diagnostics": pose_data.get("diagnostics", {}),
        "qa": qa,
    }

    video_manifest = {
        "schema_version": 1,
        "fps": int(TARGET_FPS),
        "skeleton": "SK_AshfieldHurler_Skeleton",
        "bone_count": len(rig_model.names),
        "units": "centimetres",
        "axes": "Blender: -Y forward, +X left, +Z up (UE mesh space: +Y forward, +X left, +Z up)",
        "clips": [entry],
    }
    video_ref = {asset_name: ref_frames}

    # Write video_manifest.json + video_reference.json
    (args.out / "video_manifest.json").write_text(json.dumps(video_manifest, indent=2), encoding="utf-8")
    (args.out / "video_reference.json").write_text(json.dumps(video_ref, indent=1), encoding="utf-8")

    # Also write manifest.json + motion_reference.json directly consumable by Tools/ImportHurlerMotion.py
    (args.out / "manifest.json").write_text(json.dumps(video_manifest, indent=2), encoding="utf-8")
    (args.out / "motion_reference.json").write_text(json.dumps({clip_name: ref_frames}, indent=1), encoding="utf-8")

    if args.render_qa_frames:
        ov_kf = (pose_data.get("overlay") or {}).get("keyframes") or []
        if ov_kf:
            kf_indices = [max(0, min(n, int(k["out_frame"]))) for k in ov_kf]
        else:
            kf_indices = [int(round(x)) for x in np.linspace(0, n, 6)]
        render_retarget_keyframes(rig, action, kf_indices, args.out / "qa_retarget_frames")

    extra_grip = ""
    if "locked_grip_gap_cm" in qa:
        extra_grip = f" butt={qa['butt_to_right_fist_cm']}cm grip_gap={qa['locked_grip_gap_cm']:.2f}cm"
    print(
        f"[RetargetVideoPoseToHurler] {asset_name} ({args.skill}) {n+1}f ({n/TARGET_FPS:.3f}s) "
        f"sole_min={qa['sole_min_z_cm']:.2f}cm bas_min={qa['bas_min_z_cm']:.1f}cm "
        f"wristR={qa['wrist_bend_r_max_deg']:.1f}deg{extra_grip} "
        f"blender_err={qa['blender_verify_pos_cm']:.4f}cm -> {fbx_path}"
    )


if __name__ == "__main__":
    main()
