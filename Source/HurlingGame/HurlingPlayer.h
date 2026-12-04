#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "HurlingPlayer.generated.h"

class AHurlingSliotar;
class UMaterialInterface;
class UStaticMesh;
class UStaticMeshComponent;

UCLASS()
class AHurlingPlayer final : public ACharacter
{
	GENERATED_BODY()

public:
	AHurlingPlayer();
	const AHurlingSliotar* GetSliotar() const { return Sliotar; }
	const FString& GetPracticeCue() const { return PracticeCue; }

private:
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

	void RunForward(float Value);
	void RunRight(float Value);
	void AimYaw(float Value);
	void AimPitch(float Value);
	void StartSprint();
	void EndSprint();
	void Solo();
	void Strike();
	void ReleaseStrike();
	void Scoop();
	void ResetPractice();
	void ShowCue(const TCHAR* Text);
	bool WithinReach(double Radius) const;

	UStaticMeshComponent* MakeMesh(FName Name, UStaticMesh* Shape);
	void TintPlayer();
	void UpdatePose(float DeltaSeconds);
	FVector CarryPosition() const;

	UPROPERTY()
	TObjectPtr<AHurlingSliotar> Sliotar;

	UPROPERTY()
	TObjectPtr<USceneComponent> VisualRoot;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> BaseMaterial;

	// All visual mesh pointers reference default subobjects owned by the character.
	UStaticMeshComponent* Torso;
	UStaticMeshComponent* Shorts;
	UStaticMeshComponent* Head;
	UStaticMeshComponent* Helmet;
	UStaticMeshComponent* FaceGuard;
	UStaticMeshComponent* Shaft;
	UStaticMeshComponent* Blade;
	UStaticMeshComponent* Grip;
	FLimbMeshes Limbs[2];

	FVector CarryLocal = FVector::ZeroVector;
	FVector GaitDirection = FVector::ForwardVector;
	FVector ContactWrist = FVector::ZeroVector;
	FVector ContactDirection = FVector::ForwardVector;
	double GaitPhase = 0.0;
	float GaitBlend = 0.0f;
	float SprintBlend = 0.0f;
	float SoloAnimationAge = 1.0f;
	float StrikeAge = 1.0f;
	bool bReleasePending = false;
	bool bTimedStrike = false;
	FString PracticeCue;
	double CueUntil = 0.0;
};
