#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HurlingPitch.generated.h"

class AHurlingSidelineCast;
class AHurlingStadiumLiveProps;
class AHurlingTurfShellActor;
class APostProcessVolume;
class UAudioComponent;
class UDirectionalLightComponent;
class UExponentialHeightFogComponent;
class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class USkyAtmosphereComponent;
class USkyLightComponent;
class USpotLightComponent;
class UStaticMesh;
class UStaticMeshComponent;
class UVolumetricCloudComponent;

UENUM(BlueprintType)
enum class EHurlLightingPreset : uint8
{
	SummerAfternoon = 0,
	FloodlitEvening = 1
};

UCLASS()
class AHurlingPitch final : public AActor
{
	GENERATED_BODY()

public:
	AHurlingPitch();
	void ShowPracticeMarkers(bool bShowStart, bool bShowGates);
	void ReactToScore(double ScoringEnd = 1.0);
	UFUNCTION(BlueprintCallable, Category = "Lighting")
	void ApplyLightingPreset(EHurlLightingPreset Preset);
	UFUNCTION(BlueprintPure, Category = "Lighting")
	EHurlLightingPreset GetLightingPreset() const { return CurrentLightingPreset; }
	AHurlingStadiumLiveProps* GetLiveProps() const { return LiveProps; }
	AHurlingSidelineCast* GetSidelineCast() const { return SidelineCast; }
	AHurlingTurfShellActor* GetTurfShells() const { return TurfShells; }

private:
	virtual void BeginPlay() override;
	// Adopts editable level lighting actors (AshfieldPark.umap) when present, removing fallback duplicates.
	void BindLevelLighting();
	// Applies UHurlingLookSettings to the sun, sky, clouds, haze and the authored turf.
	void ApplyLook();
	void EnsureFloodlightBanks();
	void ApplyFixedManualExposure(float ExposureBias, bool bEveningMode);
	void SyncCameraExposure();
	void SyncTurfStripeWidth();
	UInstancedStaticMeshComponent& MakeBatch(FName Name, FColor Colour, bool bBlocksPlay = false,
		UStaticMesh* Shape = nullptr, UMaterialInterface* Material = nullptr);
	void BuildEndMarkings(UInstancedStaticMeshComponent& Lines, double End);
	void AddNetCollision(const FVector& Centre, const FVector& Size, FName Tag);

	struct FGoalKit
	{
		bool bPosts = false;
		bool bNet = false;
		bool bBackstopNet = false;
		bool bBackstopFrame = false;
	};
	struct FStadiumKit
	{
		bool bFarStand = false;
		bool bNearStand = false;
		bool bEndStands = false;
		bool bPerimeter = false;
	};
	UStaticMeshComponent* SpawnAuthored(const FString& Folder, const FString& Name, const FTransform& At = FTransform::Identity);
	bool SpawnTurf();
	FGoalKit SpawnGoals();
	FStadiumKit SpawnStadium();
	void SpawnSurroundings();
	bool FillAuthoredCrowd(const FStadiumKit& Stadium);
	void CalmCrowd();
	void BuildNets(UInstancedStaticMeshComponent& Fixtures, UInstancedStaticMeshComponent& GoalMesh,
		UInstancedStaticMeshComponent& BackstopMesh, UInstancedStaticMeshComponent& BackstopFrame,
		const FGoalKit& GoalKit, double End);

	UPROPERTY()
	TObjectPtr<UDirectionalLightComponent> Sun;

	UPROPERTY()
	TObjectPtr<USkyAtmosphereComponent> Atmosphere;

	UPROPERTY()
	TObjectPtr<USkyLightComponent> SkyFill;

	UPROPERTY()
	TObjectPtr<UExponentialHeightFogComponent> Haze;

	UPROPERTY()
	TObjectPtr<UVolumetricCloudComponent> Clouds;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> TurfInstance;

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

	UPROPERTY()
	TObjectPtr<UInstancedStaticMeshComponent> PracticeStartMarkers;

	UPROPERTY()
	TArray<TObjectPtr<UMaterialInstanceDynamic>> SpectatorMaterials;

	UPROPERTY()
	TObjectPtr<AHurlingStadiumLiveProps> LiveProps;

	UPROPERTY()
	TObjectPtr<AHurlingSidelineCast> SidelineCast;

	UPROPERTY()
	TObjectPtr<AHurlingTurfShellActor> TurfShells;

	UPROPERTY()
	TObjectPtr<APostProcessVolume> LevelPostProcess;

	UPROPERTY()
	TArray<TObjectPtr<USpotLightComponent>> FloodlightBeams;

	UPROPERTY()
	TArray<TObjectPtr<UMaterialInstanceDynamic>> FloodlightLampMaterials;

	EHurlLightingPreset CurrentLightingPreset = EHurlLightingPreset::SummerAfternoon;
	float ActiveExposureBias = -0.62f;
	FTimerHandle CrowdReactionTimer;
	int32 AuthoredParts = 0;
	bool bShowPassGates = true;
	bool bShowPracticeStart = true;
};
