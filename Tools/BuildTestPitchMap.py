"""Create and verify the clean empty training pitch map /Game/Ashfield/Maps/TestPitch.

Run via Tools\\Invoke-UnrealPython.ps1 against an isolated staging project containing
Content\\Ashfield\\Stadium\\Lighting\\T_AshfieldOvercast.uasset, then copy
Content\\Ashfield\\Maps\\TestPitch.umap back to the repository.

Set environment variable TESTPITCH_VERIFY_ONLY=1 to run a cold reload verification pass
against the already-saved /Game/Ashfield/Maps/TestPitch map in a fresh UE 5.7 process.

The map matches AshfieldPark's exact Irish match-day daylight rig (AshfieldSun,
AshfieldSkyAtmosphere, AshfieldClouds, AshfieldSkyLight, AshfieldFog, AshfieldPostProcess)
with AshfieldPlayerStart at pitch centre (0, 0, 93) facing +X, and pairs cleanly with
AHurlingPracticeMode (?SoloPractice -> flat 145 m x 85 m Ashfield pitch, zero AI).
"""

import math
import os
import unreal

LEVEL_PATH = "/Game/Ashfield/Maps/TestPitch"
SKY_CUBE_PATH = "/Game/Ashfield/Stadium/Lighting/T_AshfieldOvercast"
CLOUD_MAT_OBJECT_PATH = "/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst.m_SimpleVolumetricCloud_Inst"

# Sun geometry matching Tools/UpgradeAshfieldDaylight.py, Config/DefaultGame.ini, and HurlingCameraOptics.
SUN_ELEVATION_DEG = 36.0
SUN_AZIMUTH_DEG = 68.0

PLAYER_START_LOC = (0.0, 0.0, 93.0)
PLAYER_START_ROT = (0.0, 0.0, 0.0)  # pitch, yaw, roll -> facing +X

REQUIRED_ACTOR_LABELS = (
    "AshfieldSun",
    "AshfieldSkyAtmosphere",
    "AshfieldClouds",
    "AshfieldSkyLight",
    "AshfieldFog",
    "AshfieldPostProcess",
    "AshfieldPlayerStart",
)


def _spawn(actor_class, label, location=(0.0, 0.0, 0.0), pitch=0.0, yaw=0.0, roll=0.0):
    sub = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    # Always use keyword args for unreal.Rotator: positional order in UE Python is (roll, pitch, yaw).
    actor = sub.spawn_actor_from_class(
        actor_class,
        unreal.Vector(*location),
        unreal.Rotator(pitch=pitch, yaw=yaw, roll=roll),
    )
    if not actor:
        raise RuntimeError(f"Failed to spawn {label}")
    actor.set_actor_label(label)
    return actor


def _set_prop_safe(obj, prop_name, value):
    try:
        obj.set_editor_property(prop_name, value)
    except Exception as exc:
        unreal.log_warning(f"Property {obj.get_name()}.{prop_name} skipped: {exc}")


def _angle_diff_deg(a, b):
    diff = (a - b + 180.0) % 360.0 - 180.0
    return abs(diff)


def verify_current_level():
    """Verify all required daylight rig actors and AshfieldPlayerStart in the loaded level."""
    actor_sub = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    actors = actor_sub.get_all_level_actors()
    by_label = {actor.get_actor_label(): actor for actor in actors}

    missing = [label for label in REQUIRED_ACTOR_LABELS if label not in by_label]
    if missing:
        raise RuntimeError(f"TestPitch missing required actors: {missing}")

    # Verify AshfieldPlayerStart transform at (0, 0, 93) facing +X.
    ps = by_label["AshfieldPlayerStart"]
    ps_loc = ps.get_actor_location()
    ps_rot = ps.get_actor_rotation()
    loc_err = math.sqrt(
        (ps_loc.x - PLAYER_START_LOC[0]) ** 2
        + (ps_loc.y - PLAYER_START_LOC[1]) ** 2
        + (ps_loc.z - PLAYER_START_LOC[2]) ** 2
    )
    if loc_err > 0.1:
        raise RuntimeError(f"AshfieldPlayerStart location mismatch: ({ps_loc.x}, {ps_loc.y}, {ps_loc.z})")
    if (
        _angle_diff_deg(ps_rot.pitch, PLAYER_START_ROT[0]) > 0.1
        or _angle_diff_deg(ps_rot.yaw, PLAYER_START_ROT[1]) > 0.1
        or _angle_diff_deg(ps_rot.roll, PLAYER_START_ROT[2]) > 0.1
    ):
        raise RuntimeError(
            f"AshfieldPlayerStart rotation mismatch: (pitch={ps_rot.pitch}, yaw={ps_rot.yaw}, roll={ps_rot.roll})"
        )

    # Verify AshfieldSun orientation.
    sun = by_label["AshfieldSun"]
    sun_rot = sun.get_actor_rotation()
    if (
        _angle_diff_deg(sun_rot.pitch, -SUN_ELEVATION_DEG) > 0.2
        or _angle_diff_deg(sun_rot.yaw, SUN_AZIMUTH_DEG) > 0.2
    ):
        raise RuntimeError(
            f"AshfieldSun rotation mismatch: (pitch={sun_rot.pitch:.2f}, yaw={sun_rot.yaw:.2f}, roll={sun_rot.roll:.2f})"
        )

    # Verify AshfieldPostProcess is unbound.
    pp = by_label["AshfieldPostProcess"]
    if not pp.get_editor_property("unbound"):
        raise RuntimeError("AshfieldPostProcess must be unbound")

    # Report SkyLight binding.
    sky = by_label["AshfieldSkyLight"]
    sky_comp = sky.get_component_by_class(unreal.SkyLightComponent)
    cubemap = sky_comp.get_editor_property("cubemap")
    cubemap_name = cubemap.get_name() if cubemap else "None(RealTimeCapture)"

    unreal.log(
        f"TestPitch verified OK ({len(actors)} actors) | "
        f"PlayerStart=({ps_loc.x:.1f}, {ps_loc.y:.1f}, {ps_loc.z:.1f}) "
        f"rot=(p={ps_rot.pitch:.1f}, y={ps_rot.yaw:.1f}, r={ps_rot.roll:.1f}) | "
        f"Sun=(p={sun_rot.pitch:.1f}, y={sun_rot.yaw:.1f}, r={sun_rot.roll:.1f}) | "
        f"SkyLight cubemap={cubemap_name}"
    )


def build_level():
    level_sub = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    if unreal.EditorAssetLibrary.does_asset_exist(LEVEL_PATH):
        unreal.EditorAssetLibrary.delete_asset(LEVEL_PATH)
    if not level_sub.new_level(LEVEL_PATH):
        raise RuntimeError(f"Could not create new level at {LEVEL_PATH}")

    # 1. Directional Sun (physical Irish afternoon overcast daylight, matching AshfieldPark).
    sun = _spawn(
        unreal.DirectionalLight,
        "AshfieldSun",
        location=(0.0, 0.0, 1200.0),
        pitch=-SUN_ELEVATION_DEG,
        yaw=SUN_AZIMUTH_DEG,
        roll=0.0,
    )
    sun_comp = sun.get_component_by_class(unreal.DirectionalLightComponent)
    sun_comp.set_editor_property("mobility", unreal.ComponentMobility.MOVABLE)
    sun_comp.set_editor_property("intensity", 3.8)
    sun_comp.set_editor_property("light_color", unreal.Color(255, 250, 240, 255))
    sun_comp.set_editor_property("light_source_angle", 3.2)
    sun_comp.set_editor_property("atmosphere_sun_light", True)
    sun_comp.set_editor_property("forward_shading_priority", 1)
    sun_comp.set_editor_property("dynamic_shadow_distance_movable_light", 20000.0)
    sun_comp.set_editor_property("contact_shadow_length", 0.16)
    sun_comp.set_editor_property("contact_shadow_length_in_ws", False)
    _set_prop_safe(sun_comp, "cast_shadows_on_clouds", True)
    _set_prop_safe(sun_comp, "cast_shadows_on_atmosphere", True)
    _set_prop_safe(sun_comp, "cast_cloud_shadows", True)
    _set_prop_safe(sun_comp, "cloud_shadow_strength", 0.25)

    # 2. Sky Atmosphere.
    atmo = _spawn(unreal.SkyAtmosphere, "AshfieldSkyAtmosphere", location=(0.0, 0.0, 0.0))
    atmo_comp = atmo.get_component_by_class(unreal.SkyAtmosphereComponent)
    _set_prop_safe(atmo_comp, "multi_scattering_factor", 1.35)
    _set_prop_safe(atmo_comp, "rayleigh_scattering_scale", 0.030)
    _set_prop_safe(atmo_comp, "mie_scattering_scale", 0.0075)
    _set_prop_safe(atmo_comp, "mie_anisotropy", 0.76)
    _set_prop_safe(atmo_comp, "sky_luminance_factor", unreal.LinearColor(1.22, 1.24, 1.28, 1.0))
    _set_prop_safe(atmo_comp, "height_fog_contribution", 1.0)
    _set_prop_safe(atmo_comp, "aerial_pespective_view_distance_scale", 0.85)

    # 3. Volumetric Clouds.
    clouds = _spawn(unreal.VolumetricCloud, "AshfieldClouds", location=(0.0, 0.0, 0.0))
    cloud_comp = clouds.get_component_by_class(unreal.VolumetricCloudComponent)
    cloud_mat = unreal.load_object(None, CLOUD_MAT_OBJECT_PATH)
    if cloud_mat:
        cloud_comp.set_editor_property("material", cloud_mat)
    else:
        unreal.log_warning(f"Could not load cloud material {CLOUD_MAT_OBJECT_PATH}")
    _set_prop_safe(cloud_comp, "layer_bottom_altitude", 2.8)
    _set_prop_safe(cloud_comp, "layer_height", 5.5)
    _set_prop_safe(cloud_comp, "ground_albedo", unreal.Color(156, 178, 142, 255))
    _set_prop_safe(cloud_comp, "sky_light_cloud_bottom_occlusion", 0.15)

    # 4. Overcast SkyLight.
    sky = _spawn(unreal.SkyLight, "AshfieldSkyLight", location=(0.0, 0.0, 1000.0))
    sky_comp = sky.get_component_by_class(unreal.SkyLightComponent)
    sky_comp.set_editor_property("mobility", unreal.ComponentMobility.MOVABLE)
    sky_comp.set_editor_property("intensity", 1.65)
    sky_comp.set_editor_property("light_color", unreal.Color(248, 252, 255, 255))
    cube = unreal.EditorAssetLibrary.load_asset(SKY_CUBE_PATH)
    if isinstance(cube, unreal.TextureCube):
        sky_comp.set_editor_property("real_time_capture", False)
        sky_comp.set_editor_property("source_type", unreal.SkyLightSourceType.SLS_SPECIFIED_CUBEMAP)
        sky_comp.set_editor_property("cubemap", cube)
    else:
        unreal.log_warning(f"Sky cubemap missing at {SKY_CUBE_PATH}; falling back to real_time_capture")
        sky_comp.set_editor_property("real_time_capture", True)
    _set_prop_safe(sky_comp, "source_cubemap_angle", 0.0)
    _set_prop_safe(sky_comp, "lower_hemisphere_is_black", False)
    _set_prop_safe(sky_comp, "lower_hemisphere_color", unreal.LinearColor(0.18, 0.22, 0.16, 1.0))
    _set_prop_safe(sky_comp, "cloud_ambient_occlusion", False)

    # 5. Exponential Height Fog.
    fog = _spawn(unreal.ExponentialHeightFog, "AshfieldFog", location=(0.0, 0.0, 0.0))
    fog_comp = fog.get_component_by_class(unreal.ExponentialHeightFogComponent)
    fog_comp.set_editor_property("fog_density", 0.00055)
    fog_comp.set_editor_property("fog_height_falloff", 0.24)
    fog_comp.set_fog_inscattering_color(unreal.LinearColor(0.84, 0.89, 0.94, 1.0))
    fog_comp.set_editor_property("start_distance", 4500.0)
    fog_comp.set_editor_property("fog_max_opacity", 0.38)
    fog_comp.set_directional_inscattering_color(unreal.LinearColor(1.0, 0.98, 0.93, 1.0))
    fog_comp.set_editor_property("directional_inscattering_exponent", 12.0)
    _set_prop_safe(fog_comp, "directional_inscattering_start_distance", 5000.0)

    # 6. Unbound Post Process Volume (ACES Filmic + Lumen baseline; runtime camera applies HurlingLookSettings).
    pp_actor = _spawn(unreal.PostProcessVolume, "AshfieldPostProcess", location=(0.0, 0.0, 0.0))
    pp_actor.set_editor_property("unbound", True)
    pp = pp_actor.get_editor_property("settings")

    pp.set_editor_property("override_film_slope", True)
    pp.set_editor_property("film_slope", 0.86)
    pp.set_editor_property("override_film_toe", True)
    pp.set_editor_property("film_toe", 0.52)
    pp.set_editor_property("override_film_shoulder", True)
    pp.set_editor_property("film_shoulder", 0.24)
    pp.set_editor_property("override_film_black_clip", True)
    pp.set_editor_property("film_black_clip", 0.0)
    pp.set_editor_property("override_film_white_clip", True)
    pp.set_editor_property("film_white_clip", 0.04)

    pp.set_editor_property("override_auto_exposure_bias", True)
    pp.set_editor_property("auto_exposure_bias", -0.15)
    pp.set_editor_property("override_white_temp", True)
    pp.set_editor_property("white_temp", 6450.0)
    pp.set_editor_property("override_color_saturation", True)
    pp.set_editor_property("color_saturation", unreal.Vector4(1.05, 1.05, 1.05, 1.0))
    pp.set_editor_property("override_color_contrast", True)
    pp.set_editor_property("color_contrast", unreal.Vector4(1.04, 1.04, 1.04, 1.0))
    pp.set_editor_property("override_color_gain", True)
    pp.set_editor_property("color_gain", unreal.Vector4(1.015, 1.01, 1.0, 1.0))
    pp.set_editor_property("override_color_gain_shadows", True)
    pp.set_editor_property("color_gain_shadows", unreal.Vector4(1.01, 1.02, 1.045, 1.0))
    pp.set_editor_property("override_color_gamma_shadows", True)
    pp.set_editor_property("color_gamma_shadows", unreal.Vector4(1.03, 1.03, 1.04, 1.0))

    pp.set_editor_property("override_bloom_intensity", True)
    pp.set_editor_property("bloom_intensity", 0.14)
    pp.set_editor_property("override_bloom_threshold", True)
    pp.set_editor_property("bloom_threshold", 1.2)
    pp.set_editor_property("override_vignette_intensity", True)
    pp.set_editor_property("vignette_intensity", 0.10)
    pp.set_editor_property("override_film_grain_intensity", True)
    pp.set_editor_property("film_grain_intensity", 0.0)
    pp.set_editor_property("override_scene_fringe_intensity", True)
    pp.set_editor_property("scene_fringe_intensity", 0.0)

    pp.set_editor_property("override_lumen_final_gather_quality", True)
    pp.set_editor_property("lumen_final_gather_quality", 1.5)
    pp.set_editor_property("override_lumen_reflection_quality", True)
    pp.set_editor_property("lumen_reflection_quality", 1.5)
    pp.set_editor_property("override_lumen_scene_lighting_quality", True)
    pp.set_editor_property("lumen_scene_lighting_quality", 1.25)
    pp.set_editor_property("override_lumen_diffuse_color_boost", True)
    pp.set_editor_property("lumen_diffuse_color_boost", 1.08)
    _set_prop_safe(pp, "override_lumen_skylight_leaking", True)
    _set_prop_safe(pp, "lumen_skylight_leaking", 0.015)
    _set_prop_safe(pp, "override_lumen_skylight_leaking_tint", True)
    _set_prop_safe(pp, "lumen_skylight_leaking_tint", unreal.LinearColor(0.90, 0.94, 1.0, 1.0))
    pp_actor.set_editor_property("settings", pp)

    # 7. Player Start at pitch centre (0, 0, 93) facing +X.
    _spawn(
        unreal.PlayerStart,
        "AshfieldPlayerStart",
        location=PLAYER_START_LOC,
        pitch=PLAYER_START_ROT[0],
        yaw=PLAYER_START_ROT[1],
        roll=PLAYER_START_ROT[2],
    )

    if not level_sub.save_current_level():
        raise RuntimeError(f"Failed to save {LEVEL_PATH}")
    unreal.log(f"TestPitch level saved: {LEVEL_PATH}")
    verify_current_level()


def main():
    if os.environ.get("TESTPITCH_VERIFY_ONLY") == "1":
        if not unreal.EditorAssetLibrary.does_asset_exist(LEVEL_PATH):
            raise RuntimeError(f"TestPitch asset does not exist at {LEVEL_PATH}")
        level_sub = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
        if not level_sub.load_level(LEVEL_PATH):
            raise RuntimeError(f"Failed to reload {LEVEL_PATH}")
        verify_current_level()
        return

    build_level()


if __name__ == "__main__":
    main()
