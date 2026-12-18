#include "HurlStrikeTuning.h"

#include <cmath>

#include "HurlAITuning.h"
#include "HurlingGame.h"
#include "Misc/PackageName.h"
#include "SliotarPredictor.h"

#if WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Engine.h"
#include "UObject/SavePackage.h"
#endif

namespace
{
	constexpr const TCHAR* StrikeTuningPkg = TEXT("/Game/Ashfield/Data/DA_HurlStrikeTuning");
	constexpr const TCHAR* StrikeTuningObj = TEXT("/Game/Ashfield/Data/DA_HurlStrikeTuning.DA_HurlStrikeTuning");
	/** Bisection steps when solving the AI's point power (resolution 1/4096 of the meter). */
	constexpr int32 PowerSolveSteps = 12;
	/** Drag corrections applied to a goal attempt's vacuum lift solve (each pass halves the remaining height error or better). */
	constexpr int32 GoalLiftRefinePasses = 2;
	/** Long strikes stay in the air well past the camera predictor's default horizon. */
	constexpr double StrikePredictHorizonSec = 6.0;

	double Ramp01(double Value, double From, double To)
	{
		return FMath::Clamp((Value - From) / FMath::Max(To - From, UE_SMALL_NUMBER), 0.0, 1.0);
	}

	FSliotarPredictorParams StrikePredictorParams(double Attack, double GravityZ, const FVector& Wind)
	{
		FSliotarPredictorParams Params;
		Params.HorizonSeconds = StrikePredictHorizonSec;
		Params.GravityZ = GravityZ;
		Params.PreferredAttackEnd = Attack;
		Params.WindAcceleration = Wind;
		return Params;
	}
}

const UHurlStrikeTuning& UHurlStrikeTuning::GetDefault()
{
	static TWeakObjectPtr<const UHurlStrikeTuning> CachedAsset;
	if (const UHurlStrikeTuning* Valid = CachedAsset.Get())
	{
		return *Valid;
	}
	if (IsInGameThread() && FPackageName::DoesPackageExist(StrikeTuningPkg))
	{
		if (const UHurlStrikeTuning* Loaded = LoadObject<UHurlStrikeTuning>(
			nullptr, StrikeTuningObj, nullptr, LOAD_Quiet | LOAD_NoWarn))
		{
			CachedAsset = Loaded;
			return *Loaded;
		}
	}
	return *::GetDefault<UHurlStrikeTuning>();
}

#if WITH_EDITOR
bool UHurlStrikeTuning::SaveDefaultAsset()
{
	UPackage* Pkg = CreatePackage(StrikeTuningPkg);
	if (!Pkg)
	{
		return false;
	}
	Pkg->FullyLoad();
	UHurlStrikeTuning* Asset = FindObject<UHurlStrikeTuning>(Pkg, TEXT("DA_HurlStrikeTuning"));
	if (!Asset)
	{
		Asset = NewObject<UHurlStrikeTuning>(Pkg, TEXT("DA_HurlStrikeTuning"), RF_Public | RF_Standalone);
	}
	if (!Asset)
	{
		return false;
	}
	const UHurlStrikeTuning* CDO = ::GetDefault<UHurlStrikeTuning>();
	UEngine::CopyPropertiesForUnrelatedObjects(const_cast<UHurlStrikeTuning*>(CDO), Asset);
	Asset->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Asset);
	const FString Filename = FPackageName::LongPackageNameToFilename(StrikeTuningPkg, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GWarn;
	const bool bSaved = UPackage::SavePackage(Pkg, Asset, *Filename, SaveArgs);
	UE_LOG(LogHurlingGame, Display, TEXT("UHurlStrikeTuning::SaveDefaultAsset -> %s (saved=%d)"), *Filename, bSaved ? 1 : 0);
	return bSaved;
}
#endif

float UHurlStrikeTuning::ChargeFromHeldSeconds(double HeldSec) const
{
	const double Fill = FMath::Clamp(HeldSec / FMath::Max(static_cast<double>(ChargeTimeToFullSec), UE_SMALL_NUMBER), 0.0, 1.0);
	return static_cast<float>(1.0 - FMath::Pow(1.0 - Fill, static_cast<double>(FMath::Max(ChargeCurveExponent, 1.f))));
}

float UHurlStrikeTuning::ComputeOverchargeSigmaScale(float Charge) const
{
	return 1.f + OverchargeSigmaGainAtFull * static_cast<float>(Ramp01(Charge, OverchargeStart, 1.0));
}

FHurlStrikeLaunch UHurlStrikeTuning::ComputeLaunch(const FHurlStrikeLaunchInput& In) const
{
	using namespace HurlingPractice;
	FHurlStrikeLaunch Out;
	double MinSpeed = PlantedMinSpeedCmS;
	double MaxSpeed = PlantedMaxSpeedCmS;
	if (In.Stance == EStrikeStance::Running)
	{
		MinSpeed = RunningMinSpeedCmS;
		MaxSpeed = RunningMaxSpeedCmS;
	}
	else if (In.Stance == EStrikeStance::SoloRun)
	{
		MinSpeed = SoloRunMinSpeedCmS;
		MaxSpeed = SoloRunMaxSpeedCmS;
	}
	double Speed = FMath::Lerp(MinSpeed, MaxSpeed, static_cast<double>(FMath::Clamp(In.Power, 0.f, 1.f)))
		* static_cast<double>(FMath::Max(In.PowerMultiplier, 0.f));
	if (In.bJostled)
	{
		Speed *= JostleSpeedScale;
	}
	const FVector Aim = In.Direction.GetSafeNormal2D();
	const double ToLine = GoalLine - In.Origin.X * In.Attack;
	const double Toward = Aim.X * In.Attack;
	Out.bTowardPosts = ToLine > 0.0 && Toward > TowardPostsMinDot;

	// Right-stick vertical, outside its dead zone, rescaled to -1..1.
	const float RawStick = FMath::Clamp(In.LoftInput, -1.f, 1.f);
	const float Stick = FMath::Abs(RawStick) <= StickLoftDeadZone ? 0.f
		: FMath::Sign(RawStick) * (FMath::Abs(RawStick) - StickLoftDeadZone) / FMath::Max(1.f - StickLoftDeadZone, UE_SMALL_NUMBER);
	const double StickDeg = Stick >= 0.f ? Stick * StickLoftUpDeg : Stick * StickLoftDownDeg;

	double Forward = 0.0;
	double Lift = 0.0;
	if (In.Kind == EHurlStrikeKind::Goal && Out.bTowardPosts)
	{
		// Aim through the mouth at the chosen height without turning a long goal attempt into a lob.
		const double TargetZ = In.GoalTargetHeightCm.IsSet() ? In.GoalTargetHeightCm.GetValue()
			: Stick >= 0.f ? FMath::Lerp(static_cast<double>(GoalTargetHeightCm), static_cast<double>(GoalHighTargetHeightCm), static_cast<double>(Stick))
			: FMath::Lerp(static_cast<double>(GoalTargetHeightCm), static_cast<double>(GoalLowTargetHeightCm), static_cast<double>(-Stick));
		Forward = Speed * FMath::Cos(FMath::DegreesToRadians(static_cast<double>(GoalBaseLoftDeg)));
		const double Travel = FMath::Max(.12, ToLine / (Toward * FMath::Max(Forward, 1.0)));
		const double MinLift = static_cast<double>(GoalLiftMinFrac) * Forward;
		const double MaxLift = static_cast<double>(GoalLiftMaxFrac) * Forward;
		Lift = FMath::Clamp((TargetZ - In.Origin.Z) / Travel - .5 * In.GravityZ * Travel, MinLift, MaxLift);
		// The vacuum solve lands low once drag slows the strike; refine it on the sliotar's own flight model.
		FSliotarPredictorParams Params = StrikePredictorParams(In.Attack, In.GravityZ, FVector::ZeroVector);
		Params.GroundHeightCm = -UE_BIG_NUMBER;
		for (int32 Pass = 0; Pass < GoalLiftRefinePasses; ++Pass)
		{
			const FSliotarFlightPrediction Flight = FSliotarPredictor::Simulate(In.Origin, Aim * Forward + FVector(0.0, 0.0, Lift), 0.0, Params);
			if (!Flight.bCrossesEndLine || Flight.TimeToEndLine <= UE_KINDA_SMALL_NUMBER)
			{
				break;
			}
			Lift = FMath::Clamp(Lift + (TargetZ - Flight.EndLineCrossingPoint.Z) / Flight.TimeToEndLine, MinLift, MaxLift);
		}
		const double Magnitude = FMath::Sqrt(Forward * Forward + Lift * Lift);
		Out.LoftDeg = FMath::RadiansToDegrees(FMath::Atan2(Lift, Forward)) + In.ElevationErrorDeg;
		Forward = Magnitude * FMath::Cos(FMath::DegreesToRadians(Out.LoftDeg));
		Lift = Magnitude * FMath::Sin(FMath::DegreesToRadians(Out.LoftDeg));
	}
	else
	{
		double Loft = In.Kind == EHurlStrikeKind::Goal ? GoalBaseLoftDeg : FreeStrikeLoftDeg;
		if (In.Kind == EHurlStrikeKind::Point && Out.bTowardPosts)
		{
			// A point needs extra loft at close range, and a near-optimal carry angle on long strikes.
			const double Distance = ToLine / Toward;
			const double LongLoft = In.Stance == EStrikeStance::Planted ? PointLongLoftPlantedDeg : PointLongLoftMovingDeg;
			Loft = FMath::Lerp(static_cast<double>(PointShortLoftDeg), LongLoft,
				FMath::SmoothStep(static_cast<double>(PointLongLoftStartCm), static_cast<double>(PointLongLoftEndCm), Distance));
			Loft = FMath::Max(Loft, FMath::RadiansToDegrees(FMath::Atan2(CrossbarHeight + BarClearanceMarginCm - In.Origin.Z, Distance)));
		}
		Loft = FMath::Clamp(Loft + StickDeg, static_cast<double>(MinLoftDeg), static_cast<double>(MaxLoftDeg));
		Out.LoftDeg = Loft + In.ElevationErrorDeg;
		Forward = Speed * FMath::Cos(FMath::DegreesToRadians(Out.LoftDeg));
		Lift = Speed * FMath::Sin(FMath::DegreesToRadians(Out.LoftDeg));
	}
	const FVector StrikeDirection = Aim.RotateAngleAxis(static_cast<double>(In.DirectionErrorDeg), FVector::UpVector);
	Out.Velocity = StrikeDirection * Forward + FVector(0.0, 0.0, Lift);
	Out.SpeedCmS = Out.Velocity.Size();
	return Out;
}

FHurlStrikeErrorSample UHurlStrikeTuning::ComputeStrikeSigmas(const FHurlStrikeErrorContext& Ctx) const
{
	FHurlStrikeErrorSample Sample;
	const double DistanceCm = FMath::Max(static_cast<double>(Ctx.DistanceCm), 100.0);
	const double DistanceM = DistanceCm / 100.0;
	const double Pressure01 = 1.0 - Ramp01(Ctx.NearestOpponentCm, PressureInnerCm, PressureOuterCm);
	const double Speed01 = Ramp01(Ctx.StrikerSpeedCmS, SlowSpeedCmS, FastSpeedCmS);
	const double Fatigue01 = Ramp01(FatigueFreeStamina - Ctx.Stamina, 0.0, FatigueFreeStamina);
	const double SkillScale = SkillSigmaScale(Ctx.SkillFactor);
	const double ExtraScale = FMath::Max(static_cast<double>(Ctx.SigmaScale), 0.0);
	const double Multiplier = SkillScale
		* (1.0 + PressureSigmaGain * Pressure01)
		* (1.0 + RunningSigmaGain * Speed01)
		* (1.0 + (Ctx.bWeakSide ? WeakSideSigmaGain : 0.f))
		* (1.0 + FatigueSigmaGain * Fatigue01)
		* ComputeOverchargeSigmaScale(Ctx.Charge)
		* ExtraScale;
	const bool bPoint = Ctx.Kind == EHurlStrikeKind::Point;
	const double LateralCm = (bPoint
			? PointLateralBaseCm + PointLateralPerMetreCm * DistanceM + PointLateralPerMetreSqCm * DistanceM * DistanceM
			: GoalLateralBaseCm + GoalLateralPerMetreCm * DistanceM) * Multiplier
		+ PressureLateralCm * Pressure01 * SkillScale * ExtraScale;
	double DirSigma = FMath::Min(FMath::RadiansToDegrees(FMath::Atan2(LateralCm, DistanceCm)), static_cast<double>(MaxDirectionSigmaDeg));
	double ElevSigma = (ElevationBaseDeg + ElevationPerMetreDeg * DistanceM) * Multiplier;
	double PowSigma = (PowerBaseFrac + PowerPerMetreFrac * DistanceM) * Multiplier;
	double Snatch = SnatchChanceAtFullPressure * Pressure01;
	if (Ctx.bIsHuman)
	{
		DirSigma = FMath::Min(DirSigma * HumanSigmaScale, static_cast<double>(HumanMaxDirectionSigmaDeg));
		ElevSigma = FMath::Min(ElevSigma * HumanSigmaScale, static_cast<double>(HumanMaxElevationSigmaDeg));
		PowSigma = FMath::Min(PowSigma * HumanSigmaScale, static_cast<double>(HumanMaxPowerSigmaFrac));
		Snatch *= HumanSnatchScale;
	}
	Sample.DirectionSigmaDeg = static_cast<float>(DirSigma);
	Sample.ElevationSigmaDeg = static_cast<float>(ElevSigma);
	Sample.PowerSigmaFrac = static_cast<float>(PowSigma);
	Sample.SnatchChance = static_cast<float>(FMath::Clamp(Snatch, 0.0, 1.0));
	return Sample;
}

FHurlStrikeErrorSample UHurlStrikeTuning::SampleStrikeError(const FHurlStrikeErrorContext& Ctx, FRandomStream& Rng) const
{
	FHurlStrikeErrorSample Sample = ComputeStrikeSigmas(Ctx);
	// Every strike consumes the same number of draws so the stream stays aligned whatever the outcome.
	const float ZDir = FMath::Clamp(UHurlAITuning::SampleStandardNormal(Rng), -NormalClampSigmas, NormalClampSigmas);
	const float ZElev = FMath::Clamp(UHurlAITuning::SampleStandardNormal(Rng), -NormalClampSigmas, NormalClampSigmas);
	const float ZPow = FMath::Clamp(UHurlAITuning::SampleStandardNormal(Rng), -NormalClampSigmas, NormalClampSigmas);
	const float SnatchRoll = Rng.GetFraction();
	const float SnatchSide = Rng.GetFraction();
	const float SnatchSkew = Rng.GetFraction();
	const float SnatchPower = Rng.GetFraction();
	Sample.DirectionErrorDeg = ZDir * Sample.DirectionSigmaDeg;
	Sample.ElevationErrorDeg = ZElev * Sample.ElevationSigmaDeg;
	Sample.PowerMultiplier = 1.f + ZPow * Sample.PowerSigmaFrac;
	if (SnatchRoll < Sample.SnatchChance)
	{
		Sample.bSnatched = true;
		Sample.DirectionErrorDeg += (SnatchSide < .5f ? -1.f : 1.f) * FMath::Lerp(SnatchSkewMinDeg, SnatchSkewMaxDeg, SnatchSkew);
		Sample.PowerMultiplier *= FMath::Lerp(SnatchPowerMin, SnatchPowerMax, SnatchPower);
	}
	return Sample;
}

float UHurlStrikeTuning::EstimatePointSuccess(const FHurlStrikeErrorContext& Ctx, double PostsHalfWidthCm) const
{
	const FHurlStrikeErrorSample Sigmas = ComputeStrikeSigmas(Ctx);
	const double LateralCm = FMath::Tan(FMath::DegreesToRadians(static_cast<double>(Sigmas.DirectionSigmaDeg)))
		* FMath::Max(static_cast<double>(Ctx.DistanceCm), 100.0);
	if (LateralCm <= UE_SMALL_NUMBER)
	{
		return 1.f;
	}
	const double Clean = std::erf(FMath::Max(PostsHalfWidthCm, 0.0) / (FMath::Sqrt(2.0) * LateralCm));
	return static_cast<float>(Clean * (1.0 - Sigmas.SnatchChance));
}

float UHurlStrikeTuning::SolveAIPointPower(const FVector& Origin, const FVector& Direction, double Attack,
	HurlingPractice::EStrikeStance Stance, double GravityZ) const
{
	FHurlStrikeLaunchInput In;
	In.Kind = EHurlStrikeKind::Point;
	In.Stance = Stance;
	In.Origin = Origin;
	In.Direction = Direction;
	In.Attack = Attack;
	In.GravityZ = GravityZ;
	const FSliotarPredictorParams Params = StrikePredictorParams(Attack, GravityZ, FVector::ZeroVector);
	const auto Clears = [&](float Power, double HeightCm)
	{
		In.Power = Power;
		const FHurlStrikeLaunch Launch = ComputeLaunch(In);
		const FSliotarFlightPrediction Flight = FSliotarPredictor::Simulate(Origin, Launch.Velocity, 0.0, Params);
		return Flight.bCrossesEndLine && Flight.EndLineCrossingPoint.Z >= HeightCm;
	};
	// Close in, the loft caps the crossing height whatever the power, so settle for clearing the bar comfortably.
	double TargetCm = AIPointCrossHeightCm;
	if (!Clears(1.f, TargetCm))
	{
		TargetCm = HurlingPractice::CrossbarHeight + BarClearanceMarginCm;
		if (!Clears(1.f, TargetCm))
		{
			return 1.f;
		}
	}
	float Low = 0.f;
	float High = 1.f;
	for (int32 Step = 0; Step < PowerSolveSteps; ++Step)
	{
		const float Mid = .5f * (Low + High);
		(Clears(Mid, TargetCm) ? High : Low) = Mid;
	}
	// The safety margin never pushes a strike that does not need it into the overcharge zone.
	const float WithMargin = FMath::Min(1.f, High + AIPointPowerMargin);
	return High <= OverchargeStart ? FMath::Min(WithMargin, OverchargeStart) : WithMargin;
}

FVector UHurlStrikeTuning::CompensateWind(const FHurlStrikeLaunchInput& In, const FVector& TargetWorld, const FVector& WindAccel,
	float SkillFactor) const
{
	FHurlStrikeLaunchInput Clean = In;
	Clean.DirectionErrorDeg = Clean.ElevationErrorDeg = 0.f;
	Clean.PowerMultiplier = 1.f;
	Clean.Direction = (TargetWorld - In.Origin).GetSafeNormal2D();
	const FHurlStrikeLaunch Launch = ComputeLaunch(Clean);
	const FSliotarFlightPrediction Flight = FSliotarPredictor::Simulate(In.Origin, Launch.Velocity, 0.0,
		StrikePredictorParams(In.Attack, In.GravityZ, WindAccel));
	if (!Flight.bCrossesEndLine)
	{
		return Clean.Direction;
	}
	const double Read = FMath::Lerp(AIWindReadAtZeroSkill, AIWindReadAtOneSkill, FMath::Clamp(SkillFactor, 0.f, 1.f));
	const double Drift = Flight.EndLineCrossingPoint.Y - TargetWorld.Y;
	return (TargetWorld - FVector(0.0, Drift * Read, 0.0) - In.Origin).GetSafeNormal2D();
}

FVector2D UHurlStrikeTuning::ChooseAIGoalTarget(double KeeperY, float SkillFactor, double DistanceCm, FRandomStream& Rng) const
{
	using namespace HurlingPractice;
	const float SideRoll = Rng.GetFraction();
	const float WidthRoll = Rng.GetFraction();
	const float HeightRoll = Rng.GetFraction();
	// Go away from a keeper who is off his line's centre; otherwise either side.
	const double Side = KeeperY > BallRadius ? -1.0 : KeeperY < -BallRadius ? 1.0 : (SideRoll < .5f ? -1.0 : 1.0);
	const FVector2D Range = FMath::Lerp(AIGoalWidthFracAtZeroSkill, AIGoalWidthFracAtOneSkill,
		static_cast<double>(FMath::Clamp(SkillFactor, 0.f, 1.f)));
	const double Widen = AIGoalWidenPerMetre * FMath::Max(0.0, DistanceCm - AIGoalWidenStartCm) / 100.0;
	const double Width = FMath::Min(FMath::Lerp(Range.X, Range.Y, static_cast<double>(WidthRoll)) + Widen,
		static_cast<double>(AIGoalMaxWidthFrac));
	const double Height = HeightRoll < AIGoalLowChance ? GoalLowTargetHeightCm
		: HeightRoll < 1.f - AIGoalHighChance ? AIGoalMidTargetHeightCm : GoalHighTargetHeightCm;
	return FVector2D(Side * Width * GoalHalfWidth, Height);
}

float UHurlStrikeTuning::ComputeKeeperReactionSec(float KeeperSkill) const
{
	return FMath::Lerp(KeeperReactionSlowSec, KeeperReactionFastSec, FMath::Clamp(KeeperSkill, 0.f, 1.f));
}

FHurlKeeperSaveEval UHurlStrikeTuning::EvaluateKeeperSave(const FHurlKeeperSaveInput& In) const
{
	FHurlKeeperSaveEval Out;
	Out.ReactionSec = ComputeKeeperReactionSec(In.KeeperSkill);
	Out.MoveSec = FMath::Max(0.f, In.ArrivalSec - Out.ReactionSec);
	if (In.HeightCm > MaxReachHeightCm || In.HeightCm < -HurlingPractice::BallRadius)
	{
		return Out;
	}
	const double Height = In.HeightCm;
	const double LowLoss = LowShotReachLossCm * (1.0 - FMath::SmoothStep(static_cast<double>(LowShotStartCm), static_cast<double>(LowShotEndCm), Height));
	const double HighLoss = HighShotReachLossCm * FMath::SmoothStep(static_cast<double>(HighShotStartCm), static_cast<double>(HighShotEndCm), Height);
	const double FullStretch = KeeperHeightCm * (ShoulderHalfWidthFrac + ArmLengthFrac + DiveExtensionFrac) + HurleyReachCm;
	Out.MaxReachCm = static_cast<float>(FMath::Max(static_cast<double>(ReadyCoverCm), FullStretch - LowLoss - HighLoss));
	const double Extension = Out.MaxReachCm - ReadyCoverCm;
	const double Accel = FMath::Max(static_cast<double>(DiveAccelerationCmS2), 1.0);
	const double StretchSec = FMath::Sqrt(2.0 * Extension / Accel);
	const double Move = Out.MoveSec;
	Out.ReachCm = static_cast<float>(ReadyCoverCm + FMath::Min(Extension, .5 * Accel * Move * Move)
		+ ShuffleSpeedCmS * FMath::Max(0.0, Move - StretchSec));
	Out.ReachChance = FMath::Clamp(.5f + (Out.ReachCm - In.LateralCm) / (2.f * FMath::Max(ReachSoftnessCm, 1.f)), 0.f, 1.f);
	const float Speed01 = static_cast<float>(Ramp01(In.SpeedMS, HandleSoftSpeedMS, HandleHardSpeedMS));
	float Handle = FMath::Lerp(HandleChanceSoft, HandleChanceHard, Speed01) + HandleSkillGain * (FMath::Clamp(In.KeeperSkill, 0.f, 1.f) - .5f);
	if (In.LateralCm > ReadyCoverCm)
	{
		const float Stretch = FMath::Clamp((In.LateralCm - ReadyCoverCm) / FMath::Max(Out.ReachCm - ReadyCoverCm, 1.f), 0.f, 1.f);
		Handle *= 1.f - StretchPenalty * Stretch;
	}
	Out.HandleChance = FMath::Clamp(Handle, 0.f, 1.f);
	Out.SaveChance = Out.ReachChance * Out.HandleChance;
	return Out;
}
