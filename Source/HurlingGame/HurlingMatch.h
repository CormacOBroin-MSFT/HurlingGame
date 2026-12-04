#pragma once

#include "HurlingPractice.h"

namespace HurlingMatch
{
	inline constexpr int32 TeamSize = 15;
	inline constexpr float HalfSeconds = 180.f;

	struct FScore
	{
		int32 Goals = 0;
		int32 Points = 0;

		int32 Total() const { return 3 * Goals + Points; }
	};

	enum class ERestart : uint8 { None, ThrowIn, PuckOut, Sideline, SixtyFive, Free, Halftime, FullTime };

	struct FExit
	{
		FVector At = FVector::ZeroVector;
		double End = 0;
		HurlingPractice::EResult Score = HurlingPractice::EResult::Unresolved;
	};

	// Number order: goalkeeper, full backs, half backs, midfield, half forwards, full forwards.
	inline FVector Formation(int32 Index, double Attack)
	{
		static const FVector2D Marks[TeamSize] = {
			{-7050, 0}, {-5620,-1550}, {-5900,0}, {-5620,1550}, {-3650,-2450}, {-3900,0}, {-3650,2450},
			{-520,-870}, {-520,870}, {1700,-2580}, {1450,0}, {1700,2580}, {3990,-1650}, {4320,0}, {3990,1650}
		};
		return FVector(Marks[Index].X * Attack, Marks[Index].Y * Attack, HurlingPractice::CapsuleHalfHeight + 2.0);
	}

	inline TOptional<FExit> CrossBoundary(const FVector& Previous, const FVector& Current)
	{
		using namespace HurlingPractice;
		double First = 2.0;
		TOptional<FExit> Exit;
		for (double Side : {-1.0, 1.0})
		{
			const auto Check = [&](double From, double To, double Line, bool bEnd)
			{
				if (From >= Line || To < Line)
				{
					return;
				}
				const double Time = (Line - From) / (To - From);
				if (Time < First)
				{
					First = Time;
					Exit = FExit{FMath::Lerp(Previous, Current, Time), bEnd ? Side : 0.0,
						bEnd ? CrossedPosts(Previous, Current, Side) : EResult::Unresolved};
				}
			};
			Check(Previous.Y * Side, Current.Y * Side, Touchline, false);
			Check(Previous.X * Side, Current.X * Side, GoalLine, true);
		}
		return Exit;
	}
}
