#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "HurlCameraUserSettings.generated.h"

/**
 * The match cameras. The D-pad cycles Broadcast -> End-to-End -> Pro -> Pro Angled in every mode (BeAPro is the PT P8b
 * FIFA-style Pro camera, following the controlled hurler in team play). Values are stored in GameUserSettings.ini.
 */
enum class EHurlingCameraView : uint8 { ProAngled, Broadcast, EndToEnd, BeAPro, Count };

/**
 * PT P8a: the player's camera choices, saved to GameUserSettings.ini (section /Script/HurlingGame.HurlCameraUserSettings):
 * the camera last used in team play and in Be a Pro, and each camera's closeness preset (0 = closest .. 4 = widest).
 * Out-of-range presets clamp when loaded; a camera value that is not a camera falls back to the mode's default. Automation runs and
 * seeded sim launches (-HurlSimQuit) never touch the real file: they start from the defaults and save to
 * Saved/Automation/HurlCameraUserSettings.ini, and tests can point the settings at their own file.
 */
UCLASS(config = GameUserSettings, configdonotcheckdefaults)
class HURLINGGAME_API UHurlCameraUserSettings : public UObject
{
	GENERATED_BODY()

public:
	static constexpr int32 PresetCount = 5;
	/** Each camera's standard look (End-to-End's Standard is its second-closest preset). */
	static constexpr int32 DefaultBroadcastCloseness = 2;
	static constexpr int32 DefaultEndToEndCloseness = 1;
	static constexpr int32 DefaultProAngledCloseness = 2;
	static constexpr int32 DefaultProCloseness = 2;

	/** The live settings: loaded once from GameUserSettings.ini (or, in an automation run, reset to the defaults). */
	static UHurlCameraUserSettings& Get();

	/** The cameras in the D-pad cycle for the mode, in order. */
	static TArray<EHurlingCameraView, TInlineAllocator<4>> GetCycle(bool bBeAPro);
	static bool IsInCycle(EHurlingCameraView View, bool bBeAPro);
	/** The camera a mode starts on before anything is saved: Broadcast in team play, Pro in Be a Pro. */
	static EHurlingCameraView GetDefaultCamera(bool bBeAPro);

	EHurlingCameraView GetCamera(bool bBeAPro) const;
	void SetCamera(bool bBeAPro, EHurlingCameraView View);
	/** The camera's closeness preset (0 = closest .. PresetCount - 1 = widest). */
	int32 GetPreset(EHurlingCameraView View) const;
	void SetPreset(EHurlingCameraView View, int32 Preset);

	/** Clamps every stored value into range (a camera outside its mode's cycle falls back to the mode's default). */
	void Sanitize();
	void ResetToDefaults();
	/** Writes the settings to their file (GameUserSettings.ini, or the isolated file in tests and automation runs). */
	bool Save();
	/** Re-reads the settings from their file and sanitizes them. */
	void Load();

	/** Points the live settings at IniFilename (tests) and loads them from it; an empty name restores GameUserSettings.ini. */
	static void SetStorageOverride(const FString& IniFilename);
	FString GetStorageFilename() const;
	static FString GetConfigSection();

	/**
	 * A seeded sim (hurl.Sim.Run) runs on the defaults so its camera stream never depends on the player's saved choice; any
	 * save during the sim goes to the automation file. EndSimDefaults restores the previous values and file (no-op if inactive).
	 */
	void BeginSimDefaults();
	void EndSimDefaults();

	/** Stored values, public for the tests' corrupt-value checks (use the accessors above in game code). */
	UPROPERTY(config)
	int32 TeamPlayCamera = static_cast<int32>(EHurlingCameraView::Broadcast);

	UPROPERTY(config)
	int32 BeAProCamera = static_cast<int32>(EHurlingCameraView::BeAPro);

	UPROPERTY(config)
	int32 BroadcastCloseness = DefaultBroadcastCloseness;

	UPROPERTY(config)
	int32 EndToEndCloseness = DefaultEndToEndCloseness;

	UPROPERTY(config)
	int32 ProAngledCloseness = DefaultProAngledCloseness;

	UPROPERTY(config)
	int32 ProCloseness = DefaultProCloseness;

private:
	int32* PresetSlot(EHurlingCameraView View);
	const int32* PresetSlot(EHurlingCameraView View) const;
	static bool IsAutomationRun();

	FString StorageOverride;

	bool bSimDefaults = false;
	TArray<int32> PreSimValues;
	FString PreSimStorageOverride;
};
