#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HurlingPractice.h"
#include "HurlingSliotar.generated.h"

class UMaterialInterface;
class USoundBase;
class UStaticMeshComponent;

enum class ESliotarState : uint8
{
	Carried, Solo, Pass, Shot, Loose
};

UCLASS()
class AHurlingSliotar final : public AActor
{
	GENERATED_BODY()

public:
	AHurlingSliotar();

	void CarryAt(const FVector& Position);
	void MoveWithPlayer(const FVector& Position, bool bSolo);
	void Pass(const FVector& Velocity);
	void Strike(const FVector& Velocity, float Power);

	ESliotarState GetState() const { return State; }
	bool IsInPossession() const { return State == ESliotarState::Carried || State == ESliotarState::Solo; }
	const HurlingPractice::FShot& GetLastShot() const { return LastShot; }
	const HurlingPractice::FPass& GetLastPass() const { return LastPass; }
	double GetBestRange() const { return BestRange; }

private:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	void Launch(ESliotarState NextState, const FVector& Velocity);
	void TrackCrossing(const FVector& Current);

	UFUNCTION()
	void OnBallHit(UPrimitiveComponent* HitComponent, AActor* OtherActor, UPrimitiveComponent* OtherComponent,
		FVector NormalImpulse, const FHitResult& Hit);

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Mesh;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> BaseMaterial;

	UPROPERTY()
	TObjectPtr<USoundBase> HurleySound;

	UPROPERTY()
	TObjectPtr<USoundBase> BounceSound;

	UPROPERTY()
	TObjectPtr<USoundBase> PostSound;

	UPROPERTY()
	TObjectPtr<USoundBase> ScoreSound;

	ESliotarState State = ESliotarState::Carried;
	HurlingPractice::FShot LastShot;
	HurlingPractice::FPass LastPass;
	FVector ShotOrigin = FVector::ZeroVector;
	FVector PreviousBallLocation = FVector::ZeroVector;
	double BestRange = 0.0;
	double LastImpactAudio = -1.0;
};
