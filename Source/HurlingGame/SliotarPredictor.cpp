#include "SliotarPredictor.h"

ESliotarPredictedOutcome FSliotarPredictor::ClassifyEndLineCrossing(const FVector& CrossingPoint)
{
	using namespace HurlingPractice;

	if (FMath::Abs(CrossingPoint.Y) >= GoalHalfWidth - BallRadius)
	{
		return ESliotarPredictedOutcome::Wide;
	}
	if (CrossingPoint.Z > CrossbarHeight + CrossbarThickness + BallRadius)
	{
		return ESliotarPredictedOutcome::PointCandidate;
	}
	if (CrossingPoint.Z >= BallRadius && CrossingPoint.Z < CrossbarHeight - BallRadius)
	{
		return ESliotarPredictedOutcome::GoalCandidate;
	}
	return ESliotarPredictedOutcome::Wide;
}

const TCHAR* FSliotarPredictor::GetOutcomeName(ESliotarPredictedOutcome Outcome)
{
	switch (Outcome)
	{
	case ESliotarPredictedOutcome::GoalCandidate:  return TEXT("Goal");
	case ESliotarPredictedOutcome::PointCandidate: return TEXT("Point");
	case ESliotarPredictedOutcome::Wide:           return TEXT("Wide");
	case ESliotarPredictedOutcome::Short:          return TEXT("Short");
	default:                                       return TEXT("None");
	}
}

FColor FSliotarPredictor::GetOutcomeDebugColor(ESliotarPredictedOutcome Outcome)
{
	switch (Outcome)
	{
	case ESliotarPredictedOutcome::GoalCandidate:  return FColor(48, 224, 96);
	case ESliotarPredictedOutcome::PointCandidate: return FColor(248, 250, 255);
	case ESliotarPredictedOutcome::Wide:           return FColor(236, 62, 62);
	case ESliotarPredictedOutcome::Short:
	default:                                       return FColor(168, 176, 184);
	}
}

FSliotarFlightPrediction FSliotarPredictor::Simulate(
	const FVector& StartPos,
	const FVector& StartVel,
	double StartTimeSeconds,
	const FSliotarPredictorParams& Params)
{
	using namespace HurlingPractice;

	FSliotarFlightPrediction Out;
	Out.bValid = true;
	Out.StartPosition = StartPos;
	Out.StartVelocity = StartVel;
	Out.StartTimeSeconds = StartTimeSeconds;
	Out.ApexPoint = StartPos;
	Out.TimeToApex = 0.f;
	Out.Outcome = ESliotarPredictedOutcome::Short;

	const double Dt = FMath::Clamp(Params.StepSeconds, 1.0 / 480.0, 1.0 / 30.0);
	const int32 MaxSteps = FMath::Clamp(FMath::RoundToInt(Params.HorizonSeconds / Dt), 1, 1200);
	const int32 Stride = FMath::Max(1, Params.PathPointStride);
	Out.PathPoints.Reserve(MaxSteps / Stride + 4);
	Out.PathPoints.Add(StartPos);

	FVector Pos = StartPos;
	FVector Vel = StartVel;
	double SimTime = 0.0;
	bool bTerminated = false;

	const auto CheckEndLine = [&](const FVector& PrevP, const FVector& CurrP, double PrevT, double CurrT) -> bool
	{
		if (Out.bCrossesEndLine)
		{
			return false;
		}
		for (double EndSign : {1.0, -1.0})
		{
			if (Params.PreferredAttackEnd != 0.0 && FMath::Sign(Params.PreferredAttackEnd) != EndSign)
			{
				continue;
			}
			if (PrevP.X * EndSign < GoalLine && CurrP.X * EndSign >= GoalLine)
			{
				const double Denom = CurrP.X - PrevP.X;
				if (!FMath::IsNearlyZero(Denom))
				{
					const double Alpha = FMath::Clamp((EndSign * GoalLine - PrevP.X) / Denom, 0.0, 1.0);
					const FVector Cross = FMath::Lerp(PrevP, CurrP, Alpha);
					Out.bCrossesEndLine = true;
					Out.EndLineCrossingPoint = Cross;
					Out.TimeToEndLine = static_cast<float>(FMath::Lerp(PrevT, CurrT, Alpha));
					Out.CrossedEndSign = EndSign;
					Out.Outcome = ClassifyEndLineCrossing(Cross);
					return true;
				}
			}
		}
		return false;
	};

	for (int32 Step = 1; Step <= MaxSteps; ++Step)
	{
		const FVector PrevPos = Pos;
		const double PrevTime = SimTime;

		// Semi-implicit Euler with gravity + quadratic air drag + linear damping + optional crosswind.
		const double Speed = Vel.Size();
		const FVector DragAccel = (Speed > 1e-3 && Params.QuadraticDragCm > 0.0)
			? (-Params.QuadraticDragCm * Speed * Vel)
			: FVector::ZeroVector;
		const FVector LinearDampAccel = -Params.LinearDamping * Vel;
		const FVector Accel = FVector(0.0, 0.0, Params.GravityZ) + DragAccel + LinearDampAccel + Params.WindAcceleration;

		Vel += Accel * Dt;
		Pos += Vel * Dt;
		SimTime += Dt;

		if (Pos.Z > Out.ApexPoint.Z)
		{
			Out.ApexPoint = Pos;
			Out.TimeToApex = static_cast<float>(SimTime);
		}

		// Record first descending crossing of catch height (~2.2 m).
		if (!Out.bHasCatchLanding && Vel.Z <= 0.0 && PrevPos.Z >= Params.CatchHeightCm && Pos.Z < Params.CatchHeightCm)
		{
			const double Denom = PrevPos.Z - Pos.Z;
			const double Alpha = Denom > 1e-6 ? FMath::Clamp((PrevPos.Z - Params.CatchHeightCm) / Denom, 0.0, 1.0) : 0.0;
			Out.bHasCatchLanding = true;
			Out.CatchLandingPoint = FMath::Lerp(PrevPos, Pos, Alpha);
			Out.TimeToCatchLanding = static_cast<float>(FMath::Lerp(PrevTime, SimTime, Alpha));
		}

		// Check end-line crossing before ground impact.
		if (CheckEndLine(PrevPos, Pos, PrevTime, SimTime))
		{
			Out.PathPoints.Add(Out.EndLineCrossingPoint);
			// Continue briefly only if ground landing hasn't happened yet and we're still within bounds?
			// For shots crossing the end line, stop the path at the end-line plane so the line terminates cleanly on the goal plane.
			bTerminated = true;
			break;
		}

		// Check ground impact (Z <= BallRadius).
		if (Step > 1 && Pos.Z <= Params.GroundHeightCm && Vel.Z <= 0.0)
		{
			const double Denom = PrevPos.Z - Pos.Z;
			const double Alpha = Denom > 1e-6 ? FMath::Clamp((PrevPos.Z - Params.GroundHeightCm) / Denom, 0.0, 1.0) : 1.0;
			const FVector HitGround = FMath::Lerp(PrevPos, Pos, Alpha);
			Out.bHasGroundLanding = true;
			Out.GroundLandingPoint = FVector(HitGround.X, HitGround.Y, Params.GroundHeightCm);
			Out.TimeToGroundLanding = static_cast<float>(FMath::Lerp(PrevTime, SimTime, Alpha));
			Out.PathPoints.Add(Out.GroundLandingPoint);
			bTerminated = true;
			break;
		}

		if (Step % Stride == 0)
		{
			Out.PathPoints.Add(Pos);
		}
	}

	if (!bTerminated && (Out.PathPoints.IsEmpty() || !Out.PathPoints.Last().Equals(Pos, 1.0)))
	{
		Out.PathPoints.Add(Pos);
	}

	if (!Out.bHasGroundLanding && !Out.bCrossesEndLine)
	{
		// Ball didn't hit ground within 4 s horizon; project final point onto ground as fallback landing.
		Out.GroundLandingPoint = FVector(Pos.X, Pos.Y, Params.GroundHeightCm);
		Out.TimeToGroundLanding = static_cast<float>(SimTime);
	}

	if (Out.bCrossesEndLine)
	{
		Out.ExpectedFlightDuration = Out.TimeToEndLine;
		Out.HorizontalDistanceCm = static_cast<float>(FVector::Dist2D(StartPos, Out.EndLineCrossingPoint));
	}
	else if (Out.bHasGroundLanding)
	{
		Out.ExpectedFlightDuration = Out.TimeToGroundLanding;
		Out.HorizontalDistanceCm = static_cast<float>(FVector::Dist2D(StartPos, Out.GroundLandingPoint));
	}
	else
	{
		Out.ExpectedFlightDuration = static_cast<float>(SimTime);
		Out.HorizontalDistanceCm = static_cast<float>(FVector::Dist2D(StartPos, Pos));
	}

	return Out;
}
