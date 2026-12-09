#include "HurlMovementTuning.h"

#include "HurlingGame.h"
#include "Misc/PackageName.h"

#if WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "UObject/SavePackage.h"
#endif

namespace
{
	constexpr const TCHAR* MovementTuningPkg = TEXT("/Game/Ashfield/Data/DA_HurlMovementTuning");
	constexpr const TCHAR* MovementTuningObj = TEXT("/Game/Ashfield/Data/DA_HurlMovementTuning.DA_HurlMovementTuning");

	void InitCurve(FRuntimeFloatCurve& Curve, std::initializer_list<TPair<float, float>> Keys)
	{
		FRichCurve* Rich = Curve.GetRichCurve();
		if (!Rich)
		{
			return;
		}
		Rich->Reset();
		for (const TPair<float, float>& K : Keys)
		{
			const FKeyHandle Handle = Rich->AddKey(K.Key, K.Value);
			Rich->SetKeyInterpMode(Handle, RCIM_Linear);
		}
	}

	float EvalCurveOrFallback(const FRuntimeFloatCurve& Curve, float X, float Fallback)
	{
		const FRichCurve* Rich = Curve.GetRichCurveConst();
		return (Rich && Rich->GetNumKeys() > 0) ? Rich->Eval(X) : Fallback;
	}
}

UHurlMovementTuning::UHurlMovementTuning()
{
	// Section 4.1: Keep verified acceleration formula as speed-keyed curve (2650 at <=120 -> 1950 at 770 cm/s).
	InitCurve(MaxAccelerationPlayerCurve, {
		{0.f, 2650.f},
		{120.f, 2650.f},
		{400.f, 2350.f},
		{560.f, 2175.f},
		{770.f, 1950.f}
	});

	// Section 4.1: Raise sprint GroundFriction from floaty 3.1 -> 4.5 for crisper high-speed cuts.
	InitCurve(GroundFrictionPlayerCurve, {
		{0.f, 7.0f},
		{120.f, 7.0f},
		{400.f, 5.9f},
		{560.f, 5.3f},
		{770.f, 4.5f}
	});
	InitCurve(GroundFrictionAICurve, {
		{0.f, 6.0f},
		{120.f, 6.0f},
		{560.f, 5.0f},
		{770.f, 4.5f}
	});

	// Section 4.1: Speed-dependent RotationRate.Yaw curve:
	// 720 deg/s (<150 cm/s) -> 420 deg/s (320 cm/s, down from ~614) -> 300 deg/s (560 cm/s) -> 220 deg/s (770 cm/s).
	InitCurve(RotationRateYawCurve, {
		{0.f, 720.f},
		{150.f, 720.f},
		{320.f, 420.f},
		{560.f, 300.f},
		{770.f, 220.f}
	});
}

const UHurlMovementTuning& UHurlMovementTuning::GetDefault()
{
	static TWeakObjectPtr<const UHurlMovementTuning> CachedAsset;
	if (const UHurlMovementTuning* Valid = CachedAsset.Get())
	{
		return *Valid;
	}
	if (FPackageName::DoesPackageExist(MovementTuningPkg))
	{
		if (const UHurlMovementTuning* Loaded = LoadObject<UHurlMovementTuning>(nullptr, MovementTuningObj, nullptr, LOAD_Quiet | LOAD_NoWarn))
		{
			CachedAsset = Loaded;
			return *Loaded;
		}
	}
	return *::GetDefault<UHurlMovementTuning>();
}

float UHurlMovementTuning::EvalMaxAcceleration(float SpeedCmS, bool bPlayerDriven) const
{
	return bPlayerDriven ? EvalCurveOrFallback(MaxAccelerationPlayerCurve, SpeedCmS, 2200.f) : MaxAccelerationAI;
}

float UHurlMovementTuning::EvalGroundFriction(float SpeedCmS, bool bPlayerDriven) const
{
	return bPlayerDriven
		? EvalCurveOrFallback(GroundFrictionPlayerCurve, SpeedCmS, 5.5f)
		: EvalCurveOrFallback(GroundFrictionAICurve, SpeedCmS, 5.0f);
}

float UHurlMovementTuning::EvalRotationRateYaw(float SpeedCmS, bool bPlayerDriven) const
{
	const float Base = EvalCurveOrFallback(RotationRateYawCurve, SpeedCmS, 420.f);
	return bPlayerDriven ? Base : (Base * RotationRateYawAIScale);
}

float UHurlMovementTuning::EvalCutCommitTime(float SpeedCmS) const
{
	const float Alpha = FMath::Clamp((SpeedCmS - CutMinSpeedCmS) / FMath::Max(SprintSpeed - CutMinSpeedCmS, 1.f), 0.f, 1.f);
	return FMath::Lerp(CutCommitTimeMin, CutCommitTimeMax, Alpha);
}

#if WITH_EDITOR
bool UHurlMovementTuning::SaveDefaultAsset()
{
	UPackage* Pkg = CreatePackage(MovementTuningPkg);
	if (!Pkg)
	{
		return false;
	}
	Pkg->FullyLoad();

	UHurlMovementTuning* Asset = FindObject<UHurlMovementTuning>(Pkg, TEXT("DA_HurlMovementTuning"));
	if (!Asset)
	{
		Asset = NewObject<UHurlMovementTuning>(Pkg, TEXT("DA_HurlMovementTuning"), RF_Public | RF_Standalone);
	}
	if (!Asset)
	{
		return false;
	}

	// Re-apply canonical defaults cleanly.
	const UHurlMovementTuning* CDO = ::GetDefault<UHurlMovementTuning>();
	Asset->RunSpeed = CDO->RunSpeed;
	Asset->SprintSpeed = CDO->SprintSpeed;
	Asset->SprintRampSeconds = CDO->SprintRampSeconds;
	Asset->SprintDecaySeconds = CDO->SprintDecaySeconds;
	Asset->MaxAccelerationPlayerCurve = CDO->MaxAccelerationPlayerCurve;
	Asset->GroundFrictionPlayerCurve = CDO->GroundFrictionPlayerCurve;
	Asset->GroundFrictionAICurve = CDO->GroundFrictionAICurve;
	Asset->RotationRateYawCurve = CDO->RotationRateYawCurve;
	Asset->CutAngleThresholdDeg = CDO->CutAngleThresholdDeg;
	Asset->CutMinSpeedCmS = CDO->CutMinSpeedCmS;
	Asset->CutCommitTimeMin = CDO->CutCommitTimeMin;
	Asset->CutCommitTimeMax = CDO->CutCommitTimeMax;
	Asset->CutBrakeScale = CDO->CutBrakeScale;
	Asset->CutExitBoost = CDO->CutExitBoost;
	Asset->CutExitBoostDuration = CDO->CutExitBoostDuration;
	Asset->StickFlickHistorySec = CDO->StickFlickHistorySec;
	Asset->MaxForwardAccelLeanDeg = CDO->MaxForwardAccelLeanDeg;
	Asset->MaxLateralTurnLeanDeg = CDO->MaxLateralTurnLeanDeg;

	Asset->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Asset);
	const FString Filename = FPackageName::LongPackageNameToFilename(MovementTuningPkg, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GWarn;
	const bool bSaved = UPackage::SavePackage(Pkg, Asset, *Filename, SaveArgs);
	UE_LOG(LogHurlingGame, Display, TEXT("UHurlMovementTuning::SaveDefaultAsset -> %s (saved=%d)"), *Filename, bSaved ? 1 : 0);
	return bSaved;
}
#endif
