"""Import the pinned CC0 Poly Haven overcast sky as a cubemap for Ashfield's skylight."""

import hashlib
import os
from pathlib import Path

import unreal


SOURCE = Path(__file__).resolve().parents[1] / "Saved/Stadium/downloads/hdri/kloofendal_overcast_puresky_2k.hdr"
SHA256 = "312b1b04b7f10057a4f1418abc59d1166c8933cc93fc72051502edaf8d6b2fcd"
DESTINATION = "/Game/Ashfield/Stadium/Lighting"
NAME = "T_AshfieldOvercast"

source = Path(os.environ.get("ASHFIELD_SKY_SOURCE", SOURCE)).resolve()
if hashlib.sha256(source.read_bytes()).hexdigest() != SHA256:
    raise RuntimeError(f"Unexpected SHA-256 for {source}")

# The Interchange HDR importer opens Slate on completion even in this commandlet.
unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.HDR 0")
task = unreal.AssetImportTask()
task.filename = str(source)
task.destination_path = DESTINATION
task.destination_name = NAME
task.automated = True
task.replace_existing = True
task.factory = unreal.TextureFactory()
task.save = True
unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])

cube = unreal.EditorAssetLibrary.load_asset(f"{DESTINATION}/{NAME}")
if not isinstance(cube, unreal.TextureCube):
    raise RuntimeError("Ashfield's overcast sky did not import as an HDR cubemap")
unreal.log(f"Ashfield sky ready: {cube.get_path_name()}")
