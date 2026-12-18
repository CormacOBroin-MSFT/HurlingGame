#if WITH_DEV_AUTOMATION_TESTS

#include "HurlAITuning.h"
#include "HurlHandlingTuning.h"
#include "HurlStrikeTuning.h"
#include "HurlingMatch.h"
#include "HurlingPractice.h"
#include "Misc/AutomationTest.h"
#include "Misc/Crc.h"
#include "SliotarPredictor.h"

// Playtest Fixes Plan, Phase 4: the strike, scoring and goalkeeper models (UHurlStrikeTuning), exercised exactly as the
// game calls them, with flights integrated on the same drag/damping/wind model as the live sliotar.

namespace
{
	using namespace HurlingPractice;

	constexpr double StrikeTestGravityZ = -980.0;
	/** Measured height of the sliotar at hurley contact: a strike from the hand, and the AI's driven goal strike (cm). */
	constexpr double ContactHeightCm = 132.0;
	constexpr double GoalContactHeightCm = 97.0;
	/** Sliotar restitution and the share of ground speed it keeps through a bounce (live physical material). */
	constexpr double TurfRestitution = .48;
	constexpr double TurfBounceRetention = .85;
	/** Match keeper cover: he sets 18% of the ball's lateral offset across his line. */
	constexpr double KeeperCoverFactor = .18;
	/** A well-placed corner: 70% of the way from the centre to the post, inside it by about a metre. */
	constexpr double WellPlacedWidthFrac = .70;
	/** Longest match half the wind clock runs through (s). */
	constexpr double WindClockSec = 2100.0;
	constexpr double UnpressuredCm = 2000.0;
	constexpr double PressuredCm = 100.0;

	/** Independent, well-mixed seed per stream (raw neighbouring seeds give correlated first draws). */
	int32 MixSeed(int32 Seed, uint32 Stream)
	{
		return static_cast<int32>(FCrc::MemCrc32(&Seed, sizeof(Seed), Stream));
	}

	float ClubSkill()
	{
		return UHurlAITuning::GetDefault().GetPreset(HurlingMatch::EDifficulty::Club).SkillFactor;
	}

	FSliotarPredictorParams FlightParams(const FVector& Wind)
	{
		FSliotarPredictorParams Params;
		Params.HorizonSeconds = 6.0;
		Params.GravityZ = StrikeTestGravityZ;
		Params.PreferredAttackEnd = 1.0;
		Params.WindAcceleration = Wind;
		return Params;
	}

	enum class EShotOutcome : uint8 { Goal, Saved, Point, Wide, Short };

	struct FShotRecord
	{
		EShotOutcome Outcome = EShotOutcome::Short;
		float SaveChance = 0.f;
	};

	/**
	 * Integrates a goal attempt (gravity, quadratic drag, linear damping, wind, turf bounces) to the keeper's plane,
	 * lets the keeper model decide it there, and otherwise follows it to the goal line.
	 */
	FShotRecord FlyGoalAttempt(const UHurlStrikeTuning& T, const FVector& Origin, const FVector& Velocity, const FVector& Wind,
		double KeeperY, float KeeperSkill, FRandomStream& Rng)
	{
		const FSliotarPredictorParams Params = FlightParams(Wind);
		const double PlaneX = KeeperLine - T.KeeperPlaneOffsetCm;
		const double Dt = Params.StepSeconds;
		FVector Pos = Origin;
		FVector Vel = Velocity;
		bool bKeeperRead = false;
		FShotRecord Out;
		for (double Time = 0.0; Time < Params.HorizonSeconds; Time += Dt)
		{
			const FVector Prev = Pos;
			const double Speed = Vel.Size();
			Vel += (FVector(0, 0, Params.GravityZ) - Params.QuadraticDragCm * Speed * Vel - Params.LinearDamping * Vel + Wind) * Dt;
			Pos += Vel * Dt;
			if (Pos.Z < BallRadius && Vel.Z < 0.0)
			{
				Pos.Z = BallRadius;
				Vel = FVector(Vel.X * TurfBounceRetention, Vel.Y * TurfBounceRetention, -Vel.Z * TurfRestitution);
			}
			if (!bKeeperRead && Prev.X < PlaneX && Pos.X >= PlaneX)
			{
				bKeeperRead = true;
				const double Alpha = (PlaneX - Prev.X) / (Pos.X - Prev.X);
				const FVector Hit = FMath::Lerp(Prev, Pos, Alpha);
				if (FMath::Abs(Hit.Y) <= GoalHalfWidth + T.KeeperOutsidePostCm)
				{
					FHurlKeeperSaveInput Read;
					Read.KeeperSkill = KeeperSkill;
					Read.ArrivalSec = static_cast<float>(Time + Alpha * Dt);
					Read.LateralCm = static_cast<float>(FMath::Abs(Hit.Y - KeeperY));
					Read.HeightCm = static_cast<float>(Hit.Z);
					Read.SpeedMS = static_cast<float>(Vel.Size() / 100.0);
					Out.SaveChance = T.EvaluateKeeperSave(Read).SaveChance;
					if (Rng.GetFraction() < Out.SaveChance)
					{
						Out.Outcome = EShotOutcome::Saved;
						return Out;
					}
				}
			}
			if (Prev.X < GoalLine && Pos.X >= GoalLine)
			{
				const FVector Cross = FMath::Lerp(Prev, Pos, (GoalLine - Prev.X) / (Pos.X - Prev.X));
				const ESliotarPredictedOutcome Line = FSliotarPredictor::ClassifyEndLineCrossing(Cross);
				Out.Outcome = Line == ESliotarPredictedOutcome::GoalCandidate ? EShotOutcome::Goal
					: Line == ESliotarPredictedOutcome::PointCandidate ? EShotOutcome::Point : EShotOutcome::Wide;
				return Out;
			}
		}
		return Out;
	}

	FHurlStrikeErrorContext ShotContext(EHurlStrikeKind Kind, double DistanceCm, double NearestCm, float Charge, float Skill)
	{
		FHurlStrikeErrorContext Ctx;
		Ctx.Kind = Kind;
		Ctx.DistanceCm = static_cast<float>(DistanceCm);
		Ctx.NearestOpponentCm = static_cast<float>(NearestCm);
		Ctx.Charge = Charge;
		Ctx.SkillFactor = Skill;
		return Ctx;
	}

	enum class EPointOutcome : uint8 { Scored, Wide, Short };

	/** An unpressured or pressured AI point attempt from a random spot in a distance band. */
	EPointOutcome AIPointAttempt(const UHurlStrikeTuning& T, double MinM, double MaxM, double NearestCm, float Skill,
		FRandomStream& Spot, FRandomStream& Match)
	{
		const double Distance = 100.0 * Spot.FRandRange(MinM, MaxM);
		const double Angle = FMath::DegreesToRadians(Spot.FRandRange(-30.0, 30.0));
		const FVector Wind = WindAccelerationAt(Spot.FRandRange(0.0, WindClockSec));
		const FVector Origin(GoalLine - Distance * FMath::Cos(Angle), Distance * FMath::Sin(Angle), ContactHeightCm);
		const FVector Target(GoalLine, 0.0, 0.0);
		FHurlStrikeLaunchInput In;
		In.Kind = EHurlStrikeKind::Point;
		In.Origin = Origin;
		In.GravityZ = StrikeTestGravityZ;
		In.Direction = (Target - Origin).GetSafeNormal2D();
		In.Power = T.SolveAIPointPower(Origin, In.Direction, 1.0, EStrikeStance::Planted, StrikeTestGravityZ);
		In.Direction = T.CompensateWind(In, Target, Wind, Skill);
		const FHurlStrikeErrorSample Error = T.SampleStrikeError(
			ShotContext(EHurlStrikeKind::Point, FVector::Dist2D(Origin, Target), NearestCm, In.Power, Skill), Match);
		In.DirectionErrorDeg = Error.DirectionErrorDeg;
		In.ElevationErrorDeg = Error.ElevationErrorDeg;
		In.PowerMultiplier = Error.PowerMultiplier;
		const FSliotarFlightPrediction Flight = FSliotarPredictor::Simulate(Origin, T.ComputeLaunch(In).Velocity, 0.0, FlightParams(Wind));
		if (!Flight.bCrossesEndLine)
		{
			return EPointOutcome::Short;
		}
		return Flight.Outcome == ESliotarPredictedOutcome::PointCandidate ? EPointOutcome::Scored : EPointOutcome::Wide;
	}

	struct FBandResult
	{
		double Scored = 0.0;
		double Wide = 0.0;
		double Short = 0.0;
	};

	FBandResult PointBand(const UHurlStrikeTuning& T, double MinM, double MaxM, double NearestCm, int32 Shots, int32 Seed)
	{
		FRandomStream Spot(MixSeed(Seed, 1));
		FRandomStream Match(MixSeed(Seed, 2));
		FBandResult Result;
		for (int32 Index = 0; Index < Shots; ++Index)
		{
			const EPointOutcome Outcome = AIPointAttempt(T, MinM, MaxM, NearestCm, ClubSkill(), Spot, Match);
			(Outcome == EPointOutcome::Scored ? Result.Scored : Outcome == EPointOutcome::Wide ? Result.Wide : Result.Short) += 100.0 / Shots;
		}
		return Result;
	}

	double PointBandRate(const UHurlStrikeTuning& T, double MinM, double MaxM, double NearestCm, int32 Shots, int32 Seed)
	{
		return PointBand(T, MinM, MaxM, NearestCm, Shots, Seed).Scored;
	}

	enum class EPlacement : uint8 { AI, LowCorner, HighCorner, AtKeeper };

	struct FKeeperSpot
	{
		const TCHAR* Name;
		FVector2D Origin;
		EPlacement Placement;
		float Power;
	};

	struct FSpotResult
	{
		int32 Goals = 0;
		int32 Saves = 0;
		int32 Wides = 0;
		double MeanSaveChance = 0.0;
		double Rate(int32 Shots) const { return 100.0 * Goals / Shots; }
	};

	FSpotResult ShootAtKeeper(const UHurlStrikeTuning& T, const FKeeperSpot& Spot, int32 Shots, int32 Seed)
	{
		FRandomStream Match(MixSeed(Seed, 3));
		FRandomStream Clock(MixSeed(Seed, 4));
		const float Skill = ClubSkill();
		const FVector Origin(Spot.Origin.X, Spot.Origin.Y, GoalContactHeightCm);
		const double KeeperY = Spot.Origin.Y * KeeperCoverFactor;
		FSpotResult Result;
		for (int32 Index = 0; Index < Shots; ++Index)
		{
			FVector2D Target(KeeperY, T.AIGoalMidTargetHeightCm);
			const double CornerY = (Match.GetFraction() < .5f ? -1.0 : 1.0) * WellPlacedWidthFrac * GoalHalfWidth;
			switch (Spot.Placement)
			{
			case EPlacement::AI: Target = T.ChooseAIGoalTarget(KeeperY, Skill, FVector::Dist2D(Origin, FVector(GoalLine, 0.0, 0.0)), Match); break;
			case EPlacement::LowCorner: Target = FVector2D(CornerY, T.GoalLowTargetHeightCm); break;
			case EPlacement::HighCorner: Target = FVector2D(CornerY, T.GoalHighTargetHeightCm); break;
			default: break;
			}
			const FVector Aim(GoalLine, Target.X, 0.0);
			FHurlStrikeLaunchInput In;
			In.Kind = EHurlStrikeKind::Goal;
			In.Origin = Origin;
			In.GravityZ = StrikeTestGravityZ;
			In.Power = Spot.Power;
			In.GoalTargetHeightCm = Target.Y;
			In.Direction = (Aim - Origin).GetSafeNormal2D();
			const FHurlStrikeErrorSample Error = T.SampleStrikeError(
				ShotContext(EHurlStrikeKind::Goal, FVector::Dist2D(Origin, Aim), UnpressuredCm, Spot.Power, Skill), Match);
			In.DirectionErrorDeg = Error.DirectionErrorDeg;
			In.ElevationErrorDeg = Error.ElevationErrorDeg;
			In.PowerMultiplier = Error.PowerMultiplier;
			const FShotRecord Shot = FlyGoalAttempt(T, Origin, T.ComputeLaunch(In).Velocity,
				WindAccelerationAt(Clock.FRandRange(0.0, WindClockSec)), KeeperY, Skill, Match);
			Result.Goals += Shot.Outcome == EShotOutcome::Goal ? 1 : 0;
			Result.Saves += Shot.Outcome == EShotOutcome::Saved ? 1 : 0;
			Result.Wides += Shot.Outcome == EShotOutcome::Wide || Shot.Outcome == EShotOutcome::Point || Shot.Outcome == EShotOutcome::Short ? 1 : 0;
			Result.MeanSaveChance += Shot.SaveChance / Shots;
		}
		return Result;
	}

	FVector2D InFront(double Metres, double LateralMetres = 0.0)
	{
		return FVector2D(GoalLine - 100.0 * Metres, 100.0 * LateralMetres);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlStrikePT_PowerCurve, "HurlingGame.PT.Strike.PowerCurve",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlStrikePT_PowerCurve::RunTest(const FString&)
{
	const UHurlStrikeTuning& T = UHurlStrikeTuning::GetDefault();
	double FullAt = -1.0;
	float Previous = -1.f;
	bool bRises = true;
	for (int32 Ms = 0; Ms <= 1000; ++Ms)
	{
		const float Charge = T.ChargeFromHeldSeconds(Ms / 1000.0);
		bRises &= Charge >= Previous;
		Previous = Charge;
		if (FullAt < 0.0 && Charge >= .999f)
		{
			FullAt = Ms / 1000.0;
		}
	}
	AddInfo(FString::Printf(TEXT("[PT4] PowerCurve: meter reaches 100%% after %.3f s (ChargeTimeToFullSec %.2f s, exponent %.2f); 90%% after %.3f s"),
		FullAt, T.ChargeTimeToFullSec, T.ChargeCurveExponent,
		T.ChargeTimeToFullSec * (1.0 - FMath::Pow(1.0 - T.OverchargeStart, 1.0 / T.ChargeCurveExponent))));
	TestTrue(FString::Printf(TEXT("Charge time to 100%% is 0.6-0.8 s (%.3f s)"), FullAt), FullAt >= .6 && FullAt <= .8);
	TestTrue(TEXT("The meter never falls while the button is held"), bRises && T.ChargeFromHeldSeconds(5.0) == 1.f);

	bool bFlatBelow = true;
	for (const float Charge : {0.f, .3f, .6f, .85f, .9f})
	{
		bFlatBelow &= FMath::IsNearlyEqual(T.ComputeOverchargeSigmaScale(Charge), 1.f);
	}
	TestTrue(TEXT("Error does not depend on charge up to 90%"), bFlatBelow);
	FHurlStrikeErrorContext Ctx = ShotContext(EHurlStrikeKind::Point, 4000.0, UnpressuredCm, .85f, ClubSkill());
	const FHurlStrikeErrorSample Clean = T.ComputeStrikeSigmas(Ctx);
	Ctx.Charge = .95f;
	const FHurlStrikeErrorSample Hot = T.ComputeStrikeSigmas(Ctx);
	Ctx.Charge = 1.f;
	const FHurlStrikeErrorSample Full = T.ComputeStrikeSigmas(Ctx);
	AddInfo(FString::Printf(TEXT("[PT4] Overcharge: 40 m point direction sigma %.2f deg at 85%%, %.2f deg at 95%%, %.2f deg at 100%%"),
		Clean.DirectionSigmaDeg, Hot.DirectionSigmaDeg, Full.DirectionSigmaDeg));
	TestTrue(TEXT("Above 90% charge the aim error rises"), Clean.DirectionSigmaDeg > 0.f
		&& Hot.DirectionSigmaDeg > Clean.DirectionSigmaDeg && Full.DirectionSigmaDeg > Hot.DirectionSigmaDeg
		&& Full.ElevationSigmaDeg > Clean.ElevationSigmaDeg && Full.PowerSigmaFrac > Clean.PowerSigmaFrac);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlStrikePT_LaunchModel, "HurlingGame.PT.Strike.LaunchModel",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlStrikePT_LaunchModel::RunTest(const FString&)
{
	const UHurlStrikeTuning& T = UHurlStrikeTuning::GetDefault();
	FHurlStrikeLaunchInput Long;
	Long.Origin = FVector(-4000.0, 0.0, ContactHeightCm);
	Long.GravityZ = StrikeTestGravityZ;
	const auto LoftFor = [&T](FHurlStrikeLaunchInput In, float Stick)
	{
		In.LoftInput = Stick;
		return T.ComputeLaunch(In).LoftDeg;
	};
	const double Neutral = LoftFor(Long, 0.f);
	const double Up = LoftFor(Long, 1.f);
	const double Down = LoftFor(Long, -1.f);
	FHurlStrikeLaunchInput Close = Long;
	Close.Origin = FVector(GoalLine - 2000.0, 0.0, ContactHeightCm);
	const double ClosePoint = LoftFor(Close, 0.f);
	Close.Kind = EHurlStrikeKind::Goal;
	const double GoalNeutral = LoftFor(Close, 0.f);
	const double GoalHigh = LoftFor(Close, 1.f);
	const double GoalLow = LoftFor(Close, -1.f);
	FHurlStrikeLaunchInput Running = Long;
	Running.Stance = EStrikeStance::Running;
	AddInfo(FString::Printf(TEXT("[PT4] Launch angles: long point %.1f deg (RS up %.1f, RS down %.1f), on the run %.1f; 20 m point %.1f, goal %.1f (RS up %.1f, RS down %.1f)"),
		Neutral, Up, Down, LoftFor(Running, 0.f), ClosePoint, GoalNeutral, GoalHigh, GoalLow));
	TestTrue(TEXT("Right stick up lofts and down drives a point"), Up >= Neutral + 4.0 && Down <= Neutral - 4.0);
	TestTrue(TEXT("Strike type sets the base angle: a goal attempt is driven far flatter than a point"), GoalNeutral <= ClosePoint - 5.0);
	TestTrue(TEXT("The stick moves a goal attempt between the low and top corners"), GoalHigh > GoalNeutral && GoalLow < GoalNeutral);
	TestTrue(TEXT("A long planted point uses a steeper carry angle than a strike on the run"), Neutral > LoftFor(Running, 0.f));

	// Full, clean, planted strike on the default sliotar physics (drag, damping, no wind), at the neutral loft and the best loft.
	const auto CarryM = [&T](const FHurlStrikeLaunchInput& In)
	{
		FSliotarPredictorParams Params = FlightParams(FVector::ZeroVector);
		Params.PreferredAttackEnd = 0.0;
		const FSliotarFlightPrediction Flight = FSliotarPredictor::Simulate(In.Origin, T.ComputeLaunch(In).Velocity, 0.0, Params);
		return Flight.bHasGroundLanding ? Flight.HorizontalDistanceCm / 100.0 : 0.0;
	};
	const double NeutralCarry = CarryM(Long);
	double BestCarry = 0.0;
	float BestStick = 0.f;
	for (int32 Step = -10; Step <= 10; ++Step)
	{
		FHurlStrikeLaunchInput Try = Long;
		Try.LoftInput = Step / 10.f;
		const double Carry = CarryM(Try);
		if (Carry > BestCarry)
		{
			BestCarry = Carry;
			BestStick = Try.LoftInput;
		}
	}
	FHurlStrikeLaunchInput Best = Long;
	Best.LoftInput = BestStick;
	AddInfo(FString::Printf(TEXT("[PT4] Predicted full clean carry: %.1f m at %.1f deg (neutral), best %.1f m at %.1f deg; launch %.1f m/s"),
		NeutralCarry, Neutral, BestCarry, T.ComputeLaunch(Best).LoftDeg, T.ComputeLaunch(Long).SpeedCmS / 100.0));
	TestTrue(FString::Printf(TEXT("A full clean strike carries 90-100 m at the optimal loft (%.1f m)"), BestCarry), BestCarry >= 90.0 && BestCarry <= 100.0);
	TestTrue(FString::Printf(TEXT("The neutral long loft is within 3 m of the optimal carry (%.1f m)"), NeutralCarry), NeutralCarry >= BestCarry - 3.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlStrikePT_ScoringBands, "HurlingGame.PT.Strike.ScoringBands",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlStrikePT_ScoringBands::RunTest(const FString&)
{
	const UHurlStrikeTuning& T = UHurlStrikeTuning::GetDefault();
	struct FBand
	{
		const TCHAR* Name;
		double MinM;
		double MaxM;
		double TargetMin;
		double TargetMax;
	};
	const FBand Bands[] = {
		{TEXT("< 21 m"), 10.0, 21.0, 85.0, 90.0},
		{TEXT("21-45 m"), 21.0, 45.0, 70.0, 80.0},
		{TEXT("45-65 m"), 45.0, 65.0, 50.0, 65.0},
		{TEXT("65-80 m"), 65.0, 80.0, 25.0, 40.0},
	};
	constexpr int32 Shots = 3000;
	AddInfo(FString::Printf(TEXT("[PT4] Scoring bands: %d AI point attempts per band, Club skill %.2f, planted, from within 30 deg of centre, live wind"),
		Shots, ClubSkill()));
	int32 Seed = 4400;
	for (const FBand& Band : Bands)
	{
		const FBandResult CleanBand = PointBand(T, Band.MinM, Band.MaxM, UnpressuredCm, Shots, Seed);
		const FBandResult PressedBand = PointBand(T, Band.MinM, Band.MaxM, PressuredCm, Shots, Seed);
		const double Clean = CleanBand.Scored;
		const double Pressed = PressedBand.Scored;
		const double Ratio = Pressed / FMath::Max(Clean, 1.0);
		AddInfo(FString::Printf(TEXT("[PT4] %-8s unpressured %5.1f%% (target %.0f-%.0f%%; wide %.1f%%, short %.1f%%)   pressured %5.1f%% (wide %.1f%%, short %.1f%%)   ratio %.2f"),
			Band.Name, Clean, Band.TargetMin, Band.TargetMax, CleanBand.Wide, CleanBand.Short, Pressed, PressedBand.Wide, PressedBand.Short, Ratio));
		TestTrue(FString::Printf(TEXT("%s unpressured point success %.1f%% is within %.0f-%.0f%%"), Band.Name, Clean, Band.TargetMin, Band.TargetMax),
			Clean >= Band.TargetMin && Clean <= Band.TargetMax);
		TestTrue(FString::Printf(TEXT("%s pressure roughly halves success (%.1f%% -> %.1f%%, ratio %.2f)"), Band.Name, Clean, Pressed, Ratio),
			Ratio >= .38 && Ratio <= .65);
		Seed += 101;
	}
	TestEqual(TEXT("The seeded strike streams replay bit for bit"),
		PointBandRate(T, 45.0, 65.0, UnpressuredCm, 200, 99), PointBandRate(T, 45.0, 65.0, UnpressuredCm, 200, 99));

	// Every error term widens the strike; the solo penalty (x1.2-1.3) stacks on top; the human assist stays bounded.
	const auto LateralCm = [&T](const FHurlStrikeErrorContext& Ctx)
	{
		return FMath::Tan(FMath::DegreesToRadians(T.ComputeStrikeSigmas(Ctx).DirectionSigmaDeg)) * Ctx.DistanceCm;
	};
	const FHurlStrikeErrorContext Base = ShotContext(EHurlStrikeKind::Point, 3500.0, UnpressuredCm, .8f, ClubSkill());
	const float BaseSigma = T.ComputeStrikeSigmas(Base).DirectionSigmaDeg;
	FHurlStrikeErrorContext Far = Base; Far.DistanceCm = 6000.f;
	FHurlStrikeErrorContext Pressed = Base; Pressed.NearestOpponentCm = static_cast<float>(PressuredCm);
	FHurlStrikeErrorContext Running = Base; Running.StrikerSpeedCmS = 700.f;
	FHurlStrikeErrorContext Weak = Base; Weak.bWeakSide = true;
	FHurlStrikeErrorContext Tired = Base; Tired.Stamina = 0.f;
	FHurlStrikeErrorContext Solo = Base; Solo.SigmaScale = UHurlHandlingTuning::GetDefault().ComputeSoloStrikeErrorScale(ClubSkill());
	FHurlStrikeErrorContext Human = Far; Human.bIsHuman = true;
	FHurlStrikeErrorContext Elite = Base; Elite.SkillFactor = 1.f;
	AddInfo(FString::Printf(TEXT("[PT4] 35 m point lateral miss sigma: base %.0f cm, 60 m %.0f, pressured %.0f, running %.0f, weak side %.0f, exhausted %.0f, off the solo %.0f, All-Star skill %.0f"),
		LateralCm(Base), LateralCm(Far), LateralCm(Pressed), LateralCm(Running), LateralCm(Weak), LateralCm(Tired), LateralCm(Solo), LateralCm(Elite)));
	TestTrue(TEXT("Aim error widens with distance, pressure, running speed, weak side and fatigue, and narrows with skill"), BaseSigma > 0.f
		&& LateralCm(Far) > LateralCm(Base) && LateralCm(Pressed) > LateralCm(Base) && LateralCm(Running) > LateralCm(Base)
		&& LateralCm(Weak) > LateralCm(Base) && LateralCm(Tired) > LateralCm(Base) && LateralCm(Elite) < LateralCm(Base));
	const double SoloRatio = LateralCm(Solo) / LateralCm(Base);
	TestTrue(FString::Printf(TEXT("The strike-from-the-solo penalty stacks on the strike model (x%.2f)"), SoloRatio),
		SoloRatio >= 1.19 && SoloRatio <= 1.31);
	const FHurlStrikeErrorSample HumanSigma = T.ComputeStrikeSigmas(Human);
	TestTrue(TEXT("The human gets the same model with a bounded assist"),
		HumanSigma.DirectionSigmaDeg < T.ComputeStrikeSigmas(Far).DirectionSigmaDeg && HumanSigma.DirectionSigmaDeg <= T.HumanMaxDirectionSigmaDeg
		&& HumanSigma.PowerSigmaFrac <= T.HumanMaxPowerSigmaFrac && HumanSigma.DirectionSigmaDeg > 0.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlStrikePT_KeeperSpots, "HurlingGame.PT.Strike.KeeperSpots",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FHurlStrikePT_KeeperSpots::RunTest(const FString&)
{
	const UHurlStrikeTuning& T = UHurlStrikeTuning::GetDefault();
	const UHurlAITuning& AI = UHurlAITuning::GetDefault();
	float PreviousReaction = 1.f;
	bool bReactionInBand = true;
	FString Reactions;
	for (const HurlingMatch::EDifficulty Difficulty : {HurlingMatch::EDifficulty::Amateur, HurlingMatch::EDifficulty::Club,
		HurlingMatch::EDifficulty::InterCounty, HurlingMatch::EDifficulty::AllStar})
	{
		const FHurlAIDifficultyPreset& Preset = AI.GetPreset(Difficulty);
		const float Reaction = T.ComputeKeeperReactionSec(Preset.SkillFactor);
		bReactionInBand &= Reaction >= .2f - UE_KINDA_SMALL_NUMBER && Reaction <= .35f + UE_KINDA_SMALL_NUMBER && Reaction < PreviousReaction;
		PreviousReaction = Reaction;
		Reactions += FString::Printf(TEXT(" %s %.3f s;"), *Preset.PresetName.ToString(), Reaction);
	}
	AddInfo(FString::Printf(TEXT("[PT4] Keeper reaction by skill:%s full stretch %.0f cm from body dimensions"), *Reactions,
		T.KeeperHeightCm * (T.ShoulderHalfWidthFrac + T.ArmLengthFrac + T.DiveExtensionFrac) + T.HurleyReachCm));
	TestTrue(TEXT("Keeper reaction is 0.2-0.35 s and quicker with skill"), bReactionInBand
		&& FMath::IsNearlyEqual(T.ComputeKeeperReactionSec(0.f), T.KeeperReactionSlowSec) && FMath::IsNearlyEqual(T.ComputeKeeperReactionSec(1.f), T.KeeperReactionFastSec));

	// Reach comes from the body; a ball outside it cannot be saved, and a fast ball is harder to hold than a slow one.
	FHurlKeeperSaveInput Far;
	Far.KeeperSkill = ClubSkill();
	Far.ArrivalSec = .35f;
	Far.LateralCm = static_cast<float>(GoalHalfWidth - 2.0 * BallRadius);
	Far.HeightCm = 30.f;
	Far.SpeedMS = 36.f;
	FHurlKeeperSaveInput Body = Far;
	Body.LateralCm = 20.f;
	Body.HeightCm = 100.f;
	FHurlKeeperSaveInput SoftBody = Body;
	SoftBody.SpeedMS = 18.f;
	TestTrue(TEXT("A low corner from close range is out of the keeper's reach"), T.EvaluateKeeperSave(Far).SaveChance == 0.f);
	TestTrue(TEXT("Shot speed decides how often a ball at the body is held"),
		T.EvaluateKeeperSave(SoftBody).SaveChance > T.EvaluateKeeperSave(Body).SaveChance && T.EvaluateKeeperSave(Body).SaveChance > .5f);

	const FKeeperSpot Spots[] = {
		{TEXT("13 m central, hard, AI placement"), InFront(13.0), EPlacement::AI, AI.GoalShotPower},
		{TEXT("13 m central, hard, low corners"), InFront(13.0), EPlacement::LowCorner, AI.GoalShotPower},
		{TEXT("13 m central, hard, high corners"), InFront(13.0), EPlacement::HighCorner, AI.GoalShotPower},
		{TEXT("13 m central, hard, at the keeper"), InFront(13.0), EPlacement::AtKeeper, AI.GoalShotPower},
		{TEXT("13 m central, soft, AI placement"), InFront(13.0), EPlacement::AI, .5f},
		{TEXT("11 m angled (6 m off centre), hard, AI"), InFront(11.0, 6.0), EPlacement::AI, AI.GoalShotPower},
		{TEXT("20 m central, hard, AI placement"), InFront(20.0), EPlacement::AI, AI.GoalShotPower},
		{TEXT("20 m central, hard, low corners"), InFront(20.0), EPlacement::LowCorner, AI.GoalShotPower},
	};
	constexpr int32 Shots = 200;
	TArray<double> Rates;
	int32 Seed = 9100;
	AddInfo(FString::Printf(TEXT("[PT4] Keeper spots: %d shots per spot, Club striker and keeper (skill %.2f), unpressured"), Shots, ClubSkill()));
	for (const FKeeperSpot& Spot : Spots)
	{
		const FSpotResult Result = ShootAtKeeper(T, Spot, Shots, Seed);
		Rates.Add(Result.Rate(Shots));
		AddInfo(FString::Printf(TEXT("[PT4] %-40s goals %3d (%5.1f%%)  saved %3d  missed %3d  mean save chance %.2f"),
			Spot.Name, Result.Goals, Result.Rate(Shots), Result.Saves, Result.Wides, Result.MeanSaveChance));
		Seed += 31;
	}
	TestTrue(FString::Printf(TEXT("An unpressured 13 m central hard shot scores about 50-65%% (%.1f%%)"), Rates[0]),
		Rates[0] >= 50.0 && Rates[0] <= 65.0);
	TestTrue(FString::Printf(TEXT("Low corners convert clearly better (%.1f%% vs %.1f%%)"), Rates[1], Rates[0]), Rates[1] >= Rates[0] + 10.0);
	TestTrue(FString::Printf(TEXT("High corners are beatable too (%.1f%%)"), Rates[2]), Rates[2] >= Rates[0]);
	TestTrue(FString::Printf(TEXT("A shot at the keeper is mostly saved (%.1f%%)"), Rates[3]), Rates[3] <= Rates[0] - 15.0);
	TestTrue(FString::Printf(TEXT("A softer strike is saved more often (%.1f%% vs %.1f%%)"), Rates[4], Rates[0]), Rates[4] < Rates[0]);
	TestEqual(TEXT("The seeded save rolls replay bit for bit"), ShootAtKeeper(T, Spots[0], 50, 7).Goals, ShootAtKeeper(T, Spots[0], 50, 7).Goals);
	return true;
}

#endif
