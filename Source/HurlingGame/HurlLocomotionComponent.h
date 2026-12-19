#pragma once

#include "CoreMinimal.h"
#include "HurlAITuning.h"
#include "HurlPlayerPart.h"
#include "HurlLocomotionComponent.generated.h"

/** The hurler's movement model: stick shaping, the sprint ramp, cuts, stamina, guard and jockey speed caps, set-piece aim. */
UCLASS()
class UHurlLocomotionComponent final : public UHurlPlayerPart
{
	GENERATED_BODY()
	friend class AHurlingPlayer;

public:
	/** The drive input after the solo-flag head (AHurlingPlayer::ApplyDriveInput keeps that head). */
	void ApplyDriveInput(const FVector2D& RawStick, float RawSprint, bool bGuard, float DeltaSeconds);
	void AimSetPiece(const FVector& Direction);
	void GuideTo(const FVector& Destination, float Pace, bool bGuard, float DeltaSeconds, bool bWantsSprint = false);
	void RunTimedTo(const FVector& Destination, float SpeedCmS, float DeltaSeconds);
	float GetMaxRunSpeed() const;
	bool IsGuarding() const;
	void SetStaminaForTest(float NewValue, bool bExhausted = false) { StaminaState.Value = FMath::Clamp(NewValue, 0.f, 1.f); StaminaState.bExhausted = bExhausted; }

	const FVector& GetDriveDirection() const { return DriveDirection; }
	float GetSprintRamp() const { return SprintRamp; }
	float GetCutCommitRemaining() const { return CutCommitRemaining; }
	float GetCutExitBoostRemaining() const { return CutExitBoostRemaining; }
	int32 GetStickFlickHistoryNum() const { return StickFlickHistory.Num(); }
	const FVector& GetDesiredMoveVelocity() const { return DesiredMoveVelocity; }
	const FHurlStaminaState& GetStaminaState() const { return StaminaState; }
	float GetStamina() const { return StaminaState.Value; }
	bool IsStaminaExhausted() const { return StaminaState.bExhausted; }
	/** The raw guard input of the last move (IsGuarding also needs the hurler free to guard). */
	bool IsGuardInput() const { return bGuarding; }

private:
	void Move(const FVector& Direction, float Strength, float SpeedLimit, bool bGuard, float DeltaSeconds);
	void StepSprintRamp(bool bSprinting, float DeltaSeconds);

	FVector DriveDirection = FVector::ForwardVector;
	float SprintRamp = 0.f;
	float CutCommitRemaining = 0.f;
	float CutExitBoostRemaining = 0.f;
	struct FStickHistorySample
	{
		double TimeSec = 0.0;
		FVector Dir = FVector::ZeroVector;
	};
	TArray<FStickHistorySample> StickFlickHistory;
	FVector DesiredMoveVelocity = FVector::ZeroVector;
	FHurlStaminaState StaminaState;
	bool bGuarding = false;
};
