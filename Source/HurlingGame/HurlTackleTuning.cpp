#include "HurlTackleTuning.h"

#include "HurlingGame.h"
#include "Misc/PackageName.h"

#if WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Engine.h"
#include "UObject/SavePackage.h"
#endif

namespace
{
	constexpr const TCHAR* TackleTuningPkg = TEXT("/Game/Ashfield/Data/DA_HurlTackleTuning");
	constexpr const TCHAR* TackleTuningObj = TEXT("/Game/Ashfield/Data/DA_HurlTackleTuning.DA_HurlTackleTuning");

	bool IsStickKind(EHurlTackleKind Kind)
	{
		return Kind == EHurlTackleKind::Flick || Kind == EHurlTackleKind::Hook || Kind == EHurlTackleKind::Block;
	}
}

UHurlTackleTuning::UHurlTackleTuning()
{
	// A flick is best from in front or beside a soloing carrier; from behind it reaches across him.
	FlickAngle.Front = 1.00f;
	FlickAngle.Side = 0.85f;
	FlickAngle.Behind = 0.40f;
	// A hook comes from behind or beside the striker; in front the same press is a block.
	HookAngle.Front = 0.00f;
	HookAngle.Side = 0.75f;
	HookAngle.Behind = 1.00f;
	BlockAngle.Front = 1.00f;
	BlockAngle.Side = 0.45f;
	BlockAngle.Behind = 0.00f;
}

const UHurlTackleTuning& UHurlTackleTuning::GetDefault()
{
	static TWeakObjectPtr<const UHurlTackleTuning> CachedAsset;
	if (const UHurlTackleTuning* Valid = CachedAsset.Get())
	{
		return *Valid;
	}
	if (IsInGameThread() && FPackageName::DoesPackageExist(TackleTuningPkg))
	{
		if (const UHurlTackleTuning* Loaded = LoadObject<UHurlTackleTuning>(
			nullptr, TackleTuningObj, nullptr, LOAD_Quiet | LOAD_NoWarn))
		{
			CachedAsset = Loaded;
			return *Loaded;
		}
	}
	return *::GetDefault<UHurlTackleTuning>();
}

#if WITH_EDITOR
bool UHurlTackleTuning::SaveDefaultAsset()
{
	UPackage* Pkg = CreatePackage(TackleTuningPkg);
	if (!Pkg)
	{
		return false;
	}
	Pkg->FullyLoad();
	UHurlTackleTuning* Asset = FindObject<UHurlTackleTuning>(Pkg, TEXT("DA_HurlTackleTuning"));
	if (!Asset)
	{
		Asset = NewObject<UHurlTackleTuning>(Pkg, TEXT("DA_HurlTackleTuning"), RF_Public | RF_Standalone);
	}
	if (!Asset)
	{
		return false;
	}
	const UHurlTackleTuning* CDO = ::GetDefault<UHurlTackleTuning>();
	UEngine::CopyPropertiesForUnrelatedObjects(const_cast<UHurlTackleTuning*>(CDO), Asset);
	Asset->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Asset);
	const FString Filename = FPackageName::LongPackageNameToFilename(TackleTuningPkg, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GWarn;
	const bool bSaved = UPackage::SavePackage(Pkg, Asset, *Filename, SaveArgs);
	UE_LOG(LogHurlingGame, Display, TEXT("UHurlTackleTuning::SaveDefaultAsset -> %s (saved=%d)"), *Filename, bSaved ? 1 : 0);
	return bSaved;
}
#endif

float UHurlTackleTuning::ComputeTossWindowSec(float NearestOpponentCm) const
{
	const float Span = FMath::Max(TossPressureFarCm - TossPressureNearCm, 1.f);
	const float Alpha = FMath::Clamp((NearestOpponentCm - TossPressureNearCm) / Span, 0.f, 1.f);
	return FMath::Lerp(TossWindowPressuredSec, TossWindowUnpressuredSec, Alpha);
}

EHurlTackleKind UHurlTackleTuning::SelectStickTackle(EHurlTackleBallState BallState, float ApproachAngleDeg) const
{
	switch (BallState)
	{
	case EHurlTackleBallState::InHand: return EHurlTackleKind::StickAtHand;
	case EHurlTackleBallState::OnHurley: return EHurlTackleKind::Flick;
	case EHurlTackleBallState::StrikeToss:
		return ApproachAngleDeg <= BlockMaxAngleDeg ? EHurlTackleKind::Block : EHurlTackleKind::Hook;
	default: return EHurlTackleKind::None;
	}
}

bool UHurlTackleTuning::CanWinBall(EHurlTackleKind Kind, EHurlTackleBallState BallState)
{
	switch (Kind)
	{
	case EHurlTackleKind::Flick: return BallState == EHurlTackleBallState::OnHurley;
	case EHurlTackleKind::Hook:
	case EHurlTackleKind::Block: return BallState == EHurlTackleBallState::StrikeToss;
	case EHurlTackleKind::Shoulder:
		return BallState == EHurlTackleBallState::InHand || BallState == EHurlTackleBallState::OnHurley
			|| BallState == EHurlTackleBallState::StrikeToss;
	default: return false;
	}
}

float UHurlTackleTuning::ComputeTimingFactor(float TimingErrorSec) const
{
	const float Error = FMath::Abs(TimingErrorSec);
	if (Error <= IdealWindowSec)
	{
		return 1.f;
	}
	const float Alpha = FMath::Clamp((Error - IdealWindowSec) / FMath::Max(TimingFalloffSec, UE_KINDA_SMALL_NUMBER), 0.f, 1.f);
	return FMath::Lerp(1.f, TimingFloor, Alpha);
}

float UHurlTackleTuning::GetIdealLeadSec(EHurlTackleKind Kind) const
{
	switch (Kind)
	{
	case EHurlTackleKind::Hook: return HookIdealLeadSec;
	case EHurlTackleKind::Block: return BlockIdealLeadSec;
	default: return 0.f;
	}
}

bool UHurlTackleTuning::IsTooLate(const FHurlTackleContext& Ctx) const
{
	const bool bStrikeTackle = Ctx.Kind == EHurlTackleKind::Hook || Ctx.Kind == EHurlTackleKind::Block;
	return Ctx.bMissedContact || (bStrikeTackle && Ctx.TimingErrorSec > GetIdealLeadSec(Ctx.Kind));
}

float UHurlTackleTuning::ComputeAngleFactor(EHurlTackleKind Kind, float ApproachAngleDeg) const
{
	switch (Kind)
	{
	case EHurlTackleKind::Flick: return FlickAngle.Evaluate(ApproachAngleDeg);
	case EHurlTackleKind::Hook: return HookAngle.Evaluate(ApproachAngleDeg);
	case EHurlTackleKind::Block: return BlockAngle.Evaluate(ApproachAngleDeg);
	default: return 1.f;
	}
}

float UHurlTackleTuning::ComputeEscapeFactor(float CarrierEscapeSpeedCmS) const
{
	const float ExcessMS = FMath::Max(CarrierEscapeSpeedCmS - EscapeFreeCmS, 0.f) / 100.f;
	return FMath::Clamp(1.f - ExcessMS * EscapePenaltyPerMS, MinEscapeFactor, 1.f);
}

float UHurlTackleTuning::ComputeBalanceFactor(EHurlTackleKind Kind, float TacklerBalance, float CarrierBalance, float TacklerSkill) const
{
	const float Rating = FMath::Max(TacklerBalance, 0.1f) * FMath::Lerp(TacklingSkillMin, TacklingSkillMax, FMath::Clamp(TacklerSkill, 0.f, 1.f));
	const float Ratio = Rating / FMath::Max(CarrierBalance, 0.1f);
	const float Exponent = Kind == EHurlTackleKind::Shoulder ? ShoulderBalanceExponent : StickBalanceExponent;
	return FMath::Clamp(FMath::Pow(Ratio, Exponent), BalanceFactorMin, BalanceFactorMax);
}

EHurlTackleFoul UHurlTackleTuning::ClassifyShoulder(float ApproachAngleDeg, float ClosingSpeedCmS, bool bPlayingBall) const
{
	if (!IsShoulderCharge(ClosingSpeedCmS))
	{
		return EHurlTackleFoul::None;
	}
	if (ApproachAngleDeg > ShoulderSideMaxDeg)
	{
		return EHurlTackleFoul::ChargeFromBehind;
	}
	if (ApproachAngleDeg < ShoulderSideMinDeg)
	{
		return EHurlTackleFoul::FrontalCharge;
	}
	return bPlayingBall ? EHurlTackleFoul::None : EHurlTackleFoul::NotPlayingTheBall;
}

float UHurlTackleTuning::ComputeSuccessChance(const FHurlTackleContext& Ctx) const
{
	if (IsTooLate(Ctx) || !CanWinBall(Ctx.Kind, Ctx.BallState))
	{
		return 0.f;
	}
	float Chance = 0.f;
	switch (Ctx.Kind)
	{
	case EHurlTackleKind::Flick: Chance = FlickBaseChance; break;
	case EHurlTackleKind::Hook: Chance = HookBaseChance; break;
	case EHurlTackleKind::Block: Chance = BlockBaseChance; break;
	case EHurlTackleKind::Shoulder: Chance = ShoulderBaseChance; break;
	default: return 0.f;
	}
	if (IsStickKind(Ctx.Kind))
	{
		Chance *= ComputeTimingFactor(Ctx.TimingErrorSec) * ComputeAngleFactor(Ctx.Kind, Ctx.ApproachAngleDeg);
	}
	else
	{
		Chance *= FMath::Clamp(Ctx.ClosingSpeedCmS / FMath::Max(ShoulderFullSpeedCmS, 1.f), ShoulderMinSpeedFactor, ShoulderMaxSpeedFactor);
	}
	Chance *= ComputeEscapeFactor(Ctx.CarrierEscapeSpeedCmS)
		* ComputeBalanceFactor(Ctx.Kind, Ctx.TacklerBalance, Ctx.CarrierBalance, Ctx.TacklerSkill);
	if (Ctx.bJockeySet)
	{
		Chance *= JockeySuccessScale;
	}
	return FMath::Clamp(Chance, 0.f, MaxSuccessChance);
}

float UHurlTackleTuning::ComputeFoulChance(const FHurlTackleContext& Ctx) const
{
	if (IsTooLate(Ctx))
	{
		return 0.f;
	}
	switch (Ctx.Kind)
	{
	case EHurlTackleKind::StickAtHand:
		if (Ctx.ApproachAngleDeg >= BehindAngleDeg)
		{
			return HandContactChanceBehind;
		}
		return Ctx.bCarryHandSide ? HandContactChanceCarrySide : HandContactChanceOffSide;
	case EHurlTackleKind::Flick:
	case EHurlTackleKind::Hook:
	{
		const float Late = Ctx.TimingErrorSec > PullingLateSec ? PullingChanceLate : 0.f;
		const float Behind = Ctx.Kind == EHurlTackleKind::Flick && Ctx.ApproachAngleDeg >= BehindAngleDeg ? PullingChanceBehind : 0.f;
		return 1.f - (1.f - Late) * (1.f - Behind);
	}
	case EHurlTackleKind::Shoulder:
		return ClassifyShoulder(Ctx.ApproachAngleDeg, Ctx.ClosingSpeedCmS, Ctx.bPlayingBall) != EHurlTackleFoul::None ? 1.f : 0.f;
	default:
		return 0.f;
	}
}

FHurlTackleResult UHurlTackleTuning::ResolveTackle(const FHurlTackleContext& Ctx, FRandomStream& Rng) const
{
	// A fixed number of draws per tackle keeps the seeded match stream aligned whatever the outcome.
	const float SuccessRoll = Rng.GetFraction();
	const float SideRoll = Rng.GetFraction();
	FHurlTackleResult Result;
	Result.SuccessChance = ComputeSuccessChance(Ctx);
	Result.FoulChance = ComputeFoulChance(Ctx);
	if (IsTooLate(Ctx))
	{
		// It met nothing: the sliotar was already struck, passed or out of reach.
		Result.Outcome = EHurlTackleOutcome::Missed;
		return Result;
	}
	switch (Ctx.Kind)
	{
	case EHurlTackleKind::Shoulder:
		if (!IsShoulderCharge(Ctx.ClosingSpeedCmS))
		{
			Result.Outcome = EHurlTackleOutcome::Nudge;
			Result.SuccessChance = Result.FoulChance = 0.f;
			break;
		}
		Result.Foul = ClassifyShoulder(Ctx.ApproachAngleDeg, Ctx.ClosingSpeedCmS, Ctx.bPlayingBall);
		if (Result.Foul != EHurlTackleFoul::None)
		{
			Result.Outcome = EHurlTackleOutcome::Foul;
			Result.SuccessChance = 0.f;
			break;
		}
		Result.Outcome = SuccessRoll < Result.SuccessChance ? EHurlTackleOutcome::Won : EHurlTackleOutcome::OffBalance;
		break;
	case EHurlTackleKind::StickAtHand:
		if (Ctx.bCarrierShielding)
		{
			Result.Outcome = EHurlTackleOutcome::Shielded;
			Result.bStickContact = true;
			Result.FoulChance = 0.f;
			break;
		}
		if (SideRoll < Result.FoulChance)
		{
			Result.Outcome = EHurlTackleOutcome::Foul;
			Result.Foul = EHurlTackleFoul::StrikingTheHand;
		}
		else
		{
			Result.Outcome = EHurlTackleOutcome::Missed;
		}
		break;
	case EHurlTackleKind::Flick:
	case EHurlTackleKind::Hook:
	case EHurlTackleKind::Block:
		if (SuccessRoll < Result.SuccessChance)
		{
			Result.Outcome = EHurlTackleOutcome::Won;
			Result.bStickContact = true;
			break;
		}
		Result.Outcome = EHurlTackleOutcome::Missed;
		Result.bStickContact = CanWinBall(Ctx.Kind, Ctx.BallState) && ComputeTimingFactor(Ctx.TimingErrorSec) > TimingFloor;
		if (Ctx.Kind == EHurlTackleKind::Block)
		{
			Result.bTacklerStruck = Ctx.TimingErrorSec >= -IdealWindowSec && SideRoll < BlockStruckChance;
		}
		else if (SideRoll < Result.FoulChance)
		{
			Result.Outcome = EHurlTackleOutcome::Foul;
			Result.Foul = EHurlTackleFoul::Pulling;
		}
		break;
	default:
		Result.Outcome = EHurlTackleOutcome::Missed;
		break;
	}
	return Result;
}

EHurlTackleKind UHurlTackleTuning::ChooseAITackle(const FHurlAITackleInput& In) const
{
	if (!In.bCooldownReady)
	{
		return EHurlTackleKind::None;
	}
	switch (In.BallState)
	{
	case EHurlTackleBallState::InHand:
		// The stick can never win it from the hand: press, and shoulder only side-on at charging speed.
		return In.DistanceCm <= ShoulderReachCm * AIShoulderReachFrac
			&& In.ApproachAngleDeg >= ShoulderSideMinDeg + AIShoulderAngleMarginDeg && In.ApproachAngleDeg <= ShoulderSideMaxDeg - AIShoulderAngleMarginDeg
			&& IsShoulderCharge(In.ClosingSpeedCmS) && In.EngagedSec >= In.TelegraphSec
			? EHurlTackleKind::Shoulder : EHurlTackleKind::None;
	case EHurlTackleBallState::OnHurley:
		return In.DistanceCm <= StickReachCm * AIStickReachFrac && In.ApproachAngleDeg <= AIFlickMaxAngleDeg
			&& In.EngagedSec >= In.TelegraphSec ? EHurlTackleKind::Flick : EHurlTackleKind::None;
	case EHurlTackleBallState::StrikeToss:
		// A hook or block is only worth swinging if it can land before the strike: his reaction plus the contact delay.
		return In.DistanceCm <= StickReachCm * AIStickReachFrac
			&& (In.StrikeTimeToContactSec < 0.f || In.StrikeTimeToContactSec >= In.ReactionSec + ContactDelaySec)
			? SelectStickTackle(In.BallState, In.ApproachAngleDeg) : EHurlTackleKind::None;
	default:
		return EHurlTackleKind::None;
	}
}

float UHurlTackleTuning::ComputeAIReactionSec(float SkillFactor) const
{
	return FMath::Lerp(AIReactionMaxSec, AIReactionMinSec, FMath::Clamp(SkillFactor, 0.f, 1.f));
}

float UHurlTackleTuning::ComputeAITimingSigmaSec(float SkillFactor) const
{
	return FMath::Lerp(AITimingSigmaMaxSec, AITimingSigmaMinSec, FMath::Clamp(SkillFactor, 0.f, 1.f));
}

float UHurlTackleTuning::SampleAITimingErrorSec(float SkillFactor, FRandomStream& Rng) const
{
	const float U1 = FMath::Clamp(Rng.GetFraction(), 1.e-6f, 1.f);
	const float U2 = Rng.GetFraction();
	return ComputeAITimingSigmaSec(SkillFactor) * FMath::Sqrt(-2.f * FMath::Loge(U1)) * FMath::Cos(2.f * UE_PI * U2);
}

const TCHAR* UHurlTackleTuning::GetFoulReason(EHurlTackleFoul Foul)
{
	switch (Foul)
	{
	case EHurlTackleFoul::StrikingTheHand: return TEXT("Striking the hand");
	case EHurlTackleFoul::Pulling: return TEXT("Pulling");
	case EHurlTackleFoul::ChargeFromBehind: return TEXT("Charge from behind");
	case EHurlTackleFoul::FrontalCharge: return TEXT("Frontal charge");
	case EHurlTackleFoul::NotPlayingTheBall: return TEXT("Not playing the ball");
	default: return TEXT("");
	}
}

const TCHAR* UHurlTackleTuning::GetKindName(EHurlTackleKind Kind)
{
	switch (Kind)
	{
	case EHurlTackleKind::Flick: return TEXT("Flick");
	case EHurlTackleKind::Hook: return TEXT("Hook");
	case EHurlTackleKind::Block: return TEXT("Block");
	case EHurlTackleKind::StickAtHand: return TEXT("No tackle");
	case EHurlTackleKind::Shoulder: return TEXT("Shoulder");
	case EHurlTackleKind::GroundFlick: return TEXT("Ground flick");
	default: return TEXT("None");
	}
}

const TCHAR* UHurlTackleTuning::GetBallStateName(EHurlTackleBallState State)
{
	switch (State)
	{
	case EHurlTackleBallState::InHand: return TEXT("InHand");
	case EHurlTackleBallState::OnHurley: return TEXT("OnHurley");
	case EHurlTackleBallState::StrikeToss: return TEXT("StrikeToss");
	case EHurlTackleBallState::Airborne: return TEXT("Airborne");
	default: return TEXT("Loose");
	}
}

FHurlStrikeTossWarp FHurlStrikeTossWarp::Make(float TossAt, float PeakAt, float ContactAt, float WindowSec, float InBaseRate)
{
	FHurlStrikeTossWarp Warp;
	Warp.BaseRate = FMath::Max(InBaseRate, UE_KINDA_SMALL_NUMBER);
	Warp.WarpRate = Warp.BaseRate;
	if (TossAt < 0.f || PeakAt <= TossAt || ContactAt <= PeakAt)
	{
		return Warp;
	}
	const float Downswing = (ContactAt - PeakAt) / Warp.BaseRate;
	const float Loading = WindowSec - Downswing;
	if (Loading <= (PeakAt - TossAt) / Warp.BaseRate)
	{
		return Warp;
	}
	Warp.StartAt = TossAt;
	Warp.EndAt = PeakAt;
	Warp.WarpRate = (PeakAt - TossAt) / Loading;
	return Warp;
}

float FHurlStrikeTossWarp::RateAt(float ClipTime) const
{
	return IsActive() && ClipTime >= StartAt && ClipTime < EndAt ? WarpRate : BaseRate;
}

float FHurlStrikeTossWarp::Advance(float ClipTime, float DeltaSeconds) const
{
	float Time = ClipTime;
	float Remaining = FMath::Max(DeltaSeconds, 0.f);
	// At most two boundaries (the toss and the top of the backswing) can fall inside one step.
	for (int32 Segment = 0; Segment < 3 && Remaining > 0.f; ++Segment)
	{
		const float Rate = RateAt(Time);
		const float Boundary = !IsActive() ? TNumericLimits<float>::Max() : Time < StartAt ? StartAt : Time < EndAt ? EndAt : TNumericLimits<float>::Max();
		const float ToBoundary = Boundary == TNumericLimits<float>::Max() ? TNumericLimits<float>::Max() : (Boundary - Time) / Rate;
		if (ToBoundary >= Remaining)
		{
			return Time + Remaining * Rate;
		}
		Time = Boundary;
		Remaining -= ToBoundary;
	}
	return Time + Remaining * BaseRate;
}

float FHurlStrikeTossWarp::RealSeconds(float FromClip, float ToClip) const
{
	if (ToClip <= FromClip)
	{
		return 0.f;
	}
	if (!IsActive())
	{
		return (ToClip - FromClip) / BaseRate;
	}
	const float Before = FMath::Max(0.f, FMath::Min(ToClip, StartAt) - FromClip);
	const float Inside = FMath::Max(0.f, FMath::Min(ToClip, EndAt) - FMath::Max(FromClip, StartAt));
	const float After = FMath::Max(0.f, ToClip - FMath::Max(FromClip, EndAt));
	return (Before + After) / BaseRate + Inside / WarpRate;
}

float HurlTackle::ApproachAngleDeg(const FVector& CarrierForward, const FVector& CarrierToTackler)
{
	const FVector Forward = CarrierForward.GetSafeNormal2D();
	const FVector Offset = CarrierToTackler.GetSafeNormal2D();
	if (Forward.IsNearlyZero() || Offset.IsNearlyZero())
	{
		return 90.f;
	}
	return static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(Forward, Offset), -1.0, 1.0))));
}

bool HurlTackle::IsCarryHandSide(const FVector& CarrierForward, const FVector& CarrierToTackler)
{
	const FVector Right = FVector::CrossProduct(FVector::UpVector, CarrierForward.GetSafeNormal2D());
	return FVector::DotProduct(CarrierToTackler, Right) < 0.0;
}
