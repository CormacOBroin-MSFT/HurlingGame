"""Capture review images of the PitchKit from the stage project (real RHI, scene capture; Unreal Python).

    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\BuildPitchStage.ps1 -Script Tools\\\\BuildPitchStageShot.py `
        -Render -Env "PITCH_SHOTS=broadcast,PITCH_OUT=<folder>"

Environment:
    PITCH_SHOTS  list of shot names separated by + (see SHOTS), default "broadcast"
    PITCH_OUT    output folder for PNGs
    PITCH_SUN    "pitch/yaw/intensity" override of the afternoon sun used by the game (-55, -65, 2.35)
    PITCH_EV     exposure bias for the capture (manual exposure, EV100 offset), default calibrated on a grey card
    PITCH_MI     material instance to put on the pitch (default MI_PitchTurf_Match)
    PITCH_RES    "WxH" override of the resolution
Coordinates here are Unreal's (Y is the negated Blender Y; the near/broadcast side is +Y).
"""

import math
import os
import sys
from pathlib import Path

import unreal

sys.path.insert(0, os.environ.get("ASHFIELD_TOOLS") or str(Path(globals().get("__file__", ".")).resolve().parent))
import BuildPitchCommon as C  # noqa: E402

ROOT = "/Game/Ashfield/Pitch"
EDIT = unreal.EditorAssetLibrary
ACTORS = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)


def note(message):
    unreal.log(f"PITCHSHOT: {message}")


SHOTS = C.REVIEW_SHOTS


def spawn_mesh(path, location=(0, 0, 0), rotation=(0, 0, 0), scale=(1, 1, 1), label=None):
    mesh = EDIT.load_asset(path)
    actor = ACTORS.spawn_actor_from_class(unreal.StaticMeshActor, unreal.Vector(*location))
    actor.static_mesh_component.set_static_mesh(mesh)
    actor.set_actor_rotation(unreal.Rotator(roll=rotation[0], pitch=rotation[1], yaw=rotation[2]), False)
    actor.set_actor_scale3d(unreal.Vector(*scale))
    if label:
        actor.set_actor_label(label)
    return actor


def build_stage():
    sun_pitch, sun_yaw, sun_lux = -55.0, -65.0, 2.35
    if os.environ.get("PITCH_SUN"):
        sun_pitch, sun_yaw, sun_lux = (float(v) for v in os.environ["PITCH_SUN"].split("/"))
    sun = ACTORS.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 2000))
    sun.set_actor_rotation(unreal.Rotator(roll=0, pitch=sun_pitch, yaw=sun_yaw), False)
    comp = sun.get_editor_property("light_component")
    comp.set_editor_property("intensity", sun_lux)
    comp.set_editor_property("light_color", unreal.Color(255, 249, 238, 255))
    comp.set_editor_property("atmosphere_sun_light", True)
    comp.set_editor_property("light_source_angle", 0.9)
    ACTORS.spawn_actor_from_class(unreal.SkyAtmosphere, unreal.Vector(0, 0, 0))
    sky = ACTORS.spawn_actor_from_class(unreal.SkyLight, unreal.Vector(0, 0, 400))
    sky_comp = sky.get_editor_property("light_component")
    sky_comp.set_editor_property("intensity", 1.05)
    sky_comp.set_editor_property("real_time_capture", True)
    ACTORS.spawn_actor_from_class(unreal.ExponentialHeightFog, unreal.Vector(0, 0, 0))

    instance = os.environ.get("PITCH_MI", "MI_PitchTurf_Match")
    surface = spawn_mesh(f"{ROOT}/Turf/SM_PitchSurface", label="PitchSurface")
    material = EDIT.load_asset(f"{ROOT}/Turf/{instance}")
    if os.environ.get("PITCH_PARAMS"):
        parent = EDIT.load_asset(f"{ROOT}/Turf/M_PitchTurf")
        debug_path = f"{ROOT}/Turf/MI_PitchTurf_Debug"
        debug = EDIT.load_asset(debug_path) if EDIT.does_asset_exist(debug_path) else \
            unreal.AssetToolsHelpers.get_asset_tools().create_asset("MI_PitchTurf_Debug", f"{ROOT}/Turf",
                                                                    unreal.MaterialInstanceConstant,
                                                                    unreal.MaterialInstanceConstantFactoryNew())
        unreal.MaterialEditingLibrary.set_material_instance_parent(debug, parent)
        for pair in os.environ["PITCH_PARAMS"].split(";"):
            name, value = pair.split(":")
            if "/" in value:
                r, g, b = (float(v) for v in value.split("/"))
                unreal.MaterialEditingLibrary.set_material_instance_vector_parameter_value(
                    debug, name, unreal.LinearColor(r, g, b, 1.0))
            else:
                unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(debug, name, float(value))
        unreal.MaterialEditingLibrary.update_material_instance(debug)
        material = debug
    surface.static_mesh_component.set_material(0, material)
    return surface


def ue(point):
    """Blender (x, y, z) to Unreal world (x, -y, z)."""
    return (point[0], -point[1], point[2])


def add_props():
    """The kit's goal furniture at its authored world position and a couple of sliotars on the turf."""
    for name, folder in (("SM_GoalPosts", "Goals"), ("SM_GoalNet", "Goals"), ("SM_BackstopNet", "Goals"),
                         ("SM_BackstopFrame", "Goals")):
        if EDIT.does_asset_exist(f"{ROOT}/{folder}/{name}"):
            spawn_mesh(f"{ROOT}/{folder}/{name}", label=name)
    if EDIT.does_asset_exist(f"{ROOT}/Sliotar/SM_Sliotar"):
        ball = spawn_mesh(f"{ROOT}/Sliotar/SM_Sliotar", (0, 0, 3.5), (0, 0, 35), label="Sliotar")
        worn = EDIT.load_asset(f"{ROOT}/Sliotar/MI_Sliotar_Worn")
        second = spawn_mesh(f"{ROOT}/Sliotar/SM_Sliotar", (-16, 12, 3.5), (0, 0, 130), label="SliotarWorn")
        if worn:
            second.static_mesh_component.set_material(0, worn)


def add_markers(shot):
    """Player-height stand-ins so the scale of the turf is readable."""
    cylinder = "/Engine/BasicShapes/Cylinder"
    if shot == "close1m":
        spawn_mesh(cylinder, (620, 250, 91), scale=(0.42, 0.42, 1.82), label="Marker")
    elif shot == "mid5m":
        spawn_mesh(cylinder, (640, -330, 91), scale=(0.42, 0.42, 1.82), label="Marker")
        spawn_mesh(cylinder, (780, -330, 91), scale=(0.42, 0.42, 1.82), label="Marker2")


def capture_shot(world, shot, out_dir, exposure, suffix=""):
    cam_b, target_b, fov, description = SHOTS[shot]
    width, height = 1920, 1080
    if os.environ.get("PITCH_RES"):
        width, height = (int(v) for v in os.environ["PITCH_RES"].split("x"))
    target = unreal.RenderingLibrary.create_render_target2d(world, width, height,
                                                            unreal.TextureRenderTargetFormat.RTF_RGBA16F)
    location = unreal.Vector(*ue(cam_b))
    camera = ACTORS.spawn_actor_from_class(unreal.SceneCapture2D, location)
    look = unreal.MathLibrary.find_look_at_rotation(location, unreal.Vector(*ue(target_b)))
    camera.set_actor_rotation(look, False)
    capture = camera.get_editor_property("capture_component2d")
    capture.set_editor_property("texture_target", target)
    capture.set_editor_property("capture_source", unreal.SceneCaptureSource.SCS_FINAL_COLOR_HDR)
    capture.set_editor_property("fov_angle", fov)
    capture.set_editor_property("capture_every_frame", False)
    capture.set_editor_property("capture_on_movement", False)
    settings = capture.get_editor_property("post_process_settings")
    settings.set_editor_property("override_auto_exposure_method", True)
    settings.set_editor_property("auto_exposure_method", unreal.AutoExposureMethod.AEM_MANUAL)
    settings.set_editor_property("override_auto_exposure_bias", True)
    settings.set_editor_property("auto_exposure_bias", float(exposure))
    capture.set_editor_property("post_process_settings", settings)
    capture.set_editor_property("post_process_blend_weight", 1.0)
    flag = unreal.EngineShowFlagsSetting()
    flag.set_editor_property("show_flag_name", "EyeAdaptation")
    flag.set_editor_property("enabled", True)
    capture.set_editor_property("show_flag_settings", [flag])
    unreal.AutomationLibrary.finish_loading_before_screenshot()
    for _ in range(int(os.environ.get("PITCH_PASSES", "10"))):
        capture.capture_scene()
        unreal.AutomationLibrary.finish_loading_before_screenshot()
    unreal.RenderingLibrary.export_render_target(world, target, out_dir, f"{shot}{suffix}.hdr")
    note(f"captured {shot}{suffix} ({description}) at {width}x{height}, EV {exposure}")
    ACTORS.destroy_actor(camera)


def main():
    names = os.environ.get("PITCH_SHOTS", "broadcast").replace("+", ",").split(",")
    out_dir = os.environ.get("PITCH_OUT", os.getcwd())
    exposures = os.environ.get("PITCH_EV", "0.0").split("/")
    os.makedirs(out_dir, exist_ok=True)
    world = unreal.EditorLevelLibrary.get_editor_world()
    build_stage()
    add_props()
    for shot in names:
        add_markers(shot)
        for exposure in exposures:
            capture_shot(world, shot, out_dir, exposure, f"_ev{exposure}" if len(exposures) > 1 else "")
    note("done")


main()