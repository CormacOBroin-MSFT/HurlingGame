"""Automated shot-cut detection, multi-person tracking, occlusion filtering, and single-player crop extraction.

Designed strictly for user-supplied local video files (smartphone recordings, club Veo/Hudl tactical footage,
or licensed coaching videos). Detects camera cuts so tracks never cross a broadcast cut, tracks all visible
players with Apache-2.0 MediaPipe ObjectDetector (EfficientDet-Lite2, COCO person class) + optimal Hungarian
IoU/velocity matching, filters out occluded / distant / edge-clipped tracklets, identifies high-energy
kinesthetic action windows, and exports jitter-free stabilized single-player MP4 clips ready for
``Tools/ExtractVideoPose3D.py``.

Example:
    Saved\\VideoMocap\\venv\\Scripts\\python.exe Tools\\AutoClipSinglePlayer.py ^
        --video Saved\\Fleet\\F1C\\test_multiplayer_match.mp4 ^
        --out Saved\\Fleet\\F1C\\IsolatedClips ^
        --max-clips 3
"""

import argparse
import hashlib
import json
import math
import urllib.request
from pathlib import Path

import cv2
import numpy as np
from scipy.optimize import linear_sum_assignment

REPO = Path(__file__).resolve().parents[1]
DEFAULT_DETECTOR_PATH = REPO / "Saved" / "VideoMocap" / "models" / "efficientdet_lite2.tflite"
EFFICIENTDET_URL = (
    "https://storage.googleapis.com/mediapipe-models/"
    "object_detector/efficientdet_lite2/int8/latest/efficientdet_lite2.tflite"
)


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def ensure_person_detector(model_path: Path) -> Path:
    model_path.parent.mkdir(parents=True, exist_ok=True)
    if model_path.exists() and model_path.stat().st_size > 1_000_000:
        return model_path
    print(f"[AutoClipSinglePlayer] Downloading Apache-2.0 EfficientDet-Lite2 person detector -> {model_path}")
    req = urllib.request.Request(EFFICIENTDET_URL, headers={"User-Agent": "Ashfield-VideoMocap/1.0"})
    tmp = model_path.with_suffix(".download")
    with urllib.request.urlopen(req, timeout=120) as resp:
        data = resp.read()
    if len(data) < 1_000_000:
        raise RuntimeError(f"Downloaded detector model looks truncated ({len(data)} bytes)")
    tmp.write_bytes(data)
    tmp.replace(model_path)
    print(f"[AutoClipSinglePlayer] Downloaded {len(data):,} bytes (sha256={_sha256(model_path)[:16]}...)")
    return model_path


# --------------------------------------------------------------------------------------------------- geometry + IoU
def _box_iou(a: np.ndarray, b: np.ndarray) -> float:
    x1 = max(float(a[0]), float(b[0]))
    y1 = max(float(a[1]), float(b[1]))
    x2 = min(float(a[2]), float(b[2]))
    y2 = min(float(a[3]), float(b[3]))
    iw = max(0.0, x2 - x1)
    ih = max(0.0, y2 - y1)
    inter = iw * ih
    if inter <= 0.0:
        return 0.0
    area_a = max(1e-6, float((a[2] - a[0]) * (a[3] - a[1])))
    area_b = max(1e-6, float((b[2] - b[0]) * (b[3] - b[1])))
    return inter / (area_a + area_b - inter)


def _nms_boxes(boxes: list[tuple[np.ndarray, float]], iou_thresh: float = 0.60) -> list[tuple[np.ndarray, float]]:
    if len(boxes) <= 1:
        return boxes
    ordered = sorted(boxes, key=lambda x: x[1], reverse=True)
    kept = []
    for box, score in ordered:
        if all(_box_iou(box, kb) < iou_thresh for kb, _ in kept):
            kept.append((box, score))
    return kept


def _xyxy_to_cxywh(b: np.ndarray) -> np.ndarray:
    w = max(1.0, float(b[2] - b[0]))
    h = max(1.0, float(b[3] - b[1]))
    return np.array([0.5 * (b[0] + b[2]), 0.5 * (b[1] + b[3]), w, h], dtype=float)


def _zero_phase_ema(arr: np.ndarray, alpha: float) -> np.ndarray:
    """Zero-phase forward-backward exponential moving average for jitter-free gimbal cropping."""
    if len(arr) < 3 or alpha >= 0.999:
        return arr.copy()
    fwd = np.empty_like(arr, dtype=float)
    fwd[0] = arr[0]
    for i in range(1, len(arr)):
        fwd[i] = alpha * arr[i] + (1.0 - alpha) * fwd[i - 1]
    bwd = np.empty_like(arr, dtype=float)
    bwd[-1] = arr[-1]
    for i in range(len(arr) - 2, -1, -1):
        bwd[i] = alpha * arr[i] + (1.0 - alpha) * bwd[i + 1]
    return 0.5 * (fwd + bwd)


def _morph_clean(mask: np.ndarray, min_run: int = 3) -> np.ndarray:
    out = mask.astype(bool).copy()
    n = len(out)
    for target in (False, True):
        i = 0
        while i < n:
            if out[i] == target:
                j = i
                while j < n and out[j] == target:
                    j += 1
                if (j - i) < min_run and i > 0 and j < n:
                    out[i:j] = not target
                i = j
            else:
                i += 1
    return out


# --------------------------------------------------------------------------------------------------- shot detection
def _frame_signature(bgr: np.ndarray):
    small = cv2.resize(bgr, (160, 90), interpolation=cv2.INTER_AREA)
    hsv = cv2.cvtColor(small, cv2.COLOR_BGR2HSV)
    hist_hs = cv2.calcHist([hsv], [0, 1], None, [16, 8], [0, 180, 0, 256])
    cv2.normalize(hist_hs, hist_hs, 0.0, 1.0, cv2.NORM_MINMAX)
    hist_v = cv2.calcHist([hsv], [2], None, [16], [0, 256])
    cv2.normalize(hist_v, hist_v, 0.0, 1.0, cv2.NORM_MINMAX)
    luma = cv2.cvtColor(small, cv2.COLOR_BGR2GRAY).astype(np.float32) / 255.0
    return hist_hs, hist_v, luma


def _shot_delta(sig_a, sig_b) -> tuple[float, float]:
    hs_a, v_a, y_a = sig_a
    hs_b, v_b, y_b = sig_b
    d_hs = float(cv2.compareHist(hs_a, hs_b, cv2.HISTCMP_BHATTACHARYYA))
    d_v = float(cv2.compareHist(v_a, v_b, cv2.HISTCMP_BHATTACHARYYA))
    hist_dist = 0.70 * d_hs + 0.30 * d_v
    luma_delta = float(np.mean(np.abs(y_a - y_b)))
    return hist_dist, luma_delta


# --------------------------------------------------------------------------------------------------- tracker
class PlayerTrack:
    def __init__(self, track_id: int, shot_idx: int, frame_idx: int, box_xyxy: np.ndarray,
                 score: float, max_other_iou: float, edge_clipped: bool):
        self.track_id = track_id
        self.shot_idx = shot_idx
        self.state = _xyxy_to_cxywh(box_xyxy)  # [cx, cy, w, h]
        self.vel = np.zeros(2, dtype=float)
        self.last_frame = frame_idx
        self.missed = 0
        self.obs = [{
            "frame": int(frame_idx),
            "box": box_xyxy.astype(float).copy(),
            "score": float(score),
            "other_iou": float(max_other_iou),
            "edge_clipped": bool(edge_clipped),
            "energy": 0.0,
        }]
        self.prev_patch = None

    def predicted_box(self) -> np.ndarray:
        dt = max(1, self.missed + 1)
        cx = self.state[0] + self.vel[0] * min(dt, 4)
        cy = self.state[1] + self.vel[1] * min(dt, 4)
        w, h = self.state[2], self.state[3]
        return np.array([cx - 0.5 * w, cy - 0.5 * h, cx + 0.5 * w, cy + 0.5 * h], dtype=float)

    def update(self, frame_idx: int, box_xyxy: np.ndarray, score: float,
               max_other_iou: float, edge_clipped: bool, gray: np.ndarray):
        cxywh = _xyxy_to_cxywh(box_xyxy)
        dt = max(1, frame_idx - self.last_frame)
        raw_vel = (cxywh[:2] - self.state[:2]) / float(dt)
        self.vel = 0.45 * raw_vel + 0.55 * self.vel
        self.state = 0.65 * cxywh + 0.35 * self.state
        self.last_frame = frame_idx
        self.missed = 0

        # Box-centered internal motion energy (invariant to smooth camera pan!)
        energy = self._patch_motion_energy(gray, box_xyxy)
        self.obs.append({
            "frame": int(frame_idx),
            "box": box_xyxy.astype(float).copy(),
            "score": float(score),
            "other_iou": float(max_other_iou),
            "edge_clipped": bool(edge_clipped),
            "energy": float(energy),
        })

    def _patch_motion_energy(self, gray: np.ndarray, box_xyxy: np.ndarray) -> float:
        h_img, w_img = gray.shape[:2]
        x1 = max(0, min(w_img - 2, int(round(box_xyxy[0]))))
        y1 = max(0, min(h_img - 2, int(round(box_xyxy[1]))))
        x2 = max(x1 + 2, min(w_img, int(round(box_xyxy[2]))))
        y2 = max(y1 + 2, min(h_img, int(round(box_xyxy[3]))))
        patch = cv2.resize(gray[y1:y2, x1:x2], (48, 64), interpolation=cv2.INTER_AREA).astype(np.float32) / 255.0
        if self.prev_patch is None:
            self.prev_patch = patch
            return 0.0
        # Compute high-signal limb motion energy (mean top-35% absolute pixel deltas inside centered torso+limb patch)
        diff = np.abs(patch - self.prev_patch)
        self.prev_patch = patch
        top_k = np.sort(diff.ravel())[int(diff.size * 0.65):]
        return float(np.mean(top_k))


def _is_edge_clipped(box: np.ndarray, width: int, height: int) -> bool:
    mx = max(4.0, 0.012 * width)
    my = max(4.0, 0.012 * height)
    touch_l = box[0] <= mx
    touch_r = box[2] >= (width - mx)
    touch_t = box[1] <= my
    touch_b = box[3] >= (height - my)
    # Top or bottom edge clipping cuts head/boots; left/right edge clipping cuts limbs when box is narrow
    if touch_t or touch_b:
        return True
    if touch_l or touch_r:
        aspect = (box[2] - box[0]) / max(1.0, box[3] - box[1])
        if aspect < 0.28:
            return True
    return False


# --------------------------------------------------------------------------------------------------- pass 1: scan
def scan_video_tracks(video_path: Path, detector_path: Path, det_score: float, detect_stride: int,
                      cut_hist_thresh: float, cut_luma_thresh: float, min_shot_s: float):
    import mediapipe as mp
    from mediapipe.tasks import python as mp_py
    from mediapipe.tasks.python import vision

    detector_path = ensure_person_detector(detector_path)
    cap = cv2.VideoCapture(str(video_path))
    if not cap.isOpened():
        raise RuntimeError(f"Could not open video file: {video_path}")

    fps = float(cap.get(cv2.CAP_PROP_FPS) or 0.0)
    if fps <= 1.0 or fps > 1000.0:
        fps = 30.0
    width = int(cap.get(cv2.CAP_PROP_FRAME_WIDTH) or 0)
    height = int(cap.get(cv2.CAP_PROP_FRAME_HEIGHT) or 0)

    opts = vision.ObjectDetectorOptions(
        base_options=mp_py.BaseOptions(model_asset_path=str(detector_path)),
        running_mode=vision.RunningMode.IMAGE,
        score_threshold=det_score,
        max_results=16,
        category_allowlist=["person"],
    )

    shots = []
    camera_cuts = []
    all_tracks: list[PlayerTrack] = []
    active_tracks: list[PlayerTrack] = []
    next_track_id = 1
    shot_idx = 0
    shot_start = 0
    min_shot_frames = max(3, int(round(min_shot_s * fps)))
    max_missed = max(4, int(round(0.18 * fps)))
    prev_sig = None
    frame_dets_cache = {}

    frame_idx = 0
    with vision.ObjectDetector.create_from_options(opts) as detector:
        while True:
            ok, bgr = cap.read()
            if not ok:
                break
            if width == 0 or height == 0:
                height, width = bgr.shape[:2]

            sig = _frame_signature(bgr)
            is_cut = False
            if prev_sig is not None and (frame_idx - shot_start) >= min_shot_frames:
                h_dist, y_delta = _shot_delta(prev_sig, sig)
                if h_dist >= cut_hist_thresh or (h_dist >= cut_hist_thresh * 0.65 and y_delta >= cut_luma_thresh):
                    is_cut = True
                    camera_cuts.append({
                        "frame": int(frame_idx),
                        "time_s": round(frame_idx / fps, 4),
                        "hist_dist": round(h_dist, 4),
                        "luma_delta": round(y_delta, 4),
                    })
                    shots.append({"shot_idx": shot_idx, "start_frame": shot_start, "end_frame": frame_idx - 1})
                    all_tracks.extend(active_tracks)
                    active_tracks = []
                    shot_idx += 1
                    shot_start = frame_idx
            prev_sig = sig

            if (frame_idx - shot_start) % max(1, detect_stride) == 0:
                rgb = cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)
                mp_img = mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb)
                det_res = detector.detect(mp_img)

                raw_boxes = []
                for det in det_res.detections:
                    bb = det.bounding_box
                    x1 = max(0.0, float(bb.origin_x))
                    y1 = max(0.0, float(bb.origin_y))
                    x2 = min(float(width), float(bb.origin_x + bb.width))
                    y2 = min(float(height), float(bb.origin_y + bb.height))
                    if (x2 - x1) < 12.0 or (y2 - y1) < 20.0:
                        continue
                    sc = float(det.categories[0].score) if det.categories else det_score
                    raw_boxes.append((np.array([x1, y1, x2, y2], dtype=float), sc))
                dets = _nms_boxes(raw_boxes, iou_thresh=0.58)
                frame_dets_cache[frame_idx] = dets

                # Pairwise occlusion IoU among all detected people on this frame
                n_d = len(dets)
                other_ious = [0.0] * n_d
                for i in range(n_d):
                    best_o = 0.0
                    for j in range(n_d):
                        if i == j:
                            continue
                        best_o = max(best_o, _box_iou(dets[i][0], dets[j][0]))
                    other_ious[i] = best_o

                gray = cv2.cvtColor(bgr, cv2.COLOR_BGR2GRAY)

                # Optimal Hungarian matching between active_tracks and current detections
                matched_tr = set()
                matched_det = set()
                if active_tracks and dets:
                    cost = np.full((len(active_tracks), len(dets)), 1e6, dtype=float)
                    diag = math.hypot(width, height)
                    for ti, tr in enumerate(active_tracks):
                        pbox = tr.predicted_box()
                        pc = _xyxy_to_cxywh(pbox)
                        for di, (dbox, _) in enumerate(dets):
                            dc = _xyxy_to_cxywh(dbox)
                            iou = _box_iou(pbox, dbox)
                            dist_norm = math.hypot(pc[0] - dc[0], pc[1] - dc[1]) / max(pc[3], dc[3], 40.0)
                            size_ratio = abs(math.log((dc[3] + 1.0) / (pc[3] + 1.0)))
                            if iou > 0.08 or (dist_norm < 0.85 and size_ratio < 0.55):
                                cost[ti, di] = 0.65 * (1.0 - iou) + 0.25 * min(dist_norm, 2.0) + 0.10 * size_ratio
                    row_ind, col_ind = linear_sum_assignment(cost)
                    for ti, di in zip(row_ind, col_ind):
                        if cost[ti, di] < 1.15:
                            dbox, sc = dets[di]
                            clipped = _is_edge_clipped(dbox, width, height)
                            active_tracks[ti].update(frame_idx, dbox, sc, other_ious[di], clipped, gray)
                            matched_tr.add(ti)
                            matched_det.add(di)

                # Increment missed count & retire stale tracks
                still_active = []
                for ti, tr in enumerate(active_tracks):
                    if ti in matched_tr:
                        still_active.append(tr)
                    else:
                        tr.missed += max(1, detect_stride)
                        if tr.missed <= max_missed:
                            still_active.append(tr)
                        else:
                            all_tracks.append(tr)
                active_tracks = still_active

                # Spawn new tracks for unmatched detections
                for di, (dbox, sc) in enumerate(dets):
                    if di not in matched_det:
                        clipped = _is_edge_clipped(dbox, width, height)
                        tr = PlayerTrack(next_track_id, shot_idx, frame_idx, dbox, sc, other_ious[di], clipped)
                        tr._patch_motion_energy(gray, dbox)
                        active_tracks.append(tr)
                        next_track_id += 1

            frame_idx += 1

    cap.release()
    if frame_idx > shot_start:
        shots.append({"shot_idx": shot_idx, "start_frame": shot_start, "end_frame": frame_idx - 1})
    all_tracks.extend(active_tracks)

    return {
        "fps": fps,
        "width": width,
        "height": height,
        "total_frames": frame_idx,
        "shots": shots,
        "camera_cuts": camera_cuts,
        "tracks": all_tracks,
        "frame_dets": frame_dets_cache,
    }


# --------------------------------------------------------------------------------------------------- scoring & clipping
def select_isolated_windows(scan: dict, min_clip_s: float, max_clip_s: float,
                            min_height_frac: float, max_occlusion_iou: float, max_clips: int):
    fps = scan["fps"]
    height = max(1, scan["height"])
    min_frames = max(12, int(round(min_clip_s * fps)))
    max_frames = max(min_frames + 6, int(round(max_clip_s * fps)))
    grace_frames = max(2, int(round(0.08 * fps)))

    candidates = []
    tracks_summary = []

    for tr in scan["tracks"]:
        obs = tr.obs
        if len(obs) < 4:
            continue
        f_first = obs[0]["frame"]
        f_last = obs[-1]["frame"]
        span = f_last - f_first + 1
        frames_arr = np.array([o["frame"] for o in obs], dtype=int)
        boxes_arr = np.array([o["box"] for o in obs], dtype=float)
        scores_arr = np.array([o["score"] for o in obs], dtype=float)
        ious_arr = np.array([o["other_iou"] for o in obs], dtype=float)
        clips_arr = np.array([o["edge_clipped"] for o in obs], dtype=bool)
        energy_arr = np.array([o["energy"] for o in obs], dtype=float)

        h_frac = (boxes_arr[:, 3] - boxes_arr[:, 1]) / float(height)
        tr_summary = {
            "track_id": int(tr.track_id),
            "shot_idx": int(tr.shot_idx),
            "start_frame": int(f_first),
            "end_frame": int(f_last),
            "duration_s": round(span / fps, 3),
            "observations": int(len(obs)),
            "mean_box_height_frac": round(float(np.mean(h_frac)), 3),
            "mean_other_iou": round(float(np.mean(ious_arr)), 3),
            "max_other_iou": round(float(np.max(ious_arr)), 3),
            "mean_det_score": round(float(np.mean(scores_arr)), 3),
            "edge_clip_frac": round(float(np.mean(clips_arr)), 3),
            "mean_motion_energy": round(float(np.mean(energy_arr)), 4),
            "status": "rejected",
            "reason": "",
        }

        if span < min_frames:
            tr_summary["reason"] = f"too_short ({span / fps:.2f}s < {min_clip_s:.2f}s)"
            tracks_summary.append(tr_summary)
            continue

        # Dense per-frame arrays across [f_first .. f_last]
        dense_f = np.arange(f_first, f_last + 1, dtype=int)
        dense_box = np.column_stack([np.interp(dense_f, frames_arr, boxes_arr[:, c]) for c in range(4)])
        dense_score = np.interp(dense_f, frames_arr, scores_arr)
        dense_iou = np.interp(dense_f, frames_arr, ious_arr)
        dense_energy = np.interp(dense_f, frames_arr, energy_arr)
        nearest_idx = np.clip(np.searchsorted(frames_arr, dense_f), 0, len(frames_arr) - 1)
        dense_clip = clips_arr[nearest_idx]
        dense_hfrac = (dense_box[:, 3] - dense_box[:, 1]) / float(height)

        # Clean unoccluded full-body mask
        clean = (dense_iou <= max_occlusion_iou) & (dense_hfrac >= min_height_frac) & (~dense_clip)
        clean = _morph_clean(clean, min_run=grace_frames)

        # Find contiguous clean runs >= min_frames
        runs = []
        i = 0
        while i < len(clean):
            if clean[i]:
                j = i
                while j < len(clean) and clean[j]:
                    j += 1
                if (j - i) >= min_frames:
                    runs.append((i, j - 1))
                i = j
            else:
                i += 1

        if not runs:
            if float(np.mean(h_frac)) < min_height_frac:
                tr_summary["reason"] = f"too_small (mean_h={np.mean(h_frac):.2f} < {min_height_frac:.2f})"
            elif float(np.mean(ious_arr > max_occlusion_iou)) > 0.30:
                tr_summary["reason"] = f"occluded (max_iou={np.max(ious_arr):.2f})"
            elif float(np.mean(clips_arr)) > 0.35:
                tr_summary["reason"] = f"edge_clipped ({np.mean(clips_arr) * 100:.0f}%)"
            else:
                tr_summary["reason"] = "no_contiguous_clean_window"
            tracks_summary.append(tr_summary)
            continue

        # Smooth kinesthetic motion energy to locate true skill bursts
        win_sm = max(3, int(round(0.20 * fps)))
        ker = np.ones(win_sm, dtype=float) / win_sm
        sm_energy = np.convolve(np.pad(dense_energy, (win_sm // 2, win_sm - 1 - win_sm // 2), mode="edge"), ker, mode="valid")

        added = 0
        for r0, r1 in runs:
            r_len = r1 - r0 + 1
            sub_windows = []
            if r_len <= max_frames:
                sub_windows.append((r0, r1))
            else:
                # Extract top non-overlapping high-energy action windows inside this long clean segment
                used = np.zeros(len(clean), dtype=bool)
                half_w = max_frames // 2
                for _ in range(max_clips):
                    seg_e = sm_energy[r0:r1 + 1].copy()
                    seg_e[used[r0:r1 + 1]] = -1.0
                    pk_rel = int(np.argmax(seg_e))
                    if seg_e[pk_rel] < 0.0:
                        break
                    pk = r0 + pk_rel
                    w0 = max(r0, pk - half_w)
                    w1 = min(r1, w0 + max_frames - 1)
                    w0 = max(r0, w1 - max_frames + 1)
                    if (w1 - w0 + 1) >= min_frames:
                        sub_windows.append((w0, w1))
                        used[max(r0, w0 - min_frames // 2):min(r1 + 1, w1 + min_frames // 2)] = True

            for w0, w1 in sub_windows:
                sl = slice(w0, w1 + 1)
                mean_iou = float(np.mean(dense_iou[sl]))
                max_iou = float(np.max(dense_iou[sl]))
                mean_hf = float(np.mean(dense_hfrac[sl]))
                mean_sc = float(np.mean(dense_score[sl]))
                clip_frac = float(np.mean(dense_clip[sl]))
                mean_en = float(np.mean(dense_energy[sl]))
                peak_rel = int(np.argmax(sm_energy[sl]))
                peak_en = float(sm_energy[w0 + peak_rel])
                peak_f = int(dense_f[w0 + peak_rel])

                # Composite quality score: clean unoccluded + clear full-body scale + confident + high kinesthetic energy
                scale_score = min(1.0, mean_hf / 0.45)
                occl_score = max(0.0, 1.0 - mean_iou / max(max_occlusion_iou, 0.05))
                edge_score = max(0.0, 1.0 - 2.0 * clip_frac)
                # Energy boost differentiates active striking/catching athlete from idle bystander
                energy_score = min(1.0, (mean_en * 0.6 + peak_en * 0.4) / 0.08)
                quality = (
                    0.30 * occl_score
                    + 0.25 * scale_score
                    + 0.25 * energy_score
                    + 0.12 * mean_sc
                    + 0.08 * edge_score
                )
                candidates.append({
                    "track_id": int(tr.track_id),
                    "shot_idx": int(tr.shot_idx),
                    "start_frame": int(dense_f[w0]),
                    "end_frame": int(dense_f[w1]),
                    "peak_frame": peak_f,
                    "boxes": dense_box[sl].copy(),
                    "quality_score": round(float(quality), 4),
                    "mean_det_score": round(mean_sc, 4),
                    "mean_other_iou": round(mean_iou, 4),
                    "max_other_iou": round(max_iou, 4),
                    "mean_box_height_frac": round(mean_hf, 4),
                    "edge_clip_frac": round(clip_frac, 4),
                    "mean_motion_energy": round(mean_en, 5),
                    "peak_motion_energy": round(peak_en, 5),
                })
                added += 1

        if added > 0:
            tr_summary["status"] = "accepted"
            tr_summary["reason"] = f"{added} clean window(s)"
        tracks_summary.append(tr_summary)

    candidates.sort(key=lambda c: c["quality_score"], reverse=True)
    return candidates[:max_clips], tracks_summary


# --------------------------------------------------------------------------------------------------- pass 2: export
def _extract_stabilized_crop(bgr: np.ndarray, cx: float, cy: float, crop_w: float, crop_h: float,
                             out_w: int, out_h: int) -> tuple[np.ndarray, tuple[int, int, int, int]]:
    h_img, w_img = bgr.shape[:2]
    x1 = int(round(cx - 0.5 * crop_w))
    y1 = int(round(cy - 0.5 * crop_h))
    x2 = int(round(cx + 0.5 * crop_w))
    y2 = int(round(cy + 0.5 * crop_h))

    pad_l = max(0, -x1)
    pad_t = max(0, -y1)
    pad_r = max(0, x2 - w_img)
    pad_b = max(0, y2 - h_img)

    sx1 = max(0, x1)
    sy1 = max(0, y1)
    sx2 = min(w_img, x2)
    sy2 = min(h_img, y2)

    sub = bgr[sy1:sy2, sx1:sx2]
    if sub.size == 0:
        sub = np.zeros((max(2, y2 - y1), max(2, x2 - x1), 3), dtype=np.uint8)
    elif pad_l or pad_t or pad_r or pad_b:
        sub = cv2.copyMakeBorder(sub, pad_t, pad_b, pad_l, pad_r, cv2.BORDER_REPLICATE)

    resized = cv2.resize(sub, (out_w, out_h), interpolation=cv2.INTER_LINEAR)
    return resized, (x1, y1, x2, y2)


def export_isolated_clips(video_path: Path, scan: dict, selected: list[dict], out_dir: Path,
                          crop_margin: float, crop_aspect: float, out_height: int, smooth_alpha: float):
    fps = scan["fps"]
    out_h = int(out_height)
    out_w = int(round(out_h * crop_aspect))
    # Ensure even dimensions for H.264 / MP4 compatibility
    out_w += out_w % 2
    out_h += out_h % 2

    # Precompute smooth gimbal crop trajectories per selected clip
    clip_plans = []
    for ci, cand in enumerate(selected, start=1):
        boxes = cand["boxes"]
        cxywh = np.array([_xyxy_to_cxywh(b) for b in boxes], dtype=float)
        # Keep stable zoom scale across the clip: blend dynamic box height with 85th-percentile height
        h_anchor = float(np.percentile(cxywh[:, 3], 85))
        target_h = (0.45 * cxywh[:, 3] + 0.55 * h_anchor) * crop_margin
        # Ensure crop always covers full box width with breathing room for extended arms/hurley
        target_h = np.maximum(target_h, (cxywh[:, 2] * 1.35) / max(crop_aspect, 0.4))
        traj = np.column_stack([cxywh[:, 0], cxywh[:, 1] + 0.02 * h_anchor, target_h])
        smooth_traj = _zero_phase_ema(traj, alpha=smooth_alpha)

        clip_id = f"clip_{ci:03d}_track{cand['track_id']:02d}"
        mp4_path = out_dir / f"{clip_id}.mp4"
        preview_path = out_dir / f"{clip_id}_multiview.png"
        fourcc = cv2.VideoWriter_fourcc(*"mp4v")
        writer = cv2.VideoWriter(str(mp4_path), fourcc, fps, (out_w, out_h))
        if not writer.isOpened():
            raise RuntimeError(f"Failed to open VideoWriter for {mp4_path}")

        clip_plans.append({
            "clip_id": clip_id,
            "cand": cand,
            "traj": smooth_traj,
            "mp4_path": mp4_path,
            "preview_path": preview_path,
            "writer": writer,
            "frames_written": 0,
            "preview_saved": False,
        })

    if not clip_plans:
        return []

    min_f = min(p["cand"]["start_frame"] for p in clip_plans)
    max_f = max(p["cand"]["end_frame"] for p in clip_plans)

    cap = cv2.VideoCapture(str(video_path))
    if min_f > 0:
        cap.set(cv2.CAP_PROP_POS_FRAMES, min_f)
    f_idx = min_f
    while f_idx <= max_f:
        ok, bgr = cap.read()
        if not ok:
            break
        for plan in clip_plans:
            cand = plan["cand"]
            f0, f1 = cand["start_frame"], cand["end_frame"]
            if f0 <= f_idx <= f1:
                rel = f_idx - f0
                cx, cy, ch = plan["traj"][rel]
                cw = ch * crop_aspect
                crop_img, crop_rect = _extract_stabilized_crop(bgr, cx, cy, cw, ch, out_w, out_h)
                plan["writer"].write(crop_img)
                plan["frames_written"] += 1

                # Save annotated multi-player diagnostic snapshot at peak action frame
                if not plan["preview_saved"] and f_idx >= cand["peak_frame"]:
                    ann = bgr.copy()
                    # Draw all detected people on this frame
                    for dbox, dsc in scan["frame_dets"].get(f_idx, []):
                        dx1, dy1, dx2, dy2 = [int(round(v)) for v in dbox]
                        cv2.rectangle(ann, (dx1, dy1), (dx2, dy2), (60, 75, 240), 2)
                    # Highlight isolated player box + stabilized gimbal crop box
                    pb = cand["boxes"][rel]
                    cv2.rectangle(ann, (int(pb[0]), int(pb[1])), (int(pb[2]), int(pb[3])), (60, 240, 90), 3)
                    rx1, ry1, rx2, ry2 = crop_rect
                    cv2.rectangle(ann, (max(0, rx1), max(0, ry1)),
                                  (min(ann.shape[1] - 1, rx2), min(ann.shape[0] - 1, ry2)), (255, 220, 40), 2)
                    cv2.putText(
                        ann,
                        f"{plan['clip_id']} | shot {cand['shot_idx']} | q={cand['quality_score']:.2f} | iou={cand['mean_other_iou']:.2f}",
                        (12, 28), cv2.FONT_HERSHEY_SIMPLEX, 0.72, (255, 255, 255), 2, cv2.LINE_AA,
                    )
                    cv2.imwrite(str(plan["preview_path"]), ann)
                    plan["preview_saved"] = True
        f_idx += 1
    cap.release()

    exported = []
    for plan in clip_plans:
        plan["writer"].release()
        cand = plan["cand"]
        dur_s = max(0.0, (cand["end_frame"] - cand["start_frame"]) / fps)
        exported.append({
            "clip_id": plan["clip_id"],
            "file": plan["mp4_path"].name,
            "path": str(plan["mp4_path"]),
            "multiview_preview": plan["preview_path"].name if plan["preview_saved"] else "",
            "track_id": cand["track_id"],
            "shot_idx": cand["shot_idx"],
            "start_frame": cand["start_frame"],
            "end_frame": cand["end_frame"],
            "frames": int(plan["frames_written"]),
            "fps": round(fps, 4),
            "start_s": round(cand["start_frame"] / fps, 4),
            "end_s": round(cand["end_frame"] / fps, 4),
            "duration_s": round(dur_s, 4),
            "peak_action_s": round(cand["peak_frame"] / fps, 4),
            "quality_score": cand["quality_score"],
            "mean_det_score": cand["mean_det_score"],
            "mean_other_iou": cand["mean_other_iou"],
            "max_other_iou": cand["max_other_iou"],
            "mean_box_height_frac": cand["mean_box_height_frac"],
            "edge_clip_frac": cand["edge_clip_frac"],
            "mean_motion_energy": cand["mean_motion_energy"],
            "peak_motion_energy": cand["peak_motion_energy"],
            "crop_size": [out_w, out_h],
        })
    return exported


# --------------------------------------------------------------------------------------------------- CLI
def parse_args():
    p = argparse.ArgumentParser(description="Auto-split camera cuts and isolate clean single-player video clips.")
    p.add_argument("--video", "--input", dest="video", required=True, type=Path,
                   help="Path to local multi-player or long video file (.mp4/.mov/.webm/.avi/.mkv).")
    p.add_argument("--out", required=True, type=Path,
                   help="Output directory for isolated clip_*.mp4 files and clips_manifest.json.")
    p.add_argument("--detector-model", type=Path, default=DEFAULT_DETECTOR_PATH,
                   help="Path to Apache-2.0 efficientdet_lite2.tflite (auto-downloaded if missing).")
    p.add_argument("--max-clips", type=int, default=5, help="Maximum isolated clips to export (default 5).")
    p.add_argument("--min-clip-s", type=float, default=0.75, help="Minimum clean clip duration in seconds (default 0.75).")
    p.add_argument("--max-clip-s", type=float, default=3.50, help="Maximum auto-window duration in seconds (default 3.50).")
    p.add_argument("--min-height-frac", type=float, default=0.12,
                   help="Minimum player box height as fraction of frame height (default 0.12).")
    p.add_argument("--max-occlusion-iou", type=float, default=0.22,
                   help="Maximum allowed IoU overlap with another player before rejecting (default 0.22).")
    p.add_argument("--det-score", type=float, default=0.28, help="Person detector confidence threshold (default 0.28).")
    p.add_argument("--detect-stride", type=int, default=1, help="Run person detector every N frames (default 1).")
    p.add_argument("--crop-margin", type=float, default=1.45,
                   help="Stabilized crop height multiplier around player box (default 1.45).")
    p.add_argument("--crop-aspect", type=float, default=1.0,
                   help="Crop width/height ratio (1.0 = square, 0.8 = 4:5 portrait; default 1.0).")
    p.add_argument("--crop-height", type=int, default=640, help="Output crop video height in pixels (default 640).")
    p.add_argument("--crop-smooth", type=float, default=0.14,
                   help="Zero-phase EMA smoothing alpha for crop gimbal (lower = smoother; default 0.14).")
    p.add_argument("--cut-hist-thresh", type=float, default=0.38,
                   help="HSV Bhattacharyya distance threshold for shot boundary detection (default 0.38).")
    p.add_argument("--cut-luma-thresh", type=float, default=0.14,
                   help="Mean luma delta threshold paired with moderate histogram shift (default 0.14).")
    p.add_argument("--min-shot-s", type=float, default=0.30,
                   help="Minimum duration between consecutive camera cuts in seconds (default 0.30).")
    return p.parse_args()


def main():
    args = parse_args()
    video_path = args.video.resolve()
    if not video_path.exists():
        raise FileNotFoundError(f"Input video not found: {video_path}")
    out_dir = args.out.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    scan = scan_video_tracks(
        video_path, args.detector_model.resolve(),
        args.det_score, max(1, args.detect_stride),
        args.cut_hist_thresh, args.cut_luma_thresh, args.min_shot_s,
    )
    selected, tracks_summary = select_isolated_windows(
        scan, args.min_clip_s, args.max_clip_s,
        args.min_height_frac, args.max_occlusion_iou, max(1, args.max_clips),
    )
    exported = export_isolated_clips(
        video_path, scan, selected, out_dir,
        args.crop_margin, args.crop_aspect, args.crop_height, args.crop_smooth,
    )

    manifest = {
        "schema_version": 1,
        "detector": "mediapipe_efficientdet_lite2_person_apache2",
        "source": {
            "path": str(video_path),
            "fps": round(scan["fps"], 4),
            "total_frames": int(scan["total_frames"]),
            "duration_s": round(scan["total_frames"] / max(scan["fps"], 1.0), 4),
            "width": int(scan["width"]),
            "height": int(scan["height"]),
        },
        "camera_cuts": scan["camera_cuts"],
        "shots": scan["shots"],
        "tracks_summary": tracks_summary,
        "clips": exported,
    }
    manifest_path = out_dir / "clips_manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2), encoding="utf-8")

    print(
        f"[AutoClipSinglePlayer] shots={len(scan['shots'])} cuts={len(scan['camera_cuts'])} "
        f"tracks={len(tracks_summary)} exported={len(exported)} -> {manifest_path}"
    )
    for c in exported:
        print(
            f"  - {c['clip_id']} (shot {c['shot_idx']}, {c['start_s']:.2f}s..{c['end_s']:.2f}s, "
            f"{c['frames']}f) q={c['quality_score']:.3f} boxH={c['mean_box_height_frac']*100:.1f}% "
            f"iou={c['mean_other_iou']:.3f} energy={c['mean_motion_energy']:.4f}"
        )
    if not exported:
        raise RuntimeError(
            "No clean unoccluded full-body single-player tracklets met thresholds "
            f"(min_height_frac={args.min_height_frac}, max_occlusion_iou={args.max_occlusion_iou}, "
            f"min_clip_s={args.min_clip_s}). See {manifest_path}."
        )


if __name__ == "__main__":
    main()
