#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "HurlBeAProTuning.generated.h"

/** Positional line of a hurling shirt number (1 keeper, 2-4 full backs, 5-7 half backs, 8-9 midfield, 10-12 half forwards, 13-15 full forwards). */
enum class EHurlProLine : uint8 { Keeper, FullBack, HalfBack, Midfield, HalfForward, FullForward, Count };

/** The pro's involvement over the match: the inputs of the Be a Pro match rating. */
struct FHurlProStats
{
	int32 Touches = 0;
	int32 PassesAttempted = 0;
	int32 PassesCompleted = 0;
	int32 PassesLost = 0;
	int32 Shots = 0;
	int32 Points = 0;
	int32 Goals = 0;
	int32 TacklesAttempted = 0;
	int32 TacklesWon = 0;
	int32 FoulsConceded = 0;
	int32 Dispossessed = 0;
	int32 CallsMade = 0;
	int32 CallsAnswered = 0;
	/** Live play seconds the pro spent off the ball, and how many of them in his role's area or close to the ball. */
	float OffBallSec = 0.f;
	float InPositionSec = 0.f;
	/** Live play seconds of the whole match (the clock running). */
	float PlayedSec = 0.f;
	/** Press-to-release time of the last answered call for a pass (s; negative until one is answered). */
	float LastCallResponseSec = -1.f;

	float InPositionFraction() const { return OffBallSec > 0.f ? InPositionSec / OffBallSec : 0.f; }
};

/** How each part of the involvement moved the rating (for the full-time summary and the tests). */
struct FHurlProRatingBreakdown
{
	float Base = 0.f;
	float Touches = 0.f;
	float Passing = 0.f;
	float Scoring = 0.f;
	float Defending = 0.f;
	float Discipline = 0.f;
	float Positioning = 0.f;
	float Involvement = 0.f;
	float Rating = 0.f;
};

/**
 * Phase 7 "Be a Pro" tuning (HurlingGame Playtest Fixes Plan): the fixed hurler, the call for a pass, AI teammates'
 * positional discipline by role, the off-ball positioning indicator, set pieces when the human is not the taker and the
 * involvement match rating. Camera values live in UHurlCameraTuning (Modes|BeAPro).
 * Units: centimetres, cm/s, degrees, seconds, 0-1 fractions, rating points (0-10).
 */
UCLASS(BlueprintType)
class HURLINGGAME_API UHurlBeAProTuning : public UDataAsset
{
	GENERATED_BODY()

public:
	/** Returns /Game/Ashfield/Data/DA_HurlBeAProTuning if present, else the CDO with verified defaults. */
	static const UHurlBeAProTuning& GetDefault();

#if WITH_EDITOR
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Hurling|BeAPro")
	static bool SaveDefaultAsset();
#endif

	/** Line of a shirt number (1-15). */
	static EHurlProLine GetLine(int32 ShirtNumber);
	/** Position name of a shirt number, e.g. "Centre-forward". */
	static const TCHAR* GetPositionName(int32 ShirtNumber);
	/** Short position tag of a shirt number, e.g. "CF". */
	static const TCHAR* GetPositionTag(int32 ShirtNumber);
	/** Shirt number for a console token: 2-15, a tag ("cf", "fb") or a name ("centre-forward"); INDEX_NONE if unknown. */
	static int32 ParseShirtToken(const FString& Token);
	/** The shirt is a valid Be a Pro choice (outfield only: the keeper stays AI). */
	bool IsSelectableShirt(int32 ShirtNumber) const { return ShirtNumber >= MinShirtNumber && ShirtNumber <= MaxShirtNumber; }

	/** Role leash of AI teammates in Be a Pro, by line (cm). */
	float GetRoleLeashCm(int32 ShirtNumber) const;
	/** The pro's match rating (RatingMin-RatingMax) from his involvement. */
	float ComputeRating(const FHurlProStats& Stats) const { return ComputeRatingBreakdown(Stats).Rating; }
	FHurlProRatingBreakdown ComputeRatingBreakdown(const FHurlProStats& Stats) const;

	// =========================================================================
	// Entry and the fixed hurler
	// =========================================================================
	/** Shirt the human plays when Be a Pro starts without a choice (11 = centre-forward). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry", meta = (ClampMin = "2", ClampMax = "15"))
	int32 DefaultShirtNumber = 11;

	/** Lowest selectable shirt. The keeper (1) always stays AI so puck-outs and saves keep working. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry", meta = (ClampMin = "1", ClampMax = "15"))
	int32 MinShirtNumber = 2;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry", meta = (ClampMin = "1", ClampMax = "15"))
	int32 MaxShirtNumber = 15;

	// =========================================================================
	// Controls: the left stick against a swinging follow cam
	// =========================================================================
	/** The stick counts as pushed at or past this deflection (0-1; the drive's own dead zone). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Controls", meta = (ClampMin = "0.05", ClampMax = "0.6"))
	float StickLatchDeadzone = 0.18f;

	/** Pushed, the stick reads against the camera yaw of that moment and holds it while the camera swings faster than this
	 *  (deg/s), so an orbit round the pro does not bend his run. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Controls", meta = (ClampMin = "1.0", ClampMax = "180.0"))
	float StickSettledYawRateDegS = 25.f;

	/** The camera has settled once it turns slower than that for this long (s)... */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Controls", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float StickSettleHoldSec = 0.25f;

	/** ...and the held stick then eases onto its new yaw with this half-life (s). Releasing the stick re-latches at once. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Controls", meta = (ClampMin = "0.02", ClampMax = "2.0"))
	float StickReLatchHalfLifeSec = 0.3f;

	/** Half-life smoothing the measured camera turn rate (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Controls", meta = (ClampMin = "0.01", ClampMax = "1.0"))
	float StickYawRateHalfLifeSec = 0.08f;

	// =========================================================================
	// Call for a pass (A off the ball)
	// =========================================================================
	/** How long an unheard call stays live after A is pressed (s): no teammate on the ball within hearing range in that time
	 *  and it lapses. Matches the Phase 2 scan memory, so it acts like a fresh scan. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CallForPass", meta = (ClampMin = "0.3", ClampMax = "4.0"))
	float CallWindowSec = 1.5f;

	/** A heard call stays live until the carrier's next real pass decision (after his Phase 2 control and decision time and
	 *  his minimum carry), so a call made as he gathers the sliotar is weighed; at most this long after the press (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CallForPass", meta = (ClampMin = "0.5", ClampMax = "8.0"))
	float CallHeardMaxSec = 4.0f;

	/** Minimum time between two calls (s). A press inside it is ignored. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CallForPass", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float CallCooldownSec = 0.4f;

	/** A carrier further than this from the caller does not hear him (cm). The Phase 2 pass range still applies. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CallForPass", meta = (ClampMin = "1000.0", ClampMax = "8000.0"))
	float CallHearingRadiusCm = 5200.f;

	/** Added to the caller's Phase 2 pass score while the call is live. Every cost term still applies: 0.9 lifts an open
	 *  14 m pass straight back (~0.64) over the 1.45 pass-over-carry bar, but not past a better forward option. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CallForPass", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float CallScoreBonus = 0.9f;

	/** No call bonus into a lane riskier than this (Phase 2 interception-lane risk; one marker right on the line is ~1.85). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CallForPass", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float CallMaxInterceptionRisk = 0.45f;

	/** The carrier who hears the call turns his head to the caller for this long (s; the Phase 2 head-turn hook). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CallForPass", meta = (ClampMin = "0.1", ClampMax = "1.5"))
	float CallHeadTurnSec = 0.45f;

	/** He looks this far above the caller's centre (cm; about head height). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CallForPass", meta = (ClampMin = "0.0", ClampMax = "150.0"))
	float CallLookHeightCm = 60.f;

	/** HUD acknowledgement after the call (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CallForPass", meta = (ClampMin = "0.3", ClampMax = "4.0"))
	float CallAckDisplaySec = 1.6f;

	/** Volume and pitch of the shouted call. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CallForPass", meta = (ClampMin = "0.0", ClampMax = "1.5"))
	float CallShoutVolume = 0.7f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CallForPass", meta = (ClampMin = "0.5", ClampMax = "2.0"))
	float CallShoutPitch = 1.0f;

	// =========================================================================
	// Positional discipline of AI teammates (by role)
	// =========================================================================
	/** An AI teammate leaves his role's shape to chase, support or make a run only for play within this of his role spot (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Discipline", meta = (ClampMin = "800.0", ClampMax = "8000.0"))
	float FullBackLeashCm = 2200.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Discipline", meta = (ClampMin = "800.0", ClampMax = "8000.0"))
	float HalfBackLeashCm = 2600.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Discipline", meta = (ClampMin = "800.0", ClampMax = "8000.0"))
	float MidfieldLeashCm = 3400.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Discipline", meta = (ClampMin = "800.0", ClampMax = "8000.0"))
	float HalfForwardLeashCm = 2600.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Discipline", meta = (ClampMin = "800.0", ClampMax = "8000.0"))
	float FullForwardLeashCm = 2200.f;

	// =========================================================================
	// Off-ball positioning indicator
	// =========================================================================
	/** The indicator appears once the pro is this far from his role spot (cm)... */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Indicator", meta = (ClampMin = "200.0", ClampMax = "4000.0"))
	float IndicatorShowDistanceCm = 1000.f;

	/** ...and clears again inside this (cm; hysteresis). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Indicator", meta = (ClampMin = "100.0", ClampMax = "3000.0"))
	float IndicatorHideDistanceCm = 600.f;

	/** No indicator while the pro is this close to the sliotar: he is in the play (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Indicator", meta = (ClampMin = "0.0", ClampMax = "3000.0"))
	float IndicatorBallSuppressCm = 1000.f;

	/** Radius of the ring drawn on the pitch at the role spot (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Indicator", meta = (ClampMin = "40.0", ClampMax = "400.0"))
	float IndicatorRingRadiusCm = 120.f;

	// =========================================================================
	// Set pieces and restarts when the human is not the natural taker
	// =========================================================================
	/** The pro takes his own set piece; after this long the AI plays it for him, as in team mode (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SetPieces", meta = (ClampMin = "1.0", ClampMax = "15.0"))
	float HumanTakerTimeoutSec = 6.f;

	/** An AI teammate's set piece is played after this, leaving time to call for a short one (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SetPieces", meta = (ClampMin = "0.3", ClampMax = "5.0"))
	float AITakerDelaySec = 1.2f;

	// =========================================================================
	// Match rating from involvement
	// =========================================================================
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "10.0"))
	float RatingBase = 6.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "10.0"))
	float RatingMin = 3.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "10.0"))
	float RatingMax = 10.0f;

	/** Each possession won or received, up to TouchCreditMax in total. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float TouchWeight = 0.06f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "4.0"))
	float TouchCreditMax = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float PassCompletedWeight = 0.10f;

	/** A pass that went to the opposition or out of play (subtracted). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float PassLostPenalty = 0.20f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float ShotWeight = 0.04f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float PointWeight = 0.40f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float GoalWeight = 0.90f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float TackleWonWeight = 0.30f;

	/** A tackle attempt that did not win the ball (subtracted). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float TackleMissPenalty = 0.03f;

	/** A free conceded (subtracted). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float FoulPenalty = 0.35f;

	/** Losing the sliotar to a tackle (subtracted). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float DispossessedPenalty = 0.25f;

	/** A call that was answered with a pass. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float CallAnsweredWeight = 0.05f;

	/** Positioning: (in-position share - neutral share) x weight, phased in over the first PositioningRampSec off the ball. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "4.0"))
	float PositioningWeight = 1.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float PositioningNeutralShare = 0.6f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "1.0", ClampMax = "600.0"))
	float PositioningRampSec = 60.f;

	/** Off the ball the pro counts as in position within this of his role spot... (cm) */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "200.0", ClampMax = "4000.0"))
	float InPositionRadiusCm = 1000.f;

	/** ...or this close to the sliotar (in the play; cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "4000.0"))
	float InPlayRadiusCm = 1200.f;

	/** Involvement: fewer than this many on-ball actions per minute played costs up to LowInvolvementPenalty, phased in
	 *  over InvolvementRampSec of play. On-ball actions are touches, passes, shots and tackles. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "10.0"))
	float ExpectedActionsPerMinute = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float LowInvolvementPenalty = 0.8f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rating", meta = (ClampMin = "1.0", ClampMax = "1200.0"))
	float InvolvementRampSec = 120.f;
};
