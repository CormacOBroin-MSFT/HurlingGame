"""Deterministically generate the 4 Phase 0.1 60 fps locomotion input tapes in Saved\\InputTapes\\.

Usage:
    Saved\\Stadium\\venv\\Scripts\\python.exe Tools\\BuildPhase0Tapes.py

Broadcast camera coordinate mapping (BroadcastYaw = -90, ScreenRight = +X, ScreenUp = -Y):
    lx = +1.0, ly =  0.0 -> +X (right across pitch)
    lx =  0.0, ly = +1.0 -> -Y (up / far touchline, player's LEFT when facing +X)
    lx =  0.0, ly = -1.0 -> +Y (down / near touchline, player's RIGHT when facing +X)
    lx = -1.0, ly =  0.0 -> -X (left / 180 deg reversal)
"""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

SCHEMA_VERSION = 1
FPS = 60.0
FIXED_DT = 1.0 / FPS

# Ashfield pitch half-extents (145 m x 85 m in Unreal centimetres) with safety margin.
PITCH_HALF_X_CM = 7250.0
PITCH_HALF_Y_CM = 4250.0
BOUNDS_MARGIN_CM = 250.0
RUN_SPEED_CM_S = 560.0
SPRINT_SPEED_CM_S = 770.0

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_OUT_DIR = REPO_ROOT / "Saved" / "InputTapes"

REQUIRED_FRAME_KEYS = (
    "f",
    "dt",
    "lx",
    "ly",
    "rx",
    "ry",
    "rt",
    "lt",
    "pass",
    "shoot",
    "solo",
    "scoop",
    "shoulder",
    "guard",
    "r3",
)


def _smoothstep(u: float) -> float:
    u = max(0.0, min(1.0, u))
    return u * u * (3.0 - 2.0 * u)


def _interp_stick(prev: tuple[float, float], target: tuple[float, float], u: float) -> tuple[float, float]:
    """Smooth analog thumbstick transition: arc-rotate for turns < 170 deg, cross center for ~180 deg reversals."""
    s = _smoothstep(u)
    m0 = math.hypot(prev[0], prev[1])
    m1 = math.hypot(target[0], target[1])
    if m0 < 1e-4 or m1 < 1e-4:
        return (prev[0] + (target[0] - prev[0]) * s, prev[1] + (target[1] - prev[1]) * s)

    dot = max(-1.0, min(1.0, (prev[0] * target[0] + prev[1] * target[1]) / (m0 * m1)))
    angle_deg = math.degrees(math.acos(dot))
    if angle_deg >= 170.0:
        # 180 deg stick flick passes smoothly through dead-center, matching real gamepad input.
        return (prev[0] + (target[0] - prev[0]) * s, prev[1] + (target[1] - prev[1]) * s)

    a0 = math.atan2(prev[1], prev[0])
    a1 = math.atan2(target[1], target[0])
    delta = (a1 - a0 + math.pi) % (2.0 * math.pi) - math.pi
    ang = a0 + delta * s
    mag = m0 + (m1 - m0) * s
    return (mag * math.cos(ang), mag * math.sin(ang))


def _round_axis(value: float) -> float:
    rounded = round(float(value), 6)
    return 0.0 if abs(rounded) < 1e-9 else rounded


def _make_frame(
    f: int,
    lx: float = 0.0,
    ly: float = 0.0,
    rx: float = 0.0,
    ry: float = 0.0,
    rt: float = 0.0,
    lt: float = 0.0,
    *,
    pass_btn: bool = False,
    shoot: bool = False,
    solo: bool = False,
    scoop: bool = False,
    shoulder: bool = False,
    guard: bool = False,
    r3: bool = False,
) -> dict:
    return {
        "f": int(f),
        "dt": FIXED_DT,
        "lx": _round_axis(lx),
        "ly": _round_axis(ly),
        "rx": _round_axis(rx),
        "ry": _round_axis(ry),
        "rt": _round_axis(max(0.0, min(1.0, rt))),
        "lt": _round_axis(max(0.0, min(1.0, lt))),
        "pass": bool(pass_btn),
        "shoot": bool(shoot),
        "solo": bool(solo),
        "scoop": bool(scoop),
        "shoulder": bool(shoulder),
        "guard": bool(guard),
        "r3": bool(r3),
    }


def _compile_segments(
    segments: list[dict],
    total_frames: int,
    *,
    guard_default: bool = False,
) -> list[dict]:
    """Compile timed input segments into smooth 60 fps analog frames."""
    frames: list[dict] = []
    cur_stick = (0.0, 0.0)
    cur_rt = 0.0

    expected_start = 0
    for seg in segments:
        start_f = int(round(seg["start_s"] * FPS))
        end_f = int(round(seg["end_s"] * FPS))
        if start_f != expected_start or end_f <= start_f:
            raise ValueError(f"Non-contiguous segment {seg}: expected start frame {expected_start}, got [{start_f}, {end_f})")
        expected_start = end_f

        target_stick = (float(seg["lx"]), float(seg["ly"]))
        target_rt = float(seg.get("rt", 0.0))
        stick_ramp = int(seg.get("stick_ramp", 0))
        rt_ramp = int(seg.get("rt_ramp", stick_ramp))
        guard = bool(seg.get("guard", guard_default))
        solo = bool(seg.get("solo", False))

        prev_stick = cur_stick
        prev_rt = cur_rt
        seg_len = end_f - start_f

        for local_i in range(seg_len):
            f = start_f + local_i
            if stick_ramp > 0 and local_i < stick_ramp:
                u_s = (local_i + 1) / float(stick_ramp)
                lx, ly = _interp_stick(prev_stick, target_stick, u_s)
            else:
                lx, ly = target_stick

            if rt_ramp > 0 and local_i < rt_ramp:
                u_rt = _smoothstep((local_i + 1) / float(rt_ramp))
                rt = prev_rt + (target_rt - prev_rt) * u_rt
            else:
                rt = target_rt

            frames.append(_make_frame(f, lx=lx, ly=ly, rt=rt, guard=guard, solo=solo))

        cur_stick = target_stick
        cur_rt = target_rt

    if len(frames) != total_frames:
        raise ValueError(f"Expected {total_frames} frames, compiled {len(frames)}")
    return frames


def build_slice_solo(name: str = "slice_solo", carry_ball: bool = False) -> dict:
    """10.0 s (600 frames): idle -> sprint +X -> 45 deg cut left -> 90 deg cut right -> jog -> 180 turn -> sprint -X -> hard stop."""
    inv_sqrt2 = math.sqrt(0.5)
    segments = [
        {"start_s": 0.00, "end_s": 0.40, "lx": 0.0, "ly": 0.0, "rt": 0.0, "stick_ramp": 0, "rt_ramp": 0},
        {"start_s": 0.40, "end_s": 2.00, "lx": 1.0, "ly": 0.0, "rt": 1.0, "stick_ramp": 9, "rt_ramp": 12},
        {"start_s": 2.00, "end_s": 3.20, "lx": inv_sqrt2, "ly": inv_sqrt2, "rt": 1.0, "stick_ramp": 5, "rt_ramp": 0},
        {"start_s": 3.20, "end_s": 4.60, "lx": inv_sqrt2, "ly": -inv_sqrt2, "rt": 1.0, "stick_ramp": 5, "rt_ramp": 0},
        {"start_s": 4.60, "end_s": 5.80, "lx": 0.58, "ly": 0.0, "rt": 0.0, "stick_ramp": 8, "rt_ramp": 8},
        {"start_s": 5.80, "end_s": 7.20, "lx": -0.85, "ly": 0.0, "rt": 0.0, "stick_ramp": 5, "rt_ramp": 0},
        {"start_s": 7.20, "end_s": 8.80, "lx": -1.0, "ly": 0.0, "rt": 1.0, "stick_ramp": 6, "rt_ramp": 6},
        {"start_s": 8.80, "end_s": 10.00, "lx": 0.0, "ly": 0.0, "rt": 0.0, "stick_ramp": 3, "rt_ramp": 3},
    ]
    return {
        "schema_version": SCHEMA_VERSION,
        "name": name,
        "fps": FPS,
        "fixed_dt": FIXED_DT,
        "start_location": [-2400.0, 0.0, 93.0],
        "start_yaw_deg": 0.0,
        "carry_ball": bool(carry_ball),
        "frames": _compile_segments(segments, total_frames=600),
    }


def build_slice_strafe() -> dict:
    """8.0 s (480 frames): LB guard held throughout; idle -> shuffle L -> shuffle R -> backpedal -> diag fwd-L -> idle."""
    segments = [
        {"start_s": 0.00, "end_s": 0.30, "lx": 0.0, "ly": 0.0, "rt": 0.0, "stick_ramp": 0},
        {"start_s": 0.30, "end_s": 2.30, "lx": 0.0, "ly": 0.85, "rt": 0.0, "stick_ramp": 4},
        {"start_s": 2.30, "end_s": 4.50, "lx": 0.0, "ly": -0.85, "rt": 0.0, "stick_ramp": 5},
        {"start_s": 4.50, "end_s": 6.50, "lx": -0.85, "ly": 0.0, "rt": 0.0, "stick_ramp": 4},
        {"start_s": 6.50, "end_s": 7.50, "lx": 0.60, "ly": 0.60, "rt": 0.0, "stick_ramp": 4},
        {"start_s": 7.50, "end_s": 8.00, "lx": 0.0, "ly": 0.0, "rt": 0.0, "stick_ramp": 4},
    ]
    return {
        "schema_version": SCHEMA_VERSION,
        "name": "slice_strafe",
        "fps": FPS,
        "fixed_dt": FIXED_DT,
        "start_location": [0.0, 0.0, 93.0],
        "start_yaw_deg": 0.0,
        "carry_ball": False,
        "frames": _compile_segments(segments, total_frames=480, guard_default=True),
    }


def build_slice_flicks() -> dict:
    """9.2 s (552 frames): rapid 0.4 s stick flick stress test at jog (mag 0.62) and full sprint (mag 1.0)."""
    # Relative heading updates in stick-plane degrees (0=+X, +90=left/-Y, -90=right/+Y, 180=-X).
    def heading_vec(deg: float, mag: float) -> tuple[float, float]:
        rad = math.radians(deg)
        return (mag * math.cos(rad), mag * math.sin(rad))

    segments: list[dict] = [
        {"start_s": 0.00, "end_s": 0.80, "lx": 0.62, "ly": 0.0, "rt": 0.0, "stick_ramp": 6, "rt_ramp": 0},
    ]

    # 0.80-4.40 s: 9 rapid flicks 0.4 s apart at jog (rt=0.0, mag=0.62):
    # 90L -> 90R -> 180 -> 90L -> 180 -> 90R -> 90L -> 180 -> forward (+X).
    jog_turns = [+90.0, -90.0, +180.0, +90.0, +180.0, -90.0, +90.0, +180.0, "forward"]
    heading = 0.0
    t = 0.80
    for turn in jog_turns:
        heading = 0.0 if turn == "forward" else (heading + float(turn)) % 360.0
        lx, ly = heading_vec(heading, 0.62)
        t_next = round(t + 0.40, 6)
        segments.append({"start_s": t, "end_s": t_next, "lx": lx, "ly": ly, "rt": 0.0, "stick_ramp": 2, "rt_ramp": 0})
        t = t_next

    # 4.40-5.20 s: accelerate to full sprint +X.
    segments.append({"start_s": 4.40, "end_s": 5.20, "lx": 1.0, "ly": 0.0, "rt": 1.0, "stick_ramp": 6, "rt_ramp": 6})
    heading = 0.0

    # 5.20-8.40 s: 8 rapid flicks 0.4 s apart at sprint (rt=1.0, mag=1.0):
    # 90L -> 90R -> 180 -> 90L -> 180 -> 90R -> 90L -> 180.
    sprint_turns = [+90.0, -90.0, +180.0, +90.0, +180.0, -90.0, +90.0, +180.0]
    t = 5.20
    for turn in sprint_turns:
        heading = (heading + turn) % 360.0
        lx, ly = heading_vec(heading, 1.0)
        t_next = round(t + 0.40, 6)
        segments.append({"start_s": t, "end_s": t_next, "lx": lx, "ly": ly, "rt": 1.0, "stick_ramp": 2, "rt_ramp": 0})
        t = t_next

    # 8.40-9.20 s: stop.
    segments.append({"start_s": 8.40, "end_s": 9.20, "lx": 0.0, "ly": 0.0, "rt": 0.0, "stick_ramp": 3, "rt_ramp": 3})

    return {
        "schema_version": SCHEMA_VERSION,
        "name": "slice_flicks",
        "fps": FPS,
        "fixed_dt": FIXED_DT,
        "start_location": [-1800.0, 0.0, 93.0],
        "start_yaw_deg": 0.0,
        "carry_ball": False,
        "frames": _compile_segments(segments, total_frames=552),
    }


def build_slice_carry() -> dict:
    """10.0 s (600 frames): exact slice_solo movement profile while carrying the sliotar."""
    return build_slice_solo(name="slice_carry", carry_ball=True)


def validate_tape(tape: dict, expected_frames: int) -> dict:
    """Validate strict schema contract, frame counts, axis ranges, and conservative pitch bounds."""
    if tape.get("schema_version") != SCHEMA_VERSION:
        raise ValueError(f"{tape.get('name')}: unexpected schema_version {tape.get('schema_version')}")
    if abs(float(tape["fps"]) - FPS) > 1e-6 or abs(float(tape["fixed_dt"]) - FIXED_DT) > 1e-12:
        raise ValueError(f"{tape['name']}: invalid fps/fixed_dt")
    frames = tape["frames"]
    if len(frames) != expected_frames:
        raise ValueError(f"{tape['name']}: expected {expected_frames} frames, got {len(frames)}")

    x, y = float(tape["start_location"][0]), float(tape["start_location"][1])
    min_x = max_x = x
    min_y = max_y = y

    for idx, fr in enumerate(frames):
        if tuple(fr.keys()) != REQUIRED_FRAME_KEYS:
            raise ValueError(f"{tape['name']} frame {idx}: schema key mismatch {tuple(fr.keys())}")
        if fr["f"] != idx:
            raise ValueError(f"{tape['name']} frame {idx}: expected f={idx}, got {fr['f']}")
        mag = math.hypot(fr["lx"], fr["ly"])
        if mag > 1.0005:
            raise ValueError(f"{tape['name']} frame {idx}: stick magnitude {mag:.4f} exceeds 1.0")
        if not (0.0 <= fr["rt"] <= 1.0 and 0.0 <= fr["lt"] <= 1.0):
            raise ValueError(f"{tape['name']} frame {idx}: trigger out of [0, 1]")

        # Conservative upper-bound kinematic path on Broadcast camera (lx -> +X, ly -> -Y).
        max_speed = RUN_SPEED_CM_S + (SPRINT_SPEED_CM_S - RUN_SPEED_CM_S) * fr["rt"]
        x += fr["lx"] * max_speed * fr["dt"]
        y += -fr["ly"] * max_speed * fr["dt"]
        min_x, max_x = min(min_x, x), max(max_x, x)
        min_y, max_y = min(min_y, y), max(max_y, y)

    limit_x = PITCH_HALF_X_CM - BOUNDS_MARGIN_CM
    limit_y = PITCH_HALF_Y_CM - BOUNDS_MARGIN_CM
    if min_x < -limit_x or max_x > limit_x or min_y < -limit_y or max_y > limit_y:
        raise ValueError(
            f"{tape['name']}: simulated path exceeds pitch safety bounds: "
            f"X=[{min_x:.0f}, {max_x:.0f}], Y=[{min_y:.0f}, {max_y:.0f}]"
        )

    return {
        "name": tape["name"],
        "frames": len(frames),
        "duration_s": len(frames) / FPS,
        "carry_ball": tape["carry_ball"],
        "x_range_cm": (round(min_x, 1), round(max_x, 1)),
        "y_range_cm": (round(min_y, 1), round(max_y, 1)),
    }


def main() -> None:
    parser = argparse.ArgumentParser(description="Generate the 4 deterministic Phase 0.1 60 fps input tapes.")
    parser.add_argument("--out-dir", type=Path, default=DEFAULT_OUT_DIR, help="Output directory for tape JSON files.")
    args = parser.parse_args()

    out_dir: Path = args.out_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    specs = [
        (build_slice_solo(), 600),
        (build_slice_strafe(), 480),
        (build_slice_flicks(), 552),
        (build_slice_carry(), 600),
    ]

    for tape, expected_frames in specs:
        stats = validate_tape(tape, expected_frames)
        out_path = out_dir / f"{tape['name']}.json"
        out_path.write_text(json.dumps(tape, indent=2) + "\n", encoding="utf-8", newline="\n")
        print(
            f"Wrote {out_path.name:<18} | frames={stats['frames']:3d} ({stats['duration_s']:4.1f}s) | "
            f"carry={str(stats['carry_ball']):<5} | X={stats['x_range_cm']} cm | Y={stats['y_range_cm']} cm"
        )


if __name__ == "__main__":
    main()
