"""Create /Game/Ashfield/Hurler/M_HurlerTint, a plain skeletal-mesh-capable tint material.

The player falls back to it (one dynamic instance per slot, coloured from the slot name) for any skeletal-mesh slot that has
no authored hurler material. Run with Tools/Invoke-UnrealPython.ps1 against a staging project.
"""

import unreal

PATH = "/Game/Ashfield/Hurler"
NAME = "M_HurlerTint"


def main():
    if unreal.EditorAssetLibrary.does_asset_exist(f"{PATH}/{NAME}"):
        unreal.EditorAssetLibrary.delete_asset(f"{PATH}/{NAME}")
    material = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        NAME, PATH, unreal.Material, unreal.MaterialFactoryNew())
    material.set_editor_property("used_with_skeletal_mesh", True)
    library = unreal.MaterialEditingLibrary
    colour = library.create_material_expression(material, unreal.MaterialExpressionVectorParameter, -420, -80)
    colour.set_editor_property("parameter_name", "Color")
    colour.set_editor_property("default_value", unreal.LinearColor(0.5, 0.5, 0.5, 1.0))
    roughness = library.create_material_expression(material, unreal.MaterialExpressionScalarParameter, -420, 120)
    roughness.set_editor_property("parameter_name", "Roughness")
    roughness.set_editor_property("default_value", 0.58)
    library.connect_material_property(colour, "", unreal.MaterialProperty.MP_BASE_COLOR)
    library.connect_material_property(roughness, "", unreal.MaterialProperty.MP_ROUGHNESS)
    library.recompile_material(material)
    unreal.EditorAssetLibrary.save_loaded_asset(material)
    unreal.log(f"Created {PATH}/{NAME}")


main()
