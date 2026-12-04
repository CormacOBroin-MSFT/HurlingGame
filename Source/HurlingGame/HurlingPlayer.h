#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "HurlingPractice.h"
#include "HurlingPlayer.generated.h"

class AHurlingPracticeMode;
class AHurlingSliotar;
class UMaterialInterface;
class USoundBase;
class USpringArmComponent;
class UStaticMesh;
class UStaticMeshComponent;

enum class EHurlerRole : uint8 { Captain, Support, Visitor, Keeper };

UCLASS()
class AHurlingPlayer final : public ACharacter
{
	GENERATED_BODY()

public:
	AHurlingPlayer();
	void ApplyDriveInput(const FVector2D& RawStick, float RawSprint, bool bGuard, float DeltaSeconds);
	void GuideTo(const FVector& Destination, float Pace, bool bGuard, float DeltaSeconds);
	void SetDrillRole(EHurlerRole InRole) { DrillRole = InRole; }
	bool IsHome() const { return DrillRole == EHurlerRole::Captain || DrillRole == EHurlerRole::Support; }
	bool IsKeeper() const { return DrillRole == EHurlerRole::Keeper; }
	bool ResetAt(const FTransform& Start);
	void ReactToSave(const FVector& ContactPoint, double ParrySide);
	void ShowCue(const TCHAR* Text);
	void ReceiveContact(const FVector& VelocityDelta, float Recovery);
	bool StartContact(HurlingPractice::EContact Action);
	void ClearToward(const FVector& Destination);
	void LoseSliotar();
	bool HasSliotar() const;
	bool IsGuarding() const;
	FVector CarryPosition() const;
	const FVector& GetDriveDirection() const { return DriveDirection; }
	const AHurlingSliotar* GetSliotar() const { return Sliotar; }
	const FString& GetPracticeCue() const { return PracticeCue; }
	int32 GetPassTarget() const;
	bool IsChargingShot() const { return ShotStartedAt.IsSet(); }
	float GetShotPower() const;
	bool IsGoalModifierHeld() const;
	void BeginShot();
	void EndShot();
	void ResumeShotCharge(double StartedAt);
	void QueueReceivedShot(float Power, bool bGoal, const FVector& Aim);

private:
	enum class ESwing : uint8 { None, Pass, Shot, Clearance };

	struct FLimbMeshes
	{
		UStaticMeshComponent* UpperArm;
		UStaticMeshComponent* Forearm;
		UStaticMeshComponent* Hand;
		UStaticMeshComponent* Thigh;
		UStaticMeshComponent* Shin;
		UStaticMeshComponent* Boot;
	};

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void SetupPlayerInputComponent(UInputComponent* Input) override;

	void Solo();
	void Pass();
	void Scoop();
	void Shoulder();
	void Move(const FVector& Direction, float Strength, float SpeedLimit, bool bGuard, float DeltaSeconds);
	bool CanSwing() const;
	bool TryCollect(double Reach, double Height);
	void PlayBall();
	void UpdateCamera(float DeltaSeconds);

	UStaticMeshComponent* MakeMesh(FName Name, UStaticMesh* Shape);
	void TintPlayer();
	void UpdatePose(float DeltaSeconds);
	double SoloArc() const;

	UPROPERTY()
	TObjectPtr<AHurlingPracticeMode> PracticeMode;

	UPROPERTY()
	TObjectPtr<AHurlingSliotar> Sliotar;

	UPROPERTY()
	TObjectPtr<USpringArmComponent> BroadcastArm;

	UPROPERTY()
	TObjectPtr<USceneComponent> VisualRoot;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> BaseMaterial;

	UPROPERTY()
	TObjectPtr<USoundBase> FootstepSound;

	// All visual mesh pointers reference default subobjects owned by the character.
	UStaticMeshComponent* Torso;
	UStaticMeshComponent* Shorts;
	UStaticMeshComponent* Neck;
	UStaticMeshComponent* Head;
	UStaticMeshComponent* Helmet;
	UStaticMeshComponent* FaceGuard;
	UStaticMeshComponent* Shaft;
	UStaticMeshComponent* Blade;
	UStaticMeshComponent* Grip;
	FLimbMeshes Limbs[2];

	FVector CarryLocal = FVector::ZeroVector;
	FVector DriveDirection = FVector::ForwardVector;
	FVector SwingDirection = FVector::ForwardVector;
	TOptional<FVector> QueuedShotAim;
	FVector ContactMomentum = FVector::ZeroVector;
	FVector GaitDirection = FVector::ForwardVector;
	FVector ContactWrist = FVector::ZeroVector;
	FVector ContactDirection = FVector::ForwardVector;
	double GaitPhase = 0.0;
	float GaitBlend = 0.0f;
	float SprintBlend = 0.0f;
	float SoloAnimationAge = 1.0f;
	float StrikeAge = 1.0f;
	ESwing QueuedSwing = ESwing::None;
	ESwing Swing = ESwing::None;
	EHurlerRole DrillRole = EHurlerRole::Captain;
	HurlingPractice::EContact Contact = HurlingPractice::EContact::None;
	float ContactAge = 0.f;
	float RecoveryTime = 0.f;
	float SaveTime = 0.f;
	double SaveSide = 0.0;
	double SaveHeight = 0.0;
	bool bGuarding = false;
	bool bContactPending = false;
	bool bReleasePending = false;
	TOptional<double> ShotStartedAt;
	float ShotPower = 0.f;
	bool bGoalAttempt = false;
	FString PracticeCue;
	double CueUntil = 0.0;
};
