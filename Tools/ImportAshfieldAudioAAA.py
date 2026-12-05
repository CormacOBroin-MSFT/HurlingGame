"""Import synthesized AAA Ashfield match audio cues into /Game/Ashfield/Audio."""

import os
from pathlib import Path
import unreal

REPO = Path(__file__).resolve().parents[1]
ASSETS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.EditorAssetLibrary

EXPECTED_CUES = (
    "SW_CrowdAttackSwell",
    "SW_CrowdNearMiss",
    "SW_CrowdGoalRoar",
    "SW_HurleyHook",
    "SW_HandPass",
    "SW_TurfSkid",
    "SW_WhistleDouble",
    "SW_WhistleFullTime",
    "SW_StadiumPAChime",
)

LOOPING_CUES = {"SW_CrowdAttackSwell"}


def import_audio(wav_dir: Path) -> None:
    dest = "/Game/Ashfield/Audio"
    missing = [name for name in EXPECTED_CUES if not (wav_dir / f"{name}.wav").is_file()]
    if missing:
        raise FileNotFoundError(f"Missing expected WAV files in {wav_dir}: {', '.join(missing)}")

    for name in EXPECTED_CUES:
        wav = wav_dir / f"{name}.wav"
        task = unreal.AssetImportTask()
        task.filename = str(wav)
        task.destination_path = dest
        task.destination_name = name
        task.automated = True
        task.replace_existing = True
        task.replace_existing_settings = True
        task.save = True
        ASSETS.import_asset_tasks([task])

        sound = EDIT.load_asset(f"{dest}/{name}")
        if not isinstance(sound, unreal.SoundWave):
            raise RuntimeError(f"Failed to import SoundWave {wav}")
        sound.set_sound_asset_compression_type(unreal.SoundAssetCompressionType.PCM)
        sound.set_editor_property("looping", name in LOOPING_CUES)
        if not EDIT.save_loaded_asset(sound, only_if_is_dirty=False):
            raise RuntimeError(f"Failed to save SoundWave {sound.get_path_name()}")
        unreal.log(f"Audio AAA imported: {sound.get_path_name()} (looping={name in LOOPING_CUES})")

    EDIT.save_directory(dest, only_if_is_dirty=False)


def main() -> None:
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.SyncToBrowser 0")
    default_dir = REPO / "Saved" / "Fleet" / "W1E_UIReplayAudio" / "Wav"
    wav_dir = Path(os.environ.get("ASHFIELD_AUDIO_DIR", str(default_dir))).resolve()
    import_audio(wav_dir)
    unreal.log("Ashfield AAA audio import complete.")


if __name__ == "__main__":
    main()
