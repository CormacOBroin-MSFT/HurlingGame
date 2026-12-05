#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "HurlingTurfDetailComponent.generated.h"

class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;

// Renders a camera-centered ring of ~1,250 non-colliding, non-shadow-casting 3D short-cut turf tuft clusters
// matched to the pitch's world-space mowing stripes, wear, and GrassTint. Snaps in deterministic 180 cm world-grid
// increments so interior blades never swim, pop, or change variant as the camera pans, and smoothly sinks into the
// pitch surface between 18 m and 34 m via PerInstanceFadeAmount.
UCLASS(ClassGroup = (Ashfield), meta = (BlueprintSpawnableComponent))
class HURLINGGAME_API UHurlingTurfDetailComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UHurlingTurfDetailComponent();

	// Updates the turf ring focus point in world space (cm). Only updates instance transforms when focus crosses a
	// 180 cm snap boundary, and clamps tufts strictly inside the playing pitch (|X| < 7230, |Y| < 4230).
	UFUNCTION(BlueprintCallable, Category = "Ashfield|Turf")
	void UpdateFocus(const FVector& InWorldFocus);

	// Copies current UHurlingLookSettings turf parameters (GrassTint, StripeContrast, WearAmount, etc.) to M_TurfClump3D.
	UFUNCTION(BlueprintCallable, Category = "Ashfield|Turf")
	void ApplyLookSettings();

	// Toggles visibility of all 3D turf tufts without deallocating instance buffers.
	UFUNCTION(BlueprintCallable, Category = "Ashfield|Turf")
	void SetTurfVisible(bool bInVisible);

	// Enables lightweight camera-focus auto-tracking when UpdateFocus is not being driven explicitly each frame.
	UFUNCTION(BlueprintCallable, Category = "Ashfield|Turf")
	void SetAutoTrackCamera(bool bInAutoTrack);

	UFUNCTION(BlueprintPure, Category = "Ashfield|Turf")
	int32 GetActiveTuftCount() const { return ActiveTuftCount; }

protected:
	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	void InitializeBatches();
	void RebuildRingAtCell(int32 InSnapCellX, int32 InSnapCellY);

	UPROPERTY()
	TObjectPtr<UInstancedStaticMeshComponent> ClumpBatchA;

	UPROPERTY()
	TObjectPtr<UInstancedStaticMeshComponent> ClumpBatchB;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> TurfMaterialInstance;

	TArray<FIntPoint> OffsetsA;
	TArray<FIntPoint> OffsetsB;
	TArray<FTransform> ScratchTransformsA;
	TArray<FTransform> ScratchTransformsB;

	int32 CurrentSnapCellX = TNumericLimits<int32>::Max();
	int32 CurrentSnapCellY = TNumericLimits<int32>::Max();
	int32 ActiveTuftCount = 0;

	bool bInitialized = false;
	bool bAutoTrackCamera = true;
	float AutoTrackSuppressTimer = 0.f;
};
