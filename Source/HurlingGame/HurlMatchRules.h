#pragma once

#include "CoreMinimal.h"
#include "HurlHandlingTuning.h"
#include "HurlingGameTypes.h"
#include "HurlingMatch.h"
#include "HurlingPractice.h"

/**
 * Pure match rules: carry and hand returns, fouls, boundary and restart decisions, ends and phase. No world, no actors, no RNG.
 * The mode applies the decisions (whistle, messages, stats, cameras) in its own order; these only decide.
 * The older kernel (FCarry, FoulSpot, CrossBoundary and the allowances) stays in HurlingMatch.h and is re-exported here.
 */
namespace HurlMatchRules
{
	using HurlingMatch::CarryAllowance;
	using HurlingMatch::CrossBoundary;
	using HurlingMatch::ECarryFoul;
	using HurlingMatch::ERestart;
	using HurlingMatch::FCarry;
	using HurlingMatch::FExit;
	using HurlingMatch::FoulSpot;
	using HurlingMatch::HoldAllowance;
	using HurlingMatch::LargeRectangleDepth;
	using HurlingMatch::LargeRectangleHalfWidth;
	using HurlingMatch::PuckOutDistance;

	inline constexpr double FieldMargin = 145.0;
	inline constexpr double PuckOutSpotFromGoalLine = 320.0;
	inline constexpr double SixtyFiveFromGoalLine = 6500.0;
	inline constexpr double NearMissBeyondPostCm = 450.0;
	inline constexpr float DefaultRestartDelay = 1.f;
	inline constexpr float ScoreRestartDelay = 1.65f;

	/** A position clamped inside the pitch, FieldMargin clear of the lines. */
	FVector InsidePitch(const FVector& At);

	/** +1 when bHome attacks the +X end: always in drills, and in the first half of a match. */
	double AttackEnd(bool bMatch, bool bHome, int32 Half);

	EHurlMatchPhase DerivePhase(EPracticeDrill Activity, ERestart Restart);

	/** Legal hurley-to-hand returns left for a match carrier; an unregistered carrier starts as a Caught possession. */
	int32 HandReturnsLeft(bool bRegisteredCarrier, const FCarry& Carry, const FHurlHandlingRules& Rules);
	/** As above, but INDEX_NONE (unlimited) outside a match. */
	int32 HandReturnsLeft(bool bMatch, bool bRegisteredCarrier, const FCarry& Carry, const FHurlHandlingRules& Rules);

	/** The puck-out has travelled PuckOutDistance (planar) from where it was struck. */
	bool IsPuckOutClear(const FVector& PuckOutOrigin, const FVector& At);
	/** A puck-out is clear once it travels PuckOutDistance, or for the other side, or for the keeper who struck it. */
	bool CanPlayPuckOut(bool bMatch, const TOptional<FVector>& PuckOutOrigin, bool bPlayerHome, bool bHomeRestarts,
		bool bPlayerStruckIt, const FVector& At);

	/** Where the ball is placed for a restart: inside the pitch, and on the touchline for a sideline cut. */
	FVector RestartPlace(ERestart Restart, const FVector& RestartAt);

	/** The whistle when the clock runs out in this half. */
	ERestart HalfExpiryRestart(int32 Half);

	struct FFoulDecision
	{
		ERestart Restart = ERestart::Free;
		FVector Spot = FVector::ZeroVector;
		bool bPenalty = false;
	};

	/** A free (or, for an aggressive foul in the large rectangle, a penalty) against the offender's side. */
	FFoulDecision DecideFoulRestart(double OffenderAttackEnd, const FVector& At, bool bAggressive);

	enum class EBoundaryKind : uint8 { Sideline, Goal, Point, SixtyFive, Wide, HandPassNoScore };

	struct FBoundaryDecision
	{
		EBoundaryKind Kind = EBoundaryKind::Wide;
		ERestart Restart = ERestart::PuckOut;
		FVector Place = FVector::ZeroVector;
		bool bHomeRestarts = true;
		/** The side attacking the end the ball crossed (meaningless for a sideline). */
		bool bAttackHome = true;
		float Delay = DefaultRestartDelay;
		/** A wide close outside the posts. */
		bool bNearMiss = false;
	};

	/**
	 * The restart for a ball that left the pitch. bAttackHome: the home side attacks the end crossed (ignored for a sideline);
	 * TouchIsHome: the last touch's side, unset for none; bInPossession: a carried ball crossing; bHandPassed: the last touch
	 * was a hand pass (no score from a direct attacking hand pass).
	 */
	FBoundaryDecision DecideBoundaryRestart(const FExit& Cross, bool bAttackHome, TOptional<bool> TouchIsHome,
		bool bInPossession, bool bHandPassed);
	/** As above, with the attacking side from the home side's attack end. */
	FBoundaryDecision DecideBoundaryRestart(const FExit& Cross, double HomeAttackEnd, bool bHasTouch, bool bTouchHome,
		bool bInPossession, bool bHandPassed);
}
