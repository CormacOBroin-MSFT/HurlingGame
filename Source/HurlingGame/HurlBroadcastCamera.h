#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HurlBroadcastCamera.generated.h"

class UCameraComponent;

/** Section 8.1: Selectable match camera modes (switchable via hurl.Camera.Mode [broadcast|pro|playerlock]). */
UENUM(BlueprintType)
enum class EHurlBroadcastCamMode : uint8
{
	Broadcast  UMETA(DisplayName = "Broadcast"),
	EndOnPro   UMETA(DisplayName = "End-On Pro"),
	PlayerLock UMETA(DisplayName = "Player Lock"),
};

/** Per-frame tracking state fed into AHurlBroadcastCamera::UpdateTracking. */
USTRUCT(BlueprintType)
struct FHurlBroadcastCameraInput
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
	FVector BallLocation = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
	FVector BallVelocity = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
	bool bHasBallCarrier = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
	FVector BallCarrierLocation = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
	FVector BallCarrierForward = FVector::ForwardVector;

	/** World positions of active outfield players; the nearest 4 to the ball supply the 15% centroid weight. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
	TArray<FVector> PlayerLocations;

	/** Attacking end sign (+1.0 toward +X goal, -1.0 toward -X goal) used by EndOnPro mode. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
	double AttackEnd = 1.0;

	/** Active viewport aspect ratio (e.g. 16/9 = 1.778 or 21/9 = 2.333) for ultrawide zoom compensation. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
	float ViewportAspectRatio = 16.f / 9.f;

	/** When true, snaps springs directly to the desired target without lag (used on teleport/kickoff). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
	bool bSnapImmediately = false;
};

/**
 * Section 8.1 AAA Broadcast Camera Actor:
 *  - Elevated sideline gantry positioning (12-18 m high / Z ~ 1350-1550 cm, 2720-3600 cm pullback scaled
 *    cleanly for 16:9 and 21:9 ultrawide, tight 30-40 deg FOV defaulting to 38 deg)
 *  - Weighted focus: 60% ball + 25% ball carrier + 15% centroid of the nearest 4 players
 *  - Ball velocity look-ahead: 0.4 s * ball_velocity, clamped to 15 m (1500 cm)
 *  - Exact analytical second-order critically damped springs (zero overshoot):
 *      position half-life 0.35 s (omega = ln(2) / 0.35)
 *      look-at  half-life 0.20 s (omega = ln(2) / 0.20)
 *  - Impact FOV punch-in (-3 deg on shots and big hits)
 *  - 3 camera modes: Broadcast, EndOnPro, PlayerLock (console command hurl.Camera.Mode)
 */
UCLASS(BlueprintType)
class AHurlBroadcastCamera : public AActor
{
	GENERATED_BODY()

public:
	static constexpr double WeightBall = 0.60;
	static constexpr double WeightCarrier = 0.25;
	static constexpr double WeightNearestFour = 0.15;

	static constexpr double PositionHalfLifeSec = 0.35;
	static constexpr double LookAtHalfLifeSec = 0.20;

	static constexpr double LookAheadSeconds = 0.40;
	static constexpr double MaxLookAheadCm = 1500.0;

	static constexpr double MinBroadcastHeightCm = 1350.0;
	static constexpr double DefaultBroadcastHeightCm = 1450.0;
	static constexpr double MaxBroadcastHeightCm = 1550.0;

	static constexpr double MinSidelineDistanceCm = 2720.0;
	static constexpr double DefaultSidelineDistance16x9Cm = 3200.0;
	static constexpr double DefaultSidelineDistance21x9Cm = 2820.0;
	static constexpr double MaxSidelineDistanceCm = 3600.0;

	static constexpr float MinBroadcastFovDeg = 30.f;
	static constexpr float DefaultBroadcastFovDeg = 38.f;
	static constexpr float MaxBroadcastFovDeg = 40.f;
	static constexpr float ImpactFovPunchDeg = -3.0f;

	AHurlBroadcastCamera();

	virtual void PostInitializeComponents() override;
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/** Updates spring-damped position, look-at, rotation, and FOV punch for one frame. */
	UFUNCTION(BlueprintCallable, Category = "Hurling|Camera")
	void UpdateTracking(const FHurlBroadcastCameraInput& Input, float DeltaSeconds);

	/** Triggers a smooth -3 deg FOV punch-in for shots and big hits (Intensity 0..1). */
	UFUNCTION(BlueprintCallable, Category = "Hurling|Camera")
	void TriggerImpactPunch(float Intensity = 1.f);

	UFUNCTION(BlueprintCallable, Category = "Hurling|Camera")
	void SetCameraMode(EHurlBroadcastCamMode NewMode);

	UFUNCTION(BlueprintPure, Category = "Hurling|Camera")
	EHurlBroadcastCamMode GetCameraMode() const { return CameraMode; }

	UFUNCTION(BlueprintCallable, Category = "Hurling|Camera")
	void SetAutoTrackWorld(bool bEnable) { bAutoTrackWorld = bEnable; }

	UFUNCTION(BlueprintPure, Category = "Hurling|Camera")
	UCameraComponent* GetCameraComponent() const { return CameraComponent; }

	const FVector& GetSmoothedPosition() const { return SmoothedPosition; }
	const FVector& GetSmoothedLookAt() const { return SmoothedLookAt; }
	const FVector& GetPositionVelocity() const { return PositionVelocity; }
	const FVector& GetLookAtVelocity() const { return LookAtVelocity; }
	const FVector& GetLastDesiredFocus() const { return LastDesiredFocus; }
	float GetCurrentFovDeg() const { return CurrentFovDeg; }
	float GetCurrentImpactPunchDeg() const { return CurrentImpactPunchDeg; }

	// ---- Pure Mathematical & Console Mode Helpers ----
	static FVector ComputeWeightedFocusPoint(const FHurlBroadcastCameraInput& Input);
	static FVector ComputeLookAheadOffset(const FVector& BallVelocity);
	static double ComputeSidelineDistanceForAspect(float AspectRatio);

	/** Exact closed-form second-order critically damped spring (omega = ln(2) / HalfLifeSeconds; zero overshoot). */
	static void StepCriticallyDampedSpring(
		FVector& InOutPosition,
		FVector& InOutVelocity,
		const FVector& Target,
		double HalfLifeSeconds,
		double DeltaSeconds);

	static void StepCriticallyDampedScalar(
		float& InOutValue,
		float& InOutVelocity,
		float Target,
		float HalfLifeSeconds,
		float DeltaSeconds);

	static void SetGlobalCameraMode(EHurlBroadcastCamMode NewMode);
	static EHurlBroadcastCamMode GetGlobalCameraMode();
	static const TCHAR* GetCameraModeName(EHurlBroadcastCamMode Mode);
	static bool ParseCameraMode(const FString& Token, EHurlBroadcastCamMode& OutMode);

private:
	void ApplyOpticsDefaults();
	void ComputeDesiredPose(
		const FHurlBroadcastCameraInput& Input,
		FVector& OutDesiredPos,
		FVector& OutDesiredLookAt,
		float& OutBaseFovDeg) const;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Camera", meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UCameraComponent> CameraComponent;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera", meta = (AllowPrivateAccess = "true"))
	EHurlBroadcastCamMode CameraMode = EHurlBroadcastCamMode::Broadcast;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera", meta = (AllowPrivateAccess = "true"))
	bool bAutoTrackWorld = false;

	FVector SmoothedPosition = FVector::ZeroVector;
	FVector PositionVelocity = FVector::ZeroVector;
	FVector SmoothedLookAt = FVector::ZeroVector;
	FVector LookAtVelocity = FVector::ZeroVector;
	FVector LastDesiredFocus = FVector::ZeroVector;

	float CurrentFovDeg = DefaultBroadcastFovDeg;
	float BaseFovSmoothed = DefaultBroadcastFovDeg;
	float BaseFovVelocity = 0.f;
	float CurrentImpactPunchDeg = 0.f;
	float ImpactPunchVelocity = 0.f;
	float ImpactPunchTargetDeg = 0.f;
	float ImpactPunchHoldRemaining = 0.f;
	bool bSpringInitialized = false;
};
