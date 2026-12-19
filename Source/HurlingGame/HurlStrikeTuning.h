#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "HurlingPractice.h"
#include "Math/RandomStream.h"
#include "HurlStrikeTuning.generated.h"

/** What a strike is trying to do; decides its launch angle and its error base. */
UENUM(BlueprintType)
enum class EHurlStrikeKind : uint8
{
	Point,
	Goal
};

/** Inputs for one strike from the hand or off the hurley (world units: cm, cm/s). */
struct FHurlStrikeLaunchInput
{
	EHurlStrikeKind Kind = EHurlStrikeKind::Point;
	HurlingPractice::EStrikeStance Stance = HurlingPractice::EStrikeStance::Planted;
	/** Charge meter value 0-1 (already shaped by the power curve). */
	float Power = 1.f;
	/** Right-stick vertical at release, -1 (drive it flat/low) to +1 (loft it high/top corner). */
	float LoftInput = 0.f;
	FVector Origin = FVector::ZeroVector;
	/** Planar aim direction (normalised). */
	FVector Direction = FVector::ForwardVector;
	double Attack = 1.0;
	double GravityZ = -980.0;
	/** Goal attempts only: explicit target height in the mouth (AI placement); unset uses LoftInput. */
	TOptional<double> GoalTargetHeightCm;
	bool bJostled = false;
	/** Execution error to apply (zero for a clean strike). */
	float DirectionErrorDeg = 0.f;
	float ElevationErrorDeg = 0.f;
	float PowerMultiplier = 1.f;
};

struct FHurlStrikeLaunch
{
	FVector Velocity = FVector::ZeroVector;
	double SpeedCmS = 0.0;
	double LoftDeg = 0.0;
	bool bTowardPosts = false;
};

/** Everything the strike error model scales with. */
struct FHurlStrikeErrorContext
{
	EHurlStrikeKind Kind = EHurlStrikeKind::Point;
	/** Distance from the strike to the target (cm). */
	float DistanceCm = 2000.f;
	float NearestOpponentCm = 10000.f;
	float StrikerSpeedCmS = 0.f;
	bool bWeakSide = false;
	/** Phase 2 stamina, 0 (spent) to 1 (fresh). */
	float Stamina = 1.f;
	/** Charge meter value at release (0-1). */
	float Charge = .5f;
	/** Striker skill 0-1 (difficulty preset today; per-hurler striking ability later). */
	float SkillFactor = .5f;
	bool bIsHuman = false;
	/** Extra multiplier stacked on every sigma, e.g. the Phase 3 strike-from-the-solo penalty. */
	float SigmaScale = 1.f;
};

struct FHurlStrikeErrorSample
{
	float DirectionSigmaDeg = 0.f;
	float ElevationSigmaDeg = 0.f;
	float PowerSigmaFrac = 0.f;
	float SnatchChance = 0.f;
	float DirectionErrorDeg = 0.f;
	float ElevationErrorDeg = 0.f;
	float PowerMultiplier = 1.f;
};

/** A shot reaching the keeper's plane. Keeper position is the one he held at the moment of the strike. */
struct FHurlKeeperSaveInput
{
	float KeeperSkill = .5f;
	/** Seconds from the strike to the ball crossing the keeper's plane. */
	float ArrivalSec = .5f;
	/** Lateral distance from the keeper's set position to the ball at the plane (cm). */
	float LateralCm = 0.f;
	/** Ball height above the turf at the plane (cm). */
	float HeightCm = 100.f;
	/** Ball speed at the plane (m/s). */
	float SpeedMS = 30.f;
};

struct FHurlKeeperSaveEval
{
	float ReactionSec = 0.f;
	float MoveSec = 0.f;
	float MaxReachCm = 0.f;
	float ReachCm = 0.f;
	float ReachChance = 0.f;
	float HandleChance = 0.f;
	float SaveChance = 0.f;
};

/**
 * Phase 4 striking, scoring and goalkeeper tuning (HurlingGame Playtest Fixes Plan).
 * Units: centimetres, cm/s, degrees, seconds and normalised fractions.
 */
UCLASS(BlueprintType)
class HURLINGGAME_API UHurlStrikeTuning : public UDataAsset
{
	GENERATED_BODY()

public:
	/** Returns /Game/Ashfield/Data/DA_HurlStrikeTuning if present, else the CDO with verified defaults. */
	static const UHurlStrikeTuning& GetDefault();

#if WITH_EDITOR
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Hurling|Strike")
	static bool SaveDefaultAsset();
#endif

	// ---- Power curve -------------------------------------------------------------------------------------------

	/** Holding the strike button this long fills the meter to 100% (spec 0.6-0.8 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Power", meta = (ClampMin = "0.6", ClampMax = "0.8"))
	float ChargeTimeToFullSec = .70f;

	/** Ease-out shape of the meter: 1 = linear; higher fills early and slows into the overcharge zone. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Power", meta = (ClampMin = "1.0", ClampMax = "3.0"))
	float ChargeCurveExponent = 1.6f;

	/** Above this meter value every error sigma rises (risk/reward). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Power", meta = (ClampMin = "0.5", ClampMax = "1.0"))
	float OverchargeStart = .90f;

	/** Extra sigma at a 100% meter, ramping linearly from OverchargeStart (fraction). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Power", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float OverchargeSigmaGainAtFull = .50f;

	// ---- Launch speed (cm/s) by stance, from tap (0%) to full (100%) ------------------------------------------------

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Launch")
	float PlantedMinSpeedCmS = 2420.f;

	/** A full, clean, planted strike at the long-strike loft carries ~97 m on the default sliotar physics. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Launch")
	float PlantedMaxSpeedCmS = 3600.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Launch")
	float RunningMinSpeedCmS = 2200.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Launch")
	float RunningMaxSpeedCmS = 3200.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Launch")
	float SoloRunMinSpeedCmS = 2050.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Launch")
	float SoloRunMaxSpeedCmS = 2980.f;

	/** Launch speed multiplier while jostling shoulder to shoulder. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Launch", meta = (ClampMin = "0.5", ClampMax = "1.0"))
	float JostleSpeedScale = .91f;

	/** Minimum attacking component of the aim for a strike to count as "toward the posts". */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Launch", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float TowardPostsMinDot = .65f;

	// ---- Launch angle: strike type + right-stick vertical --------------------------------------------------------

	/** Point attempt or open-play strike loft at short and middle range (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float PointShortLoftDeg = 20.f;

	/** Long point loft for a planted strike, near the drag-optimal carry angle (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float PointLongLoftPlantedDeg = 36.f;

	/** Long point loft on the run or off the solo (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float PointLongLoftMovingDeg = 30.f;

	/** Distance to the posts where the long loft starts blending in, and where it is complete (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float PointLongLoftStartCm = 4900.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float PointLongLoftEndCm = 6800.f;

	/** A neutral-stick point clears the crossbar by at least this much at the goal line (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float BarClearanceMarginCm = 100.f;

	/** Strike not aimed at the posts (open-play delivery) loft (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float FreeStrikeLoftDeg = 20.f;

	/** Goal attempt base loft that sets its forward speed before the lift solves for the target height (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float GoalBaseLoftDeg = 9.f;

	/** Goal attempt target height in the mouth for stick neutral, full down (low corner) and full up (top corner) (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float GoalTargetHeightCm = 115.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float GoalLowTargetHeightCm = 35.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float GoalHighTargetHeightCm = 205.f;

	/** Goal lift is bounded to this fraction of forward speed, down and up, so a goal never becomes a lob. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float GoalLiftMinFrac = -.21f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float GoalLiftMaxFrac = .25f;

	/** Right stick full up adds this much loft to points and open strikes; full down removes StickLoftDownDeg. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float StickLoftUpDeg = 8.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float StickLoftDownDeg = 10.f;

	/** Stick vertical inside this dead zone is neutral. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft", meta = (ClampMin = "0.0", ClampMax = "0.5"))
	float StickLoftDeadZone = .20f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float MinLoftDeg = 4.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft")
	float MaxLoftDeg = 65.f;

	/** A human goal attempt aimed off-centre is magnetised to this fraction of the half-goal width. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Loft", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float GoalAimMaxWidthFrac = .80f;

	// ---- Execution error (shots) -----------------------------------------------------------------------------------

	/**
	 * Lateral miss sigma at the target (cm) grows with distance d (m): base + per-metre * d + per-metre-squared * d^2.
	 * A lofted point carries a larger fixed base than a driven goal attempt.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error")
	float PointLateralBaseCm = 135.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error")
	float PointLateralPerMetreCm = 2.3f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error")
	float PointLateralPerMetreSqCm = .028f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error")
	float GoalLateralBaseCm = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error")
	float GoalLateralPerMetreCm = 5.0f;

	/** Vertical launch-angle sigma (degrees) and power sigma (fraction), each a base plus a per-metre term. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error")
	float ElevationBaseDeg = .8f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error")
	float ElevationPerMetreDeg = .015f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error")
	float PowerBaseFrac = .02f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error")
	float PowerPerMetreFrac = .0006f;

	/** Sigma multiplier at skill 0 and skill 1. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error")
	float SkillSigmaScaleAtZero = 1.35f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error")
	float SkillSigmaScaleAtOne = .70f;

	/** Pressure ramps from 0 at the outer radius to 1 at the inner radius (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Pressure")
	float PressureInnerCm = 150.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Pressure")
	float PressureOuterCm = 500.f;

	/** Full pressure multiplies every sigma by (1 + gain) and adds a skill-scaled lateral term (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Pressure")
	float PressureSigmaGain = .10f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Pressure")
	float PressureLateralCm = 250.f;

	/** Chance at full pressure that the strike is snatched: a big skew and a scuffed, short strike. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Pressure", meta = (ClampMin = "0.0", ClampMax = "0.6"))
	float SnatchChanceAtFullPressure = .20f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Pressure")
	float SnatchSkewMinDeg = 10.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Pressure")
	float SnatchSkewMaxDeg = 25.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Pressure")
	float SnatchPowerMin = .80f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Pressure")
	float SnatchPowerMax = .97f;

	/** Running speed ramp (cm/s) and its sigma gain at full pace. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Body")
	float SlowSpeedCmS = 220.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Body")
	float FastSpeedCmS = 700.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Body")
	float RunningSigmaGain = .30f;

	/** Aim this far across the body (striker-local yaw, degrees; negative is the weak side) is a weak-side strike. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Body")
	float WeakSideAngleDeg = -28.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Body")
	float WeakSideSigmaGain = .35f;

	/** Fatigue starts below this stamina and is total at zero stamina; sigma gain when fully spent. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Body", meta = (ClampMin = "0.05", ClampMax = "1.0"))
	float FatigueFreeStamina = .60f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Body")
	float FatigueSigmaGain = .35f;

	/** Direction sigma never exceeds this (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error")
	float MaxDirectionSigmaDeg = 20.f;

	/** Normal draws are clamped to this many sigmas. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error")
	float NormalClampSigmas = 3.f;

	/** Bounded human assist (Phase 2 pattern): scale, then cap each sigma; snatches are scaled too. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Human")
	float HumanSigmaScale = .85f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Human")
	float HumanMaxDirectionSigmaDeg = 9.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Human")
	float HumanMaxElevationSigmaDeg = 3.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Human")
	float HumanMaxPowerSigmaFrac = .07f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error|Human")
	float HumanSnatchScale = .75f;

	// ---- AI shooting ---------------------------------------------------------------------------------------------

	/** Fraction of the wind drift an AI striker aims off for, at skill 0 and skill 1. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float AIWindReadAtZeroSkill = .40f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float AIWindReadAtOneSkill = 1.f;

	/** An AI point is struck with the least power that crosses the goal line this high, plus a margin. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI")
	float AIPointCrossHeightCm = 600.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.0", ClampMax = "0.3"))
	float AIPointPowerMargin = .04f;

	/** AI goal placement: fraction of the half-goal width on the open side, at skill 0 and 1 (min-max). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI")
	FVector2D AIGoalWidthFracAtZeroSkill = FVector2D(.05, .55);

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI")
	FVector2D AIGoalWidthFracAtOneSkill = FVector2D(.35, .75);

	/** Further out the keeper has longer to move, so the AI places wider: width fraction added per metre beyond the start. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI")
	float AIGoalWidenStartCm = 1300.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI")
	float AIGoalWidenPerMetre = .025f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float AIGoalMaxWidthFrac = .80f;

	/** Chance an AI goal attempt is driven low; otherwise it is mid height, or high with AIGoalHighChance. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float AIGoalLowChance = .35f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float AIGoalHighChance = .25f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI")
	float AIGoalMidTargetHeightCm = 100.f;

	/** Unpressured AI strikers also shoot from beyond their preset range while the estimated success stays this high. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float AILongPointMinSuccess = .50f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AI")
	float AILongPointMaxExtraRangeCm = 2000.f;

	// ---- Goalkeeper ----------------------------------------------------------------------------------------------

	/** Reaction from the strike to the first movement, for keeper skill 0 and skill 1 (spec 0.2-0.35 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper", meta = (ClampMin = "0.2", ClampMax = "0.35"))
	float KeeperReactionSlowSec = .35f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper", meta = (ClampMin = "0.2", ClampMax = "0.35"))
	float KeeperReactionFastSec = .20f;

	/** fix-visual-qa-1 V6: after the keeper's last touch, charge or swing (a puck-out release, a hand pass) he stays out of
	 *  his goal-stance crouch this long, so the follow-through and the first steps finish standing (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Stance", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float KeeperStanceResumeSec = .65f;

	/** How long entering or leaving the goal stance blends the carry layer, foot lock and foot placement (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Stance", meta = (ClampMin = "0.01", ClampMax = "1.0"))
	float KeeperStanceBlendSec = .15f;

	/** Body dimensions: stature, then shoulder half-width, one arm and a full-length dive as fractions of it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float KeeperHeightCm = 185.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float ShoulderHalfWidthFrac = .12f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float ArmLengthFrac = .40f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float DiveExtensionFrac = .45f;

	/** How much further the keeper's hurley reaches beyond the hand (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float HurleyReachCm = 62.f;

	/** Width covered from the set stance with no time to move: body plus the hurley held ready (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float ReadyCoverCm = 116.f;

	/** Once the keeper reacts, reach grows from rest at this lateral acceleration up to full stretch (cm/s^2)... */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float DiveAccelerationCmS2 = 1400.f;

	/** ...then keeps growing at this shuffle speed if there is still time (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float ShuffleSpeedCmS = 300.f;

	/** Low shots cost reach (getting body and bas down to the turf): full loss below LowStart, none above LowEnd (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float LowShotReachLossCm = 60.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float LowShotStartCm = 15.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float LowShotEndCm = 80.f;

	/** High shots cost a little reach (stick raised overhead), ramping in from HighStart to HighEnd (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float HighShotReachLossCm = 30.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float HighShotStartCm = 200.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float HighShotEndCm = 260.f;

	/** Nothing above this height can be reached, even with the hurley at full stretch (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Body")
	float MaxReachHeightCm = 290.f;

	/** Half-width of the fingertip band where reach fades from certain to impossible (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Save")
	float ReachSoftnessCm = 20.f;

	/** Chance to hold or parry a ball in reach, for a soft and a hard shot (speeds in m/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Save", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float HandleChanceSoft = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Save", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float HandleChanceHard = .72f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Save")
	float HandleSoftSpeedMS = 25.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Save")
	float HandleHardSpeedMS = 40.f;

	/** Handle chance moves by this much per unit of keeper skill away from 0.5. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Save")
	float HandleSkillGain = .12f;

	/** At full stretch the handle chance is cut by this fraction (fingertip saves). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Save", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float StretchPenalty = .25f;

	/** The save plane sits this far in front of the keeper's capsule (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Save")
	float KeeperPlaneOffsetCm = 38.f;

	/** Shots crossing the plane further outside the posts than this are left alone (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Save")
	float KeeperOutsidePostCm = 60.f;

	/** A beaten keeper still dives visibly when the ball passes within reach plus this margin (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Save")
	float BeatenDiveMarginCm = 80.f;

	/** After reacting, the keeper's visible step toward the predicted lane is capped at this (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Keeper|Save")
	float KeeperLaneCorrectionCm = 120.f;

	// ---- Strike skill overlay animation ---------------------------------------------------------------------------

	/**
	 * Overlay weight on the pelvis rotation while a hurley Strike skill overlay is pending (0-1). The hips then follow the
	 * overlay's swing instead of the run cycle, so the posed contact matches RigStrikeOverlayContacts at any gait phase.
	 * The legs keep the overlay's lower-body weight.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Overlay", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float StrikeOverlayPelvisRotationWeight = 1.f;

	/** After the release the pelvis eases back to the lower-body weight over this long (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Overlay", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float StrikeOverlayPelvisReleaseBlendSec = .15f;

	/**
	 * While a running hurley Strike overlay is pending (lower-body weight under 0.5), the run cycle's pelvis translation is
	 * pulled toward StrikeOverlayRunPelvisLocation by this weight (0-1) before the overlay blend, so the posed contact does
	 * not depend on the gait phase; it eases out with StrikeOverlayPelvisReleaseBlendSec. Standing strikes are unaffected.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Overlay", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float StrikeOverlayRunPelvisTranslationWeight = 1.f;

	/** Component-space running-stance pelvis location (cm) used by StrikeOverlayRunPelvisTranslationWeight. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Overlay")
	FVector StrikeOverlayRunPelvisLocation = FVector(0.0, -28.0, 78.0);

	// ---- Model --------------------------------------------------------------------------------------------------

	/** Meter value after holding the strike button for HeldSec. */
	float ChargeFromHeldSeconds(double HeldSec) const;

	/** Sigma multiplier from the meter value (1 below OverchargeStart). */
	float ComputeOverchargeSigmaScale(float Charge) const;

	/** Velocity for a strike, with any execution error in the input applied. */
	FHurlStrikeLaunch ComputeLaunch(const FHurlStrikeLaunchInput& In) const;

	/** Deterministic error draw (direction, elevation, power, snatch) from Rng. */
	FHurlStrikeErrorSample SampleStrikeError(const FHurlStrikeErrorContext& Ctx, FRandomStream& Rng) const;

	/** The sigmas only, without drawing. */
	FHurlStrikeErrorSample ComputeStrikeSigmas(const FHurlStrikeErrorContext& Ctx) const;

	/** Analytic point success from the lateral sigma alone (used by the AI to choose long shots). */
	float EstimatePointSuccess(const FHurlStrikeErrorContext& Ctx, double PostsHalfWidthCm) const;

	/** Least power whose clean, still-air point crosses the line above AIPointCrossHeightCm, plus the margin. */
	float SolveAIPointPower(const FVector& Origin, const FVector& Direction, double Attack,
		HurlingPractice::EStrikeStance Stance, double GravityZ) const;

	/** Aim direction that cancels the expected wind drift by the striker's wind read (planar). */
	FVector CompensateWind(const FHurlStrikeLaunchInput& In, const FVector& TargetWorld, const FVector& WindAccel,
		float SkillFactor) const;

	/** AI goal placement in the mouth from a distance (cm): (Y, Z) world target, open side first. */
	FVector2D ChooseAIGoalTarget(double KeeperY, float SkillFactor, double DistanceCm, FRandomStream& Rng) const;

	float ComputeKeeperReactionSec(float KeeperSkill) const;

	FHurlKeeperSaveEval EvaluateKeeperSave(const FHurlKeeperSaveInput& In) const;

	/** Sigma multiplier at a skill (shared by the strike error and keeper handling). */
	float SkillSigmaScale(float SkillFactor) const
	{
		return FMath::Lerp(SkillSigmaScaleAtZero, SkillSigmaScaleAtOne, FMath::Clamp(SkillFactor, 0.f, 1.f));
	}
};
