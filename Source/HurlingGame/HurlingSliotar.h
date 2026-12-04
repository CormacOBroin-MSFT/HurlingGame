#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HurlingPractice.h"
#include "HurlingSliotar.generated.h"

class UMaterialInterface;
class UStaticMeshComponent;

enum class ESliotarState : uint8
{
	Carried, Solo, Shot, Loose
};

UCLASS()
class AHurlingSliotar final : public AActor
{
	GENERATED_BODY()

public:
	AHurlingSliotar();

	void CarryAt(const FVector& Position);
	void Pop(const FVector& Velocity);
	void Strike(const FVector& Velocity, bool bTimed);
	void EndSolo();

	ESliotarState GetState() const { return State; }
	const HurlingPractice::FShot& GetLastShot() const { return LastShot; }
	double GetBestRange() const { return BestRange; }
	float GetSoloAge() const;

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

	ESliotarState State = ESliotarState::Carried;
	HurlingPractice::FShot LastShot;
	FVector ShotOrigin = FVector::ZeroVector;
	FVector PreviousBallLocation = FVector::ZeroVector;
	double SoloStartedAt = 0.0;
	double BestRange = 0.0;
};
