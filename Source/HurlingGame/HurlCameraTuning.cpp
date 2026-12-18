#include "HurlCameraTuning.h"

#include "HurlingGame.h"
#include "Misc/PackageName.h"

#if WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Engine.h"
#include "UObject/SavePackage.h"
#endif

namespace
{
	constexpr const TCHAR* CameraTuningPkg = TEXT("/Game/Ashfield/Data/DA_HurlCameraTuning");
	constexpr const TCHAR* CameraTuningObj = TEXT("/Game/Ashfield/Data/DA_HurlCameraTuning.DA_HurlCameraTuning");
}

UHurlCameraTuning::UHurlCameraTuning()
{
	// PT P8a closeness presets: {name, distance, height, FOV, nominal pitch, pitch band}, closest first. The ratios of the
	// player's on-screen height at the centre spot (Very Close : Very Wide >= 2.5, each step >= 1.2) are measured by
	// HurlingGame.PT.Camera.Closeness.*.
	const auto Make = [](const TCHAR* Name, float Distance, float Height, float Fov, float Pitch, float MinPitch, float MaxPitch)
	{
		FHurlCameraClosenessPreset Preset;
		Preset.Name = Name;
		Preset.DistanceCm = Distance;
		Preset.HeightCm = Height;
		Preset.FovDeg = Fov;
		Preset.PitchDeg = Pitch;
		Preset.MinPitchDeg = MinPitch;
		Preset.MaxPitchDeg = MaxPitch;
		return Preset;
	};
	// Beyond the near touchline / elevation / lens: the gantry mostly zooms.
	BroadcastPresets = {
		Make(TEXT("Very Close"), 2600.f, 1200.f, 20.f, -9.f, -40.f, 6.f),
		Make(TEXT("Close"), 3000.f, 1280.f, 25.f, -9.f, -42.f, 7.f),
		Make(TEXT("Normal"), 3500.f, 1320.f, 30.f, -9.f, -45.f, 8.f),
		Make(TEXT("Wide"), 3900.f, 1800.f, 37.f, -12.f, -45.f, 6.f),
		Make(TEXT("Very Wide"), 4300.f, 2400.f, 45.f, -15.f, -48.f, 4.f),
	};
	// Setback / height / lens / the pitch the forward lead is aimed from: always attacking up the screen.
	EndToEndPresets = {
		Make(TEXT("Close"), 1400.f, 700.f, 50.f, -22.f, -40.f, 6.f),
		Make(TEXT("Standard"), 1800.f, 950.f, 51.f, -24.f, -44.f, 4.f),
		Make(TEXT("Wide"), 2300.f, 1400.f, 52.f, -25.5f, -46.f, 2.f),
		Make(TEXT("Very Wide"), 2900.f, 1900.f, 54.f, -27.f, -48.f, 0.f),
		// The All-22: about 28 m up and 38 m back, looking down the pitch at -34 deg (spec -32..-38).
		Make(TEXT("High"), 3800.f, 2800.f, 55.f, -34.f, -52.f, -4.f),
	};
	// Planar distance along the diagonal / height / lens.
	ProAngledPresets = {
		Make(TEXT("Very Close"), 1900.f, 900.f, 25.f, -23.f, -52.f, 18.f),
		Make(TEXT("Close"), 2000.f, 1040.f, 30.f, -25.f, -52.f, 18.f),
		Make(TEXT("Normal"), 2200.f, 1140.f, 37.f, -25.f, -52.f, 18.f),
		Make(TEXT("Wide"), 2800.f, 1450.f, 40.f, -25.5f, -52.f, 18.f),
		Make(TEXT("Very Wide"), 3500.f, 1800.f, 43.f, -26.f, -52.f, 18.f),
	};
	// Behind / above the pro / lens (Normal: BeAProDistanceCm, BeAProHeightCm).
	ProPresets = {
		Make(TEXT("Very Close"), 550.f, 380.f, 44.f, -20.f, -42.f, 20.f),
		Make(TEXT("Close"), 700.f, 440.f, 45.f, -20.f, -42.f, 20.f),
		Make(TEXT("Normal"), 850.f, 500.f, 46.f, -20.f, -42.f, 20.f),
		Make(TEXT("Wide"), 1050.f, 600.f, 48.f, -20.f, -42.f, 20.f),
		Make(TEXT("Very Wide"), 1350.f, 720.f, 50.f, -20.f, -42.f, 20.f),
	};
}

const TArray<FHurlCameraClosenessPreset>& UHurlCameraTuning::GetClosenessPresets(EHurlingCameraView View) const
{
	switch (View)
	{
	case EHurlingCameraView::Broadcast: return BroadcastPresets;
	case EHurlingCameraView::EndToEnd:  return EndToEndPresets;
	case EHurlingCameraView::BeAPro:    return ProPresets;
	case EHurlingCameraView::ProAngled:
	default:                            return ProAngledPresets;
	}
}

const FHurlCameraClosenessPreset& UHurlCameraTuning::GetClosenessPreset(EHurlingCameraView View, int32 Index) const
{
	const TArray<FHurlCameraClosenessPreset>& Presets = GetClosenessPresets(View);
	if (Presets.IsEmpty())
	{
		// A data asset saved with an emptied list falls back to the built-in presets.
		const UHurlCameraTuning* Defaults = ::GetDefault<UHurlCameraTuning>();
		static const FHurlCameraClosenessPreset None;
		return Defaults != this ? Defaults->GetClosenessPreset(View, Index) : None;
	}
	return Presets[FMath::Clamp(Index, 0, Presets.Num() - 1)];
}

const UHurlCameraTuning& UHurlCameraTuning::GetDefault()
{
	static TWeakObjectPtr<const UHurlCameraTuning> CachedAsset;
	if (const UHurlCameraTuning* Valid = CachedAsset.Get())
	{
		return *Valid;
	}
	if (IsInGameThread() && FPackageName::DoesPackageExist(CameraTuningPkg))
	{
		if (const UHurlCameraTuning* Loaded = LoadObject<UHurlCameraTuning>(
			nullptr, CameraTuningObj, nullptr, LOAD_Quiet | LOAD_NoWarn))
		{
			CachedAsset = Loaded;
			return *Loaded;
		}
	}
	return *::GetDefault<UHurlCameraTuning>();
}

#if WITH_EDITOR
bool UHurlCameraTuning::SaveDefaultAsset()
{
	UPackage* Pkg = CreatePackage(CameraTuningPkg);
	if (!Pkg)
	{
		return false;
	}
	Pkg->FullyLoad();
	UHurlCameraTuning* Asset = FindObject<UHurlCameraTuning>(Pkg, TEXT("DA_HurlCameraTuning"));
	if (!Asset)
	{
		Asset = NewObject<UHurlCameraTuning>(Pkg, TEXT("DA_HurlCameraTuning"), RF_Public | RF_Standalone);
	}
	if (!Asset)
	{
		return false;
	}
	const UHurlCameraTuning* CDO = ::GetDefault<UHurlCameraTuning>();
	UEngine::CopyPropertiesForUnrelatedObjects(const_cast<UHurlCameraTuning*>(CDO), Asset);
	Asset->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Asset);
	const FString Filename = FPackageName::LongPackageNameToFilename(CameraTuningPkg, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GWarn;
	const bool bSaved = UPackage::SavePackage(Pkg, Asset, *Filename, SaveArgs);
	UE_LOG(LogHurlingGame, Display, TEXT("UHurlCameraTuning::SaveDefaultAsset -> %s (saved=%d)"), *Filename, bSaved ? 1 : 0);
	return bSaved;
}
#endif
