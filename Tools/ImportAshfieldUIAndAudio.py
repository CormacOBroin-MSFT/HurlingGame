"""Import synthesized Ashfield match audio cues into /Game/Ashfield/Audio."""

import os
from pathlib import Path
import unreal

REPO = Path(__file__).resolve().parents[1]
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary


def import_audio(wav_dir: Path):
    dest = "/Game/Ashfield/Audio"
    for wav in sorted(wav_dir.glob("SW_*.wav")):
        task = unreal.AssetImportTask()
        task.filename = str(wav)
        task.destination_path = dest
        task.destination_name = wav.stem
        task.automated = task.replace_existing = task.replace_existing_settings = True
        task.save = True
        ASSETS.import_asset_tasks([task])
        sound = EDIT.load_asset(f"{dest}/{wav.stem}")
        if not isinstance(sound, unreal.SoundWave):
            raise RuntimeError(f"Failed to import sound {wav}")
        unreal.log(f"Audio imported: {sound.get_path_name()}")
    EDIT.save_directory(dest, only_if_is_dirty=False)


def main():
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    wav_dir = Path(os.environ.get("ASHFIELD_AUDIO_DIR", str(REPO / "Saved" / "AudioBuild"))).resolve()
    import_audio(wav_dir)


if __name__ == "__main__":
    main()
