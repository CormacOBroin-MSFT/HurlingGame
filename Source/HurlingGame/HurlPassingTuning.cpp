#include "HurlPassingTuning.h"

#include "HurlingGame.h"
#include "HurlingPractice.h"
#include "Misc/PackageName.h"
#include "SliotarPredictor.h"

#if WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Engine.h"
#include "UObject/SavePackage.h"
#endif

namespace
{
	constexpr const TCHAR* PassingTuningPkg = TEXT("/Game/Ashfield/Data/DA_HurlPassingTuning");
	constexpr const TCHAR* PassingTuningObj = TEXT("/Game/Ashfield/Data/DA_HurlPassingTuning.DA_HurlPassingTuning");
	/** A launch refinement stops once the flight passes this close to its target (cm). */
	constexpr double HitToleranceCm = .5;
	/** The lead fixed point is settled once the flight time moves less than this between iterations (s). */
	constexpr double LeadToleranceSec = 1.e-4;
	/** Mishit draws split like UHurlAITuning::SamplePassError: a coin for the side and kind, half-to-full underhit skew. */
	constexpr float MishitCoin = .5f;
	constexpr float UnderhitSkewMinFrac = .5f;

	FVector PlanarOf(const FVector& V)
	{
		return FVector(V.X, V.Y, 0.0);
	}

	/** One step of the live sliotar's flight: gravity, quadratic drag, Chaos linear damping and wind (semi-implicit Euler). */
	void StepFlight(FVector& Pos, FVector& Vel, double Dt, const FHurlPassFlightEnv& Env, const FSliotarPredictorParams& Model)
	{
		const double Speed = Vel.Size();
		const FVector Accel = FVector(0.0, 0.0, Env.GravityZ) - Model.QuadraticDragCm * Speed * Vel - Model.LinearDamping * Vel + Env.Wind;
		Vel += Accel * Dt;
		Pos += Vel * Dt;
	}

	/** First time the flight drops through HeightCm on the way down, or the ground landing if it never does. */
	bool FindDescent(const FVector& Origin, const FVector& Velocity, double HeightCm, double HorizonSec, const FHurlPassFlightEnv& Env,
		FVector& OutPoint, double& OutSec)
	{
		const FSliotarPredictorParams Model;
		FVector Pos = Origin;
		FVector Vel = Velocity;
		for (double Time = 0.0; Time < HorizonSec; Time += Model.StepSeconds)
		{
			const FVector Prev = Pos;
			StepFlight(Pos, Vel, Model.StepSeconds, Env, Model);
			if (Vel.Z <= 0.0 && Prev.Z >= HeightCm && Pos.Z < HeightCm)
			{
				const double Alpha = (Prev.Z - HeightCm) / FMath::Max(Prev.Z - Pos.Z, UE_SMALL_NUMBER);
				OutPoint = FMath::Lerp(Prev, Pos, Alpha);
				OutSec = Time + Alpha * Model.StepSeconds;
				return true;
			}
			if (Pos.Z <= HurlingPractice::BallRadius && Vel.Z <= 0.0)
			{
				OutPoint = FVector(Pos.X, Pos.Y, HurlingPractice::BallRadius);
				OutSec = Time + Model.StepSeconds;
				return false;
			}
		}
		OutPoint = Pos;
		OutSec = HorizonSec;
		return false;
	}

	FVector LaunchAt(const FVector& Direction, double Speed, double LoftDeg)
	{
		const double Loft = FMath::DegreesToRadians(LoftDeg);
		return Direction.GetSafeNormal2D() * (Speed * FMath::Cos(Loft)) + FVector(0.0, 0.0, Speed * FMath::Sin(Loft));
	}

	void Describe(FHurlPassSolution& Sol)
	{
		Sol.HorizontalSpeedCmS = PlanarOf(Sol.Velocity).Size();
		Sol.LoftDeg = FMath::RadiansToDegrees(FMath::Atan2(Sol.Velocity.Z, FMath::Max(Sol.HorizontalSpeedCmS, UE_SMALL_NUMBER)));
		Sol.bValid = true;
	}
}

const UHurlPassingTuning& UHurlPassingTuning::GetDefault()
{
	static TWeakObjectPtr<const UHurlPassingTuning> CachedAsset;
	if (const UHurlPassingTuning* Valid = CachedAsset.Get())
	{
		return *Valid;
	}
	if (IsInGameThread() && FPackageName::DoesPackageExist(PassingTuningPkg))
	{
		if (const UHurlPassingTuning* Loaded = LoadObject<UHurlPassingTuning>(
			nullptr, PassingTuningObj, nullptr, LOAD_Quiet | LOAD_NoWarn))
		{
			CachedAsset = Loaded;
			return *Loaded;
		}
	}
	return *::GetDefault<UHurlPassingTuning>();
}

#if WITH_EDITOR
bool UHurlPassingTuning::SaveDefaultAsset()
{
	UPackage* Pkg = CreatePackage(PassingTuningPkg);
	if (!Pkg)
	{
		return false;
	}
	Pkg->FullyLoad();
	UHurlPassingTuning* Asset = FindObject<UHurlPassingTuning>(Pkg, TEXT("DA_HurlPassingTuning"));
	if (!Asset)
	{
		Asset = NewObject<UHurlPassingTuning>(Pkg, TEXT("DA_HurlPassingTuning"), RF_Public | RF_Standalone);
	}
	if (!Asset)
	{
		return false;
	}
	const UHurlPassingTuning* CDO = ::GetDefault<UHurlPassingTuning>();
	UEngine::CopyPropertiesForUnrelatedObjects(const_cast<UHurlPassingTuning*>(CDO), Asset);
	Asset->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Asset);
	const FString Filename = FPackageName::LongPackageNameToFilename(PassingTuningPkg, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GWarn;
	const bool bSaved = UPackage::SavePackage(Pkg, Asset, *Filename, SaveArgs);
	UE_LOG(LogHurlingGame, Display, TEXT("UHurlPassingTuning::SaveDefaultAsset -> %s (saved=%d)"), *Filename, bSaved ? 1 : 0);
	return bSaved;
}
#endif

float UHurlPassingTuning::ThroughChargeFromHeldSeconds(double HeldSec) const
{
	const double Fill = FMath::Clamp(HeldSec / FMath::Max(static_cast<double>(ThroughChargeTimeToFullSec), UE_SMALL_NUMBER), 0.0, 1.0);
	return static_cast<float>(1.0 - FMath::Pow(1.0 - Fill, static_cast<double>(FMath::Max(ThroughChargeCurveExponent, 1.f))));
}

float UHurlPassingTuning::ErrorSigmaScale(EHurlPassKind Kind) const
{
	return Kind == EHurlPassKind::Through ? ThroughSigmaScale : Kind == EHurlPassKind::Lob ? LobSigmaScale : 1.f;
}

FHurlPassRunner UHurlPassingTuning::MakeThroughRunner(const FVector& Position, const FVector& Velocity, const FVector& PasserPosition,
	double AttackEnd, float MaxSpeedCmS) const
{
	FHurlPassRunner Runner;
	Runner.Position = Position;
	Runner.MaxSpeedCmS = MaxSpeedCmS;
	const FVector Run = PlanarOf(Velocity);
	const double Speed = Run.Size();
	if (Speed >= RunningMinSpeedCmS)
	{
		Runner.RunVelocity = Run / Speed * FMath::Min(Speed, static_cast<double>(MaxSpeedCmS));
		return Runner;
	}
	const FVector Attack(FMath::Sign(AttackEnd), 0.0, 0.0);
	const FVector PassLine = PlanarOf(Position - PasserPosition).GetSafeNormal2D();
	FVector Dir = FMath::Lerp(PassLine, Attack, static_cast<double>(StartRunForwardBlend)).GetSafeNormal2D();
	if (Dir.IsNearlyZero())
	{
		Dir = Attack;
	}
	Runner.RunVelocity = Dir * FMath::Min(StartRunSpeedCmS, MaxSpeedCmS);
	Runner.StartLagSec = StartRunLagSec;
	Runner.bStartedRun = true;
	return Runner;
}

FHurlPassRunner UHurlPassingTuning::MakeLobRunner(const FVector& Position, const FVector& Velocity, float MaxSpeedCmS) const
{
	FHurlPassRunner Runner;
	Runner.Position = Position;
	Runner.MaxSpeedCmS = MaxSpeedCmS;
	const FVector Run = PlanarOf(Velocity);
	const double Speed = Run.Size();
	if (Speed >= RunningMinSpeedCmS)
	{
		Runner.RunVelocity = Run / Speed * FMath::Min(Speed, static_cast<double>(MaxSpeedCmS));
	}
	return Runner;
}

TOptional<double> UHurlPassingTuning::ScoreThroughBallCandidate(const FVector& PasserPosition, const FVector& Aim, const FVector& Position,
	const FVector& Velocity, double AttackEnd, double SpaceCm) const
{
	const FVector Delta = PlanarOf(Position - PasserPosition);
	const double Distance = Delta.Size();
	const FVector Stick = Aim.GetSafeNormal2D();
	const FVector Run = PlanarOf(Velocity);
	const FVector Ahead = Delta + Run * static_cast<double>(ThroughAimLookAheadSec);
	// A runner breaking past the passer into space is a target even while he is still close.
	if (FMath::Max(Distance, Ahead.Size()) < ThroughMinDistanceCm || Distance > ThroughMaxDistanceCm)
	{
		return {};
	}
	const double Align = FMath::Max(FVector::DotProduct(Stick, Delta.GetSafeNormal2D()), FVector::DotProduct(Stick, Ahead.GetSafeNormal2D()));
	if (Align < FMath::Cos(FMath::DegreesToRadians(static_cast<double>(ThroughAssistAngleDeg))))
	{
		return {};
	}
	// A runner moving away from the passer into space is the through ball's natural target.
	const double Run01 = FMath::Clamp(Run.Size() / FMath::Max(static_cast<double>(ThroughRunReferenceSpeedCmS), 1.0), 0.0, 1.0)
		* FMath::Max(0.0, FVector::DotProduct(Run.GetSafeNormal2D(), Delta.GetSafeNormal2D()));
	const double Forward01 = FMath::Clamp(Delta.X * FMath::Sign(AttackEnd) / FMath::Max(static_cast<double>(ThroughForwardReferenceCm), 1.0), -1.0, 1.0);
	const double Space01 = FMath::Clamp(SpaceCm / FMath::Max(static_cast<double>(ThroughSpaceCapCm), 1.0), 0.0, 1.0);
	return Align * ThroughAlignWeight + Run01 * ThroughRunWeight + Forward01 * ThroughForwardWeight + Space01 * ThroughSpaceWeight
		- Distance / FMath::Max(static_cast<double>(ThroughDistanceCostDivisorCm), 1.0);
}

FVector UHurlPassingTuning::SimulateFlight(const FVector& Origin, const FVector& Velocity, double Seconds, const FHurlPassFlightEnv& Env)
{
	const FSliotarPredictorParams Model;
	FVector Pos = Origin;
	FVector Vel = Velocity;
	for (double Time = 0.0; Time < Seconds;)
	{
		const double Dt = FMath::Min(Model.StepSeconds, Seconds - Time);
		StepFlight(Pos, Vel, Dt, Env, Model);
		Time += Dt;
	}
	return Pos;
}

FVector UHurlPassingTuning::SolveVelocityToHit(const FVector& Origin, const FVector& Target, double FlightSec, const FHurlPassFlightEnv& Env) const
{
	const double T = FMath::Max(FlightSec, UE_KINDA_SMALL_NUMBER);
	// Vacuum aim first, then correct on the sliotar's own drag and wind until the flight passes through the target.
	FVector Velocity = (Target - Origin) / T - .5 * (FVector(0.0, 0.0, Env.GravityZ) + Env.Wind) * T;
	for (int32 Pass = 0; Pass < VelocitySolveIterations; ++Pass)
	{
		const FVector Miss = Target - SimulateFlight(Origin, Velocity, T, Env);
		if (Miss.SizeSquared() < FMath::Square(HitToleranceCm))
		{
			break;
		}
		Velocity += Miss / T;
	}
	return Velocity;
}

FHurlPassSolution UHurlPassingTuning::SolveThroughBallLead(const FVector& Origin, const FHurlPassRunner& Runner, const FHurlPassFlightEnv& Env) const
{
	using namespace HurlingPractice;
	const auto FlightFor = [this](double DistanceCm)
	{
		return FMath::Clamp(DistanceCm / FMath::Max(static_cast<double>(ThroughNominalSpeedCmS), 1.0),
			static_cast<double>(ThroughFlightMinSec), static_cast<double>(ThroughFlightMaxSec));
	};
	const auto MeetAfter = [this, &Runner](double FlightSec)
	{
		FVector Meet = Runner.Position + Runner.RunVelocity * FMath::Max(0.0, FlightSec - Runner.StartLagSec);
		Meet.X = FMath::Clamp(Meet.X, -GoalLine + PitchMarginCm, GoalLine - PitchMarginCm);
		Meet.Y = FMath::Clamp(Meet.Y, -Touchline + PitchMarginCm, Touchline - PitchMarginCm);
		Meet.Z = CatchHeightCm;
		return Meet;
	};
	// Lead = run speed x ball travel time; the travel time depends on the lead, so settle the fixed point.
	double Flight = FlightFor(FVector::Dist2D(Origin, Runner.Position));
	for (int32 Iteration = 0; Iteration < LeadSolveIterations; ++Iteration)
	{
		const double Next = FlightFor(FVector::Dist2D(Origin, MeetAfter(Flight)));
		const bool bSettled = FMath::Abs(Next - Flight) < LeadToleranceSec;
		Flight = Next;
		if (bSettled)
		{
			break;
		}
	}
	FHurlPassSolution Sol;
	Sol.Target = MeetAfter(Flight);
	Sol.FlightSec = Flight;
	Sol.Velocity = SolveVelocityToHit(Origin, Sol.Target, Flight, Env);
	Describe(Sol);
	return Sol;
}

FHurlPassSolution UHurlPassingTuning::ComputeThroughBallStrike(const FVector& Origin, const FVector& Direction, float Power,
	const FHurlPassFlightEnv& Env) const
{
	FHurlPassSolution Sol;
	const double Speed = FMath::Lerp(static_cast<double>(ThroughMinSpeedCmS), static_cast<double>(ThroughMaxSpeedCmS),
		static_cast<double>(FMath::Clamp(Power, 0.f, 1.f)));
	Sol.Velocity = LaunchAt(Direction.IsNearlyZero() ? FVector::ForwardVector : Direction, Speed, ThroughLoftDeg);
	FindDescent(Origin, Sol.Velocity, CatchHeightCm, FlightHorizonSec, Env, Sol.Target, Sol.FlightSec);
	Describe(Sol);
	return Sol;
}

FHurlPassSolution UHurlPassingTuning::SolveThroughBall(EHurlPassAssist Assist, const FVector& Origin, const FVector& StickDirection,
	float Power, const FHurlPassRunner* Runner, const FHurlPassFlightEnv& Env) const
{
	if (Runner && Assist == EHurlPassAssist::Assisted)
	{
		return SolveThroughBallLead(Origin, *Runner, Env);
	}
	FVector Direction = StickDirection.GetSafeNormal2D();
	if (Runner && Assist == EHurlPassAssist::Semi)
	{
		// Semi takes the assisted aim (lead point, aimed off for the wind) but the hold sets the power.
		Direction = PlanarOf(SolveThroughBallLead(Origin, *Runner, Env).Velocity).GetSafeNormal2D();
	}
	return ComputeThroughBallStrike(Origin, Direction, Power, Env);
}

double UHurlPassingTuning::LobLoftDeg(double DistanceCm) const
{
	const double Alpha = FMath::Clamp((DistanceCm - LobLoftShortCm) / FMath::Max(static_cast<double>(LobLoftLongCm - LobLoftShortCm), 1.0), 0.0, 1.0);
	return FMath::Lerp(static_cast<double>(LobMaxLoftDeg), static_cast<double>(LobMinLoftDeg), Alpha);
}

FHurlPassSolution UHurlPassingTuning::SolveLob(const FVector& Origin, const FVector& Target, const FHurlPassFlightEnv& Env) const
{
	FHurlPassSolution Sol;
	FVector Line = PlanarOf(Target - Origin);
	const double Distance = FMath::Clamp(Line.Size(), static_cast<double>(LobMinDistanceCm), static_cast<double>(LobMaxDistanceCm));
	Line = Line.IsNearlyZero() ? FVector::ForwardVector : Line.GetSafeNormal2D();
	const FVector Across = FVector::CrossProduct(FVector::UpVector, Line);
	const FVector Drop = PlanarOf(Origin) + Line * Distance;
	const double Loft = LobLoftDeg(Distance);
	FVector Aim = Line;
	FVector Crossing = Drop;
	double CrossingSec = 0.0;
	double Speed = LobMaxSpeedCmS;
	for (int32 Pass = 0; Pass <= LobAimRefinePasses; ++Pass)
	{
		// The range along the intended line grows with speed at a fixed loft: bisect for the drop distance.
		double Low = LobMinSpeedCmS;
		double High = LobMaxSpeedCmS;
		for (int32 Step = 0; Step < LobSpeedBisectionSteps; ++Step)
		{
			const double Mid = .5 * (Low + High);
			FVector Point;
			double Sec = 0.0;
			const bool bDescends = FindDescent(Origin, LaunchAt(Aim, Mid, Loft), CatchHeightCm, FlightHorizonSec, Env, Point, Sec);
			const double Range = bDescends ? FVector::DotProduct(PlanarOf(Point - Origin), Line) : 0.0;
			(Range < Distance ? Low : High) = Mid;
		}
		Speed = High;
		FindDescent(Origin, LaunchAt(Aim, Speed, Loft), CatchHeightCm, FlightHorizonSec, Env, Crossing, CrossingSec);
		// Aim off for the drift the wind gave this flight.
		const double Lateral = FVector::DotProduct(Drop - PlanarOf(Crossing), Across);
		Aim = Aim.RotateAngleAxis(FMath::RadiansToDegrees(FMath::Atan2(Lateral, Distance)), FVector::UpVector);
	}
	Sol.Velocity = LaunchAt(Aim, Speed, Loft);
	FindDescent(Origin, Sol.Velocity, CatchHeightCm, FlightHorizonSec, Env, Sol.Target, Sol.FlightSec);
	Describe(Sol);
	return Sol;
}

FHurlPassSolution UHurlPassingTuning::SolveLobLead(const FVector& Origin, const FHurlPassRunner& Runner, const FHurlPassFlightEnv& Env) const
{
	using namespace HurlingPractice;
	const auto DropAfter = [this, &Runner](double FlightSec)
	{
		FVector Drop = Runner.Position + Runner.RunVelocity * FMath::Max(0.0, FlightSec - Runner.StartLagSec);
		Drop.X = FMath::Clamp(Drop.X, -GoalLine + PitchMarginCm, GoalLine - PitchMarginCm);
		Drop.Y = FMath::Clamp(Drop.Y, -Touchline + PitchMarginCm, Touchline - PitchMarginCm);
		Drop.Z = CatchHeightCm;
		return Drop;
	};
	FHurlPassSolution Sol = SolveLob(Origin, DropAfter(0.0), Env);
	if (Runner.RunVelocity.IsNearlyZero())
	{
		return Sol;
	}
	for (int32 Iteration = 0; Iteration < LeadSolveIterations; ++Iteration)
	{
		const FHurlPassSolution Next = SolveLob(Origin, DropAfter(Sol.FlightSec), Env);
		const bool bSettled = FMath::Abs(Next.FlightSec - Sol.FlightSec) < LeadToleranceSec;
		Sol = Next;
		if (bSettled)
		{
			break;
		}
	}
	return Sol;
}

FHurlPassMeet UHurlPassingTuning::PlanReceiverMeet(const FVector& Origin, const FVector& LaunchVelocity, const FHurlPassRunner& Runner,
	const FHurlPassFlightEnv& Env) const
{
	FHurlPassMeet Meet;
	const FSliotarPredictorParams Model;
	const double PlannedSpeed = Runner.RunVelocity.Size2D();
	const FVector PlannedDir = Runner.RunVelocity.GetSafeNormal2D();
	const double SpeedScale = FMath::Max(PlannedSpeed, static_cast<double>(RunningMinSpeedCmS));
	const auto SpeedToReach = [&Runner](const FVector& Point, double Sec)
	{
		return FVector::Dist2D(Point, Runner.Position) / FMath::Max(Sec - Runner.StartLagSec, UE_KINDA_SMALL_NUMBER);
	};
	double BestCost = TNumericLimits<double>::Max();
	// Fallbacks: the catchable point needing the least speed, else the landing.
	bool bBandPoint = false;
	double SlowestSpeed = TNumericLimits<double>::Max();
	FVector Slowest = FVector::ZeroVector;
	double SlowestSec = 0.0;
	bool bDropped = false;
	FVector Pos = Origin;
	FVector Vel = LaunchVelocity;
	double Time = 0.0;
	while (Time < FlightHorizonSec)
	{
		const FVector Prev = Pos;
		StepFlight(Pos, Vel, Model.StepSeconds, Env, Model);
		Time += Model.StepSeconds;
		if (!bDropped && Vel.Z <= 0.0 && Prev.Z >= CatchHeightCm && Pos.Z < CatchHeightCm)
		{
			bDropped = true;
			Meet.DropPoint = FMath::Lerp(Prev, Pos, (Prev.Z - CatchHeightCm) / FMath::Max(Prev.Z - Pos.Z, UE_SMALL_NUMBER));
		}
		if (Pos.Z <= HurlingPractice::BallRadius && Vel.Z <= 0.0)
		{
			Pos.Z = HurlingPractice::BallRadius;
			break;
		}
		if (Time < MeetMinSec || Vel.Z > 0.0 || Pos.Z < CatchBandMinCm || Pos.Z > CatchBandMaxCm)
		{
			continue;
		}
		const double Speed = SpeedToReach(Pos, Time);
		if (Speed < SlowestSpeed)
		{
			bBandPoint = true;
			SlowestSpeed = Speed;
			Slowest = Pos;
			SlowestSec = Time;
		}
		if (Speed > Runner.MaxSpeedCmS)
		{
			continue;
		}
		const FVector ToPoint = PlanarOf(Pos - Runner.Position);
		const double Distance = ToPoint.Size();
		const double Heading = PlannedDir.IsNearlyZero() || Distance < RunArriveRadiusCm
			? 1.0 : FVector::DotProduct(PlannedDir, ToPoint / Distance);
		const double Cost = FMath::Abs(Speed - PlannedSpeed) / SpeedScale + MeetHeadingWeight * (1.0 - Heading);
		if (Cost < BestCost)
		{
			BestCost = Cost;
			Meet.bValid = Meet.bReachable = true;
			Meet.MeetPoint = Pos;
			Meet.MeetSec = Time;
			Meet.RunSpeedCmS = Speed;
		}
	}
	if (!bDropped)
	{
		Meet.DropPoint = Pos;
	}
	if (!Meet.bValid)
	{
		// Out of reach (best effort at full speed), or a ball that never drops through the catch band: run onto the landing.
		Meet.bValid = true;
		Meet.MeetPoint = bBandPoint ? Slowest : Pos;
		Meet.MeetSec = bBandPoint ? SlowestSec : Time;
		const double Needed = bBandPoint ? SlowestSpeed : SpeedToReach(Pos, Time);
		Meet.bReachable = Needed <= Runner.MaxSpeedCmS;
		Meet.RunSpeedCmS = FMath::Min(Needed, static_cast<double>(Runner.MaxSpeedCmS));
	}
	const FVector ToMeet = PlanarOf(Meet.MeetPoint - Runner.Position);
	Meet.RunDir = ToMeet.Size() > RunArriveRadiusCm ? ToMeet.GetSafeNormal2D()
		: PlannedDir.IsNearlyZero() ? PlanarOf(LaunchVelocity).GetSafeNormal2D() : PlannedDir;
	return Meet;
}

FHurlPassErrorSample UHurlPassingTuning::SampleError(EHurlPassKind Kind, const FHurlPassErrorContext& Ctx,
	const FHurlAIDifficultyPreset& Preset, const UHurlAITuning& AITuning, FRandomStream& Rng) const
{
	FHurlPassErrorContext Scaled = Ctx;
	Scaled.SigmaScale *= ErrorSigmaScale(Kind);
	FHurlPassErrorSample Sample = AITuning.ComputePassErrorSigmas(Scaled, Preset);
	// Fixed draw count: every roll is taken whether or not it is used, so the match stream stays aligned.
	const float ZDir = FMath::Clamp(UHurlAITuning::SampleStandardNormal(Rng), -AITuning.NormalClampSigmas, AITuning.NormalClampSigmas);
	const float ZPow = FMath::Clamp(UHurlAITuning::SampleStandardNormal(Rng), -AITuning.NormalClampSigmas, AITuning.NormalClampSigmas);
	const float MishitRoll = Rng.GetFraction();
	const float SideRoll = Rng.GetFraction();
	const float KindRoll = Rng.GetFraction();
	const float SkewRoll = Rng.GetFraction();
	const float PowerRoll = Rng.GetFraction();
	Sample.DirectionErrorDeg = ZDir * Sample.DirectionSigmaDeg;
	Sample.PowerMultiplier = FMath::Clamp(1.f + ZPow * Sample.PowerSigmaFrac, AITuning.NormalPowerMinMult, AITuning.NormalPowerMaxMult);
	if (MishitRoll < Sample.MishitChance)
	{
		Sample.bMishit = true;
		const float Side = SideRoll < MishitCoin ? -1.f : 1.f;
		if (KindRoll < MishitCoin)
		{
			Sample.PowerMultiplier = FMath::Lerp(AITuning.MishitUnderhitPowerMin, AITuning.MishitUnderhitPowerMax, PowerRoll);
			Sample.DirectionErrorDeg += Side * FMath::Lerp(UnderhitSkewMinFrac * AITuning.MishitUnderhitSkewDeg, AITuning.MishitUnderhitSkewDeg, SkewRoll);
		}
		else
		{
			Sample.DirectionErrorDeg += Side * FMath::Lerp(AITuning.MishitSkewMinDeg, AITuning.MishitSkewMaxDeg, SkewRoll);
			Sample.PowerMultiplier = FMath::Lerp(AITuning.MishitSkewPowerMin, AITuning.MishitSkewPowerMax, PowerRoll);
		}
	}
	return Sample;
}

FVector UHurlPassingTuning::ApplyError(const FVector& Velocity, const FHurlPassErrorSample& Error, const UHurlAITuning& AITuning)
{
	const FVector Horizontal = PlanarOf(Velocity).RotateAngleAxis(static_cast<double>(Error.DirectionErrorDeg), FVector::UpVector)
		* static_cast<double>(Error.PowerMultiplier);
	const double Coupling = static_cast<double>(Error.bMishit ? AITuning.MishitPowerVertCoupling : AITuning.PowerErrorVertCoupling);
	return FVector(Horizontal.X, Horizontal.Y, Velocity.Z * FMath::Lerp(1.0, static_cast<double>(Error.PowerMultiplier), Coupling));
}
