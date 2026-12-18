#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "HurlAITuning.h"
#include "Math/RandomStream.h"
#include "HurlPassingTuning.generated.h"

/** How much the game helps a through ball. A user setting (pause menu and hurl.Pass.Assist), default Assisted. */
UENUM(BlueprintType)
enum class EHurlPassAssist : uint8
{
	/** Locks onto the best runner and leads him; the power is solved for him. */
	Assisted,
	/** Aims at the runner's lead point, but the hold sets the power. */
	Semi,
	/** Stick direction and hold power, no target lock. */
	Manual,
	Count UMETA(Hidden)
};

/** What the passer asked for: the A pass, the Y through ball or the LB + A lob. */
UENUM(BlueprintType)
enum class EHurlPassKind : uint8
{
	Standard,
	Through,
	Lob
};

/** The flight model a pass is solved on: the sliotar's own gravity, drag, damping and the live wind (cm/s^2). */
struct FHurlPassFlightEnv
{
	double GravityZ = -980.0;
	FVector Wind = FVector::ZeroVector;
};

/** A receiver as the pass is played: where he is and the run the pass leads (planar cm, cm/s). */
struct FHurlPassRunner
{
	FVector Position = FVector::ZeroVector;
	FVector RunVelocity = FVector::ZeroVector;
	/** Time a standing receiver loses getting up to speed on a started run (s). */
	float StartLagSec = 0.f;
	/** Fastest he can run (cm/s). */
	float MaxSpeedCmS = 770.f;
	bool bStartedRun = false;
};

/** A launch: its velocity and where and when it reaches catch height. */
struct FHurlPassSolution
{
	bool bValid = false;
	FVector Velocity = FVector::ZeroVector;
	/** The meet point (through ball) or drop point (lob), at catch height. */
	FVector Target = FVector::ZeroVector;
	double FlightSec = 0.0;
	double LoftDeg = 0.0;
	double HorizontalSpeedCmS = 0.0;
};

/** Where and when a receiver meets the ball actually struck, and the run that gets him there. */
struct FHurlPassMeet
{
	bool bValid = false;
	/** False when he cannot get there in time even at full speed (best effort). */
	bool bReachable = false;
	FVector MeetPoint = FVector::ZeroVector;
	double MeetSec = 0.0;
	double RunSpeedCmS = 0.0;
	FVector RunDir = FVector::ForwardVector;
	/** Where the ball first drops through catch height (contest point for a lob). */
	FVector DropPoint = FVector::ZeroVector;
};

/**
 * Phase 5 passing options (HurlingGame Playtest Fixes Plan): the Y through ball, the LB + A lob, the assist levels,
 * their error scaling and the receiver's timed run. Units: centimetres, cm/s, degrees, seconds.
 */
UCLASS(BlueprintType)
class HURLINGGAME_API UHurlPassingTuning : public UDataAsset
{
	GENERATED_BODY()

public:
	/** Returns /Game/Ashfield/Data/DA_HurlPassingTuning if present, else the CDO with verified defaults. */
	static const UHurlPassingTuning& GetDefault();

#if WITH_EDITOR
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Hurling|Passing")
	static bool SaveDefaultAsset();
#endif

	// ---- Through ball: hold power (Semi / Manual) ------------------------------------------------------------------

	/** Phase 6: Y released this soon before the catch still plays a first-time through ball (s; as for a first-time shot). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Power", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float FirstTimeThroughWindowSec = .40f;

	/** Holding Y this long fills the through-ball meter to 100%. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Power", meta = (ClampMin = "0.3", ClampMax = "1.5"))
	float ThroughChargeTimeToFullSec = .80f;

	/** Ease-out shape of the meter: 1 = linear; higher fills early and slows near the top. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Power", meta = (ClampMin = "1.0", ClampMax = "3.0"))
	float ThroughChargeCurveExponent = 1.4f;

	/** Launch speed for a tap and a full hold, struck at ThroughLoftDeg (about 9 m and 40 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Power")
	float ThroughMinSpeedCmS = 1300.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Power")
	float ThroughMaxSpeedCmS = 2900.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Power", meta = (ClampMin = "5.0", ClampMax = "35.0"))
	float ThroughLoftDeg = 16.f;

	// ---- Through ball: the assisted lead ---------------------------------------------------------------------------

	/** Planar ball speed that sets an assisted through ball's flight time for its distance (driven a little harder than the A pass). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Lead")
	float ThroughNominalSpeedCmS = 2050.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Lead")
	float ThroughFlightMinSec = .45f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Lead")
	float ThroughFlightMaxSec = 1.90f;

	/** Fixed-point iterations of lead = run speed x flight time, and launch refinements on the flight model. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Lead", meta = (ClampMin = "1", ClampMax = "32"))
	int32 LeadSolveIterations = 12;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Lead", meta = (ClampMin = "1", ClampMax = "16"))
	int32 VelocitySolveIterations = 6;

	/** Ball height the receiver meets it at: chest height, the middle of the standing catch (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Lead")
	float CatchHeightCm = 120.f;

	/** Assisted targets are kept this far inside the touchlines and end lines (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Lead")
	float PitchMarginCm = 150.f;

	// ---- Through ball: target lock (Assisted / Semi) ---------------------------------------------------------------

	/** A runner is lockable from this far away (now, or where he is heading) out to ThroughMaxDistanceCm (now). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Assist")
	float ThroughMinDistanceCm = 600.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Assist")
	float ThroughMaxDistanceCm = 5000.f;

	/** Half-angle between the stick and a runner (now, or where he is heading) that the lock accepts (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Assist", meta = (ClampMin = "15.0", ClampMax = "80.0"))
	float ThroughAssistAngleDeg = 50.f;

	/** "Where he is heading" for the lock: his position this far ahead on his run (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Assist")
	float ThroughAimLookAheadSec = .80f;

	/** Lock score: alignment, a forward run, ground gained, space, minus distance / divisor. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Assist")
	float ThroughAlignWeight = 2.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Assist")
	float ThroughRunWeight = .80f;

	/** A run at this speed counts fully as "running" for the lock (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Assist")
	float ThroughRunReferenceSpeedCmS = 600.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Assist")
	float ThroughForwardWeight = .35f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Assist")
	float ThroughForwardReferenceCm = 2500.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Assist")
	float ThroughSpaceWeight = .38f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Assist")
	float ThroughSpaceCapCm = 1200.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Through|Assist")
	float ThroughDistanceCostDivisorCm = 4200.f;

	// ---- Receiver run (starts or continues on release) -------------------------------------------------------------

	/** A receiver moving faster than this is running: the pass leads him along that run (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Run")
	float RunningMinSpeedCmS = 250.f;

	/** A standing receiver of a through ball starts a run at this speed (cm/s), after StartRunLagSec of acceleration. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Run")
	float StartRunSpeedCmS = 600.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Run")
	float StartRunLagSec = .18f;

	/** A started run heads between the pass line (0) and the attacking direction (1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Run", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float StartRunForwardBlend = .50f;

	/** The receiver steers at a point this far ahead on his line so he runs through the catch (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Run")
	float RunCarrotCm = 400.f;

	/** Inside this distance of the meet point he holds his line and pace instead of steering at it (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Run")
	float RunArriveRadiusCm = 60.f;

	/** The timed run never drops below this fraction of the planned speed (he never stops to wait). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Run", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float RunMinSpeedFrac = .45f;

	/** After the planned meet time he keeps the run this long before chasing the live ball (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Run")
	float RunGraceSec = .60f;

	/** Between the release and the strike the receiver already runs his line; the plan lapses after this long (s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Run")
	float ProvisionalRunMaxSec = .80f;

	/** The meet point is where the struck ball drops through this band, at least MeetMinSec after the strike (cm, s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Run")
	float CatchBandMinCm = 60.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Run")
	float CatchBandMaxCm = 170.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Run")
	float MeetMinSec = .30f;

	/** Meet choice: |speed change| / planned speed + this weight x (1 - cos heading change). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Run")
	float MeetHeadingWeight = 1.0f;

	/** Longest flight sampled for the meet and drop points (s); the step is the sliotar predictor's 1/120 s. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Run")
	float FlightHorizonSec = 4.5f;

	// ---- Lob / high pass (LB + A) ----------------------------------------------------------------------------------

	/** Launch angle: steep at short range, flatter at long range (spec 40-55 degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lob", meta = (ClampMin = "40.0", ClampMax = "55.0"))
	float LobMaxLoftDeg = 55.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lob", meta = (ClampMin = "40.0", ClampMax = "55.0"))
	float LobMinLoftDeg = 40.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lob")
	float LobLoftShortCm = 1000.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lob")
	float LobLoftLongCm = 4000.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lob")
	float LobMinDistanceCm = 600.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lob")
	float LobMaxDistanceCm = 4500.f;

	/** With nobody in the stick direction, the lob drops into space this far ahead (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lob")
	float LobSpaceDistanceCm = 2200.f;

	/** Speed bounds for the lob's range solve (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lob")
	float LobMinSpeedCmS = 500.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lob")
	float LobMaxSpeedCmS = 2800.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lob", meta = (ClampMin = "8", ClampMax = "40"))
	int32 LobSpeedBisectionSteps = 24;

	/** Wind corrections to the lob's aim (each re-solves the range). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lob", meta = (ClampMin = "0", ClampMax = "6"))
	int32 LobAimRefinePasses = 3;

	// ---- Execution error (Phase 2.3 model, human assist bounds, Phase 3 solo scale stacks) -------------------------

	/** Through balls are more error-prone than standard passes: every pass sigma is multiplied by this. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error", meta = (ClampMin = "1.0", ClampMax = "3.0"))
	float ThroughSigmaScale = 1.6f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Error", meta = (ClampMin = "1.0", ClampMax = "3.0"))
	float LobSigmaScale = 1.15f;

	// ---- Model ----------------------------------------------------------------------------------------------------

	/** Through-ball meter value after holding Y for HeldSec. */
	float ThroughChargeFromHeldSeconds(double HeldSec) const;

	float ErrorSigmaScale(EHurlPassKind Kind) const;

	/** The run a through ball leads: a running receiver continues his run; a standing one starts one. */
	FHurlPassRunner MakeThroughRunner(const FVector& Position, const FVector& Velocity, const FVector& PasserPosition,
		double AttackEnd, float MaxSpeedCmS) const;

	/** A lob drops onto a standing receiver and leads a running one. */
	FHurlPassRunner MakeLobRunner(const FVector& Position, const FVector& Velocity, float MaxSpeedCmS) const;

	/** Lock score for a through-ball candidate; unset when he is outside the assist cone or range. */
	TOptional<double> ScoreThroughBallCandidate(const FVector& PasserPosition, const FVector& Aim, const FVector& Position,
		const FVector& Velocity, double AttackEnd, double SpaceCm) const;

	/** Sliotar position after Seconds of flight on the live flight model (gravity, quadratic drag, damping, wind). */
	static FVector SimulateFlight(const FVector& Origin, const FVector& Velocity, double Seconds, const FHurlPassFlightEnv& Env);

	/** Launch velocity that reaches Target after FlightSec on the flight model. */
	FVector SolveVelocityToHit(const FVector& Origin, const FVector& Target, double FlightSec, const FHurlPassFlightEnv& Env) const;

	/** Assisted through ball: meet point = runner + run x (flight time - start lag), flight time from ThroughNominalSpeedCmS. */
	FHurlPassSolution SolveThroughBallLead(const FVector& Origin, const FHurlPassRunner& Runner, const FHurlPassFlightEnv& Env) const;

	/** Semi / Manual through ball: hold power along a direction at ThroughLoftDeg. */
	FHurlPassSolution ComputeThroughBallStrike(const FVector& Origin, const FVector& Direction, float Power,
		const FHurlPassFlightEnv& Env) const;

	/** The through ball for an assist level. Runner is the locked runner (unused by Manual, or null when nobody is locked). */
	FHurlPassSolution SolveThroughBall(EHurlPassAssist Assist, const FVector& Origin, const FVector& StickDirection, float Power,
		const FHurlPassRunner* Runner, const FHurlPassFlightEnv& Env) const;

	double LobLoftDeg(double DistanceCm) const;

	/** Lob that drops through catch height at Target (planar), aimed off for the wind. */
	FHurlPassSolution SolveLob(const FVector& Origin, const FVector& Target, const FHurlPassFlightEnv& Env) const;

	/** Lob onto a standing receiver or leading a running one by his speed x the lob's flight time. */
	FHurlPassSolution SolveLobLead(const FVector& Origin, const FHurlPassRunner& Runner, const FHurlPassFlightEnv& Env) const;

	/** Where on the struck ball's flight the receiver meets it, closest to the run he was asked for. */
	FHurlPassMeet PlanReceiverMeet(const FVector& Origin, const FVector& LaunchVelocity, const FHurlPassRunner& Runner,
		const FHurlPassFlightEnv& Env) const;

	/**
	 * Phase 2.3 error for a through ball or lob: the pass sigmas (human assist bounds, SigmaScale) times ErrorSigmaScale(Kind).
	 * Always consumes the same number of draws from Rng, whatever the outcome.
	 */
	FHurlPassErrorSample SampleError(EHurlPassKind Kind, const FHurlPassErrorContext& Ctx, const FHurlAIDifficultyPreset& Preset,
		const UHurlAITuning& AITuning, FRandomStream& Rng) const;

	/** Draws per SampleError call. */
	static constexpr int32 ErrorDrawsPerPass = 9;

	/** The Phase 2 pass treatment of an error: turn and scale the planar launch, couple part of the power error into lift. */
	static FVector ApplyError(const FVector& Velocity, const FHurlPassErrorSample& Error, const UHurlAITuning& AITuning);
};
