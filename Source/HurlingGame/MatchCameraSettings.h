#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "MatchCameraSettings.generated.h"

/** Layer 3 camera modes matching the Hurling camera and ball-tracking spec. */
UENUM(BlueprintType)
enum class EMatchCameraMode : uint8
{
	DeadBallSetup UMETA(DisplayName = "Dead Ball Setup"),
	Possession    UMETA(DisplayName = "Possession"),
	InFlight      UMETA(DisplayName = "In Flight"),
	Contested     UMETA(DisplayName = "Contested"),
	Loose         UMETA(DisplayName = "Loose"),
	Shot          UMETA(DisplayName = "Shot"),
	OutcomeHold   UMETA(DisplayName = "Outcome Hold"),
};

/** Per-mode focus weights, FOV bounds, and spring half-lives (editable in DA_MatchCameraSettings). */
USTRUCT(BlueprintType)
struct FMatchCameraModeConfig
{
	GENERATED_BODY()

	/** Focus weights at start of mode / flight (normalized to sum to 1). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weights", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float BallWeightStart = 0.20f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weights", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float LandingWeightStart = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weights", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float CarrierWeightStart = 0.70f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weights", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float GoalWeightStart = 0.10f;

	/** Focus weights at end of flight ramp (identical to Start for non-ramping modes). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weights", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float BallWeightEnd = 0.20f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weights", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float LandingWeightEnd = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weights", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float CarrierWeightEnd = 0.70f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weights", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float GoalWeightEnd = 0.10f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Optics", meta = (ClampMin = "24.0", ClampMax = "65.0"))
	float TargetFovDeg = 40.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Optics", meta = (ClampMin = "24.0", ClampMax = "65.0"))
	float MinFovDeg = 32.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Optics", meta = (ClampMin = "24.0", ClampMax = "65.0"))
	float MaxFovDeg = 55.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Springs", meta = (ClampMin = "0.04", ClampMax = "2.0"))
	float PanTiltHalfLifeSec = 0.30f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Springs", meta = (ClampMin = "0.08", ClampMax = "2.5"))
	float RailHalfLifeSec = 0.65f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Springs", meta = (ClampMin = "0.08", ClampMax = "2.5"))
	float FovHalfLifeSec = 0.60f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Transitions", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float BlendInSeconds = 0.30f;
};

/**
 * Tuning DataAsset for the 5-layer Hurling Broadcast Camera & Ball-Tracking rig.
 * All distances are in Unreal centimetres (metres * 100). Editable without recompiling.
 */
UCLASS(BlueprintType)
class HURLINGGAME_API UMatchCameraSettings : public UDataAsset
{
	GENERATED_BODY()

public:
	UMatchCameraSettings();

	// ---- Virtual Sideline Rail Geometry ----
	/** Broadcast camera height above pitch in cm (default 13.2 m for FIFA-readable jerseys; tunable 10-30 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rail", meta = (ClampMin = "1000.0", ClampMax = "3000.0"))
	float BroadcastHeightCm = 1320.f;

	/** Rail setback behind focus along sideline axis in cm (default 23.2 m for 12-14% player height; Tactical uses ~32 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rail", meta = (ClampMin = "1800.0", ClampMax = "4800.0"))
	float RailDistanceBehindSidelineCm = 2320.f;

	/** Clamp rail travel along pitch X inside +-RailMaxXCm so end-line angles stay readable. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rail")
	float RailMaxXCm = 6850.f;

	/** Global FOV bounds (spec: 30-55 deg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Optics")
	float MinFovDeg = 30.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Optics")
	float MaxFovDeg = 55.f;

	/** Emergency max FOV if safe-frame clamp must widen further on extreme strikes. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Optics")
	float SafeFrameEmergencyMaxFovDeg = 64.f;

	// ---- Layer 4 Screen-Space Framing Zones ----
	/** Central dead zone width fraction (spec: 30% wide). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Framing", meta = (ClampMin = "0.05", ClampMax = "0.60"))
	float DeadZoneWidthFrac = 0.30f;

	/** Central dead zone height fraction (spec: 25% high). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Framing", meta = (ClampMin = "0.05", ClampMax = "0.60"))
	float DeadZoneHeightFrac = 0.25f;

	/** Central soft zone width fraction (spec: 70% wide). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Framing", meta = (ClampMin = "0.35", ClampMax = "0.90"))
	float SoftZoneWidthFrac = 0.70f;

	/** Central soft zone height fraction (spec: 60% high). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Framing", meta = (ClampMin = "0.35", ClampMax = "0.90"))
	float SoftZoneHeightFrac = 0.60f;

	/** Safe-frame hard margin inside every screen edge (spec: 8-10%). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Framing", meta = (ClampMin = "0.04", ClampMax = "0.20"))
	float SafeFrameMarginFrac = 0.09f;

	/** Safety cap on camera yaw rotation speed in deg/s (spec: ~90 deg/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Framing", meta = (ClampMin = "30.0", ClampMax = "240.0"))
	float MaxYawSpeedDegPerSec = 90.f;

	// ---- Layer 3 Director Timing, Hysteresis & Look-Ahead ----
	/** Carrier look-ahead time in seconds (spec: 0.4-0.6 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Director")
	float CarrierLookAheadSec = 0.50f;

	/** Carrier look-ahead max distance in cm (spec: 8-12 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Director")
	float CarrierLookAheadMaxCm = 1000.f;

	/** Possession-change hysteresis before committing a turnover (spec: 0.15-0.25 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Director")
	float PossessionHysteresisSec = 0.20f;

	/** Separate slower blend for look-ahead direction flip after turnovers (spec: 0.6-0.9 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Director")
	float LookAheadFlipHalfLifeSec = 0.75f;

	/** Loose-ball position smoothing half-life for camera input only (spec: ~0.3 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Director")
	float LooseBallSmoothHalfLifeSec = 0.30f;

	/** Mode blend time from dead-ball cine camera back to broadcast rail (spec: 0.4-0.6 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Director")
	float DeadBallToBroadcastBlendSec = 0.50f;

	/** Short puck-out distance threshold in cm (spec: ~35 m -> stay close, don't zoom out). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Director")
	float ShortPuckOutThresholdCm = 3500.f;

	/** Close-range goal attempt distance threshold in cm (spec: inside ~25 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Director")
	float CloseGoalAttemptRangeCm = 2500.f;

	/** Outcome hold durations in seconds (spec: goal 1.0-1.5 s, point 0.8-1.2 s, wide 0.6 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Director")
	float OutcomeHoldGoalSec = 1.25f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Director")
	float OutcomeHoldPointSec = 1.00f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Director")
	float OutcomeHoldWideSec = 0.60f;

	// ---- Per-Mode Configurations ----
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes")
	FMatchCameraModeConfig DeadBallSetup;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes")
	FMatchCameraModeConfig Possession;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes")
	FMatchCameraModeConfig InFlight;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes")
	FMatchCameraModeConfig Contested;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes")
	FMatchCameraModeConfig Loose;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes")
	FMatchCameraModeConfig Shot;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Modes")
	FMatchCameraModeConfig OutcomeHold;

	const FMatchCameraModeConfig& GetModeConfig(EMatchCameraMode Mode) const;
	static const UMatchCameraSettings& GetDefault();
	static const TCHAR* GetModeName(EMatchCameraMode Mode);

#if WITH_EDITOR
	UFUNCTION(BlueprintCallable, Category = "Hurling|Camera")
	static bool SaveDefaultAsset();
#endif
};
