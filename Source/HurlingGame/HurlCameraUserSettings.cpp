#include "HurlCameraUserSettings.h"

#include "HurlingGame.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"

namespace
{
	TWeakObjectPtr<UHurlCameraUserSettings> HurlCameraSettingsInstance;

	FString HurlCameraSettingsAutomationFile()
	{
		return FPaths::ProjectSavedDir() / TEXT("Automation") / TEXT("HurlCameraUserSettings.ini");
	}
}

bool UHurlCameraUserSettings::IsAutomationRun()
{
	// The test runner starts the game with -ExecCmds="Automation RunTests ..." (or "Automation List; RunTests ..." from
	// Tools\Run-Gate.ps1), so the settings are isolated from the player's file before the first test sets GIsAutomationTesting.
	// Seeded sim launches (-HurlSimQuit, Tools\Run-PlaytestSim.ps1) are isolated the same way.
	const TCHAR* CommandLine = FCommandLine::Get();
	return GIsAutomationTesting || FCString::Strifind(CommandLine, TEXT("Automation Run")) != nullptr
		|| FCString::Strifind(CommandLine, TEXT("Automation List")) != nullptr || FParse::Param(CommandLine, TEXT("HurlSimQuit"));
}

UHurlCameraUserSettings& UHurlCameraUserSettings::Get()
{
	UHurlCameraUserSettings* Instance = HurlCameraSettingsInstance.Get();
	if (!Instance)
	{
		// Rooted for the life of the process: every controller and the camera share one copy of the player's choices.
		Instance = NewObject<UHurlCameraUserSettings>(GetTransientPackage(), NAME_None, RF_Transient);
		Instance->AddToRoot();
		HurlCameraSettingsInstance = Instance;
		if (IsAutomationRun())
		{
			// Deterministic tests: the defaults, saved only to the automation file.
			Instance->StorageOverride = HurlCameraSettingsAutomationFile();
			Instance->ResetToDefaults();
		}
		else
		{
			Instance->Load();
		}
	}
	return *Instance;
}

TArray<EHurlingCameraView, TInlineAllocator<4>> UHurlCameraUserSettings::GetCycle(bool bBeAPro)
{
	// PT P8b: the Pro camera is in the cycle in every mode (in team play it follows the controlled hurler).
	(void)bBeAPro;
	return {EHurlingCameraView::Broadcast, EHurlingCameraView::EndToEnd, EHurlingCameraView::BeAPro, EHurlingCameraView::ProAngled};
}

bool UHurlCameraUserSettings::IsInCycle(EHurlingCameraView View, bool bBeAPro)
{
	return GetCycle(bBeAPro).Contains(View);
}

EHurlingCameraView UHurlCameraUserSettings::GetDefaultCamera(bool bBeAPro)
{
	return bBeAPro ? EHurlingCameraView::BeAPro : EHurlingCameraView::Broadcast;
}

EHurlingCameraView UHurlCameraUserSettings::GetCamera(bool bBeAPro) const
{
	// PT P8b: a value that is not a camera at all falls back to the mode's default rather than clamping onto whichever
	// camera sits at the end of the enum.
	const int32 Raw = bBeAPro ? BeAProCamera : TeamPlayCamera;
	if (Raw < 0 || Raw >= static_cast<int32>(EHurlingCameraView::Count))
	{
		return GetDefaultCamera(bBeAPro);
	}
	const EHurlingCameraView View = static_cast<EHurlingCameraView>(Raw);
	return IsInCycle(View, bBeAPro) ? View : GetDefaultCamera(bBeAPro);
}

void UHurlCameraUserSettings::SetCamera(bool bBeAPro, EHurlingCameraView View)
{
	if (IsInCycle(View, bBeAPro))
	{
		(bBeAPro ? BeAProCamera : TeamPlayCamera) = static_cast<int32>(View);
	}
}

int32* UHurlCameraUserSettings::PresetSlot(EHurlingCameraView View)
{
	return const_cast<int32*>(static_cast<const UHurlCameraUserSettings*>(this)->PresetSlot(View));
}

const int32* UHurlCameraUserSettings::PresetSlot(EHurlingCameraView View) const
{
	switch (View)
	{
	case EHurlingCameraView::Broadcast: return &BroadcastCloseness;
	case EHurlingCameraView::EndToEnd:  return &EndToEndCloseness;
	case EHurlingCameraView::BeAPro:    return &ProCloseness;
	case EHurlingCameraView::ProAngled: return &ProAngledCloseness;
	default:                            return nullptr;
	}
}

int32 UHurlCameraUserSettings::GetPreset(EHurlingCameraView View) const
{
	const int32* Slot = PresetSlot(View);
	return Slot ? FMath::Clamp(*Slot, 0, PresetCount - 1) : PresetCount / 2;
}

void UHurlCameraUserSettings::SetPreset(EHurlingCameraView View, int32 Preset)
{
	if (int32* Slot = PresetSlot(View))
	{
		*Slot = FMath::Clamp(Preset, 0, PresetCount - 1);
	}
}

void UHurlCameraUserSettings::Sanitize()
{
	TeamPlayCamera = static_cast<int32>(GetCamera(false));
	BeAProCamera = static_cast<int32>(GetCamera(true));
	for (const EHurlingCameraView View : GetCycle(true))
	{
		SetPreset(View, *PresetSlot(View));
	}
}

void UHurlCameraUserSettings::ResetToDefaults()
{
	TeamPlayCamera = static_cast<int32>(GetDefaultCamera(false));
	BeAProCamera = static_cast<int32>(GetDefaultCamera(true));
	BroadcastCloseness = DefaultBroadcastCloseness;
	EndToEndCloseness = DefaultEndToEndCloseness;
	ProAngledCloseness = DefaultProAngledCloseness;
	ProCloseness = DefaultProCloseness;
}

FString UHurlCameraUserSettings::GetConfigSection()
{
	return StaticClass()->GetPathName();
}

FString UHurlCameraUserSettings::GetStorageFilename() const
{
	return StorageOverride.IsEmpty() ? GGameUserSettingsIni : StorageOverride;
}

bool UHurlCameraUserSettings::Save()
{
	Sanitize();
	if (StorageOverride.IsEmpty())
	{
		SaveConfig();
		return true;
	}
	// The isolated file holds the same section and keys GameUserSettings.ini does.
	FConfigFile File;
	if (FPaths::FileExists(StorageOverride))
	{
		File.Read(StorageOverride);
	}
	const FString Section = GetConfigSection();
	for (const FProperty* Property = GetClass()->PropertyLink; Property; Property = Property->PropertyLinkNext)
	{
		if (const FIntProperty* IntProperty = CastField<FIntProperty>(Property); IntProperty && Property->HasAnyPropertyFlags(CPF_Config))
		{
			File.SetInt64(*Section, *Property->GetName(), IntProperty->GetPropertyValue_InContainer(this));
		}
	}
	return File.Write(StorageOverride);
}

void UHurlCameraUserSettings::Load()
{
	ResetToDefaults();
	if (StorageOverride.IsEmpty())
	{
		LoadConfig();
	}
	else if (FPaths::FileExists(StorageOverride))
	{
		FConfigFile File;
		File.Read(StorageOverride);
		FLoadConfigParams Params;
		Params.OverrideFile_NoThreadSafety = &File;
		LoadConfig(Params);
	}
	Sanitize();
}

void UHurlCameraUserSettings::BeginSimDefaults()
{
	if (bSimDefaults)
	{
		return;
	}
	bSimDefaults = true;
	PreSimValues = {TeamPlayCamera, BeAProCamera, BroadcastCloseness, EndToEndCloseness, ProAngledCloseness, ProCloseness};
	PreSimStorageOverride = StorageOverride;
	StorageOverride = HurlCameraSettingsAutomationFile();
	ResetToDefaults();
	UE_LOG(LogHurlingGame, Display, TEXT("Camera settings: sim run uses the defaults (saves go to %s)"), *StorageOverride);
}

void UHurlCameraUserSettings::EndSimDefaults()
{
	if (!bSimDefaults)
	{
		return;
	}
	bSimDefaults = false;
	TeamPlayCamera = PreSimValues[0];
	BeAProCamera = PreSimValues[1];
	BroadcastCloseness = PreSimValues[2];
	EndToEndCloseness = PreSimValues[3];
	ProAngledCloseness = PreSimValues[4];
	ProCloseness = PreSimValues[5];
	StorageOverride = PreSimStorageOverride;
	PreSimValues.Reset();
	PreSimStorageOverride.Reset();
}

void UHurlCameraUserSettings::SetStorageOverride(const FString& IniFilename)
{
	UHurlCameraUserSettings& Settings = Get();
	if (!IniFilename.IsEmpty())
	{
		Settings.StorageOverride = IniFilename;
		Settings.Load();
	}
	else if (IsAutomationRun())
	{
		// Back to the automation run's own file and defaults: the player's GameUserSettings.ini stays untouched.
		Settings.StorageOverride = HurlCameraSettingsAutomationFile();
		Settings.ResetToDefaults();
	}
	else
	{
		Settings.StorageOverride.Reset();
		Settings.Load();
	}
	UE_LOG(LogHurlingGame, Display, TEXT("Camera settings use %s"), *Settings.GetStorageFilename());
}
