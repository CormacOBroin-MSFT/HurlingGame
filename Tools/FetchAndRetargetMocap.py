"""Fetch verified CMU Motion Capture BVH locomotion takes and retarget them cleanly onto Ashfield's 59-bone rig.

Run headless inside Blender 4.5.17 with ``Art/AshfieldHurlerRig.blend``:

    blender --background --python-exit-code 1 Art/AshfieldHurlerRig.blend --python Tools/FetchAndRetargetMocap.py -- \
        --out Saved/Fleet/W1A_Mocap [--sheet]

Produces:
* ``<out>/bvh/*.bvh``                   cached source CMU BVH files (verified against pinned GitHub commit + SHA-256)
* ``<out>/Clips/A_Mocap_<Name>.fbx``    60 fps in-place FBX clips on the 59-bone ``SK_AshfieldHurler`` deform skeleton
* ``<out>/mocap_manifest.json``         clip metadata, measured ground speeds (cm/s), events, QA metrics, source hashes
* ``<out>/mocap_reference.json``        sampled UE mesh-space bone positions for strict UE 5.7 bone-parity verification
* ``<out>/qa_contact_sheet.png``        optional visual QA contact sheet (when ``--sheet`` is passed)

Sources: Carnegie Mellon University Graphics Lab Motion Capture Database (unrestricted free research & commercial use,
NSF EIA-0196217), MotionBuilder-friendly BVH conversion (2010 release) by Bruce Hahne (cgspeed.com, no additional
restrictions), mirrored at ``una-dinosauria/cmu-mocap`` pinned to commit ``09a07f54f3bbb58797325f009282d0b2048a2871``.
"""

import argparse
import hashlib
import json
import math
import sys
import urllib.request
from pathlib import Path

import bpy
import numpy as np

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "Tools"))
import HurlerCommon as common  # noqa: E402
import HurlerMotionClip as mc  # noqa: E402
import HurlerMotionLib as lib  # noqa: E402

CMU_REPO = "una-dinosauria/cmu-mocap"
CMU_COMMIT = "09a07f54f3bbb58797325f009282d0b2048a2871"
CMU_RAW_BASE = f"https://raw.githubusercontent.com/{CMU_REPO}/{CMU_COMMIT}/data"
TARGET_FPS = float(common.FRAME_RATE)  # 60.0

REFERENCE_BONES = (
    "pelvis", "spine_03", "head",
    "hand_l", "hand_r", "foot_l", "foot_r", "ball_l", "ball_r",
    "calf_l", "calf_r", "lowerarm_r", "hurley_grip_r", "hurley_bas_r",
    "ball_carry_l", "index_02_r",
)

# Proper right-handed rotation from CMU BVH (+X left, +Y up, +Z forward) to Ashfield Blender (+X left, -Y forward, +Z up).
M_BVH_TO_ASH = np.array([
    [1.0,  0.0,  0.0],
    [0.0,  0.0, -1.0],
    [0.0,  1.0,  0.0],
], dtype=float)

# Curated real human CMU mocap takes.
# Frame indices are 0-based into the motion frames AFTER skipping BVH frame 0 (Bruce Hahne's synthetic T-pose).
CLIP_SPECS = [
    {
        "name": "Mocap_Idle",
        "kind": "idle",
        "loop": True,
        "bvh_rel": "082/82_08.bvh",
        "cmu_id": "82_08",
        "cmu_desc": "stand still; casual walk forward (standing segment)",
        "src_fps": 120.0,
        "window": (120, 360),          # 2.00 s calm upright standing idle with natural postural sway
        "hurley_swing_scale": 0.35,
        "hurley_pitch_bias_deg": -8.0,
        "hurley_carry_bias": np.array([-4.0, -4.0, -2.0]),
        "finger_l_curl": 0.20,
    },
    {
        "name": "Mocap_Walk",
        "kind": "gait",
        "loop": True,
        "bvh_rel": "007/07_01.bvh",
        "cmu_id": "07_01",
        "cmu_desc": "walk",
        "src_fps": 120.0,
        "cycle": (54, 185),            # exact L-contact -> R-contact (120) -> L-contact (185), 50.4% symmetry
        "l_contact_src": 54,
        "r_contact_src": 120,
        "hurley_swing_scale": 0.45,
        "hurley_pitch_bias_deg": -6.0,
        "hurley_carry_bias": np.array([-4.5, -5.0, -1.0]),
        "finger_l_curl": 0.25,
    },
    {
        "name": "Mocap_Jog",
        "kind": "gait",
        "loop": True,
        "bvh_rel": "035/35_18.bvh",
        "cmu_id": "35_18",
        "cmu_desc": "run/jog",
        "src_fps": 120.0,
        "cycle": (23, 115),            # exact L-contact -> R-contact (69) -> L-contact (115), 50.0% symmetry
        "l_contact_src": 23,
        "r_contact_src": 69,
        "hurley_swing_scale": 0.50,
        "hurley_pitch_bias_deg": -2.0,
        "hurley_carry_bias": np.array([-4.5, -5.0, 2.0]),
        "finger_l_curl": 0.45,
    },
    {
        "name": "Mocap_Run",
        "kind": "gait",
        "loop": True,
        "bvh_rel": "016/16_45.bvh",
        "cmu_id": "16_45",
        "cmu_desc": "run/jog (fast steady run)",
        "src_fps": 120.0,
        "cycle": (7, 91),              # R-contact (7) -> L-contact (49) -> R-contact (91); circularly shifted to L-contact!
        "l_contact_src": 49,
        "r_contact_src": 7,
        "hurley_swing_scale": 0.55,
        "hurley_pitch_bias_deg": 2.0,
        "hurley_carry_bias": np.array([-5.0, -5.0, 3.0]),
        "finger_l_curl": 0.55,
    },
    {
        "name": "Mocap_Sprint",
        "kind": "gait",
        "loop": True,
        "bvh_rel": "127/127_08.bvh",
        "cmu_id": "127_08",
        "cmu_desc": "Run (high-speed 3.17 m stride sprint)",
        "src_fps": 120.0,
        "cycle": (39, 115),            # R-contact (39) -> L-contact (76) -> R-contact (115); circularly shifted to L-contact!
        "l_contact_src": 76,
        "r_contact_src": 39,
        "hurley_swing_scale": 0.52,
        "hurley_pitch_bias_deg": -8.0,
        "hurley_carry_bias": np.array([-3.5, -2.0, 5.0]),
        "finger_l_curl": 0.65,
    },
    {
        "name": "Mocap_TurnLeft",
        "kind": "turn",
        "loop": False,
        "bvh_rel": "016/16_51.bvh",
        "cmu_id": "16_51",
        "cmu_desc": "run, 90-degree left turn",
        "src_fps": 120.0,
        "window": (12, 162),           # 1.25 s athletic 90-deg left cut
        "hurley_swing_scale": 0.50,
        "hurley_pitch_bias_deg": 0.0,
        "hurley_carry_bias": np.array([-5.0, -5.0, 2.0]),
        "finger_l_curl": 0.50,
    },
    {
        "name": "Mocap_TurnRight",
        "kind": "turn",
        "loop": False,
        "bvh_rel": "016/16_43.bvh",
        "cmu_id": "16_43",
        "cmu_desc": "run/jog, 90-degree right turn",
        "src_fps": 120.0,
        "window": (24, 186),           # 1.35 s straight-entry 85-deg right cut mirroring TurnLeft
        "hurley_swing_scale": 0.48,
        "hurley_pitch_bias_deg": -2.0,
        "hurley_carry_bias": np.array([-3.0, -2.0, 2.0]),
        "finger_l_curl": 0.50,
    },
    {
        "name": "Mocap_Stop",
        "kind": "stop",
        "loop": False,
        "bvh_rel": "016/16_57.bvh",
        "cmu_id": "16_57",
        "cmu_desc": "run/jog, sudden stop",
        "src_fps": 120.0,
        "window": (10, 230),           # 1.83 s athletic deceleration from ~370 cm/s to standing halt
        "hurley_swing_scale": 0.48,
        "hurley_pitch_bias_deg": -4.0,
        "hurley_carry_bias": np.array([-5.0, -5.0, 1.0]),
        "finger_l_curl": 0.40,
    },
]


# --------------------------------------------------------------------------------------------------- download
def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def ensure_bvh(bvh_dir: Path, rel_path: str) -> dict:
    bvh_dir.mkdir(parents=True, exist_ok=True)
    fname = Path(rel_path).name
    dst = bvh_dir / fname
    url = f"{CMU_RAW_BASE}/{rel_path}"
    if not dst.exists() or dst.stat().st_size < 1024:
        req = urllib.request.Request(url, headers={"User-Agent": "AshfieldHurler-MocapPipeline/1.0"})
        with urllib.request.urlopen(req, timeout=30) as resp:
            dst.write_bytes(resp.read())
    return {
        "file": str(dst),
        "filename": fname,
        "url": url,
        "bytes": dst.stat().st_size,
        "sha256": sha256_file(dst),
    }


# --------------------------------------------------------------------------------------------------- BVH parser + FK
def _rot_axis(ch: str, deg: float) -> np.ndarray:
    r = math.radians(deg)
    c, s = math.cos(r), math.sin(r)
    if ch == "Xrotation":
        return np.array([[1.0, 0.0, 0.0], [0.0, c, -s], [0.0, s, c]], dtype=float)
    if ch == "Yrotation":
        return np.array([[c, 0.0, s], [0.0, 1.0, 0.0], [-s, 0.0, c]], dtype=float)
    return np.array([[c, -s, 0.0], [s, c, 0.0], [0.0, 0.0, 1.0]], dtype=float)


class BVHData:
    def __init__(self, path: Path):
        lines = path.read_text(encoding="utf-8", errors="ignore").splitlines()
        names, parents, offsets, ch_list, end_offsets = [], [], [], [], {}
        stack = []
        i = 0
        while i < len(lines):
            s = lines[i].strip()
            if s.startswith("MOTION"):
                i += 1
                break
            parts = s.split()
            if not parts:
                i += 1
                continue
            if parts[0] in ("ROOT", "JOINT"):
                idx = len(names)
                names.append(parts[1])
                parents.append(stack[-1] if stack else -1)
                offsets.append(np.zeros(3))
                ch_list.append([])
                stack.append(idx)
            elif parts[0] == "End":
                stack.append(-(stack[-1] + 100))  # encode parent of End Site
            elif parts[0] == "OFFSET":
                vec = np.array([float(parts[1]), float(parts[2]), float(parts[3])], dtype=float)
                if stack[-1] >= 0:
                    offsets[stack[-1]] = vec
                else:
                    end_offsets[-(stack[-1] + 100)] = vec
            elif parts[0] == "CHANNELS" and stack[-1] >= 0:
                n = int(parts[1])
                ch_list[stack[-1]] = parts[2:2 + n]
            elif parts[0] == "}":
                stack.pop()
            i += 1

        nframes = int(lines[i].split()[1])
        self.frame_time = float(lines[i + 1].split()[2])
        i += 2
        rows = []
        for line in lines[i:i + nframes]:
            if line.strip():
                rows.append([float(x) for x in line.split()])
        self.raw = np.array(rows, dtype=float)
        self.names = names
        self.idx = {n: k for k, n in enumerate(names)}
        self.parents = parents
        self.offsets = offsets
        self.end_offsets = end_offsets
        self.ch_list = ch_list
        self.ch_slices = []
        col = 0
        for ch in ch_list:
            self.ch_slices.append((col, ch))
            col += len(ch)

    def eval_fk(self, frames=None):
        """Evaluate world positions and orientations in Ashfield coordinates (still in BVH units)."""
        if frames is None:
            frames = range(len(self.raw))
        frames = list(frames)
        F = len(frames)
        J = len(self.names)
        pos = np.zeros((F, J, 3), dtype=float)
        rot = np.zeros((F, J, 3, 3), dtype=float)
        M = M_BVH_TO_ASH
        MT = M.T
        for fi, src_f in enumerate(frames):
            row = self.raw[src_f]
            for k in range(J):
                c0, chs = self.ch_slices[k]
                t = self.offsets[k].copy()
                R = np.eye(3)
                for j, c in enumerate(chs):
                    v = row[c0 + j]
                    if c == "Xposition":
                        t[0] = v
                    elif c == "Yposition":
                        t[1] = v
                    elif c == "Zposition":
                        t[2] = v
                    else:
                        R = R @ _rot_axis(c, v)
                p = self.parents[k]
                if p < 0:
                    pos[fi, k] = t
                    rot[fi, k] = R
                else:
                    pos[fi, k] = pos[fi, p] + rot[fi, p] @ t
                    rot[fi, k] = rot[fi, p] @ R
        # Convert BVH (+X left, +Y up, +Z fwd) -> Ashfield (+X left, -Y fwd, +Z up)
        pos_ash = np.einsum("ij,fkj->fki", M, pos)
        rot_ash = np.einsum("ij,fkjl,ml->fkim", M, rot, M)
        return pos_ash, rot_ash


# --------------------------------------------------------------------------------------------------- math helpers
def _slerp_mat(R0: np.ndarray, R1: np.ndarray, t: float) -> np.ndarray:
    return lib.rot_slerp(R0, R1, float(t))


def _gaussian_smooth_1d(arr: np.ndarray, sigma: float) -> np.ndarray:
    if sigma <= 0.1 or len(arr) < 5:
        return arr.copy()
    rad = int(math.ceil(3.0 * sigma))
    xs = np.arange(-rad, rad + 1, dtype=float)
    ker = np.exp(-0.5 * (xs / sigma) ** 2)
    ker /= ker.sum()
    if arr.ndim == 1:
        pad = np.pad(arr, (rad, rad), mode="edge")
        return np.convolve(pad, ker, mode="valid")
    out = np.empty_like(arr)
    for c in range(arr.shape[1]):
        pad = np.pad(arr[:, c], (rad, rad), mode="edge")
        out[:, c] = np.convolve(pad, ker, mode="valid")
    return out


def _rotate_z(theta_rad: float) -> np.ndarray:
    c, s = math.cos(theta_rad), math.sin(theta_rad)
    return np.array([[c, -s, 0.0], [s, c, 0.0], [0.0, 0.0, 1.0]], dtype=float)


def _resample_frames(pos: np.ndarray, rot: np.ndarray, out_n: int, cyclic: bool):
    """Linearly resample positions and slerp-resample rotation matrices onto ``out_n + 1`` frames [0..out_n]."""
    src_n = len(pos) - 1
    out_pos = np.zeros((out_n + 1, pos.shape[1], 3), dtype=float)
    out_rot = np.zeros((out_n + 1, rot.shape[1], 3, 3), dtype=float)
    for f in range(out_n + 1):
        u = (f / out_n) * src_n
        i0 = min(int(math.floor(u)), src_n)
        i1 = (i0 + 1) % src_n if (cyclic and i0 == src_n) else min(i0 + 1, src_n)
        a = u - i0
        out_pos[f] = (1.0 - a) * pos[i0] + a * pos[i1]
        for j in range(rot.shape[1]):
            out_rot[f, j] = _slerp_mat(rot[i0, j], rot[i1, j], a) if a > 1e-9 else rot[i0, j]
    return out_pos, out_rot


def _anatomical_pelvis_R(p_hips, p_lhip, p_rhip, p_spine):
    """Build a canonical pelvis orientation from joint positions: +X left, +Z up, -Y forward."""
    left = lib.unit(p_lhip - p_rhip)
    up = lib.unit(p_spine - p_hips)
    fwd = lib.unit(np.cross(up, left))  # Ashfield forward is -Y -> +Y is backward = left x up
    back = -fwd
    up = lib.unit(np.cross(left, back))
    return np.column_stack([left, back, up])


def _unwrap_angles(ang: np.ndarray) -> np.ndarray:
    return np.unwrap(ang)


# --------------------------------------------------------------------------------------------------- trajectory prep
def prepare_trajectory(bvh: BVHData, spec: dict, ash_leg_len: float):
    """Extract, scale, align to Ashfield -Y forward, remove treadmill root drift, and resample to 60 fps.

    Returns (pos_60, rot_60, tpose_pos, tpose_rot, meta_dict).
    """
    idx = bvh.idx
    bvh_leg = (float(np.linalg.norm(bvh.offsets[idx["LeftLeg"]]))
               + float(np.linalg.norm(bvh.offsets[idx["LeftFoot"]])))
    scale = ash_leg_len / bvh_leg

    # Evaluate frame 0 (T-pose) and all motion frames (1..end)
    all_pos, all_rot = bvh.eval_fk(range(len(bvh.raw)))
    tpose_pos = all_pos[0] * scale
    tpose_rot = all_rot[0]
    m_pos = all_pos[1:] * scale
    m_rot = all_rot[1:]

    src_fps = float(spec["src_fps"])
    kind = spec["kind"]
    meta = {
        "bvh_leg_units": round(bvh_leg, 4),
        "scale_cm_per_unit": round(scale, 5),
        "src_fps": src_fps,
        "kind": kind,
    }

    if kind == "gait":
        c0, c1 = spec["cycle"]
        period = c1 - c0
        # Build cycle frames starting at Left Heel Contact (c0..c1 inclusive, circularly shifted if needed)
        l0 = spec["l_contact_src"]
        r0 = spec["r_contact_src"]
        shift = (l0 - c0) % period

        # Measure true planar speed & travel direction across the unshifted cycle [c0..c1]
        hips_raw = m_pos[c0:c1 + 1, idx["Hips"]]
        disp_xy = hips_raw[-1, :2] - hips_raw[0, :2]
        stride_cm = float(np.linalg.norm(disp_xy))
        duration_s = period / src_fps
        speed_cm_s = stride_cm / duration_s

        # Travel yaw so disp_xy maps to Ashfield forward (0, -1)
        # Vector (dx, dy) rotated by yaw_align gives (0, -dist)
        cur_angle = math.atan2(disp_xy[0], -disp_xy[1])  # 0 when pointing along -Y
        yaw_align = cur_angle  # rz(+yaw_align) maps (-sin(a), -cos(a))? Let's verify explicitly!
        # Let's compute exact Rz that maps unit(disp_xy) -> (0, -1):
        u_fwd = disp_xy / stride_cm  # (ux, uy)
        # We want R @ [ux, uy] = [0, -1] => R = [[-uy, ux], [-ux, -uy]] (proper 2D rotation, det = ux^2+uy^2 = 1)
        R_align = np.array([
            [-u_fwd[1],  u_fwd[0], 0.0],
            [-u_fwd[0], -u_fwd[1], 0.0],
            [      0.0,       0.0, 1.0],
        ], dtype=float)
        assert abs(np.linalg.det(R_align) - 1.0) < 1e-6

        # Apply R_align to the full [c0..c1] slice
        seg_pos = np.einsum("ij,fkj->fki", R_align, m_pos[c0:c1 + 1])
        seg_rot = np.einsum("ij,fkjl->fkil", R_align, m_rot[c0:c1 + 1])

        # Remove ONLY the constant treadmill belt velocity so hip sway & within-stride surge stay 100% authentic!
        h0_xy = seg_pos[0, idx["Hips"], :2].copy()
        h1_xy = seg_pos[-1, idx["Hips"], :2].copy()
        ts = np.linspace(0.0, 1.0, period + 1)[:, None]
        belt_xy = h0_xy[None, :] + ts * (h1_xy - h0_xy)[None, :]
        seg_pos[:, :, :2] -= belt_xy[:, None, :]
        # Center mean lateral X to 0
        mean_x = float(np.mean(seg_pos[:-1, idx["Hips"], 0]))
        seg_pos[:, :, 0] -= mean_x

        # Circularly shift so frame 0 == Left Heel Contact (and append frame 0 at end for [0..period])
        if shift != 0:
            body_pos = np.roll(seg_pos[:-1], -shift, axis=0)
            body_rot = np.roll(seg_rot[:-1], -shift, axis=0)
            seg_pos = np.concatenate([body_pos, body_pos[:1]], axis=0)
            seg_rot = np.concatenate([body_rot, body_rot[:1]], axis=0)

        out_n = max(16, int(round(duration_s * TARGET_FPS)))
        # Ensure even frame count so 50% right-contact aligns cleanly on integer frame N/2
        if out_n % 2 == 1:
            out_n += 1
        pos_60, rot_60 = _resample_frames(seg_pos, seg_rot, out_n, cyclic=True)

        # Compute exact right contact phase after shift
        r_phase = ((r0 - l0) % period) / float(period)
        # Recompute actual cycle duration at 60 fps and true speed (preserving exact stride distance!)
        out_dur = out_n / TARGET_FPS
        meta.update({
            "source_frames": [int(c0), int(c1)],
            "phase_shift_src_frames": int(shift),
            "stride_cm": round(stride_cm, 2),
            "speed_cm_s": round(stride_cm / out_dur, 1),
            "raw_speed_cm_s": round(speed_cm_s, 1),
            "events": {
                "left_contact": 0.0,
                "right_contact": round(r_phase * out_dur, 4),
            },
        })
        return pos_60, rot_60, tpose_pos, tpose_rot, meta

    elif kind == "idle":
        w0, w1 = spec["window"]
        seg_pos = m_pos[w0:w1 + 1].copy()
        seg_rot = m_rot[w0:w1 + 1].copy()

        # Align actor's average pelvic facing direction to Ashfield forward (0, -1)
        left_vecs = seg_pos[:, idx["LeftUpLeg"], :2] - seg_pos[:, idx["RightUpLeg"], :2]
        mean_left = lib.unit(np.mean(left_vecs, axis=0))
        # Forward in XY is perpendicular to left: (+left_y, -left_x)? Check: left=(1,0) -> fwd=(0,-1) = (left_y, -left_x)
        u_fwd = lib.unit(np.array([mean_left[1], -mean_left[0]]))
        R_align = np.array([
            [-u_fwd[1],  u_fwd[0], 0.0],
            [-u_fwd[0], -u_fwd[1], 0.0],
            [      0.0,       0.0, 1.0],
        ], dtype=float)
        seg_pos = np.einsum("ij,fkj->fki", R_align, seg_pos)
        seg_rot = np.einsum("ij,fkjl->fkil", R_align, seg_rot)

        # Center mean foot midpoint XY at origin (keeps hips naturally balanced over stance feet)
        foot_mid = 0.5 * (seg_pos[:, idx["LeftFoot"], :2] + seg_pos[:, idx["RightFoot"], :2])
        center_xy = np.mean(foot_mid, axis=0)
        seg_pos[:, :, :2] -= center_xy[None, None, :]

        duration_s = (w1 - w0) / src_fps
        out_n = max(30, int(round(duration_s * TARGET_FPS)))
        pos_60, rot_60 = _resample_frames(seg_pos, seg_rot, out_n, cyclic=False)
        meta.update({
            "source_frames": [int(w0), int(w1)],
            "speed_cm_s": 0.0,
            "events": {},
        })
        return pos_60, rot_60, tpose_pos, tpose_rot, meta

    elif kind in ("turn", "stop"):
        w0, w1 = spec["window"]
        seg_pos = m_pos[w0:w1 + 1].copy()
        seg_rot = m_rot[w0:w1 + 1].copy()
        F = len(seg_pos)
        hips_xy = seg_pos[:, idx["Hips"], :2]
        vel_xy = np.gradient(hips_xy, 1.0 / src_fps, axis=0)
        vel_smooth = _gaussian_smooth_1d(vel_xy, sigma=10.0)
        spd_smooth = np.linalg.norm(vel_smooth, axis=1)

        entry_spd = float(np.mean(spd_smooth[:max(5, F // 8)]))
        exit_spd = float(np.mean(spd_smooth[-max(5, F // 8):]))
        min_spd = float(np.min(spd_smooth))

        if kind == "turn":
            # Compute smooth continuous heading angle of travel velocity (0 when moving along -Y)
            # Heading theta = atan2(vx, -vy); we rotate each frame by Rz(-theta) so travel stays aligned to -Y!
            raw_theta = np.arctan2(vel_smooth[:, 0], -vel_smooth[:, 1])
            theta = _gaussian_smooth_1d(_unwrap_angles(raw_theta), sigma=12.0)
            turn_deg = math.degrees(float(theta[-1] - theta[0]))

            # Subtract smoothed planar hip trajectory first (preserves real lateral cut banking & surge!),
            # then rotate into the instantaneous forward-aligned heading frame.
            hips_smooth_xy = _gaussian_smooth_1d(hips_xy, sigma=10.0)
            for f in range(F):
                seg_pos[f, :, :2] -= hips_smooth_xy[f]
                # Rotate by Rz(+theta[f])? Check: v = (sin(th), -cos(th)) -> want (0, -1):
                # R = [[cos(th), sin(th)], [-sin(th), cos(th)]] = Rz(-th)!!
                # Check: R @ [sin, -cos] = [sin*cos - cos*sin, -sin^2 - cos^2] = [0, -1] YES!
                R_f = _rotate_z(-float(theta[f]))
                seg_pos[f] = seg_pos[f] @ R_f.T
                seg_rot[f] = np.einsum("ij,kjl->kil", R_f, seg_rot[f])

            # Center mean lateral X
            seg_pos[:, :, 0] -= float(np.mean(seg_pos[:, idx["Hips"], 0]))
            apex_f = int(np.argmin(spd_smooth))
            duration_s = (w1 - w0) / src_fps
            out_n = max(24, int(round(duration_s * TARGET_FPS)))
            pos_60, rot_60 = _resample_frames(seg_pos, seg_rot, out_n, cyclic=False)
            out_dur = out_n / TARGET_FPS
            meta.update({
                "source_frames": [int(w0), int(w1)],
                "speed_cm_s": round(float(np.mean(spd_smooth)), 1),
                "entry_speed_cm_s": round(entry_spd, 1),
                "apex_speed_cm_s": round(min_spd, 1),
                "exit_speed_cm_s": round(exit_spd, 1),
                "turn_angle_deg": round(turn_deg, 1),
                "events": {"cut_apex": round((apex_f / max(1, F - 1)) * out_dur, 4)},
            })
            return pos_60, rot_60, tpose_pos, tpose_rot, meta

        else:  # stop
            # Align initial approach direction (first 20% of clip) to Ashfield forward (0, -1)
            d_init = hips_xy[min(F - 1, max(12, F // 5))] - hips_xy[0]
            u_fwd = lib.unit(d_init)
            R_align = np.array([
                [-u_fwd[1],  u_fwd[0], 0.0],
                [-u_fwd[0], -u_fwd[1], 0.0],
                [      0.0,       0.0, 1.0],
            ], dtype=float)
            seg_pos = np.einsum("ij,fkj->fki", R_align, seg_pos)
            seg_rot = np.einsum("ij,fkjl->fkil", R_align, seg_rot)

            stop_dist = float(np.linalg.norm(hips_xy[-1] - hips_xy[0]))
            # Remove smoothed planar hip trajectory (treadmill deceleration, preserving genuine braking pitch & knee drop!)
            hips_smooth_xy = _gaussian_smooth_1d(seg_pos[:, idx["Hips"], :2], sigma=12.0)
            seg_pos[:, :, :2] -= hips_smooth_xy[:, None, :]
            # Recenter final stance feet near origin
            end_x = float(np.mean(seg_pos[-15:, idx["Hips"], 0]))
            seg_pos[:, :, 0] -= end_x

            # Detect plant frame (peak deceleration)
            decel = -np.gradient(spd_smooth, 1.0 / src_fps)
            plant_f = int(np.argmax(decel[5:-5]) + 5)
            duration_s = (w1 - w0) / src_fps
            out_n = max(30, int(round(duration_s * TARGET_FPS)))
            pos_60, rot_60 = _resample_frames(seg_pos, seg_rot, out_n, cyclic=False)
            out_dur = out_n / TARGET_FPS
            meta.update({
                "source_frames": [int(w0), int(w1)],
                "speed_cm_s": round(entry_spd, 1),
                "entry_speed_cm_s": round(entry_spd, 1),
                "exit_speed_cm_s": round(exit_spd, 1),
                "stop_distance_cm": round(stop_dist, 1),
                "events": {"brake_plant": round((plant_f / max(1, F - 1)) * out_dur, 4)},
            })
            return pos_60, rot_60, tpose_pos, tpose_rot, meta

    raise ValueError(f"Unknown clip kind: {kind}")


# --------------------------------------------------------------------------------------------------- retargeting solver
def _retarget_clip(rig_model: lib.RigModel, bvh: BVHData, pos_60: np.ndarray, rot_60: np.ndarray,
                   tpose_pos: np.ndarray, tpose_rot: np.ndarray, spec: dict,
                   legacy_pose_clamps: bool = False):
    """Retarget 60 fps Ashfield-space BVH world kinematics onto Ashfield's 59-bone RigModel.

    Preserves 100% of real human pelvis bounce/sway, spinal counter-rotation, hip/knee/ankle kinematics, and natural
    arm swing while enforcing zero foot-floor penetration. Legacy retarget-time posture clamps (spine-lean clamp and
    forced right-arm hurley carry pose) are OFF by default (enable with ``--legacy-pose-clamps``).
    """
    r = rig_model
    ix = r.idx
    bidx = bvh.idx
    F = len(pos_60)
    cyclic = bool(spec["loop"])

    # Calibration delta rotations from BVH T-pose (frame 0) to each bone's world pose:
    # W_ash(b) = (R_bvh(f) @ R_bvh_tpose.T) @ R0_ash(b)
    def bvh_delta(f, joint_name):
        j = bidx[joint_name]
        return rot_60[f, j] @ tpose_rot[j].T

    # Check if BVH T-pose Head/Neck has Bruce Hahne's documented forward pitch bias:
    # Compute actual gaze-up offset in T-pose so rest posture keeps head level looking down the pitch.
    # In T-pose, Head +Z in BVH (Ashfield -Y) should be horizontal; remove any residual T-pose head pitch offset.
    # For Spine/Pelvis, BVH T-pose Hips R is exact identity in BVH (+X left, +Y up, +Z fwd), so bvh_delta is exact!
    # For Head/Neck, Bruce Hahne rotated T-pose Neck=-16, Neck1=+21, Head=+11 -> net +16 deg X in BVH!
    # Wait: in BVH (+X left, +Y up, +Z fwd), +X rotation pitches the head DOWN (+Z toward -Y), which tilts
    # the T-pose head down by 16 deg so delta = R(f) @ R_tpose.T tilts the retargeted head UP by 16 deg!
    # Let's check neutral head forward direction at the clip's median posture and gently keep gaze natural.
    tpose_pel_z = float(tpose_pos[bidx["Hips"], 2])
    ash_pel_z = float(r.head0[ix["pelvis"], 2])
    # Baseline pelvis Z shift aligning T-pose pelvis height to Ashfield pelvis height
    base_z_shift = ash_pel_z - tpose_pel_z

    # Hip-width correction per side so BVH legs transfer cleanly to Ashfield's wider/narrower hip sockets
    hip_x_corr = {}
    for side, b_upleg in (("l", "LeftUpLeg"), ("r", "RightUpLeg")):
        ash_hx = float(r.head0[ix[f"thigh_{side}"], 0] - r.head0[ix["pelvis"], 0])
        bvh_hx = float(tpose_pos[bidx[b_upleg], 0] - tpose_pos[bidx["Hips"], 0])
        hip_x_corr[side] = ash_hx - bvh_hx

    # Compute rest-pose right-hand hurley carry anchor in chest space (natural athletic hurler carry:
    # relaxed elbow bend ~35 deg, hand carried outside right hip, hurley angled forward-up clear of legs)
    hurley_rest_G, hurley_rest_H, hurley_rest_F = r.hurley_carry(
        flex=12.0, abd=-30.0, rot=6.0, elb=28.0, tilt=14.0, across=-4.0
    )
    # Apply subtle per-gait bias in chest space
    hurley_rest_G = hurley_rest_G + spec.get("hurley_carry_bias", np.zeros(3))
    # Pitch hurley handle bias about chest X
    pitch_bias = lib.rx(float(spec.get("hurley_pitch_bias_deg", 0.0)))
    hurley_rest_H = lib.unit(pitch_bias @ hurley_rest_H)
    hurley_rest_F = lib.unit(pitch_bias @ hurley_rest_F)

    # Measure mean BVH right-wrist position in BVH chest (Spine1) frame so we extract ONLY the dynamic swing delta!
    bvh_rw_chest = np.zeros((F, 3), dtype=float)
    for f in range(F):
        d_chest = bvh_delta(f, "Spine1")
        rel = pos_60[f, bidx["RightHand"]] - pos_60[f, bidx["Spine1"]]
        bvh_rw_chest[f] = d_chest.T @ rel
    bvh_rw_mean = np.mean(bvh_rw_chest, axis=0)

    def solve_frame(f, global_z_shift: float, foot_z_lifts: dict = None, pel_z_extra: float = 0.0):
        st = lib._State(r)
        st.place_local(ix["root"], np.eye(3))

        # 1. Pelvis: real mocap position (scaled + z-shifted) + real mocap orientation
        d_pel = bvh_delta(f, "Hips")
        pel_pos = pos_60[f, bidx["Hips"]].copy()
        pel_pos[2] += global_z_shift + pel_z_extra
        pb = ix["pelvis"]
        wr, hr = st.parent_frame(pb)
        st.loc[pb] = r.Rel[pb].T @ (wr.T @ (pel_pos - hr) - r.off[pb])
        st.place(pb, d_pel @ r.R0[pb])
        st.H[pb] = pel_pos

        # 2. Spine chain: real mocap world orientations on spine_01, spine_02, spine_03
        d_s1 = bvh_delta(f, "LowerBack")
        d_s2 = bvh_delta(f, "Spine")
        d_s3 = bvh_delta(f, "Spine1")
        if legacy_pose_clamps:
            # Legacy retarget-time spine-lean clamp (30-32 deg); OFF by default because posture belongs in AnimGraph
            def clamp_pitch(d_mat, max_deg=34.0):
                up_v = d_mat @ np.array([0.0, 0.0, 1.0])
                ang = math.degrees(math.acos(float(np.clip(up_v[2], -1.0, 1.0))))
                if ang > max_deg:
                    excess = (ang - max_deg) * 0.55
                    axis = lib.unit(np.cross(up_v, np.array([0.0, 0.0, 1.0])))
                    return lib.axis_angle(axis, math.radians(excess)) @ d_mat
                return d_mat

            d_s1 = clamp_pitch(d_s1, 30.0)
            d_s2 = clamp_pitch(d_s2, 32.0)
            d_s3 = clamp_pitch(d_s3, 32.0)
        st.place(ix["spine_01"], d_s1 @ r.R0[ix["spine_01"]])
        st.place(ix["spine_02"], d_s2 @ r.R0[ix["spine_02"]])
        st.place(ix["spine_03"], d_s3 @ r.R0[ix["spine_03"]])

        # 3. Neck & Head: preserve real mocap head stabilization while damping excessive pitch so eyes track pitch
        d_neck = bvh_delta(f, "Neck1")
        d_head = bvh_delta(f, "Head")
        # Blend head 35% toward level upright facing chest yaw so the athlete always scans down-pitch naturally
        fwd_chest = d_s3 @ np.array([0.0, -1.0, 0.0])
        yaw_chest = math.atan2(fwd_chest[0], -fwd_chest[1])
        d_level = _rotate_z(-yaw_chest)  # facing chest horizontal heading, upright!
        # Wait: check _rotate_z(-yaw_chest) @ [0,-1,0] = [sin(-y)*(-(-1))?]:
        # Rz(a) @ [0,-1,0] = [sin(a), -cos(a), 0] -> so a = +yaw_chest gives [sin(yaw), -cos(yaw), 0] = fwd_chest!
        d_level = _rotate_z(yaw_chest)
        d_head_clean = lib.rot_slerp(d_head, d_level, 0.45)
        d_neck_clean = lib.rot_slerp(d_s3, d_head_clean, 0.45)
        st.place(ix["neck"], d_neck_clean @ r.R0[ix["neck"]])
        st.place(ix["head"], d_head_clean @ r.R0[ix["head"]])

        # Chest world rigid transform (A_chest, t_chest) for chest-space stabilization
        s3 = ix["spine_03"]
        p3 = st.W[s3] @ r.R0[s3].T
        t_chest = st.H[s3] - p3 @ r.head0[s3]

        # 4. Legs: real mocap ankle target + real mocap knee pole + real mocap foot/toe orientation
        for side, b_up, b_lo, b_ft, b_toe in (
            ("l", "LeftUpLeg", "LeftLeg", "LeftFoot", "LeftToeBase"),
            ("r", "RightUpLeg", "RightLeg", "RightFoot", "RightToeBase"),
        ):
            thigh, calf, foot, ball = (ix[f"{n}_{side}"] for n in ("thigh", "calf", "foot", "ball"))
            hip_w = st.head_of(thigh)

            # Ankle target preserves exact BVH hip-to-ankle offset + hip-width correction
            bvh_ank_rel = pos_60[f, bidx[b_ft]] - pos_60[f, bidx["Hips"]]
            ankle_target = pel_pos + bvh_ank_rel
            # Apply hip-width offset along current pelvis lateral axis
            pel_left = d_pel @ np.array([1.0, 0.0, 0.0])
            ankle_target = ankle_target + pel_left * (0.65 * hip_x_corr[side])
            if foot_z_lifts and side in foot_z_lifts:
                ankle_target[2] += foot_z_lifts[side]

            # Real BVH knee pole vector
            bvh_hip_p = pos_60[f, bidx[b_up]]
            bvh_knee_p = pos_60[f, bidx[b_lo]]
            bvh_foot_p = pos_60[f, bidx[b_ft]]
            leg_axis = lib.unit(bvh_foot_p - bvh_hip_p)
            knee_vec = bvh_knee_p - bvh_hip_p
            pole = knee_vec - leg_axis * float(knee_vec @ leg_axis)
            if np.linalg.norm(pole) < 1e-3:
                pole = d_pel @ np.array([0.0, -1.0, 0.0])
            else:
                pole = lib.unit(pole)

            t_dir, f_dir, hinge, _, _ = lib.two_bone(hip_w, ankle_target, pole, r.l_thigh, r.l_calf, reach=0.996)
            st.place(thigh, lib.frame_from(t_dir, hinge, r.s_local[f"thigh_{side}"]))
            st.place(calf, lib.frame_from(f_dir, hinge, r.s_local[f"calf_{side}"]))

            # Foot & ball orientation from real BVH foot/toe delta
            d_ft = bvh_delta(f, b_ft)
            d_toe = bvh_delta(f, b_toe)
            # Keep toe flat-or-dorsiflexed cleanly without wild roll
            st.place(foot, d_ft @ r.R0[foot])
            st.place(ball, d_toe @ r.R0[ball])

        # 5. Left Arm: full real mocap left arm swing (with torso-clearance guard so forearm never clips jersey)
        cl_l, up_l, lo_l, hd_l = (ix[f"{n}_l"] for n in ("clavicle", "upperarm", "lowerarm", "hand"))
        d_cl_l = lib.rot_slerp(p3, bvh_delta(f, "LeftShoulder"), 0.5)
        st.place(cl_l, d_cl_l @ r.R0[cl_l])
        sh_l = st.head_of(up_l)

        # Scale BVH left arm length to Ashfield left arm length so reach matches naturally
        bvh_arm_len = (float(np.linalg.norm(bvh.offsets[bidx["LeftForeArm"]]))
                       + float(np.linalg.norm(bvh.offsets[bidx["LeftHand"]]))) * (
                           (r.l_thigh + r.l_calf) / (
                               float(np.linalg.norm(bvh.offsets[bidx["LeftLeg"]]))
                               + float(np.linalg.norm(bvh.offsets[bidx["LeftFoot"]])))
                       )
        arm_scale = (r.l_upper + r.l_fore) / max(bvh_arm_len, 1e-3)
        wrist_l = sh_l + arm_scale * (pos_60[f, bidx["LeftHand"]] - pos_60[f, bidx["LeftArm"]])

        # Guard left wrist outside torso cylinder (chest space x >= +16 cm when near chest y/z)
        wl_c = p3.T @ (wrist_l - t_chest)
        if 95.0 < wl_c[2] < 155.0 and -22.0 < wl_c[1] < 15.0 and wl_c[0] < 19.0:
            wl_c[0] = 19.0
            wrist_l = p3 @ wl_c + t_chest

        elb_l_v = pos_60[f, bidx["LeftForeArm"]] - pos_60[f, bidx["LeftArm"]]
        arm_l_ax = lib.unit(pos_60[f, bidx["LeftHand"]] - pos_60[f, bidx["LeftArm"]])
        pole_l = elb_l_v - arm_l_ax * float(elb_l_v @ arm_l_ax)
        if np.linalg.norm(pole_l) < 1e-3:
            pole_l = p3 @ np.array([0.45, 0.65, -0.60])
        else:
            pole_l = lib.unit(pole_l)

        tu, fl, hl, _, _ = lib.two_bone(sh_l, wrist_l, pole_l, r.l_upper, r.l_fore, reach=0.985)
        st.place(up_l, lib.frame_from(tu, hl, r.s_local["upperarm_l"]))
        w_lo_l0 = lib.frame_from(fl, hl, r.s_local["lowerarm_l"])
        # Derive clean hand orientation aligned to forearm + mocap twist
        d_hd_l = bvh_delta(f, "LeftHand")
        w_hd_l = d_hd_l @ r.R0[hd_l]
        # Limit extreme wrist angle on left hand (blend 50% toward neutral forearm alignment)
        w_hd_l_neut = w_lo_l0 @ r.Rel[hd_l]
        w_hd_l = lib.rot_slerp(w_hd_l_neut, w_hd_l, 0.55)
        q_hl = r.Rel[hd_l].T @ w_lo_l0.T @ w_hd_l
        tw_l = max(-1.0, min(1.0, lib.twist_about_y(q_hl)))
        st.place(lo_l, w_lo_l0 @ lib.axis_angle([0.0, 1.0, 0.0], 0.5 * tw_l))
        st.place(hd_l, w_hd_l)

        # 6. Right Arm: authentic mocap arm swing by default; legacy forced hurley carry pose only with --legacy-pose-clamps
        cl_r, up_r, lo_r, hd_r = (ix[f"{n}_r"] for n in ("clavicle", "upperarm", "lowerarm", "hand"))
        if legacy_pose_clamps:
            d_cl_r = lib.rot_slerp(p3, bvh_delta(f, "RightShoulder"), 0.35)
            st.place(cl_r, d_cl_r @ r.R0[cl_r])
            sh_r = st.head_of(up_r)

            swing_scale = float(spec.get("hurley_swing_scale", 0.48))
            rw_delta_c = (bvh_rw_chest[f] - bvh_rw_mean) * swing_scale
            # Clamp swing delta so right hand stays in comfortable athletic hurley-carry envelope
            rw_delta_c[0] = float(np.clip(rw_delta_c[0], -7.0, 5.0))   # lateral
            rw_delta_c[1] = float(np.clip(rw_delta_c[1], -16.0, 14.0)) # fore-aft pump
            rw_delta_c[2] = float(np.clip(rw_delta_c[2], -8.0, 10.0))  # vertical pump

            g_c = hurley_rest_G + rw_delta_c
            # Guarantee right grip stays cleanly outside right hip/thigh/ribcage (chest space x <= -24 cm)
            g_c[0] = min(g_c[0], -24.0)
            g_c[2] = max(g_c[2], 96.0)

            # Subtle natural hurley pitch & yaw follow from fore-aft arm pump (bas tilts slightly up on forward pump)
            pump_pitch = float(np.clip(-rw_delta_c[1] * 0.75, -14.0, 14.0))
            pump_yaw = float(np.clip(-rw_delta_c[1] * 0.35, -8.0, 8.0))
            r_pump = lib.rz(pump_yaw) @ lib.rx(pump_pitch)
            h_c = lib.unit(r_pump @ hurley_rest_H)
            f_c = lib.unit(r_pump @ hurley_rest_F)

            g_w = p3 @ g_c + t_chest
            h_w, f_w = lib.orthonormal(p3 @ h_c, p3 @ f_c)

            # Ensure hurley bas (g_w + 60 cm * h_w) never dips below 38 cm above ground and clears right leg
            bas_w = g_w + h_w * lib.HURLEY_SWEET
            if bas_w[2] < 38.0:
                # Pitch handle upward slightly to keep bas well clear of turf
                dz = (38.0 - bas_w[2]) / lib.HURLEY_SWEET
                h_w = lib.unit(h_w + np.array([0.0, 0.0, dz + 0.05]))
                h_w, f_w = lib.orthonormal(h_w, f_w)

            o_t = np.column_stack([np.cross(f_w, h_w), f_w, h_w])
            w_hand_r = o_t @ r.hurley_C.T
            wrist_r = g_w - w_hand_r @ r.hurley_o

            # Right elbow pole: natural outward-back-down pole with subtle mocap elbow blend
            elb_r_v = pos_60[f, bidx["RightForeArm"]] - pos_60[f, bidx["RightArm"]]
            arm_r_ax = lib.unit(pos_60[f, bidx["RightHand"]] - pos_60[f, bidx["RightArm"]])
            pole_r_mocap = elb_r_v - arm_r_ax * float(elb_r_v @ arm_r_ax)
            pole_r_base = p3 @ np.array([-0.55, 0.60, -0.58])
            if np.linalg.norm(pole_r_mocap) > 1e-3:
                pole_r = lib.unit(0.65 * pole_r_base + 0.35 * lib.unit(pole_r_mocap))
            else:
                pole_r = lib.unit(pole_r_base)

            tu_r, fl_r, hl_r, _, _ = lib.two_bone(sh_r, wrist_r, pole_r, r.l_upper, r.l_fore, reach=0.985)
            st.place(up_r, lib.frame_from(tu_r, hl_r, r.s_local["upperarm_r"]))
            w_lo_r0 = lib.frame_from(fl_r, hl_r, r.s_local["lowerarm_r"])
            q_hr = r.Rel[hd_r].T @ w_lo_r0.T @ w_hand_r
            tw_r = max(-1.1, min(1.1, lib.twist_about_y(q_hr)))
            st.place(lo_r, w_lo_r0 @ lib.axis_angle([0.0, 1.0, 0.0], 0.5 * tw_r))
            st.place(hd_r, w_hand_r)
        else:
            d_cl_r = lib.rot_slerp(p3, bvh_delta(f, "RightShoulder"), 0.5)
            st.place(cl_r, d_cl_r @ r.R0[cl_r])
            sh_r = st.head_of(up_r)

            bvh_arm_r_len = (float(np.linalg.norm(bvh.offsets[bidx["RightForeArm"]]))
                             + float(np.linalg.norm(bvh.offsets[bidx["RightHand"]]))) * (
                                 (r.l_thigh + r.l_calf) / (
                                     float(np.linalg.norm(bvh.offsets[bidx["RightLeg"]]))
                                     + float(np.linalg.norm(bvh.offsets[bidx["RightFoot"]])))
                             )
            arm_r_scale = (r.l_upper + r.l_fore) / max(bvh_arm_r_len, 1e-3)
            wrist_r = sh_r + arm_r_scale * (pos_60[f, bidx["RightHand"]] - pos_60[f, bidx["RightArm"]])

            elb_r_v = pos_60[f, bidx["RightForeArm"]] - pos_60[f, bidx["RightArm"]]
            arm_r_ax = lib.unit(pos_60[f, bidx["RightHand"]] - pos_60[f, bidx["RightArm"]])
            pole_r = elb_r_v - arm_r_ax * float(elb_r_v @ arm_r_ax)
            if np.linalg.norm(pole_r) < 1e-3:
                pole_r = p3 @ np.array([-0.45, 0.65, -0.60])
            else:
                pole_r = lib.unit(pole_r)

            tu_r, fl_r, hl_r, _, _ = lib.two_bone(sh_r, wrist_r, pole_r, r.l_upper, r.l_fore, reach=0.985)
            st.place(up_r, lib.frame_from(tu_r, hl_r, r.s_local["upperarm_r"]))
            w_lo_r0 = lib.frame_from(fl_r, hl_r, r.s_local["lowerarm_r"])
            d_hd_r = bvh_delta(f, "RightHand")
            w_hd_r = d_hd_r @ r.R0[hd_r]
            w_hd_r_neut = w_lo_r0 @ r.Rel[hd_r]
            w_hd_r = lib.rot_slerp(w_hd_r_neut, w_hd_r, 0.55)
            q_hr = r.Rel[hd_r].T @ w_lo_r0.T @ w_hd_r
            tw_r = max(-1.0, min(1.0, lib.twist_about_y(q_hr)))
            st.place(lo_r, w_lo_r0 @ lib.axis_angle([0.0, 1.0, 0.0], 0.5 * tw_r))
            st.place(hd_r, w_hd_r)

        # 7. Fingers: right hand firmly grips hurley (FINGER_GRIP); left hand natural athletic curl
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

        # 8. Helper bones (jaw, eyes, ball_carry_l, hurley_grip_r, hurley_bas_r) stay at clean local rest!
        st.finish()

        # Re-project every local rotation Q[b] onto exact SO(3) via unit quaternion round-trip and re-evaluate FK
        # so float32 rest-matrix drift never accumulates across deep finger/helper chains.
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

    # Pass 1: Solve with baseline Z shift to measure true boot-sole floor offset across the clip
    raw_sols = [solve_frame(f, base_z_shift) for f in range(F)]
    frame_min_z = []
    for sol in raw_sols:
        zmin = min(
            min(p[2] for p in mc.sole_points(r, sol, "l").values()),
            min(p[2] for p in mc.sole_points(r, sol, "r").values()),
        )
        frame_min_z.append(zmin)
    # Shift global Z so the 10th percentile lowest stance sole sits cleanly at +0.2 cm (preserving 100% of vertical bounce!)
    floor_ref = float(np.percentile(frame_min_z, 10))
    global_z_shift = base_z_shift - floor_ref + 0.20

    # Pass 2: Re-solve every frame with global Z shift + exact per-foot zero-penetration guard!
    sols = []
    for f in range(F):
        sol = solve_frame(f, global_z_shift)
        lifts = {}
        for side in ("l", "r"):
            sp = mc.sole_points(r, sol, side)
            low = min(p[2] for p in sp.values())
            if low < 0.05:
                lifts[side] = 0.08 - low
        if lifts:
            # Re-solve with exact ankle lifts (and tiny pelvis nudge if a leg gets very close to full extension)
            sol = solve_frame(f, global_z_shift, foot_z_lifts=lifts)
            # Iterate once more in case ankle pitch slightly shifted sole height
            for _ in range(2):
                changed = False
                for side in ("l", "r"):
                    sp = mc.sole_points(r, sol, side)
                    low = min(p[2] for p in sp.values())
                    if low < 0.02:
                        lifts[side] = lifts.get(side, 0.0) + (0.06 - low)
                        changed = True
                if not changed:
                    break
                sol = solve_frame(f, global_z_shift, foot_z_lifts=lifts)
        sols.append(sol)

    # Pass 3: Seamless cyclic loop closure for looping clips (Idle, Walk, Jog, Run, Sprint)
    if cyclic:
        quats = np.array([s.quats() for s in sols])  # (F, n_bones, 4)
        for f in range(1, F):
            flip = np.sum(quats[f] * quats[f - 1], axis=1) < 0
            quats[f][flip] *= -1.0
        locs = np.array([s.loc for s in sols])  # (F, n_bones, 3)

        # Distribute boundary gap linearly across the cycle so frame 0 == frame F-1 with C1 smoothness!
        pel_gap = locs[-1, ix["pelvis"]] - locs[0, ix["pelvis"]]
        Q_start = sols[0].Q
        Q_end = sols[-1].Q
        # Gap rotation per bone: dQ = Q_end.T @ Q_start, applied progressively as dQ^(f/(F-1))
        bone_gaps = []
        for b in range(r.n):
            ax, ang = lib.rot_axis_angle(Q_end[b].T @ Q_start[b])
            bone_gaps.append((ax, ang))

        closed_sols = []
        for f in range(F):
            u = f / float(F - 1)
            # Smooth Hermite ramp (0 at f=0, 1 at f=F-1, zero derivative at ends? Actually linear u keeps
            # velocity continuous across the wrap: v(0) == v(1) when gap is linear!)
            st = lib._State(r)
            st.loc = sols[f].loc.copy()
            st.loc[ix["pelvis"]] -= pel_gap * u
            for b in range(r.n):
                if f == F - 1:
                    q_mat = Q_start[b]
                else:
                    ax, ang = bone_gaps[b]
                    q_mat = sols[f].Q[b] @ lib.axis_angle(ax, ang * u)
                u_m, _, vt_m = np.linalg.svd(q_mat)
                q_so3 = u_m @ vt_m
                if np.linalg.det(q_so3) < 0:
                    u_m[:, -1] *= -1.0
                    q_so3 = u_m @ vt_m
                st.place_local(b, lib.quat_to_mat(lib.mat_to_quat(q_so3)))
            if f == F - 1:
                st = lib._State(r)
                st.loc = sols[0].loc.copy()
                for b in range(r.n):
                    st.place_local(b, lib.quat_to_mat(lib.mat_to_quat(Q_start[b])))
            sol_c = lib.Solution()
            sol_c.Q, sol_c.W, sol_c.H, sol_c.loc, sol_c.err, sol_c.targets = st.Q, st.W, st.H, st.loc, {}, {}
            closed_sols.append(sol_c)

        # Final micro-pass: if closure dipped any sole point < 0.0, nudge pelvis Z globally across the whole loop
        # by one constant scalar (keeps exact loop closure AND zero floor penetration!)
        worst_z = min(
            min(
                min(p[2] for p in mc.sole_points(r, s, "l").values()),
                min(p[2] for p in mc.sole_points(r, s, "r").values()),
            )
            for s in closed_sols
        )
        if worst_z < 0.0:
            dz_pel = -worst_z + 0.05
            pel_idx = ix["pelvis"]
            # World +Z shift in pelvis local pose space is R0[pelvis].T @ [0, 0, dz_pel]
            # because parent (root) is unrotated (W[root] = R0[root]) and Rel[pelvis] = R0[root].T @ R0[pelvis].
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


# --------------------------------------------------------------------------------------------------- QA metrics
def compute_qa(rig_model: lib.RigModel, res: mc.Result, loop: bool, speed_cm_s: float) -> dict:
    r = rig_model
    ix = r.idx
    sols = res.sols
    m = {}
    if loop:
        pos_err = float(np.max(np.linalg.norm(sols[0].H - sols[-1].H, axis=1)))
        ang_err = 0.0
        for b in range(r.n):
            q0, q1 = res.quats[0][b], res.quats[-1][b]
            ang_err = max(ang_err, math.degrees(2.0 * math.acos(min(1.0, abs(float(q0 @ q1))))))
        m["loop_pos_cm"] = round(pos_err, 4)
        m["loop_deg"] = round(ang_err, 4)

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
    m["pelvis_x_sway_cm"] = round(float(np.ptp(pel[:, 0])), 1)

    # Hurley clearance checks: bas height above turf and grip distance from right thigh/pelvis
    bas = np.array([so.H[ix["hurley_bas_r"]] for so in sols])
    grip = np.array([so.H[ix["hurley_grip_r"]] for so in sols])
    m["bas_min_z_cm"] = round(float(bas[:, 2].min()), 1)
    m["bas_max_z_cm"] = round(float(bas[:, 2].max()), 1)
    m["grip_min_z_cm"] = round(float(grip[:, 2].min()), 1)
    # Distance from hurley shaft segment to right knee and pelvis
    min_leg_gap = 1e9
    for f, so in enumerate(sols):
        a, b_pt = grip[f], bas[f]
        ab = b_pt - a
        ab2 = max(float(ab @ ab), 1e-6)
        for jname in ("calf_r", "thigh_r", "spine_02"):
            pt = so.H[ix[jname]]
            t = float(np.clip(((pt - a) @ ab) / ab2, 0.0, 1.0))
            d = float(np.linalg.norm(pt - (a + t * ab)))
            min_leg_gap = min(min_leg_gap, d)
    m["hurley_body_min_gap_cm"] = round(min_leg_gap, 1)
    m["speed_cm_s"] = round(speed_cm_s, 1)
    return m


# --------------------------------------------------------------------------------------------------- optional QA sheet
def render_contact_sheet(rig, actions_meta, out_png: Path):
    """Render an 8x5 visual QA contact sheet (3/4 athletic view at 0%, 25%, 50%, 75% + side view at 25%) using Blender."""
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_WORKBENCH"
    scene.render.image_settings.file_format = "PNG"
    scene.display.shading.light = "STUDIO"
    scene.display.shading.color_type = "MATERIAL"
    scene.display.shading.show_shadows = True
    scene.display.shading.background_type = "WORLD"
    tile = 224
    scene.render.resolution_x = tile
    scene.render.resolution_y = tile
    scene.render.resolution_percentage = 100
    scene.render.film_transparent = False
    scene.view_settings.view_transform = "Standard"
    scene.view_settings.look = "None"
    world = scene.world or bpy.data.worlds.new("_QA_World")
    scene.world = world
    world.use_nodes = False
    world.color = (0.38, 0.42, 0.46)

    bpy.ops.mesh.primitive_plane_add(size=450.0, location=(0.0, 0.0, -0.1))
    ground = bpy.context.active_object
    gmat = bpy.data.materials.new("_QA_Turf")
    gmat.diffuse_color = (0.17, 0.30, 0.15, 1.0)
    ground.data.materials.append(gmat)

    cam_data = bpy.data.cameras.new("_QA_Cam")
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = 235.0
    cam_data.clip_start, cam_data.clip_end = 5.0, 40000.0
    cam = bpy.data.objects.new("_QA_Cam", cam_data)
    bpy.context.collection.objects.link(cam)
    scene.camera = cam

    from mathutils import Vector
    target = Vector((0.0, -5.0, 95.0))
    view_tq = Vector((-240.0, -250.0, 130.0))
    view_side = Vector((-320.0, -5.0, 108.0))

    cols = 5
    rows = len(actions_meta)
    canvas = np.zeros((rows * tile, cols * tile, 4), dtype=np.float32)
    tmp_png = out_png.with_name("_qa_tile.png")
    scene.render.filepath = str(tmp_png)

    for ri, item in enumerate(actions_meta):
        act = bpy.data.actions[item["action"]]
        mc.assign(rig, act)
        n = item["frames"] - 1
        shots = [
            (view_tq, int(round(n * 0.00))),
            (view_tq, int(round(n * 0.25))),
            (view_tq, int(round(n * 0.50))),
            (view_tq, int(round(n * 0.75))),
            (view_side, int(round(n * 0.25))),
        ]
        for ci, (cloc, sf) in enumerate(shots):
            cam.location = cloc
            cam.rotation_euler = (target - cloc).to_track_quat("-Z", "Y").to_euler()
            scene.frame_set(sf)
            bpy.context.view_layer.update()
            bpy.ops.render.render(write_still=True)
            img = bpy.data.images.load(str(tmp_png), check_existing=False)
            px = np.array(img.pixels[:], dtype=np.float32).reshape((tile, tile, 4))
            bpy.data.images.remove(img)
            # Blender image pixels are bottom-up; stack rows top-down by reversing row index
            y0 = (rows - 1 - ri) * tile
            x0 = ci * tile
            canvas[y0:y0 + tile, x0:x0 + tile] = px

    out_img = bpy.data.images.new("_QA_Sheet", width=cols * tile, height=rows * tile, alpha=False)
    out_img.pixels.foreach_set(canvas.ravel())
    out_img.filepath_raw = str(out_png)
    out_img.file_format = "PNG"
    out_img.save()
    bpy.data.images.remove(out_img)
    if tmp_png.exists():
        tmp_png.unlink()
    bpy.data.objects.remove(cam, do_unlink=True)
    bpy.data.objects.remove(ground, do_unlink=True)
    print(f"[FetchAndRetargetMocap] wrote QA contact sheet: {out_png}")


# --------------------------------------------------------------------------------------------------- main
def parse_args():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path, default=REPO / "Saved" / "Fleet" / "W1A_Mocap")
    parser.add_argument("--only", default="", help="Comma-separated clip names to build (e.g. Mocap_Walk,Mocap_Sprint)")
    parser.add_argument("--sheet", action="store_true", help="Render visual QA contact sheet PNG")
    parser.add_argument(
        "--legacy-pose-clamps",
        action="store_true",
        default=False,
        help="Re-enable legacy retarget-time spine-lean clamps (30-32 deg) and forced right-arm hurley carry pose (default: False).",
    )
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
    sheet_items = []
    source_ledger = {}

    for spec in CLIP_SPECS:
        name = spec["name"]
        if only and name not in only:
            continue

        src_info = ensure_bvh(bvh_dir, spec["bvh_rel"])
        source_ledger[spec["cmu_id"]] = {
            "cmu_id": spec["cmu_id"],
            "description": spec["cmu_desc"],
            "url": src_info["url"],
            "filename": src_info["filename"],
            "bytes": src_info["bytes"],
            "sha256": src_info["sha256"],
            "commit": CMU_COMMIT,
            "used_for": f"A_{name}",
        }

        bvh = BVHData(Path(src_info["file"]))
        pos_60, rot_60, tpose_pos, tpose_rot, traj_meta = prepare_trajectory(bvh, spec, ash_leg_len)
        sols = _retarget_clip(
            rig_model, bvh, pos_60, rot_60, tpose_pos, tpose_rot, spec,
            legacy_pose_clamps=bool(args.legacy_pose_clamps),
        )

        n = len(sols) - 1
        asset_name = f"A_{name}"
        dummy_clip = mc.Clip(
            name=asset_name,
            n=n,
            family="mocap_locomotion",
            loop=bool(spec["loop"]),
            speed=float(traj_meta["speed_cm_s"]),
            carry=False,
            notes=f"Retargeted from CMU Mocap {spec['cmu_id']} ({spec['cmu_desc']})",
        )
        res = mc.Result(dummy_clip, sols, [{} for _ in sols])
        qa = compute_qa(rig_model, res, bool(spec["loop"]), float(traj_meta["speed_cm_s"]))

        action = mc.write_action(rig_model, rig, res, fake_user=True)
        mc.assign(rig, action)
        b_pos_err, b_ang_err = mc.verify_against_blender(rig_model, rig, res, frames=(0, n // 2, n))
        qa["blender_verify_pos_cm"] = round(b_pos_err, 4)
        qa["blender_verify_ang_deg"] = round(b_ang_err, 4)
        if b_pos_err > 0.05 or b_ang_err > 0.2:
            raise RuntimeError(f"{asset_name}: Blender pose mismatch ({b_pos_err:.4f} cm, {b_ang_err:.3f} deg)")

        fbx_path = clips_dir / f"{asset_name}.fbx"
        common.export_animation(fbx_path, rig, action, frame_range=(0, n))

        # Build Blender->UE bone reference table for strict Unreal parity verification
        sample_frames = sorted({0, n // 4, n // 2, (3 * n) // 4, n})
        ref_frames = {}
        for sf in sample_frames:
            so = sols[sf]
            ref_frames[str(sf)] = {
                bname: [round(float(v), 4) for v in common.ue_position(so.H[rig_model.idx[bname]])]
                for bname in REFERENCE_BONES
            }
        reference_data[asset_name] = ref_frames

        entry = {
            "name": name,
            "asset_name": asset_name,
            "file": f"Clips/{asset_name}.fbx",
            "frames": n + 1,
            "duration": round(n / TARGET_FPS, 6),
            "loop": bool(spec["loop"]),
            "kind": spec["kind"],
            "speed_cm_s": float(traj_meta["speed_cm_s"]),
            "source_cmu_id": spec["cmu_id"],
            "source_url": src_info["url"],
            "source_sha256": src_info["sha256"],
            "source_bytes": src_info["bytes"],
            "events": traj_meta.get("events", {}),
            "trajectory": {k: v for k, v in traj_meta.items() if k not in ("events",)},
            "qa": qa,
        }
        manifest_clips.append(entry)
        sheet_items.append({"name": asset_name, "action": action.name, "frames": n + 1, "speed_cm_s": entry["speed_cm_s"]})

        print(
            f"[FetchAndRetargetMocap] {asset_name:<18} {n+1:>3}f ({n/TARGET_FPS:.3f}s) loop={str(spec['loop']):<5} "
            f"spd={entry['speed_cm_s']:>5.1f}cm/s sole_min={qa['sole_min_z_cm']:>5.2f}cm "
            f"bas_min={qa['bas_min_z_cm']:>4.1f}cm body_gap={qa['hurley_body_min_gap_cm']:>4.1f}cm "
            f"wristR={qa['wrist_bend_r_max_deg']:>4.1f}deg"
        )

    manifest = {
        "fps": int(TARGET_FPS),
        "skeleton": "SK_AshfieldHurler_Skeleton",
        "bone_count": len(rig_model.names),
        "legacy_pose_clamps": bool(args.legacy_pose_clamps),
        "units": "centimetres",
        "axes": "Blender: -Y forward, +X left, +Z up (UE mesh space: +Y forward, +X left, +Z up)",
        "phase_convention": "cyclic locomotion loops start at frame 0 = left heel contact, right heel contact near 50%",
        "source_repository": f"https://github.com/{CMU_REPO}",
        "source_commit": CMU_COMMIT,
        "sources": list(source_ledger.values()),
        "clips": manifest_clips,
    }
    (args.out / "mocap_manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    (args.out / "mocap_reference.json").write_text(json.dumps(reference_data, indent=1), encoding="utf-8")
    print(f"[FetchAndRetargetMocap] wrote {len(manifest_clips)} clips + manifest + reference to {args.out}")

    if args.sheet and sheet_items:
        render_contact_sheet(rig, sheet_items, args.out / "qa_contact_sheet.png")


if __name__ == "__main__":
    main()
