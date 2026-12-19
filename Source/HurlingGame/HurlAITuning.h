#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "HurlAITuning.generated.h"

namespace HurlingMatch
{
	enum class EDifficulty : uint8;
}

UENUM(BlueprintType)
enum class EHurlReceptionKind : uint8
{
	None,
	CleanCatch,
	GroundLift,
	SetPiece
};

/**
 * Per-difficulty preset scaling reaction/control time, decision time, execution error sigma,
 * vision cone, scan rate, sprinting aggression, and match tactical thresholds (Phase 2.5).
 * Units: centimetres (cm = m * 100), cm/s, degrees, seconds, normalized fractions.
 */
USTRUCT(BlueprintType)
struct HURLINGGAME_API FHurlAIDifficultyPreset
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Preset")
	FName PresetName = TEXT("Club");

	// ---- 2.1 Reaction, Control & Decision ----
	/** First-touch control duration after a clean airborne catch (seconds; 0.25-0.45 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control", meta = (ClampMin = "0.10", ClampMax = "1.00"))
	float CleanCatchControlSec = 0.36f;

	/** First-touch control duration after gathering a ground ball needing jab/roll lift (seconds; 0.45-0.80 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control", meta = (ClampMin = "0.20", ClampMax = "1.50"))
	float GroundLiftControlSec = 0.65f;

	/** Additional control delay when an opponent is within ControlPressureRadiusCm (3 m) at reception (seconds; 0.15-0.30 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control", meta = (ClampMin = "0.05", ClampMax = "0.60"))
	float PressureControlPenaltySec = 0.24f;

	/** Base decision time after control completes, before player-awareness scaling (seconds; 0.20-0.60 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control", meta = (ClampMin = "0.15", ClampMax = "0.80"))
	float BaseDecisionTimeSec = 0.44f;

	/** Re-evaluation interval while continuing to carry or solo after initial decision phase (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control", meta = (ClampMin = "0.08", ClampMax = "0.80"))
	float ThinkRetryIntervalSec = 0.28f;

	/** Base probability of attempting an eligible first-time strike on a clean airborne ball while facing target (capped <= 0.25). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control", meta = (ClampMin = "0.0", ClampMax = "0.25"))
	float FirstTimeStrikeSkill = 0.12f;

	// ---- 2.2 Vision Cone & Scan Rate ----
	/** Total forward vision cone angle in degrees (Club = 140 deg -> +/- 70 deg half-angle). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vision", meta = (ClampMin = "60.0", ClampMax = "220.0"))
	float VisionConeDeg = 140.f;

	/** Minimum interval between periodic shoulder-check scans (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vision", meta = (ClampMin = "0.40", ClampMax = "4.00"))
	float ScanIntervalMinSec = 1.25f;

	/** Maximum interval between periodic shoulder-check scans (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vision", meta = (ClampMin = "0.50", ClampMax = "5.00"))
	float ScanIntervalMaxSec = 1.75f;

	// ---- 2.3 Execution Skill & Error Multipliers ----
	/** Normalized technical skill [0..1] (0 = low skill, 1 = elite). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Execution", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float SkillFactor = 0.48f;

	/** Multiplier applied to pass direction error sigma. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Execution", meta = (ClampMin = "0.40", ClampMax = "1.80"))
	float DirectionSigmaScale = 1.00f;

	/** Multiplier applied to pass power error sigma. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Execution", meta = (ClampMin = "0.40", ClampMax = "1.80"))
	float PowerSigmaScale = 1.00f;

	/** Multiplier applied to mishit probability. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Execution", meta = (ClampMin = "0.30", ClampMax = "2.00"))
	float MishitChanceScale = 1.00f;

	// ---- 2.4 & Tactical Match Parameters ----
	/** Maximum longitudinal point-shooting range for this preset (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tactics", meta = (ClampMin = "2000.0", ClampMax = "7500.0"))
	float PointRangeCm = 4500.f;

	/** Radius inside which an opponent counts as pressuring the carrier (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tactics", meta = (ClampMin = "200.0", ClampMax = "1000.0"))
	float PressRangeCm = 520.f;

	/** Base non-sprint chase run multiplier (true sprint ramps to SprintSpeed via stamina). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tactics", meta = (ClampMin = "0.70", ClampMax = "1.20"))
	float ChasePace = 0.98f;

	/** Cooldown after any AI tackle attempt: flick, hook, block or shoulder (seconds; Phase 6 rebalance). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tactics", meta = (ClampMin = "0.40", ClampMax = "3.00"))
	float TackleCooldownSec = 1.35f;

	/** Time an AI marker settles in reach before it flicks a solo or shoulders (seconds; Phase 6 rebalance). Hooks and blocks on a strike toss use the UHurlTackleTuning reaction instead. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tactics", meta = (ClampMin = "0.08", ClampMax = "0.80"))
	float TackleTelegraphSec = 0.28f;

	/** Willingness to engage stamina-consuming sprint [0..1]. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tactics", meta = (ClampMin = "0.20", ClampMax = "1.00"))
	float SprintAggression = 0.80f;
};

struct HURLINGGAME_API FHurlAIPassEvalInput
{
	FVector PasserPos = FVector::ZeroVector;
	FVector PasserForward = FVector::ForwardVector;
	FVector TargetPos = FVector::ZeroVector;
	FVector TargetVelocity = FVector::ZeroVector;
	FVector PreferredDir = FVector::ZeroVector;
	double AttackEnd = 1.0;
	float TimeOnBallSec = 0.f;
	float NearestOpponentToPasserCm = 10000.f;
	float NearestOpponentToTargetCm = 10000.f;
	float InterceptionRisk = 0.f;
	bool bRecentlyScanned = false;
	bool bIsPuckOut = false;
	bool bIsSetPiece = false;
};

struct HURLINGGAME_API FHurlAIPassEvalResult
{
	bool bEligible = false;
	bool bRejectedSwitchGate = false;
	double TotalScore = -1.e6;
	double DistancePenalty = 0.0;
	double SwitchPenalty = 0.0;
	double PressurePenalty = 0.0;
	double InterceptionPenalty = 0.0;
};

struct HURLINGGAME_API FHurlPassErrorContext
{
	float DistanceCm = 1200.f;
	float NearestOpponentCm = 1000.f;
	float PasserSpeedCmS = 0.f;
	bool bWeakSide = false;
	bool bIsHuman = false;
	bool bHandPass = false;
	/** Multiplies the final direction/power sigmas (strike or pass off the solo). */
	float SigmaScale = 1.f;
	bool bAllowMishit = true;
};

struct HURLINGGAME_API FHurlPassErrorSample
{
	float DirectionSigmaDeg = 0.f;
	float PowerSigmaFrac = 0.f;
	float MishitChance = 0.f;
	float DirectionErrorDeg = 0.f;
	float PowerMultiplier = 1.f;
	bool bMishit = false;
};

struct HURLINGGAME_API FHurlStaminaState
{
	float Value = 1.f;
	bool bExhausted = false;

	void Reset()
	{
		Value = 1.f;
		bExhausted = false;
	}
};

/**
 * Phase 2 Opposition AI & Human-Passing Tuning DataAsset (HurlingGame Playtest Fixes Plan).
 * Holds every tunable for 2.1 (control/decision/first-time strikes), 2.2 (vision cone, scanning,
 * pass scoring costs), 2.3 (Gaussian direction/power error, mishits, human assist limits),
 * 2.4 (AI sprinting & stamina), and 2.5 (Amateur / Club / Inter-county / All-Star presets).
 * Zero magic numbers in .cpp.
 */
UCLASS(BlueprintType)
class HURLINGGAME_API UHurlAITuning : public UDataAsset
{
	GENERATED_BODY()

public:
	UHurlAITuning();

	/** Returns /Game/Ashfield/Data/DA_HurlAITuning if present, else the CDO with verified defaults. */
	static const UHurlAITuning& GetDefault();

#if WITH_EDITOR
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Hurling|AI")
	static bool SaveDefaultAsset();
#endif

	// =========================================================================
	// 2.5 — Difficulty Presets (Amateur / Club / Inter-county / All-Star)
	// =========================================================================
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Difficulty")
	FHurlAIDifficultyPreset AmateurPreset;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Difficulty")
	FHurlAIDifficultyPreset ClubPreset;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Difficulty")
	FHurlAIDifficultyPreset InterCountyPreset;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Difficulty")
	FHurlAIDifficultyPreset AllStarPreset;

	// =========================================================================
	// 2.1 — Reaction, Control Phase, Awareness & First-Time Strikes
	// =========================================================================
	/** Opponent distance triggering reception control pressure penalty (cm; 3 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control", meta = (ClampMin = "100.0", ClampMax = "600.0"))
	float ControlPressureRadiusCm = 300.f;

	/** Ball height threshold distinguishing a clean airborne catch from a ground jab/roll lift (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control", meta = (ClampMin = "15.0", ClampMax = "90.0"))
	float CleanCatchMinHeightCm = 45.f;

	/** Minimum clamped decision time after control completes (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control", meta = (ClampMin = "0.10", ClampMax = "0.40"))
	float DecisionTimeMinSec = 0.20f;

	/** Maximum clamped decision time after control completes (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control", meta = (ClampMin = "0.30", ClampMax = "1.00"))
	float DecisionTimeMaxSec = 0.60f;

	/** Decision-time multiplier for lowest-awareness players (Awareness = 0). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control", meta = (ClampMin = "0.80", ClampMax = "1.60"))
	float AwarenessDecisionSlowScale = 1.25f;

	/** Decision-time multiplier for highest-awareness players (Awareness = 1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control", meta = (ClampMin = "0.45", ClampMax = "1.00"))
	float AwarenessDecisionFastScale = 0.72f;

	/** Hard cap on first-time strike probability across all skill levels (25% max per spec 2.1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control|FirstTime", meta = (ClampMin = "0.0", ClampMax = "0.25"))
	float MaxFirstTimeStrikeProbability = 0.25f;

	/** Minimum incoming airborne ball height for a legal first-time strike (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control|FirstTime", meta = (ClampMin = "30.0", ClampMax = "120.0"))
	float FirstTimeStrikeMinHeightCm = 55.f;

	/** Maximum incoming airborne ball height for a legal first-time strike (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control|FirstTime", meta = (ClampMin = "110.0", ClampMax = "240.0"))
	float FirstTimeStrikeMaxHeightCm = 175.f;

	/** Maximum angle between player forward and target direction to allow a first-time strike (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control|FirstTime", meta = (ClampMin = "10.0", ClampMax = "80.0"))
	float FirstTimeStrikeMaxFacingAngleDeg = 38.f;

	/** Awareness scaling bounds applied to first-time strike probability before clamping to MaxFirstTimeStrikeProbability. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control|FirstTime", meta = (ClampMin = "0.40", ClampMax = "1.00"))
	float FirstTimeAwarenessMinScale = 0.70f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control|FirstTime", meta = (ClampMin = "1.00", ClampMax = "1.50"))
	float FirstTimeAwarenessMaxScale = 1.15f;

	/** Playmaker/midfield/centre-spine baseline awareness [0..1]. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control|Awareness", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float AwarenessSpinePlayer = 0.85f;

	/** Goalkeeper baseline awareness [0..1]. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control|Awareness", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float AwarenessKeeper = 0.72f;

	/** Wing / corner outfielder baseline awareness [0..1]. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control|Awareness", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float AwarenessWidePlayer = 0.45f;

	/** Small archetype bonus added/subtracted to player awareness. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control|Awareness", meta = (ClampMin = "0.0", ClampMax = "0.25"))
	float AwarenessArchetypeSpan = 0.12f;

	// =========================================================================
	// 2.2 — Vision Cone, Shoulder Scans & Pass Selection Scoring
	// =========================================================================
	/** Duration a scanned teammate remains remembered outside the forward vision cone (seconds; 1.5 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vision", meta = (ClampMin = "0.50", ClampMax = "3.00"))
	float ScanMemorySec = 1.50f;

	/** Duration of the short head-turn animation hook triggered on each AI scan (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vision", meta = (ClampMin = "0.15", ClampMax = "0.80"))
	float ScanHeadTurnDurationSec = 0.35f;

	/** Head-look blend weight during an active AI scan head turn (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vision", meta = (ClampMin = "0.20", ClampMax = "1.00"))
	float ScanHeadTurnLookWeight = 0.88f;

	/** Lateral yaw offset of a shoulder-check scan look point from player forward (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vision", meta = (ClampMin = "45.0", ClampMax = "145.0"))
	float ScanHeadTurnAngleDeg = 98.f;

	/** Half-angle around the scan look direction that gets registered into scan memory (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vision", meta = (ClampMin = "30.0", ClampMax = "110.0"))
	float ScanSweepHalfAngleDeg = 72.f;

	/** Look distance for the scan head-turn world target (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vision", meta = (ClampMin = "300.0", ClampMax = "2500.0"))
	float ScanLookDistanceCm = 900.f;

	/** Maximum distance at which teammates can be remembered during a shoulder scan (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vision", meta = (ClampMin = "1500.0", ClampMax = "6500.0"))
	float ScanMaxRangeCm = 4600.f;

	/** Minimum pass distance in open play (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "100.0", ClampMax = "500.0"))
	float MinPassDistanceCm = 240.f;

	/** Minimum puck-out pass distance (cm; > 13 m rule + margin). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "1350.0", ClampMax = "2500.0"))
	float PuckOutMinPassDistanceCm = 1450.f;

	/** Maximum pass distance evaluated by AI (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "3000.0", ClampMax = "7500.0"))
	float MaxPassDistanceCm = 5600.f;

	/** Short-to-medium preferred pass distance window (cm; peaks preference between 7 m and 24 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "300.0", ClampMax = "2000.0"))
	float IdealPassDistMinCm = 700.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "1200.0", ClampMax = "3600.0"))
	float IdealPassDistMaxCm = 2400.f;

	/** Utility bonus for targets sitting inside the preferred short/medium band. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float ShortMediumBonus = 0.65f;

	/** Utility bonus per metre of forward attacking gain (normalized by 25 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float ForwardProgressWeight = 0.95f;

	/** Utility bonus for open space around the receiver, capped at ReceiverSpaceCapCm. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float ReceiverSpaceWeight = 0.85f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "400.0", ClampMax = "2500.0"))
	float ReceiverSpaceCapCm = 1200.f;

	/** Optional alignment weight when a preferred direction is supplied. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float PreferredDirWeight = 0.45f;

	/** Mild base distance cost divisor below 40 m (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "1500.0", ClampMax = "8000.0"))
	float BaseDistanceCostDivisorCm = 4200.f;

	/** Threshold above which distance penalty grows steeply (cm; 40 m per spec 2.2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "2500.0", ClampMax = "5500.0"))
	float LongPassPenaltyStartCm = 4000.f;

	/** Linear distance penalty per metre beyond LongPassPenaltyStartCm. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float LongPassSteepLinearPerM = 0.24f;

	/** Quadratic distance penalty per metre^2 beyond LongPassPenaltyStartCm. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "0.0", ClampMax = "0.5"))
	float LongPassSteepQuadPerM2 = 0.025f;

	/** Lateral distance threshold defining a cross-field switch (cm; 35 m per spec 2.2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Switch", meta = (ClampMin = "2000.0", ClampMax = "5000.0"))
	float CrossFieldSwitchLateralCm = 3500.f;

	/** Minimum time carrier must hold the ball before attempting a cross-field switch (seconds; 1.0 s per spec 2.2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Switch", meta = (ClampMin = "0.20", ClampMax = "3.00"))
	float CrossFieldSwitchMinTimeOnBallSec = 1.00f;

	/** Minimum distance to nearest opponent before attempting a cross-field switch (cm; 6 m per spec 2.2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Switch", meta = (ClampMin = "200.0", ClampMax = "1200.0"))
	float CrossFieldSwitchMinOpponentDistCm = 600.f;

	/** Additional score penalty applied to allowed cross-field switches so they remain tactical exceptions. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Switch", meta = (ClampMin = "0.0", ClampMax = "5.0"))
	float CrossFieldSwitchScorePenalty = 1.35f;

	/** Pressure outer/inner radii for pass-scoring pressure penalty (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Pressure", meta = (ClampMin = "300.0", ClampMax = "1000.0"))
	float PassScorePressureOuterCm = 600.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Pressure", meta = (ClampMin = "80.0", ClampMax = "400.0"))
	float PassScorePressureInnerCm = 180.f;

	/** Pass distance below which pressure penalty is minimal (safe short outlet, cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Pressure", meta = (ClampMin = "200.0", ClampMax = "1500.0"))
	float PressureShortSafeDistCm = 800.f;

	/** Distance normalization span for pressure far-pass penalty (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Pressure", meta = (ClampMin = "800.0", ClampMax = "4000.0"))
	float PressureFarDistSpanCm = 2200.f;

	/** Weight of pressure penalty when attempting longer passes while closed down. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Pressure", meta = (ClampMin = "0.0", ClampMax = "4.0"))
	float PressureFarPassPenaltyWeight = 1.15f;

	/** Base corridor half-width along pass line for interception-lane checks (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Interception", meta = (ClampMin = "80.0", ClampMax = "500.0"))
	float InterceptionCorridorBaseCm = 175.f;

	/** Additional corridor expansion per second of ball flight time (cm/s; defender closing reach). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Interception", meta = (ClampMin = "0.0", ClampMax = "500.0"))
	float InterceptionCorridorPerFlightSecCm = 180.f;

	/** Hard-block radius right on the pass line adding extra risk (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Interception", meta = (ClampMin = "40.0", ClampMax = "200.0"))
	float InterceptionDirectBlockCm = 105.f;

	/** Cost multiplier applied to accumulated interception-lane risk. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Interception", meta = (ClampMin = "0.0", ClampMax = "6.0"))
	float InterceptionRiskWeight = 1.85f;

	/** Nominal pass speed used to estimate flight time for interception checks (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Interception", meta = (ClampMin = "800.0", ClampMax = "3000.0"))
	float HandPassNominalSpeedCmS = 1550.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Interception", meta = (ClampMin = "1000.0", ClampMax = "3500.0"))
	float HurleyPassNominalSpeedCmS = 1950.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Interception", meta = (ClampMin = "0.10", ClampMax = "0.60"))
	float PassFlightMinSec = 0.22f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring|Interception", meta = (ClampMin = "0.60", ClampMax = "2.50"))
	float PassFlightMaxSec = 1.28f;

	// ---- Carrier Decision Preferences (Carry/Solo vs Pass vs Shot) ----
	/** Minimum candidate pass score required before AI will choose a pass when unpressured. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision")
	float MinOpenPassScore = 0.55f;

	/** Minimum candidate pass score required before AI will release under pressure or carry deadline. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision")
	float MinUrgentPassScore = -0.35f;

	/** Pass score threshold needed to prefer an immediate pass over carrying/soloing into open space. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision")
	float PreferPassOverCarryScore = 1.45f;

	/** Minimum time on ball before an unpressured outfield carrier looks to offload instead of carrying (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision", meta = (ClampMin = "0.30", ClampMax = "2.50"))
	float UnpressuredMinCarrySec = 1.48f;

	/** Carry meter fraction at which an unpressured carrier attempts a solo run (with no returns left it must strike off the hurley). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision", meta = (ClampMin = "0.20", ClampMax = "0.85"))
	float SoloAttemptCarryFraction = 0.40f;

	/** Carry meter fraction at which carrier prioritizes passing over continuing to carry. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision", meta = (ClampMin = "0.30", ClampMax = "0.90"))
	float PassUrgencyCarryFraction = 0.62f;

	/** Carry meter fraction at which carrier must clear if no pass or solo is available. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision", meta = (ClampMin = "0.50", ClampMax = "0.95"))
	float ForcedClearCarryFraction = 0.76f;

	/** Forward cone clearance distance checked when deciding whether carrier has open lane to run/solo (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision", meta = (ClampMin = "200.0", ClampMax = "1200.0"))
	float CarryLaneClearDistCm = 520.f;

	/** Close-in opponent distance that makes carrier urgently look to pass/clear rather than solo (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision", meta = (ClampMin = "150.0", ClampMax = "600.0"))
	float ClosePressureDistCm = 220.f;

	/** AI solo hold duration on the bas (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision", meta = (ClampMin = "0.25", ClampMax = "1.50"))
	float AISoloHoldDurationSec = 0.72f;

	/** Shot decision constants (migrated from HurlingMatch.cpp). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision|Shot")
	float ShotMinRangeCm = 375.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision|Shot")
	float ShotMinForwardDot = 0.72f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision|Shot")
	float PressuredShotMaxRangeCm = 3200.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision|Shot")
	float GoalAttemptRangeCm = 1700.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision|Shot")
	float GoalAttemptMaxYUnpressuredCm = 730.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision|Shot")
	float GoalAttemptMaxYPressuredCm = 440.f;

	/** Meter value for AI goal attempts: struck hard, at the top of the clean (pre-overcharge) zone. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision|Shot")
	float GoalShotPower = 0.90f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision|Shot")
	float ClearForwardDistCm = 2800.f;

	// =========================================================================
	// 2.3 — Execution Error & Mishits (AI Both Teams + Human Assist Limits)
	// =========================================================================
	/** Minimum direction error sigma (degrees; elite, unpressured, short = 1.5 deg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError", meta = (ClampMin = "0.2", ClampMax = "5.0"))
	float DirectionErrorSigmaMinDeg = 1.5f;

	/** Maximum baseline direction error sigma (degrees; average, pressured, long = 6.0 deg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError", meta = (ClampMin = "2.0", ClampMax = "12.0"))
	float DirectionErrorSigmaMaxDeg = 6.0f;

	/** Minimum power error sigma as a fraction of nominal launch speed (4% = 0.04). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError", meta = (ClampMin = "0.01", ClampMax = "0.10"))
	float PowerErrorSigmaMinFrac = 0.04f;

	/** Maximum baseline power error sigma as a fraction of nominal launch speed (12% = 0.12). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError", meta = (ClampMin = "0.04", ClampMax = "0.25"))
	float PowerErrorSigmaMaxFrac = 0.12f;

	/** Minimum mishit probability (2% = 0.02, elite & unpressured). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Mishit", meta = (ClampMin = "0.0", ClampMax = "0.10"))
	float MishitChanceMin = 0.02f;

	/** Maximum baseline mishit probability (6% = 0.06, average & pressured). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Mishit", meta = (ClampMin = "0.01", ClampMax = "0.15"))
	float MishitChanceMax = 0.06f;

	/** Under-hit mishit power multiplier range (centered around 40% power per spec 2.3). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Mishit", meta = (ClampMin = "0.20", ClampMax = "0.70"))
	float MishitUnderhitPowerMin = 0.35f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Mishit", meta = (ClampMin = "0.30", ClampMax = "0.80"))
	float MishitUnderhitPowerMax = 0.48f;

	/** Skewed mishit extra angular deviation range (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Mishit", meta = (ClampMin = "5.0", ClampMax = "30.0"))
	float MishitSkewMinDeg = 12.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Mishit", meta = (ClampMin = "8.0", ClampMax = "40.0"))
	float MishitSkewMaxDeg = 22.f;

	/** Power multiplier range applied on skewed mishits. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Mishit", meta = (ClampMin = "0.50", ClampMax = "1.00"))
	float MishitSkewPowerMin = 0.72f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Mishit", meta = (ClampMin = "0.60", ClampMax = "1.10"))
	float MishitSkewPowerMax = 0.92f;

	/** Extra small angle skew applied to under-hit scuffed mishits (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Mishit", meta = (ClampMin = "0.0", ClampMax = "18.0"))
	float MishitUnderhitSkewDeg = 6.5f;

	/** Error scaling reference distances (cm: short -> 0, long -> 1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "200.0", ClampMax = "1500.0"))
	float ErrorShortDistCm = 700.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "2500.0", ClampMax = "6000.0"))
	float ErrorLongDistCm = 4200.f;

	/** Error scaling pressure distances (cm: >= outer -> 0, <= inner -> 1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "300.0", ClampMax = "1000.0"))
	float ErrorPressureOuterCm = 600.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "80.0", ClampMax = "350.0"))
	float ErrorPressureInnerCm = 160.f;

	/** Error scaling passer speed range (cm/s: <= slow -> 0, >= fast -> 1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "50.0", ClampMax = "350.0"))
	float ErrorSlowSpeedCmS = 180.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "500.0", ClampMax = "900.0"))
	float ErrorFastSpeedCmS = 770.f;

	/** Relative weights for severity factors (sum normalized inside ComputeErrorSeverity01). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float ErrorWeightDistance = 0.34f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float ErrorWeightPressure = 0.28f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float ErrorWeightSpeed = 0.16f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float ErrorWeightWeakSide = 0.14f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float ErrorWeightSkill = 0.26f;

	/** Hand-pass error reduction multiplier (short one-handed flicks have tighter natural spread). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "0.30", ClampMax = "1.00"))
	float HandPassErrorScale = 0.85f;

	/** Weak-side local aim angle threshold in degrees (matches HurlingPlayer weak-side skill threshold). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "-90.0", ClampMax = "-10.0"))
	float WeakSideAngleThresholdDeg = -28.f;

	/** Normal distribution clamp in standard deviations (prevents extreme tails). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "2.0", ClampMax = "5.0"))
	float NormalClampSigmas = 3.2f;

	/** Vertical-velocity coupling of power error on normal passes vs mishits (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float PowerErrorVertCoupling = 0.45f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Mishit", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float MishitPowerVertCoupling = 0.55f;

	/** Look-ahead horizon (seconds) used by an AI pass receiver adjusting toward the live airborne sliotar. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina|Paces", meta = (ClampMin = "0.05", ClampMax = "0.80"))
	float ReceiverFlightTrackHorizonSec = 0.25f;

	/** Blend weight pulling AI receiver's run target from intended PassRunTarget toward live ball trajectory (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina|Paces", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float ReceiverLiveBallTrackWeight = 0.22f;

	/** Bounds on non-mishit power multiplier. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "0.50", ClampMax = "0.95"))
	float NormalPowerMinMult = 0.70f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|Scaling", meta = (ClampMin = "1.05", ClampMax = "1.50"))
	float NormalPowerMaxMult = 1.30f;

	// ---- Human Pass Assist Limits (2.3) ----
	/** Maximum stick-to-teammate half-angle accepted by human pass assist in open play (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|HumanAssist", meta = (ClampMin = "15.0", ClampMax = "75.0"))
	float HumanPassAssistMaxAngleDeg = 46.f;

	/** Wider stick-to-teammate half-angle on set pieces / short hand-passes (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|HumanAssist", meta = (ClampMin = "25.0", ClampMax = "80.0"))
	float HumanPassAssistSetPieceAngleDeg = 60.f;

	/** Fraction of AI pass error sigma applied as human assist scatter (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|HumanAssist", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float HumanAssistErrorScale = 0.35f;

	/** Maximum direction error sigma on human assisted passes (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|HumanAssist", meta = (ClampMin = "0.5", ClampMax = "6.0"))
	float HumanAssistMaxDirSigmaDeg = 2.4f;

	/** Maximum power error sigma on human assisted passes (fraction). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|HumanAssist", meta = (ClampMin = "0.01", ClampMax = "0.12"))
	float HumanAssistMaxPowerSigmaFrac = 0.05f;

	/** Multiplier on mishit chance for human passes (zero below HumanCleanShortSafeDistCm when unpressured). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|HumanAssist", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float HumanAssistMishitScale = 0.25f;

	/** Distance below which a clean unpressured human pass never mishits (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ExecutionError|HumanAssist", meta = (ClampMin = "500.0", ClampMax = "2500.0"))
	float HumanCleanShortSafeDistCm = 1600.f;

	// =========================================================================
	// 2.4 — AI Sprinting & Stamina
	// =========================================================================
	/** Stamina drain rate per second at full SprintRamp = 1.0 (fraction/sec; 0.16 => ~6.25 s sprint). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina", meta = (ClampMin = "0.03", ClampMax = "0.50"))
	float StaminaDrainPerSec = 0.16f;

	/** Stamina recovery rate per second while jogging / running below sprint (fraction/sec). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina", meta = (ClampMin = "0.02", ClampMax = "0.40"))
	float StaminaRecoverJogPerSec = 0.09f;

	/** Stamina recovery rate per second while walking or idle (fraction/sec). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina", meta = (ClampMin = "0.04", ClampMax = "0.50"))
	float StaminaRecoverIdlePerSec = 0.15f;

	/** Speed below which idle stamina recovery rate applies (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina", meta = (ClampMin = "50.0", ClampMax = "300.0"))
	float StaminaIdleSpeedThresholdCmS = 180.f;

	/** Stamina hysteresis threshold required to re-enter sprint after exhaustion (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina", meta = (ClampMin = "0.10", ClampMax = "0.60"))
	float StaminaSprintResumeThreshold = 0.26f;

	/** Minimum distance to destination before an AI hurler engages sprint (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina", meta = (ClampMin = "100.0", ClampMax = "800.0"))
	float AISprintMinDistanceCm = 240.f;

	/** Distance below which open-play passes use hand-pass nominal speed/assist (cm; 12.5 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "PassScoring", meta = (ClampMin = "500.0", ClampMax = "2000.0"))
	float HandPassMaxRangeCm = 1250.f;

	/** Maximum distance within which a support chaser sprints after the breakdown (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina", meta = (ClampMin = "500.0", ClampMax = "3000.0"))
	float AISprintSupportMaxDistanceCm = 1600.f;

	/** Maximum chase distance within which a primary chaser sprints after the ball/carrier (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina", meta = (ClampMin = "800.0", ClampMax = "5000.0"))
	float AISprintChaseMaxDistanceCm = 2800.f;

	/** Minimum run distance before an attacking outlet sprints to their support spot (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina", meta = (ClampMin = "200.0", ClampMax = "1500.0"))
	float AISprintOutletMinDistanceCm = 460.f;

	/** Minimum out-of-position depth behind defensive shape triggering recovery sprint (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina", meta = (ClampMin = "300.0", ClampMax = "2000.0"))
	float AISprintRecoverThresholdCm = 720.f;

	/** Minimum stamina required for an open-field carrier to trigger a sprint burst (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina", meta = (ClampMin = "0.15", ClampMax = "0.90"))
	float AISprintCarrierMinStamina = 0.42f;

	/** Distance within which carrier steers laterally/away from nearest defender to evade tackle (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision|Evasion", meta = (ClampMin = "150.0", ClampMax = "900.0"))
	float CarrierEvadeRadiusCm = 550.f;

	/** Weight of away-from-defender evasion vector blended with attacking drive when evading (0..2). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CarrierDecision|Evasion", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float CarrierEvadeWeight = 1.45f;

	/** Distance within which a closing AI defender drops from full sprint into controlled jockeying before tackling (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina", meta = (ClampMin = "120.0", ClampMax = "600.0"))
	float AIDefenderJockeyDistCm = 300.f;

	/** Minimum carrier time on ball before an AI chaser's poke telegraph begins counting (prevents mid-lift instant strips, seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina", meta = (ClampMin = "0.0", ClampMax = "1.20"))
	float AITackleMinCarrierHoldSec = 0.45f;

	/** Base non-sprint paces for match roles (migrated from HurlingMatch.cpp literals). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina|Paces", meta = (ClampMin = "0.40", ClampMax = "1.10"))
	float CarrierBasePace = 0.90f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina|Paces", meta = (ClampMin = "0.50", ClampMax = "1.10"))
	float ReceiverRunPace = 0.96f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina|Paces", meta = (ClampMin = "0.50", ClampMax = "1.10"))
	float OutletRunPace = 0.92f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina|Paces", meta = (ClampMin = "0.50", ClampMax = "1.10"))
	float ShapeAttackPace = 0.83f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina|Paces", meta = (ClampMin = "0.50", ClampMax = "1.10"))
	float ShapeDefendPace = 0.87f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina|Paces", meta = (ClampMin = "0.50", ClampMax = "1.10"))
	float SupportChaserPaceScale = 0.94f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Stamina|Paces", meta = (ClampMin = "0.50", ClampMax = "1.10"))
	float KeeperCoverPace = 0.90f;

	// RF4: AI match literals (HurlMatchDirector / AHurlingPlayer::TickAIScan), each default the literal it replaced,
	// with that literal's exact type. Not serialized in DA_HurlAITuning, so the asset loads these class defaults.

	/** An AI free or 65 is shot at goal only inside this distance of the goal line (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|SetPiece", meta = (ClampMin = "2000.0", ClampMax = "12000.0"))
	double SetPieceShotMaxRangeCm = 6700.0;

	/** An AI free or 65 is shot only when the direction to goal is at least this square to the end line (dot). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|SetPiece", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	double SetPieceShotMinForwardDot = 0.72;

	/** A set piece that isn't shot is aimed back infield by its lateral position over this span (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|SetPiece", meta = (ClampMin = "1000.0", ClampMax = "8000.0"))
	double SetPieceAimLateralSpanCm = 3900.0;

	/** A set piece that can't be passed is cleared this far along its aim (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|SetPiece", meta = (ClampMin = "500.0", ClampMax = "6000.0"))
	double SetPieceClearDistCm = 3000.0;

	/** Team play: seconds before the AI takes a home set piece the human hasn't played. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|SetPiece", meta = (ClampMin = "1.0", ClampMax = "20.0"))
	float SetPieceHomeTakerTimeoutSec = 6.f;

	/** Seconds the away (AI) set-piece taker waits before playing it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|SetPiece", meta = (ClampMin = "0.1", ClampMax = "5.0"))
	float SetPieceAwayTakerDelaySec = 0.75f;

	/** Lower bound of the random first shoulder-scan cooldown seeded at a match reset (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vision", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float InitialScanCooldownMinSec = 0.15f;

	/** Height above the hurler of a shoulder scan's look target (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vision", meta = (ClampMin = "50.0", ClampMax = "250.0"))
	double ScanLookHeightCm = 150.0;

	/** Distance used for the nearest opponent when the carrier has none (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Carrier", meta = (ClampMin = "1000.0", ClampMax = "40000.0"))
	double NoOpponentDistanceCm = 10000.0;

	/** An opponent inside CarryLaneClearDistCm blocks the carrier's lane when this far ahead upfield (dot). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Carrier", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	double CarryLaneBlockMinDot = 0.55;

	/** A clearance pulls back toward the centre by this fraction of the carrier's lateral position. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Carrier", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	double ClearCentreFactor = 0.40;

	/** The AI carrier's drive bends infield by his lateral position over this span (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Carrier", meta = (ClampMin = "1000.0", ClampMax = "8000.0"))
	double CarrierDriveLateralSpanCm = 3000.0;

	/** Largest infield bend of the AI carrier's drive direction (lateral component before normalising). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Carrier", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	double CarrierDriveMaxLateral = 0.45;

	/** Lateral pull toward the open side while the AI carrier evades a close defender. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Carrier", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	double CarrierEvadeOpenSideLateral = 0.45;

	/** How far ahead along his drive direction the AI carrier steers (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Carrier", meta = (ClampMin = "200.0", ClampMax = "3000.0"))
	double CarrierDriveLookAheadCm = 950.0;

	/** A ball above this height is chased at its longer high-ball lead (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Pursuit", meta = (ClampMin = "30.0", ClampMax = "400.0"))
	double PursuitHighBallHeightCm = 120.0;

	/** Seconds of flight a chaser leads a high ball by. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Pursuit", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	double PursuitHighBallHorizonSec = 0.55;

	/** Seconds of flight a chaser leads a low ball by. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Pursuit", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	double PursuitLowBallHorizonSec = 0.18;

	/** Seconds of the carrier's velocity a chaser leads him by. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Pursuit", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	double PursuitCarrierLeadSec = 0.15;

	/** Longest lead a chaser takes on a loose or flying ball (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Pursuit", meta = (ClampMin = "200.0", ClampMax = "4000.0"))
	double PursuitMaxLeadCm = 1450.0;

	/** A new nearest hurler takes over the chase only when this much closer than the current chaser (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Chase", meta = (ClampMin = "0.0", ClampMax = "1500.0"))
	double ChaserSwitchHysteresisCm = 360.0;

	/** The second chaser joins a breakdown only from within this distance (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Chase", meta = (ClampMin = "300.0", ClampMax = "5000.0"))
	double SupportChaserMaxRangeCm = 1650.0;

	/** The second chaser's spot sits this far goal-side of the pursuit point (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Chase", meta = (ClampMin = "0.0", ClampMax = "800.0"))
	double SupportSpotDepthCm = 180.0;

	/** The second chaser's spot sits this far to his side of the pursuit point (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Chase", meta = (ClampMin = "0.0", ClampMax = "800.0"))
	double SupportSpotLateralCm = 210.0;

	/** The forward outlet run's depth ahead of the ball (cm, along the attack). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Outlet", meta = (ClampMin = "200.0", ClampMax = "3000.0"))
	double OutletForwardRunDepthCm = 1080.0;

	/** The support outlet run's depth relative to the ball (cm, along the attack; negative = behind). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Outlet", meta = (ClampMin = "-2000.0", ClampMax = "0.0"))
	double OutletSupportRunDepthCm = -370.0;

	/** The forward outlet run's lateral offset from the ball (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Outlet", meta = (ClampMin = "-3000.0", ClampMax = "0.0"))
	double OutletForwardRunLateralCm = -1040.0;

	/** The support outlet run's lateral offset from the ball (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Outlet", meta = (ClampMin = "0.0", ClampMax = "3000.0"))
	double OutletSupportRunLateralCm = 1210.0;

	/** An outlet runner is picked only from within this distance of his run spot (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Outlet", meta = (ClampMin = "500.0", ClampMax = "6000.0"))
	double OutletSearchRadiusCm = 2450.0;

	/** The keeper shades across his goal by this fraction of the ball's lateral position. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Keeper", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	double KeeperCoverBallYFactor = 0.18;

	/** Furthest the keeper covers off his goal's centre (cm, each side). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Keeper", meta = (ClampMin = "0.0", ClampMax = "600.0"))
	double KeeperCoverMaxYCm = 245.0;

	/** A shot is read for its line only when it comes at the goal faster than this (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Keeper", meta = (ClampMin = "0.0", ClampMax = "2000.0"))
	double KeeperShotReadMinSpeedCmS = 300.0;

	/** Longest flight time the keeper projects a shot's line over (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Keeper", meta = (ClampMin = "0.1", ClampMax = "4.0"))
	double KeeperShotReadMaxTravelSec = 1.5;

	/** A defending shape hurler this close to the ball guards the lane (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Shape", meta = (ClampMin = "200.0", ClampMax = "4000.0"))
	double ShapeInLaneRadiusCm = 1200.0;

	/** The team shape shifts upfield by this fraction of the ball's position. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Shape", meta = (ClampMin = "0.0", ClampMax = "1.5"))
	double ShapeBallShiftScale = 0.68;

	/** Extra shape shift toward the attack while in possession (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Shape", meta = (ClampMin = "-2000.0", ClampMax = "2000.0"))
	double ShapeAttackShiftCm = 540.0;

	/** Extra shape shift toward the attack while defending (cm; negative = back). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Shape", meta = (ClampMin = "-2000.0", ClampMax = "2000.0"))
	double ShapeDefendShiftCm = -310.0;

	/** Largest shift of the team shape either way (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Shape", meta = (ClampMin = "0.0", ClampMax = "8000.0"))
	double ShapeMaxShiftCm = 4200.0;

	/** How much the shape's lines compress per cm of shift. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Shape", meta = (ClampMin = "0.0", ClampMax = "0.0005"))
	double ShapeCompressionPerCm = 0.000071;

	/** Width of the team shape relative to the formation. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Shape", meta = (ClampMin = "0.2", ClampMax = "1.5"))
	double ShapeWidthScale = 0.86;

	/** The shape slides across by this fraction of the ball's lateral position. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Shape", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	double ShapeBallYPull = 0.26;

	/** Defending shape slots up to this team index mark a free rival. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Shape", meta = (ClampMin = "0", ClampMax = "14"))
	int32 ShapeMarkerMaxIndex = 6;

	/** Shape markers mark only once the ball is this far into their own half (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Shape", meta = (ClampMin = "0.0", ClampMax = "4000.0"))
	double ShapeMarkingBallDepthCm = 900.0;

	/** A shape marker picks a rival only from within this distance of his slot (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Shape", meta = (ClampMin = "200.0", ClampMax = "5000.0"))
	double ShapeMarkSearchRadiusCm = 1550.0;

	/** A shape marker stands this far goal-side of his rival (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Shape", meta = (ClampMin = "0.0", ClampMax = "1000.0"))
	double ShapeMarkGoalSideCm = 260.0;

	/** How far a shape marker moves from his slot toward the goal-side spot. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Match|Shape", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	double ShapeMarkBlend = 0.54;

	// =========================================================================
	// Pure Deterministic Evaluation Helpers
	// =========================================================================
	const FHurlAIDifficultyPreset& GetPreset(HurlingMatch::EDifficulty Difficulty) const;

	float ComputePlayerAwareness(int32 ShirtNumber, int32 ArchetypeIndex) const;
	float ComputeControlTimeSec(const FHurlAIDifficultyPreset& Preset, EHurlReceptionKind Kind, bool bUnderPressure) const;
	float ComputeDecisionTimeSec(const FHurlAIDifficultyPreset& Preset, float Awareness01) const;
	float ComputeFirstTimeStrikeProbability(const FHurlAIDifficultyPreset& Preset, float Awareness01,
		bool bArrivedInAir, float BallArrivalHeightCm, float FacingTargetAngleDeg) const;

	bool IsInsideVisionCone(const FVector& Forward2D, const FVector& ToTarget2D, float VisionConeDeg) const;
	float ComputeInterceptionLaneRisk(const FVector& Origin, const FVector& Destination,
		float FlightTimeSec, TConstArrayView<FVector> OpponentPositions) const;
	FHurlAIPassEvalResult EvaluatePassCandidate(const FHurlAIPassEvalInput& In, const FHurlAIDifficultyPreset& Preset) const;

	float ComputeErrorSeverity01(const FHurlPassErrorContext& Ctx, const FHurlAIDifficultyPreset& Preset) const;
	/** Direction/power sigmas and mishit chance for a pass (human assist bounds and SigmaScale applied), without drawing. */
	FHurlPassErrorSample ComputePassErrorSigmas(const FHurlPassErrorContext& Ctx, const FHurlAIDifficultyPreset& Preset) const;
	FHurlPassErrorSample SamplePassError(const FHurlPassErrorContext& Ctx, const FHurlAIDifficultyPreset& Preset, FRandomStream& Rng) const;

	void StepStamina(FHurlStaminaState& State, bool bSprinting, float SprintRamp01, float CurrentSpeedCmS, float DeltaSeconds) const;

	/** Deterministic standard normal N(0,1) using Box-Muller on FRandomStream. */
	static float SampleStandardNormal(FRandomStream& Rng);
};
