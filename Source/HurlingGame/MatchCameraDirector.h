#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MatchCameraSettings.h"
#include "SliotarStateComponent.h"
#include "MatchCameraDirector.generated.h"

class AHurlingPlayer;
class AHurlingSliotar;

/** Hysteretic boolean gate with separate enter/exit thresholds and minimum dwell time (Phase 1.2.5). */
struct HURLINGGAME_API FHurlHysteresisGate
{
	bool bActive = false;
	float DwellElapsedSec = 100.f;

	void Reset(bool bInitialActive = false)
	{
		bActive = bInitialActive;
		DwellElapsedSec = 100.f;
	}

	bool Update(float Metric, float EnterThreshold, float ExitThreshold, float MinDwellSec, float Dt)
	{
		DwellElapsedSec += FMath::Max(0.f, Dt);
		if (DwellElapsedSec < MinDwellSec)
		{
			return bActive;
		}
		if (!bActive && Metric > EnterThreshold)
		{
			bActive = true;
			DwellElapsedSec = 0.f;
		}
		else if (bActive && Metric < ExitThreshold)
		{
			bActive = false;
			DwellElapsedSec = 0.f;
		}
		return bActive;
	}
};

/** Per-frame output of Layer 3 (Director) consumed by Layer 4 (Framer) & Layer 5 (Smoother). */
struct FMatchCameraDirectorOutput
{
	EMatchCameraMode Mode = EMatchCameraMode::Possession;
	EMatchCameraMode PreviousMode = EMatchCameraMode::Possession;
	float ModeBlendAlpha = 1.f; // 0..1 progress through active mode blend
	bool bRequestHardCut = false;

	// Focus inputs & normalized blended weights (F = w_b*B_s + w_l*L + w_c*C + w_g*G)
	FVector InputBallPos = FVector::ZeroVector;
	FVector InputLandingPos = FVector::ZeroVector;
	FVector InputCarrierPos = FVector::ZeroVector;
	FVector InputGoalPos = FVector::ZeroVector;

	float WeightBall = 0.2f;
	float WeightLanding = 0.0f;
	float WeightCarrier = 0.7f;
	float WeightGoal = 0.1f;

	/** Raw blended focus point (yellow debug sphere). */
	FVector RawFocusPoint = FVector::ZeroVector;

	/** Look-ahead vector currently applied to the carrier input (from 0.3 s filtered velocity). */
	FVector CurrentLookAhead = FVector::ZeroVector;

	/** Low-passed velocities (0.3 s half-life) for Phase 1.2.4 framing & look-ahead. */
	FVector FilteredCarrierVelocity = FVector::ZeroVector;
	FVector FilteredBallVelocity = FVector::ZeroVector;

	/** Airborne prediction context for Phase 1.3 framing solver. */
	bool bBallAirborne = false;
	bool bIsLongStrike = false;
	float FlightRemainingSec = 0.f;
	float PredictedFlightDistCm = 0.f;

	/** Desired FOV & bounds for Layer 4 Framer. */
	float TargetFovDeg = 42.f;
	float MinFovDeg = 28.f;
	float MaxFovDeg = 55.f;

	/** Active spring half-lives for Layer 5 Smoother. */
	float PanTiltHalfLifeSec = 0.30f;
	float RailHalfLifeSec = 0.45f;
	float FovHalfLifeSec = 0.40f;

	/** Points that Layer 4 Framer should fit when widening FOV (ball + landing zone or ball + goal posts). */
	TArray<FVector, TInlineAllocator<6>> FitPoints;

	/** True during high-ball aerial contests so Framer biases ball into the upper third of the frame. */
	bool bKeepBallUpperThird = false;

	/** True during close-range goal attempts (<25 m) so camera holds the goal mouth on strike. */
	bool bHoldGoalMouth = false;

	/** Active attacked goal end sign (+1 or -1). */
	double AttackEndSign = 1.0;

	// Diagnostic telemetry for debug overlay
	TWeakObjectPtr<AHurlingPlayer> CommittedOwner;
	TWeakObjectPtr<AHurlingPlayer> PendingOwner;
	float PendingHysteresisRemainingSec = 0.f;
};

/**
 * Layer 3: Event-driven camera mode state machine.
 * Subscribes exclusively to USliotarStateComponent events; outputs raw focus, blended weights,
 * look-ahead, target FOV, and framing hints once per frame for AHurlPlayerCameraManager.
 */
UCLASS()
class HURLINGGAME_API UMatchCameraDirector : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	static bool IsDebugOverlayEnabled();
	static bool IsCsvRecordEnabled();

	/** Analytical frame-rate-independent exponential decay: alpha = 1 - exp(-dt * ln(2) / HalfLife). */
	static double ExpDecayAlpha(double HalfLifeSec, double Dt);
	static void StepExpDecayFloat(float& Value, float Target, float HalfLifeSec, float Dt);
	static void StepExpDecayVector(FVector& Value, const FVector& Target, double HalfLifeSec, double Dt);

	/** Analytical frame-rate-independent critically damped spring helpers (exact closed form). */
	static void StepCriticallyDampedFloat(float& Value, float& Velocity, float Target, float HalfLifeSec, float Dt);
	static void StepCriticallyDampedVector(FVector& Value, FVector& Velocity, const FVector& Target, double HalfLifeSec, double Dt);
	static void StepCriticallyDampedAngleDeg(double& AngleDeg, double& AngularVelDegS, double TargetAngleDeg, double HalfLifeSec, double Dt);

	/**
	 * Critically damped spring with smooth speed & acceleration bounds (zero overshoot, zero curvature spikes).
	 * Intended to run inside substeps <= UHurlCameraTuning::MaxSubstepSec for 30/60/144 fps path invariance.
	 */
	static void StepBoundedSpringVector(
		FVector& Value,
		FVector& Velocity,
		const FVector& Target,
		double HalfLifeSec,
		double MaxSpeedCmS,
		double MaxAccelCmS2,
		double Dt);

	static void StepBoundedSpringAngleDeg(
		double& AngleDeg,
		double& AngularVelDegS,
		double TargetAngleDeg,
		double HalfLifeSec,
		double MaxSpeedDegS,
		double MaxAccelDegS2,
		double Dt);

	static void StepBoundedSpringFloat(
		float& Value,
		float& Velocity,
		float Target,
		float HalfLifeSec,
		float MaxRiseRate,
		float MaxFallRate,
		float Dt);

	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Deinitialize() override;

	/** Binds to the world's sliotar state component (idempotent). */
	void BindToSliotar(AHurlingSliotar* InSliotar);

	/** Evaluates Layer 3 once per frame (called from AHurlPlayerCameraManager::UpdateViewTarget post-physics). */
	FMatchCameraDirectorOutput Evaluate(float DeltaSeconds);

	/** Draws Layer 2 & 3 world debug markers when hurling.CamDebug != 0. */
	void DrawWorldDebug(const FVector& SmoothedFocusPoint) const;

	/** Logs a CSV telemetry row when hurling.CamRecord != 0 (or during scripted test scenarios). */
	void RecordTelemetryFrame(
		double WorldTime,
		const FVector& CamLoc,
		const FRotator& CamRot,
		float CamFov,
		float YawSpeedDegS,
		bool bSafeFrameBroken);

	/** Starts/stops explicit CSV telemetry capture to Saved/CameraLogs/<Name>.csv. */
	void StartCsvRecording(const FString& SessionName);
	FString StopCsvRecording();

	const FMatchCameraDirectorOutput& GetLastOutput() const { return LastOutput; }
	USliotarStateComponent* GetBoundStateComponent() const { return BoundState.Get(); }

	/** Resets director state cleanly (used by tests & match resets). */
	void ResetDirector(bool bHardCut = true);

	// Last-frame framer telemetry stored for HUD debug panel
	FVector LastSmoothedFocus = FVector::ZeroVector;
	FVector LastCameraLocation = FVector::ZeroVector;
	FRotator LastCameraRotation = FRotator::ZeroRotator;
	float LastCameraFovDeg = 42.f;
	float LastYawSpeedDegS = 0.f;
	FVector2D LastFocusScreenUV = FVector2D(0.5, 0.5);
	FVector2D LastBallScreenUV = FVector2D(0.5, 0.5);
	bool bLastBallOnScreen = true;
	int32 TotalSafeFrameBreaks = 0;

private:
	// ---- USliotarStateComponent Event Handlers ----
	void HandleWindup(AHurlingPlayer* Striker, AHurlingPlayer* IntendedTarget, bool bGoalAttempt);
	void HandleStrike(AHurlingPlayer* Striker, AHurlingPlayer* IntendedTarget, FVector Velocity);
	void HandleCatch(AHurlingPlayer* Catcher);
	void HandlePickup(AHurlingPlayer* Picker);
	void HandleDeflect(AActor* DeflectedBy, FVector NewVelocity);
	void HandlePossessionChange(AHurlingPlayer* OldOwner, AHurlingPlayer* NewOwner);
	void HandleShotDetected(ESliotarPredictedOutcome Outcome, const FSliotarFlightPrediction& Prediction);
	void HandleScore(bool bGoal, double ScoringEnd);
	void HandleWide(double End);
	void HandleWhistle(HurlingMatch::ERestart RestartType, FVector Spot, bool bHomeRestarts);

	void TransitionToMode(EMatchCameraMode NewMode, float CustomBlendSec = -1.f, bool bHardCut = false);
	void ResolveModeWeights(EMatchCameraMode InMode, float FlightFrac, float& OutWb, float& OutWl, float& OutWc, float& OutWg) const;
	FVector ComputeNearestPlayersCentroid(const FVector& RefPos, int32 MaxCount) const;
	void FlushAutoCsvIfToggled();

	TWeakObjectPtr<AHurlingSliotar> BoundSliotar;
	TWeakObjectPtr<USliotarStateComponent> BoundState;

	EMatchCameraMode CurrentMode = EMatchCameraMode::Possession;
	EMatchCameraMode PreviousMode = EMatchCameraMode::Possession;
	float ModeBlendElapsed = 1.f;
	float ModeBlendDuration = 0.f;
	bool bPendingHardCut = true;

	// Possession hysteresis state
	TWeakObjectPtr<AHurlingPlayer> CommittedOwner;
	TWeakObjectPtr<AHurlingPlayer> PendingOwner;
	float PendingHysteresisTimer = 0.f;

	// Wind-up & strike context
	TWeakObjectPtr<AHurlingPlayer> WindupTarget;
	double InternalTimeSec = 0.0;
	double ActiveFlightStartInternalSec = 0.0;
	double WindupUntilTime = -1.0;
	float WindupBiasAlpha = 0.f;
	bool bCloseGoalHoldActive = false;
	double OutcomeHoldEndTime = -1.0;
	double LastAttackEndSign = 1.0;
	bool bActiveFlightIsShortPuckOut = false;
	bool bActiveFlightIsLongPuckOut = false;
	float ModeDwellElapsedSec = 100.f;

	// Smoothers & hysteresis owned by Layer 3 (filtered velocities, loose ball, look-ahead)
	FVector SmoothedLooseBallPos = FVector::ZeroVector;
	FVector SmoothedLooseBallVel = FVector::ZeroVector;
	bool bLooseBallInitialized = false;

	FVector FilteredCarrierVel = FVector::ZeroVector;
	FVector FilteredBallVel = FVector::ZeroVector;
	FHurlHysteresisGate CarrierLookAheadGate;
	float CarrierLookAheadEnableAlpha = 0.f;

	FVector SmoothedLookAheadDir = FVector(1.0, 0.0, 0.0);
	FVector SmoothedLookAheadDirVel = FVector::ZeroVector;
	FVector SmoothedLookAheadVec = FVector::ZeroVector;
	FVector SmoothedLookAheadVecVel = FVector::ZeroVector;

	FSliotarFlightPrediction FallbackAirbornePrediction;
	bool bHasFallbackPrediction = false;

	FMatchCameraDirectorOutput LastOutput;

	// CSV telemetry recording
	bool bCsvActive = false;
	bool bAutoCsvWasEnabled = false;
	FString CsvFilePath;
	TArray<FString> CsvRows;
};
