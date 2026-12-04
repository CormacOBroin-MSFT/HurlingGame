"""Blender materials for the Ashfield hurler kit.

``MATERIAL_SLOTS`` is the contract with the game code: slot names and their order in the skeletal mesh.
Phase 1 uses flat physically based preview colours; later phases replace them with textured node trees.
"""

import bpy

MATERIAL_SLOTS = (
    "SkinBody", "SkinHead", "Eyes", "Lashes", "Brows", "Hair", "Teeth", "Jersey", "JerseyTrim", "Shorts", "Socks",
    "Boots", "BootSole", "Helmet", "HelmetTrim", "Cage", "Hurley", "HurleyGrip", "HurleyBand", "Numbers",
)

# base colour (linear), roughness, metallic
PREVIEW = {
    "SkinBody": ((0.50, 0.30, 0.22), 0.52, 0.0), "SkinHead": ((0.52, 0.31, 0.23), 0.5, 0.0),
    "Eyes": ((0.85, 0.83, 0.80), 0.08, 0.0), "Lashes": ((0.012, 0.009, 0.007), 0.6, 0.0),
    "Brows": ((0.03, 0.02, 0.014), 0.6, 0.0), "Hair": ((0.035, 0.023, 0.015), 0.55, 0.0),
    "Teeth": ((0.72, 0.68, 0.58), 0.3, 0.0),
    "Jersey": ((0.025, 0.13, 0.33), 0.72, 0.0), "JerseyTrim": ((0.85, 0.62, 0.08), 0.7, 0.0),
    "Shorts": ((0.72, 0.74, 0.78), 0.72, 0.0), "Socks": ((0.025, 0.11, 0.28), 0.82, 0.0),
    "Boots": ((0.012, 0.014, 0.018), 0.45, 0.0), "BootSole": ((0.55, 0.56, 0.58), 0.5, 0.0),
    "Helmet": ((0.025, 0.13, 0.33), 0.28, 0.0), "HelmetTrim": ((0.85, 0.62, 0.08), 0.4, 0.0),
    "Cage": ((0.60, 0.62, 0.64), 0.32, 1.0), "Hurley": ((0.60, 0.40, 0.20), 0.5, 0.0),
    "HurleyGrip": ((0.02, 0.022, 0.026), 0.7, 0.0), "HurleyBand": ((0.62, 0.63, 0.64), 0.3, 1.0),
    "Numbers": ((0.9, 0.9, 0.9), 0.7, 0.0),
}


def preview_material(name):
    mat = bpy.data.materials.get(name) or bpy.data.materials.new(name)
    color, roughness, metallic = PREVIEW.get(name, ((0.5, 0.5, 0.5), 0.5, 0.0))
    mat.use_nodes = True
    mat.diffuse_color = (*color, 1)
    shader = mat.node_tree.nodes.get("Principled BSDF")
    if shader is not None:
        shader.inputs["Base Color"].default_value = (*color, 1)
        shader.inputs["Roughness"].default_value = roughness
        shader.inputs["Metallic"].default_value = metallic
    mat.roughness = roughness
    mat.metallic = metallic
    return mat


def ensure_previews():
    for name in MATERIAL_SLOTS:
        preview_material(name)
