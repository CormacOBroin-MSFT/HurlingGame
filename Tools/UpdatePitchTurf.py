"""Rebuild M_PitchTurf and MI_PitchTurf_* in place with T_PitchStencils_M and deeper broadcast turf shading.

Runs inside UnrealEditor-Cmd via Tools\\Invoke-UnrealPython.ps1 against a stage holding Content/Ashfield/Pitch/Turf.
"""

import os
import sys
from pathlib import Path
import unreal

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
import BuildPitchMaterials as M  # noqa: E402

ROOT = "/Game/Ashfield/Pitch/Turf"
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary
MAT = unreal.MaterialEditingLibrary
SAMPLER = unreal.MaterialSamplerType
SAMPLER_KINDS = {
    "color": SAMPLER.SAMPLERTYPE_COLOR,
    "normal": SAMPLER.SAMPLERTYPE_NORMAL,
    "masks": SAMPLER.SAMPLERTYPE_MASKS,
    "linear_color": SAMPLER.SAMPLERTYPE_LINEAR_COLOR,
}

# Verified means from BuildPitchTextures.py (ambientCG Grass008 + Poly Haven baseball_playground)
TURF_STATS = {
    "grass": {"mean_bc_linear": [0.062, 0.126, 0.019], "mean_orh": [0.85, 0.80, 0.44]},
    "soil": {"mean_bc_linear": [0.108, 0.082, 0.060], "mean_orh": [0.85, 0.85, 0.45]},
}


def import_stencil(path):
    name = path.stem
    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = ROOT
    task.destination_name = name
    task.automated = task.replace_existing = task.replace_existing_settings = True
    task.save = False
    ASSETS.import_asset_tasks([task])
    tex = EDIT.load_asset(f"{ROOT}/{name}")
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError(f"Failed to import {path}")
    tex.set_editor_property("srgb", False)
    tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
    tex.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
    tex.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
    EDIT.save_loaded_asset(tex, only_if_is_dirty=False)
    return tex


def expr(material, kind, x, y, **settings):
    node = MAT.create_material_expression(material, kind, x, y)
    for key, value in settings.items():
        node.set_editor_property(key, value)
    return node


def connect(source, target, input_name="", output_name=""):
    if not MAT.connect_material_expressions(source, output_name, target, input_name):
        raise RuntimeError(f"Cannot connect {source.get_name()}[{output_name}] -> {target.get_name()}[{input_name}]")


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous([ROOT], True)

    stencil_path = Path(os.environ["ASHFIELD_STENCIL_PNG"]).resolve()
    textures = {"T_PitchStencils_M": import_stencil(stencil_path)}
    for _, _, asset_name, _ in M.TURF_TEXTURES:
        if asset_name not in textures:
            tex = unreal.load_asset(f"{ROOT}/{asset_name}.{asset_name}") or EDIT.load_asset(f"{ROOT}/{asset_name}")
            if not isinstance(tex, unreal.Texture2D):
                raise RuntimeError(f"Missing existing turf texture {ROOT}/{asset_name}")
            textures[asset_name] = tex

    material = unreal.load_asset(f"{ROOT}/M_PitchTurf.M_PitchTurf") or EDIT.load_asset(f"{ROOT}/M_PitchTurf")
    if not isinstance(material, unreal.Material):
        raise RuntimeError(f"Missing master material {ROOT}/M_PitchTurf")
    MAT.delete_all_material_expressions(material)
    for flag in ("used_with_nanite", "used_with_instanced_static_meshes"):
        try:
            material.set_editor_property(flag, True)
        except Exception:
            pass

    uv = expr(material, unreal.MaterialExpressionTextureCoordinate, -1500, -300)
    dx = expr(material, unreal.MaterialExpressionDDX, -1250, -400)
    dy = expr(material, unreal.MaterialExpressionDDY, -1250, -250)
    connect(uv, dx)
    connect(uv, dy)
    camera = expr(material, unreal.MaterialExpressionCameraVectorWS, -1500, -120)
    wired = [("UV", uv), ("dUVdx", dx), ("dUVdy", dy), ("CamVec", camera)]

    y = 0
    for input_name, parameter, asset_name, kind in M.TURF_TEXTURES:
        node = expr(material, unreal.MaterialExpressionTextureObjectParameter, -1500, y,
                    parameter_name=parameter, texture=textures[asset_name],
                    sampler_type=SAMPLER_KINDS[kind], group="Textures")
        wired.append((input_name, node))
        y += 130
    for name, default, group in M.TURF_SCALARS:
        wired.append((name, expr(material, unreal.MaterialExpressionScalarParameter, -1200, y,
                                 parameter_name=name, default_value=default, group=group)))
        y += 90
    for name, default, group in M.TURF_VECTORS:
        wired.append((name, expr(material, unreal.MaterialExpressionVectorParameter, -1200, y,
                                 parameter_name=name, default_value=unreal.LinearColor(*default, 1.0), group=group)))
        y += 120

    core = expr(material, unreal.MaterialExpressionCustom, -700, 0,
                code=M.turf_hlsl(TURF_STATS), description="PitchTurfCore",
                output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    custom_inputs = []
    for name, _ in wired:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", name)
        custom_inputs.append(ci)
    core.set_editor_property("inputs", custom_inputs)
    custom_outputs = []
    for name, kind in (("OutNormal", unreal.CustomMaterialOutputType.CMOT_FLOAT3),
                       ("OutRoughness", unreal.CustomMaterialOutputType.CMOT_FLOAT1),
                       ("OutAO", unreal.CustomMaterialOutputType.CMOT_FLOAT1)):
        co = unreal.CustomOutput()
        co.set_editor_property("output_name", name)
        co.set_editor_property("output_type", kind)
        custom_outputs.append(co)
    core.set_editor_property("additional_outputs", custom_outputs)
    for input_name, node in wired:
        connect(node, core, input_name)

    for out_name, prop in (("", unreal.MaterialProperty.MP_BASE_COLOR),
                           ("OutNormal", unreal.MaterialProperty.MP_NORMAL),
                           ("OutRoughness", unreal.MaterialProperty.MP_ROUGHNESS),
                           ("OutAO", unreal.MaterialProperty.MP_AMBIENT_OCCLUSION)):
        if not MAT.connect_material_property(core, out_name, prop):
            raise RuntimeError(f"Could not connect M_PitchTurf {prop}")

    MAT.recompile_material(material)
    EDIT.save_loaded_asset(material, only_if_is_dirty=False)

    for inst_name in ("MI_PitchTurf_Match", "MI_PitchTurf_Diamond", "MI_PitchTurf_Worn"):
        inst = unreal.load_asset(f"{ROOT}/{inst_name}.{inst_name}")
        if isinstance(inst, unreal.MaterialInstanceConstant):
            MAT.set_material_instance_texture_parameter_value(inst, "Stencils", textures["T_PitchStencils_M"])
            MAT.update_material_instance(inst)
            EDIT.save_loaded_asset(inst, only_if_is_dirty=False)

    EDIT.save_directory(ROOT, only_if_is_dirty=False)
    unreal.log("M_PitchTurf rebuilt with Inter.ttf stencils and rich broadcast turf shading.")


if __name__ == "__main__":
    main()
