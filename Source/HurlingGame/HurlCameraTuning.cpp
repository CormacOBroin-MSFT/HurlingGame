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

UHurlCameraTuning::UHurlCameraTuning() = default;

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
