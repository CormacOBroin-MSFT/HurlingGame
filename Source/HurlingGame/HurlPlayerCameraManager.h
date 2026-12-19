#pragma once

#include "CoreMinimal.h"
#include "Camera/PlayerCameraManager.h"
#include "MatchCameraDirector.h"
#include "HurlPlayerCameraManager.generated.h"

class AHurlDeadBallCameraRig;
class AHurlingPlayer;
class UHurlCameraTuning;
class USliotarStateComponent;
struct FHurlCameraClosenessPreset;

/** Per-frame context, per-solve framing inputs and the solved pose shared by the per-camera evaluators (defined in the .cpp). */
struct FHurlRigFrame;
struct FHurlRigSolve;
struct FHurlRigPose;

/** PT P8b: the Pro camera's arrival ring, a shrinking ring on the predicted catch point of a pass coming to the controlled
 *  hurler from off screen (SliotarPredictor at chest height). It clears on the catch, a deflection, a bounce or a new
 *  receiver. */
struct FHurlArrivalRing
{
	bool bVisible = false;
	FVector CatchPoint = FVector::ZeroVector;
	/** Seconds until the sliotar reaches the catch point. */
	float TimeLeftSec = 0.f;
	/** 1 when the pass is struck, shrinking to 0 at the catch. */
	float RadiusAlpha = 0.f;
	/** The ring's radius on the pitch (UHurlCameraTuning ProArrivalRing*RadiusCm). */
	float RadiusCm = 0.f;
};

/**
 * Phase 1 Unified Match Camera Manager (Layers 4 & 5):
 *  - Ticks post-movement / post-animation / post-physics (TG_PostUpdateWork)
 *  - Tracks smoothed visual mesh root (never raw capsule), 0.3 s filtered velocities,
 *    >= 0.5 s hysteretic state gates, 0.4-0.6 s target-switch spring, ~4 % central dead zone,
 *    and smooth collision/occlusion spring
 *  - Runs the analytic framing solver (active player + ball + predicted landing point with drag)
 *    with one evaluator per camera (Broadcast, the team-play default; End-to-End; Pro Angled; PT P8b Pro, the FIFA-style Be a Pro camera), each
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

	/** fix-visual-qa-1 V5: one of the dead-ball rig's cine cameras owns the view (not the user's camera). */
	bool IsDeadBallRigViewing() const;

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

	/** Pro camera: the sliotar is off screen (or within ProBallArrowEdgeFrac of the edge); unit screen direction toward it
	 *  (+X right, +Y down) and its distance from the controlled hurler on the ground (cm), for the BALL edge arrow. */
	bool IsBallOffScreen() const { return bBallOffScreen; }
	FVector2D GetBallOffScreenDir() const { return BallOffScreenDir; }
	double GetBallOffScreenDistanceCm() const { return BallOffScreenDistanceCm; }

	/** PT P8b Pro camera: the heading the lens faces (deg) and its swing spring's rate (deg/s). */
	double GetProHeadingYawDeg() const { return ProHeadingYawDeg; }
	double GetProSwingRateDegS() const { return FMath::Abs(ProHeadingYawVelDegS); }
	/** The heading the swing spring is heading for (deg; the last substep's solve). */
	double GetProHeadingTargetYawDeg() const { return ProHeadingTargetYawDeg; }

	/** PT P8b ball focus (R3 held in the Pro camera): the input, latched at the frame end, and how far the view has swung
	 *  onto the sliotar (0..1). Cleared on a camera change, pause and ResetCameraRig. */
	void SetBallFocusHeld(bool bHeld) { bBallFocusInput = bHeld; }
	bool IsBallFocusHeld() const { return bBallFocusInput; }
	float GetBallFocusAlpha() const { return BallFocusAlpha; }

	/** PT P8b: 0..1 how far the Pro camera's framing is relaxed for the pro's own long strike. */
	float GetStrikeRelaxAlpha() const { return ProRelaxAlpha; }

	/** PT P8b: the arrival ring (Pro camera). */
	const FHurlArrivalRing& GetArrivalRing() const { return ArrivalRing; }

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
	/** fix-visual-qa-1 V2: Pro Angled at S's preset with the controlled hurler kept at least FloorHeight of the screen tall;
	 *  returns how tall the pose shows him (0 when he is out of the shot). */
	double SolveProAngledPreset(const FHurlRigFrame& Frame, const FHurlRigSolve& S, double FloorHeight, FHurlRigPose& Out) const;
	/** Per-camera rules on the follow springs: the feed-forward target's rail clamp, and the aim's pitch band and yaw lock. */
	void ClampViewFeedforward(const FHurlRigFrame& Frame, const FHurlCameraClosenessPreset& Preset, FVector& InOutCamPos) const;
	void ResolveViewAim(const FHurlRigFrame& Frame, const FHurlCameraClosenessPreset& Preset, double& InOutYawDeg,
		double& OutMinPitch, double& OutMaxPitch) const;
	const AHurlingPlayer* GetCameraHurler() const;
	/** PT P8b: updates the Pro camera's arrival ring at the frame end (Pro camera only). */
	void UpdateArrivalRing(const FMatchCameraDirectorOutput& DirOut, const USliotarStateComponent* BallState, const AHurlingPlayer* ActivePlayer,
		bool bBallOnScreen, float Dt, const FVector& BallPos, bool bPuckOutInFlight);
	/** Clears the arrival ring and the flight it latched. */
	void ResetArrivalRing();
	/** Smooth pull-in offset from DesiredCamPos to clear world geometry between it and FocusPos; bStaticOnly ignores every
	 *  moving actor (officials, crew), for the close Pro camera. */
	/** bIgnoreGoalFrames: the goal frames and nets (their ball collision) are no obstacle; the caller clears them analytically. */
	FVector ComputeWorldOcclusionOffset(const FVector& FocusPos, const FVector& DesiredCamPos, bool bStaticOnly = false, bool bIgnoreGoalFrames = false) const;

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
	/** fix-visual-qa-1 V2: the controlled hurler was off the ball at the last frame end; the Pro Angled hold's weight. */
	bool bPrevHurlerOffTheBall = false;
	double ProAngledHoldWeight = 0.0;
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
	/** PT P8b Pro camera: the heading the lens faces (deg), swung toward the play inside ProSwingMaxDeg on a bounded spring. */
	double ProHeadingYawDeg = 0.0;
	double ProHeadingYawVelDegS = 0.0;
	double ProHeadingTargetYawDeg = 0.0;
	bool bProHeadingValid = false;
	/** Ball focus: the R3 input, the value latched at the last frame end (what the substeps use), and the eased swing. */
	bool bBallFocusInput = false;
	bool bBallFocusLatched = false;
	float BallFocusAlpha = 0.f;
	float BallFocusVel = 0.f;
	/** How much of ball focus's quick swing the heading and lens use (held until the heading is back in its band). */
	float ProFocusDynamics = 0.f;
	/** The pro's planar velocity the Pro lens leads with (per substep). */
	FVector ProTrackVel = FVector::ZeroVector;
	/** The pro's own long strike: time left of the relaxed framing, and its eased weight. */
	float ProRelaxRemainingSec = 0.f;
	float ProRelaxAlpha = 0.f;
	float ProRelaxVel = 0.f;
	/** Arrival ring: the flight it was latched for (its prediction's start), time into it, and the predicted catch. */
	FHurlArrivalRing ArrivalRing;
	bool bArrivalArmed = false;
	FVector ArrivalKeyStart = FVector::ZeroVector;
	FVector ArrivalKeyVel = FVector::ZeroVector;
	TWeakObjectPtr<const AHurlingPlayer> ArrivalReceiver;
	float ArrivalElapsedSec = 0.f;
	float ArrivalTotalSec = 0.f;
	/** Pro camera: the sliotar is off screen (the BALL arrow), its screen direction and distance from the hurler. */
	bool bBallOffScreen = false;
	FVector2D BallOffScreenDir = FVector2D(1.0, 0.0);
	double BallOffScreenDistanceCm = 0.0;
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
