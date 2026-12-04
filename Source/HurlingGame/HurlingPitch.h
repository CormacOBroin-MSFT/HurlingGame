#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HurlingPitch.generated.h"

class UAudioComponent;
class UInstancedStaticMeshComponent;
class UMaterialInterface;
class UStaticMesh;

UCLASS()
class AHurlingPitch final : public AActor
{
	GENERATED_BODY()

public:
	AHurlingPitch();
	void ShowPassGates(bool bShow);

private:
	virtual void BeginPlay() override;
	UInstancedStaticMeshComponent& MakeBatch(FName Name, FColor Colour, bool bBlocksPlay = false,
		UStaticMesh* Shape = nullptr, UMaterialInterface* Material = nullptr);
	void BuildEndMarkings(UInstancedStaticMeshComponent& Lines, double End);
	void BuildNets(UInstancedStaticMeshComponent& Fixtures, UInstancedStaticMeshComponent& GoalMesh,
		UInstancedStaticMeshComponent& BackstopMesh, double End);
	void AddNetCollision(const FVector& Centre, const FVector& Size, FName Tag);

	UPROPERTY()
	TObjectPtr<UStaticMesh> Cube;

	UPROPERTY()
	TObjectPtr<UStaticMesh> Cylinder;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> BaseMaterial;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> TurfMaterial;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> CrowdMaterial;

	UPROPERTY()
	TObjectPtr<UStaticMesh> SpectatorMesh;

	UPROPERTY()
	TObjectPtr<UAudioComponent> CrowdAudio;

	UPROPERTY()
	TObjectPtr<UInstancedStaticMeshComponent> PassGateMarkers;

	bool bShowPassGates = true;
};
