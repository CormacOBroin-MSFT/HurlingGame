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

	/** Global FOV bounds (spec: 30-55 deg). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Optics")
	float MinFovDeg = 30.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Optics")
	float MaxFovDeg = 55.f;

	// ---- Layer 4 Screen-Space Framing Zones ----
	/** Central dead zone width fraction (spec: 30% wide). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Framing", meta = (ClampMin = "0.05", ClampMax = "0.60"))
	float DeadZoneWidthFrac = 0.30f;

	/** Central dead zone height fraction (spec: 25% high). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Framing", meta = (ClampMin = "0.05", ClampMax = "0.60"))
	float DeadZoneHeightFrac = 0.25f;

	/** Safety cap on camera yaw rotation speed in deg/s (spec: ~90 deg/s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Framing", meta = (ClampMin = "30.0", ClampMax = "240.0"))
	float MaxYawSpeedDegPerSec = 90.f;

	// ---- Layer 3 Director Timing & Hysteresis ----
	/** Possession-change hysteresis before committing a turnover (spec: 0.15-0.25 s). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Director")
	float PossessionHysteresisSec = 0.20f;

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
