"""Build every Ashfield hurler animation clip from the rig, deterministically, in one command.

    blender --background --python-exit-code 1 -t 6 Art/AshfieldHurlerRig.blend --python Tools/BuildHurlerMotion.py -- \
        [--out DIR] [--only A,B] [--sheets DIR] [--save-blend] [--publish]

For every clip: solve all frames (own FK + analytic IK), check the numpy solution against Blender's own pose evaluation,
write an action on the rig (fake user), export ``Clips/<Name>.fbx`` through ``HurlerCommon.export_animation`` (deform
skeleton only) and describe it in ``manifest.json`` with its events and quality metrics. With ``--publish`` the complete
set replaces ``Saved/HurlerMotion/LATEST`` atomically; ``--save-blend`` writes ``Art/AshfieldHurlerMotion.blend``.
"""

import argparse
import importlib
import json
import math
import os
import shutil
import sys
import time
from pathlib import Path

import bpy
import numpy as np

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "Tools"))
import HurlerCommon as common  # noqa: E402
import HurlerMotionClip as mc  # noqa: E402
import HurlerMotionLib as lib  # noqa: E402

FAMILY_MODULES = ("HurlerMotionGait", "HurlerMotionStance", "HurlerMotionStrike", "HurlerMotionPickup",
                  "HurlerMotionContest", "HurlerMotionKeeper", "HurlerMotionFinish", "HurlerMotionAerial")
REFERENCE_BONES = ("pelvis", "spine_03", "head", "hand_l", "hand_r", "foot_l", "foot_r", "ball_l", "ball_r", "calf_l",
                   "lowerarm_r", "hurley_grip_r", "hurley_bas_r", "ball_carry_l", "index_02_r", "thumb_02_l")


def parse():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path, default=REPO / "Saved" / "HurlerMotion" / "build")
    parser.add_argument("--only", default="")
    parser.add_argument("--sheets", type=Path, default=None)
    parser.add_argument("--sheet-views", default="side,tq")
    parser.add_argument("--sheet-count", type=int, default=10)
    parser.add_argument("--sheet-frames", default="")
    parser.add_argument("--sheet-tile", type=int, default=256)
    parser.add_argument("--save-blend", action="store_true")
    parser.add_argument("--publish", action="store_true")
    parser.add_argument("--no-export", action="store_true")
    parser.add_argument("--strict", action="store_true")
    parser.add_argument("--verbose", action="store_true")
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    args = parser.parse_args(argv)
    args.out = args.out.resolve()
    if args.sheets:
        args.sheets = args.sheets.resolve()
    return args


def collect(model, solver, names):
    clips = []
    for module_name in FAMILY_MODULES:
        try:
            module = importlib.import_module(module_name)
        except ModuleNotFoundError as error:
            if error.name != module_name:
                raise
            continue
        for fn in ("build_gait_clips", "build_stance_clips", "build_strike_clips", "build_pickup_clips",
                   "build_contest_clips", "build_keeper_clips", "build_finish_clips", "build_aerial_clips"):
            if hasattr(module, fn):
                clips += getattr(module, fn)(model, solver, names)
    seen = set()
    for clip in clips:
        if clip.name in seen:
            raise RuntimeError(f"duplicate clip {clip.name}")
        seen.add(clip.name)
    return clips


def qa_flags(clip, m):
    flags = []
    if clip.loop and (m.get("loop_pos_cm", 0) > 0.1 or m.get("loop_deg", 0) > 0.1):
        flags.append("loop does not close")
    if (clip.speed > 0 or clip.meta.get("check_static_feet")) and m.get("foot_drift_cm", 0) > 1.0:
        flags.append(f"foot drift {m['foot_drift_cm']} cm")
    if m.get("sole_min_z_cm", 0) < -0.5:
        flags.append(f"sole below ground {m['sole_min_z_cm']} cm")
    if m.get("reach_err_hands_cm", 0) > 0.5:
        flags.append(f"hand off target by {m['reach_err_hands_cm']} cm")
    if m.get("lead_plant_drift_cm", 0) > 1.0:
        flags.append(f"lead foot drifts {m['lead_plant_drift_cm']} cm during strike")
    if m.get("rear_plant_drift_cm", 0) > 1.0:
        flags.append(f"rear foot drifts {m['rear_plant_drift_cm']} cm during strike")
    if m.get("support_clearance_cm", 0) > 1.5:
        flags.append(f"both boots leave the turf during strike ({m['support_clearance_cm']} cm)")
    if m.get("locked_grip_gap_cm", 0) > 4.0:
        flags.append(f"guide hand leaves the handle during the swing ({m['locked_grip_gap_cm']} cm)")
    if "solo_bas_up" in m and (m["solo_bas_up"] < .97 or m["solo_wrist_deg"] > 70):
        flags.append("solo balance needs a flat bas and reachable wrists")
    if "bas_contact_err_cm" in m:
        minimum, maximum = m["butt_to_right_fist_cm"]
        if minimum < 3.5 or maximum > 6.5:
            flags.append(f"dominant hand is not seated at the butt ({minimum}..{maximum} cm from cap to fist centre)")
        min_forward = 650 if clip.family == "ground_strike" else 1000
        if m["bas_contact_err_cm"] > .5 or m["contact_forward_speed_cm_s"] < min_forward:
            flags.append("the bas misses the authored forward contact")
        if m.get("bas_min_z_cm", 9.0) < 7.5:
            flags.append("the bas sweeps through the turf")
        if abs(m["shaft_contact_elevation_deg"]) > (72 if clip.family == "ground_strike" else 40):
            flags.append("the shaft turns into a vertical chop at contact")
        if max(m["wrist_bend_max"]) > 70:
            flags.append(f"strike wrist folds beyond 70 degrees ({m['wrist_bend_max']})")
        if m["cage_axis_gap_cm"] < 15:
            flags.append(f"hurley sweeps inside the helmet/cage envelope ({m['cage_axis_gap_cm']} cm)")
        if m["max_shaft_turn_deg"] > 33:
            flags.append(f"hurley direction snaps between frames ({m['max_shaft_turn_deg']} degrees)")
        if m["max_arm_turn_deg"] > 42:
            flags.append(f"arm direction snaps between frames ({m['max_arm_turn_deg']} degrees)")
        if m["shaft_torso_gap_ratio"] < 1:
            flags.append(f"hurley intersects the rib-cage envelope ({m['shaft_torso_gap_ratio']})")
        if m["forearm_torso_gap_ratio"] < 1:
            flags.append(f"forearm intersects the rib-cage envelope ({m['forearm_torso_gap_ratio']})")
    if m["knee_flex"][1] > 150 or m["elbow_flex"][1] > 150:
        flags.append("joint flexion beyond 150 degrees")
    if m["knee_flex"][0] < 0 or m["elbow_flex"][0] < 0:
        flags.append("hyperextension")
    return flags


def manifest_entry(clip, res):
    n = clip.n
    entry = {
        "name": clip.name, "file": f"Clips/{clip.name}.fbx", "frames": n + 1, "duration": round(n / lib.FPS, 6),
        "loop": bool(clip.loop), "speed_cm_s": float(clip.speed), "family": clip.family, "carry": bool(clip.carry),
        "events": {k: round(float(v), 6) for k, v in sorted(clip.events.items(), key=lambda kv: kv[1])},
        "event_frames": {k: int(round(float(v) * lib.FPS)) for k, v in sorted(clip.events.items(), key=lambda kv: kv[1])},
        "contact_point_cm": [round(float(x), 2) for x in clip.contact_point] if clip.contact_point is not None else None,
        "notes": clip.notes,
    }
    if clip.speed > 0:
        entry["direction"] = [round(float(clip.dir[0]), 3), round(float(clip.dir[1]), 3)]
    entry.update({k: v for k, v in clip.meta.items() if k not in ("check_static_feet",)})
    entry["qa"] = res.metrics
    return entry


def reference_entry(model, res):
    n = res.n
    frames = sorted({0, n // 3, (2 * n) // 3, n} | {
        round(res.clip.events[name] * lib.FPS)
        for name in ("rear_plant", "lead_plant", "toss_start", "lock_grip", "contact", "follow_peak", "lead_release", "balance")
        if name in res.clip.events
    })
    out = {}
    for f in frames:
        sol = res.sols[f]
        out[str(f)] = {name: [round(float(v), 4) for v in (sol.H[model.idx[name]][0], -sol.H[model.idx[name]][1], sol.H[model.idx[name]][2])]
                       for name in REFERENCE_BONES}
    return out


def write_manifest(out, entries, build_info):
    manifest = {"fps": lib.FPS, "skeleton": "SK_AshfieldHurler", "units": "centimetres", "axes": "Blender: -Y forward, +X left, +Z up",
                "phase_convention": "locomotion loops: frame 0 = left foot initial contact, right foot contact at 50%",
                "generator": build_info, "clips": entries}
    (out / "manifest.json").write_text(json.dumps(manifest, indent=1))
    lines = ["# Ashfield hurler animation set", "", "Generated by `Tools/BuildHurlerMotion.py` (see `Docs/AshfieldMotion.md`).",
             "Every clip is an FBX on the 59-bone `SK_AshfieldHurler` skeleton, 60 fps, in place (root fixed), centimetres.", "",
             "| Clip | Family | Frames | Duration s | Loop | Speed cm/s | Events (s) |", "|---|---|---|---|---|---|---|"]
    for e in entries:
        events = ", ".join(f"{k} {v:.3f}" for k, v in e["events"].items())
        lines.append(f"| `{e['name']}` | {e['family']} | {e['frames']} | {e['duration']:.3f} | {'yes' if e['loop'] else 'no'} | "
                     f"{e['speed_cm_s']:.0f} | {events} |")
    lines += ["", "Other files: `manifest.json` (machine readable), `motion_reference.json` (bone positions for the Unreal parity check),",
              "`qa_report.json` (per-clip checks)."]
    (out / "MANIFEST.md").write_text("\n".join(lines) + "\n")


def publish(stage, latest):
    for entry in json.loads((stage / "manifest.json").read_text())["clips"]:
        f = stage / entry["file"]
        if not f.exists() or f.stat().st_size < 1000:
            raise RuntimeError(f"missing or empty {f}")
    old = latest.with_name(latest.name + "_old")
    if old.exists():
        shutil.rmtree(old)
    if latest.exists():
        os.replace(latest, old)
    os.replace(stage, latest)
    if old.exists():
        shutil.rmtree(old, ignore_errors=True)


def main():
    args = parse()
    t0 = time.time()
    rig = bpy.data.objects["Armature"]
    body = bpy.data.objects["SK_AshfieldHurler"]
    hurley = bpy.data.objects["SM_AshfieldHurley"]
    for a in list(bpy.data.actions):
        bpy.data.actions.remove(a)
    if rig.animation_data:
        rig.animation_data_clear()
    common.use_centimetres()
    mc.prepare_rig(rig)
    common.verify_skeleton(rig)
    model = lib.RigModel(rig, body, hurley)
    solver = lib.Solver(model)
    names = {n for n in args.only.split(",") if n}
    clips = collect(model, solver, names)
    out = args.out
    if out.exists():
        shutil.rmtree(out)
    (out / "Clips").mkdir(parents=True)
    sheet = None
    if args.sheets:
        import HurlerMotionSheet as sheet_module
        args.sheets.mkdir(parents=True, exist_ok=True)
        sheet = sheet_module.Sheet(tile=args.sheet_tile, ortho=250)
    entries, reference, report = [], {}, {}
    failures = 0
    for clip in clips:
        t1 = time.time()
        res = clip.compile(solver)
        m = mc.analyze(model, res)
        action = mc.write_action(model, rig, res)
        mc.assign(rig, action)
        pos_err, ang_err = mc.verify_against_blender(model, rig, res, frames=(0, clip.n // 2, clip.n))
        m["blender_parity_cm"], m["blender_parity_deg"] = round(pos_err, 4), round(ang_err, 3)
        flags = qa_flags(clip, m)
        if pos_err > 0.01 or ang_err > 0.2:
            flags.append("solver/Blender mismatch")
        if not args.no_export:
            common.export_animation(out / "Clips" / f"{clip.name}.fbx", rig, action, (0, clip.n))
        entries.append(manifest_entry(clip, res))
        reference[clip.name] = reference_entry(model, res)
        report[clip.name] = {"metrics": m, "flags": flags}
        if flags:
            failures += 1
        print(f"[{clip.name}] {clip.n + 1} frames {time.time() - t1:.1f}s  {'FLAGS: ' + '; '.join(flags) if flags else 'ok'}", flush=True)
        if args.verbose:
            print("    " + json.dumps(m), flush=True)
        if sheet:
            sheet.configure(clip)
            if args.sheet_frames:
                frames = [int(f) for f in args.sheet_frames.split(",")]
            else:
                count = args.sheet_count
                frames = [int(round(i * clip.n / (count if clip.loop else count - 1))) for i in range(count)]
            sheet.render(frames, args.sheet_views.split(","), args.sheets / f"{clip.name}.png", ortho=clip.meta.get("sheet_ortho", 250))
    if sheet:
        sheet.close()
    build_info = {"blender": bpy.app.version_string, "clips": len(entries), "seconds": round(time.time() - t0, 1)}
    write_manifest(out, entries, build_info)
    (out / "motion_reference.json").write_text(json.dumps(reference))
    (out / "qa_report.json").write_text(json.dumps(report, indent=1))
    if args.save_blend:
        bpy.context.scene.frame_start, bpy.context.scene.frame_end = 0, 240
        bpy.ops.wm.save_as_mainfile(filepath=str(REPO / "Art" / "AshfieldHurlerMotion.blend"), compress=True)
    print(f"built {len(entries)} clips, {failures} with QA flags, {time.time() - t0:.0f}s")
    if args.publish and not args.no_export:
        latest = REPO / "Saved" / "HurlerMotion" / "LATEST"
        publish(out, latest)
        print(f"published {len(entries)} clips to {latest}")
    if failures and args.strict:
        sys.exit(2)


if __name__ == "__main__":
    main()
