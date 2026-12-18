#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "Math/RandomStream.h"
#include "HurlTackleTuning.generated.h"

/**
 * Where the sliotar is when a tackle lands (Phase 6.0). Checked before every tackle, human and AI.
 * Derived from ESliotarState (Carried / Solo / Pass / Shot / Loose) plus the carrier's solo and strike state;
 * the camera's ESliotarAuthState is left as it is.
 */
UENUM(BlueprintType)
enum class EHurlTackleBallState : uint8
{
	/** In the carrier's hand (including a held shot charge). The stick cannot win it. */
	InHand,
	/** Balanced on the bas in a solo. The stick can flick it off. */
	OnHurley,
	/** Committed strike: tossed (or popped off the bas) for the swing. Hook from behind or beside, block in front. */
	StrikeToss,
	/** In flight from a pass or a shot. */
	Airborne,
	/** On the ground or bouncing free. */
	Loose
};

/** What a tackle is. X picks Flick, Hook or Block from the ball state and where the tackler stands; B is the Shoulder. */
UENUM(BlueprintType)
enum class EHurlTackleKind : uint8
{
	None,
	Flick,
	Hook,
	Block,
	/** X at a carrier with the ball in the hand: never wins it; a whiff, or a foul if it catches the hand. */
	StickAtHand,
	Shoulder,
	/** X at a loose ball a rival is closer to: knocks it on along the ground. */
	GroundFlick
};

UENUM(BlueprintType)
enum class EHurlTackleOutcome : uint8
{
	None,
	/** The ball comes loose (or the strike is stopped and the ball drops). */
	Won,
	/** No effect on the ball. A failed block may leave the blocker struck. */
	Missed,
	/** A free to the carrier's side, with a reason. */
	Foul,
	/** A legal shoulder that knocks the carrier off balance; he keeps the ball. */
	OffBalance,
	/** A shoulder below charging speed: a push, never a foul or a dispossession. */
	Nudge,
	/** A swipe at a guarded (shielding) carrier, taken on the hurley. */
	Shielded
};

UENUM(BlueprintType)
enum class EHurlTackleFoul : uint8
{
	None,
	StrikingTheHand,
	Pulling,
	ChargeFromBehind,
	FrontalCharge,
	NotPlayingTheBall
};

/** Front, beside and behind values for one tackle; interpolated by the approach angle. */
USTRUCT(BlueprintType)
struct HURLINGGAME_API FHurlTackleAngleProfile
{
	GENERATED_BODY()

	/** Tackler straight in front of the carrier (0 degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Angle", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float Front = 1.f;

	/** Tackler beside the carrier (90 degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Angle", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float Side = 1.f;

	/** Tackler directly behind the carrier (180 degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Angle", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float Behind = 1.f;

	float Evaluate(float ApproachAngleDeg) const
	{
		const float Angle = FMath::Clamp(ApproachAngleDeg, 0.f, 180.f);
		return Angle <= 90.f ? FMath::Lerp(Front, Side, Angle / 90.f) : FMath::Lerp(Side, Behind, (Angle - 90.f) / 90.f);
	}
};

/** Everything a tackle resolution reads. Units: degrees, seconds, cm/s. */
struct HURLINGGAME_API FHurlTackleContext
{
	EHurlTackleKind Kind = EHurlTackleKind::None;
	EHurlTackleBallState BallState = EHurlTackleBallState::InHand;
	/** Where the tackler stands, seen from the carrier's facing: 0 = straight in front, 90 = beside, 180 = directly behind. */
	float ApproachAngleDeg = 90.f;
	/** The tackler is on the carrier's carry-hand (left) side. */
	bool bCarryHandSide = false;
	/** Tackle contact minus the ideal instant for this tackle (seconds; negative = early). */
	float TimingErrorSec = 0.f;
	/** Tackler speed toward the carrier when the tackle was pressed (the shoulder's charge speed). */
	float ClosingSpeedCmS = 0.f;
	/** Carrier speed directly away from the tackler. */
	float CarrierEscapeSpeedCmS = 0.f;
	/** AcceleRATE profile BalanceScale of each player. */
	float TacklerBalance = 1.f;
	float CarrierBalance = 1.f;
	/** Tackling skill 0-1 (the difficulty preset's skill factor, applied to both sides). */
	float TacklerSkill = 0.48f;
	/** The tackler was settled in the LT jockey (DefendHook) stance, or an AI marker had tracked the carrier closely. */
	bool bJockeySet = false;
	/** The carrier is guarding (LB shield) with the ball in the hand. */
	bool bCarrierShielding = false;
	/** Shoulder only: the sliotar is with (or within playing distance of) both players. */
	bool bPlayingBall = true;
	/**
	 * The tackle met nothing: it was pressed at a carrier in reach, but he got out of reach or struck, passed or lost the
	 * sliotar before it landed. It still counts as an attempt, and it can only miss.
	 */
	bool bMissedContact = false;
};

struct HURLINGGAME_API FHurlTackleResult
{
	EHurlTackleOutcome Outcome = EHurlTackleOutcome::None;
	EHurlTackleFoul Foul = EHurlTackleFoul::None;
	float SuccessChance = 0.f;
	float FoulChance = 0.f;
	/** Hurley met hurley, bas or ball: the clash sound plays. */
	bool bStickContact = false;
	/** A failed block in front of the striker took the swing. */
	bool bTacklerStruck = false;

	bool Won() const { return Outcome == EHurlTackleOutcome::Won; }
	bool IsFoul() const { return Outcome == EHurlTackleOutcome::Foul; }
};

/** What an AI defender sees when it decides whether to tackle (Phase 6: the AI defends by the same rules). */
struct HURLINGGAME_API FHurlAITackleInput
{
	EHurlTackleBallState BallState = EHurlTackleBallState::InHand;
	float DistanceCm = 0.f;
	float ApproachAngleDeg = 90.f;
	/** Defender speed toward the carrier (cm/s). */
	float ClosingSpeedCmS = 0.f;
	/** Time this defender has been close enough to tackle in this approach (s). */
	float EngagedSec = 0.f;
	/** The preset's telegraph: the time a marker settles before a flick or a shoulder (s). */
	float TelegraphSec = 0.f;
	bool bCooldownReady = true;
	/** Strike toss only: seconds until the strike's contact (negative once a hook or block is committed, or unknown). */
	float StrikeTimeToContactSec = -1.f;
	/** The AI's reaction to a strike toss (s). */
	float ReactionSec = 0.f;
};

/**
 * The strike toss window: the strike clip plays at its base rate except between the toss and the top of the backswing,
 * where it slows so toss-to-contact takes the requested window while the downswing keeps its authored speed.
 * Clip times are in clip seconds; real times in seconds.
 */
struct HURLINGGAME_API FHurlStrikeTossWarp
{
	float StartAt = -1.f;
	float EndAt = -1.f;
	float WarpRate = 1.f;
	float BaseRate = 1.f;

	/** No warp when the clip has no toss, or the window is shorter than the authored toss. */
	static FHurlStrikeTossWarp Make(float TossAt, float PeakAt, float ContactAt, float WindowSec, float BaseRate);
	bool IsActive() const { return StartAt >= 0.f && EndAt > StartAt; }
	float RateAt(float ClipTime) const;
	/** Clip time after DeltaSeconds of real time from ClipTime. */
	float Advance(float ClipTime, float DeltaSeconds) const;
	/** Real seconds the clip takes to play from FromClip to ToClip. */
	float RealSeconds(float FromClip, float ToClip) const;
};

/** Where a tackler stands relative to a carrier (planar). */
namespace HurlTackle
{
	/** 0 = straight in front of the carrier, 90 = beside, 180 = directly behind (degrees). */
	HURLINGGAME_API float ApproachAngleDeg(const FVector& CarrierForward, const FVector& CarrierToTackler);
	/** The tackler is on the carrier's left, the side of his carry hand. */
	HURLINGGAME_API bool IsCarryHandSide(const FVector& CarrierForward, const FVector& CarrierToTackler);
}

/**
 * Phase 6 tackling tuning (HurlingGame Playtest Fixes Plan): the ball-state dispossession rules, the contextual stick
 * tackle (flick / hook / block), the shoulder, the LT jockey stance, the strike toss window, AI tackle timing, feedback and
 * tackle replays. Holds the pure resolution model the game and the HurlingGame.PT.Tackle tests share.
 * Units: centimetres, cm/s, degrees, seconds, 0-1 fractions.
 */
UCLASS(BlueprintType)
class HURLINGGAME_API UHurlTackleTuning : public UDataAsset
{
	GENERATED_BODY()

public:
	/** Returns /Game/Ashfield/Data/DA_HurlTackleTuning if present, else the CDO with verified defaults. */
	static const UHurlTackleTuning& GetDefault();

#if WITH_EDITOR
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Hurling|Tackle")
	static bool SaveDefaultAsset();
#endif

	// =========================================================================
	// Reach and contact timing
	// =========================================================================
	/** Furthest planar reach of a stick tackle (cm). Phase 2 poke reach, unchanged. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Reach", meta = (ClampMin = "100.0", ClampMax = "300.0"))
	float StickReachCm = 190.f;

	/** Furthest planar reach of a shoulder (cm). Unchanged. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Reach", meta = (ClampMin = "80.0", ClampMax = "250.0"))
	float ShoulderReachCm = 155.f;

	/** Largest height difference between the players for any tackle to connect (cm). Unchanged. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Reach", meta = (ClampMin = "20.0", ClampMax = "200.0"))
	float MaxVerticalSeparationCm = 85.f;

	/** The tackler must face the carrier at least this much (dot of forward and the line to him). Unchanged. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Reach", meta = (ClampMin = "-1.0", ClampMax = "1.0"))
	float MinFacingDot = 0.20f;

	/** Press-to-contact time of every tackle (s). Unchanged from Phase 2. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Reach", meta = (ClampMin = "0.04", ClampMax = "0.40"))
	float ContactDelaySec = 0.12f;

	/** Whole tackle action (s). Unchanged from Phase 2. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Reach", meta = (ClampMin = "0.20", ClampMax = "1.50"))
	float ActionSec = 0.56f;

	/** Range at which X shows the tackle it would play above a rival carrier (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Reach", meta = (ClampMin = "200.0", ClampMax = "1500.0"))
	float PreviewRangeCm = 600.f;

	// =========================================================================
	// 6.0 / 6.1 Contextual stick tackle selection
	// =========================================================================
	/** A tackler within this angle of the striker's front blocks; further round he hooks (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Selection", meta = (ClampMin = "10.0", ClampMax = "120.0"))
	float BlockMaxAngleDeg = 55.f;

	// =========================================================================
	// 6.3 Resolution: timing
	// =========================================================================
	/** Ideal timing window either side of the ideal instant: full timing credit inside it (s; spec +/-0.12 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Timing", meta = (ClampMin = "0.02", ClampMax = "0.40"))
	float IdealWindowSec = 0.12f;

	/** Beyond the ideal window the timing credit falls linearly to TimingFloor over this long (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Timing", meta = (ClampMin = "0.02", ClampMax = "0.60"))
	float TimingFalloffSec = 0.16f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Timing", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float TimingFloor = 0.f;

	/**
	 * A hook lands best this long before the strike's contact, as the hurley comes through (s). With the ideal window either
	 * side, the ideal span ends at contact: a hook that lands after contact is too late, the sliotar has gone.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Timing", meta = (ClampMin = "0.0", ClampMax = "0.30"))
	float HookIdealLeadSec = 0.12f;

	/** A block lands best this long before the strike's contact, in place as the hurley comes down (s). After contact it is too late. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Timing", meta = (ClampMin = "0.0", ClampMax = "0.30"))
	float BlockIdealLeadSec = 0.12f;

	// =========================================================================
	// 6.3 Resolution: success
	// =========================================================================
	/** Success chance at ideal timing, angle, speed and an even balance match. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Success", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float FlickBaseChance = 0.62f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Success", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float HookBaseChance = 0.45f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Success", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float BlockBaseChance = 0.48f;

	/** A legal side-on shoulder at charging speed knocks the ball loose this often (the rest knock him off balance). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Success", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float ShoulderBaseChance = 0.42f;

	/** Never more likely than this, whatever the context. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Success", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float MaxSuccessChance = 0.90f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Angle")
	FHurlTackleAngleProfile FlickAngle;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Angle")
	FHurlTackleAngleProfile HookAngle;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Angle")
	FHurlTackleAngleProfile BlockAngle;

	/** Carrier speed away from the tackler that costs nothing (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Speed", meta = (ClampMin = "0.0", ClampMax = "800.0"))
	float EscapeFreeCmS = 150.f;

	/** Credit lost per m/s the carrier pulls away faster than that (fraction per m/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Speed", meta = (ClampMin = "0.0", ClampMax = "0.5"))
	float EscapePenaltyPerMS = 0.09f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Speed", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float MinEscapeFactor = 0.45f;

	/** Shoulder charge speed that gives full credit; slower charges scale down (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Speed", meta = (ClampMin = "100.0", ClampMax = "900.0"))
	float ShoulderFullSpeedCmS = 450.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Speed", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float ShoulderMinSpeedFactor = 0.70f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Speed", meta = (ClampMin = "0.5", ClampMax = "2.0"))
	float ShoulderMaxSpeedFactor = 1.15f;

	/** Tackling rating multiplier at skill 0 and skill 1; times the tackler's BalanceScale against the carrier's. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Balance", meta = (ClampMin = "0.3", ClampMax = "2.0"))
	float TacklingSkillMin = 0.85f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Balance", meta = (ClampMin = "0.3", ClampMax = "2.0"))
	float TacklingSkillMax = 1.15f;

	/** How strongly the tackling-vs-balance ratio counts: a little for the stick, a lot for the shoulder. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Balance", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float StickBalanceExponent = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Balance", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float ShoulderBalanceExponent = 1.25f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Balance", meta = (ClampMin = "0.1", ClampMax = "1.0"))
	float BalanceFactorMin = 0.60f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Resolution|Balance", meta = (ClampMin = "1.0", ClampMax = "3.0"))
	float BalanceFactorMax = 1.40f;

	// =========================================================================
	// 6.1 LT jockey (DefendHook) stance
	// =========================================================================
	/** LT pressed past this counts as held (0-1 trigger travel). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Jockey", meta = (ClampMin = "0.05", ClampMax = "0.95"))
	float JockeyTriggerThreshold = 0.35f;

	/** Top speed while jockeying (cm/s): a shuffle that stays goal-side, faster than the LB guard. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Jockey", meta = (ClampMin = "150.0", ClampMax = "770.0"))
	float JockeyMaxSpeedCmS = 450.f;

	/** Held this long, the stance is set: the next tackle gets the jockey credit (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Jockey", meta = (ClampMin = "0.0", ClampMax = "1.5"))
	float JockeySetSec = 0.25f;

	/** Success multiplier for a tackle from a set stance. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Jockey", meta = (ClampMin = "1.0", ClampMax = "2.0"))
	float JockeySuccessScale = 1.15f;

	// =========================================================================
	// 6.0 Fouls
	// =========================================================================
	/** Chance a stick at an in-hand carrier catches the hand or arm: from his carry-hand side, the other side, behind. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fouls", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float HandContactChanceCarrySide = 0.55f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fouls", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float HandContactChanceOffSide = 0.25f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fouls", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float HandContactChanceBehind = 0.30f;

	/** A missed flick or hook later than this pulls across the man (s). A hook after the strike's contact is just too late. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fouls", meta = (ClampMin = "0.0", ClampMax = "0.5"))
	float PullingLateSec = 0.14f;

	/** Chance a late missed flick or hook is whistled for pulling. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fouls", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float PullingChanceLate = 0.30f;

	/** Chance a missed flick from behind (past BehindAngleDeg) is whistled for pulling. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fouls", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float PullingChanceBehind = 0.20f;

	/** Approach angle beyond which a tackle counts as from behind (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fouls", meta = (ClampMin = "90.0", ClampMax = "180.0"))
	float BehindAngleDeg = 135.f;

	/** A shoulder is side-on between these approach angles (degrees). Outside them at charging speed it is a foul. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fouls", meta = (ClampMin = "0.0", ClampMax = "90.0"))
	float ShoulderSideMinDeg = 50.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fouls", meta = (ClampMin = "90.0", ClampMax = "180.0"))
	float ShoulderSideMaxDeg = 130.f;

	/** Charging speed (cm/s): slower shoulder contact is a nudge, never a foul or a dispossession. Phase 2 value. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fouls", meta = (ClampMin = "50.0", ClampMax = "600.0"))
	float ChargeMinSpeedCmS = 230.f;

	/** A loose or dropping ball within this of both players means they are both playing it (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fouls", meta = (ClampMin = "50.0", ClampMax = "800.0"))
	float PlayingBallDistCm = 300.f;

	/** Chance a failed late block in front of the striker takes the swing. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Fouls", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float BlockStruckChance = 0.35f;

	// =========================================================================
	// Outcome physics and recovery
	// =========================================================================
	/** Ball off the bas after a flick: along the line of the tackle, sideways and up (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome")
	FVector FlickBallVelocity = FVector(480.0, 380.0, 145.0);

	/** Ball dropped from a hooked strike (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome")
	FVector HookBallVelocity = FVector(-120.0, 160.0, 90.0);

	/** Ball deflected off a block, back toward the striker and up (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome")
	FVector BlockBallVelocity = FVector(320.0, 420.0, 190.0);

	/** Ball spilled by a shoulder (cm/s). Phase 2 value. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome")
	FVector ShoulderBallVelocity = FVector(480.0, 410.0, 145.0);

	/** Ball knocked on by a ground flick (cm/s along the stick, up). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome")
	FVector GroundFlickBallVelocity = FVector(520.0, 0.0, 60.0);

	/** A ground flick reaches a loose ball this far away (beyond the scoop reach), if a rival is closer to it (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome", meta = (ClampMin = "100.0", ClampMax = "400.0"))
	float GroundFlickReachCm = 260.f;

	/** Impulse on the carrier: stick contact, shoulder, nudge (cm/s). Phase 2 values. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome", meta = (ClampMin = "0.0", ClampMax = "1000.0"))
	float StickImpulseCmS = 125.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome", meta = (ClampMin = "0.0", ClampMax = "1000.0"))
	float ShoulderImpulseCmS = 455.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome", meta = (ClampMin = "0.0", ClampMax = "1000.0"))
	float NudgeImpulseCmS = 235.f;

	/** Carrier recovery: dispossessed by the stick, by the shoulder; knocked off balance; nudged or brushed (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float StickWonRecoverySec = 0.52f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float ShoulderWonRecoverySec = 0.68f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float OffBalanceRecoverySec = 0.45f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float BrushRecoverySec = 0.20f;

	/** Tackler: brief follow-through after winning it; overreach after a whiff; struck by a failed block (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float TacklerFollowThroughSec = 0.14f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float WhiffRecoverySec = 0.30f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float StruckRecoverySec = 0.45f;

	/** Follow-through push back on the tackler after a win (cm/s). Phase 2 value. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outcome", meta = (ClampMin = "0.0", ClampMax = "500.0"))
	float FollowThroughPushCmS = 60.f;

	// =========================================================================
	// 6.0 Strike toss window
	// =========================================================================
	/** Toss-to-contact time with an opponent at or inside TossPressureNearCm (s; spec 0.25-0.4 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "StrikeToss", meta = (ClampMin = "0.25", ClampMax = "0.40"))
	float TossWindowPressuredSec = 0.26f;

	/** Toss-to-contact time with no opponent inside TossPressureFarCm (s): longer when unpressured. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "StrikeToss", meta = (ClampMin = "0.25", ClampMax = "0.40"))
	float TossWindowUnpressuredSec = 0.34f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "StrikeToss", meta = (ClampMin = "50.0", ClampMax = "1000.0"))
	float TossPressureNearCm = 200.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "StrikeToss", meta = (ClampMin = "100.0", ClampMax = "2000.0"))
	float TossPressureFarCm = 800.f;

	// =========================================================================
	// AI tackling (the same rules; Phase 2 telegraph and cooldown come from the difficulty preset)
	// =========================================================================
	/** An AI tries a stick tackle inside this fraction of the stick reach. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.3", ClampMax = "1.0"))
	float AIStickReachFrac = 0.85f;

	/** An AI shoulders inside this fraction of the shoulder reach. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.3", ClampMax = "1.0"))
	float AIShoulderReachFrac = 0.90f;

	/** An AI shoulders only this far inside the side-on band (degrees), so a carrier pulling away cannot turn it into a charge from behind. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.0", ClampMax = "40.0"))
	float AIShoulderAngleMarginDeg = 20.f;

	/** An AI flicks a solo only from within this angle of the carrier's front (degrees): not from directly behind. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "30.0", ClampMax = "180.0"))
	float AIFlickMaxAngleDeg = 125.f;

	/** AI reaction to a strike toss: skill 0 and skill 1 (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.0", ClampMax = "0.5"))
	float AIReactionMaxSec = 0.22f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.0", ClampMax = "0.5"))
	float AIReactionMinSec = 0.10f;

	/** Spread of an AI's tackle timing about the ideal instant: skill 0 and skill 1 (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.0", ClampMax = "0.5"))
	float AITimingSigmaMaxSec = 0.16f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.0", ClampMax = "0.5"))
	float AITimingSigmaMinSec = 0.06f;

	// =========================================================================
	// 6.2 Feedback
	// =========================================================================
	/** Context icon above the target (a user setting: pause menu X and hurl.Tackle.Icon). Default on. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Feedback")
	bool bShowContextIconByDefault = true;

	/** Height of the icon above the target's origin (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Feedback", meta = (ClampMin = "60.0", ClampMax = "300.0"))
	float IconHeightCm = 150.f;

	/** Tackle sound volumes and pitch: won, missed, foul, clash of hurleys. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Feedback", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float WonVolume = 0.72f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Feedback", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float MissVolume = 0.30f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Feedback", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float FoulVolume = 0.60f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Feedback", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float ClashIntensity = 0.90f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Feedback", meta = (ClampMin = "0.25", ClampMax = "2.0"))
	float WonPitch = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Feedback", meta = (ClampMin = "0.25", ClampMax = "2.0"))
	float MissPitch = 1.35f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Feedback", meta = (ClampMin = "0.25", ClampMax = "2.0"))
	float FoulPitch = 0.80f;

	/** Slow-motion replays of whistled tackles (a user setting: hurl.Replay.TackleSlowMo). Default on. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay")
	bool bTackleReplaysByDefault = true;

	/** Playback rate of a tackle replay (score replays use 0.45). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "0.1", ClampMax = "1.0"))
	float TackleReplayTimeScale = 0.30f;

	/** Length of a tackle replay on screen (s): about 1 s of play at 0.30. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Replay", meta = (ClampMin = "0.5", ClampMax = "8.0"))
	float TackleReplayDurationSec = 3.2f;

	// =========================================================================
	// Pure model (game and tests)
	// =========================================================================
	/** Toss-to-contact window for a strike with the nearest opponent this far away (s). */
	float ComputeTossWindowSec(float NearestOpponentCm) const;

	/** The stick tackle X plays against this ball state from this angle (StickAtHand for the hand, None off the carrier). */
	EHurlTackleKind SelectStickTackle(EHurlTackleBallState BallState, float ApproachAngleDeg) const;

	/** Can a tackle of this kind ever win the ball in this ball state? (The 6.0 rule table.) */
	static bool CanWinBall(EHurlTackleKind Kind, EHurlTackleBallState BallState);

	float ComputeTimingFactor(float TimingErrorSec) const;
	/** The ideal instant of a hook or block, before the strike's contact (s); 0 for other tackles. */
	float GetIdealLeadSec(EHurlTackleKind Kind) const;
	/** A hook or block that lands after the strike's contact (later than its ideal lead), or a tackle that met nothing. */
	bool IsTooLate(const FHurlTackleContext& Ctx) const;
	float ComputeAngleFactor(EHurlTackleKind Kind, float ApproachAngleDeg) const;
	float ComputeEscapeFactor(float CarrierEscapeSpeedCmS) const;
	float ComputeBalanceFactor(EHurlTackleKind Kind, float TacklerBalance, float CarrierBalance, float TacklerSkill) const;

	/** Shoulder legality from the angle, the charge speed and whether both are playing the ball. None when legal. */
	EHurlTackleFoul ClassifyShoulder(float ApproachAngleDeg, float ClosingSpeedCmS, bool bPlayingBall) const;
	bool IsShoulderCharge(float ClosingSpeedCmS) const { return ClosingSpeedCmS >= ChargeMinSpeedCmS; }
	bool IsSideOn(float ApproachAngleDeg) const { return ApproachAngleDeg >= ShoulderSideMinDeg && ApproachAngleDeg <= ShoulderSideMaxDeg; }

	float ComputeSuccessChance(const FHurlTackleContext& Ctx) const;
	/** Foul chance if the tackle does not win the ball (a whistled shoulder is decided by ClassifyShoulder). */
	float ComputeFoulChance(const FHurlTackleContext& Ctx) const;

	/** Resolves a tackle: always draws exactly TackleDrawCount values from Rng (success, then foul / side effect). */
	FHurlTackleResult ResolveTackle(const FHurlTackleContext& Ctx, FRandomStream& Rng) const;
	static constexpr int32 TackleDrawCount = 2;

	/** The AI's choice: which tackle (or None to keep pressing) by the same ball-state rules. */
	EHurlTackleKind ChooseAITackle(const FHurlAITackleInput& In) const;
	float ComputeAIReactionSec(float SkillFactor) const;
	float ComputeAITimingSigmaSec(float SkillFactor) const;
	/** Seeded AI timing error (s): always draws exactly AITimingDrawCount values. */
	float SampleAITimingErrorSec(float SkillFactor, FRandomStream& Rng) const;
	static constexpr int32 AITimingDrawCount = 2;

	/** Short on-screen name of a foul ("Striking the hand", "Pulling", "Charge from behind", ...). */
	static const TCHAR* GetFoulReason(EHurlTackleFoul Foul);
	static const TCHAR* GetKindName(EHurlTackleKind Kind);
	static const TCHAR* GetBallStateName(EHurlTackleBallState State);

	UHurlTackleTuning();
};
