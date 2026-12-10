#include "MatchCameraSettings.h"

#include "HurlingGame.h"
#include "Misc/PackageName.h"

#if WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "UObject/SavePackage.h"
#endif

namespace
{
	constexpr const TCHAR* CameraSettingsPkg = TEXT("/Game/Ashfield/Data/DA_MatchCameraSettings");
	constexpr const TCHAR* CameraSettingsObj = TEXT("/Game/Ashfield/Data/DA_MatchCameraSettings.DA_MatchCameraSettings");
}

UMatchCameraSettings::UMatchCameraSettings()
{
	// Exact focus weights & spring half-lives from Hurling camera and ball-tracking spec.

	// 1. Dead ball setup: w_b=0.3, w_l=0, w_c=0.5 (taker), w_g=0.2
	DeadBallSetup.BallWeightStart = DeadBallSetup.BallWeightEnd = 0.30f;
	DeadBallSetup.LandingWeightStart = DeadBallSetup.LandingWeightEnd = 0.00f;
	DeadBallSetup.CarrierWeightStart = DeadBallSetup.CarrierWeightEnd = 0.50f;
	DeadBallSetup.GoalWeightStart = DeadBallSetup.GoalWeightEnd = 0.20f;
	DeadBallSetup.TargetFovDeg = 46.f;
	DeadBallSetup.MinFovDeg = 36.f;
	DeadBallSetup.MaxFovDeg = 54.f;
	DeadBallSetup.PanTiltHalfLifeSec = 0.28f;
	DeadBallSetup.RailHalfLifeSec = 0.60f;
	DeadBallSetup.FovHalfLifeSec = 0.55f;
	DeadBallSetup.BlendInSeconds = 0.0f; // Hard cut allowed at stoppages

	// 2. Possession: w_b=0.2, w_l=0, w_c=0.7, w_g=0.1; tightens on carrier, widens near goal
	Possession.BallWeightStart = Possession.BallWeightEnd = 0.20f;
	Possession.LandingWeightStart = Possession.LandingWeightEnd = 0.00f;
	Possession.CarrierWeightStart = Possession.CarrierWeightEnd = 0.70f;
	Possession.GoalWeightStart = Possession.GoalWeightEnd = 0.10f;
	Possession.TargetFovDeg = 42.5f;
	Possession.MinFovDeg = 34.f;
	Possession.MaxFovDeg = 50.f;
	Possession.PanTiltHalfLifeSec = 0.30f;
	Possession.RailHalfLifeSec = 0.65f;
	Possession.FovHalfLifeSec = 0.60f;
	Possession.BlendInSeconds = 0.28f;

	// 3. In flight (pass / puck-out): w_b 0.35->0.10, w_l 0.40->0.70, w_c 0.15->0.0, w_g 0.10
	InFlight.BallWeightStart = 0.35f;    InFlight.BallWeightEnd = 0.10f;
	InFlight.LandingWeightStart = 0.40f; InFlight.LandingWeightEnd = 0.70f;
	InFlight.CarrierWeightStart = 0.15f; InFlight.CarrierWeightEnd = 0.00f;
	InFlight.GoalWeightStart = 0.10f;    InFlight.GoalWeightEnd = 0.10f;
	InFlight.TargetFovDeg = 45.f;
	InFlight.MinFovDeg = 36.f;
	InFlight.MaxFovDeg = 55.f;
	InFlight.PanTiltHalfLifeSec = 0.16f;
	InFlight.RailHalfLifeSec = 0.60f;
	InFlight.FovHalfLifeSec = 0.55f;
	InFlight.BlendInSeconds = 0.28f;

	// 4. Contested: w_b=0.5, w_l=0, w_c=0.4 (cluster centroid), w_g=0.1; slight zoom in
	Contested.BallWeightStart = Contested.BallWeightEnd = 0.50f;
	Contested.LandingWeightStart = Contested.LandingWeightEnd = 0.00f;
	Contested.CarrierWeightStart = Contested.CarrierWeightEnd = 0.40f;
	Contested.GoalWeightStart = Contested.GoalWeightEnd = 0.10f;
	Contested.TargetFovDeg = 37.f;
	Contested.MinFovDeg = 32.f;
	Contested.MaxFovDeg = 46.f;
	Contested.PanTiltHalfLifeSec = 0.24f;
	Contested.RailHalfLifeSec = 0.62f;
	Contested.FovHalfLifeSec = 0.55f;
	Contested.BlendInSeconds = 0.28f;

	// 5. Loose: w_b=0.6 (smoothed), w_l=0, w_c=0.3 (nearest players), w_g=0.1; medium stable
	Loose.BallWeightStart = Loose.BallWeightEnd = 0.60f;
	Loose.LandingWeightStart = Loose.LandingWeightEnd = 0.00f;
	Loose.CarrierWeightStart = Loose.CarrierWeightEnd = 0.30f;
	Loose.GoalWeightStart = Loose.GoalWeightEnd = 0.10f;
	Loose.TargetFovDeg = 43.f;
	Loose.MinFovDeg = 36.f;
	Loose.MaxFovDeg = 50.f;
	Loose.PanTiltHalfLifeSec = 0.28f;
	Loose.RailHalfLifeSec = 0.65f;
	Loose.FovHalfLifeSec = 0.65f;
	Loose.BlendInSeconds = 0.30f;

	// 6. Shot: w_b=0.4, w_l=0.2, w_c=0, w_g=0.4; fits ball + goal frame
	Shot.BallWeightStart = Shot.BallWeightEnd = 0.40f;
	Shot.LandingWeightStart = Shot.LandingWeightEnd = 0.20f;
	Shot.CarrierWeightStart = Shot.CarrierWeightEnd = 0.00f;
	Shot.GoalWeightStart = Shot.GoalWeightEnd = 0.40f;
	Shot.TargetFovDeg = 46.f;
	Shot.MinFovDeg = 36.f;
	Shot.MaxFovDeg = 55.f;
	Shot.PanTiltHalfLifeSec = 0.15f;
	Shot.RailHalfLifeSec = 0.55f;
	Shot.FovHalfLifeSec = 0.50f;
	Shot.BlendInSeconds = 0.25f;

	// 7. Outcome hold: w_b=0.2, w_l=0, w_c=0, w_g=0.8; holds then cuts to celebration or restart
	OutcomeHold.BallWeightStart = OutcomeHold.BallWeightEnd = 0.20f;
	OutcomeHold.LandingWeightStart = OutcomeHold.LandingWeightEnd = 0.00f;
	OutcomeHold.CarrierWeightStart = OutcomeHold.CarrierWeightEnd = 0.00f;
	OutcomeHold.GoalWeightStart = OutcomeHold.GoalWeightEnd = 0.80f;
	OutcomeHold.TargetFovDeg = 38.f;
	OutcomeHold.MinFovDeg = 32.f;
	OutcomeHold.MaxFovDeg = 46.f;
	OutcomeHold.PanTiltHalfLifeSec = 0.32f;
	OutcomeHold.RailHalfLifeSec = 0.70f;
	OutcomeHold.FovHalfLifeSec = 0.60f;
	OutcomeHold.BlendInSeconds = 0.25f;
}

const FMatchCameraModeConfig& UMatchCameraSettings::GetModeConfig(EMatchCameraMode Mode) const
{
	switch (Mode)
	{
	case EMatchCameraMode::DeadBallSetup: return DeadBallSetup;
	case EMatchCameraMode::Possession:    return Possession;
	case EMatchCameraMode::InFlight:      return InFlight;
	case EMatchCameraMode::Contested:     return Contested;
	case EMatchCameraMode::Loose:         return Loose;
	case EMatchCameraMode::Shot:          return Shot;
	case EMatchCameraMode::OutcomeHold:   return OutcomeHold;
	default:                              return Possession;
	}
}

const TCHAR* UMatchCameraSettings::GetModeName(EMatchCameraMode Mode)
{
	switch (Mode)
	{
	case EMatchCameraMode::DeadBallSetup: return TEXT("DeadBallSetup");
	case EMatchCameraMode::Possession:    return TEXT("Possession");
	case EMatchCameraMode::InFlight:      return TEXT("InFlight");
	case EMatchCameraMode::Contested:     return TEXT("Contested");
	case EMatchCameraMode::Loose:         return TEXT("Loose");
	case EMatchCameraMode::Shot:          return TEXT("Shot");
	case EMatchCameraMode::OutcomeHold:   return TEXT("OutcomeHold");
	default:                              return TEXT("Possession");
	}
}

const UMatchCameraSettings& UMatchCameraSettings::GetDefault()
{
	static TWeakObjectPtr<const UMatchCameraSettings> Cached;
	if (const UMatchCameraSettings* Valid = Cached.Get())
	{
		return *Valid;
	}
	if (IsInGameThread() && FPackageName::DoesPackageExist(CameraSettingsPkg))
	{
		if (const UMatchCameraSettings* Loaded = LoadObject<UMatchCameraSettings>(
			nullptr, CameraSettingsObj, nullptr, LOAD_Quiet | LOAD_NoWarn))
		{
			Cached = Loaded;
			return *Loaded;
		}
	}
	return *::GetDefault<UMatchCameraSettings>();
}

#if WITH_EDITOR
bool UMatchCameraSettings::SaveDefaultAsset()
{
	UPackage* Pkg = CreatePackage(CameraSettingsPkg);
	if (!Pkg)
	{
		return false;
	}
	Pkg->FullyLoad();
	UMatchCameraSettings* Asset = FindObject<UMatchCameraSettings>(Pkg, TEXT("DA_MatchCameraSettings"));
	if (!Asset)
	{
		Asset = NewObject<UMatchCameraSettings>(Pkg, TEXT("DA_MatchCameraSettings"), RF_Public | RF_Standalone);
	}
	if (!Asset)
	{
		return false;
	}
	const UMatchCameraSettings* CDO = ::GetDefault<UMatchCameraSettings>();
	UEngine::CopyPropertiesForUnrelatedObjects(const_cast<UMatchCameraSettings*>(CDO), Asset);
	Asset->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Asset);
	const FString Filename = FPackageName::LongPackageNameToFilename(CameraSettingsPkg, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GWarn;
	const bool bSaved = UPackage::SavePackage(Pkg, Asset, *Filename, SaveArgs);
	UE_LOG(LogHurlingGame, Display, TEXT("UMatchCameraSettings::SaveDefaultAsset -> %s (saved=%d)"), *Filename, bSaved ? 1 : 0);
	return bSaved;
}
#endif
