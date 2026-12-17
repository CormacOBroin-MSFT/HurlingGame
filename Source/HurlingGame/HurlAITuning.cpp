#include "HurlAITuning.h"

#include "HurlingGame.h"
#include "HurlingMatch.h"
#include "Misc/PackageName.h"

#if WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Engine.h"
#include "UObject/SavePackage.h"
#endif

namespace
{
	constexpr const TCHAR* AITuningPkg = TEXT("/Game/Ashfield/Data/DA_HurlAITuning");
	constexpr const TCHAR* AITuningObj = TEXT("/Game/Ashfield/Data/DA_HurlAITuning.DA_HurlAITuning");
}

UHurlAITuning::UHurlAITuning()
{
	// Amateur: slower control & decisions, narrower vision & slower scans, wider error & mishits.
	AmateurPreset.PresetName = TEXT("Amateur");
	AmateurPreset.CleanCatchControlSec = 0.45f;
	AmateurPreset.GroundLiftControlSec = 0.80f;
	AmateurPreset.PressureControlPenaltySec = 0.30f;
	AmateurPreset.BaseDecisionTimeSec = 0.58f;
	AmateurPreset.ThinkRetryIntervalSec = 0.36f;
	AmateurPreset.FirstTimeStrikeSkill = 0.06f;
	AmateurPreset.VisionConeDeg = 122.f;
	AmateurPreset.ScanIntervalMinSec = 1.65f;
	AmateurPreset.ScanIntervalMaxSec = 2.20f;
	AmateurPreset.SkillFactor = 0.18f;
	AmateurPreset.DirectionSigmaScale = 1.16f;
	AmateurPreset.PowerSigmaScale = 1.16f;
	AmateurPreset.MishitChanceScale = 1.18f;
	AmateurPreset.PointRangeCm = 3600.f;
	AmateurPreset.PressRangeCm = 430.f;
	AmateurPreset.ChasePace = 0.92f;
	AmateurPreset.TackleCooldownSec = 2.00f;
	AmateurPreset.TackleTelegraphSec = 0.78f;
	AmateurPreset.SprintAggression = 0.55f;

	// Club (Default): human 140 deg vision cone, 1.25-1.75 s scan cadence, realistic 65-80% completion target.
	ClubPreset.PresetName = TEXT("Club");
	ClubPreset.CleanCatchControlSec = 0.43f;
	ClubPreset.GroundLiftControlSec = 0.69f;
	ClubPreset.PressureControlPenaltySec = 0.25f;
	ClubPreset.BaseDecisionTimeSec = 0.52f;
	ClubPreset.ThinkRetryIntervalSec = 0.28f;
	ClubPreset.FirstTimeStrikeSkill = 0.12f;
	ClubPreset.VisionConeDeg = 140.f;
	ClubPreset.ScanIntervalMinSec = 1.25f;
	ClubPreset.ScanIntervalMaxSec = 1.75f;
	ClubPreset.SkillFactor = 0.48f;
	ClubPreset.DirectionSigmaScale = 1.00f;
	ClubPreset.PowerSigmaScale = 1.00f;
	ClubPreset.MishitChanceScale = 1.00f;
	ClubPreset.PointRangeCm = 4500.f;
	ClubPreset.PressRangeCm = 520.f;
	ClubPreset.ChasePace = 0.98f;
	ClubPreset.TackleCooldownSec = 1.65f;
	ClubPreset.TackleTelegraphSec = 0.55f;
	ClubPreset.SprintAggression = 0.80f;

	// Inter-county: sharper touch & scanning, tighter error sigma, stronger sprinting & range.
	InterCountyPreset.PresetName = TEXT("Inter-county");
	InterCountyPreset.CleanCatchControlSec = 0.32f;
	InterCountyPreset.GroundLiftControlSec = 0.55f;
	InterCountyPreset.PressureControlPenaltySec = 0.19f;
	InterCountyPreset.BaseDecisionTimeSec = 0.36f;
	InterCountyPreset.ThinkRetryIntervalSec = 0.22f;
	InterCountyPreset.FirstTimeStrikeSkill = 0.18f;
	InterCountyPreset.VisionConeDeg = 152.f;
	InterCountyPreset.ScanIntervalMinSec = 1.00f;
	InterCountyPreset.ScanIntervalMaxSec = 1.45f;
	InterCountyPreset.SkillFactor = 0.76f;
	InterCountyPreset.DirectionSigmaScale = 0.96f;
	InterCountyPreset.PowerSigmaScale = 0.96f;
	InterCountyPreset.MishitChanceScale = 0.94f;
	InterCountyPreset.PointRangeCm = 5200.f;
	InterCountyPreset.PressRangeCm = 620.f;
	InterCountyPreset.ChasePace = 1.02f;
	InterCountyPreset.TackleCooldownSec = 1.40f;
	InterCountyPreset.TackleTelegraphSec = 0.45f;
	InterCountyPreset.SprintAggression = 0.92f;

	// All-Star: elite touch (0.25 s clean catch), rapid scans, ~1.5 deg elite short pass sigma, max 24% first-time skill.
	AllStarPreset.PresetName = TEXT("All-Star");
	AllStarPreset.CleanCatchControlSec = 0.25f;
	AllStarPreset.GroundLiftControlSec = 0.45f;
	AllStarPreset.PressureControlPenaltySec = 0.15f;
	AllStarPreset.BaseDecisionTimeSec = 0.25f;
	AllStarPreset.ThinkRetryIntervalSec = 0.18f;
	AllStarPreset.FirstTimeStrikeSkill = 0.24f;
	AllStarPreset.VisionConeDeg = 162.f;
	AllStarPreset.ScanIntervalMinSec = 0.85f;
	AllStarPreset.ScanIntervalMaxSec = 1.20f;
	AllStarPreset.SkillFactor = 0.96f;
	AllStarPreset.DirectionSigmaScale = 0.94f;
	AllStarPreset.PowerSigmaScale = 0.94f;
	AllStarPreset.MishitChanceScale = 0.90f;
	AllStarPreset.PointRangeCm = 5800.f;
	AllStarPreset.PressRangeCm = 700.f;
	AllStarPreset.ChasePace = 1.06f;
	AllStarPreset.TackleCooldownSec = 1.15f;
	AllStarPreset.TackleTelegraphSec = 0.38f;
	AllStarPreset.SprintAggression = 1.00f;
}

const UHurlAITuning& UHurlAITuning::GetDefault()
{
	static TWeakObjectPtr<const UHurlAITuning> CachedAsset;
	if (const UHurlAITuning* Valid = CachedAsset.Get())
	{
		return *Valid;
	}
	if (IsInGameThread() && FPackageName::DoesPackageExist(AITuningPkg))
	{
		if (const UHurlAITuning* Loaded = LoadObject<UHurlAITuning>(
			nullptr, AITuningObj, nullptr, LOAD_Quiet | LOAD_NoWarn))
		{
			CachedAsset = Loaded;
			return *Loaded;
		}
	}
	return *::GetDefault<UHurlAITuning>();
}

#if WITH_EDITOR
bool UHurlAITuning::SaveDefaultAsset()
{
	UPackage* Pkg = CreatePackage(AITuningPkg);
	if (!Pkg)
	{
		return false;
	}
	Pkg->FullyLoad();
	UHurlAITuning* Asset = FindObject<UHurlAITuning>(Pkg, TEXT("DA_HurlAITuning"));
	if (!Asset)
	{
		Asset = NewObject<UHurlAITuning>(Pkg, TEXT("DA_HurlAITuning"), RF_Public | RF_Standalone);
	}
	if (!Asset)
	{
		return false;
	}
	const UHurlAITuning* CDO = ::GetDefault<UHurlAITuning>();
	UEngine::CopyPropertiesForUnrelatedObjects(const_cast<UHurlAITuning*>(CDO), Asset);
	Asset->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Asset);
	const FString Filename = FPackageName::LongPackageNameToFilename(AITuningPkg, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GWarn;
	const bool bSaved = UPackage::SavePackage(Pkg, Asset, *Filename, SaveArgs);
	UE_LOG(LogHurlingGame, Display, TEXT("UHurlAITuning::SaveDefaultAsset -> %s (saved=%d)"), *Filename, bSaved ? 1 : 0);
	return bSaved;
}
#endif

const FHurlAIDifficultyPreset& UHurlAITuning::GetPreset(HurlingMatch::EDifficulty Difficulty) const
{
	switch (Difficulty)
	{
	case HurlingMatch::EDifficulty::Amateur:     return AmateurPreset;
	case HurlingMatch::EDifficulty::InterCounty: return InterCountyPreset;
	case HurlingMatch::EDifficulty::AllStar:     return AllStarPreset;
	case HurlingMatch::EDifficulty::Club:
	default:                                     return ClubPreset;
	}
}

float UHurlAITuning::ComputePlayerAwareness(int32 ShirtNumber, int32 ArchetypeIndex) const
{
	float Base = AwarenessWidePlayer;
	if (ShirtNumber == 1)
	{
		Base = AwarenessKeeper;
	}
	else if (ShirtNumber == 3 || ShirtNumber == 6 || ShirtNumber == 8 || ShirtNumber == 9 || ShirtNumber == 11 || ShirtNumber == 14)
	{
		Base = AwarenessSpinePlayer;
	}
	const float ArchNorm = FMath::Clamp(static_cast<float>(ArchetypeIndex % 6) / 5.f, 0.f, 1.f);
	const float ArchOffset = (0.5f - ArchNorm) * 2.f * AwarenessArchetypeSpan;
	return FMath::Clamp(Base + ArchOffset, 0.f, 1.f);
}

float UHurlAITuning::ComputeControlTimeSec(const FHurlAIDifficultyPreset& Preset, EHurlReceptionKind Kind, bool bUnderPressure) const
{
	if (Kind == EHurlReceptionKind::SetPiece || Kind == EHurlReceptionKind::None)
	{
		return 0.f;
	}
	const float Base = (Kind == EHurlReceptionKind::GroundLift)
		? Preset.GroundLiftControlSec
		: Preset.CleanCatchControlSec;
	return Base + (bUnderPressure ? Preset.PressureControlPenaltySec : 0.f);
}

float UHurlAITuning::ComputeDecisionTimeSec(const FHurlAIDifficultyPreset& Preset, float Awareness01) const
{
	const float ClampedAwareness = FMath::Clamp(Awareness01, 0.f, 1.f);
	const float Scale = FMath::Lerp(AwarenessDecisionSlowScale, AwarenessDecisionFastScale, ClampedAwareness);
	return FMath::Clamp(Preset.BaseDecisionTimeSec * Scale, DecisionTimeMinSec, DecisionTimeMaxSec);
}

float UHurlAITuning::ComputeFirstTimeStrikeProbability(const FHurlAIDifficultyPreset& Preset, float Awareness01,
	bool bArrivedInAir, float BallArrivalHeightCm, float FacingTargetAngleDeg) const
{
	if (!bArrivedInAir
		|| BallArrivalHeightCm < FirstTimeStrikeMinHeightCm
		|| BallArrivalHeightCm > FirstTimeStrikeMaxHeightCm
		|| FacingTargetAngleDeg > FirstTimeStrikeMaxFacingAngleDeg)
	{
		return 0.f;
	}
	const float ClampedAwareness = FMath::Clamp(Awareness01, 0.f, 1.f);
	const float Scale = FMath::Lerp(FirstTimeAwarenessMinScale, FirstTimeAwarenessMaxScale, ClampedAwareness);
	return FMath::Clamp(Preset.FirstTimeStrikeSkill * Scale, 0.f, MaxFirstTimeStrikeProbability);
}

bool UHurlAITuning::IsInsideVisionCone(const FVector& Forward2D, const FVector& ToTarget2D, float VisionConeDeg) const
{
	const FVector Fwd = Forward2D.GetSafeNormal2D();
	const FVector Dir = ToTarget2D.GetSafeNormal2D();
	if (Fwd.IsNearlyZero() || Dir.IsNearlyZero())
	{
		return false;
	}
	const double CosHalfCone = FMath::Cos(FMath::DegreesToRadians(FMath::Clamp(VisionConeDeg, 10.f, 360.f) * 0.5f));
	return FVector::DotProduct(Fwd, Dir) >= CosHalfCone;
}

float UHurlAITuning::ComputeInterceptionLaneRisk(const FVector& Origin, const FVector& Destination,
	float FlightTimeSec, TConstArrayView<FVector> OpponentPositions) const
{
	const FVector Segment = FVector(Destination.X - Origin.X, Destination.Y - Origin.Y, 0.0);
	const double SegLenSq = Segment.SizeSquared2D();
	if (SegLenSq <= 1.0)
	{
		return 0.f;
	}
	const double EffectiveCorridor = static_cast<double>(InterceptionCorridorBaseCm)
		+ static_cast<double>(InterceptionCorridorPerFlightSecCm) * FMath::Max(0.0, static_cast<double>(FlightTimeSec));
	float TotalRisk = 0.f;
	for (const FVector& Opp : OpponentPositions)
	{
		const FVector Rel(Opp.X - Origin.X, Opp.Y - Origin.Y, 0.0);
		const double T = FVector::DotProduct(Rel, Segment) / SegLenSq;
		if (T < 0.08 || T > 0.96)
		{
			continue;
		}
		const FVector Closest = Origin + Segment * T;
		const double PerpDist = FVector::Dist2D(Opp, Closest);
		if (PerpDist >= EffectiveCorridor)
		{
			continue;
		}
		const double Norm = 1.0 - (PerpDist / FMath::Max(EffectiveCorridor, 1.0));
		double OppRisk = Norm * Norm;
		if (PerpDist < static_cast<double>(InterceptionDirectBlockCm))
		{
			OppRisk += 0.85 * (1.0 - PerpDist / FMath::Max(static_cast<double>(InterceptionDirectBlockCm), 1.0));
		}
		TotalRisk += static_cast<float>(OppRisk);
	}
	return TotalRisk;
}

FHurlAIPassEvalResult UHurlAITuning::EvaluatePassCandidate(const FHurlAIPassEvalInput& In, const FHurlAIDifficultyPreset& Preset) const
{
	FHurlAIPassEvalResult Out;
	const FVector Delta = In.TargetPos - In.PasserPos;
	const double DistCm = Delta.Size2D();
	const double MinDist = In.bIsPuckOut ? static_cast<double>(PuckOutMinPassDistanceCm) : static_cast<double>(MinPassDistanceCm);
	if (DistCm < MinDist || DistCm > static_cast<double>(MaxPassDistanceCm))
	{
		Out.bRejectedRange = true;
		return Out;
	}

	const FVector Dir = Delta.GetSafeNormal2D();
	const bool bInCone = IsInsideVisionCone(In.PasserForward, Dir, Preset.VisionConeDeg);
	if (!In.bIsSetPiece && !bInCone && !In.bRecentlyScanned)
	{
		Out.bRejectedVision = true;
		return Out;
	}

	// Cross-field switch hard gate (2.2): lateral > 35 m allowed only if TimeOnBall >= 1.0 s AND no opponent within 6 m.
	const double LateralCm = FMath::Abs(Delta.Y);
	const bool bIsSwitch = LateralCm > static_cast<double>(CrossFieldSwitchLateralCm);
	if (bIsSwitch && !In.bIsSetPiece)
	{
		if (In.TimeOnBallSec < CrossFieldSwitchMinTimeOnBallSec
			|| In.NearestOpponentToPasserCm < CrossFieldSwitchMinOpponentDistCm)
		{
			Out.bRejectedSwitchGate = true;
			return Out;
		}
	}

	Out.bEligible = true;

	// Base positive utility: prefer short/medium passes, forward gain, and receiver space.
	double Score = 0.0;
	if (DistCm >= static_cast<double>(IdealPassDistMinCm) && DistCm <= static_cast<double>(IdealPassDistMaxCm))
	{
		Score += static_cast<double>(ShortMediumBonus);
	}
	else if (DistCm < static_cast<double>(IdealPassDistMinCm))
	{
		const double Alpha = FMath::Clamp((DistCm - MinDist) / FMath::Max(static_cast<double>(IdealPassDistMinCm) - MinDist, 1.0), 0.0, 1.0);
		Score += static_cast<double>(ShortMediumBonus) * (0.55 + 0.45 * Alpha);
	}
	else
	{
		const double Falloff = FMath::Clamp(1.0 - (DistCm - static_cast<double>(IdealPassDistMaxCm))
			/ FMath::Max(static_cast<double>(LongPassPenaltyStartCm) - static_cast<double>(IdealPassDistMaxCm), 1.0), 0.0, 1.0);
		Score += static_cast<double>(ShortMediumBonus) * Falloff;
	}

	const double ForwardGainCm = Delta.X * In.AttackEnd;
	Score += FMath::Clamp(ForwardGainCm / 2500.0, -0.65, 1.35) * static_cast<double>(ForwardProgressWeight);

	const double SpaceFrac = FMath::Clamp(static_cast<double>(In.NearestOpponentToTargetCm) / FMath::Max(static_cast<double>(ReceiverSpaceCapCm), 1.0), 0.0, 1.0);
	Score += SpaceFrac * static_cast<double>(ReceiverSpaceWeight);

	if (!In.PreferredDir.IsNearlyZero())
	{
		const double Align = FVector::DotProduct(In.PreferredDir.GetSafeNormal2D(), Dir);
		Score += Align * static_cast<double>(PreferredDirWeight);
	}

	// Distance penalty: mild linear base + steep linear/quadratic ramp above 40 m.
	double DistPen = DistCm / FMath::Max(static_cast<double>(BaseDistanceCostDivisorCm), 1.0);
	if (DistCm > static_cast<double>(LongPassPenaltyStartCm))
	{
		const double ExcessM = (DistCm - static_cast<double>(LongPassPenaltyStartCm)) / 100.0;
		DistPen += static_cast<double>(LongPassSteepLinearPerM) * ExcessM
			+ static_cast<double>(LongPassSteepQuadPerM2) * ExcessM * ExcessM;
	}
	Out.DistancePenalty = DistPen;

	// Cross-field switch score penalty (even when allowed).
	Out.SwitchPenalty = bIsSwitch ? static_cast<double>(CrossFieldSwitchScorePenalty) : 0.0;

	// Pressure penalty: closed-down passer struggles to see/execute far passes.
	const double PressureFrac = 1.0 - FMath::Clamp(
		(static_cast<double>(In.NearestOpponentToPasserCm) - static_cast<double>(PassScorePressureInnerCm))
		/ FMath::Max(static_cast<double>(PassScorePressureOuterCm - PassScorePressureInnerCm), 1.0), 0.0, 1.0);
	const double FarFactor = FMath::Clamp(
		(DistCm - static_cast<double>(PressureShortSafeDistCm))
		/ FMath::Max(static_cast<double>(PressureFarDistSpanCm), 1.0), 0.0, 2.0);
	Out.PressurePenalty = PressureFrac * FarFactor * static_cast<double>(PressureFarPassPenaltyWeight);

	// Interception-lane risk cost.
	Out.InterceptionPenalty = static_cast<double>(FMath::Max(0.f, In.InterceptionRisk)) * static_cast<double>(InterceptionRiskWeight);

	Out.TotalScore = Score - Out.DistancePenalty - Out.SwitchPenalty - Out.PressurePenalty - Out.InterceptionPenalty;
	return Out;
}

float UHurlAITuning::ComputeErrorSeverity01(const FHurlPassErrorContext& Ctx, const FHurlAIDifficultyPreset& Preset) const
{
	const float Dist01 = FMath::Clamp((Ctx.DistanceCm - ErrorShortDistCm) / FMath::Max(ErrorLongDistCm - ErrorShortDistCm, 1.f), 0.f, 1.f);
	const float Pressure01 = 1.f - FMath::Clamp((Ctx.NearestOpponentCm - ErrorPressureInnerCm)
		/ FMath::Max(ErrorPressureOuterCm - ErrorPressureInnerCm, 1.f), 0.f, 1.f);
	const float Speed01 = FMath::Clamp((Ctx.PasserSpeedCmS - ErrorSlowSpeedCmS)
		/ FMath::Max(ErrorFastSpeedCmS - ErrorSlowSpeedCmS, 1.f), 0.f, 1.f);
	const float Weak01 = Ctx.bWeakSide ? 1.f : 0.f;
	const float SkillDeficit01 = 1.f - FMath::Clamp(Preset.SkillFactor, 0.f, 1.f);

	const float WeightSum = FMath::Max(ErrorWeightDistance + ErrorWeightPressure + ErrorWeightSpeed + ErrorWeightWeakSide + ErrorWeightSkill, 0.001f);
	const float Weighted = (Dist01 * ErrorWeightDistance
		+ Pressure01 * ErrorWeightPressure
		+ Speed01 * ErrorWeightSpeed
		+ Weak01 * ErrorWeightWeakSide
		+ SkillDeficit01 * ErrorWeightSkill) / WeightSum;
	return FMath::Clamp(Weighted, 0.f, 1.f);
}

float UHurlAITuning::SampleStandardNormal(FRandomStream& Rng)
{
	// Deterministic Box-Muller transform; clamp U1 away from 0 so Loge is always finite.
	const float U1 = FMath::Clamp(Rng.GetFraction(), 1.e-6f, 1.f);
	const float U2 = Rng.GetFraction();
	return FMath::Sqrt(-2.f * FMath::Loge(U1)) * FMath::Cos(2.f * UE_PI * U2);
}

FHurlPassErrorSample UHurlAITuning::ComputePassErrorSigmas(const FHurlPassErrorContext& Ctx,
	const FHurlAIDifficultyPreset& Preset) const
{
	FHurlPassErrorSample Sample;
	const float Severity = ComputeErrorSeverity01(Ctx, Preset);
	const float HandScale = Ctx.bHandPass ? HandPassErrorScale : 1.f;

	float DirSigma = FMath::Lerp(DirectionErrorSigmaMinDeg, DirectionErrorSigmaMaxDeg, Severity) * Preset.DirectionSigmaScale * HandScale;
	float PowSigma = FMath::Lerp(PowerErrorSigmaMinFrac, PowerErrorSigmaMaxFrac, Severity) * Preset.PowerSigmaScale * HandScale;

	const float Pressure01 = 1.f - FMath::Clamp((Ctx.NearestOpponentCm - ErrorPressureInnerCm)
		/ FMath::Max(ErrorPressureOuterCm - ErrorPressureInnerCm, 1.f), 0.f, 1.f);
	const float SkillDeficit01 = 1.f - FMath::Clamp(Preset.SkillFactor, 0.f, 1.f);
	const float MishitFactor = FMath::Clamp(0.55f * Pressure01 + 0.35f * SkillDeficit01 + (Ctx.bWeakSide ? 0.15f : 0.f), 0.f, 1.f);
	float MishitProb = FMath::Lerp(MishitChanceMin, MishitChanceMax, MishitFactor) * Preset.MishitChanceScale;

	if (Ctx.bIsHuman)
	{
		DirSigma = FMath::Min(DirSigma * HumanAssistErrorScale, HumanAssistMaxDirSigmaDeg);
		PowSigma = FMath::Min(PowSigma * HumanAssistErrorScale, HumanAssistMaxPowerSigmaFrac);
		const bool bCleanShort = Pressure01 < 0.05f && !Ctx.bWeakSide && Ctx.DistanceCm <= HumanCleanShortSafeDistCm;
		MishitProb = bCleanShort ? 0.f : MishitProb * HumanAssistMishitScale;
	}
	DirSigma *= FMath::Max(Ctx.SigmaScale, 0.f);
	PowSigma *= FMath::Max(Ctx.SigmaScale, 0.f);
	if (!Ctx.bAllowMishit)
	{
		MishitProb = 0.f;
	}

	Sample.DirectionSigmaDeg = FMath::Max(0.f, DirSigma);
	Sample.PowerSigmaFrac = FMath::Max(0.f, PowSigma);
	Sample.MishitChance = FMath::Clamp(MishitProb, 0.f, 0.25f);
	return Sample;
}

FHurlPassErrorSample UHurlAITuning::SamplePassError(const FHurlPassErrorContext& Ctx,
	const FHurlAIDifficultyPreset& Preset, FRandomStream& Rng) const
{
	FHurlPassErrorSample Sample = ComputePassErrorSigmas(Ctx, Preset);
	const float ZDir = FMath::Clamp(SampleStandardNormal(Rng), -NormalClampSigmas, NormalClampSigmas);
	const float ZPow = FMath::Clamp(SampleStandardNormal(Rng), -NormalClampSigmas, NormalClampSigmas);
	Sample.DirectionErrorDeg = ZDir * Sample.DirectionSigmaDeg;
	Sample.PowerMultiplier = FMath::Clamp(1.f + ZPow * Sample.PowerSigmaFrac, NormalPowerMinMult, NormalPowerMaxMult);

	if (Sample.MishitChance > 0.f && Rng.GetFraction() < Sample.MishitChance)
	{
		Sample.bMishit = true;
		const float SkewSign = Rng.GetFraction() < 0.5f ? -1.f : 1.f;
		if (Rng.GetFraction() < 0.5f)
		{
			// Scuffed / under-hit pass (~40% power) with modest skew.
			Sample.PowerMultiplier = Rng.FRandRange(MishitUnderhitPowerMin, MishitUnderhitPowerMax);
			Sample.DirectionErrorDeg += SkewSign * Rng.FRandRange(0.5f * MishitUnderhitSkewDeg, MishitUnderhitSkewDeg);
		}
		else
		{
			// Skewed / sliced pass off-line.
			Sample.DirectionErrorDeg += SkewSign * Rng.FRandRange(MishitSkewMinDeg, MishitSkewMaxDeg);
			Sample.PowerMultiplier = Rng.FRandRange(MishitSkewPowerMin, MishitSkewPowerMax);
		}
	}

	return Sample;
}

void UHurlAITuning::StepStamina(FHurlStaminaState& State, bool bSprinting, float SprintRamp01,
	float CurrentSpeedCmS, float DeltaSeconds) const
{
	const float Dt = FMath::Max(0.f, DeltaSeconds);
	if (Dt <= 0.f)
	{
		return;
	}
	if (bSprinting && SprintRamp01 > 0.05f && !State.bExhausted)
	{
		const float DrainScale = FMath::Clamp(SprintRamp01, 0.25f, 1.f);
		State.Value = FMath::Max(0.f, State.Value - StaminaDrainPerSec * DrainScale * Dt);
		if (State.Value <= 0.f)
		{
			State.Value = 0.f;
			State.bExhausted = true;
		}
	}
	else
	{
		const float RecoverRate = CurrentSpeedCmS < StaminaIdleSpeedThresholdCmS
			? StaminaRecoverIdlePerSec
			: StaminaRecoverJogPerSec;
		State.Value = FMath::Min(1.f, State.Value + RecoverRate * Dt);
		if (State.bExhausted && State.Value >= StaminaSprintResumeThreshold)
		{
			State.bExhausted = false;
		}
	}
}
