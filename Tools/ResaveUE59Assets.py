"""Resave the 6 assets that a UE 5.9 property redirect touches (PR B, M5).

UE 5.9 renamed ``FAnimNode_RetargetPoseFromMesh::LODThreshold``/``LODThresholdForIK`` to ``MaxLOD``/``MaxLODForIK``
and ``FIKRetargetOpSettingsBase::LODThreshold`` to ``MaxLOD`` (``IKRig/Config/DefaultIKRig.ini`` redirects). The
redirects apply on load but don't dirty the packages, so each one is saved explicitly, once, on 5.9.

The list is the name-table scan in the PR B spec, section 8.1: every asset under ``Content`` that contains
``LODThreshold`` and also ``AnimNode_RetargetPoseFromMesh`` or ``IKRetargeter``. Other anim BPs that contain
``LODThreshold`` get it from nodes 5.9 didn't rename, so loading them applies no redirect.

Run headless on the real project through ``Tools/Invoke-UnrealPython.ps1`` (``-Show .`` so every line is logged):

    powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
        -Script Tools\\ResaveUE59Assets.py -Project <worktree>\\HurlingGame.uproject `
        -Env HURL_RESAVE_MODE=check -Show . -Engine "C:\\Program Files\\Epic Games\\UE_5.9"

Modes (``HURL_RESAVE_MODE``):
- ``check`` (default): assert the engine is 5.9.0 and the project is this repository's, then load every asset.
  Prints ``RESAVE CHECK <n>/<N>``. Saves nothing.
- ``save``: the same checks, then ``save_asset(path, only_if_is_dirty=False)`` for each asset. Prints
  ``RESAVE SAVED <n>/<N>`` and raises unless all N saved.
"""

import os

import unreal

ASSETS = [
    "/Game/Ashfield/Anim/Retarget/RTG_Legacy_to_UE5",
    "/Game/Ashfield/Hurler/Rig/RTG_AshfieldHurler",
    "/Game/MetaHumans/ABP_MetaHuman_Retarget_Ref",
    "/Game/MetaHumans/Common/Common/RTG_metahuman_base_skel_AnimBP",
    "/Game/ThirdParty/GASP/MetaHumans/Common/Common/Rigs/RTG_UEFN_to_Metahuman_nrw",
    "/Game/ThirdParty/GASP/MetaHumans/Common/Common/Rigs/RTG_UEFN_to_Metahuman_ovw",
]


def _norm(path):
    return os.path.normcase(os.path.normpath(os.path.abspath(path)))


def _check():
    version = unreal.SystemLibrary.get_engine_version()
    if not version.startswith("5.9.0"):
        raise RuntimeError(f"RESAVE: engine is {version}, expected 5.9.0")
    project = _norm(unreal.Paths.convert_relative_path_to_full(unreal.Paths.get_project_file_path()))
    try:
        expected = _norm(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "HurlingGame.uproject"))
    except NameError:
        expected = project if os.path.isfile(os.path.join(os.path.dirname(project), "Tools", "ResaveUE59Assets.py")) else "<this repository>"
    if project != expected:
        raise RuntimeError(f"RESAVE: project is {project}, expected {expected}")
    loaded = 0
    for path in ASSETS:
        if not unreal.EditorAssetLibrary.does_asset_exist(path):
            raise RuntimeError(f"RESAVE: missing asset {path}")
        if unreal.EditorAssetLibrary.load_asset(path) is None:
            raise RuntimeError(f"RESAVE: failed to load {path}")
        loaded += 1
    unreal.log(f"RESAVE CHECK {loaded}/{len(ASSETS)}")
    return loaded


def main():
    mode = os.environ.get("HURL_RESAVE_MODE", "check").strip().lower()
    if mode not in ("check", "save"):
        raise RuntimeError(f"RESAVE: unknown HURL_RESAVE_MODE '{mode}' (check or save)")
    _check()
    if mode == "save":
        saved = 0
        for path in ASSETS:
            if unreal.EditorAssetLibrary.save_asset(path, only_if_is_dirty=False):
                saved += 1
            else:
                unreal.log_error(f"RESAVE: save_asset failed for {path}")
        unreal.log(f"RESAVE SAVED {saved}/{len(ASSETS)}")
        if saved != len(ASSETS):
            raise RuntimeError(f"RESAVE: saved {saved} of {len(ASSETS)}")


main()
