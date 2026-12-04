#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "HurlingPlayer.generated.h"

class AHurlingSliotar;
class UMaterialInterface;
class USoundBase;
class USpringArmComponent;
class UStaticMesh;
class UStaticMeshComponent;

UCLASS()
class AHurlingPlayer final : public ACharacter
{
	GENERATED_BODY()

public:
	AHurlingPlayer();
	void ApplyDriveInput(const FVector2D& RawStick, float RawSprint);
	const AHurlingSliotar* GetSliotar() const { return Sliotar; }
	const FString& GetPracticeCue() const { return PracticeCue; }
	int32 GetPassTarget() const;
	bool IsChargingShot() const { return ShotStartedAt.IsSet(); }
	float GetShotPower() const;

private:
	enum class ESwing : uint8 { None, Pass, Shot };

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

	void StartSprint();
	void EndSprint();
	void Solo();
	void Pass();
	void BeginShot();
	void EndShot();
	void Scoop();
	void ResetPractice();
	void ShowCue(const TCHAR* Text);
	bool CanSwing() const;
	bool TryCollect(double Reach, double Height);
	void PlayBall();
	void UpdateCamera();

	UStaticMeshComponent* MakeMesh(FName Name, UStaticMesh* Shape);
	void TintPlayer();
	void UpdatePose(float DeltaSeconds);
	FVector CarryPosition() const;
	double SoloArc() const;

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
	bool bReleasePending = false;
	bool bKeyboardSprint = false;
	TOptional<double> ShotStartedAt;
	float ShotPower = 0.f;
	FString PracticeCue;
	double CueUntil = 0.0;
};
