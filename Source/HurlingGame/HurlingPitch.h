#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HurlingPitch.generated.h"

class UInstancedStaticMeshComponent;
class UMaterialInterface;
class UStaticMesh;

UCLASS()
class AHurlingPitch final : public AActor
{
	GENERATED_BODY()

public:
	AHurlingPitch();

private:
	virtual void BeginPlay() override;
	UInstancedStaticMeshComponent& MakeBatch(FName Name, FColor Colour, bool bBlocksPlay = false);

	UPROPERTY()
	TObjectPtr<UStaticMesh> Cube;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> BaseMaterial;
};
