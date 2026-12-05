"""Import the CC0 Poly Haven broadleaf trees and foliage materials into /Game/Ashfield/Stadium/Foliage/.

Run via Tools\\Invoke-UnrealPython.ps1 against a disposable stage project:
    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\ImportStadiumSurroundings.py -Project Saved\\StageStadium\\StageStadium.uproject
"""

import os
from pathlib import Path

import unreal

REPO = Path(__file__).resolve().parents[1]
BUILD = Path(os.environ.get("ASHFIELD_SURROUNDINGS_DIR", str(REPO / "Saved" / "Surroundings" / "build"))).resolve()
ROOT = "/Game/Ashfield/Stadium/Foliage"
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary
MAT = unreal.MaterialEditingLibrary
S = unreal.MaterialSamplerType
MP = unreal.MaterialProperty


def import_tex(path, kind):
    name = path.stem
    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = f"{ROOT}/Textures"
    task.destination_name = name
    task.automated = task.replace_existing = task.replace_existing_settings = True
    task.save = False
    ASSETS.import_asset_tasks([task])
    tex = EDIT.load_asset(f"{ROOT}/Textures/{name}")
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError(f"Failed to import texture {path}")
    tex.set_editor_property("max_texture_size", 1024)
    if kind == "color":
        tex.set_editor_property("srgb", True)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
    elif kind == "normal":
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        tex.set_editor_property("flip_green_channel", True)
    else:
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
    EDIT.save_loaded_asset(tex, only_if_is_dirty=False)
    return tex


def make_mat(name):
    path = f"{ROOT}/Materials/{name}"
    mat = EDIT.load_asset(path) if EDIT.does_asset_exist(path) else ASSETS.create_asset(
        name, f"{ROOT}/Materials", unreal.Material, unreal.MaterialFactoryNew())
    MAT.delete_all_material_expressions(mat)
    mat.set_editor_property("used_with_instanced_static_meshes", True)
    mat.set_editor_property("used_with_nanite", True)
    return mat


def wire(src, pin, dst, name):
    if not MAT.connect_material_expressions(src, pin, dst, name):
        raise RuntimeError(f"Cannot connect {src.get_name()}.{pin} -> {dst.get_name()}.{name}")


def build_bark_mat(name, bc_tex, n_tex=None, r_tex=None, tint=(0.68, 0.64, 0.58)):
    m = make_mat(name)
    bc = MAT.create_material_expression(m, unreal.MaterialExpressionTextureSample, -600, -160)
    bc.set_editor_property("texture", bc_tex)
    bc.set_editor_property("sampler_type", S.SAMPLERTYPE_COLOR)
    mul = MAT.create_material_expression(m, unreal.MaterialExpressionMultiply, -300, -160)
    col = MAT.create_material_expression(m, unreal.MaterialExpressionConstant3Vector, -600, -320)
    col.set_editor_property("constant", unreal.LinearColor(*tint, 1.0))
    wire(bc, "RGB", mul, "A")
    wire(col, "", mul, "B")
    MAT.connect_material_property(mul, "", MP.MP_BASE_COLOR)
    if n_tex:
        n = MAT.create_material_expression(m, unreal.MaterialExpressionTextureSample, -600, 120)
        n.set_editor_property("texture", n_tex)
        n.set_editor_property("sampler_type", S.SAMPLERTYPE_NORMAL)
        MAT.connect_material_property(n, "RGB", MP.MP_NORMAL)
    if r_tex:
        r = MAT.create_material_expression(m, unreal.MaterialExpressionTextureSample, -600, 340)
        r.set_editor_property("texture", r_tex)
        r.set_editor_property("sampler_type", S.SAMPLERTYPE_MASKS)
        MAT.connect_material_property(r, "R", MP.MP_ROUGHNESS)
    else:
        rc = MAT.create_material_expression(m, unreal.MaterialExpressionConstant, -300, 340)
        rc.set_editor_property("r", 0.88)
        MAT.connect_material_property(rc, "", MP.MP_ROUGHNESS)
    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)
    return m


def build_leaf_mat(bc_tex, n_tex, r_tex, a_tex):
    m = make_mat("M_Tree_Leaf")
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("opacity_mask_clip_value", 0.36)

    bc = MAT.create_material_expression(m, unreal.MaterialExpressionTextureSample, -700, -240)
    bc.set_editor_property("texture", bc_tex)
    bc.set_editor_property("sampler_type", S.SAMPLERTYPE_COLOR)
    # Deep Irish broadleaf woodland green with slight per-instance tonal variation
    rnd = MAT.create_material_expression(m, unreal.MaterialExpressionPerInstanceRandom, -920, -420)
    tint_a = MAT.create_material_expression(m, unreal.MaterialExpressionConstant3Vector, -920, -560)
    tint_a.set_editor_property("constant", unreal.LinearColor(0.32, 0.44, 0.24, 1.0))
    tint_b = MAT.create_material_expression(m, unreal.MaterialExpressionConstant3Vector, -920, -280)
    tint_b.set_editor_property("constant", unreal.LinearColor(0.50, 0.62, 0.36, 1.0))
    lerp = MAT.create_material_expression(m, unreal.MaterialExpressionLinearInterpolate, -660, -440)
    wire(tint_a, "", lerp, "A")
    wire(tint_b, "", lerp, "B")
    wire(rnd, "", lerp, "Alpha")

    col = MAT.create_material_expression(m, unreal.MaterialExpressionMultiply, -340, -260)
    wire(bc, "RGB", col, "A")
    wire(lerp, "", col, "B")
    MAT.connect_material_property(col, "", MP.MP_BASE_COLOR)

    sss = MAT.create_material_expression(m, unreal.MaterialExpressionMultiply, -340, -60)
    sss.set_editor_property("const_b", 0.35)
    wire(col, "", sss, "A")
    MAT.connect_material_property(sss, "", MP.MP_SUBSURFACE_COLOR)

    n = MAT.create_material_expression(m, unreal.MaterialExpressionTextureSample, -700, 80)
    n.set_editor_property("texture", n_tex)
    n.set_editor_property("sampler_type", S.SAMPLERTYPE_NORMAL)
    MAT.connect_material_property(n, "RGB", MP.MP_NORMAL)

    r = MAT.create_material_expression(m, unreal.MaterialExpressionTextureSample, -700, 320)
    r.set_editor_property("texture", r_tex)
    r.set_editor_property("sampler_type", S.SAMPLERTYPE_MASKS)
    r_bias = MAT.create_material_expression(m, unreal.MaterialExpressionLinearInterpolate, -340, 320)
    r_bias.set_editor_property("const_a", 0.56)
    r_bias.set_editor_property("const_b", 0.86)
    wire(r, "R", r_bias, "Alpha")
    MAT.connect_material_property(r_bias, "", MP.MP_ROUGHNESS)

    a = MAT.create_material_expression(m, unreal.MaterialExpressionTextureSample, -700, 560)
    a.set_editor_property("texture", a_tex)
    a.set_editor_property("sampler_type", S.SAMPLERTYPE_MASKS)
    MAT.connect_material_property(a, "R", MP.MP_OPACITY_MASK)

    MAT.recompile_material(m)
    EDIT.save_loaded_asset(m, only_if_is_dirty=False)
    return m


def import_tree_mesh(path, mats):
    name = path.stem
    options = unreal.FbxImportUI()
    options.set_editor_property("automated_import_should_detect_type", False)
    options.set_editor_property("mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
    options.set_editor_property("import_materials", False)
    options.set_editor_property("import_textures", False)
    data = options.get_editor_property("static_mesh_import_data")
    data.set_editor_property("auto_generate_collision", False)
    data.set_editor_property("generate_lightmap_u_vs", False)
    data.set_editor_property("build_nanite", True)
    data.set_editor_property("combine_meshes", True)
    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = f"{ROOT}/Meshes"
    task.destination_name = name
    task.automated = task.replace_existing = task.replace_existing_settings = True
    task.save = False
    task.options = options
    ASSETS.import_asset_tasks([task])
    mesh = EDIT.load_asset(f"{ROOT}/Meshes/{name}")
    if not isinstance(mesh, unreal.StaticMesh):
        raise RuntimeError(f"Failed to import {name}")
    for i, entry in enumerate(mesh.get_editor_property("static_materials")):
        slot = str(entry.get_editor_property("material_slot_name"))
        if slot in mats:
            mesh.set_material(i, mats[slot])
        else:
            mesh.set_material(i, mats["Tree_Bark"])
    # Enable Nanite Preserve Area so masked broadleaf crowns stay full and crisp at stadium distances
    ns = mesh.get_editor_property("nanite_settings")
    ns.set_editor_property("enabled", True)
    try:
        ns.set_editor_property("b_preserve_area", True)
    except Exception:
        pass
    mesh.set_editor_property("nanite_settings", ns)
    EDIT.save_loaded_asset(mesh, only_if_is_dirty=False)
    box = mesh.get_bounding_box()
    size = box.max - box.min
    unreal.log(f"Imported Nanite tree {name}: {mesh.get_num_triangles(0)} tris, {size.x:.0f}x{size.y:.0f}x{size.z:.0f} cm")


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.JPG 0")
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    tdir = BUILD / "Textures"
    tex = {
        "bark_bc": import_tex(tdir / "T_Tree_Bark_BC.jpg", "color"),
        "branch_bc": import_tex(tdir / "T_Tree_Branch_BC.png", "color"),
        "branch_n": import_tex(tdir / "T_Tree_Branch_N.png", "normal"),
        "branch_r": import_tex(tdir / "T_Tree_Branch_R.png", "mask"),
        "leaf_bc": import_tex(tdir / "T_Tree_Leaf_BC.png", "color"),
        "leaf_n": import_tex(tdir / "T_Tree_Leaf_N.png", "normal"),
        "leaf_r": import_tex(tdir / "T_Tree_Leaf_R.png", "mask"),
        "leaf_a": import_tex(tdir / "T_Tree_Leaf_A.png", "mask"),
    }
    mats = {
        "Tree_Bark": build_bark_mat("M_Tree_Bark", tex["bark_bc"], tint=(0.62, 0.58, 0.52)),
        "Tree_Branch": build_bark_mat("M_Tree_Branch", tex["branch_bc"], tex["branch_n"], tex["branch_r"], tint=(0.62, 0.58, 0.52)),
        "Tree_Leaf": build_leaf_mat(tex["leaf_bc"], tex["leaf_n"], tex["leaf_r"], tex["leaf_a"]),
    }
    for fbx in sorted((BUILD / "Meshes").glob("SM_Tree_*.fbx")):
        import_tree_mesh(fbx, mats)
    EDIT.save_directory(ROOT, only_if_is_dirty=False)
    unreal.log("Ashfield surroundings trees imported.")


if __name__ == "__main__":
    main()
