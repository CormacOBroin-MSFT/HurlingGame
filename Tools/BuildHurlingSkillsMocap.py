"""Build 31 real 120 Hz CMU optical-mocap directional hurling skill clips via Blender 4.5.17.

Combines real human sports biomechanics from pinned CMU Graphics Lab Motion Capture BVH takes
(``una-dinosauria/cmu-mocap`` @ ``09a07f54f3bbb58797325f009282d0b2048a2871``, unrestricted commercial licence)
with Ashfield's Analytic Two-Hand Hurley Lock-Grip & Bas-Intercept Solver.

Run headless inside Blender 4.5.17 with ``Art/AshfieldHurlerRig.blend``:

    blender --background --python-exit-code 1 Art/AshfieldHurlerRig.blend --python Tools/BuildHurlingSkillsMocap.py -- \
        --out Saved/Fleet/F1B [--sheet]

Produces:
* ``<out>/bvh/*.bvh``                                 cached source CMU BVH takes (SHA-256 verified)
* ``<out>/Clips/A_Skill_*.fbx``                       31 in-place 60 fps FBX clips on 59-bone ``SK_AshfieldHurler``
* ``<out>/skills_manifest.json``                      clip metadata, events, QA metrics, CMU SHA-256 source ledger
* ``<out>/skills_reference.json``                     UE mesh-space bone positions for strict < 0.10 cm parity check
* ``Content/Ashfield/Data/hurling_skills_chooser.json`` contextual skill chooser manifest (schema_version = 1)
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
import HurlerMotionGait as gait  # noqa: E402
import HurlerMotionLib as lib  # noqa: E402
import HurlerMotionStrike as strike  # noqa: E402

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

# Sagittal reflection matrix S = diag(-1, 1, 1) for exact anatomical X-mirroring.
S_MIRROR_X = np.diag([-1.0, 1.0, 1.0])

# Source CMU takes metadata.
CMU_SOURCES = {
    "02_06": ("002/02_06.bvh", "bend over, scoop up, rise, lift arm"),
    "16_03": ("016/16_03.bvh", "high jump"),
    "16_45": ("016/16_45.bvh", "run/jog (fast steady run)"),
    "64_01": ("064/64_01.bvh", "golf swing"),
    "64_05": ("064/64_05.bvh", "golf swing (steep cut)"),
    "64_26": ("064/64_26.bvh", "picking up ball"),
    "102_18": ("102/102_18.bvh", "FeintLeftMoveRight"),
    "102_20": ("102/102_20.bvh", "FakeShotBreakRight"),
    "102_21": ("102/102_21.bvh", "FakeShotBreakLeft"),
    "124_07": ("124/124_07.bvh", "baseball swing"),
    "124_12": ("124/124_12.bvh", "underhand toss"),
    "141_05": ("141/141_05.bvh", "jump sideways"),
    "141_10": ("141/141_10.bvh", "toss and catch"),
    "141_11": ("141/141_11.bvh", "throw and catch"),
    "143_20": ("143/143_20.bvh", "catch and throw"),
    "144_07": ("144/144_07.bvh", "left blocks"),
    "144_17": ("144/144_17.bvh", "lunges"),
    "144_22": ("144/144_22.bvh", "reach left"),
    "144_24": ("144/144_24.bvh", "reach right"),
    "144_26": ("144/144_26.bvh", "right blocks"),
}


# --------------------------------------------------------------------------------------------------- download + BVH
def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def ensure_bvh(bvh_dir: Path, cmu_id: str) -> dict:
    rel_path, desc = CMU_SOURCES[cmu_id]
    bvh_dir.mkdir(parents=True, exist_ok=True)
    fname = Path(rel_path).name
    dst = bvh_dir / fname
    url = f"{CMU_RAW_BASE}/{rel_path}"
    if not dst.exists() or dst.stat().st_size < 1024:
        req = urllib.request.Request(url, headers={"User-Agent": "AshfieldHurler-SkillsMocap/1.0"})
        with urllib.request.urlopen(req, timeout=30) as resp:
            dst.write_bytes(resp.read())
    return {
        "cmu_id": cmu_id,
        "description": desc,
        "file": str(dst),
        "filename": fname,
        "url": url,
        "bytes": dst.stat().st_size,
        "sha256": sha256_file(dst),
        "commit": CMU_COMMIT,
    }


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
        names, parents, offsets, ch_list = [], [], [], []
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
                stack.append(-(stack[-1] + 100))
            elif parts[0] == "OFFSET":
                vec = np.array([float(parts[1]), float(parts[2]), float(parts[3])], dtype=float)
                if stack[-1] >= 0:
                    offsets[stack[-1]] = vec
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
        self.ch_list = ch_list
        self.ch_slices = []
        col = 0
        for ch in ch_list:
            self.ch_slices.append((col, ch))
            col += len(ch)

        # Precompute L/R swap map for exact anatomical X-mirroring.
        self.mirror_idx = list(range(len(names)))
        for k, nm in enumerate(names):
            if nm.startswith("Left"):
                mate = "Right" + nm[4:]
                if mate in self.idx:
                    self.mirror_idx[k] = self.idx[mate]
            elif nm.startswith("Right"):
                mate = "Left" + nm[5:]
                if mate in self.idx:
                    self.mirror_idx[k] = self.idx[mate]
            elif nm.startswith("L"):
                mate = "R" + nm[1:]
                if mate in self.idx:
                    self.mirror_idx[k] = self.idx[mate]
            elif nm.startswith("R"):
                mate = "L" + nm[1:]
                if mate in self.idx:
                    self.mirror_idx[k] = self.idx[mate]

    def eval_fk(self, frames):
        frames = list(frames)
        F = len(frames)
        J = len(self.names)
        pos = np.zeros((F, J, 3), dtype=float)
        rot = np.zeros((F, J, 3, 3), dtype=float)
        M = M_BVH_TO_ASH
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
        pos_ash = np.einsum("ij,fkj->fki", M, pos)
        rot_ash = np.einsum("ij,fkjl,ml->fkim", M, rot, M)
        return pos_ash, rot_ash


# --------------------------------------------------------------------------------------------------- math helpers
def _rotate_z(theta_rad: float) -> np.ndarray:
    c, s = math.cos(theta_rad), math.sin(theta_rad)
    return np.array([[c, -s, 0.0], [s, c, 0.0], [0.0, 0.0, 1.0]], dtype=float)


def _gaussian_smooth(arr: np.ndarray, sigma: float) -> np.ndarray:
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


def _project_so3(mat: np.ndarray) -> np.ndarray:
    u_m, _, vt_m = np.linalg.svd(mat)
    q = u_m @ vt_m
    if np.linalg.det(q) < 0:
        u_m[:, -1] *= -1.0
        q = u_m @ vt_m
    return lib.quat_to_mat(lib.mat_to_quat(q))


def _resample_pos_delta(pos: np.ndarray, deltas: np.ndarray, out_n: int, cyclic: bool = False):
    """Resample (F_in, J, 3) positions and (F_in, J, 3, 3) SO(3) deltas onto out_n + 1 frames."""
    src_n = len(pos) - 1
    out_pos = np.zeros((out_n + 1, pos.shape[1], 3), dtype=float)
    out_del = np.zeros((out_n + 1, deltas.shape[1], 3, 3), dtype=float)
    for f in range(out_n + 1):
        u = (f / max(1, out_n)) * src_n
        i0 = min(int(math.floor(u)), src_n)
        i1 = (i0 + 1) % src_n if (cyclic and i0 == src_n) else min(i0 + 1, src_n)
        a = u - i0
        out_pos[f] = (1.0 - a) * pos[i0] + a * pos[i1]
        for j in range(deltas.shape[1]):
            out_del[f, j] = lib.rot_slerp(deltas[i0, j], deltas[i1, j], a) if a > 1e-9 else deltas[i0, j]
    return out_pos, out_del


def _smoothstep(x: float) -> float:
    x = max(0.0, min(1.0, float(x)))
    return x * x * (3.0 - 2.0 * x)


def _clamp_pitch(d_mat: np.ndarray, max_deg: float = 42.0, damp: float = 0.55) -> np.ndarray:
    up_v = d_mat @ np.array([0.0, 0.0, 1.0])
    ang = math.degrees(math.acos(float(np.clip(up_v[2], -1.0, 1.0))))
    if ang > max_deg:
        excess = (ang - max_deg) * damp
        axis = lib.unit(np.cross(up_v, np.array([0.0, 0.0, 1.0])))
        return lib.axis_angle(axis, math.radians(excess)) @ d_mat
    return d_mat


# --------------------------------------------------------------------------------------------------- trajectory extraction
class BVHCache:
    """Caches parsed BVH + Ashfield-scaled T-pose and motion world kinematics."""

    def __init__(self, bvh_dir: Path, ash_leg_len: float):
        self.bvh_dir = bvh_dir
        self.ash_leg_len = ash_leg_len
        self._info = {}
        self._data = {}

    def get(self, cmu_id: str):
        if cmu_id not in self._data:
            info = ensure_bvh(self.bvh_dir, cmu_id)
            bvh = BVHData(Path(info["file"]))
            idx = bvh.idx
            bvh_leg = (float(np.linalg.norm(bvh.offsets[idx["LeftLeg"]]))
                       + float(np.linalg.norm(bvh.offsets[idx["LeftFoot"]])))
            scale = self.ash_leg_len / bvh_leg
            # Evaluate frame 0 (T-pose) and all motion frames on demand
            t_pos, t_rot = bvh.eval_fk([0])
            self._info[cmu_id] = info
            self._data[cmu_id] = (bvh, scale, t_pos[0] * scale, t_rot[0])
        return self._data[cmu_id], self._info[cmu_id]

    def extract_window(self, cmu_id: str, w0: int, w1: int, out_n: int, *,
                       mirror: bool = False,
                       align_mode: str = "mean_facing",
                       align_frame_frac: float = 0.5,
                       align_yaw_offset_deg: float = 0.0,
                       yaw_compress: float = 1.0,
                       root_mode: str = "center_origin",
                       keep_xy_frac: float = 0.35,
                       cyclic: bool = False,
                       gait_cycle_shift: int = 0):
        """Extract scaled Ashfield positions & T-pose world deltas for [w0..w1] (0-based motion frames).

        Returns dict with:
            bvh, pos (out_n+1, J, 3), deltas (out_n+1, J, 3, 3), tpose_pos, scale, hip_x_corr, meta
        """
        (bvh, scale, tpose_pos, tpose_rot), info = self.get(cmu_id)
        idx = bvh.idx
        # Evaluate frame 0 (T-pose) and motion frames (1-based in bvh.raw)
        raw_frames = list(range(w0 + 1, w1 + 2))
        pos_raw, rot_raw = bvh.eval_fk(raw_frames)
        pos = pos_raw * scale
        # World delta from BVH T-pose: D(f, j) = R(f, j) @ R_tpose(j).T
        deltas = np.einsum("fkij,klj->fkil", rot_raw, tpose_rot)

        F = len(pos)
        hips = pos[:, idx["Hips"]]

        # Determine alignment yaw so actor's target / facing direction maps to Ashfield forward (0, -1).
        def facing_dir_at(k_slice):
            lv = pos[k_slice, idx["LeftUpLeg"], :2] - pos[k_slice, idx["RightUpLeg"], :2]
            ml = lib.unit(np.mean(lv, axis=0))
            return lib.unit(np.array([ml[1], -ml[0]]))

        if align_mode == "travel":
            disp = hips[-1, :2] - hips[0, :2]
            if np.linalg.norm(disp) < 10.0:
                u_fwd = facing_dir_at(slice(0, F))
            else:
                u_fwd = lib.unit(disp)
        elif align_mode == "init_travel":
            k1 = min(F - 1, max(8, F // 4))
            disp = hips[k1, :2] - hips[0, :2]
            u_fwd = lib.unit(disp) if np.linalg.norm(disp) > 10.0 else facing_dir_at(slice(0, k1 + 1))
        elif align_mode == "frame_facing":
            kf = min(F - 1, max(0, int(round(align_frame_frac * (F - 1)))))
            k0 = max(0, kf - 4)
            k1 = min(F, kf + 5)
            u_fwd = facing_dir_at(slice(k0, k1))
        else:  # mean_facing
            u_fwd = facing_dir_at(slice(0, F))

        # Rotation R_align mapping u_fwd -> (0, -1), plus optional yaw offset (deg, + = CCW / left)
        R_align = np.array([
            [-u_fwd[1],  u_fwd[0], 0.0],
            [-u_fwd[0], -u_fwd[1], 0.0],
            [      0.0,       0.0, 1.0],
        ], dtype=float)
        if abs(align_yaw_offset_deg) > 1e-6:
            R_align = _rotate_z(math.radians(align_yaw_offset_deg)) @ R_align

        pos = np.einsum("ij,fkj->fki", R_align, pos)
        deltas = np.einsum("ij,fkjl->fkil", R_align, deltas)

        # Optional per-frame whole-body yaw compression (for baseball/golf takes where actor starts ~90 deg sideways).
        # Rotating pelvis + spine + legs rigidly about Z preserves 100% of hip-shoulder X-factor separation & footwork!
        if abs(yaw_compress - 1.0) > 1e-4:
            lv = pos[:, idx["LeftUpLeg"], :2] - pos[:, idx["RightUpLeg"], :2]
            pel_yaws = np.unwrap(np.arctan2(lv[:, 1], lv[:, 0]))
            ref_k = min(F - 1, max(0, int(round(align_frame_frac * (F - 1)))))
            ref_yaw = float(pel_yaws[ref_k])
            for f in range(F):
                dy = (float(pel_yaws[f]) - ref_yaw) * (yaw_compress - 1.0)
                Rz = _rotate_z(dy)
                pivot = pos[f, idx["Hips"]].copy()
                pos[f] = (pos[f] - pivot) @ Rz.T + pivot
                deltas[f] = np.einsum("ij,kjl->kil", Rz, deltas[f])

        # Root planar trajectory handling (always in-place for Unreal, preserving authentic weight shift / sway).
        hips_xy = pos[:, idx["Hips"], :2].copy()
        if root_mode == "treadmill_linear":
            h0_xy, h1_xy = hips_xy[0], hips_xy[-1]
            ts = np.linspace(0.0, 1.0, F)[:, None]
            belt = h0_xy[None, :] + ts * (h1_xy - h0_xy)[None, :]
            pos[:, :, :2] -= belt[:, None, :]
            pos[:, :, 0] -= float(np.mean(pos[:-1, idx["Hips"], 0]))
        elif root_mode == "treadmill_smooth":
            # Keep local lateral juke/sway & surge by removing a heavy low-pass smoothed planar hip path
            smooth_xy = _gaussian_smooth(hips_xy, sigma=max(8.0, F * 0.14))
            # Keep a bounded fraction of smooth excursion around clip mean for authentic lean/juke
            mean_xy = np.mean(smooth_xy, axis=0)
            remove_xy = smooth_xy - keep_xy_frac * (smooth_xy - mean_xy[None, :])
            pos[:, :, :2] -= remove_xy[:, None, :]
            # Recenter mean XY to 0
            pos[:, :, :2] -= np.mean(pos[:, idx["Hips"], :2], axis=0)[None, None, :]
        elif root_mode == "keep_lateral_dive":
            # Keep genuine sideways dive shift (clamped cleanly to +-28 cm) and zero forward drift
            mean_xy = np.mean(hips_xy, axis=0)
            pos[:, :, :2] -= mean_xy[None, None, :]
            h_xy = pos[:, idx["Hips"], :2]
            pos[:, :, 0] -= (1.0 - keep_xy_frac) * h_xy[:, None, 0]
            pos[:, :, 1] -= 0.75 * h_xy[:, None, 1]
        else:  # center_origin
            foot_mid = 0.5 * (pos[:, idx["LeftFoot"], :2] + pos[:, idx["RightFoot"], :2])
            origin_xy = np.mean(foot_mid, axis=0)
            pos[:, :, :2] -= origin_xy[None, None, :]
            # Damp excessive (>22 cm) horizontal drift so in-place animations stay centered over capsule
            hx = pos[:, idx["Hips"], 0]
            hy = pos[:, idx["Hips"], 1]
            pos[:, :, 0] -= (1.0 - keep_xy_frac) * (hx - np.mean(hx))[:, None]
            pos[:, :, 1] -= (1.0 - keep_xy_frac) * (hy - np.mean(hy))[:, None]

        # Circular phase shift AFTER treadmill belt removal (keeps cyclic loop exact & centered at origin!)
        if gait_cycle_shift != 0:
            body_p = np.roll(pos[:-1], -gait_cycle_shift, axis=0)
            body_d = np.roll(deltas[:-1], -gait_cycle_shift, axis=0)
            pos = np.concatenate([body_p, body_p[:1]], axis=0)
            deltas = np.concatenate([body_d, body_d[:1]], axis=0)

        # Exact anatomical X-mirroring: swap L/R joints, reflect X positions, conjugate world deltas by S_MIRROR_X!
        if mirror:
            m_idx = bvh.mirror_idx
            pos = np.einsum("ij,fkj->fki", S_MIRROR_X, pos[:, m_idx])
            deltas = np.einsum("ij,fkjl,lm->fkim", S_MIRROR_X, deltas[:, m_idx], S_MIRROR_X)

        pos_60, del_60 = _resample_pos_delta(pos, deltas, out_n, cyclic=cyclic)
        return {
            "bvh": bvh,
            "pos": pos_60,
            "deltas": del_60,
            "tpose_pos": tpose_pos,
            "scale": scale,
            "info": info,
            "src_window": [int(w0), int(w1)],
            "mirrored": bool(mirror),
        }


# --------------------------------------------------------------------------------------------------- hybrid body solver
def _solve_body_frame(r: lib.RigModel, traj: dict, f: int, global_z_shift: float, *,
                      run_traj: dict = None,
                      foot_z_lifts: dict = None,
                      pel_offset: np.ndarray = None,
                      extra_pel_rot: np.ndarray = None,
                      extra_spine_rot: np.ndarray = None,
                      head_look_euler: tuple = None,
                      head_level_blend: float = 0.40,
                      max_spine_pitch_deg: float = 42.0,
                      run_pel_yaw_blend: float = 0.45):
    """Solve pelvis, spine_01..03, neck, head, and legs directly from CMU mocap onto Ashfield RigModel.

    When ``run_traj`` is provided, lower-body legs and running bounce come from ``run_traj`` (e.g. CMU 16_45 Run)
    while real 3D spine-over-pelvis twist/stoop comes from ``traj`` (e.g. CMU 124_07 Swing or 64_26 Pickup).
    """
    ix = r.idx
    st = lib._State(r)
    st.place_local(ix["root"], np.eye(3))

    leg_src = run_traj if run_traj is not None else traj
    l_bvh, l_idx = leg_src["bvh"], leg_src["bvh"].idx
    u_bvh, u_idx = traj["bvh"], traj["bvh"].idx

    # Hip-width correction for the leg source skeleton
    hip_x_corr = {}
    for side, b_up in (("l", "LeftUpLeg"), ("r", "RightUpLeg")):
        ash_hx = float(r.head0[ix[f"thigh_{side}"], 0] - r.head0[ix["pelvis"], 0])
        bvh_hx = float(leg_src["tpose_pos"][l_idx[b_up], 0] - leg_src["tpose_pos"][l_idx["Hips"], 0])
        hip_x_corr[side] = ash_hx - bvh_hx

    d_pel_leg = leg_src["deltas"][f, l_idx["Hips"]]
    d_pel_up = traj["deltas"][f, u_idx["Hips"]]
    if run_traj is not None:
        d_pel = lib.rot_slerp(d_pel_leg, d_pel_up, run_pel_yaw_blend)
    else:
        d_pel = d_pel_up
    if extra_pel_rot is not None:
        d_pel = extra_pel_rot @ d_pel

    pel_pos = leg_src["pos"][f, l_idx["Hips"]].copy()
    pel_pos[2] += global_z_shift
    if pel_offset is not None:
        pel_pos = pel_pos + pel_offset

    pb = ix["pelvis"]
    wr, hr = st.parent_frame(pb)
    st.loc[pb] = r.Rel[pb].T @ (wr.T @ (pel_pos - hr) - r.off[pb])
    st.place(pb, d_pel @ r.R0[pb])
    st.H[pb] = pel_pos

    # Spine chain: preserve exact real mocap spine-over-pelvis coil/stoop!
    rel_s1 = d_pel_up.T @ traj["deltas"][f, u_idx["LowerBack"]]
    rel_s2 = d_pel_up.T @ traj["deltas"][f, u_idx["Spine"]]
    rel_s3 = d_pel_up.T @ traj["deltas"][f, u_idx["Spine1"]]
    d_s1 = _clamp_pitch(d_pel @ rel_s1, max_spine_pitch_deg, 0.45)
    d_s2 = _clamp_pitch(d_pel @ rel_s2, max_spine_pitch_deg + 4.0, 0.45)
    d_s3 = _clamp_pitch(d_pel @ rel_s3, max_spine_pitch_deg + 6.0, 0.45)
    if extra_spine_rot is not None:
        d_s1 = lib.rot_scale(extra_spine_rot, 0.25) @ d_s1
        d_s2 = lib.rot_scale(extra_spine_rot, 0.60) @ d_s2
        d_s3 = extra_spine_rot @ d_s3
    st.place(ix["spine_01"], d_s1 @ r.R0[ix["spine_01"]])
    st.place(ix["spine_02"], d_s2 @ r.R0[ix["spine_02"]])
    st.place(ix["spine_03"], d_s3 @ r.R0[ix["spine_03"]])

    # Neck & head
    d_head_raw = d_pel @ (d_pel_up.T @ traj["deltas"][f, u_idx["Head"]])
    if head_look_euler is not None:
        d_target_head = lib.euler(*head_look_euler)
        d_head = lib.rot_slerp(d_head_raw, d_target_head, 0.65)
    else:
        fwd_c = d_s3 @ np.array([0.0, -1.0, 0.0])
        yaw_c = math.atan2(fwd_c[0], -fwd_c[1])
        d_level = _rotate_z(yaw_c)
        d_head = lib.rot_slerp(d_head_raw, d_level, head_level_blend)
    d_neck = lib.rot_slerp(d_s3, d_head, 0.45)
    st.place(ix["neck"], d_neck @ r.R0[ix["neck"]])
    st.place(ix["head"], d_head @ r.R0[ix["head"]])

    # Legs from leg_src (real mocap ankle targets + knee poles + foot/toe delta)
    for side, b_up, b_lo, b_ft, b_toe in (
        ("l", "LeftUpLeg", "LeftLeg", "LeftFoot", "LeftToeBase"),
        ("r", "RightUpLeg", "RightLeg", "RightFoot", "RightToeBase"),
    ):
        thigh, calf, foot, ball = (ix[f"{n}_{side}"] for n in ("thigh", "calf", "foot", "ball"))
        hip_w = st.head_of(thigh)

        bvh_ank_rel = leg_src["pos"][f, l_idx[b_ft]] - leg_src["pos"][f, l_idx["Hips"]]
        ankle_target = pel_pos + bvh_ank_rel
        # When crouching (pel_offset[2] < 0), keep ankles anchored on the turf so knees bend naturally!
        if pel_offset is not None and pel_offset[2] < 0.0:
            ankle_target[2] -= pel_offset[2]
        pel_left = d_pel @ np.array([1.0, 0.0, 0.0])
        ankle_target = ankle_target + pel_left * (0.65 * hip_x_corr[side])
        if foot_z_lifts and side in foot_z_lifts:
            ankle_target[2] += foot_z_lifts[side]

        bvh_hip_p = leg_src["pos"][f, l_idx[b_up]]
        bvh_knee_p = leg_src["pos"][f, l_idx[b_lo]]
        bvh_foot_p = leg_src["pos"][f, l_idx[b_ft]]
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

        d_ft = leg_src["deltas"][f, l_idx[b_ft]]
        d_toe = leg_src["deltas"][f, l_idx[b_toe]]
        if extra_pel_rot is not None:
            d_ft = extra_pel_rot @ d_ft
            d_toe = extra_pel_rot @ d_toe
        st.place(foot, d_ft @ r.R0[foot])
        st.place(ball, d_toe @ r.R0[ball])

    return st


def solve_mocap_body_sequence(r: lib.RigModel, traj: dict, *,
                              run_traj: dict = None,
                              pel_offsets: np.ndarray = None,
                              extra_pel_rots: list = None,
                              extra_spine_rots: list = None,
                              head_looks: list = None,
                              foot_extra_lifts: list = None,
                              head_level_blend: float = 0.40,
                              max_spine_pitch_deg: float = 42.0,
                              floor_percentile: float = 8.0,
                              run_pel_yaw_blend: float = 0.45):
    """Two-pass mocap lower/core body solver guaranteeing zero boot-sole penetration on every frame."""
    ix = r.idx
    leg_src = run_traj if run_traj is not None else traj
    F = len(traj["pos"])
    tpose_pel_z = float(leg_src["tpose_pos"][leg_src["bvh"].idx["Hips"], 2])
    base_z_shift = float(r.head0[ix["pelvis"], 2]) - tpose_pel_z

    def _call(f, z_shift, lifts=None):
        l_map = dict(foot_extra_lifts[f]) if (foot_extra_lifts is not None and foot_extra_lifts[f]) else {}
        if lifts:
            for k, v in lifts.items():
                l_map[k] = l_map.get(k, 0.0) + v
        return _solve_body_frame(
            r, traj, f, z_shift,
            run_traj=run_traj,
            foot_z_lifts=l_map or None,
            pel_offset=pel_offsets[f] if pel_offsets is not None else None,
            extra_pel_rot=extra_pel_rots[f] if extra_pel_rots is not None else None,
            extra_spine_rot=extra_spine_rots[f] if extra_spine_rots is not None else None,
            head_look_euler=head_looks[f] if head_looks is not None else None,
            head_level_blend=head_level_blend,
            max_spine_pitch_deg=max_spine_pitch_deg,
            run_pel_yaw_blend=run_pel_yaw_blend,
        )

    # Pass 1: measure ground plane offset across stance frames
    z_mins = []
    for f in range(F):
        st = _call(f, base_z_shift)
        sol_tmp = lib.Solution()
        sol_tmp.W, sol_tmp.H = st.W, st.H
        zm = min(
            min(p[2] for p in mc.sole_points(r, sol_tmp, "l").values()),
            min(p[2] for p in mc.sole_points(r, sol_tmp, "r").values()),
        )
        z_mins.append(zm)
    floor_ref = float(np.percentile(z_mins, floor_percentile))
    global_z_shift = base_z_shift - floor_ref + 0.25

    # Pass 2: solve with exact per-foot zero-penetration guard
    body_states = []
    for f in range(F):
        lifts = {}
        st = _call(f, global_z_shift)
        for _ in range(3):
            sol_tmp = lib.Solution()
            sol_tmp.W, sol_tmp.H = st.W, st.H
            changed = False
            for side in ("l", "r"):
                low = min(p[2] for p in mc.sole_points(r, sol_tmp, side).values())
                if low < 0.05:
                    lifts[side] = lifts.get(side, 0.0) + (0.10 - low)
                    changed = True
            if not changed:
                break
            st = _call(f, global_z_shift, lifts)
        # If a deeply dipped crouch still lets a sole kiss < 0.02 (due to ankle pitch), nudge pelvis Z upward slightly
        sol_tmp = lib.Solution()
        sol_tmp.W, sol_tmp.H = st.W, st.H
        low_all = min(
            min(p[2] for p in mc.sole_points(r, sol_tmp, "l").values()),
            min(p[2] for p in mc.sole_points(r, sol_tmp, "r").values()),
        )
        if low_all < 0.02:
            st = _call(f, global_z_shift + (0.08 - low_all), lifts)
        body_states.append(st)
    return body_states


def chest_xforms_from_bodies(r: lib.RigModel, body_states: list):
    s3 = r.idx["spine_03"]
    out = []
    for st in body_states:
        p3 = st.W[s3] @ r.R0[s3].T
        t3 = st.H[s3] - p3 @ r.head0[s3]
        out.append((p3, t3))
    return out


# --------------------------------------------------------------------------------------------------- analytic arm/hurley solver
def solve_arms_on_body(r: lib.RigModel, body_st: lib._State, arm_pose: dict, *,
                       finalize_so3: bool = True, arms_only: bool = False) -> lib.Solution:
    """Apply analytic two-bone arm IK, locked two-hand hurley grip, and finger poses on top of a mocap body state."""
    ix = r.idx
    st = lib._State(r)
    st.W = body_st.W.copy()
    st.H = body_st.H.copy()
    st.Q = body_st.Q.copy()
    st.done = body_st.done.copy()
    st.loc = body_st.loc.copy()

    s3 = ix["spine_03"]
    p3 = st.W[s3] @ r.R0[s3].T
    t_chest = st.H[s3] - p3 @ r.head0[s3]

    err = {}
    targets = {}

    # Right hand: hurley grip frame
    g_pos = np.asarray(arm_pose["rh_pos"], float)
    h_dir, f_dir = lib.orthonormal(arm_pose["rh_h"], arm_pose["rh_f"])
    o_t = np.column_stack([np.cross(f_dir, h_dir), f_dir, h_dir])
    rh = {"grip": g_pos, "O": o_t}
    targets["hurley_grip"] = g_pos
    targets["hurley_O"] = o_t

    # Helper for FK left arm if lh_ik < 1
    def _fk_left(larm_cfg):
        arm = r.arm_rest["l"]
        _, _, r_sh, r_f = r.arm_rigid("l", *larm_cfg)
        return p3 @ (r_sh @ arm["u0"]), p3 @ (r_f @ arm["f0"]), p3 @ (r_sh @ arm["n0"]), p3 @ r_f @ r.R0[ix["hand_l"]]

    for side in ("r", "l"):
        s = 1.0 if side == "l" else -1.0
        cl, up, lo, hd = (ix[f"{n}_{side}"] for n in ("clavicle", "upperarm", "lowerarm", "hand"))
        w_cl0 = p3 @ r.R0[cl]
        h_cl = st.H[s3] + st.W[s3] @ r.off[cl]
        s_neutral = h_cl + w_cl0 @ r.off[up]

        if side == "r":
            w_hand = o_t @ r.hurley_C.T
            wrist = g_pos - w_hand @ r.hurley_o
            reach_dir = wrist - s_neutral
            mode_ik, fk = True, None
        else:
            ik_w = float(arm_pose.get("lh_ik", 1.0))
            larm_cfg = arm_pose.get("larm", (8.0, -24.0, 0.0, 12.0))
            fk = _fk_left(larm_cfg)
            mode_ik = ik_w > 1e-6
            if mode_ik:
                pos = np.asarray(arm_pose["lh_pos"], float)
                n_t, a_t = lib.orthonormal(arm_pose["lh_n"], arm_pose["lh_a"])
                lock_w = float(arm_pose.get("lh_handle", 0.0))
                if lock_w > 1e-6:
                    zl = float(arm_pose.get("lh_grip_z", lib.HURLEY_LEFT_GRIP))
                    mirror_v = np.array([-1.0, 1.0, 1.0])
                    shaft = o_t[:, 2]
                    grip_roll = lib.axis_angle(shaft, math.radians(float(arm_pose.get("lh_grip_roll", 0.0))))
                    ta = grip_roll @ o_t @ (mirror_v * r.palm_in_hurley["a"])
                    cant = lib.axis_angle(np.cross(ta, shaft), math.radians(14.0))
                    ta = cant @ ta
                    tn = cant @ grip_roll @ o_t @ (mirror_v * r.palm_in_hurley["n"])
                    centre = g_pos + shaft * zl - tn * lib.GRIP_DEPTH
                    hpos = centre + tn * lib.BALL_OFFSET
                    pos = pos * (1.0 - lock_w) + hpos * lock_w
                    if lock_w < 1.0:
                        src_b = np.column_stack([np.cross(a_t, n_t), a_t, n_t])
                        dst_b = np.column_stack([np.cross(ta, tn), ta, tn])
                        palm_b = lib.rot_slerp(src_b, dst_b, lock_w)
                        n_t, a_t = palm_b[:, 2], palm_b[:, 1]
                    else:
                        n_t, a_t = tn, ta
                pal = r.palm["l"]
                basis_t = np.column_stack([np.cross(n_t, a_t), a_t, n_t])
                basis_0 = np.column_stack([pal["t"], pal["a"], pal["n"]])
                rot_p = basis_t @ basis_0.T
                w_hand_ik = rot_p @ r.R0[hd]
                centre_l = pos - n_t * lib.BALL_OFFSET
                wrist_ik = centre_l - rot_p @ (pal["c"] - r.head0[hd])
                targets["left_ball"] = pos
                reach_dir = wrist_ik - s_neutral
            else:
                reach_dir = fk[0] * r.l_upper + fk[1] * r.l_fore

        rc = p3.T @ lib.unit(reach_dir)
        up_deg = min(22.0, max(0.0, 35.0 * (rc[2] + 0.3)))
        fwd_deg = min(16.0, max(-6.0, 22.0 * (-rc[1] - 0.35) + 10.0 * max(0.0, -s * rc[0] - 0.1)))
        manual = arm_pose.get(f"clav_{side}", (0.0, 0.0))
        up_deg += float(manual[0])
        fwd_deg += float(manual[1])
        st.place(cl, p3 @ lib.rz(-s * fwd_deg) @ lib.ry(-s * up_deg) @ r.R0[cl])
        shoulder = st.head_of(up)

        pole = arm_pose.get(f"{side}pole")
        if pole is None and f"{side}pole_c" in arm_pose:
            pole = p3 @ lib.unit(np.asarray(arm_pose[f"{side}pole_c"], float))
        if pole is None:
            pole = p3 @ np.array([s * 0.48, 0.60, -0.64])

        if side == "l" and not mode_ik:
            st.place(up, lib.frame_from(fk[0], fk[2], r.s_local["upperarm_l"]))
            st.place(lo, lib.frame_from(fk[1], fk[2], r.s_local["lowerarm_l"]))
            st.place(hd, fk[3])
            err["lh"] = 0.0
        else:
            if side == "l":
                ik_w = float(arm_pose.get("lh_ik", 1.0))
                wrist_fk = shoulder + fk[0] * r.l_upper + fk[1] * r.l_fore
                pole_fk = (fk[0] * r.l_upper) - lib.unit(wrist_fk - shoulder) * float(
                    (fk[0] * r.l_upper) @ lib.unit(wrist_fk - shoulder)
                )
                wrist = wrist_fk * (1.0 - ik_w) + wrist_ik * ik_w
                w_hand = lib.rot_slerp(fk[3], w_hand_ik, ik_w)
                if ik_w < 1.0 and np.linalg.norm(pole_fk) > 1e-4:
                    pole = lib.unit(lib.unit(pole_fk) * (1.0 - ik_w) + lib.unit(pole) * ik_w)
            swivel = float(arm_pose.get(f"{side}_wrist_swivel", 0.0))
            if swivel > 0.0:
                axis = lib.unit(wrist - shoulder)
                reference = lib.unit(pole - axis * float(pole @ axis))
                want = axis * float(w_hand[:, 1] @ axis) - w_hand[:, 1]
                if np.linalg.norm(want) > 1e-6:
                    turn = float(reference @ np.cross(lib.unit(want), axis))
                    pole = lib.axis_angle(axis, turn * swivel) @ reference
            t_u, f_l, h_e, _, reached = lib.two_bone(shoulder, wrist, pole, r.l_upper, r.l_fore)
            st.place(up, lib.frame_from(t_u, h_e, r.s_local[f"upperarm_{side}"]))
            w_lo0 = lib.frame_from(f_l, h_e, r.s_local[f"lowerarm_{side}"])
            q_hand = r.Rel[hd].T @ w_lo0.T @ w_hand
            tw = max(-1.2, min(1.2, lib.twist_about_y(q_hand)))
            st.place(lo, w_lo0 @ lib.axis_angle([0.0, 1.0, 0.0], 0.5 * tw))
            st.place(hd, w_hand)
            err["rh" if side == "r" else "lh"] = float(np.linalg.norm(reached - wrist))

        if not arms_only:
            curl = arm_pose.get(f"fing_{side}", (1.0,) * 5 if side == "r" else (0.25,) * 5)
            style = float(arm_pose.get(f"fing_{side}_style", 0.0))
            for fi, finger in enumerate(lib.FINGER_NAMES):
                for link in (1, 2, 3):
                    fname = f"{finger}_{link:02}_{side}"
                    fb = ix[fname]
                    grip_a = lib.FINGER_GRIP[finger][link - 1]
                    cup_a = lib.FINGER_CUP[finger][link - 1]
                    rel_a = lib.FINGER_RELAX[finger][link - 1]
                    opn_a = lib.FINGER_OPEN[finger][link - 1]
                    full = grip_a * (1.0 - min(style, 1.0)) + cup_a * min(style, 1.0)
                    if style > 1.0:
                        full = cup_a * (2.0 - style) + opn_a * (style - 1.0)
                    ang = rel_a + float(curl[fi]) * (full - rel_a)
                    st.place_local(fb, lib.axis_angle(r.finger_axes[fname], math.radians(ang)))

    st.loc[ix["hurley_grip_r"], 1] = float(arm_pose.get("hurley_extension", 0.0))
    if arms_only:
        for name in ("ball_carry_l", "hurley_grip_r", "hurley_bas_r"):
            st.place_local(ix[name], np.eye(3))
    else:
        st.finish()

    if finalize_so3 and not arms_only:
        st_clean = lib._State(r)
        st_clean.loc = st.loc.copy()
        for b in range(r.n):
            st_clean.place_local(b, _project_so3(st.Q[b]))
        st = st_clean

    sol = lib.Solution()
    sol.Q, sol.W, sol.H, sol.loc, sol.err, sol.targets = st.Q, st.W, st.H, st.loc, err, targets
    return sol


def _solve_mocap_left_arm_into_pose(r: lib.RigModel, traj: dict, f: int, body_st: lib._State):
    """Extract natural chest-relative left-hand target from real mocap for running/jostle/solo clips."""
    bvh, bidx = traj["bvh"], traj["bvh"].idx
    ix = r.idx
    s3 = ix["spine_03"]
    p3 = body_st.W[s3] @ r.R0[s3].T
    t_chest = body_st.H[s3] - p3 @ r.head0[s3]
    sh_l = body_st.head_of(ix["upperarm_l"])
    bvh_arm = (float(np.linalg.norm(bvh.offsets[bidx["LeftForeArm"]]))
               + float(np.linalg.norm(bvh.offsets[bidx["LeftHand"]]))) * traj["scale"]
    arm_scale = (r.l_upper + r.l_fore) / max(bvh_arm, 1e-3)
    wrist_w = sh_l + arm_scale * (traj["pos"][f, bidx["LeftHand"]] - traj["pos"][f, bidx["LeftArm"]])
    wl_c = p3.T @ (wrist_w - t_chest)
    if 90.0 < wl_c[2] < 158.0 and -22.0 < wl_c[1] < 16.0 and wl_c[0] < 20.0:
        wl_c[0] = 20.0
    return p3 @ wl_c + t_chest


def _fit_rolls_on_bodies(r: lib.RigModel, body_states: list, arm_poses: list, side: str, contact_f: int):
    """Continuous DP wrist-roll optimizer over a sequence of solved mocap bodies."""
    rolls = np.arange(-180, 180, 12, dtype=float)
    step = (rolls[:, None] - rolls[None, :] + 180) % 360 - 180
    transition = np.where(np.abs(step) <= 36, 1.8 * step ** 2, np.inf)
    history = []
    cost = np.zeros(len(rolls))
    for f, (bst, ap) in enumerate(zip(body_states, arm_poses)):
        test = dict(ap)
        scores = []
        for roll in rolls:
            if side == "r":
                test["rh_f"] = mc.roll_face(ap["rh_h"], ap["rh_f"], roll)
            else:
                test["lh_grip_roll"] = roll
            sol = solve_arms_on_body(r, bst, test, finalize_so3=False, arms_only=True)
            bend = mc.wrist_bend(r, sol, side)
            reach = sol.err[f"{side}h"]
            elbow = mc.joint_flex(r, sol, f"upperarm_{side}", f"lowerarm_{side}")
            scores.append(bend ** 2 + 120.0 * reach ** 2 + 5.0 * max(elbow - 130.0, 0.0) ** 2 + 0.045 * roll ** 2)
        if side == "r" and f == contact_f:
            scores = np.where(np.abs(rolls) <= 36, scores, np.inf)
        choice = np.argmin(cost[:, None] + transition, axis=0)
        cost = np.asarray(scores) + cost[choice] + transition[choice, np.arange(len(rolls))]
        history.append(choice)
    at = int(cost.argmin())
    track = np.zeros(len(arm_poses))
    for f in reversed(range(len(arm_poses))):
        track[f] = rolls[at]
        at = history[f][at]
    return track


def _enforce_torso_and_ground_clearance(r: lib.RigModel, body_states: list, arm_poses: list, contact_f: int, *,
                                        min_bas_z: float = 3.0, min_torso_ratio: float = 1.05,
                                        min_cage_cm: float = 11.5):
    """Push hurley grip gently outward if shaft nears torso ellipsoid, helmet cage, or turf, then converge reach."""
    ix = r.idx
    chest_idx = ix["spine_03"]
    head_idx = ix["head"]
    centre = np.array([0.0, 0.0, 125.0])
    radii = np.array([17.5, 10.0, 23.0])

    for f, (bst, ap) in enumerate(zip(body_states, arm_poses)):
        ext = float(ap.get("hurley_extension", 0.0))
        lock = float(ap.get("lh_handle", 0.0))
        for _ in range(14):
            sol = solve_arms_on_body(r, bst, ap, finalize_so3=False, arms_only=True)
            g_pos = np.asarray(ap["rh_pos"], float).copy()
            h_dir = lib.unit(ap["rh_h"])
            moved = False

            # 1. Reach convergence (keeps both locked hands strictly within arm reach!)
            if sol.err["rh"] > 0.08:
                fist = sol.H[ix["hand_r"]] + sol.W[ix["hand_r"]] @ r.hurley_o
                g_pos = g_pos + 0.85 * (fist - g_pos)
                moved = True
            if sol.err["lh"] > 0.08:
                delta = sol.H[ix["ball_carry_l"]] - sol.targets["left_ball"]
                if lock >= 0.65:
                    g_pos = g_pos + 0.85 * (delta / lock)
                    moved = True
                elif float(ap.get("lh_ik", 0.0)) >= 0.2:
                    ap["lh_pos"] = np.asarray(ap["lh_pos"], float) + 0.85 * (delta / max(0.2, (1.0 - lock) * float(ap.get("lh_ik", 1.0))))
                    moved = True

            # 2. Rib-cage ellipsoid clearance for shaft [BUTT..TIP] (except exact contact point check still respected)
            grip_w = g_pos + h_dir * ext
            basis = r.R0[chest_idx] @ sol.W[chest_idx].T
            b_c = (basis @ (grip_w - sol.H[chest_idx]) + r.head0[chest_idx] - centre) / radii
            d_c = (basis @ h_dir) / radii
            t_near = float(np.clip(-(b_c @ d_c) / max(float(d_c @ d_c), 1e-8), lib.HURLEY_BUTT, lib.HURLEY_TIP))
            q_c = b_c + d_c * t_near
            ratio = float(np.linalg.norm(q_c))
            if ratio < min_torso_ratio:
                push_c = lib.unit(q_c) if ratio > 1e-4 else np.array([0.0, -1.0, 0.0])
                push_w = basis.T @ (push_c * radii)
                push_w = lib.unit(push_w)
                g_pos = g_pos + push_w * (2.5 * (min_torso_ratio - ratio) + 0.6)
                moved = True

            # 3. Helmet cage clearance
            cage = sol.H[head_idx] + sol.W[head_idx] @ r.R0[head_idx].T @ np.array([0.0, -3.0, 9.0])
            along = float(np.clip(np.dot(cage - grip_w, h_dir), lib.HURLEY_BUTT, lib.HURLEY_TIP))
            closest = grip_w + h_dir * along
            cg_vec = closest - cage
            cg_d = float(np.linalg.norm(cg_vec))
            if cg_d < min_cage_cm:
                away = lib.unit(cg_vec) if cg_d > 1e-4 else np.array([0.0, -1.0, 0.0])
                g_pos = g_pos + away * (min_cage_cm - cg_d + 0.5)
                moved = True

            # 4. Ground clearance for bas tip
            bas_w = grip_w + h_dir * lib.HURLEY_SWEET
            if bas_w[2] < min_bas_z:
                dz = (min_bas_z - bas_w[2]) + 0.4
                if f == contact_f:
                    g_pos[2] += dz
                else:
                    h_dir = lib.unit(h_dir + np.array([0.0, 0.0, dz / max(lib.HURLEY_SWEET, 1.0)]))
                    ap["rh_h"] = h_dir
                    ap["rh_f"] = lib.orthonormal(h_dir, ap["rh_f"])[1]
                moved = True

            ap["rh_pos"] = g_pos
            if not moved:
                break


def _close_loop_so3(r: lib.RigModel, sols: list) -> list:
    """Close frame 0 to frame N smoothly in exact SO(3) tangent space while maintaining sole_min_z >= 0.02 cm."""
    ix = r.idx
    F = len(sols)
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
        sol = lib.Solution()
        sol.Q, sol.W, sol.H, sol.loc, sol.err, sol.targets = st.Q, st.W, st.H, st.loc, {}, {}
        closed.append(sol)

    # Constant scalar pelvis Z lift if closure dipped any sole point < 0.02 cm (preserves exact loop closure!)
    worst_z = min(
        min(
            min(p[2] for p in mc.sole_points(r, s, "l").values()),
            min(p[2] for p in mc.sole_points(r, s, "r").values()),
        )
        for s in closed
    )
    if worst_z < 0.02:
        dz = 0.06 - worst_z
        pel_idx = ix["pelvis"]
        pel_dz_loc = r.R0[pel_idx].T @ np.array([0.0, 0.0, dz])
        rebuilt = []
        for s in closed:
            st = lib._State(r)
            st.loc = s.loc.copy()
            st.loc[pel_idx] += pel_dz_loc
            for b in range(r.n):
                st.place_local(b, _project_so3(s.Q[b]))
            sol = lib.Solution()
            sol.Q, sol.W, sol.H, sol.loc, sol.err, sol.targets = st.Q, st.W, st.H, st.loc, {}, {}
            rebuilt.append(sol)
        closed = rebuilt
    return closed


# --------------------------------------------------------------------------------------------------- overlay builders
def _sample_phase_track(times_norm: list, values: list, n: int, free_ends: bool = False):
    tr = lib.Track()
    for t, v in zip(times_norm, values):
        tr.key(float(t), v)
    return tr.sample(np.linspace(0.0, 1.0, n + 1), free_ends=free_ends)


def build_strike_overlay(r: lib.RigModel, body_states: list, cfg: dict):
    """Overlay analytic two-hand locked hurley grip & bas-intercept arc over real CMU mocap torso/legs."""
    n = len(body_states) - 1
    xf = chest_xforms_from_bodies(r, body_states)
    side = cfg["side"]  # "Right" (strong) or "Left" (weak-side cross-body)
    f_wp, f_c, f_f = cfg["f_wp"], cfg["f_c"], cfg["f_f"]
    f_toss = cfg.get("f_toss")  # None for ground / aerial pull (no toss!)
    always_locked = f_toss is None
    f_lock = 0 if always_locked else (f_wp + 1)
    f_unlock = f_f

    times = [0.0, 0.35 * f_wp / n, 0.70 * f_wp / n, f_wp / n, (f_wp + 0.47 * (f_c - f_wp)) / n,
             f_c / n, (f_c + 0.50 * (f_f - f_c)) / n, f_f / n, (f_f + 0.60 * (n - f_f)) / n, 1.0]
    u_arr = np.linspace(0.0, 1.0, n + 1)

    carry = r.hurley_carry(flex=6, abd=-33, elb=-8, tilt=18)
    cp, ch, cf = carry
    c_bas, c_ang = cfg["contact"]
    c_shaft, _ = strike.shaft_axes(*c_ang)
    contact_grip = np.asarray(c_bas, float) - (lib.HURLEY_SWEET + lib.HURLEY_STRIKE_EXTENSION) * c_shaft

    pos_tr, arc_tr = lib.Track(), lib.Track()
    for i, key in ((3, "W"), (4, "M"), (5, "contact"), (6, "P"), (7, "F")):
        p_k, ang_k = cfg[key]
        pos_tr.key(times[i], contact_grip if i == 5 else p_k)
        arc_tr.key(times[i], ang_k)
    az, el = c_ang
    sgn_sweep = -1.0 if side == "Left" else 1.0
    arc_tr.key(max(times[4] + 1e-3, (f_c - 2) / n), (az - 30.0 * sgn_sweep, el + 10.0))
    arc_tr.key(min(times[6] - 1e-3, (f_c + 2) / n), (az + 36.0 * sgn_sweep, el + 2.0))

    rh_pos = pos_tr.sample(u_arr)
    arc_s = arc_tr.sample(u_arr)
    rh_h = np.zeros((n + 1, 3))
    rh_f = np.zeros((n + 1, 3))
    for i, row in enumerate(arc_s):
        h_v, f_v = strike.shaft_axes(*row)
        rh_h[i] = h_v
        rh_f[i] = -f_v if side == "Left" else f_v

    # Blend smoothly from chest-space carry at clip start/end into world-space swing arc
    for i, (u, (A, t0)) in enumerate(zip(u_arr, xf)):
        if u < times[3] or u > times[7]:
            v = min(1.0, u / max(times[3], 1e-4), (1.0 - u) / max(1.0 - times[7], 1e-4))
            b = _smoothstep(v)
            rh_pos[i] = (1.0 - b) * (A @ cp + t0) + b * rh_pos[i]
            rh_h[i] = lib.unit((1.0 - b) * (A @ ch) + b * rh_h[i])
            rh_f[i] = lib.orthonormal(rh_h[i], (1.0 - b) * (A @ cf) + b * rh_f[i])[1]

    # Elbow poles & clavicle reaches
    if side == "Left":
        r_poles = ((-0.45, 0.6, -0.65), (-0.50, -0.15, -0.85), (-0.42, -0.45, -0.78), (-0.38, -0.52, -0.76),
                   (-0.50, -0.42, -0.76), (-0.75, -0.15, -0.65), (-0.75, 0.30, -0.58), (-0.65, 0.45, -0.60),
                   (-0.52, 0.55, -0.65), (-0.45, 0.6, -0.65))
        l_poles = ((0.45, 0.6, -0.65), (0.75, 0.35, -0.55), (0.92, 0.20, -0.35), (0.95, 0.15, -0.30),
                   (0.85, 0.10, -0.52), (0.60, -0.25, -0.75), (0.35, -0.40, -0.85), (0.30, 0.15, -0.92),
                   (0.40, 0.45, -0.80), (0.45, 0.6, -0.65))
    else:
        r_poles = strike.RIGHT_POLES
        l_poles = strike.LEFT_POLES
    rpole_arr = _sample_phase_track(times, r_poles, n)
    lpole_arr = _sample_phase_track(times, l_poles, n)

    bp, bn, ba = gait.CARRY_BALL
    hold_w = np.asarray(cfg.get("hold", (22.0, -44.0, 112.0) if side == "Left" else (-24.0, -45.0, 112.0)), float)
    hold_n = lib.unit((0.1, 0.05, 1.0) if side == "Left" else (-0.1, 0.05, 1.0))
    hold_a = lib.unit((0.65, -0.72, 0.1) if side == "Left" else (-0.85, -0.48, 0.1))

    # Build per-frame arm poses
    arm_poses = []
    for f in range(n + 1):
        A, t0 = xf[f]
        if always_locked:
            lock = 1.0 if f <= f_unlock else max(0.0, 1.0 - (f - f_unlock) / max(1.0, n - f_unlock))
            lh_ik = lock
            lh_p = A @ bp + t0
            lh_n_w, lh_a_w = A @ bn, A @ ba
            f_style = 0.0
            f_curl = (1.0,) * 5 if f <= f_unlock else (0.15 + 0.85 * lock,) * 5
            l_swiv = math.radians(52.0)
        else:
            if f <= f_toss:
                lock = 0.0
                lh_ik = 1.0
                u_t = _smoothstep(f / max(1.0, f_toss))
                lh_p = (1.0 - u_t) * (A @ bp + t0) + u_t * hold_w
                lh_n_w = lib.unit((1.0 - u_t) * (A @ bn) + u_t * hold_n)
                lh_a_w = lib.unit((1.0 - u_t) * (A @ ba) + u_t * hold_a)
                f_style = 1.0
                f_curl = gait.CARRY_FINGERS
            elif f < f_lock:
                u_l = _smoothstep((f - f_toss) / max(1.0, f_lock - f_toss))
                lock = u_l
                lh_ik = 1.0
                lh_p = hold_w
                lh_n_w, lh_a_w = hold_n, hold_a
                f_style = 2.0 * (1.0 - u_l)
                f_curl = (1.0,) * 5
            elif f <= f_unlock:
                lock = 1.0
                lh_ik = 1.0
                lh_p = hold_w
                lh_n_w, lh_a_w = hold_n, hold_a
                f_style = 0.0
                f_curl = (1.0,) * 5
            else:
                u_r = _smoothstep((f - f_unlock) / max(1.0, n - f_unlock))
                lock = 1.0 - u_r
                lh_ik = 1.0 - u_r
                lh_p = A @ bp + t0
                lh_n_w, lh_a_w = A @ bn, A @ ba
                f_style = 0.0
                f_curl = (1.0 - 0.85 * u_r,) * 5
            r2l = float(np.clip((f - f_wp + 1.0) / 3.0, 0.0, 1.0))
            l_swiv = math.radians(48.0) * _smoothstep(r2l)

        clav_l_fwd = 10.0 * _smoothstep(1.0 - abs(f - f_c) / 10.0) if side == "Right" else 6.0 * _smoothstep(1.0 - abs(f - f_f) / 10.0)
        clav_r_fwd = 12.0 * _smoothstep(1.0 - abs(f - f_wp) / 10.0) if side == "Left" else 0.0
        clav_up = 6.0 * _smoothstep(1.0 - abs(f - f_c) / 12.0) if cfg.get("high_clav", False) else 0.0

        arm_poses.append({
            "rh_pos": rh_pos[f].copy(),
            "rh_h": rh_h[f].copy(),
            "rh_f": rh_f[f].copy(),
            "lh_pos": lh_p.copy(),
            "lh_n": lh_n_w.copy(),
            "lh_a": lh_a_w.copy(),
            "lh_ik": lh_ik,
            "lh_handle": lock,
            "lh_grip_z": lib.HURLEY_LEFT_GRIP,
            "lh_grip_roll": 0.0,
            "hurley_extension": lib.HURLEY_STRIKE_EXTENSION,
            "r_wrist_swivel": math.radians(47.0),
            "l_wrist_swivel": l_swiv,
            "rpole_c": rpole_arr[f],
            "lpole_c": lpole_arr[f],
            "clav_l": (clav_up, clav_l_fwd),
            "clav_r": (clav_up, clav_r_fwd),
            "fing_l": f_curl,
            "fing_l_style": f_style,
            "fing_r": (1.0,) * 5,
            "fing_r_style": 0.0,
        })

    # Optimize right & left wrist rolls continuously over the mocap body
    r_rolls = _fit_rolls_on_bodies(r, body_states, arm_poses, "r", f_c)
    for ap, rl in zip(arm_poses, r_rolls):
        ap["rh_f"] = mc.roll_face(ap["rh_h"], ap["rh_f"], rl)
    l_rolls = _fit_rolls_on_bodies(r, body_states, arm_poses, "l", f_c)
    for ap, rl in zip(arm_poses, l_rolls):
        ap["lh_grip_roll"] = rl

    _enforce_torso_and_ground_clearance(
        r, body_states, arm_poses, f_c,
        min_bas_z=float(cfg.get("min_bas_z", 5.0)),
        min_torso_ratio=1.06,
        min_cage_cm=11.5,
    )

    sols = [solve_arms_on_body(r, bst, ap, finalize_so3=True) for bst, ap in zip(body_states, arm_poses)]
    events = {
        "windup_start": 0.0,
        "lock_grip": round(f_lock / TARGET_FPS, 4),
        "windup_peak": round(f_wp / TARGET_FPS, 4),
        "contact": round(f_c / TARGET_FPS, 4),
        "follow_peak": round(f_f / TARGET_FPS, 4),
        "unlock_grip": round(f_unlock / TARGET_FPS, 4),
        "end": round(n / TARGET_FPS, 4),
    }
    if f_toss is not None:
        events["toss_start"] = round(f_toss / TARGET_FPS, 4)
    return sols, events, f_c, f_toss


def build_handpass_overlay(r: lib.RigModel, body_states: list, cfg: dict):
    """Overlay crisp GAA hand-pass (left hand release & pop; right hand carries hurley clear)."""
    n = len(body_states) - 1
    xf = chest_xforms_from_bodies(r, body_states)
    f_toss, f_c, f_f = cfg["f_toss"], cfg["f_c"], cfg["f_f"]
    carry_h = r.hurley_carry(flex=6, abd=-34, elb=-6, tilt=20, across=-8)
    tuck_h = r.hurley_carry(flex=10, abd=-36, elb=6, tilt=26, across=-14)
    bp, bn, ba = gait.CARRY_BALL

    # Directional target offset in chest space
    direction = cfg["dir"]  # "Right", "Left", "Fwd"
    if direction == "Right":
        p_toss = np.array([16.0, -32.0, 128.0])
        p_cock = np.array([28.0, -14.0, 122.0])
        p_pop = np.array([-16.0, -48.0, 126.0])
        p_fol = np.array([-26.0, -52.0, 132.0])
        n_pop, a_pop = lib.unit((-0.78, -0.60, 0.16)), lib.unit((0.18, -0.05, 0.98))
    elif direction == "Left":
        p_toss = np.array([22.0, -30.0, 128.0])
        p_cock = np.array([10.0, -16.0, 120.0])
        p_pop = np.array([44.0, -42.0, 130.0])
        p_fol = np.array([50.0, -46.0, 136.0])
        n_pop, a_pop = lib.unit((0.68, -0.72, 0.14)), lib.unit((-0.12, 0.10, 0.99))
    else:  # PopShort (forward)
        p_toss = np.array([22.0, -28.0, 132.0])
        p_cock = np.array([26.0, -12.0, 124.0])
        p_pop = np.array([18.0, -52.0, 134.0])
        p_fol = np.array([16.0, -56.0, 140.0])
        n_pop, a_pop = lib.unit((-0.05, -0.98, 0.18)), lib.unit((-0.10, 0.18, 0.98))

    kf_frames = [0, max(2, f_toss - 4), f_toss, (f_toss + f_c) // 2, f_c, f_f, n]
    kf_u = [x / n for x in kf_frames]
    lh_pos_c = _sample_phase_track(kf_u, [bp, p_toss - [2, -4, 4], p_toss, p_cock, p_pop, p_fol, bp], n)
    lh_n_c = _sample_phase_track(kf_u, [bn, bn, bn, n_pop, n_pop, n_pop, bn], n)
    lh_a_c = _sample_phase_track(kf_u, [ba, ba, ba, a_pop, a_pop, a_pop, ba], n)
    curl_tr = _sample_phase_track(kf_u, [0.85, 0.65, 0.12, 0.10, 0.72, 0.60, 0.25], n)[:, 0]
    style_tr = _sample_phase_track(kf_u, [1.0, 1.0, 1.5, 2.0, 2.0, 1.8, 0.5], n)[:, 0]

    arm_poses = []
    for f in range(n + 1):
        A, t0 = xf[f]
        w_tuck = _smoothstep(1.0 - abs(f - f_c) / max(8.0, n * 0.45))
        g_c = (1.0 - w_tuck) * carry_h[0] + w_tuck * tuck_h[0]
        h_c = lib.unit((1.0 - w_tuck) * carry_h[1] + w_tuck * tuck_h[1])
        f_c_v = lib.orthonormal(h_c, (1.0 - w_tuck) * carry_h[2] + w_tuck * tuck_h[2])[1]
        arm_poses.append({
            "rh_pos": A @ g_c + t0,
            "rh_h": A @ h_c,
            "rh_f": A @ f_c_v,
            "lh_pos": A @ lh_pos_c[f] + t0,
            "lh_n": lib.unit(A @ lh_n_c[f]),
            "lh_a": lib.unit(A @ lh_a_c[f]),
            "lh_ik": 1.0,
            "lh_handle": 0.0,
            "hurley_extension": 0.0,
            "rpole_c": np.array([-0.60, 0.55, -0.58]),
            "lpole_c": np.array([0.55, 0.40, -0.72]),
            "fing_l": (float(curl_tr[f]),) * 5,
            "fing_l_style": float(style_tr[f]),
            "fing_r": (1.0,) * 5,
            "fing_r_style": 0.0,
        })

    _enforce_torso_and_ground_clearance(r, body_states, arm_poses, f_c, min_bas_z=25.0, min_torso_ratio=1.04)
    sols = [solve_arms_on_body(r, bst, ap, finalize_so3=True) for bst, ap in zip(body_states, arm_poses)]
    events = {
        "toss_start": round(f_toss / TARGET_FPS, 4),
        "contact": round(f_c / TARGET_FPS, 4),
        "follow_peak": round(f_f / TARGET_FPS, 4),
        "end": round(n / TARGET_FPS, 4),
    }
    return sols, events, f_c, f_toss


def build_catch_overlay(r: lib.RigModel, body_states: list, cfg: dict):
    """Overlay authentic open-palm sliotar catch (left hand plucks & cushions; right hand shields hurley)."""
    n = len(body_states) - 1
    xf = chest_xforms_from_bodies(r, body_states)
    f_c = cfg["f_c"]
    f_sec = min(n - 3, f_c + 8)
    carry_h = r.hurley_carry(flex=8, abd=-34, elb=-4, tilt=20)
    safe_h = r.hurley_carry(flex=-2, abd=-35, elb=14, tilt=34, across=cfg.get("hurley_across", 8.0))
    bp, bn, ba = gait.CARRY_BALL

    target_c = np.asarray(cfg["catch_chest"], float)
    open_n = lib.unit(cfg["open_n"])
    open_a = lib.unit(cfg["open_a"])
    cush_c = 0.45 * target_c + 0.55 * bp

    kf_u = [0.0, max(0.05, (f_c - 6) / n), f_c / n, f_sec / n, 1.0]
    lh_pos_c = _sample_phase_track(kf_u, [0.5 * bp + 0.5 * target_c, target_c * np.array([0.92, 0.92, 0.98]), target_c, cush_c, bp], n)
    lh_n_c = _sample_phase_track(kf_u, [open_n, open_n, open_n, bn, bn], n)
    lh_a_c = _sample_phase_track(kf_u, [open_a, open_a, open_a, ba, ba], n)
    curl_tr = _sample_phase_track(kf_u, [0.15, 0.10, 0.48, 0.85, 0.60], n)[:, 0]
    style_tr = _sample_phase_track(kf_u, [1.8, 2.0, 1.4, 1.0, 1.0], n)[:, 0]
    clav_up = _sample_phase_track(kf_u, [2.0, cfg.get("clav_l_up", 6.0), cfg.get("clav_l_up", 6.0), 3.0, 0.0], n)[:, 0]

    arm_poses = []
    for f in range(n + 1):
        A, t0 = xf[f]
        w_s = _smoothstep(1.0 - abs(f - f_c) / max(10.0, n * 0.45))
        g_c = (1.0 - w_s) * carry_h[0] + w_s * safe_h[0]
        h_c = lib.unit((1.0 - w_s) * carry_h[1] + w_s * safe_h[1])
        f_c_v = lib.orthonormal(h_c, (1.0 - w_s) * carry_h[2] + w_s * safe_h[2])[1]
        arm_poses.append({
            "rh_pos": A @ g_c + t0,
            "rh_h": A @ h_c,
            "rh_f": A @ f_c_v,
            "lh_pos": A @ lh_pos_c[f] + t0,
            "lh_n": lib.unit(A @ lh_n_c[f]),
            "lh_a": lib.unit(A @ lh_a_c[f]),
            "lh_ik": 1.0,
            "lh_handle": 0.0,
            "hurley_extension": 0.0,
            "clav_l": (float(clav_up[f]), float(cfg.get("clav_l_fwd", 4.0)) * w_s),
            "rpole_c": np.array([-0.60, 0.50, -0.62]),
            "lpole_c": np.asarray(cfg.get("lpole_c", (0.45, 0.45, -0.78)), float),
            "fing_l": (float(curl_tr[f]),) * 5,
            "fing_l_style": float(style_tr[f]),
            "fing_r": (1.0,) * 5,
            "fing_r_style": 0.0,
        })

    _enforce_torso_and_ground_clearance(r, body_states, arm_poses, f_c, min_bas_z=22.0, min_torso_ratio=1.03)
    sols = [solve_arms_on_body(r, bst, ap, finalize_so3=True) for bst, ap in zip(body_states, arm_poses)]
    events = {
        "catch": round(f_c / TARGET_FPS, 4),
        "contact": round(f_c / TARGET_FPS, 4),
        "secure": round(f_sec / TARGET_FPS, 4),
        "end": round(n / TARGET_FPS, 4),
    }
    if "f_takeoff" in cfg:
        events["takeoff"] = round(cfg["f_takeoff"] / TARGET_FPS, 4)
        events["land"] = round(cfg["f_land"] / TARGET_FPS, 4)
    return sols, events, f_c


def build_lift_overlay(r: lib.RigModel, body_states: list, cfg: dict):
    """Overlay authentic GAA jab-lift or roll-lift (bas scoops cleanly under grass sliotar, pops into left hand)."""
    n = len(body_states) - 1
    xf = chest_xforms_from_bodies(r, body_states)
    f_c = cfg["f_c"]
    f_pre = max(3, f_c - 6)
    f_flick = min(n - 8, f_c + 7)
    f_catch = min(n - 3, f_c + 13)
    rest = r.hurley_carry(flex=8, abd=-33, elb=-8, tilt=18)
    bp, bn, ba = gait.CARRY_BALL

    is_roll = cfg.get("roll_lift", False)
    h_pre = lib.unit((0.12, -0.74, -0.66) if not is_roll else (0.18, -0.78, -0.60))
    h_scoop = lib.unit((0.08, -0.70, -0.71) if not is_roll else (0.10, -0.64, -0.76))
    h_flick = lib.unit((0.20, -0.94, 0.24))
    f_down = lib.unit(np.cross(np.array([1.0, 0.0, 0.0]), h_scoop))
    f_up = lib.unit(np.cross(np.array([1.0, 0.0, 0.0]), h_flick))

    bas_pre = np.array([-22.0, -76.0 if is_roll else -68.0, 14.0])
    bas_scoop = np.array([-22.0, -68.0, 8.5])
    grip_pre = bas_pre - h_pre * lib.HURLEY_SWEET
    grip_scoop = bas_scoop - h_scoop * lib.HURLEY_SWEET
    grip_flick = np.array([-25.0, -38.0, 92.0])

    kf_frames = [0, f_pre, f_c, f_flick, f_catch, n]
    kf_u = [x / n for x in kf_frames]
    w_world = _sample_phase_track(kf_u, [0.0, 0.92, 1.0, 0.95, 0.25, 0.0], n)[:, 0]
    g_w_tr = _sample_phase_track(kf_u, [grip_pre, grip_pre, grip_scoop, grip_flick, grip_flick, grip_pre], n)
    h_w_tr = _sample_phase_track(kf_u, [h_pre, h_pre, h_scoop, h_flick, h_flick, h_pre], n)
    f_w_tr = _sample_phase_track(kf_u, [f_down, f_down, f_down, f_up, f_up, f_down], n)

    lh_off = _sample_phase_track(kf_u, [
        (0.0, 0.0, 0.0),
        (5.0, -8.0, -16.0),
        (5.0, -14.0, -24.0),
        (0.0, -12.0, -4.0),
        (0.0, -4.0, 2.0),
        (0.0, 0.0, 0.0),
    ], n)
    curl_tr = _sample_phase_track(kf_u, [0.20, 0.12, 0.10, 0.18, 0.80, 0.65], n)[:, 0]
    style_tr = _sample_phase_track(kf_u, [1.0, 1.5, 1.8, 1.5, 1.0, 1.0], n)[:, 0]

    arm_poses = []
    for f in range(n + 1):
        A, t0 = xf[f]
        w = float(np.clip(w_world[f], 0.0, 1.0))
        g_c_w = A @ rest[0] + t0
        h_c_w = A @ rest[1]
        f_c_w = A @ rest[2]
        g_pos = (1.0 - w) * g_c_w + w * g_w_tr[f]
        h_dir = lib.unit((1.0 - w) * h_c_w + w * lib.unit(h_w_tr[f]))
        f_dir = lib.orthonormal(h_dir, (1.0 - w) * f_c_w + w * lib.unit(f_w_tr[f]))[1]
        arm_poses.append({
            "rh_pos": g_pos,
            "rh_h": h_dir,
            "rh_f": f_dir,
            "lh_pos": A @ (bp + lh_off[f]) + t0,
            "lh_n": A @ bn,
            "lh_a": A @ ba,
            "lh_ik": 1.0,
            "lh_handle": 0.0,
            "hurley_extension": 0.0,
            "r_wrist_swivel": math.radians(40.0),
            "rpole_c": np.array([-0.65, 0.55, -0.52]),
            "lpole_c": np.array([0.55, 0.45, -0.70]),
            "fing_l": (float(curl_tr[f]),) * 5,
            "fing_l_style": float(style_tr[f]),
            "fing_r": (1.0,) * 5,
            "fing_r_style": 0.0,
        })

    _enforce_torso_and_ground_clearance(r, body_states, arm_poses, f_c, min_bas_z=4.5, min_torso_ratio=1.04)
    sols = [solve_arms_on_body(r, bst, ap, finalize_so3=True) for bst, ap in zip(body_states, arm_poses)]
    events = {
        "scoop": round(f_c / TARGET_FPS, 4),
        "contact": round(f_c / TARGET_FPS, 4),
        "catch": round(f_catch / TARGET_FPS, 4),
        "end": round(n / TARGET_FPS, 4),
    }
    return sols, events, f_c


def build_solo_overlay(r: lib.RigModel, traj: dict, body_states: list, *, loop: bool):
    """Dynamic rhythmic bounce-tap of the sliotar on a flat skyward bas while running or weaving!"""
    n = len(body_states) - 1
    xf = chest_xforms_from_bodies(r, body_states)
    up = np.array([0.0, 0.0, 1.0])
    f_c = int(round(n * 0.48))

    arm_poses = []
    for f in range(n + 1):
        u = f / float(n)
        A, t0 = xf[f]
        # Dynamic sinusoidal + harmonic tap cycle: cushion dip (u~0.25) -> crisp upward pop (u~0.50) -> settle!
        # Period-1 smooth periodic function so loop frame 0 == frame N seamlessly!
        phase = 2.0 * math.pi * u
        bob_z = -4.5 * math.sin(phase) - 2.2 * math.sin(2.0 * phase)  # dips down then pops sharply up ~+11 cm ptp!
        pitch_deg = 6.0 + 12.0 * math.sin(phase - 0.55)              # bas tilts slightly up on tap impulse!
        lateral_x = 2.5 * math.cos(phase) if loop else -7.0 * math.sin(math.pi * u)

        # Anchor solo grip to chest horizontal heading (yaw-only!) so forward sprint/weave torso lean
        # never pitches the hurley bas downward toward the turf!
        fwd_c = A @ np.array([0.0, -1.0, 0.0])
        yaw_c = math.atan2(fwd_c[0], -fwd_c[1])
        R_yaw = _rotate_z(yaw_c)
        pel_h = body_states[f].H[r.idx["pelvis"]]
        g_w = np.array([pel_h[0], pel_h[1], pel_h[2] + 6.0]) + R_yaw @ np.array([-16.0 + lateral_x, -26.0, bob_z])
        el = math.radians(pitch_deg)
        h_w = lib.unit(R_yaw @ np.array([0.36 * math.cos(el), -0.93 * math.cos(el), math.sin(el)]))
        f_w = lib.orthonormal(h_w, -up)[1]  # -up aligns bas top face skyward (matches HurlerMotionPickup.build_solo!)

        # Left arm counter-swings organically from real mocap, kept clear of the soloing bas
        lh_w = _solve_mocap_left_arm_into_pose(r, traj, f, body_states[f])
        # Keep left hand comfortably out on the left guard side (+X >= 22 cm in chest space)
        lh_c = A.T @ (lh_w - t0)
        lh_c[0] = max(lh_c[0], 22.0)
        lh_c[2] = float(np.clip(lh_c[2], 96.0, 134.0))
        lh_w = A @ lh_c + t0

        arm_poses.append({
            "rh_pos": g_w,
            "rh_h": h_w,
            "rh_f": f_w,
            "lh_pos": lh_w,
            "lh_n": lib.unit(A @ np.array([-0.55, -0.35, 0.75])),
            "lh_a": lib.unit(A @ np.array([-0.20, -0.95, 0.22])),
            "lh_ik": 1.0,
            "lh_handle": 0.0,
            "hurley_extension": 0.0,
            "r_wrist_swivel": math.radians(42.0),
            "rpole_c": np.array([-0.78, 0.48, -0.36]),
            "lpole_c": np.array([0.55, 0.55, -0.62]),
            "fing_l": (0.45,) * 5,
            "fing_l_style": 1.0,
            "fing_r": (1.0,) * 5,
            "fing_r_style": 0.0,
        })

    _enforce_torso_and_ground_clearance(r, body_states, arm_poses, f_c, min_bas_z=60.0, min_torso_ratio=1.05)
    sols = [solve_arms_on_body(r, bst, ap, finalize_so3=True) for bst, ap in zip(body_states, arm_poses)]
    if loop:
        sols = _close_loop_so3(r, sols)
    events = {
        "tap": round(f_c / TARGET_FPS, 4),
        "contact": round(f_c / TARGET_FPS, 4),
        "end": round(n / TARGET_FPS, 4),
    }
    return sols, events, f_c


def build_feint_overlay(r: lib.RigModel, traj: dict, body_states: list, side: str):
    """Sell a convincing dummy strike load, abort back into carry, and burst Left or Right!"""
    n = len(body_states) - 1
    xf = chest_xforms_from_bodies(r, body_states)
    f_fake = int(round(n * 0.30))  # peak dummy-strike commitment
    carry = r.hurley_carry(flex=10, abd=-32, elb=4, tilt=16)
    bp, bn, ba = gait.CARRY_BALL

    # Dummy load draws the hurley up-back into a convincing strike threat, then snaps cleanly back to carry
    if side == "Left":
        # Fake strike RIGHT, then burst LEFT!
        fake_g = np.array([-38.0, -14.0, 126.0])
        fake_h, fake_f = strike.shaft_axes(-122.0, 52.0)
    else:
        # Fake strike LEFT (across body), then burst RIGHT!
        fake_g = np.array([18.0, -34.0, 126.0])
        fake_h, fake_f = strike.shaft_axes(112.0, 48.0)
        fake_f = -fake_f

    arm_poses = []
    for f in range(n + 1):
        A, t0 = xf[f]
        # Bell curve peaking at f_fake (frame ~16) and snapping cleanly back by f ~ 30
        if f <= f_fake:
            w = _smoothstep(f / max(1.0, f_fake))
        else:
            w = 1.0 - _smoothstep((f - f_fake) / max(1.0, f_fake * 0.9))
        g_c = (1.0 - w) * carry[0] + w * fake_g
        h_c = lib.unit((1.0 - w) * carry[1] + w * fake_h)
        f_c_v = lib.orthonormal(h_c, (1.0 - w) * carry[2] + w * fake_f)[1]

        lh_w = _solve_mocap_left_arm_into_pose(r, traj, f, body_states[f])
        lh_carry_w = A @ bp + t0
        lh_pos = (1.0 - w * 0.7) * lh_w + (w * 0.7) * lh_carry_w

        arm_poses.append({
            "rh_pos": A @ g_c + t0,
            "rh_h": A @ h_c,
            "rh_f": A @ f_c_v,
            "lh_pos": lh_pos,
            "lh_n": A @ bn,
            "lh_a": A @ ba,
            "lh_ik": 1.0,
            "lh_handle": 0.0,
            "hurley_extension": 0.0,
            "r_wrist_swivel": math.radians(38.0),
            "rpole_c": np.array([-0.75, 0.35, -0.56]),
            "lpole_c": np.array([0.55, 0.45, -0.70]),
            "fing_l": (0.55,) * 5,
            "fing_l_style": 1.0,
            "fing_r": (1.0,) * 5,
            "fing_r_style": 0.0,
        })

    _enforce_torso_and_ground_clearance(r, body_states, arm_poses, f_fake, min_bas_z=30.0, min_torso_ratio=1.05)
    sols = [solve_arms_on_body(r, bst, ap, finalize_so3=True) for bst, ap in zip(body_states, arm_poses)]
    events = {
        "dummy_peak": round(f_fake / TARGET_FPS, 4),
        "contact": round(f_fake / TARGET_FPS, 4),
        "burst": round(min(n - 2, f_fake + 8) / TARGET_FPS, 4),
        "end": round(n / TARGET_FPS, 4),
    }
    return sols, events, f_fake


def build_jostle_overlay(r: lib.RigModel, traj: dict, body_states: list, side: str):
    """Looping physical shoulder-to-shoulder jostle with cradled safe hurley guard."""
    n = len(body_states) - 1
    xf = chest_xforms_from_bodies(r, body_states)
    f_c = n // 2
    # Cradle hurley securely in front-right so it never clips into the colliding shoulder or ribcage
    cradle = r.hurley_carry(flex=24, abd=-32, elb=22, tilt=34, across=22 if side == "Right" else 8)

    arm_poses = []
    for f in range(n + 1):
        A, t0 = xf[f]
        pulse = math.sin(2.0 * math.pi * f / float(n))
        g_c = cradle[0] + np.array([-2.0 if side == "Left" else 2.0, -2.5 * pulse, 2.0 * pulse])
        h_c = cradle[1]
        f_c_v = cradle[2]

        # Left arm braced up compactly near chest/ribcage for shoulder contact
        if side == "Left":
            lh_c = np.array([25.0 + 2.5 * pulse, -24.0 - 2.0 * pulse, 118.0 + 2.0 * pulse])
        else:
            lh_c = np.array([28.0 - 2.0 * pulse, -22.0 + 2.0 * pulse, 114.0 + 2.0 * pulse])

        arm_poses.append({
            "rh_pos": A @ g_c + t0,
            "rh_h": A @ h_c,
            "rh_f": A @ f_c_v,
            "lh_pos": A @ lh_c + t0,
            "lh_n": lib.unit(A @ np.array([-0.80, -0.45, 0.38])),
            "lh_a": lib.unit(A @ np.array([0.10, -0.55, 0.82])),
            "lh_ik": 1.0,
            "lh_handle": 0.0,
            "hurley_extension": 0.0,
            "rpole_c": np.array([-0.68, 0.45, -0.58]),
            "lpole_c": np.array([0.72, 0.35, -0.60]),
            "fing_l": (0.85,) * 5,
            "fing_l_style": 0.0,
            "fing_r": (1.0,) * 5,
            "fing_r_style": 0.0,
        })

    _enforce_torso_and_ground_clearance(r, body_states, arm_poses, f_c, min_bas_z=45.0, min_torso_ratio=1.06)
    sols = [solve_arms_on_body(r, bst, ap, finalize_so3=True) for bst, ap in zip(body_states, arm_poses)]
    sols = _close_loop_so3(r, sols)
    events = {
        "brace_peak": round(f_c / TARGET_FPS, 4),
        "contact": round(f_c / TARGET_FPS, 4),
        "end": round(n / TARGET_FPS, 4),
    }
    return sols, events, f_c


def build_keeper_dive_overlay(r: lib.RigModel, body_states: list, side: str):
    """Explosive sideways goalkeeper save dive (hurley bas + free hand thrust wide into save lane)."""
    n = len(body_states) - 1
    xf = chest_xforms_from_bodies(r, body_states)
    f_save = int(round(n * 0.46))
    f_rec = int(round(n * 0.78))
    sgn = 1.0 if side == "Left" else -1.0  # +1 = +X Left, -1 = -X Right

    ready = r.hurley_carry(flex=26, abd=-34, elb=18, tilt=40, across=46)
    # Full dive hurley extension toward the save side (using full strike reach extension on dive!)
    h_save = lib.unit((sgn * 0.76, -0.54, 0.36))
    f_save_v = lib.orthonormal(h_save, np.array([0.0, -1.0, 0.25]))[1]
    grip_save = np.array([12.0 if side == "Left" else -46.0, -48.0, 128.0])
    lh_save = np.array([46.0 if side == "Left" else 8.0, -40.0, 134.0 if side == "Left" else 116.0])

    arm_poses = []
    for f in range(n + 1):
        A, t0 = xf[f]
        if f <= f_save:
            w = _smoothstep(f / max(1.0, f_save))
        else:
            w = 1.0 - _smoothstep((f - f_save) / max(1.0, n - f_save))

        g_r = A @ ready[0] + t0
        h_r = A @ ready[1]
        f_r = A @ ready[2]
        g_pos = (1.0 - w) * g_r + w * grip_save
        h_dir = lib.unit((1.0 - w) * h_r + w * h_save)
        f_dir = lib.orthonormal(h_dir, (1.0 - w) * f_r + w * f_save_v)[1]

        lh_r = A @ np.array([24.0, -24.0, 114.0]) + t0
        lh_pos = (1.0 - w) * lh_r + w * lh_save

        arm_poses.append({
            "rh_pos": g_pos,
            "rh_h": h_dir,
            "rh_f": f_dir,
            "lh_pos": lh_pos,
            "lh_n": lib.unit(np.array([sgn * 0.20, -0.88, 0.42])),
            "lh_a": lib.unit(np.array([sgn * 0.65, -0.25, 0.72])),
            "lh_ik": 1.0,
            "lh_handle": 0.0,
            "hurley_extension": 8.0 * w,  # slight grip slide for heroic extra reach without leaving butt
            "r_wrist_swivel": math.radians(40.0),
            "rpole_c": np.array([-0.62, 0.42, -0.66]),
            "lpole_c": np.array([0.62, 0.42, -0.66]),
            "fing_l": (0.15 + 0.55 * (1.0 - w),) * 5,
            "fing_l_style": 1.0 + w,
            "fing_r": (1.0,) * 5,
            "fing_r_style": 0.0,
        })

    _enforce_torso_and_ground_clearance(r, body_states, arm_poses, f_save, min_bas_z=25.0, min_torso_ratio=1.04)
    sols = [solve_arms_on_body(r, bst, ap, finalize_so3=True) for bst, ap in zip(body_states, arm_poses)]
    events = {
        "parry": round(f_save / TARGET_FPS, 4),
        "contact": round(f_save / TARGET_FPS, 4),
        "recover": round(f_rec / TARGET_FPS, 4),
        "end": round(n / TARGET_FPS, 4),
    }
    return sols, events, f_save


# --------------------------------------------------------------------------------------------------- 31 skill specs
def build_skill_specs():
    """Return the exact ordered specification of all 31 directional hurling skills."""
    return [
        # --- 1. STRIKES (10) ---
        {
            "id": "Skill_Strike_PowerRight", "category": "Strike", "side": "Right", "height_band": "Mid",
            "speed_min": 0.0, "speed_max": 320.0, "angle_deg_min": -35.0, "angle_deg_max": 120.0,
            "loop": False, "tags": ["Point", "Goal", "Pass", "Stand", "Power"],
            "cmu_id": "124_07", "window": (296, 398), "out_n": 51, "mirror": False,
            "align_mode": "frame_facing", "align_frame_frac": 0.43, "align_yaw_offset_deg": 14.0,
            "yaw_compress": 0.48, "keep_xy_frac": 0.35,
            "overlay": "strike",
            "strike_cfg": dict(
                side="Right", f_wp=13, f_c=22, f_f=34, f_toss=7,
                contact=((-62.0, -58.0, 102.0), (-73, -15)),
                W=((-48, -8, 134), (-134, 62)), M=((-32, -20, 129), (-118, 40)),
                P=((30, -39, 130), (18, 14)), F=((36, -34, 130), (72, 54)),
                hold=(-24, -45, 112),
            ),
        },
        {
            "id": "Skill_Strike_PowerLeft", "category": "Strike", "side": "Left", "height_band": "Mid",
            "speed_min": 0.0, "speed_max": 320.0, "angle_deg_min": -120.0, "angle_deg_max": 35.0,
            "loop": False, "tags": ["Point", "Goal", "Pass", "Stand", "WeakSide"],
            "cmu_id": "124_07", "window": (296, 398), "out_n": 51, "mirror": True,
            "align_mode": "frame_facing", "align_frame_frac": 0.43, "align_yaw_offset_deg": 14.0,
            "yaw_compress": 0.48, "keep_xy_frac": 0.35,
            "overlay": "strike",
            "strike_cfg": dict(
                side="Left", f_wp=13, f_c=22, f_f=34, f_toss=7,
                contact=((58.0, -58.0, 101.0), (74, -14)),
                W=((28.0, -36.0, 130.0), (124, 54)), M=((22.0, -38.0, 126.0), (110, 34)),
                P=((-28.0, -40.0, 128.0), (-18, 16)), F=((-32.0, -38.0, 132.0), (-52, 46)),
                hold=(22.0, -44.0, 112.0),
            ),
        },
        {
            "id": "Skill_Strike_RunRight", "category": "Strike", "side": "Right", "height_band": "Mid",
            "speed_min": 260.0, "speed_max": 820.0, "angle_deg_min": -40.0, "angle_deg_max": 120.0,
            "loop": False, "tags": ["Point", "Goal", "Pass", "Run"],
            "cmu_id": "124_07", "window": (296, 398), "out_n": 48, "mirror": False,
            "run_donor": True,
            "align_mode": "frame_facing", "align_frame_frac": 0.43, "align_yaw_offset_deg": 14.0,
            "yaw_compress": 0.50, "keep_xy_frac": 0.25,
            "overlay": "strike",
            "strike_cfg": dict(
                side="Right", f_wp=11, f_c=20, f_f=31, f_toss=6,
                contact=((-62.0, -60.0, 100.0), (-72, -16)),
                W=((-47, -10, 132), (-132, 60)), M=((-31, -22, 128), (-116, 38)),
                P=((30, -40, 128), (18, 14)), F=((35, -34, 128), (68, 52)),
                hold=(-22, -45, 110),
            ),
        },
        {
            "id": "Skill_Strike_RunLeft", "category": "Strike", "side": "Left", "height_band": "Mid",
            "speed_min": 260.0, "speed_max": 820.0, "angle_deg_min": -120.0, "angle_deg_max": 40.0,
            "loop": False, "tags": ["Point", "Goal", "Pass", "Run", "WeakSide"],
            "cmu_id": "124_07", "window": (296, 398), "out_n": 48, "mirror": True,
            "run_donor": True,
            "align_mode": "frame_facing", "align_frame_frac": 0.43, "align_yaw_offset_deg": 14.0,
            "yaw_compress": 0.50, "keep_xy_frac": 0.25,
            "overlay": "strike",
            "strike_cfg": dict(
                side="Left", f_wp=11, f_c=20, f_f=31, f_toss=6,
                contact=((58.0, -58.0, 99.0), (74, -14)),
                W=((28.0, -36.0, 128.0), (122, 52)), M=((22.0, -38.0, 124.0), (108, 32)),
                P=((-28.0, -40.0, 126.0), (-18, 15)), F=((-32.0, -38.0, 130.0), (-50, 44)),
                hold=(22.0, -44.0, 110.0),
            ),
        },
        {
            "id": "Skill_Strike_GroundRight", "category": "Strike", "side": "Right", "height_band": "Ground",
            "speed_min": 0.0, "speed_max": 420.0, "angle_deg_min": -40.0, "angle_deg_max": 110.0,
            "loop": False, "tags": ["Ground", "Free", "65", "Clear", "Pass"],
            "cmu_id": "64_01", "window": (256, 378), "out_n": 54, "mirror": False,
            "align_mode": "frame_facing", "align_frame_frac": 0.54, "align_yaw_offset_deg": 8.0,
            "yaw_compress": 0.42, "keep_xy_frac": 0.35, "pel_dip_cm": 28.0, "extra_pitch_deg": 24.0,
            "max_spine_pitch_deg": 52.0,
            "overlay": "strike",
            "strike_cfg": dict(
                side="Right", f_wp=13, f_c=26, f_f=38, f_toss=None, min_bas_z=4.0,
                contact=((-40.0, -52.0, 10.0), (-72, -62)),
                W=((-50, -20, 118), (-126, 54)), M=((-35, -30, 102), (-112, 18)),
                P=((29, -41, 86), (10, -12)), F=((33, -34, 106), (62, 50)),
            ),
        },
        {
            "id": "Skill_Strike_GroundLeft", "category": "Strike", "side": "Left", "height_band": "Ground",
            "speed_min": 0.0, "speed_max": 420.0, "angle_deg_min": -110.0, "angle_deg_max": 40.0,
            "loop": False, "tags": ["Ground", "Free", "Clear", "Pass", "WeakSide"],
            "cmu_id": "64_01", "window": (256, 378), "out_n": 54, "mirror": True,
            "align_mode": "frame_facing", "align_frame_frac": 0.54, "align_yaw_offset_deg": 8.0,
            "yaw_compress": 0.42, "keep_xy_frac": 0.35, "pel_dip_cm": 28.0, "extra_pitch_deg": 24.0,
            "max_spine_pitch_deg": 52.0,
            "overlay": "strike",
            "strike_cfg": dict(
                side="Left", f_wp=13, f_c=26, f_f=38, f_toss=None, min_bas_z=4.0,
                contact=((38.0, -52.0, 10.5), (72, -60)),
                W=((32, -32, 118), (120, 48)), M=((24, -36, 102), (108, 16)),
                P=((-28, -42, 88), (-12, -10)), F=((-32, -36, 108), (-54, 46)),
            ),
        },
        {
            "id": "Skill_Strike_SidelineCut", "category": "Strike", "side": "Right", "height_band": "Ground",
            "speed_min": 0.0, "speed_max": 120.0, "angle_deg_min": -30.0, "angle_deg_max": 95.0,
            "loop": False, "tags": ["Sideline", "Ground", "Point", "Pass"],
            "cmu_id": "64_05", "window": (176, 304), "out_n": 58, "mirror": False,
            "align_mode": "frame_facing", "align_frame_frac": 0.52, "align_yaw_offset_deg": 10.0,
            "yaw_compress": 0.42, "keep_xy_frac": 0.35, "pel_dip_cm": 30.0, "extra_pitch_deg": 26.0,
            "max_spine_pitch_deg": 54.0,
            "overlay": "strike",
            "strike_cfg": dict(
                side="Right", f_wp=14, f_c=29, f_f=42, f_toss=None, min_bas_z=3.5,
                contact=((-36.0, -52.0, 9.0), (-68, -65)),
                W=((-48, -16, 126), (-128, 68)), M=((-34, -28, 104), (-110, 26)),
                P=((28, -40, 92), (16, 4)), F=((34, -32, 122), (70, 62)),
            ),
        },
        {
            "id": "Skill_Strike_AerialPullRight", "category": "Strike", "side": "Right", "height_band": "High",
            "speed_min": 0.0, "speed_max": 520.0, "angle_deg_min": -40.0, "angle_deg_max": 115.0,
            "loop": False, "tags": ["Aerial", "Overhead", "Goal", "Clear"],
            "cmu_id": "124_07", "window": (296, 398), "out_n": 51, "mirror": False,
            "align_mode": "frame_facing", "align_frame_frac": 0.43, "align_yaw_offset_deg": 14.0,
            "yaw_compress": 0.48, "keep_xy_frac": 0.30, "leap_cm": 24.0, "leap_peak_f": 22,
            "overlay": "strike",
            "strike_cfg": dict(
                side="Right", f_wp=13, f_c=22, f_f=34, f_toss=None, high_clav=True,
                contact=((-58.0, -56.0, 152.0), (-72, 12)),
                W=((-44, -12, 162), (-130, 60)), M=((-28, -24, 158), (-114, 40)),
                P=((28, -40, 152), (18, 22)), F=((34, -34, 142), (62, 42)),
            ),
        },
        {
            "id": "Skill_Strike_AerialPullLeft", "category": "Strike", "side": "Left", "height_band": "High",
            "speed_min": 0.0, "speed_max": 520.0, "angle_deg_min": -115.0, "angle_deg_max": 40.0,
            "loop": False, "tags": ["Aerial", "Overhead", "Goal", "Clear", "WeakSide"],
            "cmu_id": "124_07", "window": (296, 398), "out_n": 51, "mirror": True,
            "align_mode": "frame_facing", "align_frame_frac": 0.43, "align_yaw_offset_deg": 14.0,
            "yaw_compress": 0.48, "keep_xy_frac": 0.30, "leap_cm": 24.0, "leap_peak_f": 22,
            "overlay": "strike",
            "strike_cfg": dict(
                side="Left", f_wp=13, f_c=22, f_f=34, f_toss=None, high_clav=True,
                contact=((54.0, -56.0, 150.0), (72, 12)),
                W=((28, -34, 156), (120, 56)), M=((22, -36, 154), (108, 36)),
                P=((-28, -40, 150), (-18, 22)), F=((-32, -36, 142), (-52, 42)),
            ),
        },
        {
            "id": "Skill_Strike_OffBalance", "category": "Strike", "side": "Any", "height_band": "Mid",
            "speed_min": 180.0, "speed_max": 720.0, "angle_deg_min": -95.0, "angle_deg_max": 95.0,
            "loop": False, "tags": ["Pressured", "OffBalance", "Pass", "Clear", "Goal"],
            "cmu_id": "144_17", "window": (456, 600), "out_n": 54, "mirror": False,
            "align_mode": "mean_facing", "keep_xy_frac": 0.40,
            "extra_spine_yaw_peak": (-18.0, 22.0), "extra_spine_roll": -8.0,
            "overlay": "strike",
            "strike_cfg": dict(
                side="Right", f_wp=14, f_c=24, f_f=36, f_toss=8,
                contact=((-60.0, -60.0, 84.0), (-70, -24)),
                W=((-46, -12, 118), (-128, 52)), M=((-30, -24, 108), (-112, 28)),
                P=((28, -42, 104), (16, 8)), F=((34, -36, 112), (62, 46)),
                hold=(-22, -44, 96),
            ),
        },

        # --- 2. HAND PASSES (5) ---
        {
            "id": "Skill_HandPass_Right", "category": "HandPass", "side": "Right", "height_band": "Mid",
            "speed_min": 0.0, "speed_max": 320.0, "angle_deg_min": 0.0, "angle_deg_max": 125.0,
            "loop": False, "tags": ["HandPass", "Stand", "Right"],
            "cmu_id": "124_12", "window": (88, 196), "out_n": 45, "mirror": False,
            "align_mode": "mean_facing", "keep_xy_frac": 0.35,
            "overlay": "handpass", "hp_cfg": dict(dir="Right", f_toss=11, f_c=22, f_f=29),
        },
        {
            "id": "Skill_HandPass_Left", "category": "HandPass", "side": "Left", "height_band": "Mid",
            "speed_min": 0.0, "speed_max": 320.0, "angle_deg_min": -125.0, "angle_deg_max": 0.0,
            "loop": False, "tags": ["HandPass", "Stand", "Left"],
            "cmu_id": "124_12", "window": (88, 196), "out_n": 45, "mirror": True,
            "align_mode": "mean_facing", "keep_xy_frac": 0.35,
            "overlay": "handpass", "hp_cfg": dict(dir="Left", f_toss=11, f_c=22, f_f=29),
        },
        {
            "id": "Skill_HandPass_RunRight", "category": "HandPass", "side": "Right", "height_band": "Mid",
            "speed_min": 260.0, "speed_max": 820.0, "angle_deg_min": 0.0, "angle_deg_max": 125.0,
            "loop": False, "tags": ["HandPass", "Run", "Right"],
            "cmu_id": "143_20", "window": (444, 540), "out_n": 42, "mirror": False,
            "align_mode": "frame_facing", "align_frame_frac": 0.50, "root_mode": "treadmill_smooth", "keep_xy_frac": 0.25,
            "overlay": "handpass", "hp_cfg": dict(dir="Right", f_toss=10, f_c=21, f_f=28),
        },
        {
            "id": "Skill_HandPass_RunLeft", "category": "HandPass", "side": "Left", "height_band": "Mid",
            "speed_min": 260.0, "speed_max": 820.0, "angle_deg_min": -125.0, "angle_deg_max": 0.0,
            "loop": False, "tags": ["HandPass", "Run", "Left"],
            "cmu_id": "143_20", "window": (444, 540), "out_n": 42, "mirror": True,
            "align_mode": "frame_facing", "align_frame_frac": 0.50, "root_mode": "treadmill_smooth", "keep_xy_frac": 0.25,
            "overlay": "handpass", "hp_cfg": dict(dir="Left", f_toss=10, f_c=21, f_f=28),
        },
        {
            "id": "Skill_HandPass_PopShort", "category": "HandPass", "side": "Any", "height_band": "Mid",
            "speed_min": 0.0, "speed_max": 620.0, "angle_deg_min": -60.0, "angle_deg_max": 60.0,
            "loop": False, "tags": ["HandPass", "Short", "Offload", "Quick"],
            "cmu_id": "141_10", "window": (160, 244), "out_n": 36, "mirror": False,
            "align_mode": "frame_facing", "align_frame_frac": 0.50, "keep_xy_frac": 0.30,
            "overlay": "handpass", "hp_cfg": dict(dir="Fwd", f_toss=8, f_c=17, f_f=23),
        },

        # --- 3. CATCHES (5) ---
        {
            "id": "Skill_Catch_Chest", "category": "Catch", "side": "Any", "height_band": "Mid",
            "speed_min": 0.0, "speed_max": 650.0, "angle_deg_min": -45.0, "angle_deg_max": 45.0,
            "loop": False, "tags": ["Catch", "Chest", "Mid"],
            "cmu_id": "143_20", "window": (344, 440), "out_n": 42, "mirror": False,
            "align_mode": "frame_facing", "align_frame_frac": 0.40, "root_mode": "treadmill_smooth", "keep_xy_frac": 0.25,
            "overlay": "catch",
            "catch_cfg": dict(
                f_c=17, catch_chest=(15.0, -45.0, 134.0),
                open_n=(-0.52, 0.56, 0.64), open_a=(-0.18, -0.82, 0.54),
            ),
        },
        {
            "id": "Skill_Catch_Left", "category": "Catch", "side": "Left", "height_band": "Mid",
            "speed_min": 0.0, "speed_max": 650.0, "angle_deg_min": -125.0, "angle_deg_max": -20.0,
            "loop": False, "tags": ["Catch", "Stretch", "Left"],
            "cmu_id": "144_22", "window": (1432, 1548), "out_n": 46, "mirror": False,
            "align_mode": "mean_facing", "keep_xy_frac": 0.40,
            "overlay": "catch",
            "catch_cfg": dict(
                f_c=21, catch_chest=(52.0, -40.0, 136.0),
                open_n=(-0.40, 0.35, 0.85), open_a=(0.68, -0.68, 0.28),
                clav_l_up=10.0, clav_l_fwd=8.0, lpole_c=(0.65, 0.45, -0.62),
            ),
        },
        {
            "id": "Skill_Catch_Right", "category": "Catch", "side": "Right", "height_band": "Mid",
            "speed_min": 0.0, "speed_max": 650.0, "angle_deg_min": 20.0, "angle_deg_max": 125.0,
            "loop": False, "tags": ["Catch", "Stretch", "Right"],
            "cmu_id": "144_24", "window": (980, 1100), "out_n": 46, "mirror": False,
            "align_mode": "mean_facing", "keep_xy_frac": 0.40,
            "overlay": "catch",
            "catch_cfg": dict(
                f_c=21, catch_chest=(-24.0, -44.0, 134.0),
                open_n=(-0.65, 0.48, 0.58), open_a=(-0.55, -0.78, 0.28),
                clav_l_up=8.0, clav_l_fwd=12.0, hurley_across=-14.0, lpole_c=(0.35, -0.20, -0.92),
            ),
        },
        {
            "id": "Skill_Catch_HighLeap", "category": "Catch", "side": "Any", "height_band": "High",
            "speed_min": 0.0, "speed_max": 720.0, "angle_deg_min": -85.0, "angle_deg_max": 85.0,
            "loop": False, "tags": ["Catch", "HighField", "Aerial", "Leap"],
            "cmu_id": "16_03", "window": (132, 282), "out_n": 60, "mirror": False,
            "align_mode": "mean_facing", "keep_xy_frac": 0.35, "head_look_up_deg": -24.0,
            "overlay": "catch",
            "catch_cfg": dict(
                f_c=34, f_takeoff=12, f_land=51, catch_chest=(14.0, -24.0, 192.0),
                open_n=(-0.58, -0.78, -0.22), open_a=(-0.12, -0.28, 0.95),
                clav_l_up=18.0, clav_l_fwd=6.0, hurley_across=12.0, lpole_c=(0.35, 0.42, -0.84),
            ),
        },
        {
            "id": "Skill_Catch_Low", "category": "Catch", "side": "Any", "height_band": "Low",
            "speed_min": 0.0, "speed_max": 650.0, "angle_deg_min": -60.0, "angle_deg_max": 60.0,
            "loop": False, "tags": ["Catch", "Low", "Crouch"],
            "cmu_id": "141_11", "window": (162, 246), "out_n": 42, "mirror": False,
            "align_mode": "frame_facing", "align_frame_frac": 0.45, "root_mode": "treadmill_smooth", "keep_xy_frac": 0.25,
            "pel_dip_cm": 20.0, "extra_pitch_deg": 16.0,
            "overlay": "catch",
            "catch_cfg": dict(
                f_c=19, catch_chest=(16.0, -44.0, 80.0),
                open_n=(-0.22, 0.15, 0.96), open_a=(-0.15, -0.96, 0.22),
                clav_l_up=0.0, clav_l_fwd=6.0, lpole_c=(0.55, 0.55, -0.62),
            ),
        },

        # --- 4. LIFTS & FIRST TOUCH (3) ---
        {
            "id": "Skill_JabLift_Stand", "category": "Lift", "side": "Any", "height_band": "Ground",
            "speed_min": 0.0, "speed_max": 260.0, "angle_deg_min": -55.0, "angle_deg_max": 55.0,
            "loop": False, "tags": ["Lift", "JabLift", "Stand", "Ground"],
            "cmu_id": "02_06", "window": (716, 896), "out_n": 54, "mirror": False,
            "align_mode": "mean_facing", "keep_xy_frac": 0.35, "max_spine_pitch_deg": 52.0,
            "overlay": "lift", "lift_cfg": dict(f_c=25, roll_lift=False),
        },
        {
            "id": "Skill_JabLift_Run", "category": "Lift", "side": "Any", "height_band": "Ground",
            "speed_min": 220.0, "speed_max": 760.0, "angle_deg_min": -55.0, "angle_deg_max": 55.0,
            "loop": False, "tags": ["Lift", "JabLift", "Run", "Ground"],
            "cmu_id": "64_26", "window": (228, 396), "out_n": 45, "mirror": False,
            "run_donor": True, "pel_dip_cm": 24.0, "extra_pitch_deg": 24.0, "max_spine_pitch_deg": 54.0,
            "align_mode": "mean_facing", "keep_xy_frac": 0.25,
            "overlay": "lift", "lift_cfg": dict(f_c=21, roll_lift=False),
        },
        {
            "id": "Skill_RollLift_Run", "category": "Lift", "side": "Any", "height_band": "Ground",
            "speed_min": 180.0, "speed_max": 760.0, "angle_deg_min": -55.0, "angle_deg_max": 55.0,
            "loop": False, "tags": ["Lift", "RollLift", "Run", "Ground"],
            "cmu_id": "02_06", "window": (730, 880), "out_n": 42, "mirror": False,
            "run_donor": True, "pel_dip_cm": 24.0, "extra_pitch_deg": 20.0, "max_spine_pitch_deg": 54.0,
            "align_mode": "mean_facing", "keep_xy_frac": 0.25,
            "overlay": "lift", "lift_cfg": dict(f_c=19, roll_lift=True),
        },

        # --- 5. DYNAMIC SOLO (2) ---
        {
            "id": "Skill_Solo_TapLoop", "category": "Solo", "side": "Any", "height_band": "Mid",
            "speed_min": 140.0, "speed_max": 820.0, "angle_deg_min": -180.0, "angle_deg_max": 180.0,
            "loop": True, "tags": ["Solo", "Run", "Loop", "Tap"],
            "cmu_id": "16_45", "window": (7, 91), "out_n": 42, "mirror": False,
            "gait_cycle_shift": 42, "align_mode": "travel", "root_mode": "treadmill_linear",
            "head_look_down_deg": 12.0,
            "overlay": "solo",
        },
        {
            "id": "Skill_Solo_SwitchWeave", "category": "Solo", "side": "Any", "height_band": "Mid",
            "speed_min": 180.0, "speed_max": 760.0, "angle_deg_min": -95.0, "angle_deg_max": 95.0,
            "loop": False, "tags": ["Solo", "Weave", "Evade", "Run"],
            "cmu_id": "102_18", "window": (40, 160), "out_n": 54, "mirror": False,
            "align_mode": "init_travel", "root_mode": "treadmill_smooth", "keep_xy_frac": 0.25,
            "head_look_down_deg": 10.0,
            "overlay": "solo",
        },

        # --- 6. FEINTS & JOSTLING (4) ---
        {
            "id": "Skill_Feint_DummyLeft", "category": "Feint", "side": "Left", "height_band": "Mid",
            "speed_min": 80.0, "speed_max": 720.0, "angle_deg_min": -135.0, "angle_deg_max": -15.0,
            "loop": False, "tags": ["Feint", "Dummy", "Left", "Evade"],
            "cmu_id": "102_21", "window": (312, 444), "out_n": 54, "mirror": False,
            "align_mode": "frame_facing", "align_frame_frac": 0.30, "root_mode": "treadmill_smooth", "keep_xy_frac": 0.25,
            "overlay": "feint",
        },
        {
            "id": "Skill_Feint_DummyRight", "category": "Feint", "side": "Right", "height_band": "Mid",
            "speed_min": 80.0, "speed_max": 720.0, "angle_deg_min": 15.0, "angle_deg_max": 135.0,
            "loop": False, "tags": ["Feint", "Dummy", "Right", "Evade"],
            "cmu_id": "102_20", "window": (372, 504), "out_n": 54, "mirror": False,
            "align_mode": "frame_facing", "align_frame_frac": 0.30, "root_mode": "treadmill_smooth", "keep_xy_frac": 0.25,
            "overlay": "feint",
        },
        {
            "id": "Skill_Jostle_Left", "category": "Jostle", "side": "Left", "height_band": "Mid",
            "speed_min": 0.0, "speed_max": 620.0, "angle_deg_min": -135.0, "angle_deg_max": -20.0,
            "loop": True, "tags": ["Jostle", "Physical", "Shoulder", "Left", "Loop"],
            "cmu_id": "144_07", "window": (1340, 1460), "out_n": 48, "mirror": False,
            "align_mode": "mean_facing", "keep_xy_frac": 0.35, "jostle_roll_deg": 12.0, "pel_dip_cm": 6.0,
            "overlay": "jostle",
        },
        {
            "id": "Skill_Jostle_Right", "category": "Jostle", "side": "Right", "height_band": "Mid",
            "speed_min": 0.0, "speed_max": 620.0, "angle_deg_min": 20.0, "angle_deg_max": 135.0,
            "loop": True, "tags": ["Jostle", "Physical", "Shoulder", "Right", "Loop"],
            "cmu_id": "144_26", "window": (1440, 1560), "out_n": 48, "mirror": False,
            "align_mode": "mean_facing", "keep_xy_frac": 0.35, "jostle_roll_deg": -12.0, "pel_dip_cm": 6.0,
            "overlay": "jostle",
        },

        # --- 7. GOALKEEPER (2) ---
        {
            "id": "Skill_Keeper_DiveLeft", "category": "Keeper", "side": "Left", "height_band": "Mid",
            "speed_min": 0.0, "speed_max": 350.0, "angle_deg_min": -135.0, "angle_deg_max": -15.0,
            "loop": False, "tags": ["Keeper", "Save", "Dive", "Left"],
            "cmu_id": "141_05", "window": (122, 196), "out_n": 45, "mirror": True,
            "align_mode": "mean_facing", "root_mode": "keep_lateral_dive", "keep_xy_frac": 0.65,
            "dive_roll_deg": 32.0,
            "overlay": "keeper",
        },
        {
            "id": "Skill_Keeper_DiveRight", "category": "Keeper", "side": "Right", "height_band": "Mid",
            "speed_min": 0.0, "speed_max": 350.0, "angle_deg_min": 15.0, "angle_deg_max": 135.0,
            "loop": False, "tags": ["Keeper", "Save", "Dive", "Right"],
            "cmu_id": "141_05", "window": (122, 196), "out_n": 45, "mirror": False,
            "align_mode": "mean_facing", "root_mode": "keep_lateral_dive", "keep_xy_frac": 0.65,
            "dive_roll_deg": -32.0,
            "overlay": "keeper",
        },
    ]


# --------------------------------------------------------------------------------------------------- QA metrics
def compute_skill_qa(r: lib.RigModel, res: mc.Result, spec: dict, events: dict, f_c: int) -> dict:
    ix = r.idx
    sols = res.sols
    m = {}

    if spec["loop"]:
        pos_err = float(np.max(np.linalg.norm(sols[0].H - sols[-1].H, axis=1)))
        ang_err = 0.0
        for b in range(r.n):
            q0, q1 = res.quats[0][b], res.quats[-1][b]
            ang_err = max(ang_err, math.degrees(2.0 * math.acos(min(1.0, abs(float(q0 @ q1))))))
        m["loop_pos_cm"] = round(pos_err, 4)
        m["loop_deg"] = round(ang_err, 4)

    sole_min = min(
        float(pt[2])
        for side in ("l", "r")
        for so in sols
        for pt in mc.sole_points(r, so, side).values()
    )
    m["sole_min_z_cm"] = round(sole_min, 3)

    bas = np.array([so.H[ix["hurley_bas_r"]] for so in sols])
    grip = np.array([so.H[ix["hurley_grip_r"]] for so in sols])
    palm = np.array([so.H[ix["ball_carry_l"]] for so in sols])
    axis = (bas - grip) / lib.HURLEY_SWEET

    m["bas_min_z_cm"] = round(float(bas[:, 2].min()), 2)
    m["bas_max_z_cm"] = round(float(bas[:, 2].max()), 2)
    m["bas_z_ptp_cm"] = round(float(np.ptp(bas[:, 2])), 2)

    # Right fist distance from butt
    fist = np.array([so.H[ix["hand_r"]] + so.W[ix["hand_r"]] @ r.hurley_o for so in sols])
    butt = grip + axis * lib.HURLEY_BUTT
    overhang = np.einsum("ij,ij->i", fist - butt, axis)
    m["butt_to_right_fist_cm"] = [round(float(overhang.min()), 2), round(float(overhang.max()), 2)]

    # Locked two-hand grip gap on strikes
    if spec["category"] == "Strike":
        lock_f = int(round(events["lock_grip"] * TARGET_FPS))
        unlock_f = int(round(events["unlock_grip"] * TARGET_FPS))
        guide_grip = fist + axis * lib.HURLEY_LEFT_GRIP
        gap = np.linalg.norm(palm[lock_f:unlock_f + 1] - guide_grip[lock_f:unlock_f + 1], axis=1)
        m["locked_grip_gap_cm"] = round(float(gap.max()), 2)
        bas_vel = np.linalg.norm(np.diff(bas, axis=0), axis=1) * TARGET_FPS
        m["contact_bas_speed_cm_s"] = round(float(bas_vel[max(0, f_c - 1):min(len(bas_vel), f_c + 1)].max()), 0)

    # Shaft-to-torso ellipsoid ratio & helmet-cage distance
    chest = ix["spine_03"]
    head = ix["head"]
    centre, radii = np.array([0.0, 0.0, 125.0]), np.array([17.0, 9.5, 23.0])
    gaps = []
    for s, g, h in zip(sols, grip, axis):
        basis = r.R0[chest] @ s.W[chest].T
        b_c = (basis @ (g - s.H[chest]) + r.head0[chest] - centre) / radii
        d_c = (basis @ h) / radii
        gaps.append(np.linalg.norm(b_c + d_c * np.clip(-(b_c @ d_c) / max(float(d_c @ d_c), 1e-8), lib.HURLEY_BUTT, lib.HURLEY_TIP)))
    m["shaft_torso_gap_ratio"] = round(float(min(gaps)), 2)

    cage = np.array([s.H[head] + s.W[head] @ r.R0[head].T @ np.array([0.0, -3.0, 9.0]) for s in sols])
    along = np.clip(np.sum((cage - grip) * axis, axis=1), lib.HURLEY_BUTT, lib.HURLEY_TIP)
    m["cage_axis_gap_cm"] = round(float(np.linalg.norm(cage - grip - along[:, None] * axis, axis=1).min()), 2)

    m["wrist_bend_r_max_deg"] = round(max(mc.wrist_bend(r, so, "r") for so in sols), 1)
    m["wrist_bend_l_max_deg"] = round(max(mc.wrist_bend(r, so, "l") for so in sols), 1)
    m["reach_err_hands_cm"] = round(max(max(so.err.get("rh", 0.0), so.err.get("lh", 0.0)) for so in sols), 3)

    pel = np.array([so.H[ix["pelvis"]] for so in sols])
    m["pelvis_z_range_cm"] = [round(float(pel[:, 2].min()), 1), round(float(pel[:, 2].max()), 1)]
    return m


# --------------------------------------------------------------------------------------------------- contact sheet
def render_contact_sheet(rig, items: list, out_png: Path):
    """Render an 8x4 visual QA contact sheet at contact frame for all built skills."""
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_WORKBENCH"
    scene.render.image_settings.file_format = "PNG"
    scene.display.shading.light = "STUDIO"
    scene.display.shading.color_type = "MATERIAL"
    scene.display.shading.show_shadows = True
    scene.display.shading.background_type = "WORLD"
    tile = 200
    scene.render.resolution_x = tile
    scene.render.resolution_y = tile
    scene.render.resolution_percentage = 100
    scene.view_settings.view_transform = "Standard"
    scene.view_settings.look = "None"
    world = scene.world or bpy.data.worlds.new("_QA_SkillsWorld")
    scene.world = world
    world.use_nodes = False
    world.color = (0.36, 0.41, 0.46)

    bpy.ops.mesh.primitive_plane_add(size=500.0, location=(0.0, 0.0, -0.1))
    ground = bpy.context.active_object
    gmat = bpy.data.materials.new("_QA_SkillsTurf")
    gmat.diffuse_color = (0.16, 0.30, 0.14, 1.0)
    ground.data.materials.append(gmat)

    cam_data = bpy.data.cameras.new("_QA_SkillsCam")
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = 295.0
    cam_data.clip_start, cam_data.clip_end = 5.0, 40000.0
    cam = bpy.data.objects.new("_QA_SkillsCam", cam_data)
    bpy.context.collection.objects.link(cam)
    scene.camera = cam

    from mathutils import Vector
    target = Vector((0.0, -15.0, 114.0))
    cloc = Vector((-120.0, -320.0, 148.0))
    cam.location = cloc
    cam.rotation_euler = (target - cloc).to_track_quat("-Z", "Y").to_euler()

    cols = 8
    rows = int(math.ceil(len(items) / float(cols)))
    canvas = np.full((rows * tile, cols * tile, 4), 0.25, dtype=np.float32)
    canvas[:, :, 3] = 1.0
    tmp_png = out_png.with_name("_qa_skill_tile.png")
    scene.render.filepath = str(tmp_png)

    for idx_i, it in enumerate(items):
        ri, ci = divmod(idx_i, cols)
        act = bpy.data.actions[it["action"]]
        mc.assign(rig, act)
        scene.frame_set(int(it["contact_frame"]))
        bpy.context.view_layer.update()
        bpy.ops.render.render(write_still=True)
        img = bpy.data.images.load(str(tmp_png), check_existing=False)
        px = np.array(img.pixels[:], dtype=np.float32).reshape((tile, tile, 4))
        bpy.data.images.remove(img)
        y0 = (rows - 1 - ri) * tile
        x0 = ci * tile
        canvas[y0:y0 + tile, x0:x0 + tile] = px

    out_img = bpy.data.images.new("_QA_SkillsSheet", width=cols * tile, height=rows * tile, alpha=False)
    out_img.pixels.foreach_set(canvas.ravel())
    out_img.filepath_raw = str(out_png)
    out_img.file_format = "PNG"
    out_img.save()
    bpy.data.images.remove(out_img)
    if tmp_png.exists():
        tmp_png.unlink()
    bpy.data.objects.remove(cam, do_unlink=True)
    bpy.data.objects.remove(ground, do_unlink=True)
    print(f"[BuildHurlingSkillsMocap] wrote QA contact sheet: {out_png}")


# --------------------------------------------------------------------------------------------------- main
def parse_args():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path, default=REPO / "Saved" / "Fleet" / "F1B")
    parser.add_argument("--only", default="", help="Optional comma-separated skill IDs to build")
    parser.add_argument("--sheet", action="store_true", help="Render contact sheet PNG at contact frames")
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    args = parser.parse_args(argv)
    args.out = args.out.resolve()
    return args


def _build_run_donor(cache: BVHCache, out_n: int):
    """Build a smoothly tiled 16_45 real run trajectory of length out_n + 1 for running strikes & lifts."""
    base = cache.extract_window(
        "16_45", 7, 91, 42,
        mirror=False, align_mode="travel", root_mode="treadmill_linear",
        cyclic=True, gait_cycle_shift=42,
    )
    # Tile base cycle cleanly across out_n + 1 frames
    P = 42
    pos = np.zeros((out_n + 1, base["pos"].shape[1], 3), dtype=float)
    dels = np.zeros((out_n + 1, base["deltas"].shape[1], 3, 3), dtype=float)
    for f in range(out_n + 1):
        pos[f] = base["pos"][f % P]
        dels[f] = base["deltas"][f % P]
    return {**base, "pos": pos, "deltas": dels}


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

    r = lib.RigModel(rig, body, hurley)
    ash_leg_len = r.l_thigh + r.l_calf
    cache = BVHCache(args.out / "bvh", ash_leg_len)

    clips_dir = args.out / "Clips"
    clips_dir.mkdir(parents=True, exist_ok=True)
    only = {s.strip() for s in args.only.split(",") if s.strip()}

    specs = build_skill_specs()
    manifest_clips = []
    chooser_skills = []
    reference_data = {}
    source_ledger = {}
    sheet_items = []

    for spec in specs:
        sid = spec["id"]
        if only and sid not in only:
            continue

        n = int(spec["out_n"])
        w0, w1 = spec["window"]
        traj = cache.extract_window(
            spec["cmu_id"], w0, w1, n,
            mirror=bool(spec.get("mirror", False)),
            align_mode=spec.get("align_mode", "mean_facing"),
            align_frame_frac=float(spec.get("align_frame_frac", 0.5)),
            align_yaw_offset_deg=float(spec.get("align_yaw_offset_deg", 0.0)),
            yaw_compress=float(spec.get("yaw_compress", 1.0)),
            root_mode=spec.get("root_mode", "center_origin"),
            keep_xy_frac=float(spec.get("keep_xy_frac", 0.35)),
            cyclic=bool(spec["loop"]),
            gait_cycle_shift=int(spec.get("gait_cycle_shift", 0)),
        )
        run_traj = _build_run_donor(cache, n) if spec.get("run_donor", False) else None

        # Record source SHA-256 ledger (including 16_45 run donor if used)
        for cid in ([spec["cmu_id"]] + (["16_45"] if run_traj is not None else [])):
            _, info = cache.get(cid)
            ent = source_ledger.setdefault(cid, {
                "cmu_id": cid,
                "description": info["description"],
                "url": info["url"],
                "filename": info["filename"],
                "bytes": info["bytes"],
                "sha256": info["sha256"],
                "commit": CMU_COMMIT,
                "used_for": [],
            })
            asset_label = f"A_{sid}"
            if asset_label not in ent["used_for"]:
                ent["used_for"].append(asset_label)

        # Optional kinematic shaping (smooth crouch dip, aerial vertical leap, jostle/dive body roll)
        pel_offsets = np.zeros((n + 1, 3), dtype=float)
        extra_pel_rots = [None] * (n + 1)
        extra_spine_rots = [None] * (n + 1)
        foot_extra_lifts = [None] * (n + 1)
        head_looks = None

        if "pel_dip_cm" in spec:
            dip = float(spec["pel_dip_cm"])
            for f in range(n + 1):
                u = f / float(n)
                w = math.sin(math.pi * u) ** 1.3 if not spec["loop"] else 1.0
                pel_offsets[f, 2] -= dip * w

        if "extra_pitch_deg" in spec:
            ep = float(spec["extra_pitch_deg"])
            for f in range(n + 1):
                w = math.sin(math.pi * f / float(n)) ** 1.2
                extra_spine_rots[f] = lib.rx(ep * w)

        if "extra_spine_yaw_peak" in spec:
            y0, y1 = spec["extra_spine_yaw_peak"]
            r_deg = float(spec.get("extra_spine_roll", 0.0))
            for f in range(n + 1):
                u = f / float(n)
                yaw_d = y0 * math.sin(math.pi * min(1.0, u / 0.45)) if u < 0.45 else y1 * math.sin(math.pi * (u - 0.45) / 0.55)
                extra_spine_rots[f] = lib.euler(6.0 * math.sin(math.pi * u), r_deg * math.sin(math.pi * u), yaw_d)

        if "leap_cm" in spec:
            h_leap = float(spec["leap_cm"])
            f_pk = int(spec["leap_peak_f"])
            for f in range(n + 1):
                if 6 <= f <= 38:
                    # Smooth parabolic leap peaking at f_pk
                    u = (f - 6.0) / 32.0
                    arc = math.sin(math.pi * u) ** 1.25
                    pel_offsets[f, 2] += h_leap * arc
                    foot_extra_lifts[f] = {"l": 26.0 * arc, "r": 22.0 * arc}
                elif f < 6:
                    pel_offsets[f, 2] -= 8.0 * math.sin(math.pi * f / 6.0)
                else:
                    u_l = (f - 38.0) / max(1.0, n - 38.0)
                    pel_offsets[f, 2] -= 9.0 * math.sin(math.pi * u_l)

        if "jostle_roll_deg" in spec:
            jr = float(spec["jostle_roll_deg"])
            for f in range(n + 1):
                mod = 1.0 + 0.25 * math.sin(2.0 * math.pi * f / float(n))
                extra_spine_rots[f] = lib.euler(8.0, jr * mod, -0.4 * jr)

        if "dive_roll_deg" in spec:
            dr = float(spec["dive_roll_deg"])
            for f in range(n + 1):
                u = f / float(n)
                w = math.sin(math.pi * u) ** 1.35
                extra_pel_rots[f] = lib.ry(dr * 0.65 * w)
                extra_spine_rots[f] = lib.ry(dr * 0.45 * w)

        if "head_look_up_deg" in spec:
            hu = float(spec["head_look_up_deg"])
            head_looks = [(hu * math.sin(math.pi * f / float(n)), 0.0, 0.0) for f in range(n + 1)]
        elif "head_look_down_deg" in spec:
            hd = float(spec["head_look_down_deg"])
            head_looks = [(hd, 0.0, 0.0) for f in range(n + 1)]

        body_states = solve_mocap_body_sequence(
            r, traj,
            run_traj=run_traj,
            pel_offsets=pel_offsets,
            extra_pel_rots=extra_pel_rots,
            extra_spine_rots=extra_spine_rots,
            head_looks=head_looks,
            foot_extra_lifts=foot_extra_lifts,
            max_spine_pitch_deg=float(spec.get("max_spine_pitch_deg", 42.0)),
            floor_percentile=6.0 if ("leap_cm" in spec or spec["overlay"] == "keeper" or spec["cmu_id"] == "16_03") else 10.0,
        )

        # Apply analytic upper-body / hurley / hand solver
        ov = spec["overlay"]
        f_toss = None
        if ov == "strike":
            sols, events, f_c, f_toss = build_strike_overlay(r, body_states, spec["strike_cfg"])
            contact_bone = "hurley_bas_r"
        elif ov == "handpass":
            sols, events, f_c, f_toss = build_handpass_overlay(r, body_states, spec["hp_cfg"])
            contact_bone = "ball_carry_l"
        elif ov == "catch":
            sols, events, f_c = build_catch_overlay(r, body_states, spec["catch_cfg"])
            contact_bone = "ball_carry_l"
        elif ov == "lift":
            sols, events, f_c = build_lift_overlay(r, body_states, spec["lift_cfg"])
            contact_bone = "hurley_bas_r"
        elif ov == "solo":
            sols, events, f_c = build_solo_overlay(r, traj, body_states, loop=bool(spec["loop"]))
            contact_bone = "hurley_bas_r"
        elif ov == "feint":
            sols, events, f_c = build_feint_overlay(r, traj, body_states, spec["side"])
            contact_bone = "hurley_bas_r"
        elif ov == "jostle":
            sols, events, f_c = build_jostle_overlay(r, traj, body_states, spec["side"])
            contact_bone = "spine_03"
        elif ov == "keeper":
            sols, events, f_c = build_keeper_dive_overlay(r, body_states, spec["side"])
            contact_bone = "hurley_bas_r"
        else:
            raise ValueError(f"Unknown overlay type: {ov}")

        asset_name = f"A_{sid}"
        dummy_clip = mc.Clip(
            name=asset_name,
            n=n,
            family=spec["category"].lower(),
            loop=bool(spec["loop"]),
            speed=0.0,
            carry=(spec["category"] in ("Strike", "HandPass", "Catch", "Solo")),
            notes=f"Hybrid CMU {spec['cmu_id']} + analytic hurley solver for {sid}",
        )
        res = mc.Result(dummy_clip, sols, [{} for _ in sols])
        qa = compute_skill_qa(r, res, spec, events, f_c)

        # Strict Blender QA assertions
        if qa["sole_min_z_cm"] < -0.01:
            raise RuntimeError(f"{asset_name}: foot-floor penetration sole_min_z_cm={qa['sole_min_z_cm']}")
        if qa["bas_min_z_cm"] < 2.0:
            raise RuntimeError(f"{asset_name}: hurley bas too low bas_min_z_cm={qa['bas_min_z_cm']}")
        if spec["category"] == "Strike":
            bmin, bmax = qa["butt_to_right_fist_cm"]
            if bmin < 3.5 or bmax > 6.5:
                raise RuntimeError(f"{asset_name}: butt_to_right_fist_cm={qa['butt_to_right_fist_cm']} outside [3.5, 6.5]")
            if qa["locked_grip_gap_cm"] > 2.2:
                raise RuntimeError(f"{asset_name}: locked_grip_gap_cm={qa['locked_grip_gap_cm']} > 2.2 cm")
            if qa["shaft_torso_gap_ratio"] < 0.92:
                raise RuntimeError(f"{asset_name}: shaft_torso_gap_ratio={qa['shaft_torso_gap_ratio']} < 0.92")
        if spec["loop"]:
            if qa["loop_pos_cm"] > 0.02 or qa["loop_deg"] > 0.05:
                raise RuntimeError(f"{asset_name}: loop closure failed ({qa['loop_pos_cm']} cm, {qa['loop_deg']} deg)")

        action = mc.write_action(r, rig, res, fake_user=True)
        mc.assign(rig, action)
        b_pos_err, b_ang_err = mc.verify_against_blender(r, rig, res, frames=(0, f_c, n))
        qa["blender_verify_pos_cm"] = round(b_pos_err, 4)
        qa["blender_verify_ang_deg"] = round(b_ang_err, 4)
        if b_pos_err > 0.05 or b_ang_err > 0.25:
            raise RuntimeError(f"{asset_name}: Blender evaluation mismatch ({b_pos_err:.4f} cm, {b_ang_err:.3f} deg)")

        fbx_path = clips_dir / f"{asset_name}.fbx"
        common.export_animation(fbx_path, rig, action, frame_range=(0, n))

        # Reference UE mesh-space bone table for strict UE 5.7 parity verification
        sample_frames = sorted({0, n // 4, f_c, n // 2, (3 * n) // 4, n})
        ref_frames = {}
        for sf in sample_frames:
            so = sols[sf]
            ref_frames[str(sf)] = {
                bname: [round(float(v), 4) for v in common.ue_position(so.H[r.idx[bname]])]
                for bname in REFERENCE_BONES
            }
        reference_data[asset_name] = ref_frames

        contact_pt_ue = [round(float(v), 2) for v in common.ue_position(sols[f_c].H[r.idx[contact_bone]])]
        duration_s = round(n / TARGET_FPS, 4)
        contact_s = round(f_c / TARGET_FPS, 4)
        toss_s = round(f_toss / TARGET_FPS, 4) if f_toss is not None else 0.0

        chooser_entry = {
            "id": sid,
            "asset_path": f"/Game/Ashfield/Hurler/Skills/{asset_name}",
            "category": spec["category"],
            "side": spec["side"],
            "height_band": spec["height_band"],
            "speed_min": float(spec["speed_min"]),
            "speed_max": float(spec["speed_max"]),
            "angle_deg_min": float(spec["angle_deg_min"]),
            "angle_deg_max": float(spec["angle_deg_max"]),
            "duration_s": duration_s,
            "contact_s": contact_s,
            "toss_s": toss_s,
            "contact_point_mesh": contact_pt_ue,
            "loop": bool(spec["loop"]),
            "tags": list(spec["tags"]),
        }
        chooser_skills.append(chooser_entry)

        manifest_clips.append({
            "id": sid,
            "asset_name": asset_name,
            "file": f"Clips/{asset_name}.fbx",
            "category": spec["category"],
            "side": spec["side"],
            "frames": n + 1,
            "duration": duration_s,
            "contact_s": contact_s,
            "toss_s": toss_s,
            "contact_bone": contact_bone,
            "contact_point_mesh": contact_pt_ue,
            "loop": bool(spec["loop"]),
            "source_cmu_id": spec["cmu_id"],
            "run_donor_cmu_id": "16_45" if run_traj is not None else None,
            "mirrored": bool(spec.get("mirror", False)),
            "source_window": [int(w0), int(w1)],
            "events": events,
            "qa": qa,
        })
        sheet_items.append({"id": sid, "action": action.name, "contact_frame": f_c})

        grip_str = (
            f"butt={qa['butt_to_right_fist_cm'][0]:.1f}cm gap={qa['locked_grip_gap_cm']:.2f}cm"
            if spec["category"] == "Strike"
            else f"basZ=[{qa['bas_min_z_cm']:.1f},{qa['bas_max_z_cm']:.1f}]"
        )
        print(
            f"[BuildHurlingSkillsMocap] {asset_name:<30} {n+1:>2}f ({duration_s:.3f}s) "
            f"sole>={qa['sole_min_z_cm']:>4.2f} torso={qa['shaft_torso_gap_ratio']:>4.2f} "
            f"cage={qa['cage_axis_gap_cm']:>4.1f} reach={qa['reach_err_hands_cm']:>4.2f} "
            f"cp={contact_pt_ue} {grip_str}"
        )

    manifest = {
        "fps": int(TARGET_FPS),
        "skeleton": "SK_AshfieldHurler_Skeleton",
        "bone_count": len(r.names),
        "units": "centimetres",
        "axes": "Blender: -Y forward, +X left, +Z up (UE mesh space: +Y forward, +X left, +Z up)",
        "source_repository": f"https://github.com/{CMU_REPO}",
        "source_commit": CMU_COMMIT,
        "sources": sorted(source_ledger.values(), key=lambda x: x["cmu_id"]),
        "clips": manifest_clips,
    }
    (args.out / "skills_manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    (args.out / "skills_reference.json").write_text(json.dumps(reference_data, indent=1), encoding="utf-8")

    # Write official chooser manifest (only when building the full set, not --only partial runs)
    if not only:
        chooser_path = REPO / "Content" / "Ashfield" / "Data" / "hurling_skills_chooser.json"
        chooser_path.parent.mkdir(parents=True, exist_ok=True)
        chooser_doc = {
            "schema_version": 1,
            "skills": chooser_skills,
        }
        chooser_path.write_text(json.dumps(chooser_doc, indent=2) + "\n", encoding="utf-8")
        print(f"[BuildHurlingSkillsMocap] wrote chooser manifest ({len(chooser_skills)} skills): {chooser_path}")

    print(f"[BuildHurlingSkillsMocap] built {len(manifest_clips)} skill clips -> {args.out}")

    if args.sheet and sheet_items:
        render_contact_sheet(rig, sheet_items, args.out / "qa_skills_sheet.png")


if __name__ == "__main__":
    main()
