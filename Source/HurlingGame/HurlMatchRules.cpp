#include "HurlMatchRules.h"

namespace HurlMatchRules
{
	using namespace HurlingPractice;

	FVector InsidePitch(const FVector& At)
	{
		return FVector(FMath::Clamp(At.X, -GoalLine + FieldMargin, GoalLine - FieldMargin),
			FMath::Clamp(At.Y, -Touchline + FieldMargin, Touchline - FieldMargin), At.Z);
	}

	double AttackEnd(bool bMatch, bool bHome, int32 Half)
	{
		return !bMatch || bHome == (Half == 1) ? 1.0 : -1.0;
	}

	EHurlMatchPhase DerivePhase(EPracticeDrill Activity, ERestart Restart)
	{
		if (Activity == EPracticeDrill::Setup)
		{
			return EHurlMatchPhase::Setup;
		}
		if (Activity != EPracticeDrill::Match)
		{
			return EHurlMatchPhase::Drill;
		}
		switch (Restart)
		{
		case ERestart::None: return EHurlMatchPhase::Live;
		case ERestart::Halftime: return EHurlMatchPhase::HalfTime;
		case ERestart::FullTime: return EHurlMatchPhase::FullTime;
		default: return EHurlMatchPhase::Stoppage;
		}
	}

	int32 HandReturnsLeft(bool bRegisteredCarrier, const FCarry& Carry, const FHurlHandlingRules& Rules)
	{
		return bRegisteredCarrier ? Carry.ReturnsLeft() : Rules.AllowedHandReturns(EHurlPossessionStart::Caught);
	}

	int32 HandReturnsLeft(bool bMatch, bool bRegisteredCarrier, const FCarry& Carry, const FHurlHandlingRules& Rules)
	{
		return bMatch ? HandReturnsLeft(bRegisteredCarrier, Carry, Rules) : INDEX_NONE;
	}

	bool IsPuckOutClear(const FVector& PuckOutOrigin, const FVector& At)
	{
		return FVector::DistSquared2D(At, PuckOutOrigin) >= FMath::Square(PuckOutDistance);
	}

	bool CanPlayPuckOut(bool bMatch, const TOptional<FVector>& PuckOutOrigin, bool bPlayerHome, bool bHomeRestarts,
		bool bPlayerStruckIt, const FVector& At)
	{
		return !bMatch || !PuckOutOrigin || bPlayerHome != bHomeRestarts || bPlayerStruckIt || IsPuckOutClear(*PuckOutOrigin, At);
	}

	FVector RestartPlace(ERestart Restart, const FVector& RestartAt)
	{
		FVector Location = InsidePitch(RestartAt);
		if (Restart == ERestart::Sideline)
		{
			Location.Y = FMath::Sign(RestartAt.Y) * (Touchline - BallRadius);
		}
		return Location;
	}

	ERestart HalfExpiryRestart(int32 Half)
	{
		return Half == 1 ? ERestart::Halftime : ERestart::FullTime;
	}

	FFoulDecision DecideFoulRestart(double OffenderAttackEnd, const FVector& At, bool bAggressive)
	{
		const double Attack = -OffenderAttackEnd;
		FFoulDecision Decision;
		Decision.bPenalty = bAggressive && At.X * Attack >= GoalLine - LargeRectangleDepth && FMath::Abs(At.Y) < LargeRectangleHalfWidth;
		Decision.Restart = Decision.bPenalty ? ERestart::Penalty : ERestart::Free;
		Decision.Spot = FoulSpot(At, Attack);
		return Decision;
	}

	FBoundaryDecision DecideBoundaryRestart(const FExit& Cross, double HomeAttackEnd, bool bHasTouch, bool bTouchHome,
		bool bInPossession, bool bHandPassed)
	{
		return DecideBoundaryRestart(Cross, HomeAttackEnd == Cross.End, bHasTouch ? TOptional<bool>(bTouchHome) : TOptional<bool>(),
			bInPossession, bHandPassed);
	}

	FBoundaryDecision DecideBoundaryRestart(const FExit& Cross, bool bAttackHome, TOptional<bool> TouchIsHome,
		bool bInPossession, bool bHandPassed)
	{
		const bool bHasTouch = TouchIsHome.IsSet();
		const bool bTouchHome = TouchIsHome.Get(false);
		FBoundaryDecision Decision;
		if (Cross.End == 0)
		{
			Decision.Kind = EBoundaryKind::Sideline;
			Decision.Restart = ERestart::Sideline;
			Decision.Place = Cross.At;
			Decision.bHomeRestarts = !bHasTouch || !bTouchHome;
			return Decision;
		}
		const bool bDirectAttackingHandPass = bHandPassed && bHasTouch && bTouchHome == bAttackHome;
		const bool bCanScore = !bInPossession && !bDirectAttackingHandPass;
		const bool bGoal = Cross.Score == EResult::Goal && bCanScore;
		const bool bPoint = Cross.Score == EResult::Point && bCanScore;
		const FVector PuckOutSpot(Cross.End * (GoalLine - PuckOutSpotFromGoalLine), 0, 0);
		Decision.bAttackHome = bAttackHome;
		if (bGoal || bPoint)
		{
			Decision.Kind = bGoal ? EBoundaryKind::Goal : EBoundaryKind::Point;
			Decision.Restart = ERestart::PuckOut;
			Decision.Place = PuckOutSpot;
			Decision.bHomeRestarts = !bAttackHome;
			Decision.Delay = ScoreRestartDelay;
		}
		else if (bHasTouch && bTouchHome != bAttackHome)
		{
			Decision.Kind = EBoundaryKind::SixtyFive;
			Decision.Restart = ERestart::SixtyFive;
			Decision.Place = FVector(Cross.End * (GoalLine - SixtyFiveFromGoalLine), Cross.At.Y, 0);
			Decision.bHomeRestarts = bAttackHome;
		}
		else
		{
			Decision.Kind = bDirectAttackingHandPass && (Cross.Score == EResult::Goal || Cross.Score == EResult::Point)
				? EBoundaryKind::HandPassNoScore : EBoundaryKind::Wide;
			Decision.Restart = ERestart::PuckOut;
			Decision.Place = PuckOutSpot;
			Decision.bHomeRestarts = !bAttackHome;
			Decision.bNearMiss = FMath::Abs(Cross.At.Y) < PostOffset + NearMissBeyondPostCm;
		}
		return Decision;
	}
}
