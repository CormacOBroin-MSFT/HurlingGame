#pragma once

#include "CoreMinimal.h"
#include "Camera/PlayerCameraManager.h"
#include "HurlPlayerCameraManager.generated.h"

class AHurlDeadBallCameraRig;
class AHurlingPlayer;
class UMatchCameraDirector;

/**
 * Layers 4 (Framer) & 5 (Critically Damped Smoother) running post-physics inside UpdateViewTarget.
 * Never uses a USpringArmComponent for the match camera.
 * Drives the virtual sideline rail with screen-space dead zone, soft zone, hard safe-frame clamp,
 * and half-life critically damped springs across Yaw, Pitch, FOV, and RailX.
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

	/** Resets all spring states cleanly (used on match resets & automated scenario runs). */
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

protected:
	virtual void UpdateCamera(float DeltaTime) override;
	virtual void UpdateViewTarget(FTViewTarget& OutVT, float DeltaTime) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	void EvaluateBroadcastRailRig(float DeltaTime, FMinimalViewInfo& OutPOV);
	void EvaluateUpfieldRig(float DeltaTime, FMinimalViewInfo& OutPOV);
	const AHurlingPlayer* GetCameraHurler() const;

	// Layer 5 critically damped spring state (no constant-alpha Lerps anywhere!)
	bool bRigInitialized = false;
	bool bRigCut = false;
	uint8 LastViewMode = 0;
	float ViewModeBlendTimer = 0.f;
	FVector LastTrackedBallPos = FVector::ZeroVector;
	FVector SmoothedFocus = FVector::ZeroVector;
	FVector SmoothedFocusVel = FVector::ZeroVector;

	double CurrentRailX = 0.0;
	double CurrentRailXVel = 0.0;
	double CurrentRailY = 7750.0;
	double CurrentRailYVel = 0.0;
	double CurrentRailZ = 1850.0;
	double CurrentRailZVel = 0.0;

	double CurrentYawDeg = -90.0;
	double CurrentYawVelDegS = 0.0;
	double CurrentPitchDeg = -22.0;
	double CurrentPitchVelDegS = 0.0;

	float CurrentFovDeg = 42.f;
	float CurrentFovVel = 0.f;

	// Upfield smooth spring state (for D-Pad L/R End-On Pro view without SpringArm)
	bool bUpfieldInitialized = false;
	FVector LastUpfieldAnchor = FVector::ZeroVector;
	FVector UpfieldCamPos = FVector::ZeroVector;
	FVector UpfieldCamVel = FVector::ZeroVector;
	FVector UpfieldLookAt = FVector::ZeroVector;
	FVector UpfieldLookVel = FVector::ZeroVector;
	float UpfieldFovDeg = 52.f;
	float UpfieldFovVel = 0.f;

	// Automated diagnostics
	float PeakYawSpeedDegS = 0.f;
	int32 SafeFrameBreakCount = 0;

	UPROPERTY(Transient)
	TObjectPtr<AHurlDeadBallCameraRig> DeadBallRig;
};
