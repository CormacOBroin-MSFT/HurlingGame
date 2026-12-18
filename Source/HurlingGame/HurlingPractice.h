#pragma once

#include "CoreMinimal.h"

namespace HurlingPractice
{
	inline constexpr double GoalLine = 7250.0;
	inline constexpr double Touchline = 4250.0;
	inline constexpr double GoalHalfWidth = 325.0;
	inline constexpr double PostHeight = 1300.0;
	inline constexpr double PostHalfThickness = 7.0;
	inline constexpr double PostOffset = GoalHalfWidth + PostHalfThickness;
	inline constexpr double CrossbarHeight = 250.0;
	inline constexpr double CrossbarThickness = 14.0;
	inline constexpr double TwentyMetreLine = 2000.0;
	inline constexpr double PenaltyArcRadius = 1300.0;
	inline constexpr double KeeperLine = GoalLine - 95.0;
	inline constexpr double BallRadius = 6.5;
	inline constexpr double CapsuleHalfHeight = 91.0;
	inline constexpr double StandingCatchCeilingZ = 188.0;
	inline constexpr double HighFieldCeilingZ = 258.0;
	inline constexpr double BroadcastYaw = -90.0;
	inline const FVector ScreenUp(0, -1, 0);
	inline const FVector ScreenRight(1, 0, 0);
	inline constexpr double StartX = GoalLine - 2400.0;
	inline constexpr double StandFrontX = GoalLine + 850.0;
	inline constexpr double StandFrontY = Touchline + 850.0;
	inline constexpr double GateRadius = 150.0;
	inline const FVector PassGates[] = {{StartX + 650, -1050, 0}, {StartX + 650, 1050, 0}};
	inline const FName GroundTag(TEXT("PracticeGround"));
	inline const FName PostTag(TEXT("AshfieldPosts"));
	inline const FName GoalNetTag(TEXT("GoalNet"));
	inline const FName BackstopTag(TEXT("BallStopNet"));

	enum class EResult : uint8
	{
		Unresolved, Goal, Point, Wide, Short, OutOfBounds, Reset, Blocked, Saved
	};

	/** Poke: X, the contextual stick tackle (flick, hook or block by the carrier's ball state). Shoulder: B off the ball. */
	enum class EContact : uint8 { None, Poke, Shoulder };
	enum class EShotNet : uint8 { None, Goal, Backstop };
	enum class EStrikeStance : uint8 { Planted, Running, SoloRun };

	struct FContest
	{
		int32 Links = 0;
		int32 Tackles = 0;
		int32 Blocks = 0;
		int32 Nudges = 0;
		int32 Shoulders = 0;
	};

	struct FShot
	{
		EResult Result = EResult::Unresolved;
		EShotNet Net = EShotNet::None;
		int32 Number = 0;
		double SpeedMetresPerSecond = 0.0;
		double RangeMetres = 0.0;
		float Power = 0.f;
		bool bGoalAttempt = false;
		bool bLanded = false;
	};

	struct FPass
	{
		int32 Attempts = 0;
		int32 OnTarget = 0;
		int32 LandedGate = INDEX_NONE;
		bool bLanded = false;
	};

	inline FTransform StartTransform()
	{
		return FTransform(FVector(StartX, 0.0, CapsuleHalfHeight + 2.0));
	}

	inline FVector PenaltyArcPoint(double End, double Fraction)
	{
		const double Angle = Fraction * UE_PI;
		return FVector(End * (GoalLine - TwentyMetreLine - PenaltyArcRadius * FMath::Sin(Angle)),
			PenaltyArcRadius * FMath::Cos(Angle), 0);
	}

	// A prevailing crosswind with slow gusts, in world centimetres per second.
	inline FVector WindAt(double Time)
	{
		return FVector(125.0 * FMath::Sin(Time * .29),
			540.0 + 145.0 * FMath::Sin(Time * .47) + 60.0 * FMath::Sin(Time * 1.07), 0);
	}

	// Acceleration the wind applies to a sliotar in flight (1/s), shared by the ball physics and shot planning.
	inline constexpr double WindAccelerationScale = .064;

	inline FVector WindAccelerationAt(double Time)
	{
		return WindAt(Time) * WindAccelerationScale;
	}

	inline bool IsKeeperPickupArea(const FVector& Ball, double OwnEnd = 1.0)
	{
		return Ball.X * OwnEnd >= GoalLine - 450.0 && Ball.X * OwnEnd <= GoalLine - BallRadius
			&& FMath::Abs(Ball.Y) <= GoalHalfWidth - 35.0;
	}

	inline int32 FindPassGate(const FVector& Origin, const FVector& Direction)
	{
		int32 BestGate = INDEX_NONE;
		double BestAlignment = 0.74; // About 42 degrees of directional assistance.
		for (int32 Gate = 0; Gate < UE_ARRAY_COUNT(PassGates); ++Gate)
		{
			const FVector Delta = PassGates[Gate] - Origin;
			const double Distance = Delta.Size2D();
			if (Distance > GateRadius && Distance <= 2500.0)
			{
				const double Alignment = FVector::DotProduct(Direction, Delta.GetSafeNormal2D());
				if (Alignment > BestAlignment)
				{
					BestAlignment = Alignment;
					BestGate = Gate;
				}
			}
		}
		return BestGate;
	}

	inline FVector AimAtPosts(const FVector& Origin, const FVector& Direction, double Attack = 1.0, double WidthFraction = 0.65)
	{
		const FVector ToCentre = (FVector(Attack * GoalLine, 0, 0) - Origin).GetSafeNormal2D();
		if (Origin.X * Attack >= GoalLine || FVector::DotProduct(ToCentre, Direction) < 0.86)
		{
			return Direction;
		}
		const double Side = FMath::Clamp(FVector::CrossProduct(ToCentre, Direction).Z * 2.0, -1.0, 1.0);
		return (FVector(Attack * GoalLine, Attack * Side * GoalHalfWidth * WidthFraction, 0) - Origin).GetSafeNormal2D();
	}

	inline EResult CrossedPosts(const FVector& Previous, const FVector& Current, double End = 1.0)
	{
		if (Previous.X * End >= GoalLine || Current.X * End < GoalLine)
		{
			return EResult::Unresolved;
		}

		const double Alpha = (End * GoalLine - Previous.X) / (Current.X - Previous.X);
		const FVector Crossing = FMath::Lerp(Previous, Current, Alpha);
		if (FMath::Abs(Crossing.Y) >= GoalHalfWidth - BallRadius)
		{
			return EResult::Wide;
		}
		if (Crossing.Z > CrossbarHeight + CrossbarThickness + BallRadius)
		{
			return EResult::Point;
		}
		return Crossing.Z >= BallRadius && Crossing.Z < CrossbarHeight - BallRadius
			? EResult::Goal : EResult::Wide;
	}
}
