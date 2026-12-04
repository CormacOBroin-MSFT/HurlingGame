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
	inline constexpr double ViewPitch = -9.0;
	inline constexpr double StandFrontX = GoalLine + 850.0;
	inline constexpr double StandFrontY = Touchline + 850.0;
	inline constexpr float SoloWindowOpen = 0.21f;
	inline constexpr float SoloWindowClose = 0.45f;
	inline constexpr float SoloCatchTime = 0.66f;
	inline constexpr float SoloEndTime = 0.79f;
	inline const FName GroundTag(TEXT("PracticeGround"));

	enum class EResult : uint8
	{
		Unresolved, Goal, Point, Wide, Short, OutOfBounds, Reset
	};

	struct FShot
	{
		EResult Result = EResult::Unresolved;
		int32 Number = 0;
		double SpeedMetresPerSecond = 0.0;
		double RangeMetres = 0.0;
		bool bTimed = false;
		bool bLanded = false;
	};

	inline FTransform StartTransform()
	{
		return FTransform(FVector(GoalLine - 2400.0, 0.0, CapsuleHalfHeight + 2.0));
	}

	inline bool IsTimedSolo(float Age)
	{
		return Age >= SoloWindowOpen && Age <= SoloWindowClose;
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
