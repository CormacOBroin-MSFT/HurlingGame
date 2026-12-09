"""Extract 3D human body kinematics from any local video file or BVH mocap export.

Supports two commercial-safe backends:
  * ``mediapipe`` (default for video): Apache-2.0 MediaPipe Pose Landmarker Heavy
    (auto-downloaded to ``Saved/VideoMocap/models/pose_landmarker_heavy.task`` on first run).
    Extracts 33 3D world landmarks + 2D camera-plane root translation recovery, applies
    zero-phase One-Euro adaptive filtering + Savitzky-Golay smoothing, estimates the ground
    plane, locks stance foot contacts, and outputs 60 Hz Ashfield-space ``pose3d.json``.
  * ``bvh`` (auto-selected for ``.bvh`` inputs): parses Rokoko Vision, Move.ai, GVHMR,
    Mixamo, or CMU BVH files into the exact same 60 Hz ``pose3d.json`` contract.

Example:
    Saved\\VideoMocap\\venv\\Scripts\\python.exe Tools\\ExtractVideoPose3D.py ^
        --video Saved\\Fleet\\F1C\\test_hurler_strike.mp4 ^
        --out Saved\\Fleet\\F1C\\Out ^
        --fps 60 --overlay
"""

import argparse
import hashlib
import json
import math
import os
import sys
import urllib.request
from pathlib import Path

import numpy as np
from scipy.interpolate import PchipInterpolator
from scipy.signal import savgol_filter

REPO = Path(__file__).resolve().parents[1]
DEFAULT_MODEL_PATH = REPO / "Saved" / "VideoMocap" / "models" / "pose_landmarker_heavy.task"
MEDIAPIPE_HEAVY_URL = (
    "https://storage.googleapis.com/mediapipe-models/"
    "pose_landmarker/pose_landmarker_heavy/float16/latest/pose_landmarker_heavy.task"
)

# Canonical 28-joint Ashfield pose3d contract (+X left, -Y forward, +Z up, centimetres)
JOINT_NAMES = (
    "pelvis", "spine", "chest", "neck", "head", "nose",
    "shoulder_l", "elbow_l", "wrist_l", "pinky_l", "index_l", "thumb_l",
    "shoulder_r", "elbow_r", "wrist_r", "pinky_r", "index_r", "thumb_r",
    "hip_l", "knee_l", "ankle_l", "heel_l", "toe_l",
    "hip_r", "knee_r", "ankle_r", "heel_r", "toe_r",
)
JOINT_INDEX = {name: i for i, name in enumerate(JOINT_NAMES)}

# MediaPipe 33-landmark indices
MP = {
    "nose": 0,
    "left_eye_inner": 1, "left_eye": 2, "left_eye_outer": 3,
    "right_eye_inner": 4, "right_eye": 5, "right_eye_outer": 6,
    "left_ear": 7, "right_ear": 8,
    "mouth_left": 9, "mouth_right": 10,
    "left_shoulder": 11, "right_shoulder": 12,
    "left_elbow": 13, "right_elbow": 14,
    "left_wrist": 15, "right_wrist": 16,
    "left_pinky": 17, "right_pinky": 18,
    "left_index": 19, "right_index": 20,
    "left_thumb": 21, "right_thumb": 22,
    "left_hip": 23, "right_hip": 24,
    "left_knee": 25, "right_knee": 26,
    "left_ankle": 27, "right_ankle": 28,
    "left_heel": 29, "right_heel": 30,
    "left_foot_index": 31, "right_foot_index": 32,
}

# Pairs of (left_joint, right_joint) in JOINT_NAMES for --mirror
MIRROR_PAIRS = (
    ("shoulder_l", "shoulder_r"),
    ("elbow_l", "elbow_r"),
    ("wrist_l", "wrist_r"),
    ("pinky_l", "pinky_r"),
    ("index_l", "index_r"),
    ("thumb_l", "thumb_r"),
    ("hip_l", "hip_r"),
    ("knee_l", "knee_r"),
    ("ankle_l", "ankle_r"),
    ("heel_l", "heel_r"),
    ("toe_l", "toe_r"),
)

# 2D skeleton drawing connections for pose_overlay.png: (mp_a, mp_b, side_tag)
OVERLAY_CONNECTIONS = (
    (11, 12, "c"), (23, 24, "c"), (11, 23, "l"), (12, 24, "r"),
    (0, 7, "l"), (0, 8, "r"),
    (11, 13, "l"), (13, 15, "l"), (15, 19, "l"), (15, 21, "l"),
    (12, 14, "r"), (14, 16, "r"), (16, 20, "r"), (16, 22, "r"),
    (23, 25, "l"), (25, 27, "l"), (27, 29, "l"), (27, 31, "l"), (29, 31, "l"),
    (24, 26, "r"), (26, 28, "r"), (28, 30, "r"), (28, 32, "r"), (30, 32, "r"),
)

# Metric bone pairs used to estimate pixels-per-meter scale from 2D + 3D landmarks
SCALE_PAIRS = (
    (11, 23), (12, 24), (11, 12), (23, 24),
    (23, 25), (24, 26), (25, 27), (26, 28),
    (11, 13), (12, 14),
)

# Core body landmarks used for visibility diagnostics (exclude face/finger tips that frequently self-occlude)
CORE_MP_INDICES = (0, 11, 12, 13, 14, 15, 16, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32)


def _unit(v: np.ndarray) -> np.ndarray:
    n = float(np.linalg.norm(v))
    return v / n if n > 1e-9 else np.zeros_like(v)


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def ensure_mediapipe_model(model_path: Path) -> Path:
    model_path.parent.mkdir(parents=True, exist_ok=True)
    if model_path.exists() and model_path.stat().st_size > 1_000_000:
        return model_path
    print(f"[ExtractVideoPose3D] Downloading Apache-2.0 MediaPipe Pose Landmarker Heavy -> {model_path}")
    req = urllib.request.Request(
        MEDIAPIPE_HEAVY_URL,
        headers={"User-Agent": "Ashfield-VideoMocap/1.0"},
    )
    tmp_path = model_path.with_suffix(".download")
    with urllib.request.urlopen(req, timeout=120) as resp:
        data = resp.read()
    if len(data) < 1_000_000:
        raise RuntimeError(f"Downloaded MediaPipe model looks truncated ({len(data)} bytes)")
    tmp_path.write_bytes(data)
    tmp_path.replace(model_path)
    print(f"[ExtractVideoPose3D] Downloaded {len(data):,} bytes (sha256={_sha256(model_path)[:16]}...)")
    return model_path


# --------------------------------------------------------------------------------------------------- filters
def _one_euro_alpha(cutoff: float, dt: float) -> float:
    tau = 1.0 / (2.0 * math.pi * max(cutoff, 1e-4))
    return 1.0 / (1.0 + tau / max(dt, 1e-6))


def _one_euro_pass(series: np.ndarray, fps: float, min_cutoff: float, beta: float, d_cutoff: float) -> np.ndarray:
    """Single causal One-Euro filter pass on shape (F, ...)."""
    dt = 1.0 / max(fps, 1.0)
    out = np.empty_like(series, dtype=float)
    out[0] = series[0]
    dx_hat = np.zeros_like(series[0], dtype=float)
    a_d = _one_euro_alpha(d_cutoff, dt)
    for i in range(1, len(series)):
        dx = (series[i] - out[i - 1]) * fps
        dx_hat = a_d * dx + (1.0 - a_d) * dx_hat
        cutoff = min_cutoff + beta * np.abs(dx_hat)
        tau = 1.0 / (2.0 * math.pi * np.maximum(cutoff, 1e-4))
        a = 1.0 / (1.0 + tau / dt)
        out[i] = a * series[i] + (1.0 - a) * out[i - 1]
    return out


def one_euro_zero_phase(series: np.ndarray, fps: float, min_cutoff: float = 1.8,
                        beta: float = 0.08, d_cutoff: float = 1.0) -> np.ndarray:
    """Zero-phase (forward + backward) One-Euro filter eliminating lag on fast strikes."""
    if len(series) < 3 or min_cutoff <= 0.0:
        return series.copy()
    fwd = _one_euro_pass(series, fps, min_cutoff, beta, d_cutoff)
    bwd = _one_euro_pass(series[::-1], fps, min_cutoff, beta, d_cutoff)[::-1]
    return 0.5 * (fwd + bwd)


def apply_temporal_smoothing(joints: np.ndarray, fps: float, min_cutoff: float,
                             beta: float, savgol_window: int) -> np.ndarray:
    """Apply One-Euro adaptive filtering followed by light Savitzky-Golay cubic smoothing."""
    filtered = one_euro_zero_phase(joints, fps, min_cutoff=min_cutoff, beta=beta, d_cutoff=1.0)
    F = len(filtered)
    win = int(savgol_window)
    if win % 2 == 0:
        win += 1
    win = min(win, F if F % 2 == 1 else F - 1)
    if win >= 5:
        flat = filtered.reshape(F, -1)
        flat = savgol_filter(flat, window_length=win, polyorder=3, axis=0, mode="interp")
        filtered = flat.reshape(filtered.shape)
    return filtered


def _morph_clean_bool(mask: np.ndarray, min_run: int = 3) -> np.ndarray:
    """Remove isolated short gaps and short false spikes in a 1D boolean contact mask."""
    out = mask.astype(bool).copy()
    n = len(out)
    if n < 3:
        return out
    # Fill short False gaps inside True runs
    for target_val in (False, True):
        i = 0
        while i < n:
            if out[i] == target_val:
                j = i
                while j < n and out[j] == target_val:
                    j += 1
                if (j - i) < min_run and i > 0 and j < n:
                    out[i:j] = not target_val
                i = j
            else:
                i += 1
    return out


# --------------------------------------------------------------------------------------------------- MediaPipe backend
def _mp_to_canonical_28(w33: np.ndarray, vis33: np.ndarray):
    """Map MediaPipe 33 world landmarks (camera +X right, +Y down, +Z away; meters)
    into right-handed Z-up camera-world (+X right, +Y depth away, +Z up; metres) and 28 Ashfield joints."""
    # Pure right-handed Rx(+90 deg): (x, y, z) -> (x, z, -y), det = +1
    p = np.column_stack([w33[:, 0], w33[:, 2], -w33[:, 1]])
    v = vis33

    pelvis = 0.5 * (p[23] + p[24])
    chest = 0.5 * (p[11] + p[12])
    spine = 0.45 * pelvis + 0.55 * chest
    ears = 0.5 * (p[7] + p[8])
    eyes = 0.5 * (p[2] + p[5])
    # Neck sits ~35% from mid-shoulders toward mid-ears; head sits at mid-ears/eyes
    neck = 0.65 * chest + 0.35 * ears
    head = 0.55 * ears + 0.45 * eyes

    j = np.zeros((len(JOINT_NAMES), 3), dtype=float)
    jv = np.zeros(len(JOINT_NAMES), dtype=float)

    def put(name, pos, conf):
        idx = JOINT_INDEX[name]
        j[idx] = pos
        jv[idx] = float(conf)

    put("pelvis", pelvis, 0.5 * (v[23] + v[24]))
    put("spine", spine, 0.25 * (v[11] + v[12] + v[23] + v[24]))
    put("chest", chest, 0.5 * (v[11] + v[12]))
    put("neck", neck, 0.25 * (v[11] + v[12] + v[7] + v[8]))
    put("head", head, 0.25 * (v[7] + v[8] + v[2] + v[5]))
    put("nose", p[0], v[0])

    direct = (
        ("shoulder_l", 11), ("elbow_l", 13), ("wrist_l", 15),
        ("pinky_l", 17), ("index_l", 19), ("thumb_l", 21),
        ("shoulder_r", 12), ("elbow_r", 14), ("wrist_r", 16),
        ("pinky_r", 18), ("index_r", 20), ("thumb_r", 22),
        ("hip_l", 23), ("knee_l", 25), ("ankle_l", 27), ("heel_l", 29), ("toe_l", 31),
        ("hip_r", 24), ("knee_r", 26), ("ankle_r", 28), ("heel_r", 30), ("toe_r", 32),
    )
    for name, mp_i in direct:
        put(name, p[mp_i], v[mp_i])
    return j, jv


def _estimate_px_per_meter(lm2d_px: np.ndarray, w33_zup: np.ndarray, vis33: np.ndarray) -> float:
    """Estimate apparent camera scale (pixels per meter) at the actor's depth from visible bone pairs."""
    ratios = []
    for a, b in SCALE_PAIRS:
        if vis33[a] < 0.45 or vis33[b] < 0.45:
            continue
        d3 = float(np.linalg.norm(w33_zup[a, [0, 2]] - w33_zup[b, [0, 2]]))
        if d3 < 0.12:
            continue
        d2 = float(np.linalg.norm(lm2d_px[a] - lm2d_px[b]))
        if d2 > 8.0:
            ratios.append(d2 / d3)
    if not ratios:
        return 0.0
    return float(np.median(ratios))


def _draw_overlay_frame(bgr: np.ndarray, lm2d: np.ndarray | None, vis33: np.ndarray | None,
                        frame_idx: int, time_s: float, mean_vis: float,
                        contact_l: bool, contact_r: bool) -> np.ndarray:
    import cv2
    img = bgr.copy()
    h, w = img.shape[:2]
    if lm2d is not None and vis33 is not None:
        pts = [(int(round(lm2d[k, 0] * w)), int(round(lm2d[k, 1] * h))) for k in range(33)]
        colors = {"l": (255, 220, 40), "r": (40, 165, 255), "c": (235, 235, 235)}
        for a, b, tag in OVERLAY_CONNECTIONS:
            if vis33[a] > 0.25 and vis33[b] > 0.25:
                cv2.line(img, pts[a], pts[b], colors[tag], max(2, w // 320), cv2.LINE_AA)
        for k in CORE_MP_INDICES:
            if vis33[k] > 0.25:
                col = (60, 240, 90) if vis33[k] >= 0.70 else (0, 200, 255)
                cv2.circle(img, pts[k], max(3, w // 220), col, -1, cv2.LINE_AA)
                cv2.circle(img, pts[k], max(3, w // 220), (15, 15, 15), 1, cv2.LINE_AA)

    # Top HUD bar
    bar_h = max(34, h // 15)
    overlay = img.copy()
    cv2.rectangle(overlay, (0, 0), (w, bar_h), (18, 22, 28), -1)
    cv2.addWeighted(overlay, 0.72, img, 0.28, 0.0, img)

    font = cv2.FONT_HERSHEY_SIMPLEX
    scale = max(0.42, min(0.75, w / 950.0))
    stance_txt = "L+R" if (contact_l and contact_r) else ("L-STANCE" if contact_l else ("R-STANCE" if contact_r else "AIR"))
    hud = f"f{frame_idx:03d} {time_s:.2f}s | vis {mean_vis * 100:.0f}% | {stance_txt}"
    cv2.putText(img, hud, (10, int(bar_h * 0.70)), font, scale, (245, 248, 252), 1, cv2.LINE_AA)
    return img


def extract_mediapipe(video_path: Path, model_path: Path, start_s: float, end_s: float | None,
                      min_det_conf: float, min_trk_conf: float,
                      want_overlay: bool, overlay_count: int):
    import cv2
    import mediapipe as mp
    from mediapipe.tasks import python as mp_py
    from mediapipe.tasks.python import vision

    model_path = ensure_mediapipe_model(model_path)
    cap = cv2.VideoCapture(str(video_path))
    if not cap.isOpened():
        raise RuntimeError(f"Could not open video file: {video_path}")

    src_fps = float(cap.get(cv2.CAP_PROP_FPS) or 0.0)
    if src_fps <= 1.0 or src_fps > 1000.0:
        src_fps = 30.0
    total_video_frames = int(cap.get(cv2.CAP_PROP_FRAME_COUNT) or 0)
    width = int(cap.get(cv2.CAP_PROP_FRAME_WIDTH) or 0)
    height = int(cap.get(cv2.CAP_PROP_FRAME_HEIGHT) or 0)

    start_frame = max(0, int(round(start_s * src_fps)))
    end_frame = total_video_frames if end_s is None else min(total_video_frames, int(round(end_s * src_fps)))
    if end_frame <= start_frame:
        end_frame = total_video_frames if total_video_frames > start_frame else start_frame + 1

    if start_frame > 0:
        cap.set(cv2.CAP_PROP_POS_FRAMES, start_frame)

    video_opts = vision.PoseLandmarkerOptions(
        base_options=mp_py.BaseOptions(model_asset_path=str(model_path)),
        running_mode=vision.RunningMode.VIDEO,
        num_poses=1,
        min_pose_detection_confidence=min_det_conf,
        min_pose_presence_confidence=min_det_conf,
        min_tracking_confidence=min_trk_conf,
    )
    image_opts = vision.PoseLandmarkerOptions(
        base_options=mp_py.BaseOptions(model_asset_path=str(model_path)),
        running_mode=vision.RunningMode.IMAGE,
        num_poses=1,
        min_pose_detection_confidence=max(0.25, min_det_conf - 0.15),
        min_pose_presence_confidence=max(0.25, min_det_conf - 0.15),
    )

    timestamps = []
    raw_joints = []
    raw_vis = []
    detected_flags = []
    hip_2d_px = []
    px_per_m = []
    lm2d_list = []
    vis33_list = []
    raw_bgr_frames = {}

    # Decide which frame indices we want to retain raw RGB for overlay strip
    n_expected = max(1, end_frame - start_frame)
    overlay_src_indices = set(np.linspace(0, max(0, n_expected - 1), overlay_count).round().astype(int).tolist()) if want_overlay else set()

    with vision.PoseLandmarker.create_from_options(video_opts) as vid_det, \
         vision.PoseLandmarker.create_from_options(image_opts) as img_det:
        rel_idx = 0
        last_ts_ms = -1
        while True:
            abs_idx = start_frame + rel_idx
            if end_s is not None and abs_idx >= end_frame:
                break
            ok, bgr = cap.read()
            if not ok:
                break
            if width == 0 or height == 0:
                height, width = bgr.shape[:2]

            t_s = rel_idx / src_fps
            ts_ms = max(last_ts_ms + 1, int(round(t_s * 1000.0)))
            last_ts_ms = ts_ms

            rgb = cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)
            mp_img = mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb)
            res = vid_det.detect_for_video(mp_img, ts_ms)
            if not res.pose_world_landmarks or not res.pose_landmarks:
                res = img_det.detect(mp_img)

            timestamps.append(t_s)
            if want_overlay and rel_idx in overlay_src_indices:
                raw_bgr_frames[rel_idx] = bgr.copy()

            if res.pose_world_landmarks and res.pose_landmarks:
                wlm = res.pose_world_landmarks[0]
                ilm = res.pose_landmarks[0]
                w33 = np.array([[lm.x, lm.y, lm.z] for lm in wlm], dtype=float)
                vis33 = np.array([float(getattr(lm, "visibility", 1.0)) for lm in ilm], dtype=float)
                lm2d = np.array([[lm.x, lm.y] for lm in ilm], dtype=float)
                lm2d_px = np.column_stack([lm2d[:, 0] * width, lm2d[:, 1] * height])

                j28, jv28 = _mp_to_canonical_28(w33, vis33)
                w33_zup = np.column_stack([w33[:, 0], w33[:, 2], -w33[:, 1]])
                scale_pm = _estimate_px_per_meter(lm2d_px, w33_zup, vis33)

                raw_joints.append(j28)
                raw_vis.append(jv28)
                detected_flags.append(True)
                hip_2d_px.append(0.5 * (lm2d_px[23] + lm2d_px[24]))
                px_per_m.append(scale_pm)
                lm2d_list.append(lm2d)
                vis33_list.append(vis33)
            else:
                raw_joints.append(np.full((len(JOINT_NAMES), 3), np.nan, dtype=float))
                raw_vis.append(np.zeros(len(JOINT_NAMES), dtype=float))
                detected_flags.append(False)
                hip_2d_px.append(np.array([np.nan, np.nan], dtype=float))
                px_per_m.append(0.0)
                lm2d_list.append(None)
                vis33_list.append(None)
            rel_idx += 1

    cap.release()
    if not timestamps:
        raise RuntimeError(f"No frames read from video: {video_path}")

    timestamps = np.asarray(timestamps, dtype=float)
    raw_joints = np.asarray(raw_joints, dtype=float)  # (F_src, 28, 3) metres, hip-centered
    raw_vis = np.asarray(raw_vis, dtype=float)
    detected_flags = np.asarray(detected_flags, dtype=bool)
    hip_2d_px = np.asarray(hip_2d_px, dtype=float)
    px_per_m = np.asarray(px_per_m, dtype=float)

    det_count = int(detected_flags.sum())
    if det_count < 2:
        raise RuntimeError(f"MediaPipe detected pose on only {det_count}/{len(timestamps)} frames")

    # Fill missing frames / very low-confidence joints via smooth PCHIP interpolation
    valid_idx = np.where(detected_flags)[0]
    for ji in range(len(JOINT_NAMES)):
        good = detected_flags & (raw_vis[:, ji] >= 0.15) & np.all(np.isfinite(raw_joints[:, ji, :]), axis=1)
        if good.sum() < 2:
            good = valid_idx
        else:
            good = np.where(good)[0]
        if len(good) < len(timestamps):
            for c in range(3):
                interp = PchipInterpolator(timestamps[good], raw_joints[good, ji, c], extrapolate=True)
                miss = np.setdiff1d(np.arange(len(timestamps)), good)
                clamped_t = np.clip(timestamps[miss], timestamps[good[0]], timestamps[good[-1]])
                raw_joints[miss, ji, c] = interp(clamped_t)

    # Interpolate 2D hip position and robust pixels-per-meter scale
    good_s = np.where(px_per_m > 20.0)[0]
    if len(good_s) >= 2:
        scale_med = float(np.median(px_per_m[good_s]))
        scale_series = np.interp(timestamps, timestamps[good_s], px_per_m[good_s])
        # Heavy smoothing on pixel scale so monocular limb foreshortening never pumps root Z
        scale_series = one_euro_zero_phase(scale_series, src_fps, min_cutoff=0.5, beta=0.01)
        scale_series = np.clip(scale_series, 0.5 * scale_med, 1.8 * scale_med)
    else:
        scale_series = np.full(len(timestamps), max(height * 0.45, 200.0), dtype=float)

    good_h = np.where(np.all(np.isfinite(hip_2d_px), axis=1))[0]
    for c in range(2):
        hip_2d_px[:, c] = np.interp(timestamps, timestamps[good_h], hip_2d_px[good_h, c])

    # Camera-plane metric hip displacement (metres, +X right, +Z up) relative to frame 0
    hip_cam_dx = (hip_2d_px[:, 0] - hip_2d_px[0, 0]) / scale_series
    hip_cam_dz = -(hip_2d_px[:, 1] - hip_2d_px[0, 1]) / scale_series
    cam_root_m = np.column_stack([hip_cam_dx, np.zeros_like(hip_cam_dx), hip_cam_dz])

    # Convert to centimetres and add camera-plane X displacement (vertical Z will be fused with foot contact below)
    joints_cm = raw_joints * 100.0
    cam_root_cm = cam_root_m * 100.0

    # Check MediaPipe Z orientation sanity: nose should lie forward of head along (left x up) on average
    l_hip = joints_cm[:, JOINT_INDEX["hip_l"]]
    r_hip = joints_cm[:, JOINT_INDEX["hip_r"]]
    l_sh = joints_cm[:, JOINT_INDEX["shoulder_l"]]
    r_sh = joints_cm[:, JOINT_INDEX["shoulder_r"]]
    left_xy = 0.65 * (l_hip[:, :2] - r_hip[:, :2]) + 0.35 * (l_sh[:, :2] - r_sh[:, :2])
    fwd_xy = np.column_stack([left_xy[:, 1], -left_xy[:, 0]])
    nose_vec = joints_cm[:, JOINT_INDEX["nose"], :2] - joints_cm[:, JOINT_INDEX["head"], :2]
    dots = np.sum(fwd_xy * nose_vec, axis=1)
    if float(np.median(dots)) < -1.0:
        # Rare edge case if model version flips camera depth sign: flip depth Y cleanly
        joints_cm[:, :, 1] *= -1.0

    source_info = {
        "path": str(video_path),
        "src_fps": round(src_fps, 4),
        "src_frames": int(len(timestamps)),
        "width": int(width),
        "height": int(height),
        "start_s": round(float(start_s), 4),
        "end_s": round(float(start_s + timestamps[-1]), 4),
        "model": str(model_path.name),
    }
    overlay_bundle = {
        "bgr_frames": raw_bgr_frames,
        "lm2d": lm2d_list,
        "vis33": vis33_list,
        "timestamps": timestamps,
        "src_indices": sorted(overlay_src_indices),
    } if want_overlay else None

    return {
        "backend": "mediapipe_pose_landmarker_heavy",
        "timestamps": timestamps,
        "joints_cm": joints_cm,
        "cam_root_cm": cam_root_cm,
        "vis": raw_vis,
        "detected": detected_flags,
        "source": source_info,
        "overlay": overlay_bundle,
    }


# --------------------------------------------------------------------------------------------------- BVH backend
def _rot_axis(ch: str, deg: float) -> np.ndarray:
    r = math.radians(deg)
    c, s = math.cos(r), math.sin(r)
    if ch == "Xrotation":
        return np.array([[1.0, 0.0, 0.0], [0.0, c, -s], [0.0, s, c]], dtype=float)
    if ch == "Yrotation":
        return np.array([[c, 0.0, s], [0.0, 1.0, 0.0], [-s, 0.0, c]], dtype=float)
    return np.array([[c, -s, 0.0], [s, c, 0.0], [0.0, 0.0, 1.0]], dtype=float)


BVH_ALIASES = {
    "pelvis": ("hips", "pelvis", "root", "hip", "mixamorig:hips"),
    "spine": ("spine", "lowerback", "spine1", "spine_01", "abdomen", "mixamorig:spine"),
    "chest": ("spine2", "spine1", "chest", "spine_03", "upperback", "torso", "mixamorig:spine2"),
    "neck": ("neck", "neck1", "mixamorig:neck"),
    "head": ("head", "mixamorig:head"),
    "shoulder_l": ("leftarm", "leftupperarm", "upperarm_l", "l_upperarm", "leftshoulder", "lshoulder", "mixamorig:leftarm"),
    "elbow_l": ("leftforearm", "leftlowerarm", "lowerarm_l", "l_forearm", "leftelbow", "mixamorig:leftforearm"),
    "wrist_l": ("lefthand", "hand_l", "l_hand", "leftwrist", "mixamorig:lefthand"),
    "shoulder_r": ("rightarm", "rightupperarm", "upperarm_r", "r_upperarm", "rightshoulder", "rshoulder", "mixamorig:rightarm"),
    "elbow_r": ("rightforearm", "rightlowerarm", "lowerarm_r", "r_forearm", "rightelbow", "mixamorig:rightforearm"),
    "wrist_r": ("righthand", "hand_r", "r_hand", "rightwrist", "mixamorig:righthand"),
    "hip_l": ("leftupleg", "lefthip", "thigh_l", "l_thigh", "lhip", "mixamorig:leftupleg"),
    "knee_l": ("leftleg", "leftknee", "calf_l", "l_shin", "leftshin", "mixamorig:leftleg"),
    "ankle_l": ("leftfoot", "foot_l", "l_foot", "leftankle", "mixamorig:leftfoot"),
    "toe_l": ("lefttoebase", "lefttoe", "ball_l", "l_toe", "leftfootend", "mixamorig:lefttoebase"),
    "hip_r": ("rightupleg", "righthip", "thigh_r", "r_thigh", "rhip", "mixamorig:rightupleg"),
    "knee_r": ("rightleg", "rightknee", "calf_r", "r_shin", "rightshin", "mixamorig:rightleg"),
    "ankle_r": ("rightfoot", "foot_r", "r_foot", "rightankle", "mixamorig:rightfoot"),
    "toe_r": ("righttoebase", "righttoe", "ball_r", "r_toe", "rightfootend", "mixamorig:righttoebase"),
}


def extract_bvh(bvh_path: Path, start_s: float, end_s: float | None):
    """Parse any standard BVH file (Rokoko Vision, Move.ai, GVHMR, CMU, Mixamo) into 28 Ashfield joints."""
    lines = bvh_path.read_text(encoding="utf-8", errors="ignore").splitlines()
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
            stack.append(-(stack[-1] + 100))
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
    frame_time = float(lines[i + 1].split()[2])
    src_fps = 1.0 / max(frame_time, 1e-5)
    i += 2
    rows = []
    for line in lines[i:i + nframes]:
        if line.strip():
            rows.append([float(x) for x in line.split()])
    raw = np.array(rows, dtype=float)
    J = len(names)
    ch_slices = []
    col = 0
    for ch in ch_list:
        ch_slices.append((col, ch))
        col += len(ch)

    f0 = max(0, int(round(start_s * src_fps)))
    f1 = len(raw) if end_s is None else min(len(raw), int(round(end_s * src_fps)))
    if f1 <= f0:
        f1 = len(raw)

    sel = list(range(f0, f1))
    F = len(sel)
    pos = np.zeros((F, J, 3), dtype=float)
    rot = np.zeros((F, J, 3, 3), dtype=float)
    for fi, sf in enumerate(sel):
        row = raw[sf]
        for k in range(J):
            c0, chs = ch_slices[k]
            t = offsets[k].copy()
            R = np.eye(3)
            for j_i, c in enumerate(chs):
                v = row[c0 + j_i]
                if c == "Xposition":
                    t[0] = v
                elif c == "Yposition":
                    t[1] = v
                elif c == "Zposition":
                    t[2] = v
                else:
                    R = R @ _rot_axis(c, v)
            p = parents[k]
            if p < 0:
                pos[fi, k] = t
                rot[fi, k] = R
            else:
                pos[fi, k] = pos[fi, p] + rot[fi, p] @ t
                rot[fi, k] = rot[fi, p] @ R

    # Detect up-axis: standard BVH is +Y up (+X left, +Y up, +Z fwd), some tools export +Z up
    low_names = {n.lower(): k for k, n in enumerate(names)}
    def find_joint(key):
        for cand in BVH_ALIASES[key]:
            if cand in low_names:
                return low_names[cand]
        # Substring fallback
        for cand in BVH_ALIASES[key]:
            for nm, idx_k in low_names.items():
                if cand in nm:
                    return idx_k
        return None

    jmap = {k: find_joint(k) for k in BVH_ALIASES}
    if jmap["pelvis"] is None or jmap["hip_l"] is None or jmap["hip_r"] is None:
        raise RuntimeError(f"BVH {bvh_path.name} missing required hip/pelvis joints (found: {names[:12]})")

    head_i = jmap["head"] if jmap["head"] is not None else jmap["chest"]
    head_delta = np.mean(pos[:, head_i] - pos[:, jmap["pelvis"]], axis=0)
    if abs(head_delta[2]) > abs(head_delta[1]):
        # Already Z-up
        pos_zup = pos.copy()
    else:
        # Y-up (+X left, +Y up, +Z fwd) -> Z-up (+X left, -Y fwd, +Z up)
        M = np.array([[1.0, 0.0, 0.0], [0.0, 0.0, -1.0], [0.0, 1.0, 0.0]], dtype=float)
        pos_zup = np.einsum("ij,fkj->fki", M, pos)

    # Auto-scale units to centimetres using thigh + shin leg length (~90.8 cm for 182 cm athlete)
    kl, al, hl = jmap["knee_l"], jmap["ankle_l"], jmap["hip_l"]
    if kl is not None and al is not None:
        leg_u = float(np.median(np.linalg.norm(pos_zup[:, kl] - pos_zup[:, hl], axis=1)
                                + np.linalg.norm(pos_zup[:, al] - pos_zup[:, kl], axis=1)))
        unit_scale = 90.8 / max(leg_u, 1e-4)
    else:
        unit_scale = 100.0 if abs(head_delta).max() < 3.0 else 1.0
    pos_cm = pos_zup * unit_scale

    joints_cm = np.zeros((F, len(JOINT_NAMES), 3), dtype=float)
    for name in ("pelvis", "spine", "chest", "neck", "head",
                 "shoulder_l", "elbow_l", "wrist_l", "shoulder_r", "elbow_r", "wrist_r",
                 "hip_l", "knee_l", "ankle_l", "toe_l", "hip_r", "knee_r", "ankle_r", "toe_r"):
        bi = jmap.get(name)
        if bi is not None:
            joints_cm[:, JOINT_INDEX[name]] = pos_cm[:, bi]

    # Fill derived joints cleanly if missing
    if jmap["chest"] is None:
        joints_cm[:, JOINT_INDEX["chest"]] = 0.5 * (joints_cm[:, JOINT_INDEX["shoulder_l"]] + joints_cm[:, JOINT_INDEX["shoulder_r"]])
    if jmap["spine"] is None:
        joints_cm[:, JOINT_INDEX["spine"]] = 0.5 * (joints_cm[:, JOINT_INDEX["pelvis"]] + joints_cm[:, JOINT_INDEX["chest"]])
    if jmap["neck"] is None:
        joints_cm[:, JOINT_INDEX["neck"]] = 0.7 * joints_cm[:, JOINT_INDEX["chest"]] + 0.3 * joints_cm[:, JOINT_INDEX["head"]]
    for side in ("l", "r"):
        ank = joints_cm[:, JOINT_INDEX[f"ankle_{side}"]]
        toe = joints_cm[:, JOINT_INDEX[f"toe_{side}"]]
        if jmap[f"toe_{side}"] is None:
            toe = ank + np.array([0.0, -14.0, -6.0])
            joints_cm[:, JOINT_INDEX[f"toe_{side}"]] = toe
        fwd = np.array([_unit(toe[f] - ank[f]) for f in range(F)])
        joints_cm[:, JOINT_INDEX[f"heel_{side}"]] = ank - 5.0 * fwd + np.array([0.0, 0.0, -6.0])
        wr = joints_cm[:, JOINT_INDEX[f"wrist_{side}"]]
        el = joints_cm[:, JOINT_INDEX[f"elbow_{side}"]]
        hdir = np.array([_unit(wr[f] - el[f]) for f in range(F)])
        joints_cm[:, JOINT_INDEX[f"index_{side}"]] = wr + 10.0 * hdir
        joints_cm[:, JOINT_INDEX[f"pinky_{side}"]] = wr + 9.0 * hdir
        joints_cm[:, JOINT_INDEX[f"thumb_{side}"]] = wr + 6.0 * hdir

    # Nose synthesized slightly forward of head using hip/shoulder cross
    for f in range(F):
        left = _unit(joints_cm[f, JOINT_INDEX["shoulder_l"]] - joints_cm[f, JOINT_INDEX["shoulder_r"]])
        fwd = _unit(np.cross(left, np.array([0.0, 0.0, 1.0])))
        joints_cm[f, JOINT_INDEX["nose"]] = joints_cm[f, JOINT_INDEX["head"]] + 12.0 * fwd

    timestamps = np.arange(F, dtype=float) / src_fps
    pel_root = joints_cm[:, JOINT_INDEX["pelvis"]].copy()
    joints_rel = joints_cm - pel_root[:, None, :]
    return {
        "backend": "bvh",
        "timestamps": timestamps,
        "joints_cm": joints_rel,
        "cam_root_cm": pel_root - pel_root[0:1],
        "vis": np.ones((F, len(JOINT_NAMES)), dtype=float),
        "detected": np.ones(F, dtype=bool),
        "source": {
            "path": str(bvh_path),
            "src_fps": round(src_fps, 4),
            "src_frames": int(F),
            "start_s": round(float(start_s), 4),
            "end_s": round(float(start_s + timestamps[-1]), 4),
        },
        "overlay": None,
    }


# --------------------------------------------------------------------------------------------------- post-processing
def align_and_ground(joints_rel_cm: np.ndarray, cam_root_cm: np.ndarray, fps: float,
                     mirror: bool, smooth_cutoff: float, smooth_beta: float, savgol_window: int,
                     is_bvh: bool):
    """Canonical Ashfield alignment (+X left, -Y forward, +Z up), One-Euro + SavGol filtering,
    ground-plane leveling, stance foot-contact detection & floor locking, and kinematic odometry."""
    F = len(joints_rel_cm)

    # 1. Estimate canonical actor facing direction across clip from median hip/shoulder left axis
    l_hip = joints_rel_cm[:, JOINT_INDEX["hip_l"], :2]
    r_hip = joints_rel_cm[:, JOINT_INDEX["hip_r"], :2]
    l_sh = joints_rel_cm[:, JOINT_INDEX["shoulder_l"], :2]
    r_sh = joints_rel_cm[:, JOINT_INDEX["shoulder_r"], :2]
    left_vec = np.median(0.70 * (l_hip - r_hip) + 0.30 * (l_sh - r_sh), axis=0)
    left_xy = _unit(left_vec)
    if np.linalg.norm(left_xy) < 1e-6:
        left_xy = np.array([1.0, 0.0])
    # Forward in Z-up right-handed space: left x up = (left_y, -left_x)
    fwd_xy = _unit(np.array([left_xy[1], -left_xy[0]]))
    # Rotation R_align mapping fwd_xy -> (0, -1) and left_xy -> (1, 0):
    R_align = np.array([
        [-fwd_xy[1],  fwd_xy[0], 0.0],
        [-fwd_xy[0], -fwd_xy[1], 0.0],
        [       0.0,        0.0, 1.0],
    ], dtype=float)

    joints = np.einsum("ij,fkj->fki", R_align, joints_rel_cm)
    cam_root = np.einsum("ij,fj->fi", R_align, cam_root_cm)

    # 2. Optional mirror (swap left/right joints + flip lateral X)
    if mirror:
        joints[:, :, 0] *= -1.0
        cam_root[:, 0] *= -1.0
        for jl, jr in MIRROR_PAIRS:
            il, ir = JOINT_INDEX[jl], JOINT_INDEX[jr]
            tmp = joints[:, il].copy()
            joints[:, il] = joints[:, ir]
            joints[:, ir] = tmp

    # 3. Ground-plane tilt leveling (handles gently tilted handheld phones without distorting flat shots)
    # Estimate body vertical axis from median (pelvis -> chest) when feet are noisy, and lowest foot plane
    heel_l = joints[:, JOINT_INDEX["heel_l"]]
    toe_l = joints[:, JOINT_INDEX["toe_l"]]
    heel_r = joints[:, JOINT_INDEX["heel_r"]]
    toe_r = joints[:, JOINT_INDEX["toe_r"]]
    foot_pts = np.concatenate([heel_l, toe_l, heel_r, toe_r], axis=0)
    z_cut = float(np.percentile(foot_pts[:, 2], 25))
    low_pts = foot_pts[foot_pts[:, 2] <= z_cut + 4.0]
    ground_tilt_deg = 0.0
    if len(low_pts) >= 12 and not is_bvh:
        spread = float(np.max(np.ptp(low_pts[:, :2], axis=0)))
        if spread > 35.0:
            centered = low_pts - low_pts.mean(axis=0)
            _, _, vh = np.linalg.svd(centered, full_matrices=False)
            normal = vh[-1]
            if normal[2] < 0:
                normal = -normal
            tilt_rad = math.acos(float(np.clip(normal[2], -1.0, 1.0)))
            tilt_deg = math.degrees(tilt_rad)
            # Only level mild camera pitch/roll (1.5 .. 14 deg) so dynamic kicks don't tilt the floor
            if 1.5 < tilt_deg <= 14.0:
                axis = _unit(np.cross(normal, np.array([0.0, 0.0, 1.0])))
                x, y, z = axis
                c, s = math.cos(tilt_rad * 0.65), math.sin(tilt_rad * 0.65)
                k = 1.0 - c
                R_lvl = np.array([
                    [c + x * x * k, x * y * k - z * s, x * z * k + y * s],
                    [y * x * k + z * s, c + y * y * k, y * z * k - x * s],
                    [z * x * k - y * s, z * y * k + x * s, c + z * z * k],
                ], dtype=float)
                joints = np.einsum("ij,fkj->fki", R_lvl, joints)
                ground_tilt_deg = round(tilt_deg * 0.65, 2)

    # 4. Temporal filtering: zero-phase One-Euro + Savitzky-Golay
    if not is_bvh:
        joints = apply_temporal_smoothing(joints, fps, smooth_cutoff, smooth_beta, savgol_window)
        cam_root = apply_temporal_smoothing(cam_root[:, None, :], fps, min(smooth_cutoff, 1.5), smooth_beta * 0.5, savgol_window)[:, 0, :]
    else:
        # Very light smoothing for BVH only if explicitly requested via low cutoff
        if smooth_cutoff < 10.0:
            joints = one_euro_zero_phase(joints, fps, min_cutoff=max(smooth_cutoff, 4.0), beta=0.2)

    # 5. Vertical floor grounding + airborne jump fusion
    # In hip-centered space, min_foot_z_rel[f] is negative (around -85..-95 cm during stance).
    # For grounded frames, pelvis height above floor = -min_foot_z_rel[f].
    # For airborne frames (both feet clearly lifted in camera-plane Z), fuse cam_root[:, 2]!
    low_l_rel = np.minimum(joints[:, JOINT_INDEX["heel_l"], 2], joints[:, JOINT_INDEX["toe_l"], 2])
    low_r_rel = np.minimum(joints[:, JOINT_INDEX["heel_r"], 2], joints[:, JOINT_INDEX["toe_r"], 2])
    min_foot_rel = np.minimum(low_l_rel, low_r_rel)

    # Baseline grounded pelvis height when standing/striding
    base_pelvis_z = -float(np.percentile(min_foot_rel, 12))
    # Combine hip-relative floor tracking with camera-plane vertical displacement for jumps:
    # Camera-plane delta relative to the lowest 15% grounded frames
    cam_z_ref = float(np.percentile(cam_root[:, 2], 15))
    cam_z_above = np.maximum(0.0, cam_root[:, 2] - cam_z_ref)

    if is_bvh:
        pelvis_z = cam_root[:, 2] - float(np.percentile(cam_root[:, 2] + min_foot_rel, 8))
    else:
        # Grounded height from foot-to-hip span; if camera sees genuine vertical leap (>14 cm), add lift smoothly
        grounded_z = -min_foot_rel
        # Smooth grounded pelvis Z gently so monocular ankle noise doesn't jiggle pelvis
        grounded_z_smooth = one_euro_zero_phase(grounded_z, fps, min_cutoff=2.2, beta=0.06)
        jump_excess = np.maximum(0.0, cam_z_above - 14.0)
        pelvis_z = grounded_z_smooth + jump_excess

    world_joints = joints.copy()
    world_joints[:, :, 2] += pelvis_z[:, None]

    # Align lowest 8th-percentile sole height cleanly to z = 0.0
    low_l_z = np.minimum(world_joints[:, JOINT_INDEX["heel_l"], 2], world_joints[:, JOINT_INDEX["toe_l"], 2])
    low_r_z = np.minimum(world_joints[:, JOINT_INDEX["heel_r"], 2], world_joints[:, JOINT_INDEX["toe_r"], 2])
    z_floor = float(np.percentile(np.minimum(low_l_z, low_r_z), 8))
    world_joints[:, :, 2] -= z_floor

    # 6. Stance foot-contact detection & vertical contact locking
    dt = 1.0 / max(fps, 1.0)
    contacts = {}
    for side in ("l", "r"):
        hi = JOINT_INDEX[f"heel_{side}"]
        ti = JOINT_INDEX[f"toe_{side}"]
        ai = JOINT_INDEX[f"ankle_{side}"]
        low_z = np.minimum(world_joints[:, hi, 2], world_joints[:, ti, 2])
        vz = np.abs(np.gradient(low_z, dt))
        # Contact when foot sole is near floor (<= 7.5 cm) and not moving rapidly vertically (<= 85 cm/s)
        c_raw = (low_z <= 7.5) & (vz <= 85.0)
        c_clean = _morph_clean_bool(c_raw, min_run=max(2, int(round(0.05 * fps))))
        contacts[side] = c_clean

        # Smooth contact weight (3-frame box filter for gentle ease-in/out)
        w = c_clean.astype(float)
        if F >= 5:
            ker = np.array([0.2, 0.3, 0.3, 0.2]) if F == 5 else np.array([0.15, 0.22, 0.26, 0.22, 0.15])
            pad = len(ker) // 2
            w = np.convolve(np.pad(w, (pad, pad), mode="edge"), ker, mode="valid")[:F]

        # Lock stance foot vertical floor contact smoothly to z = 0.0 and clamp any penetration < 0
        for f in range(F):
            lz = min(world_joints[f, hi, 2], world_joints[f, ti, 2])
            if w[f] > 1e-3:
                dz = -lz * w[f]
                world_joints[f, hi, 2] += dz
                world_joints[f, ti, 2] += dz
                world_joints[f, ai, 2] += dz
            # Hard zero-penetration clamp
            lz2 = min(world_joints[f, hi, 2], world_joints[f, ti, 2])
            if lz2 < 0.0:
                world_joints[f, hi, 2] -= lz2
                world_joints[f, ti, 2] -= lz2
                world_joints[f, ai, 2] -= lz2

    # 7. Estimate horizontal root velocity (cm/s) via stance-foot kinematic odometry + camera-plane motion
    root_vel = np.zeros((F, 3), dtype=float)
    pel_rel_vel = np.zeros((F, 2), dtype=float)
    for side in ("l", "r"):
        ai = JOINT_INDEX[f"ankle_{side}"]
        foot_rel_xy = world_joints[:, ai, :2] - world_joints[:, JOINT_INDEX["pelvis"], :2]
        v_foot = np.gradient(foot_rel_xy, dt, axis=0)
        # During stance, foot is stationary on ground -> pelvis vel = -v_foot
        mask = contacts[side].astype(float)[:, None]
        pel_rel_vel += (-v_foot) * mask
    denom = (contacts["l"].astype(float) + contacts["r"].astype(float))[:, None]
    has_c = denom[:, 0] > 0.5
    odom_xy = np.zeros((F, 2), dtype=float)
    odom_xy[has_c] = pel_rel_vel[has_c] / denom[has_c]
    if has_c.sum() >= 2:
        t_idx = np.arange(F, dtype=float)
        good_c = np.where(has_c)[0]
        for c in range(2):
            odom_xy[:, c] = np.interp(t_idx, t_idx[good_c], odom_xy[good_c, c])
    cam_v_xy = np.gradient(cam_root[:, :2], dt, axis=0)
    # Blend odometry (works for panning camera) and camera-plane motion
    vel_xy = cam_v_xy if is_bvh else (0.75 * odom_xy + 0.25 * cam_v_xy)
    vel_xy = one_euro_zero_phase(vel_xy, fps, min_cutoff=1.2, beta=0.05)
    vel_z = np.gradient(world_joints[:, JOINT_INDEX["pelvis"], 2], dt)
    root_vel[:, :2] = vel_xy
    root_vel[:, 2] = vel_z

    return world_joints, contacts["l"], contacts["r"], root_vel, ground_tilt_deg


def resample_pose(timestamps: np.ndarray, joints: np.ndarray, vis: np.ndarray,
                  detected: np.ndarray, cam_root: np.ndarray, target_fps: float):
    """Resample extracted pose arrays onto an exact uniform target_fps grid."""
    duration = float(timestamps[-1] - timestamps[0])
    if duration <= 1e-5:
        return timestamps.copy(), joints.copy(), vis.copy(), detected.copy(), cam_root.copy()
    n_intervals = max(2, int(round(duration * target_fps)))
    t_out = np.linspace(timestamps[0], timestamps[-1], n_intervals + 1)

    F_out = len(t_out)
    J = joints.shape[1]
    j_out = np.empty((F_out, J, 3), dtype=float)
    v_out = np.empty((F_out, J), dtype=float)
    for ji in range(J):
        for c in range(3):
            j_out[:, ji, c] = PchipInterpolator(timestamps, joints[:, ji, c])(t_out)
        v_out[:, ji] = np.interp(t_out, timestamps, vis[:, ji])

    cam_out = np.empty((F_out, 3), dtype=float)
    for c in range(3):
        cam_out[:, c] = PchipInterpolator(timestamps, cam_root[:, c])(t_out)

    # Nearest-neighbor boolean detection flag
    nearest = np.clip(np.searchsorted(timestamps, t_out), 0, len(timestamps) - 1)
    det_out = detected[nearest]
    return t_out, j_out, v_out, det_out, cam_out


def compute_kinematic_diagnostics(joints: np.ndarray, vis: np.ndarray, detected_src: np.ndarray,
                                  contact_l: np.ndarray, contact_r: np.ndarray,
                                  root_vel: np.ndarray, fps: float, ground_tilt_deg: float,
                                  filter_cfg: dict) -> dict:
    dt = 1.0 / max(fps, 1.0)
    # Hip yaw angular velocity
    hip_l = joints[:, JOINT_INDEX["hip_l"], :2]
    hip_r = joints[:, JOINT_INDEX["hip_r"], :2]
    lv = hip_l - hip_r
    hip_yaw = np.unwrap(np.arctan2(lv[:, 1], lv[:, 0]))
    hip_ang_vel = np.abs(np.degrees(np.gradient(hip_yaw, dt)))

    sh_l = joints[:, JOINT_INDEX["shoulder_l"], :2]
    sh_r = joints[:, JOINT_INDEX["shoulder_r"], :2]
    sv = sh_l - sh_r
    sh_yaw = np.unwrap(np.arctan2(sv[:, 1], sv[:, 0]))
    sh_ang_vel = np.abs(np.degrees(np.gradient(sh_yaw, dt)))

    # Hand speeds relative to chest (swing/pass detection diagnostic)
    chest = joints[:, JOINT_INDEX["chest"]]
    hl_rel = joints[:, JOINT_INDEX["wrist_l"]] - chest
    hr_rel = joints[:, JOINT_INDEX["wrist_r"]] - chest
    hl_spd = np.linalg.norm(np.gradient(hl_rel, dt, axis=0), axis=1)
    hr_spd = np.linalg.norm(np.gradient(hr_rel, dt, axis=0), axis=1)

    core_idx = [JOINT_INDEX[n] for n in (
        "pelvis", "chest", "head",
        "shoulder_l", "elbow_l", "wrist_l", "shoulder_r", "elbow_r", "wrist_r",
        "hip_l", "knee_l", "ankle_l", "hip_r", "knee_r", "ankle_r",
    )]
    frame_vis = np.mean(vis[:, core_idx], axis=1)
    horiz_spd = np.linalg.norm(root_vel[:, :2], axis=1)

    return {
        "detected_frames": int(detected_src.sum()),
        "total_src_frames": int(len(detected_src)),
        "detection_rate": round(float(detected_src.mean()), 4),
        "mean_visibility": round(float(frame_vis.mean()), 4),
        "min_visibility": round(float(frame_vis.min()), 4),
        "mean_speed_cm_s": round(float(horiz_spd.mean()), 1),
        "peak_speed_cm_s": round(float(horiz_spd.max()), 1),
        "peak_hip_angular_vel_deg_s": round(float(hip_ang_vel.max()), 1),
        "peak_shoulder_angular_vel_deg_s": round(float(sh_ang_vel.max()), 1),
        "peak_hand_l_speed_cm_s": round(float(hl_spd.max()), 1),
        "peak_hand_r_speed_cm_s": round(float(hr_spd.max()), 1),
        "ground_tilt_deg": round(float(ground_tilt_deg), 2),
        "stance_fraction_l": round(float(contact_l.mean()), 3),
        "stance_fraction_r": round(float(contact_r.mean()), 3),
        "filter": filter_cfg,
    }


def write_overlay_strip(overlay_bundle: dict, t_out: np.ndarray,
                        contact_l: np.ndarray, contact_r: np.ndarray,
                        out_dir: Path, mirror: bool):
    import cv2

    bgr_map = overlay_bundle["bgr_frames"]
    lm2d_list = overlay_bundle["lm2d"]
    vis33_list = overlay_bundle["vis33"]
    src_ts = overlay_bundle["timestamps"]
    src_indices = overlay_bundle["src_indices"]
    if not bgr_map:
        return None

    tile_w = 320
    annotated_tiles = []
    raw_dir = out_dir / "qa_input_frames"
    ov_dir = out_dir / "qa_overlay_frames"
    raw_dir.mkdir(parents=True, exist_ok=True)
    ov_dir.mkdir(parents=True, exist_ok=True)

    keyframe_meta = []
    for k_i, src_i in enumerate(src_indices):
        if src_i not in bgr_map:
            continue
        bgr = bgr_map[src_i]
        t_s = float(src_ts[src_i])
        out_f = int(np.argmin(np.abs(t_out - t_s)))
        lm2d = lm2d_list[src_i]
        vis33 = vis33_list[src_i]
        mean_v = float(np.mean(vis33[list(CORE_MP_INDICES)])) if vis33 is not None else 0.0
        cl = bool(contact_l[out_f])
        cr = bool(contact_r[out_f])
        ann = _draw_overlay_frame(bgr, lm2d, vis33, out_f, t_s, mean_v, cl, cr)
        if mirror:
            bgr_save = cv2.flip(bgr, 1)
            ann_save = cv2.flip(ann, 1)
        else:
            bgr_save = bgr
            ann_save = ann

        h, w = bgr_save.shape[:2]
        tile_h = max(120, int(round(tile_w * (h / float(w)))))
        cv2.imwrite(str(raw_dir / f"frame_{k_i:02d}.png"), cv2.resize(bgr_save, (tile_w, tile_h), interpolation=cv2.INTER_AREA))
        tile_ann = cv2.resize(ann_save, (tile_w, tile_h), interpolation=cv2.INTER_AREA)
        cv2.imwrite(str(ov_dir / f"frame_{k_i:02d}.png"), tile_ann)
        annotated_tiles.append(tile_ann)
        keyframe_meta.append({"index": k_i, "src_frame": int(src_i), "out_frame": int(out_f), "time_s": round(t_s, 4)})

    if not annotated_tiles:
        return None
    strip = np.concatenate(annotated_tiles, axis=1)
    strip_path = out_dir / "pose_overlay.png"
    cv2.imwrite(str(strip_path), strip)
    return {"strip": str(strip_path), "keyframes": keyframe_meta}


# --------------------------------------------------------------------------------------------------- CLI
def parse_args():
    p = argparse.ArgumentParser(description="Extract 60 Hz 3D human pose JSON from video or BVH.")
    p.add_argument("--video", "--input", dest="video", required=True, type=Path,
                   help="Path to input video (.mp4/.mov/.webm/.avi/.mkv) or .bvh file.")
    p.add_argument("--out", required=True, type=Path, help="Output directory for pose3d.json and pose_overlay.png.")
    p.add_argument("--backend", choices=("auto", "mediapipe", "bvh"), default="auto",
                   help="Pose extraction backend (default: auto-detect by file extension).")
    p.add_argument("--model", type=Path, default=DEFAULT_MODEL_PATH,
                   help="Path to MediaPipe pose_landmarker_heavy.task (auto-downloaded if absent).")
    p.add_argument("--start", type=float, default=0.0, help="Trim start time in seconds (default 0.0).")
    p.add_argument("--end", type=float, default=None, help="Trim end time in seconds (default full clip).")
    p.add_argument("--fps", type=float, default=60.0, help="Resampled output frame rate in Hz (default 60.0).")
    p.add_argument("--mirror", action="store_true", help="Mirror left/right body kinematics.")
    p.add_argument("--smooth-cutoff", type=float, default=1.8,
                   help="One-Euro adaptive filter min cutoff Hz (lower = smoother, higher = snappier; default 1.8).")
    p.add_argument("--smooth-beta", type=float, default=0.08,
                   help="One-Euro speed slope beta (higher preserves fast strike snap; default 0.08).")
    p.add_argument("--savgol-window", type=int, default=7,
                   help="Savitzky-Golay cubic window in 60 Hz frames (odd >= 5, 0 to disable; default 7).")
    p.add_argument("--min-det-conf", type=float, default=0.45, help="MediaPipe detection confidence (default 0.45).")
    p.add_argument("--min-trk-conf", type=float, default=0.45, help="MediaPipe tracking confidence (default 0.45).")
    p.add_argument("--overlay", action="store_true", help="Write visual skeleton-overlay strip pose_overlay.png.")
    p.add_argument("--overlay-frames", type=int, default=6, help="Number of keyframes in pose_overlay.png (default 6).")
    return p.parse_args()


def main():
    args = parse_args()
    video_path = args.video.resolve()
    if not video_path.exists():
        raise FileNotFoundError(f"Input file not found: {video_path}")
    out_dir = args.out.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    backend = args.backend
    if backend == "auto":
        backend = "bvh" if video_path.suffix.lower() == ".bvh" else "mediapipe"

    if backend == "bvh":
        raw = extract_bvh(video_path, args.start, args.end)
    else:
        raw = extract_mediapipe(
            video_path, args.model.resolve(), args.start, args.end,
            args.min_det_conf, args.min_trk_conf,
            args.overlay, max(2, args.overlay_frames),
        )

    t_out, j_out, v_out, det_out, cam_out = resample_pose(
        raw["timestamps"], raw["joints_cm"], raw["vis"], raw["detected"], raw["cam_root_cm"], args.fps
    )
    world_joints, contact_l, contact_r, root_vel, ground_tilt_deg = align_and_ground(
        j_out, cam_out, args.fps, args.mirror,
        args.smooth_cutoff, args.smooth_beta, args.savgol_window,
        is_bvh=(backend == "bvh"),
    )

    filter_cfg = {
        "one_euro_min_cutoff": float(args.smooth_cutoff),
        "one_euro_beta": float(args.smooth_beta),
        "savgol_window": int(args.savgol_window),
    }
    diag = compute_kinematic_diagnostics(
        world_joints, v_out, raw["detected"], contact_l, contact_r, root_vel,
        args.fps, ground_tilt_deg, filter_cfg,
    )

    overlay_info = None
    if args.overlay and raw.get("overlay") is not None:
        overlay_info = write_overlay_strip(raw["overlay"], t_out, contact_l, contact_r, out_dir, args.mirror)

    core_idx = [JOINT_INDEX[n] for n in (
        "pelvis", "chest", "head",
        "shoulder_l", "elbow_l", "wrist_l", "shoulder_r", "elbow_r", "wrist_r",
        "hip_l", "knee_l", "ankle_l", "hip_r", "knee_r", "ankle_r",
    )]

    frames_payload = []
    for f in range(len(t_out)):
        joints_dict = {
            name: [round(float(x), 3) for x in world_joints[f, i]]
            for i, name in enumerate(JOINT_NAMES)
        }
        vis_dict = {
            name: round(float(v_out[f, i]), 3)
            for i, name in enumerate(JOINT_NAMES)
        }
        frames_payload.append({
            "frame": int(f),
            "time_s": round(float(t_out[f] - t_out[0]), 5),
            "detected": bool(det_out[f]),
            "mean_visibility": round(float(np.mean(v_out[f, core_idx])), 3),
            "contact_l": bool(contact_l[f]),
            "contact_r": bool(contact_r[f]),
            "root_vel_cm_s": [round(float(x), 2) for x in root_vel[f]],
            "joints": joints_dict,
            "visibility": vis_dict,
        })

    src_meta = dict(raw["source"])
    src_meta["mirrored"] = bool(args.mirror)
    payload = {
        "schema_version": 1,
        "backend": raw["backend"],
        "source": src_meta,
        "fps": round(float(args.fps), 4),
        "frame_count": int(len(t_out)),
        "duration_s": round(float(t_out[-1] - t_out[0]), 5),
        "units": "centimetres",
        "axes": "Ashfield Blender: +X left, -Y forward, +Z up",
        "diagnostics": diag,
        "overlay": overlay_info,
        "joint_names": list(JOINT_NAMES),
        "frames": frames_payload,
    }

    pose_path = out_dir / "pose3d.json"
    pose_path.write_text(json.dumps(payload, indent=1), encoding="utf-8")
    print(
        f"[ExtractVideoPose3D] backend={raw['backend']} frames={len(t_out)} ({payload['duration_s']:.2f}s @ {args.fps:.0f}Hz) "
        f"detected={diag['detected_frames']}/{diag['total_src_frames']} ({diag['detection_rate'] * 100:.1f}%) "
        f"mean_vis={diag['mean_visibility']:.3f} speed={diag['mean_speed_cm_s']:.1f}cm/s "
        f"stanceL={diag['stance_fraction_l']:.2f} stanceR={diag['stance_fraction_r']:.2f} -> {pose_path}"
    )


if __name__ == "__main__":
    main()
