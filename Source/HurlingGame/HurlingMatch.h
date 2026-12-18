#pragma once

#include "HurlHandlingTuning.h"
#include "HurlingPractice.h"

namespace HurlingMatch
{
	inline constexpr int32 TeamSize = 15;
	inline constexpr float HalfSeconds = 180.f;

	enum class ESetupRow : uint8 { Home, Away, Length, Difficulty, Mode, Count };
	enum class EDifficulty : uint8 { Amateur, Club, InterCounty, AllStar, Count };

	struct FClub
	{
		const TCHAR* Name;
		const TCHAR* Code;
		FColor Jersey;
		FColor Trim;
	};

	inline const FClub Clubs[] = {
		{TEXT("Ashfield"), TEXT("ASH"), FColor(33, 99, 123), FColor(242, 170, 39)},
		{TEXT("Kilross"), TEXT("KIL"), FColor(154, 43, 35), FColor(236, 220, 184)},
		{TEXT("Glenavon"), TEXT("GLN"), FColor(218, 175, 43), FColor(41, 54, 80)},
		{TEXT("Drumglass"), TEXT("DRM"), FColor(80, 46, 147), FColor(209, 195, 234)},
	};

	inline constexpr int32 HalfLengths[] = {60, 180, 300, 420, 2100};
	inline const TCHAR* const DifficultyNames[] = {TEXT("Amateur"), TEXT("Club"), TEXT("Inter-county"), TEXT("All-Star")};
	static_assert(UE_ARRAY_COUNT(DifficultyNames) == static_cast<int32>(EDifficulty::Count));

	struct FOptions
	{
		int32 Home = 0;
		int32 Away = 1;
		int32 HalfLength = 1;
		EDifficulty Difficulty = EDifficulty::Club;
		/** Phase 7 Be a Pro: the human plays one fixed home hurler (ProShirt) for the whole match. */
		bool bBeAPro = false;
		int32 ProShirt = 11;

		void Adjust(ESetupRow Row, int32 Direction);
		int32 ClubIndex(bool bHome) const { return bHome ? Home : Away; }
		const FClub& Club(bool bHome) const { return Clubs[ClubIndex(bHome)]; }
	};

	FString PlayerName(int32 Club, int32 ShirtNumber);

	struct FScore
	{
		int32 Goals = 0;
		int32 Points = 0;
		int32 Attempts = 0;

		int32 Total() const { return 3 * Goals + Points; }
	};

	enum class ERestart : uint8 { None, ThrowIn, PuckOut, Sideline, SixtyFive, Free, Penalty, Halftime, FullTime };

	// About seven running steps, with a separate limit for slow or stationary carriers.
	inline constexpr double CarryAllowance = 1380.0;
	inline constexpr float HoldAllowance = 2.6f;
	inline constexpr double PuckOutDistance = 1300.0;
	inline constexpr double LargeRectangleDepth = 1400.0;
	inline constexpr double LargeRectangleHalfWidth = 950.0;

	enum class ECarryFoul : uint8 { None, Overcarry, ThirdCatch };

	// One possession's in-hand budget plus its hurley-to-hand return ledger. A ground bounce, a strike, a hand pass or
	// a lost ball leaves the carrier with no sliotar, which ends the possession; the next carrier calls Begin.
	struct FCarry
	{
		double Distance = 0.0;
		float Held = 0.f;
		EHurlPossessionStart Start = EHurlPossessionStart::Caught;
		int32 HandReturnsUsed = 0;
		int32 AllowedHandReturns = FHurlHandlingRules().AllowedHandReturns(EHurlPossessionStart::Caught);
		bool bReleased = false;

		void Begin(EHurlPossessionStart InStart, const FHurlHandlingRules& Rules)
		{
			*this = FCarry();
			Start = InStart;
			AllowedHandReturns = Rules.AllowedHandReturns(InStart);
		}

		int32 ReturnsLeft() const { return FMath::Max(0, AllowedHandReturns - HandReturnsUsed); }

		ECarryFoul Advance(double Travel, float DeltaSeconds, bool bInHand)
		{
			if (!bInHand)
			{
				Distance = 0.0;
				Held = 0.f;
				bReleased = true;
				return ECarryFoul::None;
			}
			if (bReleased)
			{
				bReleased = false;
				return ++HandReturnsUsed > AllowedHandReturns ? ECarryFoul::ThirdCatch : ECarryFoul::None;
			}
			Distance += Travel;
			Held += DeltaSeconds;
			return Distance > CarryAllowance || Held > HoldAllowance ? ECarryFoul::Overcarry : ECarryFoul::None;
		}

		float Fraction() const { return static_cast<float>(FMath::Clamp(FMath::Max(Distance / CarryAllowance, Held / HoldAllowance), 0.0, 1.0)); }
	};

	inline FVector FoulSpot(const FVector& At, double Attack)
	{
		using namespace HurlingPractice;
		if (At.X * Attack < GoalLine - TwentyMetreLine)
		{
			return At;
		}
		const bool bInRectangle = At.X * Attack >= GoalLine - LargeRectangleDepth && FMath::Abs(At.Y) < LargeRectangleHalfWidth;
		return FVector(Attack * (GoalLine - TwentyMetreLine), bInRectangle ? 0.0 : At.Y, 0);
	}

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
