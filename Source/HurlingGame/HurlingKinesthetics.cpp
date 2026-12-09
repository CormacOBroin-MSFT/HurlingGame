#include "HurlingKinesthetics.h"

// -------------------------------------------------------------------------------------------------------------------
// FHurlingInputBuffer (0.22 s pre-buffer queue)
// -------------------------------------------------------------------------------------------------------------------

bool FHurlingInputBuffer::IsValidEntry(const FEntry& Entry, double InNow)
{
	if (Entry.Action == EBufferedAction::None || Entry.QueuedAt < 0.0)
	{
		return false;
	}
	const double Age = InNow - Entry.QueuedAt;
	return Age >= 0.0 && Age <= Entry.WindowSeconds;
}

void FHurlingInputBuffer::PruneExpired(double InNow)
{
	for (int32 Index = Entries.Num() - 1; Index >= 0; --Index)
	{
		if (!IsValidEntry(Entries[Index], InNow))
		{
			Entries.RemoveAt(Index);
		}
	}
}

void FHurlingInputBuffer::Queue(EBufferedAction InAction, double InNow, double InWindowSeconds)
{
	PruneExpired(InNow);
	if (InAction == EBufferedAction::None)
	{
		return;
	}
	const double ClampedWindow = FMath::Max(InWindowSeconds, 0.01);
	for (int32 Index = 0; Index < Entries.Num(); ++Index)
	{
		if (Entries[Index].Action == InAction)
		{
			Entries.RemoveAt(Index);
			break;
		}
	}
	if (Entries.Num() >= 4)
	{
		Entries.RemoveAt(0);
	}
	Entries.Add(FEntry{InAction, InNow, ClampedWindow});
}

bool FHurlingInputBuffer::Consume(EBufferedAction InAction, double InNow)
{
	PruneExpired(InNow);
	if (InAction == EBufferedAction::None)
	{
		return false;
	}
	for (int32 Index = Entries.Num() - 1; Index >= 0; --Index)
	{
		if (Entries[Index].Action == InAction)
		{
			Entries.RemoveAt(Index);
			return true;
		}
	}
	return false;
}

EBufferedAction FHurlingInputBuffer::ConsumeAny(double InNow)
{
	PruneExpired(InNow);
	if (Entries.IsEmpty())
	{
		return EBufferedAction::None;
	}
	const EBufferedAction Action = Entries.Last().Action;
	Entries.Pop();
	return Action;
}

EBufferedAction FHurlingInputBuffer::Peek(double InNow) const
{
	for (int32 Index = Entries.Num() - 1; Index >= 0; --Index)
	{
		if (IsValidEntry(Entries[Index], InNow))
		{
			return Entries[Index].Action;
		}
	}
	return EBufferedAction::None;
}

bool FHurlingInputBuffer::Has(EBufferedAction InAction, double InNow) const
{
	if (InAction == EBufferedAction::None)
	{
		return false;
	}
	for (int32 Index = Entries.Num() - 1; Index >= 0; --Index)
	{
		if (Entries[Index].Action == InAction && IsValidEntry(Entries[Index], InNow))
		{
			return true;
		}
	}
	return false;
}

void FHurlingInputBuffer::Clear()
{
	Entries.Reset();
}

// -------------------------------------------------------------------------------------------------------------------
// FHurlingAthleteProfile (FIFA AcceleRATE-style build physics for archetypes 0..5)
// -------------------------------------------------------------------------------------------------------------------

const FHurlingAthleteProfile& FHurlingAthleteProfile::ForArchetype(int32 InArchetypeIndex)
{
	static const FHurlingAthleteProfile Profiles[ArchetypeCount] = {
		{0, EAthleteAccelerateStyle::Controlled, TEXT("Controlled"), TEXT("Classic Midfielder"),         1.00f, 1.00f, 1.00f, 1.00f},
		{1, EAthleteAccelerateStyle::Powerhouse, TEXT("Powerhouse"), TEXT("Stocky Full-Back"),           0.94f, 0.98f, 0.93f, 1.24f},
		{2, EAthleteAccelerateStyle::Explosive,  TEXT("Explosive"),  TEXT("Lean Corner-Forward"),        1.14f, 1.04f, 1.12f, 0.88f},
		{3, EAthleteAccelerateStyle::Lengthy,    TEXT("Lengthy"),    TEXT("Tall Half-Back"),             0.96f, 1.03f, 0.95f, 1.12f},
		{4, EAthleteAccelerateStyle::Agile,      TEXT("Agile"),      TEXT("Compact Wing-Forward"),       1.10f, 1.02f, 1.15f, 0.92f},
		{5, EAthleteAccelerateStyle::Anchored,   TEXT("Anchored"),   TEXT("Veteran Keeper/Centrefield"), 0.95f, 0.99f, 0.96f, 1.20f},
	};
	const int32 Clamped = FMath::Clamp(InArchetypeIndex, 0, ArchetypeCount - 1);
	return Profiles[Clamped];
}

float FHurlingAthleteProfile::EffectiveAccelScale(float NormalizedSpeed) const
{
	const float SpeedFrac = FMath::Clamp(NormalizedSpeed, 0.f, 1.f);
	switch (Style)
	{
	case EAthleteAccelerateStyle::Explosive:
		// Bursts off the mark early, slightly tapering near top speed.
		return AccelScale * FMath::Lerp(1.10f, 0.92f, SpeedFrac);
	case EAthleteAccelerateStyle::Lengthy:
		// Longer strides build stronger surge across upper speed bands.
		return AccelScale * FMath::Lerp(0.92f, 1.14f, SpeedFrac);
	case EAthleteAccelerateStyle::Agile:
		return AccelScale * FMath::Lerp(1.06f, 0.96f, SpeedFrac);
	case EAthleteAccelerateStyle::Powerhouse:
		return AccelScale * FMath::Lerp(0.95f, 1.04f, SpeedFrac);
	case EAthleteAccelerateStyle::Anchored:
	case EAthleteAccelerateStyle::Controlled:
	default:
		return AccelScale;
	}
}

// -------------------------------------------------------------------------------------------------------------------
// FHurlingSoloRhythm (~2.2 Hz rhythmic parabolic sliotar bounce-tap on the hurley bas)
// -------------------------------------------------------------------------------------------------------------------

void FHurlingSoloRhythm::Advance(float DeltaSeconds, float RunningSpeedCmS, bool bSoloActive)
{
	if (!bSoloActive)
	{
		Reset();
		return;
	}

	const float PaceNorm = FMath::Clamp(RunningSpeedCmS / 770.f, 0.f, 1.2f);
	CurrentCadenceHz = 2.05f + 0.35f * PaceNorm;
	const float PeakHeightCm = FMath::Clamp(16.f + 6.f * FMath::Clamp(PaceNorm, 0.f, 1.f), MinPeakHeightCm, MaxPeakHeightCm);

	if (!bActive)
	{
		bActive = true;
		Phase = 0.f;
		TapHeightCm = 0.f;
		BasBobCm = -2.2f;
		bTapContactThisFrame = true;
		TapCount = 1;
		return;
	}

	const float NextPhase = Phase + FMath::Max(DeltaSeconds, 0.f) * CurrentCadenceHz;
	if (NextPhase >= 1.f)
	{
		bTapContactThisFrame = true;
		TapCount += FMath::FloorToInt(NextPhase);
		Phase = FMath::Fmod(NextPhase, 1.f);
	}
	else
	{
		bTapContactThisFrame = false;
		Phase = NextPhase;
	}

	// Parabolic bounce arc: 0 at bas contact (Phase = 0 or 1), PeakHeightCm (up to 22 cm) at Phase = 0.5.
	TapHeightCm = FMath::Clamp(PeakHeightCm * 4.f * Phase * (1.f - Phase), 0.f, MaxPeakHeightCm);

	// Smooth periodic bas cushion dip at contact (-2.2 cm) rising cleanly through the upward pop.
	const float Radians = Phase * UE_TWO_PI;
	BasBobCm = -2.2f * FMath::Cos(Radians) + 0.6f * FMath::Sin(Radians);
}

void FHurlingSoloRhythm::Reset()
{
	Phase = 0.f;
	TapHeightCm = 0.f;
	BasBobCm = 0.f;
	CurrentCadenceHz = 2.2f;
	bTapContactThisFrame = false;
	bActive = false;
	TapCount = 0;
}

// -------------------------------------------------------------------------------------------------------------------
// FHurlingJostleState (parallel shoulder-to-shoulder engagement solver within 125 cm)
// -------------------------------------------------------------------------------------------------------------------

FHurlingJostleOutput FHurlingJostleState::UpdateJostle(
	float DeltaSeconds,
	const FVector& CarrierPos,
	const FVector& CarrierVel,
	const FVector& CarrierForward,
	const FVector& DefenderPos,
	const FVector& DefenderVel,
	float CarrierBalanceScale,
	float DefenderBalanceScale,
	bool bDefenderPressing)
{
	FHurlingJostleOutput Out;
	const float ClampedDelta = FMath::Max(DeltaSeconds, 0.f);
	DispossessCooldown = FMath::Max(0.f, DispossessCooldown - ClampedDelta);

	FVector Separation = DefenderPos - CarrierPos;
	Separation.Z = 0.0;
	const double Dist = Separation.Size();

	const FVector CarrierDir = CarrierVel.SizeSquared2D() > 100.0
		? CarrierVel.GetSafeNormal2D()
		: CarrierForward.GetSafeNormal2D();
	const FVector DefenderDir = DefenderVel.GetSafeNormal2D();
	const double CarrierSpeed = CarrierVel.Size2D();
	const double DefenderSpeed = DefenderVel.Size2D();

	// In UE world space (+Z up, +X forward, +Y right), Up x Forward points right.
	const FVector CarrierRight = FVector::CrossProduct(FVector::UpVector, CarrierDir).GetSafeNormal2D();
	const double ParallelDot = FVector::DotProduct(CarrierDir, DefenderDir);
	const double LateralDot = Dist > 1.0 ? FVector::DotProduct(Separation / Dist, CarrierRight) : 0.0;

	const bool bWithinRange = Dist > 1.0 && Dist <= static_cast<double>(EngageDistanceCm);
	const bool bParallelRun = ParallelDot >= static_cast<double>(MinParallelDot)
		&& CarrierSpeed >= static_cast<double>(MinEngageSpeedCmS)
		&& DefenderSpeed >= static_cast<double>(MinEngageSpeedCmS) * 0.75;
	const bool bSideBySide = FMath::Abs(LateralDot) >= 0.25 || Dist <= 95.0;

	if (bWithinRange && bParallelRun && bSideBySide && DispossessCooldown <= 0.f)
	{
		bEngaged = true;
		ActiveSide = LateralDot >= 0.0 ? 1 : -1;
		EngagedDuration += ClampedDelta;

		const float Proximity = FMath::Clamp(1.f - static_cast<float>(Dist) / EngageDistanceCm, 0.1f, 1.f);
		const float StrengthRatio = FMath::Max(DefenderBalanceScale, 0.4f) / FMath::Max(CarrierBalanceScale, 0.4f);
		const float PressFactor = bDefenderPressing ? 1.25f : 0.75f;

		const FVector PushCarrierDir = -CarrierRight * static_cast<double>(ActiveSide);
		const float LateralPushMag = ClampedDelta * (220.f + 240.f * Proximity) * StrengthRatio * PressFactor;
		Out.CarrierLateralImpulse = PushCarrierDir * static_cast<double>(LateralPushMag);
		Out.DefenderLateralImpulse = -PushCarrierDir * static_cast<double>(LateralPushMag * 0.65f / FMath::Max(StrengthRatio, 0.5f));

		const float StrainRate = (0.55f + 0.95f * Proximity) * StrengthRatio * PressFactor;
		BalanceStrain += StrainRate * ClampedDelta;

		Out.bEngaged = true;
		Out.JostleSide = ActiveSide;

		if (BalanceStrain >= 1.f)
		{
			Out.bDispossessed = true;
			Out.BalanceStrain = 1.f;
			Out.StaggerDuration = DefaultStaggerDuration;
			Out.CarrierLateralImpulse += PushCarrierDir * 190.0;

			BalanceStrain = 0.f;
			EngagedDuration = 0.f;
			DispossessCooldown = 0.75f;
			bEngaged = false;
			ActiveSide = 0;
		}
		else
		{
			Out.BalanceStrain = FMath::Clamp(BalanceStrain, 0.f, 1.f);
		}
	}
	else
	{
		bEngaged = false;
		ActiveSide = 0;
		EngagedDuration = 0.f;
		BalanceStrain = FMath::Max(0.f, BalanceStrain - 1.35f * ClampedDelta);
		Out.bEngaged = false;
		Out.JostleSide = 0;
		Out.BalanceStrain = FMath::Clamp(BalanceStrain, 0.f, 1.f);
	}

	return Out;
}

void FHurlingJostleState::Reset()
{
	BalanceStrain = 0.f;
	ActiveSide = 0;
	EngagedDuration = 0.f;
	DispossessCooldown = 0.f;
	bEngaged = false;
}

// -------------------------------------------------------------------------------------------------------------------
// FHurlingFeintState (Strike-Feint Dummy: B -> A during shot charge)
// -------------------------------------------------------------------------------------------------------------------

bool FHurlingFeintState::TryTriggerStrikeFeint(
	bool bIsChargingShot,
	const FVector& StickDirWorld,
	const FVector& ActorForward,
	const FVector& ActorRight)
{
	if (!bIsChargingShot || CooldownRemaining > 0.f || bActive)
	{
		return false;
	}

	const FVector RightDir = ActorRight.GetSafeNormal2D();
	const FVector FwdDir = ActorForward.GetSafeNormal2D();
	const double LateralIntent = FVector::DotProduct(StickDirWorld.GetSafeNormal2D(), RightDir);

	if (LateralIntent < -0.15)
	{
		FeintSide = -1;
	}
	else if (LateralIntent > 0.15)
	{
		FeintSide = 1;
	}
	else
	{
		FeintSide = (FeintSide == 1) ? -1 : 1;
	}

	static const FName DummyLeftName(TEXT("Skill_Feint_DummyLeft"));
	static const FName DummyRightName(TEXT("Skill_Feint_DummyRight"));
	SkillId = FeintSide < 0 ? DummyLeftName : DummyRightName;

	BurstDirectionWorld = (RightDir * static_cast<double>(FeintSide) + FwdDir * 0.30).GetSafeNormal2D();
	bActive = true;
	Elapsed = 0.f;
	BurstRemaining = BurstDurationSec;
	DefenderFreezeRemaining = DefenderFreezeDurationSec;
	CooldownRemaining = CooldownDurationSec;
	return true;
}

void FHurlingFeintState::Tick(float DeltaSeconds)
{
	const float ClampedDelta = FMath::Max(DeltaSeconds, 0.f);
	if (bActive)
	{
		Elapsed += ClampedDelta;
	}
	BurstRemaining = FMath::Max(0.f, BurstRemaining - ClampedDelta);
	if (BurstRemaining <= 0.f)
	{
		bActive = false;
	}
	DefenderFreezeRemaining = FMath::Max(0.f, DefenderFreezeRemaining - ClampedDelta);
	CooldownRemaining = FMath::Max(0.f, CooldownRemaining - ClampedDelta);
}

FVector FHurlingFeintState::GetBurstVelocity() const
{
	if (!bActive || BurstRemaining <= 0.f || BurstDurationSec <= UE_KINDA_SMALL_NUMBER)
	{
		return FVector::ZeroVector;
	}
	const float Fraction = FMath::Clamp(BurstRemaining / BurstDurationSec, 0.f, 1.f);
	const float EaseOut = Fraction * (2.f - Fraction);
	return BurstDirectionWorld * static_cast<double>(LateralBurstSpeedCmS * EaseOut);
}

bool FHurlingFeintState::ShouldFreezeDefender(const FVector& CarrierPos, const FVector& DefenderPos) const
{
	if (DefenderFreezeRemaining <= 0.f)
	{
		return false;
	}
	return FVector::DistSquared2D(CarrierPos, DefenderPos) <= FMath::Square(static_cast<double>(DefenderFreezeRadiusCm));
}

void FHurlingFeintState::Reset()
{
	bActive = false;
	FeintSide = 0;
	Elapsed = 0.f;
	BurstRemaining = 0.f;
	DefenderFreezeRemaining = 0.f;
	CooldownRemaining = 0.f;
	BurstDirectionWorld = FVector::ZeroVector;
	SkillId = NAME_None;
}

// -------------------------------------------------------------------------------------------------------------------
// Pure-C++ Automation Tests
// -------------------------------------------------------------------------------------------------------------------

#if WITH_DEV_AUTOMATION_TESTS

#include "HurlingBallWarper.h"
#include "HurlingMotionMatcher.h"
#include "HurlingSkillChooser.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlingKinestheticsCoreTest, "Hurling.Kinesthetics.Core",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlingKinestheticsCoreTest::RunTest(const FString&)
{
	// 1. FHurlingMotionMatcher: trajectory prediction, graceful empty DB, and synthetic 2-clip search.
	{
		FHurlingMotionQuery StraightQuery;
		StraightQuery.BuildPredictedTrajectory(FVector2D(0.0, 600.0), FVector2D(0.0, 600.0), 0.f, 0.f);
		TestTrue(TEXT("Steady forward trajectory predicts 90 cm at 0.15 s"),
			StraightQuery.TrajXY[0].Equals(FVector2D(0.0, 90.0), 0.25));
		TestTrue(TEXT("Steady forward trajectory predicts 210 cm at 0.35 s"),
			StraightQuery.TrajXY[1].Equals(FVector2D(0.0, 210.0), 0.25));
		TestTrue(TEXT("Steady forward trajectory predicts 360 cm at 0.60 s"),
			StraightQuery.TrajXY[2].Equals(FVector2D(0.0, 360.0), 0.25));

		FHurlingMotionQuery CutQuery;
		CutQuery.BuildPredictedTrajectory(FVector2D(0.0, 500.0), FVector2D(500.0, 0.0), 0.f, 150.f);
		TestTrue(TEXT("Right cut trajectory curves increasingly right across horizons"),
			CutQuery.TrajXY[0].X > 0.0 && CutQuery.TrajXY[1].X > CutQuery.TrajXY[0].X && CutQuery.TrajXY[2].X > CutQuery.TrajXY[1].X);
		TestTrue(TEXT("Right cut trajectory turns yaw positively across horizons"),
			CutQuery.TrajYawDeg[0] > 0.f && CutQuery.TrajYawDeg[2] > CutQuery.TrajYawDeg[0]);

		// Graceful empty database behavior.
		FHurlingMotionDatabase EmptyDb;
		FHurlingMotionMatcherState EmptyMatcher;
		TestFalse(TEXT("Empty motion DB reports invalid"), EmptyDb.IsValid());
		TestFalse(TEXT("Advance returns false gracefully on empty DB"), EmptyMatcher.Advance(0.016f, StraightQuery, &EmptyDb));
		TestFalse(TEXT("Empty matcher playback is invalid"), EmptyMatcher.GetPlayback(&EmptyDb).IsValid());

		// Synthetic 2-clip DB: Clip 0 = forward sprint, Clip 1 = sharp right cut.
		TArray<FHurlingMotionClip> SyntheticClips;
		{
			FHurlingMotionClip SprintClip;
			SprintClip.Id = FName(TEXT("MM_Sprint_Fwd"));
			SprintClip.Tag = FName(TEXT("Locomotion"));
			SprintClip.bLoop = true;
			SprintClip.Duration = 0.60f;
			SprintClip.AvgSpeedCmS = 600.f;
			for (int32 Index = 0; Index < 6; ++Index)
			{
				FHurlingMotionFrame Frame;
				Frame.Time = Index * 0.10f;
				Frame.Speed = 600.f;
				Frame.VelLocal = FVector2D(0.0, 600.0);
				Frame.YawRateDegS = 0.f;
				Frame.TrajXY[0] = FVector2D(0.0, 90.0);
				Frame.TrajXY[1] = FVector2D(0.0, 210.0);
				Frame.TrajXY[2] = FVector2D(0.0, 360.0);
				Frame.bContactL = (Index < 3);
				Frame.bContactR = (Index >= 3);
				SprintClip.Frames.Add(Frame);
			}
			SyntheticClips.Add(MoveTemp(SprintClip));

			FHurlingMotionClip CutClip;
			CutClip.Id = FName(TEXT("MM_Cut_Right"));
			CutClip.Tag = FName(TEXT("Cut"));
			CutClip.bLoop = false;
			CutClip.Duration = 0.60f;
			CutClip.AvgSpeedCmS = 500.f;
			CutClip.TurnDeg = 90.f;
			for (int32 Index = 0; Index < 6; ++Index)
			{
				FHurlingMotionFrame Frame;
				Frame.Time = Index * 0.10f;
				Frame.Speed = 500.f;
				Frame.VelLocal = FVector2D(500.0, 0.0);
				Frame.YawRateDegS = 150.f;
				Frame.TrajXY[0] = CutQuery.TrajXY[0];
				Frame.TrajXY[1] = CutQuery.TrajXY[1];
				Frame.TrajXY[2] = CutQuery.TrajXY[2];
				Frame.TrajYawDeg[0] = CutQuery.TrajYawDeg[0];
				Frame.TrajYawDeg[1] = CutQuery.TrajYawDeg[1];
				Frame.TrajYawDeg[2] = CutQuery.TrajYawDeg[2];
				Frame.bContactL = true;
				Frame.bContactR = false;
				CutClip.Frames.Add(Frame);
			}
			SyntheticClips.Add(MoveTemp(CutClip));
		}

		FHurlingMotionDatabase SynthDb;
		SynthDb.LoadFromClips(MoveTemp(SyntheticClips));
		TestTrue(TEXT("Synthetic 2-clip DB is valid"), SynthDb.IsValid());

		FHurlingMotionMatcherState Matcher;
		StraightQuery.DesiredTag = FName(TEXT("Locomotion"));
		TestTrue(TEXT("Matcher selects sprint clip on forward query"), Matcher.Advance(0.016f, StraightQuery, &SynthDb));
		TestEqual(TEXT("Active clip is forward sprint (0)"), Matcher.ActiveClipIndex, 0);
		TestTrue(TEXT("Foot contact L is populated from DB frame"), Matcher.bContactL || Matcher.bContactR);

		// Sharp cut bypasses cooldown and initiates cubic inertialized cross-fade.
		CutQuery.DesiredTag = FName(TEXT("Cut"));
		TestTrue(TEXT("Matcher transitions on sharp right cut"), Matcher.Advance(0.016f, CutQuery, &SynthDb));
		TestEqual(TEXT("Active clip switches to right cut (1)"), Matcher.ActiveClipIndex, 1);
		TestEqual(TEXT("Previous clip retained during cross-fade"), Matcher.PrevClipIndex, 0);
		TestTrue(TEXT("Blend starts at 0 before ramping"), Matcher.BlendAlpha < 0.05f);

		Matcher.Advance(0.09f, CutQuery, &SynthDb);
		TestTrue(TEXT("Cubic cross-fade midpoint is strictly between 0 and 1"),
			Matcher.BlendAlpha > 0.35f && Matcher.BlendAlpha < 0.65f);
		Matcher.Advance(0.12f, CutQuery, &SynthDb);
		TestTrue(TEXT("Cubic cross-fade finishes cleanly after 0.18 s"),
			FMath::IsNearlyEqual(Matcher.BlendAlpha, 1.f, 1e-3f) && Matcher.PrevClipIndex == INDEX_NONE);
		// Verify exact JSON schema parsing against Worker 1A contract.
		const FString SampleMotionJson = TEXT(R"({
			"fps": 30,
			"sample_stride_frames": 2,
			"trajectory_horizons_s": [0.15, 0.35, 0.60],
			"clips": [{
				"id": "MM_Sprint_Fwd",
				"asset_path": "/Game/Ashfield/Hurler/Locomotion/A_MM_Sprint_Fwd",
				"tag": "Locomotion",
				"loop": true,
				"duration_s": 0.60,
				"avg_speed_cm_s": 740.0,
				"turn_deg": 0.0,
				"frames": [{
					"t": 0.0,
					"speed": 740.0,
					"vel_local": [0.0, 740.0],
					"yaw_rate_deg_s": 0.0,
					"traj_xy": [[0.0, 111.0], [0.0, 259.0], [0.0, 444.0]],
					"traj_yaw_deg": [0.0, 0.0, 0.0],
					"foot_l": [10.0, 25.0, 9.0],
					"foot_r": [-10.0, -25.0, 18.0],
					"foot_l_vel": [0.0, 0.0, 0.0],
					"foot_r_vel": [0.0, 420.0, 15.0],
					"contact_l": 1,
					"contact_r": 0
				}]
			}]
		})");
		FHurlingMotionDatabase JsonDb;
		TestTrue(TEXT("Motion DB parses Worker 1A JSON contract"), JsonDb.LoadFromJsonString(SampleMotionJson));
		TestEqual(TEXT("Parsed DB clip count"), JsonDb.GetClips().Num(), 1);
		if (const FHurlingMotionClip* ParsedClip = JsonDb.GetClip(0))
		{
			TestEqual(TEXT("Parsed clip tag"), ParsedClip->Tag, FName(TEXT("Locomotion")));
			TestTrue(TEXT("Parsed contact_l == 1 and contact_r == 0"),
				ParsedClip->Frames.Num() == 1 && ParsedClip->Frames[0].bContactL && !ParsedClip->Frames[0].bContactR);
		}
	}

	// 2. FHurlingInputBuffer: 0.22 s queue, peek, consume, and expiry.
	{
		FHurlingInputBuffer Buffer;
		Buffer.Queue(EBufferedAction::Shot, 10.00);
		TestEqual(TEXT("Peek returns queued Shot within 0.22 s window"), Buffer.Peek(10.15), EBufferedAction::Shot);
		TestFalse(TEXT("Consuming mismatched action leaves Shot buffered"), Buffer.Consume(EBufferedAction::Pass, 10.15));
		TestTrue(TEXT("Consuming Shot succeeds within 0.22 s"), Buffer.Consume(EBufferedAction::Shot, 10.21));
		TestFalse(TEXT("Shot cannot be double-consumed"), Buffer.Consume(EBufferedAction::Shot, 10.21));

		Buffer.Queue(EBufferedAction::Pass, 20.00);
		TestEqual(TEXT("Pass expires cleanly after 0.22 s"), Buffer.Peek(20.23), EBufferedAction::None);
		TestFalse(TEXT("Expired Pass cannot be consumed"), Buffer.Consume(EBufferedAction::Pass, 20.23));

		Buffer.Queue(EBufferedAction::Solo, 30.00);
		Buffer.Clear();
		TestEqual(TEXT("Clear empties input buffer"), Buffer.Peek(30.01), EBufferedAction::None);
	}

	// 3. FHurlingSoloRhythm: parabolic bounce arc (0..22 cm) and ~2.2 Hz tap contacts.
	{
		FHurlingSoloRhythm Solo;
		Solo.Advance(0.016f, 560.f, true);
		TestTrue(TEXT("Solo fires initial tap contact on activation"), Solo.bTapContactThisFrame);
		TestTrue(TEXT("Initial tap height starts at bas (0 cm)"), FMath::IsNearlyZero(Solo.TapHeightCm, 1e-3f));

		float MaxHeightSeen = 0.f;
		int32 ContactsInOneSecond = 1;
		for (int32 Step = 0; Step < 60; ++Step)
		{
			Solo.Advance(1.f / 60.f, 560.f, true);
			MaxHeightSeen = FMath::Max(MaxHeightSeen, Solo.TapHeightCm);
			TestTrue(TEXT("Solo bounce height stays within 0..22 cm"),
				Solo.TapHeightCm >= 0.f && Solo.TapHeightCm <= FHurlingSoloRhythm::MaxPeakHeightCm + 1e-3f);
			if (Solo.bTapContactThisFrame)
			{
				++ContactsInOneSecond;
			}
		}
		TestTrue(TEXT("Solo reaches visible parabolic apex (14..22 cm)"), MaxHeightSeen >= 14.f && MaxHeightSeen <= 22.01f);
		TestTrue(TEXT("Solo triggers ~2.2 Hz rhythmic tap contacts over 1 s"), ContactsInOneSecond >= 2 && ContactsInOneSecond <= 4);

		Solo.Advance(0.016f, 560.f, false);
		TestFalse(TEXT("Deactivating solo resets state cleanly"), Solo.bActive);
	}

	// 4. FHurlingAthleteProfile: all 6 AcceleRATE archetypes differentiated accurately.
	{
		const FHurlingAthleteProfile& Controlled = FHurlingAthleteProfile::ForArchetype(0);
		const FHurlingAthleteProfile& Powerhouse = FHurlingAthleteProfile::ForArchetype(1);
		const FHurlingAthleteProfile& Explosive  = FHurlingAthleteProfile::ForArchetype(2);
		const FHurlingAthleteProfile& Lengthy    = FHurlingAthleteProfile::ForArchetype(3);
		const FHurlingAthleteProfile& Agile      = FHurlingAthleteProfile::ForArchetype(4);
		const FHurlingAthleteProfile& Anchored   = FHurlingAthleteProfile::ForArchetype(5);

		TestEqual(TEXT("Archetype 0 is Controlled"), Controlled.Style, EAthleteAccelerateStyle::Controlled);
		TestTrue(TEXT("Powerhouse has highest balance (1.24)"),
			FMath::IsNearlyEqual(Powerhouse.BalanceScale, 1.24f, 1e-3f) && Powerhouse.BalanceScale > Explosive.BalanceScale);
		TestTrue(TEXT("Explosive has highest accel (1.14) and top speed (1.04)"),
			FMath::IsNearlyEqual(Explosive.AccelScale, 1.14f, 1e-3f) && FMath::IsNearlyEqual(Explosive.TopSpeedScale, 1.04f, 1e-3f));
		TestTrue(TEXT("Agile has highest turn rate (1.15)"),
			FMath::IsNearlyEqual(Agile.TurnScale, 1.15f, 1e-3f) && Agile.TurnScale > Powerhouse.TurnScale);
		TestTrue(TEXT("Lengthy builds stronger acceleration at high speed than at low speed"),
			Lengthy.EffectiveAccelScale(0.9f) > Lengthy.EffectiveAccelScale(0.1f));
		TestTrue(TEXT("Explosive bursts faster off the mark than at top speed"),
			Explosive.EffectiveAccelScale(0.1f) > Explosive.EffectiveAccelScale(0.9f));
		TestTrue(TEXT("Anchored veteran carries 1.20 balance"),
			FMath::IsNearlyEqual(Anchored.BalanceScale, 1.20f, 1e-3f));
		TestEqual(TEXT("Negative archetype index safely clamps to Controlled (0)"),
			FHurlingAthleteProfile::ForArchetype(INDEX_NONE).ArchetypeIndex, 0);
	}

	// 5. HurlingBallWarper: ballistic intercept prediction accuracy and bell-curve reach weight.
	{
		const FVector PlayerPos(0.0, 0.0, 100.0);
		const float GravityZ = -980.f;
		// Construct a ball that arrives at exact point (20, 0, 115) at t = 0.25 s under gravity.
		const double TargetT = 0.25;
		const FVector ExactAtT(20.0, 0.0, 115.0);
		const FVector BallPos(220.0, 0.0, 150.0);
		const FVector BallVel(
			(ExactAtT.X - BallPos.X) / TargetT,
			(ExactAtT.Y - BallPos.Y) / TargetT,
			(ExactAtT.Z - BallPos.Z - 0.5 * GravityZ * TargetT * TargetT) / TargetT);

		FVector PredictedWorld = FVector::ZeroVector;
		float PredictedTime = 0.f;
		const bool bReachable = HurlingBallWarper::PredictBallIntercept(
			BallPos, BallVel, GravityZ, PlayerPos, 95.f, PredictedWorld, PredictedTime);
		TestTrue(TEXT("Incoming ball within reach is predicted as interceptable"), bReachable);
		TestTrue(TEXT("Predicted intercept time is close to exact closest approach (~0.25 s)"),
			FMath::Abs(PredictedTime - 0.25f) < 0.04f);
		const FVector ExactPosAtPredicted = BallPos + BallVel * PredictedTime + FVector(0.0, 0.0, 0.5 * GravityZ * PredictedTime * PredictedTime);
		TestTrue(TEXT("Predicted intercept world point lies exactly on the ballistic parabola"),
			PredictedWorld.Equals(ExactPosAtPredicted, 0.1));
		TestTrue(TEXT("Predicted intercept point is within ReachRadius of player"),
			FVector::Dist(PredictedWorld, PlayerPos) <= 95.0);

		// Out-of-reach high/far ball returns false.
		FVector MissWorld = FVector::ZeroVector;
		float MissTime = 0.f;
		TestFalse(TEXT("Distant ball outside reach returns false"),
			HurlingBallWarper::PredictBallIntercept(FVector(900.0, 0.0, 400.0), FVector(0.0, 0.0, 0.0),
				GravityZ, PlayerPos, 95.f, MissWorld, MissTime));

		TestTrue(TEXT("Reach bell weight peaks at 1.0 at contact_s"),
			FMath::IsNearlyEqual(HurlingBallWarper::EvaluateReachBellWeight(0.32f, 0.32f, 0.16f), 1.f, 1e-4f));
		TestTrue(TEXT("Reach bell weight vanishes outside window"),
			FMath::IsNearlyZero(HurlingBallWarper::EvaluateReachBellWeight(0.55f, 0.32f, 0.16f), 1e-4f));
	}

	// 6. Skill chooser, jostle solver, and strike-feint dummy sanity checks.
	{
		FHurlingSkillLibrary Lib;
		TArray<FHurlingSkillEntry> Skills;
		{
			FHurlingSkillEntry RightStrike;
			RightStrike.Id = FName(TEXT("Strike_Point_Right"));
			RightStrike.Category = FName(TEXT("Strike"));
			RightStrike.Side = FName(TEXT("Right"));
			RightStrike.HeightBand = FName(TEXT("Mid"));
			RightStrike.SpeedMin = 200.f;
			RightStrike.SpeedMax = 700.f;
			RightStrike.AngleDegMin = -10.f;
			RightStrike.AngleDegMax = 90.f;
			RightStrike.ContactTime = 0.28f;
			RightStrike.Tags = {FName(TEXT("Point"))};
			Skills.Add(RightStrike);

			FHurlingSkillEntry LeftStrike = RightStrike;
			LeftStrike.Id = FName(TEXT("Strike_Point_WeakLeft"));
			LeftStrike.Side = FName(TEXT("Left"));
			LeftStrike.AngleDegMin = -90.f;
			LeftStrike.AngleDegMax = 10.f;
			LeftStrike.Tags = {FName(TEXT("Point")), FName(TEXT("WeakSide"))};
			Skills.Add(LeftStrike);
		}
		Lib.LoadFromEntries(MoveTemp(Skills));

		FHurlingSkillQuery WeakQuery;
		WeakQuery.Category = FName(TEXT("Strike"));
		WeakQuery.RelativeAngleDeg = -55.f;
		WeakQuery.BallHeightCm = 110.f;
		WeakQuery.SpeedCmS = 480.f;
		WeakQuery.PreferredTag = FName(TEXT("Point"));
		const FHurlingSkillEntry* Chosen = Lib.ChooseSkill(WeakQuery);
		TestNotNull(TEXT("Skill chooser selects matching weak-side strike"), Chosen);
		if (Chosen)
		{
			TestEqual(TEXT("Weak-side left angle picks Left strike clip"), Chosen->Id, FName(TEXT("Strike_Point_WeakLeft")));
		}

		FHurlingSkillLibrary JsonSkillLib;
		const FString SampleSkillJson = TEXT(R"({
			"skills": [{
				"id": "Skill_Catch_HighRight",
				"asset_path": "/Game/Ashfield/Hurler/Skills/A_Skill_Catch_HighRight",
				"category": "Catch",
				"side": "Right",
				"height_band": "High",
				"speed_min": 0.0,
				"speed_max": 600.0,
				"angle_deg_min": -15.0,
				"angle_deg_max": 90.0,
				"duration_s": 0.72,
				"contact_s": 0.31,
				"toss_s": 0.0,
				"contact_point_mesh": [-18.0, 42.0, 185.0],
				"loop": false,
				"tags": ["Aerial"]
			}]
		})");
		TestTrue(TEXT("Skill library parses Worker 1B JSON contract"), JsonSkillLib.LoadFromJsonString(SampleSkillJson));
		FHurlingSkillQuery HighCatchQuery;
		HighCatchQuery.Category = FName(TEXT("Catch"));
		HighCatchQuery.RelativeAngleDeg = 30.f;
		HighCatchQuery.BallHeightCm = 190.f;
		HighCatchQuery.SpeedCmS = 250.f;
		HighCatchQuery.PreferredTag = FName(TEXT("Aerial"));
		const FHurlingSkillEntry* HighCatch = JsonSkillLib.ChooseSkill(HighCatchQuery);
		TestNotNull(TEXT("Skill library returns parsed HighRight aerial catch"), HighCatch);
		if (HighCatch)
		{
			TestTrue(TEXT("Parsed contact_s and contact_point_mesh match JSON"),
				FMath::IsNearlyEqual(HighCatch->ContactTime, 0.31f, 1e-3f) &&
				HighCatch->ContactPointMesh.Equals(FVector(-18.0, 42.0, 185.0), 0.1));
		}

		FHurlingJostleState Jostle;
		bool bTriggeredDispossess = false;
		int32 RecordedSide = 0;
		for (int32 TickIdx = 0; TickIdx < 60; ++TickIdx)
		{
			const FHurlingJostleOutput Out = Jostle.UpdateJostle(
				0.05f, FVector(0.0, 0.0, 0.0), FVector(500.0, 0.0, 0.0), FVector(1.0, 0.0, 0.0),
				FVector(0.0, 80.0, 0.0), FVector(500.0, 0.0, 0.0), 0.88f, 1.24f, true);
			if (Out.bEngaged && RecordedSide == 0)
			{
				RecordedSide = Out.JostleSide;
			}
			if (Out.bDispossessed)
			{
				bTriggeredDispossess = true;
				break;
			}
		}
		TestEqual(TEXT("Jostle detects defender on carrier right (+1)"), RecordedSide, 1);
		TestTrue(TEXT("Sustained physical mismatch triggers dispossession stagger"), bTriggeredDispossess);

		FHurlingFeintState Feint;
		TestFalse(TEXT("Feint cannot trigger when not charging shot"),
			Feint.TryTriggerStrikeFeint(false, FVector(0.0, -1.0, 0.0), FVector(1.0, 0.0, 0.0), FVector(0.0, 1.0, 0.0)));
		TestTrue(TEXT("Feint triggers during shot charge with left stick"),
			Feint.TryTriggerStrikeFeint(true, FVector(0.0, -1.0, 0.0), FVector(1.0, 0.0, 0.0), FVector(0.0, 1.0, 0.0)));
		TestEqual(TEXT("Left stick selects Skill_Feint_DummyLeft"), Feint.GetSkillId(), FName(TEXT("Skill_Feint_DummyLeft")));
		TestTrue(TEXT("Feint grants immediate lateral burst velocity"), Feint.GetBurstVelocity().Size() > 100.0);
		TestTrue(TEXT("Feint freezes nearby defending AI"), Feint.ShouldFreezeDefender(FVector::ZeroVector, FVector(250.0, 0.0, 0.0)));
		Feint.Tick(0.40f);
		TestFalse(TEXT("Burst ends after 0.38 s"), Feint.IsActive());
		TestTrue(TEXT("Defender freeze persists until 0.42 s"), Feint.IsDefenderFrozen());
		Feint.Tick(0.05f);
		TestFalse(TEXT("Defender freeze ends after 0.42 s"), Feint.IsDefenderFrozen());
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
