#include "HurlHandlingTuning.h"

#include "HurlingGame.h"
#include "Misc/PackageName.h"

#if WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Engine.h"
#include "UObject/SavePackage.h"
#endif

namespace
{
	constexpr const TCHAR* HandlingTuningPkg = TEXT("/Game/Ashfield/Data/DA_HurlHandlingTuning");
	constexpr const TCHAR* HandlingTuningObj = TEXT("/Game/Ashfield/Data/DA_HurlHandlingTuning.DA_HurlHandlingTuning");
}

const UHurlHandlingTuning& UHurlHandlingTuning::GetDefault()
{
	static TWeakObjectPtr<const UHurlHandlingTuning> CachedAsset;
	if (const UHurlHandlingTuning* Valid = CachedAsset.Get())
	{
		return *Valid;
	}
	if (IsInGameThread() && FPackageName::DoesPackageExist(HandlingTuningPkg))
	{
		if (const UHurlHandlingTuning* Loaded = LoadObject<UHurlHandlingTuning>(
			nullptr, HandlingTuningObj, nullptr, LOAD_Quiet | LOAD_NoWarn))
		{
			CachedAsset = Loaded;
			return *Loaded;
		}
	}
	return *::GetDefault<UHurlHandlingTuning>();
}

#if WITH_EDITOR
bool UHurlHandlingTuning::SaveDefaultAsset()
{
	UPackage* Pkg = CreatePackage(HandlingTuningPkg);
	if (!Pkg)
	{
		return false;
	}
	Pkg->FullyLoad();
	UHurlHandlingTuning* Asset = FindObject<UHurlHandlingTuning>(Pkg, TEXT("DA_HurlHandlingTuning"));
	if (!Asset)
	{
		Asset = NewObject<UHurlHandlingTuning>(Pkg, TEXT("DA_HurlHandlingTuning"), RF_Public | RF_Standalone);
	}
	if (!Asset)
	{
		return false;
	}
	const UHurlHandlingTuning* CDO = ::GetDefault<UHurlHandlingTuning>();
	UEngine::CopyPropertiesForUnrelatedObjects(const_cast<UHurlHandlingTuning*>(CDO), Asset);
	Asset->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Asset);
	const FString Filename = FPackageName::LongPackageNameToFilename(HandlingTuningPkg, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GWarn;
	const bool bSaved = UPackage::SavePackage(Pkg, Asset, *Filename, SaveArgs);
	UE_LOG(LogHurlingGame, Display, TEXT("UHurlHandlingTuning::SaveDefaultAsset -> %s (saved=%d)"), *Filename, bSaved ? 1 : 0);
	return bSaved;
}
#endif
