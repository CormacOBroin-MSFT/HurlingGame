#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HurlingPitch.generated.h"

class UAudioComponent;
class UInstancedStaticMeshComponent;
class UMaterialInterface;
class UStaticMesh;
class UStaticMeshComponent;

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

	// Authored venue kit: each returns true when the real asset replaced its procedural stand-in.
	struct FStadiumKit
	{
		bool bFarStand = false;
		bool bNearStand = false;
		bool bEndStands = false;
		bool bPerimeter = false;
	};
	UStaticMeshComponent* SpawnAuthored(const FString& Folder, const FString& Name, const FTransform& At = FTransform::Identity);
	bool SpawnTurf();
	bool SpawnGoals();
	FStadiumKit SpawnStadium();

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

	int32 AuthoredParts = 0;
	bool bShowPassGates = true;
};
