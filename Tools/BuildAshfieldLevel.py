"""Create and save the editable /Game/Ashfield/Maps/AshfieldPark Unreal level.

Run via Tools\\Invoke-UnrealPython.ps1 against a staging copy that already has the project's
Content/Ashfield assets (including Stadium/Lighting/T_AshfieldOvercast), then copy
Content/Ashfield/Maps/AshfieldPark.umap back to the repository.

The level contains the editable daylight lighting rig (sun, sky atmosphere, overcast skylight,
volumetric clouds, exponential height fog, unbound post-process volume, and player start) so
artists and lighting passes can open and tune AshfieldPark directly in Unreal Editor.
"""

import unreal

LEVEL_PATH = "/Game/Ashfield/Maps/AshfieldPark"
SKY_CUBE_PATH = "/Game/Ashfield/Stadium/Lighting/T_AshfieldOvercast"
CLOUD_MAT_PATH = "/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst"


def spawn(actor_class, label, location=(0.0, 0.0, 0.0), rotation=(0.0, 0.0, 0.0)):
    sub = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    actor = sub.spawn_actor_from_class(
        actor_class,
        unreal.Vector(*location),
        unreal.Rotator(*rotation),
    )
    if not actor:
        raise RuntimeError(f"Failed to spawn {label}")
    actor.set_actor_label(label)
    return actor


def main():
    level_sub = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    if unreal.EditorAssetLibrary.does_asset_exist(LEVEL_PATH):
        unreal.EditorAssetLibrary.delete_asset(LEVEL_PATH)
    if not level_sub.new_level(LEVEL_PATH):
        raise RuntimeError(f"Could not create new level at {LEVEL_PATH}")

    # Directional Sun (soft Irish overcast afternoon)
    sun = spawn(unreal.DirectionalLight, "AshfieldSun", (0, 0, 1200), (-36.0, 68.0, 0.0))
    sun_comp = sun.get_component_by_class(unreal.DirectionalLightComponent)
    sun_comp.set_editor_property("mobility", unreal.ComponentMobility.MOVABLE)
    sun_comp.set_editor_property("intensity", 3.2)
    sun_comp.set_editor_property("light_color", unreal.Color(255, 252, 248, 255))
    sun_comp.set_editor_property("light_source_angle", 6.5)
    sun_comp.set_editor_property("atmosphere_sun_light", True)
    sun_comp.set_editor_property("forward_shading_priority", 1)
    sun_comp.set_editor_property("dynamic_shadow_distance_movable_light", 19000.0)
    sun_comp.set_editor_property("contact_shadow_length", 0.14)
    sun_comp.set_editor_property("contact_shadow_length_in_ws", False)

    # Sky Atmosphere
    spawn(unreal.SkyAtmosphere, "AshfieldSkyAtmosphere", (0, 0, 0))

    # Volumetric Clouds
    clouds = spawn(unreal.VolumetricCloud, "AshfieldClouds", (0, 0, 0))
    cloud_comp = clouds.get_component_by_class(unreal.VolumetricCloudComponent)
    cloud_mat = unreal.EditorAssetLibrary.load_asset(CLOUD_MAT_PATH)
    if cloud_mat:
        cloud_comp.set_editor_property("material", cloud_mat)

    # Overcast SkyLight
    sky = spawn(unreal.SkyLight, "AshfieldSkyLight", (0, 0, 1000))
    sky_comp = sky.get_component_by_class(unreal.SkyLightComponent)
    sky_comp.set_editor_property("mobility", unreal.ComponentMobility.MOVABLE)
    sky_comp.set_editor_property("intensity", 1.15)
    cube = unreal.EditorAssetLibrary.load_asset(SKY_CUBE_PATH)
    if isinstance(cube, unreal.TextureCube):
        sky_comp.set_editor_property("real_time_capture", False)
        sky_comp.set_editor_property("source_type", unreal.SkyLightSourceType.SLS_SPECIFIED_CUBEMAP)
        sky_comp.set_editor_property("cubemap", cube)
    else:
        sky_comp.set_editor_property("real_time_capture", True)

    # Subtle Cool Atmospheric Perspective
    fog = spawn(unreal.ExponentialHeightFog, "AshfieldFog", (0, 0, 0))
    fog_comp = fog.get_component_by_class(unreal.ExponentialHeightFogComponent)
    fog_comp.set_editor_property("fog_density", 0.00085)
    fog_comp.set_editor_property("fog_height_falloff", 0.28)
    fog_comp.set_fog_inscattering_color(unreal.LinearColor(0.76, 0.81, 0.86, 1.0))
    fog_comp.set_editor_property("start_distance", 3200.0)
    fog_comp.set_editor_property("fog_max_opacity", 0.55)
    fog_comp.set_directional_inscattering_color(unreal.LinearColor(0.95, 0.94, 0.90, 1.0))
    fog_comp.set_editor_property("directional_inscattering_exponent", 16.0)

    # Unbound Post Process Volume (neutral broadcast baseline; player camera applies LookSettings overrides)
    pp = spawn(unreal.PostProcessVolume, "AshfieldPostProcess", (0, 0, 0))
    pp.set_editor_property("unbound", True)

    # Player Start at the standard practice mark
    spawn(unreal.PlayerStart, "AshfieldPlayerStart", (4850.0, 0.0, 93.0))

    if not level_sub.save_current_level():
        raise RuntimeError(f"Failed to save {LEVEL_PATH}")
    unreal.log(f"Ashfield level saved: {LEVEL_PATH}")


if __name__ == "__main__":
    main()
