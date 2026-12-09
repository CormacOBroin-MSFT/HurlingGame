#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HurlingTurfShellActor.generated.h"

class UDecalComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UStaticMeshComponent;

// Renders the full-pitch 6-layer volumetric shell-fur grass mesh (SM_TurfShells + M_TurfShells) synced to
// UHurlingLookSettings, and owns a zero-allocation fixed pool of 48 deferred decals (M_TurfSkidDecal) for
// dynamic torn-loam boot skids and strike divots on the pitch plane.
UCLASS()
class HURLINGGAME_API AHurlingTurfShellActor : public AActor
{
	GENERATED_BODY()

public:
	AHurlingTurfShellActor();

	// Syncs M_TurfShells parameters (GrassTint, StripeContrast, WearAmount, Patchiness, Dryness, PaintWear, Sheen)
	// from UHurlingLookSettings so the 6 volumetric shells match M_PitchTurf seamlessly.
	UFUNCTION(BlueprintCallable, Category = "Ashfield|Turf")
	void ApplyLookSettings();

	// Shows or hides the 6-layer volumetric turf shell mesh without reallocating components or materials.
	UFUNCTION(BlueprintCallable, Category = "Ashfield|Turf")
	void SetShellsVisible(bool bInVisible);

	// Stamps a torn-loam boot skid or divot scar onto the pitch at Location oriented along YawDeg (degrees).
	// Reuses the fixed 48-slot decal ring buffer with zero runtime allocations.
	UFUNCTION(BlueprintCallable, Category = "Ashfield|Turf")
	void StampTurfMark(const FVector& Location, double YawDeg, float Scale = 1.0f);

	// Hides and resets all pooled boot-skid / divot decals on the pitch.
	UFUNCTION(BlueprintCallable, Category = "Ashfield|Turf")
	void ClearTurfMarks();

	UFUNCTION(BlueprintPure, Category = "Ashfield|Turf")
	int32 GetActiveMarkCount() const { return ActiveMarkCount; }

	UFUNCTION(BlueprintPure, Category = "Ashfield|Turf")
	UStaticMeshComponent* GetTurfShellMesh() const { return TurfShellMesh; }

	UFUNCTION(BlueprintPure, Category = "Ashfield|Turf")
	UMaterialInstanceDynamic* GetTurfShellMaterial() const { return TurfShellMaterial; }

protected:
	virtual void BeginPlay() override;

private:
	void InitializeShells();
	void InitializeDecalPool();

	UPROPERTY(VisibleAnywhere, Category = "Ashfield|Turf")
	TObjectPtr<UStaticMeshComponent> TurfShellMesh;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> TurfShellMaterial;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> SkidDecalMaterial;

	UPROPERTY()
	TArray<TObjectPtr<UDecalComponent>> DecalPool;

	TArray<uint8> MarkActiveFlags;
	int32 NextMarkIndex = 0;
	int32 ActiveMarkCount = 0;
	int32 NextSortOrder = 1;

	bool bShellsInitialized = false;
	bool bDecalPoolInitialized = false;
	bool bShellsVisible = true;
};
