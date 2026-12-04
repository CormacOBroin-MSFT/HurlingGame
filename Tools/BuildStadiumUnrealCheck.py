"""Stage-project visual check for the Ashfield stadium: builds a level in memory and captures frames with SceneCapture2D.

Run inside a real UnrealEditor (not the -Cmd commandlet: it needs a GPU) against the disposable stage project only:

    UnrealEditor.exe Saved\\StageStadium\\StageStadium.uproject -ExecutePythonScript="Tools\\BuildStadiumUnrealCheck.py" -windowed -ResX=1280 -ResY=720

(see Saved\\Stadium\\scratch\\run_shots2.ps1).  The level is never saved.  It contains the imported meshes at the origin, the four
floodlights from layout.json, a sun/sky like the game and a green ground, waits for shaders, then renders each entry of VIEWS
through a SceneCapture2D into PNG files under Saved\\Stadium\\renders\\unreal and quits.
Environment: ASHFIELD_CHECK_VIEWS (comma list, default all), ASHFIELD_CHECK_DELAY (seconds to wait for shaders, default 200).
"""

import json
import math
import os
import time
from pathlib import Path

import unreal

TOOLS = Path(__file__).resolve().parent
REPO = TOOLS.parent
ROOT = "/Game/Ashfield/Stadium"
SHOTS = REPO / "Saved" / "Stadium" / "renders" / "unreal"
LAYOUT = Path(os.environ.get("ASHFIELD_STADIUM_DIR", str(REPO / "Saved" / "Stadium" / "LATEST"))) / "layout.json"

PITCH = math.radians(21.0)
# name -> (Blender location, Blender target, horizontal FOV, width, height)
VIEWS = {
    "broadcast": ((0, -2200, 850), (0, -2200 + math.cos(PITCH) * 10000, 850 - math.sin(PITCH) * 10000), 64, 1920, 1080),
    "broadcast_right": ((4200, -2200, 850), (4200, -2200 + math.cos(PITCH) * 10000, 850 - math.sin(PITCH) * 10000), 64, 1920, 1080),
    "aerial": ((-12500, -13500, 8500), (500, 2800, 300), 52, 1920, 1080),
    "seats": ((500, 5180, 190), (900, 5950, 300), 62, 1920, 1080),
    "hoarding": ((-1200, 4350, 170), (-300, 5090, 70), 55, 1920, 1080),
    "roof": ((0, 4800, 300), (0, 6300, 1250), 80, 1920, 1080),
    "dugout": ((700, 4500, 190), (1200, 4985, 110), 62, 1920, 1080),
    "flood": ((6500, 3300, 900), (9400, 6600, 2900), 38, 1080, 1440),
    "end": ((6200, -1500, 500), (9700, 1200, 250), 62, 1920, 1080),
    "nearside": ((-1500, -4300, 180), (-1900, -5600, 150), 66, 1920, 1080),
}


def blender_to_ue(p):
    return unreal.Vector(p[0], -p[1], p[2])


def look_rotation(src, dst):
    d = dst - src
    return unreal.Rotator(roll=0.0, pitch=math.degrees(math.atan2(d.z, math.hypot(d.x, d.y))), yaw=math.degrees(math.atan2(d.y, d.x)))


def build_level():
    eal = unreal.EditorAssetLibrary
    actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    layout = json.loads(LAYOUT.read_text())
    for actor in actors.get_all_level_actors():
        if isinstance(actor, (unreal.StaticMeshActor, unreal.DirectionalLight, unreal.SkyLight, unreal.SkyAtmosphere,
                              unreal.ExponentialHeightFog)):
            actors.destroy_actor(actor)
    mel = unreal.MaterialEditingLibrary
    ground_mat_path = "/Game/StadiumCheck/M_CheckGround"
    if not eal.does_asset_exist(ground_mat_path):
        mat = unreal.AssetToolsHelpers.get_asset_tools().create_asset("M_CheckGround", "/Game/StadiumCheck", unreal.Material,
                                                                      unreal.MaterialFactoryNew())
        base = mel.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, -300, 0)
        base.set_editor_property("constant", unreal.LinearColor(0.045, 0.10, 0.03, 1.0))
        rough = mel.create_material_expression(mat, unreal.MaterialExpressionConstant, -300, 200)
        rough.set_editor_property("r", 0.85)
        mel.connect_material_property(base, "", unreal.MaterialProperty.MP_BASE_COLOR)
        mel.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
        mel.recompile_material(mat)
        eal.save_loaded_asset(mat, only_if_is_dirty=False)
    ground = actors.spawn_actor_from_object(eal.load_asset("/Engine/BasicShapes/Plane"), unreal.Vector(0, 0, -2.0))
    ground.set_actor_scale3d(unreal.Vector(2000, 2000, 1))
    ground.static_mesh_component.set_material(0, eal.load_asset(ground_mat_path))
    ground.set_actor_label("CheckGround")
    for entry in layout["meshes"]:
        mesh = eal.load_asset(f"{ROOT}/Meshes/{Path(entry['file']).stem}")
        actor = actors.spawn_actor_from_object(mesh, unreal.Vector(0, 0, 0))
        actor.set_actor_label(Path(entry["file"]).stem)
    for inst in layout.get("instances", {}).get("SM_Stadium_Floodlight", []):
        mesh = eal.load_asset(f"{ROOT}/Meshes/SM_Stadium_Floodlight")
        loc = inst["location"]
        actor = actors.spawn_actor_from_object(mesh, unreal.Vector(loc[0], loc[1], loc[2]), unreal.Rotator(0, 0, inst["yaw_degrees"]))
        actor.set_actor_label(inst["name"])
    sun = actors.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 1000), unreal.Rotator(0, -55, -65))
    comp = sun.get_component_by_class(unreal.DirectionalLightComponent)
    comp.set_editor_property("intensity", 8.0)
    comp.set_editor_property("atmosphere_sun_light", True)
    comp.set_editor_property("light_source_angle", 1.0)
    actors.spawn_actor_from_class(unreal.SkyAtmosphere, unreal.Vector(0, 0, 0))
    sky = actors.spawn_actor_from_class(unreal.SkyLight, unreal.Vector(0, 0, 500))
    sky.get_component_by_class(unreal.SkyLightComponent).set_editor_property("real_time_capture", True)
    actors.spawn_actor_from_class(unreal.ExponentialHeightFog, unreal.Vector(0, 0, 0))
    unreal.log("Stadium check: level built in memory")


class ShotRunner:
    def __init__(self):
        self.start = time.time()
        self.stage = "build"
        self.queue = [n for n in os.environ.get("ASHFIELD_CHECK_VIEWS", "").split(",") if n] or list(VIEWS)
        self.exposures = [float(v) for v in os.environ.get("ASHFIELD_CHECK_EXPOSURES", "13").split(",") if v]
        self.next_time = 5.0
        self.go_flag = Path(os.environ.get("ASHFIELD_CHECK_GO", str(REPO / "Saved" / "Stadium" / "scratch" / "go.flag")))
        self.timeout = float(os.environ.get("ASHFIELD_CHECK_TIMEOUT", "900"))
        self.current = None
        self.capture_actor = None
        self.target = None
        self.frames = 0
        self.exposure_index = 0
        self.waiting_since = None
        self.handle = unreal.register_slate_post_tick_callback(self.on_tick)

    def on_tick(self, dt):
        now = time.time() - self.start
        if now < self.next_time:
            return
        try:
            self.step(now)
        except Exception as error:  # noqa: BLE001
            unreal.log_error(f"Stadium check failed: {error}")
            self.stage = "quit"
            self.next_time = now + 1

    def world(self):
        return unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()

    def configure_capture(self, comp, fov, exposure):
        comp.set_editor_property("capture_source", unreal.SceneCaptureSource.SCS_FINAL_COLOR_LDR)
        comp.set_editor_property("fov_angle", float(fov))
        comp.set_editor_property("capture_every_frame", False)
        comp.set_editor_property("capture_on_movement", False)
        comp.set_editor_property("always_persist_rendering_state", True)
        ps = comp.get_editor_property("post_process_settings")
        ps.set_editor_property("override_auto_exposure_method", True)
        ps.set_editor_property("auto_exposure_method", unreal.AutoExposureMethod.AEM_MANUAL)
        ps.set_editor_property("override_auto_exposure_bias", True)
        ps.set_editor_property("auto_exposure_bias", float(exposure))
        comp.set_editor_property("post_process_settings", ps)
        comp.set_editor_property("post_process_blend_weight", 1.0)

    def step(self, now):
        if self.stage == "build":
            build_level()
            self.stage = "wait_go"
            self.waiting_since = now
            if self.go_flag.exists():
                self.go_flag.unlink()
            self.next_time = now + 5
            unreal.log(f"Stadium check: waiting for {self.go_flag} (written once shader compilation is idle)")
        elif self.stage == "wait_go":
            if self.go_flag.exists() or now - self.waiting_since > self.timeout:
                unreal.SystemLibrary.execute_console_command(None, "r.TextureStreaming 0")
                unreal.SystemLibrary.execute_console_command(None, "r.Streaming.FullyLoadUsedTextures 1")
                unreal.SystemLibrary.execute_console_command(None, "r.Nanite.MaxPixelsPerEdge 1")
                self.stage = "aim"
                self.next_time = now + 20
                unreal.log("Stadium check: shaders idle, streaming forced; starting captures")
            else:
                self.next_time = now + 5
        elif self.stage == "aim":
            if not self.queue:
                self.stage = "quit"
                self.next_time = now + 3
                return
            name = self.queue[0]
            loc, target, fov, w, h = VIEWS[name]
            src, dst = blender_to_ue(loc), blender_to_ue(target)
            world = self.world()
            if self.capture_actor is None:
                self.capture_actor = unreal.get_editor_subsystem(unreal.EditorActorSubsystem).spawn_actor_from_class(
                    unreal.SceneCapture2D, src)
            comp = self.capture_actor.get_component_by_class(unreal.SceneCaptureComponent2D)
            self.target = unreal.RenderingLibrary.create_render_target2d(world, w, h, unreal.TextureRenderTargetFormat.RTF_RGBA8)
            comp.set_editor_property("texture_target", self.target)
            self.configure_capture(comp, fov, self.exposures[self.exposure_index])
            self.capture_actor.set_actor_location_and_rotation(src, look_rotation(src, dst), False, True)
            self.current = (name, w, h)
            self.frames = 0
            self.stage = "capture"
            self.next_time = now + 1
        elif self.stage == "capture":
            comp = self.capture_actor.get_component_by_class(unreal.SceneCaptureComponent2D)
            comp.capture_scene()
            self.frames += 1
            if self.frames < 4:
                self.next_time = now + 1.5
                return
            name, w, h = self.current
            SHOTS.mkdir(parents=True, exist_ok=True)
            options = unreal.ImageWriteOptions()
            options.set_editor_property("format", unreal.DesiredImageFormat.PNG)
            options.set_editor_property("compression_quality", 0)
            options.set_editor_property("overwrite_file", True)
            options.set_editor_property("async_", False)
            suffix = "" if len(self.exposures) == 1 else f"_ev{self.exposures[self.exposure_index]:g}"
            path = SHOTS / f"{name}{suffix}.png"
            unreal.ImageWriteBlueprintLibrary.export_to_disk(self.target, str(path), options)
            unreal.log(f"Stadium check: captured {name} -> {path}")
            self.exposure_index += 1
            if self.exposure_index >= len(self.exposures):
                self.exposure_index = 0
                self.queue.pop(0)
            self.stage = "aim"
            self.next_time = now + 1
        elif self.stage == "quit":
            unreal.log("Stadium check: done")
            unreal.EditorPythonScripting.set_keep_python_script_alive(False)
            unreal.SystemLibrary.execute_console_command(None, "QUIT_EDITOR")
            self.stage = "done"
            self.next_time = 1e12


unreal.EditorPythonScripting.set_keep_python_script_alive(True)  # otherwise the editor quits as soon as this script returns
_RUNNER = ShotRunner()
