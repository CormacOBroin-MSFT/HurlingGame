"""Shared constants and FBX export helpers for the Ashfield hurler pipeline (Blender 4.5).

Conventions, validated against Unreal Engine 5.7 (see ValidateHurlerRig.py):

* **1 Blender unit = 1 centimetre.** Scenes use metric units with a unit scale of 0.01, so Blender's FBX exporter
  writes centimetres with no scale factors and Unreal imports at true size.
* Characters face Blender -Y with +Z up and the FBX export keeps Blender's native axes (forward -Y, up Z). Unreal's
  importer then maps Blender (x, y, z) to mesh space (x, -y, z): the character faces +Y with its left side on +X,
  exactly like Epic's Third Person mannequin, so the in-game mesh component uses a relative yaw of -90 degrees.
* The armature *object* is named "Armature". Unreal then drops that node and "root" is the skeleton's top bone.
* The exported skeleton is exactly the bones with ``use_deform=True``. Everything in SKELETON_BONES is deform
  (including helper bones such as ``root`` and the sockets); IK controls and other authoring-only bones must not be.
"""

import math
from pathlib import Path

import bpy

HEIGHT_CM = 182.0
FRAME_RATE = 60
ARMATURE_OBJECT = "Armature"
BODY_OBJECT = "SK_AshfieldHurler"

SIDES = ("l", "r")
FINGERS = ("thumb", "index", "middle", "ring", "pinky")

# Core bones, parent first. Names and hierarchy are a contract with Unreal and every animation.
CORE_BONES = (
    "root", "pelvis", "spine_01", "spine_02", "spine_03", "neck", "head",
    *[f"{name}_{side}" for side in SIDES for name in ("clavicle", "upperarm", "lowerarm", "hand")],
    *[f"{finger}_{link:02}_{side}" for side in SIDES for finger in FINGERS for link in (1, 2, 3)],
    *[f"{name}_{side}" for side in SIDES for name in ("thigh", "calf", "foot", "ball")],
)
# Helper bones added after skinning: sockets and face anchors. Deform flag stays on so they export.
HELPER_BONES = ("jaw", "eye_l", "eye_r", "ball_carry_l", "hurley_grip_r", "hurley_bas_r")
SKELETON_BONES = CORE_BONES + HELPER_BONES


def use_centimetres(scene=None):
    scene = scene or bpy.context.scene
    units = scene.unit_settings
    units.system = "METRIC"
    units.scale_length = 0.01
    units.length_unit = "CENTIMETERS"
    scene.render.fps = FRAME_RATE
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type == "VIEW_3D":
                area.spaces.active.clip_start = 1.0
                area.spaces.active.clip_end = 20000.0


def check_units(scene=None):
    scene = scene or bpy.context.scene
    units = scene.unit_settings
    if units.system != "METRIC" or abs(units.scale_length - 0.01) > 1e-9:
        raise RuntimeError("Scene must use metric units with unit scale 0.01 (1 Blender unit = 1 cm); call use_centimetres().")


def _select(objects):
    bpy.ops.object.select_all(action="DESELECT")
    for obj in objects:
        obj.select_set(True)
    bpy.context.view_layer.objects.active = objects[0]


_COMMON = dict(
    axis_forward="-Y", axis_up="Z", apply_scale_options="FBX_SCALE_NONE", global_scale=1.0,
    apply_unit_scale=True, bake_space_transform=False, use_selection=True, add_leaf_bones=False,
    primary_bone_axis="Y", secondary_bone_axis="X", use_armature_deform_only=True,
    mesh_smooth_type="FACE", use_mesh_modifiers=True, path_mode="AUTO", embed_textures=False,
)


def export_skeletal_mesh(path, armature, meshes):
    """Skeleton plus skinned meshes, no animation. The mesh file's name becomes the Unreal asset name."""
    check_units()
    _select([armature, *meshes])
    bpy.ops.export_scene.fbx(filepath=str(path), object_types={"ARMATURE", "MESH"}, bake_anim=False, **_COMMON)


def export_static_mesh(path, meshes):
    check_units()
    _select(list(meshes))
    bpy.ops.export_scene.fbx(filepath=str(path), object_types={"MESH"}, bake_anim=False, **_COMMON)


def export_animation(path, armature, action, frame_range=None):
    """Bake *action* on the deform skeleton to one FBX. Keys are sampled every frame at the scene frame rate."""
    check_units()
    scene = bpy.context.scene
    if armature.animation_data is None:
        armature.animation_data_create()
    armature.animation_data.action = action
    start, end = frame_range or action.frame_range
    scene.frame_start, scene.frame_end = int(round(start)), int(round(end))
    _select([armature])
    bpy.ops.export_scene.fbx(
        filepath=str(path), object_types={"ARMATURE"}, bake_anim=True, bake_anim_use_all_actions=False,
        bake_anim_use_nla_strips=False, bake_anim_force_startend_keying=True, bake_anim_step=1.0,
        bake_anim_simplify_factor=0.0, **_COMMON)


def ue_position(point):
    """Blender (cm, facing -Y) to the Unreal mesh-space position produced by the export settings above."""
    x, y, z = point
    return (x, -y, z)


def deform_bone_names(armature):
    return [bone.name for bone in armature.data.bones if bone.use_deform]


def verify_skeleton(armature):
    names = set(deform_bone_names(armature))
    missing = [name for name in SKELETON_BONES if name not in names]
    if missing:
        raise RuntimeError(f"Skeleton is missing contract bones: {missing}")
    extra = sorted(names - set(SKELETON_BONES))
    if extra:
        raise RuntimeError(f"Deform bones outside the contract (use use_deform=False for controls): {extra}")
    if armature.name != ARMATURE_OBJECT:
        raise RuntimeError(f'The armature object must be named "{ARMATURE_OBJECT}", not "{armature.name}"')
