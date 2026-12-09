#pragma once

#include "CoreMinimal.h"
#include "Curves/CurveFloat.h"
#include "Engine/DataAsset.h"
#include "HurlMovementTuning.generated.h"

/**
 * Phase 4 Movement Model DataAsset (Plan Sections 4.1-4.3).
 * Replaces hard-coded CMC values in AHurlingPlayer with speed-keyed curves, plant-and-push cut parameters,
 * sprint ramp timing, and acceleration/turn lean bounds.
 */
UCLASS(BlueprintType)
class UHurlMovementTuning : public UDataAsset
{
	GENERATED_BODY()

public:
	UHurlMovementTuning();

	/** Returns /Game/Ashfield/Data/DA_HurlMovementTuning if present, else the CDO with verified defaults. */
	static const UHurlMovementTuning& GetDefault();

#if WITH_EDITOR
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Hurling|Movement")
	static bool SaveDefaultAsset();
#endif

	// ---- Speed & Sprint Ramp (Section 4.1) ----
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Speed")
	float RunSpeed = 560.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Speed")
	float SprintSpeed = 770.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Speed", meta = (ClampMin = "0.1"))
	float SprintRampSeconds = 1.2f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Speed", meta = (ClampMin = "0.05"))
	float SprintDecaySeconds = 0.45f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Speed")
	float GuardMaxSpeedOutfield = 325.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Speed")
	float GuardMaxSpeedKeeper = 445.f;

	// ---- Speed-Keyed CMC Curves (Section 4.1) ----
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Curves")
	FRuntimeFloatCurve MaxAccelerationPlayerCurve;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Curves")
	float MaxAccelerationAI = 1950.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Curves")
	float BrakingDecelerationPlayer = 1960.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Curves")
	float BrakingDecelerationAI = 1700.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Curves")
	FRuntimeFloatCurve GroundFrictionPlayerCurve;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Curves")
	FRuntimeFloatCurve GroundFrictionAICurve;

	// 720 deg/s (<150 cm/s) -> 420 deg/s (320 cm/s) -> 300 deg/s (560 cm/s) -> 220 deg/s (770 cm/s)
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Curves")
	FRuntimeFloatCurve RotationRateYawCurve;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Curves")
	float RotationRateYawAIScale = 0.90f;

	// ---- Plant-and-Push Cuts (Section 4.2) ----
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cuts", meta = (ClampMin = "20.0", ClampMax = "150.0"))
	float CutAngleThresholdDeg = 60.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cuts", meta = (ClampMin = "100.0"))
	float CutMinSpeedCmS = 350.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cuts", meta = (ClampMin = "0.04", ClampMax = "0.40"))
	float CutCommitTimeMin = 0.12f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cuts", meta = (ClampMin = "0.06", ClampMax = "0.50"))
	float CutCommitTimeMax = 0.20f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cuts", meta = (ClampMin = "1.0", ClampMax = "3.5"))
	float CutBrakeScale = 1.65f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cuts", meta = (ClampMin = "1.0", ClampMax = "1.5"))
	float CutExitBoost = 1.10f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cuts", meta = (ClampMin = "0.05", ClampMax = "0.50"))
	float CutExitBoostDuration = 0.22f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Cuts", meta = (ClampMin = "0.05", ClampMax = "0.35"))
	float StickFlickHistorySec = 0.15f;

	// ---- Additive Lean Bounds (Section 4.3) ----
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lean", meta = (ClampMin = "0.0", ClampMax = "20.0"))
	float MaxForwardAccelLeanDeg = 10.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lean", meta = (ClampMin = "0.0", ClampMax = "20.0"))
	float MaxLateralTurnLeanDeg = 8.f;

	// ---- Evaluation Helpers ----
	float EvalMaxAcceleration(float SpeedCmS, bool bPlayerDriven) const;
	float EvalGroundFriction(float SpeedCmS, bool bPlayerDriven) const;
	float EvalRotationRateYaw(float SpeedCmS, bool bPlayerDriven) const;
	float EvalCutCommitTime(float SpeedCmS) const;
};
