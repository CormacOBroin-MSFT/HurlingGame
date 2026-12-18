#if WITH_DEV_AUTOMATION_TESTS

#include "HurlAITuning.h"
#include "HurlHandlingTuning.h"
#include "HurlPassingTuning.h"
#include "HurlingMatch.h"
#include "HurlingPractice.h"
#include "Misc/AutomationTest.h"
#include "Misc/Crc.h"
#include "SliotarPredictor.h"

// Playtest Fixes Plan, Phase 5: the through ball, the lob, the assist levels and their error, exercised exactly as the game
// calls them (UHurlPassingTuning), with flights integrated independently on the live sliotar's drag, damping and wind.
//
// Red run: set HURL_PT5_LEGACY_RED to 1 to send every check through the pre-Phase 5 (09bb0e3) passing path instead.
// On 09bb0e3, Y with the sliotar was a carrier shoulder and LB + A was the plain A pass, so the old path for a "through ball"
// and a "lob" is LinkPass: nominal 19.5 m/s flight time, vacuum gravity compensation, the receiver's live velocity as the
// only lead, no assist levels and the standard Phase 2 error draws.
#ifndef HURL_PT5_LEGACY_RED
#define HURL_PT5_LEGACY_RED 0
#endif

namespace HurlPassPTModel
{
	constexpr double PassTestGravityZ = -980.0;
	/** Sliotar height at hurley contact for a pass from the hand (cm). */
	constexpr double PassContactHeightCm = 130.0;
	/** A receiver's actor origin above the turf, and LinkPass's catch target above it (cm). */
	constexpr double ReceiverOriginZ = HurlingPractice::CapsuleHalfHeight + 2.0;
	constexpr double LinkPassCatchOffsetCm = 26.0;
	/** ContestFlight's standing catch sphere: radius and centre above the receiver's origin (cm). */
	constexpr double StandingCatchRadiusCm = 108.0;
	constexpr double StandingCatchCentreCm = 26.0;
	/** A representative point on the match wind clock (s): a crosswind of about 5.6 m/s. */
	constexpr double PassTestWindClockSec = 731.0;
	constexpr float PassTestSprintCmS = 770.f;
	/** Defender reading a pass: reaction from the strike, then a chase at this speed (cm/s). */
	constexpr double DefenderReactSec = .30;
	constexpr double DefenderChaseCmS = 700.0;
	/** In stride: the receiver never drops below this fraction of his run speed and turns no more than this (degrees). */
	constexpr double StrideMaxTurnDeg = 60.0;

	int32 PassMixSeed(int32 Seed, uint32 Stream)
	{
		return static_cast<int32>(FCrc::MemCrc32(&Seed, sizeof(Seed), Stream));
	}

	FHurlPassFlightEnv LiveEnv()
	{
		FHurlPassFlightEnv Env;
		Env.GravityZ = PassTestGravityZ;
		Env.Wind = HurlingPractice::WindAccelerationAt(PassTestWindClockSec);
		return Env;
	}

	FVector Flat(const FVector& V)
	{
		return FVector(V.X, V.Y, 0.0);
	}

	double AzimuthDeg(const FVector& V)
	{
		return FMath::RadiansToDegrees(FMath::Atan2(V.Y, V.X));
	}

	double LoftOf(const FVector& V)
	{
		return FMath::RadiansToDegrees(FMath::Atan2(V.Z, Flat(V).Size()));
	}

	/** Independent integration of the live sliotar (the same physics AHurlingSliotar applies, not the code under test). */
	struct FBallFlight
	{
		FVector Pos;
		FVector Vel;
		double Time = 0.0;
		FVector Wind;

		FBallFlight(const FVector& InPos, const FVector& InVel, const FVector& InWind) : Pos(InPos), Vel(InVel), Wind(InWind) {}

		void Step(double Dt)
		{
			const FSliotarPredictorParams Live;
			const double Speed = Vel.Size();
			Vel += (FVector(0.0, 0.0, PassTestGravityZ) - Live.QuadraticDragCm * Speed * Vel - Live.LinearDamping * Vel + Wind) * Dt;
			Pos += Vel * Dt;
			Time += Dt;
		}

		void AdvanceTo(double Seconds)
		{
			const FSliotarPredictorParams Live;
			while (Time < Seconds)
			{
				Step(FMath::Min(Live.StepSeconds, Seconds - Time));
			}
		}
	};

	/** First descending crossing of a height on the independent flight. */
	bool DescendThrough(const FVector& Origin, const FVector& Velocity, const FVector& Wind, double HeightCm, FVector& OutPoint, double& OutSec)
	{
		const FSliotarPredictorParams Live;
		FBallFlight Ball(Origin, Velocity, Wind);
		while (Ball.Time < 6.0 && Ball.Pos.Z > HurlingPractice::BallRadius - 1.0)
		{
			const FVector Prev = Ball.Pos;
			Ball.Step(Live.StepSeconds);
			if (Ball.Vel.Z <= 0.0 && Prev.Z >= HeightCm && Ball.Pos.Z < HeightCm)
			{
				const double Alpha = (Prev.Z - HeightCm) / (Prev.Z - Ball.Pos.Z);
				OutPoint = FMath::Lerp(Prev, Ball.Pos, Alpha);
				OutSec = Ball.Time - (1.0 - Alpha) * Live.StepSeconds;
				return true;
			}
		}
		return false;
	}

	/** A pass as launched: velocity, where it was aimed and when, and the run it leads. */
	struct FPassLaunch
	{
		bool bPass = false;
		FVector Velocity = FVector::ZeroVector;
		FVector Target = FVector::ZeroVector;
		double FlightSec = 0.0;
		FVector LeadRun = FVector::ZeroVector;
		double LeadLagSec = 0.0;
	};

	/** The A pass (LinkPass), unchanged by Phase 5: nominal-speed flight time, vacuum gravity compensation, live-velocity lead. */
	FPassLaunch StandardPass(const FVector& Origin, const FVector& ReceiverPos, const FVector& ReceiverVel)
	{
		const UHurlAITuning& AI = UHurlAITuning::GetDefault();
		FPassLaunch Out;
		Out.bPass = true;
		Out.FlightSec = FMath::Clamp(FVector::Dist2D(Origin, ReceiverPos) / AI.HurleyPassNominalSpeedCmS, AI.PassFlightMinSec, AI.PassFlightMaxSec);
		Out.LeadRun = Flat(ReceiverVel);
		Out.Target = FVector(ReceiverPos.X, ReceiverPos.Y, ReceiverOriginZ + LinkPassCatchOffsetCm) + Out.LeadRun * Out.FlightSec;
		Out.Velocity = (Out.Target - Origin) / Out.FlightSec;
		Out.Velocity.Z -= .5 * PassTestGravityZ * Out.FlightSec;
		return Out;
	}

	FPassLaunch ThroughBall(EHurlPassAssist Assist, const FVector& Origin, const FVector& Stick, float Power, const FVector* ReceiverPos,
		const FVector& ReceiverVel, const FHurlPassFlightEnv& Env)
	{
#if HURL_PT5_LEGACY_RED
		// 09bb0e3: no through ball and no assist levels; the nearest old equivalent is the A pass to the same receiver.
		(void)Assist; (void)Stick; (void)Power; (void)Env;
		return ReceiverPos ? StandardPass(Origin, *ReceiverPos, ReceiverVel) : FPassLaunch();
#else
		const UHurlPassingTuning& P = UHurlPassingTuning::GetDefault();
		FPassLaunch Out;
		FHurlPassRunner Runner;
		if (ReceiverPos)
		{
			Runner = P.MakeThroughRunner(*ReceiverPos, ReceiverVel, Origin, 1.0, PassTestSprintCmS);
		}
		const FHurlPassSolution Sol = P.SolveThroughBall(Assist, Origin, Stick, Power, ReceiverPos ? &Runner : nullptr, Env);
		Out.bPass = Sol.bValid;
		Out.Velocity = Sol.Velocity;
		Out.Target = Sol.Target;
		Out.FlightSec = Sol.FlightSec;
		Out.LeadRun = Runner.RunVelocity;
		Out.LeadLagSec = Runner.StartLagSec;
		return Out;
#endif
	}

	FPassLaunch Lob(const FVector& Origin, const FVector& ReceiverPos, const FVector& ReceiverVel, const FHurlPassFlightEnv& Env)
	{
#if HURL_PT5_LEGACY_RED
		// 09bb0e3: LB + A was the A pass.
		(void)Env;
		return StandardPass(Origin, ReceiverPos, ReceiverVel);
#else
		const UHurlPassingTuning& P = UHurlPassingTuning::GetDefault();
		const FHurlPassRunner Runner = P.MakeLobRunner(ReceiverPos, ReceiverVel, PassTestSprintCmS);
		const FHurlPassSolution Sol = P.SolveLobLead(Origin, Runner, Env);
		FPassLaunch Out;
		Out.bPass = Sol.bValid;
		Out.Velocity = Sol.Velocity;
		Out.Target = Sol.Target;
		Out.FlightSec = Sol.FlightSec;
		Out.LeadRun = Runner.RunVelocity;
		return Out;
#endif
	}

	FHurlPassErrorSample KindError(EHurlPassKind Kind, const FHurlPassErrorContext& Ctx, const FHurlAIDifficultyPreset& Preset, FRandomStream& Rng)
	{
		const UHurlAITuning& AI = UHurlAITuning::GetDefault();
#if HURL_PT5_LEGACY_RED
		// 09bb0e3: every pass, whatever the button, went through the standard Phase 2 draw.
		(void)Kind;
		return AI.SamplePassError(Ctx, Preset, Rng);
#else
		return UHurlPassingTuning::GetDefault().SampleError(Kind, Ctx, Preset, AI, Rng);
#endif
	}

	FVector WithError(const FVector& Velocity, const FHurlPassErrorSample& Error)
	{
		return UHurlPassingTuning::ApplyError(Velocity, Error, UHurlAITuning::GetDefault());
	}

	const FHurlAIDifficultyPreset& ClubPreset()
	{
		return UHurlAITuning::GetDefault().GetPreset(HurlingMatch::EDifficulty::Club);
	}

	FVector Bearing(double Degrees)
	{
		const double Rad = FMath::DegreesToRadians(Degrees);
		return FVector(FMath::Cos(Rad), FMath::Sin(Rad), 0.0);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPassPT_ThroughBallLead, "HurlingGame.PT.Pass.ThroughBallLead",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlPassPT_ThroughBallLead::RunTest(const FString&)
{
	using namespace HurlPassPTModel;
	const UHurlPassingTuning& P = UHurlPassingTuning::GetDefault();
	const FHurlPassFlightEnv Env = LiveEnv();
	const FVector Origin(-2000.0, 0.0, PassContactHeightCm);
	const double Speeds[] = {0.0, 300.0, 500.0, 700.0};
	const double Distances[] = {1200.0, 2000.0, 3000.0, 4000.0};
	const double Bearings[] = {-35.0, 0.0, 35.0};
	const double RunHeadings[] = {-50.0, 0.0, 50.0};
	int32 Cases = 0;
	int32 LeadOk = 0;
	int32 ArriveOk = 0;
	int32 Monotonic = 0;
	int32 MonotonicCases = 0;
	double WorstLeadCm = 0.0;
	double WorstMissCm = 0.0;
	for (const double Distance : Distances)
	{
		for (const double BearingDeg : Bearings)
		{
			for (const double HeadingDeg : RunHeadings)
			{
				double PreviousLead = -1.0;
				bool bIncreasing = true;
				for (const double Speed : Speeds)
				{
					++Cases;
					const FVector Pos = FVector(Origin.X, Origin.Y, ReceiverOriginZ) + Bearing(BearingDeg) * Distance;
					const FVector Vel = Bearing(HeadingDeg) * Speed;
					const FPassLaunch Launch = ThroughBall(EHurlPassAssist::Assisted, Origin, Bearing(BearingDeg), 0.f, &Pos, Vel, Env);
					if (!Launch.bPass)
					{
						continue;
					}
					// The run the lead must follow: a running receiver keeps his run; a standing one starts one between the
					// pass line and the attack, at the start-run speed, after the start lag.
					FVector Run = Vel;
					double Lag = 0.0;
					if (Speed < P.RunningMinSpeedCmS)
					{
						Run = FMath::Lerp(Bearing(BearingDeg), FVector::ForwardVector, static_cast<double>(P.StartRunForwardBlend)).GetSafeNormal2D()
							* static_cast<double>(P.StartRunSpeedCmS);
						Lag = P.StartRunLagSec;
					}
					const FVector Expected = Flat(Pos) + Run * FMath::Max(0.0, Launch.FlightSec - Lag);
					const double LeadErr = FVector::Dist2D(Expected, Launch.Target);
					WorstLeadCm = FMath::Max(WorstLeadCm, LeadErr);
					LeadOk += LeadErr <= 2.0 ? 1 : 0;
					// The ball really reaches the meet point, at catch height, when the receiver does.
					FBallFlight Ball(Origin, Launch.Velocity, Env.Wind);
					Ball.AdvanceTo(Launch.FlightSec);
					const double Miss = FVector::Dist2D(Ball.Pos, Expected);
					const double HeightErr = FMath::Abs(Ball.Pos.Z - P.CatchHeightCm);
					WorstMissCm = FMath::Max(WorstMissCm, FMath::Max(Miss, HeightErr));
					ArriveOk += Miss <= 20.0 && HeightErr <= 20.0 ? 1 : 0;
					const double LeadCm = FVector::Dist2D(Launch.Target, Pos);
					bIncreasing &= PreviousLead < 0.0 || Speed < P.RunningMinSpeedCmS || LeadCm > PreviousLead;
					PreviousLead = Speed < P.RunningMinSpeedCmS ? -1.0 : LeadCm;
					if (Distance == 2000.0 && BearingDeg == 0.0 && HeadingDeg == 0.0)
					{
						UE_LOG(LogTemp, Display, TEXT("[PT5] ThroughBallLead: 20 m receiver at %.1f m/s -> lead %.2f m, flight %.3f s, launch %.2f m/s at %.1f deg, ball at meet %.1f cm off, %.1f cm high"),
							Speed / 100.0, LeadCm / 100.0, Launch.FlightSec, Launch.Velocity.Size() / 100.0, LoftOf(Launch.Velocity), Miss, Ball.Pos.Z);
					}
				}
				++MonotonicCases;
				Monotonic += bIncreasing ? 1 : 0;
			}
		}
	}
	UE_LOG(LogTemp, Display, TEXT("[PT5] ThroughBallLead: %d cases, lead = run x flight in %d (worst %.1f cm), ball meets the runner in %d (worst %.1f cm)"),
		Cases, LeadOk, WorstLeadCm, ArriveOk, WorstMissCm);
	TestEqual(TEXT("The meet point is the receiver's run x the ball's travel time (continued or started run)"), LeadOk, Cases);
	TestEqual(TEXT("On the live drag, damping and wind the ball arrives at the meet point at catch height when the receiver does"), ArriveOk, Cases);
	TestEqual(TEXT("A faster run gets a longer lead"), Monotonic, MonotonicCases);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPassPT_InStrideModel, "HurlingGame.PT.Pass.InStrideModel",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlPassPT_InStrideModel::RunTest(const FString&)
{
	using namespace HurlPassPTModel;
	const UHurlPassingTuning& P = UHurlPassingTuning::GetDefault();
	const FHurlPassFlightEnv Env = LiveEnv();
	const FVector Origin(-2000.0, 0.0, PassContactHeightCm);
	FRandomStream Scenario(PassMixSeed(5501, 1));
	FRandomStream Rng(PassMixSeed(5501, 2));
	constexpr int32 Trials = 2000;
	int32 InStride = 0;
	int32 Mishits = 0;
	for (int32 Trial = 0; Trial < Trials; ++Trial)
	{
		const double Distance = Scenario.FRandRange(1000.f, 3500.f);
		const double BearingDeg = Scenario.FRandRange(-60.f, 60.f);
		const double Speed = Scenario.FRandRange(300.f, 750.f);
		const double HeadingDeg = BearingDeg + Scenario.FRandRange(-60.f, 60.f);
		const FVector Pos = FVector(Origin.X, Origin.Y, ReceiverOriginZ) + Bearing(BearingDeg) * Distance;
		const FVector Vel = Bearing(HeadingDeg) * Speed;
		const FPassLaunch Launch = ThroughBall(EHurlPassAssist::Assisted, Origin, Bearing(BearingDeg), 0.f, &Pos, Vel, Env);
		FHurlPassErrorContext Ctx;
		Ctx.DistanceCm = static_cast<float>(FVector::Dist2D(Origin, Launch.Target));
		Ctx.NearestOpponentCm = 2000.f;
		Ctx.bIsHuman = true;
		const FHurlPassErrorSample Error = KindError(EHurlPassKind::Through, Ctx, ClubPreset(), Rng);
		Mishits += Error.bMishit ? 1 : 0;
		const FVector Struck = WithError(Launch.Velocity, Error);
#if HURL_PT5_LEGACY_RED
		// The old receiver holds his run; he takes it in stride only if it passes through his catch on that line.
		bool bCaught = false;
		FBallFlight Ball(Origin, Struck, Env.Wind);
		while (!bCaught && Ball.Time < 4.0 && Ball.Pos.Z > HurlingPractice::BallRadius)
		{
			Ball.Step(FSliotarPredictorParams().StepSeconds);
			const FVector Hands = Pos + Vel * Ball.Time + FVector(0.0, 0.0, StandingCatchCentreCm);
			bCaught = Ball.Pos.Z <= HurlingPractice::StandingCatchCeilingZ && FVector::Dist(Ball.Pos, Hands) <= StandingCatchRadiusCm;
		}
		InStride += bCaught ? 1 : 0;
#else
		FHurlPassRunner Runner = P.MakeThroughRunner(Pos, Vel, Origin, 1.0, PassTestSprintCmS);
		const FHurlPassMeet Meet = P.PlanReceiverMeet(Origin, Struck, Runner, Env);
		const double Planned = Runner.RunVelocity.Size2D();
		const double Turn = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(Meet.RunDir, Runner.RunVelocity.GetSafeNormal2D()), -1.0, 1.0)));
		const bool bStride = Meet.bValid && Meet.bReachable && Turn <= StrideMaxTurnDeg
			&& Meet.RunSpeedCmS >= Planned * P.RunMinSpeedFrac && Meet.RunSpeedCmS <= PassTestSprintCmS
			&& Meet.MeetPoint.Z >= P.CatchBandMinCm && Meet.MeetPoint.Z <= P.CatchBandMaxCm;
		InStride += bStride ? 1 : 0;
#endif
	}
	const double Rate = 100.0 * InStride / Trials;
	UE_LOG(LogTemp, Display, TEXT("[PT5] InStrideModel: %d seeded Assisted through balls (Club human error, 10-35 m, runs 3-7.5 m/s): %d in stride (%.1f%%), %d mishits"),
		Trials, InStride, Rate, Mishits);
	TestTrue(FString::Printf(TEXT("Assisted through balls to a running receiver in open space are met in stride >= 80%% (%.1f%%)"), Rate), Rate >= 80.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPassPT_AssistLevels, "HurlingGame.PT.Pass.AssistLevels",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlPassPT_AssistLevels::RunTest(const FString&)
{
	using namespace HurlPassPTModel;
	const UHurlPassingTuning& P = UHurlPassingTuning::GetDefault();
	const FHurlPassFlightEnv Env = LiveEnv();
	const FVector Origin(-2000.0, 0.0, PassContactHeightCm);
	const FVector RunnerPos(-600.0, -900.0, ReceiverOriginZ);
	const FVector RunnerVel(650.0, 0.0, 0.0);
	const FVector StandingPos(-1000.0, 800.0, ReceiverOriginZ);
	const FVector Stick = Flat(RunnerPos - Origin).GetSafeNormal2D().RotateAngleAxis(20.0, FVector::UpVector);

#if !HURL_PT5_LEGACY_RED
	// Target lock (Assisted / Semi) follows the stick and prefers a runner.
	const TOptional<double> RunnerScore = P.ScoreThroughBallCandidate(Origin, Stick, RunnerPos, RunnerVel, 1.0, 1200.0);
	const TOptional<double> StandingScore = P.ScoreThroughBallCandidate(Origin, Stick, StandingPos, FVector::ZeroVector, 1.0, 1200.0);
	TestTrue(TEXT("With the stick near the runner the lock takes the runner"), RunnerScore.IsSet() && (!StandingScore || *RunnerScore > *StandingScore));
	const FVector StickAtStanding = Flat(StandingPos - Origin).GetSafeNormal2D();
	const TOptional<double> RunnerScore2 = P.ScoreThroughBallCandidate(Origin, StickAtStanding, RunnerPos, RunnerVel, 1.0, 1200.0);
	const TOptional<double> StandingScore2 = P.ScoreThroughBallCandidate(Origin, StickAtStanding, StandingPos, FVector::ZeroVector, 1.0, 1200.0);
	TestTrue(TEXT("Point the stick at the other teammate and the lock moves to him"), StandingScore2.IsSet() && (!RunnerScore2 || *StandingScore2 > *RunnerScore2));
	// Hold power curve.
	TestTrue(TEXT("Through-ball meter: empty on a tap, full after the full hold, ease-out"),
		P.ThroughChargeFromHeldSeconds(0.0) == 0.f && FMath::IsNearlyEqual(P.ThroughChargeFromHeldSeconds(P.ThroughChargeTimeToFullSec), 1.f)
		&& P.ThroughChargeFromHeldSeconds(.5 * P.ThroughChargeTimeToFullSec) > .5f);
#endif

	const auto Range = [&Origin, &Env](const FPassLaunch& Launch)
	{
		FVector Drop;
		double Sec = 0.0;
		DescendThrough(Origin, Launch.Velocity, Env.Wind, UHurlPassingTuning::GetDefault().CatchHeightCm, Drop, Sec);
		return FVector::Dist2D(Origin, Drop);
	};
	const FPassLaunch AssistedTap = ThroughBall(EHurlPassAssist::Assisted, Origin, Stick, .1f, &RunnerPos, RunnerVel, Env);
	const FPassLaunch AssistedFull = ThroughBall(EHurlPassAssist::Assisted, Origin, Stick, 1.f, &RunnerPos, RunnerVel, Env);
	const FPassLaunch SemiTap = ThroughBall(EHurlPassAssist::Semi, Origin, Stick, .1f, &RunnerPos, RunnerVel, Env);
	const FPassLaunch SemiMid = ThroughBall(EHurlPassAssist::Semi, Origin, Stick, .5f, &RunnerPos, RunnerVel, Env);
	const FPassLaunch SemiFull = ThroughBall(EHurlPassAssist::Semi, Origin, Stick, 1.f, &RunnerPos, RunnerVel, Env);
	const FPassLaunch ManualMid = ThroughBall(EHurlPassAssist::Manual, Origin, Stick, .5f, &RunnerPos, RunnerVel, Env);
	const FPassLaunch ManualAlone = ThroughBall(EHurlPassAssist::Manual, Origin, Stick, .5f, nullptr, FVector::ZeroVector, Env);
	const FPassLaunch ManualTap = ThroughBall(EHurlPassAssist::Manual, Origin, Stick, .1f, &RunnerPos, RunnerVel, Env);
	const FPassLaunch ManualFull = ThroughBall(EHurlPassAssist::Manual, Origin, Stick, 1.f, &RunnerPos, RunnerVel, Env);
	const double StickAz = AzimuthDeg(Stick);
	const double AssistedAz = AzimuthDeg(AssistedTap.Velocity);
	UE_LOG(LogTemp, Display, TEXT("[PT5] AssistLevels: stick %.1f deg; Assisted %.1f deg, %.1f m (tap) / %.1f m (full hold); Semi %.1f deg, %.1f / %.1f / %.1f m (tap / half / full); Manual %.2f deg, %.1f / %.1f / %.1f m"),
		StickAz, AssistedAz, Range(AssistedTap) / 100.0, Range(AssistedFull) / 100.0, AzimuthDeg(SemiMid.Velocity),
		Range(SemiTap) / 100.0, Range(SemiMid) / 100.0, Range(SemiFull) / 100.0, AzimuthDeg(ManualMid.Velocity),
		Range(ManualTap) / 100.0, Range(ManualMid) / 100.0, Range(ManualFull) / 100.0);
	TestTrue(TEXT("Assisted locks onto the runner and leads him, not the raw stick"), FMath::Abs(FMath::FindDeltaAngleDegrees(StickAz, AssistedAz)) > 5.0);
	TestTrue(TEXT("Assisted solves the power for the runner: a tap and a full hold play the same ball"),
		AssistedTap.Velocity.Equals(AssistedFull.Velocity, 1.0));
	TestTrue(TEXT("Semi takes the assisted direction"),
		FMath::Abs(FMath::FindDeltaAngleDegrees(AssistedAz, AzimuthDeg(SemiMid.Velocity))) < .05
		&& FMath::Abs(FMath::FindDeltaAngleDegrees(AssistedAz, AzimuthDeg(SemiTap.Velocity))) < .05);
	TestTrue(TEXT("Semi takes the power from the hold: a tap falls 4 m short of the lead and a full hold carries 4 m past it"),
		Range(SemiTap) + 400.0 < Range(AssistedTap) && Range(SemiFull) > Range(AssistedTap) + 400.0 && Range(SemiTap) < Range(SemiMid));
	TestTrue(TEXT("Manual plays exactly along the stick, with no target lock"),
		FMath::Abs(FMath::FindDeltaAngleDegrees(StickAz, AzimuthDeg(ManualMid.Velocity))) < .01
		&& ManualMid.Velocity.Equals(ManualAlone.Velocity, .01));
	TestTrue(TEXT("Manual takes the power from the hold"), Range(ManualTap) + 400.0 < Range(ManualMid) && Range(ManualMid) + 400.0 < Range(ManualFull));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPassPT_LobLaunch, "HurlingGame.PT.Pass.LobLaunch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlPassPT_LobLaunch::RunTest(const FString&)
{
	using namespace HurlPassPTModel;
	const UHurlPassingTuning& P = UHurlPassingTuning::GetDefault();
	const FHurlPassFlightEnv Env = LiveEnv();
	const FVector Origin(-2000.0, 0.0, PassContactHeightCm);
	const double Distances[] = {800.0, 1500.0, 2500.0, 3500.0, 4500.0};
	int32 LoftOk = 0;
	int32 SlowerOk = 0;
	int32 DropOk = 0;
	int32 OverOk = 0;
	int32 ContestOk = 0;
	for (const double Distance : Distances)
	{
		const FVector Pos(Origin.X + Distance, 0.0, ReceiverOriginZ);
		const FPassLaunch LobPass = Lob(Origin, Pos, FVector::ZeroVector, Env);
		const FPassLaunch Standard = StandardPass(Origin, Pos, FVector::ZeroVector);
		const double Loft = LoftOf(LobPass.Velocity);
		const double LobFlat = Flat(LobPass.Velocity).Size();
		const double StdFlat = Flat(Standard.Velocity).Size();
		FVector Drop;
		double DropSec = 0.0;
		const bool bDrops = DescendThrough(Origin, LobPass.Velocity, Env.Wind, P.CatchHeightCm, Drop, DropSec);
		FVector StdDrop;
		double StdSec = 0.0;
		DescendThrough(Origin, Standard.Velocity, Env.Wind, P.CatchHeightCm, StdDrop, StdSec);
		// Height halfway: a guarding defender's block reaches about 2.4 m and a high-field leap 2.6 m.
		FBallFlight Half(Origin, LobPass.Velocity, Env.Wind);
		Half.AdvanceTo(.5 * DropSec);
		const double MidHeight = Half.Pos.Z;
		// A defender who reacts at the strike and chases at full pace covers this much before the ball comes down.
		const double LobReach = FMath::Max(0.0, DropSec - DefenderReactSec) * DefenderChaseCmS;
		const double StdReach = FMath::Max(0.0, StdSec - DefenderReactSec) * DefenderChaseCmS;
		LoftOk += Loft >= 40.0 - .05 && Loft <= 55.0 + .05 ? 1 : 0;
		SlowerOk += LobFlat < StdFlat ? 1 : 0;
		DropOk += bDrops && FVector::Dist2D(Drop, Pos) <= 40.0 ? 1 : 0;
		OverOk += MidHeight >= 300.0 ? 1 : 0;
		ContestOk += LobReach >= StdReach + 300.0 ? 1 : 0;
		UE_LOG(LogTemp, Display, TEXT("[PT5] LobLaunch: %.0f m lob %.1f deg, %.2f m/s flat (A pass %.1f deg, %.2f m/s), flight %.2f s vs %.2f s, mid-flight %.2f m, drop %.0f cm off, defender reach %.1f m vs %.1f m"),
			Distance / 100.0, Loft, LobFlat / 100.0, LoftOf(Standard.Velocity), StdFlat / 100.0, DropSec, StdSec, MidHeight / 100.0,
			bDrops ? FVector::Dist2D(Drop, Pos) : -1.0, LobReach / 100.0, StdReach / 100.0);
	}
	const int32 Count = UE_ARRAY_COUNT(Distances);
	TestEqual(TEXT("The lob launches at 40-55 degrees"), LoftOk, Count);
	TestEqual(TEXT("The lob is slower across the ground than an A pass over the same distance"), SlowerOk, Count);
	TestEqual(TEXT("The lob drops onto a standing receiver"), DropOk, Count);
	TestEqual(TEXT("The lob passes over a guarding or leaping defender halfway (>= 3 m)"), OverOk, Count);
	TestEqual(TEXT("Its longer flight lets a defender 3 m further away reach the drop"), ContestOk, Count);

	// Leading a running receiver: the drop is where his run takes him by the time it comes down.
	const FVector RunnerPos(Origin.X + 2500.0, -300.0, ReceiverOriginZ);
	const FVector RunnerVel(0.0, 450.0, 0.0);
	const FPassLaunch Led = Lob(Origin, RunnerPos, RunnerVel, Env);
	FVector LedDrop;
	double LedSec = 0.0;
	DescendThrough(Origin, Led.Velocity, Env.Wind, P.CatchHeightCm, LedDrop, LedSec);
	const FVector Arrives = Flat(RunnerPos) + Flat(RunnerVel) * LedSec;
	UE_LOG(LogTemp, Display, TEXT("[PT5] LobLaunch: 25 m lob to a 4.5 m/s runner drops %.0f cm from where he arrives (lead %.1f m)"),
		FVector::Dist2D(LedDrop, Arrives), FVector::Dist2D(LedDrop, RunnerPos) / 100.0);
	TestTrue(TEXT("A lob to a running receiver drops onto his run"), FVector::Dist2D(LedDrop, Arrives) <= 40.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHurlPassPT_ErrorModel, "HurlingGame.PT.Pass.ErrorModel",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FHurlPassPT_ErrorModel::RunTest(const FString&)
{
	using namespace HurlPassPTModel;
	const UHurlAITuning& AI = UHurlAITuning::GetDefault();
	const UHurlPassingTuning& P = UHurlPassingTuning::GetDefault();
	const FHurlAIDifficultyPreset* Presets[] = {&ClubPreset(), &AI.GetPreset(HurlingMatch::EDifficulty::Amateur)};
	FRandomStream Rng(PassMixSeed(77, 3));
	int32 Contexts = 0;
	int32 ThroughLarger = 0;
	int32 LobNotSmaller = 0;
	int32 HumanBounded = 0;
	int32 HumanCases = 0;
	int32 FixedDraws = 0;
	int32 Draws = 0;
	for (const FHurlAIDifficultyPreset* Preset : Presets)
	{
		for (const bool bHuman : {true, false})
		{
			for (const float Distance : {1000.f, 2500.f, 4000.f})
			{
				for (const float Opponent : {2000.f, 250.f})
				{
					for (const bool bWeak : {false, true})
					{
						FHurlPassErrorContext Ctx;
						Ctx.DistanceCm = Distance;
						Ctx.NearestOpponentCm = Opponent;
						Ctx.bIsHuman = bHuman;
						Ctx.bWeakSide = bWeak;
						const FHurlPassErrorSample Standard = AI.ComputePassErrorSigmas(Ctx, *Preset);
						const FRandomStream Before = Rng;
						const FHurlPassErrorSample Through = KindError(EHurlPassKind::Through, Ctx, *Preset, Rng);
						FRandomStream Reference = Before;
						for (int32 Draw = 0; Draw < UHurlPassingTuning::ErrorDrawsPerPass; ++Draw)
						{
							Reference.GetFraction();
						}
						FixedDraws += Reference.GetCurrentSeed() == Rng.GetCurrentSeed() ? 1 : 0;
						++Draws;
						const FHurlPassErrorSample LobError = KindError(EHurlPassKind::Lob, Ctx, *Preset, Rng);
						++Contexts;
						ThroughLarger += Through.DirectionSigmaDeg > Standard.DirectionSigmaDeg && Through.PowerSigmaFrac > Standard.PowerSigmaFrac ? 1 : 0;
						LobNotSmaller += LobError.DirectionSigmaDeg >= Standard.DirectionSigmaDeg ? 1 : 0;
						if (bHuman)
						{
							++HumanCases;
							HumanBounded += Through.DirectionSigmaDeg <= AI.HumanAssistMaxDirSigmaDeg * P.ThroughSigmaScale + 1.e-4f
								&& Through.PowerSigmaFrac <= AI.HumanAssistMaxPowerSigmaFrac * P.ThroughSigmaScale + 1.e-5f ? 1 : 0;
						}
					}
				}
			}
		}
	}
	// Club human at 25 m, open play: the numbers players feel.
	FHurlPassErrorContext Club25;
	Club25.DistanceCm = 2500.f;
	Club25.NearestOpponentCm = 2000.f;
	Club25.bIsHuman = true;
	FRandomStream Probe(PassMixSeed(78, 3));
	const FHurlPassErrorSample StdClub = AI.ComputePassErrorSigmas(Club25, ClubPreset());
	const FHurlPassErrorSample ThroughClub = KindError(EHurlPassKind::Through, Club25, ClubPreset(), Probe);
	const FHurlPassErrorSample LobClub = KindError(EHurlPassKind::Lob, Club25, ClubPreset(), Probe);
	FHurlPassErrorContext Club25Ai = Club25;
	Club25Ai.bIsHuman = false;
	const FHurlPassErrorSample StdAi = AI.ComputePassErrorSigmas(Club25Ai, ClubPreset());
	const FHurlPassErrorSample ThroughAi = KindError(EHurlPassKind::Through, Club25Ai, ClubPreset(), Probe);
	UE_LOG(LogTemp, Display, TEXT("[PT5] ErrorModel: Club 25 m open, human: standard %.2f deg / %.1f%%, through %.2f deg / %.1f%%, lob %.2f deg / %.1f%%; AI: standard %.2f deg, through %.2f deg"),
		StdClub.DirectionSigmaDeg, 100.f * StdClub.PowerSigmaFrac, ThroughClub.DirectionSigmaDeg, 100.f * ThroughClub.PowerSigmaFrac,
		LobClub.DirectionSigmaDeg, 100.f * LobClub.PowerSigmaFrac, StdAi.DirectionSigmaDeg, ThroughAi.DirectionSigmaDeg);
	TestEqual(TEXT("Through balls carry a larger direction and power sigma than standard passes (AI and human)"), ThroughLarger, Contexts);
	TestEqual(TEXT("Lobs are never more accurate than standard passes"), LobNotSmaller, Contexts);
	TestEqual(TEXT("Human through-ball error stays bounded by the Phase 2 assist caps (times the through-ball scale)"), HumanBounded, HumanCases);
	TestEqual(TEXT("Every through-ball draw consumes the same number of draws from the match stream"), FixedDraws, Draws);

	// The Phase 3 strike-from-the-solo scale stacks on the through-ball scale.
	FHurlPassErrorContext Solo = Club25;
	Solo.SigmaScale = UHurlHandlingTuning::GetDefault().ComputeSoloStrikeErrorScale(ClubPreset().SkillFactor);
	FRandomStream SoloRng(PassMixSeed(79, 3));
	const FHurlPassErrorSample ThroughSolo = KindError(EHurlPassKind::Through, Solo, ClubPreset(), SoloRng);
	const float Expected = StdClub.DirectionSigmaDeg * Solo.SigmaScale * P.ThroughSigmaScale;
	TestTrue(FString::Printf(TEXT("Off the solo the through-ball sigma is standard x solo x through (%.3f vs %.3f deg)"), ThroughSolo.DirectionSigmaDeg, Expected),
		FMath::IsNearlyEqual(ThroughSolo.DirectionSigmaDeg, Expected, 1.e-3f));

	// Seeded and replayable, with the declared spread.
	FRandomStream A(PassMixSeed(80, 3));
	FRandomStream B(PassMixSeed(80, 3));
	bool bReplay = true;
	double SumSq = 0.0;
	int32 Clean = 0;
	constexpr int32 Samples = 4000;
	for (int32 Index = 0; Index < Samples; ++Index)
	{
		const FHurlPassErrorSample SA = KindError(EHurlPassKind::Through, Club25Ai, ClubPreset(), A);
		const FHurlPassErrorSample SB = KindError(EHurlPassKind::Through, Club25Ai, ClubPreset(), B);
		bReplay &= SA.DirectionErrorDeg == SB.DirectionErrorDeg && SA.PowerMultiplier == SB.PowerMultiplier && SA.bMishit == SB.bMishit;
		if (!SA.bMishit)
		{
			SumSq += FMath::Square(static_cast<double>(SA.DirectionErrorDeg));
			++Clean;
		}
	}
	const double Spread = FMath::Sqrt(SumSq / FMath::Max(Clean, 1));
	UE_LOG(LogTemp, Display, TEXT("[PT5] ErrorModel: %d seeded AI through balls at 25 m: measured direction spread %.2f deg vs sigma %.2f deg"),
		Samples, Spread, ThroughAi.DirectionSigmaDeg);
	TestTrue(TEXT("The same seed replays the same through-ball errors"), bReplay);
	TestTrue(FString::Printf(TEXT("Measured spread matches the through-ball sigma (%.2f vs %.2f deg)"), Spread, ThroughAi.DirectionSigmaDeg),
		FMath::Abs(Spread - ThroughAi.DirectionSigmaDeg) <= .06 * ThroughAi.DirectionSigmaDeg);
	return true;
}

#endif
