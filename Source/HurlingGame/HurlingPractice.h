#pragma once

#include "CoreMinimal.h"

namespace HurlingPractice
{
	inline constexpr double GoalLine = 7250.0;
	inline constexpr double Touchline = 4250.0;
	inline constexpr double PostOffset = 325.0;
	inline constexpr double PostHalfThickness = 7.0;
	inline constexpr double CrossbarHeight = 250.0;
	inline constexpr double BallRadius = 9.0;
	inline constexpr double CapsuleHalfHeight = 91.0;
	inline constexpr double BroadcastPitch = -43.0;
	inline constexpr double BroadcastYaw = -90.0;
	inline const FVector ScreenUp(0, -1, 0);
	inline const FVector ScreenRight(1, 0, 0);
	inline constexpr double StartX = GoalLine - 2400.0;
	inline constexpr double StandFrontX = GoalLine + 850.0;
	inline constexpr double StandFrontY = Touchline + 850.0;
	inline constexpr float SoloDuration = 0.54f;
	inline constexpr float ChargeDuration = 0.65f;
	inline constexpr double GateRadius = 150.0;
	inline const FVector PassGates[] = {{StartX + 650, -1050, 0}, {StartX + 650, 1050, 0}};
	inline const FName GroundTag(TEXT("PracticeGround"));
	inline const FName PostTag(TEXT("AshfieldPosts"));

	enum class EResult : uint8
	{
		Unresolved, Goal, Point, Wide, Short, OutOfBounds, Reset, Blocked
	};

	enum class EContact : uint8 { None, Poke, Shoulder };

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
		int32 Number = 0;
		double SpeedMetresPerSecond = 0.0;
		double RangeMetres = 0.0;
		float Power = 0.f;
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

	inline FVector AimAtPosts(const FVector& Origin, const FVector& Direction)
	{
		const FVector ToCentre = (FVector(GoalLine, 0, 0) - Origin).GetSafeNormal2D();
		if (Origin.X >= GoalLine || FVector::DotProduct(ToCentre, Direction) < 0.86)
		{
			return Direction;
		}
		const double Side = FMath::Clamp(FVector::CrossProduct(ToCentre, Direction).Z * 2.0, -1.0, 1.0);
		return (FVector(GoalLine, Side * PostOffset * 0.65, 0) - Origin).GetSafeNormal2D();
	}

	inline EResult CrossedPosts(const FVector& Previous, const FVector& Current)
	{
		if (Previous.X >= GoalLine || Current.X < GoalLine)
		{
			return EResult::Unresolved;
		}

		const double Alpha = (GoalLine - Previous.X) / (Current.X - Previous.X);
		const FVector Crossing = FMath::Lerp(Previous, Current, Alpha);
		const double Clearance = BallRadius + PostHalfThickness;
		if (FMath::Abs(Crossing.Y) >= PostOffset - Clearance)
		{
			return EResult::Wide;
		}
		if (Crossing.Z > CrossbarHeight + Clearance)
		{
			return EResult::Point;
		}
		return Crossing.Z >= BallRadius && Crossing.Z < CrossbarHeight - Clearance
			? EResult::Goal : EResult::Wide;
	}
}
