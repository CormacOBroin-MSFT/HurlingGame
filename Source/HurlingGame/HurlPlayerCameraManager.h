#pragma once

#include "CoreMinimal.h"
#include "Camera/PlayerCameraManager.h"
#include "MatchCameraDirector.h"
#include "HurlPlayerCameraManager.generated.h"

class AHurlDeadBallCameraRig;
class AHurlingPlayer;
class UHurlCameraTuning;
struct FHurlCameraClosenessPreset;

/** Per-frame context, per-solve framing inputs and the solved pose shared by the per-camera evaluators (defined in the .cpp). */
struct FHurlRigFrame;
struct FHurlRigSolve;
struct FHurlRigPose;

/**
 * Phase 1 Unified Match Camera Manager (Layers 4 & 5):
 *  - Ticks post-movement / post-animation / post-physics (TG_PostUpdateWork)
 *  - Tracks smoothed visual mesh root (never raw capsule), 0.3 s filtered velocities,
 *    >= 0.5 s hysteretic state gates, 0.4-0.6 s target-switch spring, ~4 % central dead zone,
 *    and smooth collision/occlusion spring
 *  - Runs the analytic framing solver (active player + ball + predicted landing point with drag)
 *    with one evaluator per camera (Broadcast, the team-play default; End-to-End; Pro Angled; the Be a Pro follow cam), each
 *    at the player's closeness preset (PT P8a), inside the 20-55 deg FOV clamp and 25 m/s speed clamp
 *  - Changing camera or the half-time change of ends is a hard cut; a closeness change glides (halfway in 0.12 s)
 *  - Sub-steps internally at <= 1/240 s so 30 / 60 / 144 fps paths match within < 5 cm
 *  - Falls back smoothly to prioritising the ball and exposing an off-screen active-player arrow if clamp limits are exceeded
 */
UCLASS()
class HURLINGGAME_API AHurlPlayerCameraManager : public APlayerCameraManager
{
	GENERATED_BODY()

public:
	AHurlPlayerCameraManager();

	/** Projects a world point into normalized screen UV [0..1, 0..1] for the given camera POV and aspect ratio. */
	static bool ProjectWorldToNormalizedScreen(
		const FVector& WorldPoint,
		const FVector& CamLoc,
		const FRotator& CamRot,
		float HorizontalFovDeg,
		float AspectRatio,
		FVector2D& OutUV);

	/** Resets all spring, hysteresis, and framing states cleanly (used on match resets & automated runs). */
	void ResetCameraRig();

	/** Returns the spawned dead-ball cine camera rig (creates lazily if needed). */
	AHurlDeadBallCameraRig* GetOrCreateDeadBallRig();

	/** Peak yaw speed (deg/s) recorded since last ResetCameraRig(). */
	float GetPeakYawSpeedDegS() const { return PeakYawSpeedDegS; }

	/** Safe-frame break count recorded since last ResetCameraRig(). */
	int32 GetSafeFrameBreakCount() const { return SafeFrameBreakCount; }

	/** Forces the manager to evaluate a single synthetic step (used by deterministic scenario tests). */
	void StepRigForTest(float DeltaTime, FMinimalViewInfo& OutPOV);
	float ResolveViewportAspectRatio() const;
	bool DidRigCut() const { return bRigCut; }

	/** True when clamp limits forced ball priority and the active player is outside the viewport. */
	bool IsActivePlayerOffScreen() const { return bActivePlayerOffScreen; }

	/** Unit 2D screen-space direction from screen center toward an off-screen active player (+X right, +Y down). */
	FVector2D GetActivePlayerOffScreenDir() const { return ActivePlayerOffScreenDir; }

	/** The framing solver's dead-zoned focus point (the weighted centre of the active player, sliotar and landing point). */
	FVector GetFramingFocus() const { return DeadZonedFocus; }

	/** Player and sliotar weights the framing solver used on its last evaluation (Be a Pro: 1.5 / 1.0). */
	FVector2D GetLastFramingWeights() const { return LastFramingWeights; }

	/** Be a Pro: the sliotar has left the screen (Phase 1.3 fallback); unit screen direction toward it (+X right, +Y down). */
	bool IsBallOffScreen() const { return bBallOffScreen; }
	FVector2D GetBallOffScreenDir() const { return BallOffScreenDir; }

	/** Be a Pro: how fast the follow cam is orbiting round the pro (deg/s; 0 once settled). */
	double GetProOrbitSpeedDegS() const { return FMath::Abs(ProHeadingYawVelDegS); }

	/** PT P8a: the lens is still gliding to a new closeness preset (cm left of its position offset). */
	double GetClosenessGlideRemainingCm() const { return ClosenessOffsetPos.Size(); }

	/** PT P8a: a long strike is holding the lens wide (Broadcast and End-to-End), or it is returning from one. */
	bool IsHoldingStrikeFov() const { return bStrikeFovHeld || bStrikeFovReleasing; }

protected:
	virtual void UpdateCamera(float DeltaTime) override;
	virtual void UpdateViewTarget(FTViewTarget& OutVT, float DeltaTime) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	void EvaluateUnifiedMatchRig(float DeltaTime, FMinimalViewInfo& OutPOV);
	/** Shared framing quantities every camera solves from (centres, fit points, ball priority split). */
	void PrepareRigSolve(const FHurlRigFrame& Frame, FHurlRigSolve& S) const;
	/** Per-camera evaluators: each solves its desired lens position, look target and FOV for one substep. */
	void EvaluateBroadcast(const FHurlRigFrame& Frame, const FHurlRigSolve& S, FHurlRigPose& Out) const;
	void EvaluateEndToEnd(const FHurlRigFrame& Frame, const FHurlRigSolve& S, FHurlRigPose& Out) const;
	void EvaluateBeAPro(const FHurlRigFrame& Frame, const FHurlRigSolve& S, FHurlRigPose& Out) const;
	void EvaluateProAngled(const FHurlRigFrame& Frame, const FHurlRigSolve& S, FHurlRigPose& Out) const;
	/** Per-camera rules on the follow springs: the feed-forward target's rail clamp, and the aim's pitch band and yaw lock. */
	void ClampViewFeedforward(const FHurlRigFrame& Frame, const FHurlCameraClosenessPreset& Preset, FVector& InOutCamPos) const;
	void ResolveViewAim(const FHurlRigFrame& Frame, const FHurlCameraClosenessPreset& Preset, double& InOutYawDeg,
		double& OutMinPitch, double& OutMaxPitch) const;
	const AHurlingPlayer* GetCameraHurler() const;
	/** Smooth pull-in offset from DesiredCamPos to clear world geometry between it and FocusPos; bStaticOnly ignores every
	 *  moving actor (officials, crew), for the close Be a Pro follow cam. */
	FVector ComputeWorldOcclusionOffset(const FVector& FocusPos, const FVector& DesiredCamPos, bool bStaticOnly = false) const;

	// Once-per-UpdateCamera guard prevents double-ticking if a PendingViewTarget blend ever visits two hurlers.
	bool bEvaluatedRigThisUpdate = false;
	FMinimalViewInfo CachedRigPOV;

	// Core initialization & mode state
	bool bRigInitialized = false;
	bool bRigCut = false;
	bool bLastFrameUsedExternalCamera = false;
	uint8 LastViewMode = 0;
	/** PT P8a: the match half last framed (its change, the ends swapping, is a hard cut). */
	int32 LastMatchHalf = 0;
	/** PT P8a: the closeness preset last framed, and the camera it was for. */
	int32 LastClosenessPreset = INDEX_NONE;
	uint8 LastClosenessView = 0;
	/** PT P8a closeness glide: the shown lens's offset from the rig after a preset change, springing back to zero. */
	FVector ClosenessOffsetPos = FVector::ZeroVector;
	FVector ClosenessOffsetPosVel = FVector::ZeroVector;
	double ClosenessOffsetYawDeg = 0.0;
	double ClosenessOffsetYawVel = 0.0;
	double ClosenessOffsetPitchDeg = 0.0;
	double ClosenessOffsetPitchVel = 0.0;
	float ClosenessOffsetFovDeg = 0.f;
	float ClosenessOffsetFovVel = 0.f;
	/** PT P8a long-strike lens hold (Broadcast and End-to-End): the widest FOV this flight needed, held until it is down. */
	float StrikeHeldFovDeg = 0.f;
	float StrikeHoldRemainingSec = 0.f;
	bool bStrikeFovHeld = false;
	bool bStrikeFovReleasing = false;
	/** PT P8a (Broadcast and End-to-End): 0..1 how much of the player's pull on the focus the sliotar has taken while the
	 *  follow glides from a long strike's striker to its receiver. */
	float StrikeLeadAlpha = 0.f;
	float StrikeLeadHoldRemainingSec = 0.f;
	/** PT P8a: the pass receiver framed from the next frame on (latched at the frame end), and where he was then. */
	TWeakObjectPtr<const AHurlingPlayer> PrevFrameReceiver;
	FVector PrevReceiverPos = FVector::ZeroVector;
	TWeakObjectPtr<const AHurlingPlayer> LastActivePlayer;
	float TargetSwitchBlendRemaining = 0.f;

	// Previous-frame raw inputs for exact linear interpolation across internal substeps (30/60/144 fps match)
	bool bHasPrevRawInputs = false;
	FVector PrevRawPlayerPos = FVector::ZeroVector;
	FVector PrevRawPlayerVel = FVector::ZeroVector;
	FVector PrevRawBallPos = FVector::ZeroVector;
	FVector PrevRawBallVel = FVector::ZeroVector;
	FVector PrevRawLandingPos = FVector::ZeroVector;
	float PrevTargetLandingWeight = 0.f;
	bool bPrevBallAirborne = false;
	float FlightRemainingTrackedSec = 0.f;
	FVector LastTrackedBallPos = FVector::ZeroVector;

	// Cascaded smooth desired-position pre-filter so macroscopic position acceleration stays gently bounded
	FVector PreFilteredCamPos = FVector::ZeroVector;
	FVector PreFilteredCamVel = FVector::ZeroVector;

	// Smoothed visual root & ball states
	FVector SmoothedPlayerPos = FVector::ZeroVector;
	FVector SmoothedPlayerVel = FVector::ZeroVector;
	FVector SmoothedBallPos = FVector::ZeroVector;
	FVector SmoothedBallVel = FVector::ZeroVector;
	FVector SmoothedLandingPos = FVector::ZeroVector;
	float EffectiveLandingWeight = 0.f;

	// Filtered velocities (0.3 s half-life) & look-ahead state
	FVector FilteredPlayerVel = FVector::ZeroVector;
	FVector FilteredBallVel = FVector::ZeroVector;
	FVector SmoothedLookAheadDir = FVector(1.0, 0.0, 0.0);
	FVector SmoothedLookAheadDirVel = FVector::ZeroVector;
	FVector CurrentLookAheadVec = FVector::ZeroVector;
	FVector CurrentLookAheadVel = FVector::ZeroVector;

	// Hysteresis gates (>= 0.5 s dwell) & smooth blend factors
	FHurlHysteresisGate SprintGate;
	float SprintBlend = 0.f;
	FHurlHysteresisGate LookAheadGate;
	float LookAheadEnableBlend = 0.f;
	FHurlHysteresisGate WideFramingGate;
	float WideFramingBlend = 0.f;

	// Dead-zone focus state (~4% screen width)
	FVector DeadZonedFocus = FVector::ZeroVector;
	/** Be a Pro: the focus is held as a dead-banded offset from the pro, so it travels with him instead of staying put in the world. */
	FVector ProFocusOffset = FVector::ZeroVector;
	/** Be a Pro: 0 aims at the dead-banded play (loose and carried balls), 1 at the live sliotar and its landing (in flight). */
	float ProFlightAimAlpha = 0.f;
	/** Be a Pro: the follow cam's heading round the pro (deg), swung toward the play at a bounded orbit rate. */
	double ProHeadingYawDeg = 0.0;
	double ProHeadingYawVelDegS = 0.0;
	bool bProHeadingValid = false;
	/** Be a Pro: 0..1 how far the pro and the ball have outgrown the lens (eased); spends the camera's headroom. */
	float ProWideAlpha = 0.f;
	/** Be a Pro: last solved aim yaw and its eased rate (the lens turns at that rate so a moving aim never lags), and the
	 *  last pitch bearing of the pro from the lens (the lens tilts with it). */
	double ProAimPrevYawDeg = 0.0;
	double ProAimYawRateDegS = 0.0;
	double ProAimYawRateAccel = 0.0;
	double ProBearingPitchDeg = 0.0;
	bool bProAimRateValid = false;
	/** Be a Pro: the sliotar is off screen (the Phase 1.3 fallback arrow), and its screen direction. */
	bool bBallOffScreen = false;
	FVector2D BallOffScreenDir = FVector2D(1.0, 0.0);
	FVector2D LastFramingWeights = FVector2D(1.0, 1.0);
	float BallPriorityAlpha = 0.f;
	float ShotFlightTrackAlpha = 0.f;

	// Smooth occlusion / collision spring offset (never a 1-frame pop)
	FVector CurrentOcclusionOffset = FVector::ZeroVector;
	FVector CurrentOcclusionVel = FVector::ZeroVector;

	// Camera pose springs (bounded speed <= 25 m/s, bounded accel -> zero judder!)
	FVector CurrentCamPos = FVector(0.0, 7750.0, 1450.0);
	FVector CurrentCamVel = FVector::ZeroVector;
	FVector SmoothedLookTarget = FVector::ZeroVector;
	FVector SmoothedLookTargetVel = FVector::ZeroVector;
	double CurrentYawDeg = -90.0;
	double CurrentYawVelDegS = 0.0;
	double CurrentPitchDeg = -22.0;
	double CurrentPitchVelDegS = 0.0;
	float CurrentFovDeg = 36.f;
	float CurrentFovVel = 0.f;

	// Off-screen active-player indicator state (for AHurlingHUD)
	bool bActivePlayerOffScreen = false;
	FVector2D ActivePlayerOffScreenDir = FVector2D(1.0, 0.0);

	// Automated diagnostics
	float PeakYawSpeedDegS = 0.f;
	int32 SafeFrameBreakCount = 0;

	UPROPERTY(Transient)
	TObjectPtr<AHurlDeadBallCameraRig> DeadBallRig;
};
