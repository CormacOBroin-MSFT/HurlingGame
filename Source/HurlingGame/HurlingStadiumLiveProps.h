#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HurlingStadiumLiveProps.generated.h"

class UCanvas;
class UCanvasRenderTarget2D;
class UFont;
class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UPointLightComponent;
class UStaticMesh;
class UStaticMeshComponent;
class UHurlingTurfDetailComponent;

// Modular stadium live-props actor owning:
//  1) Camera-ring 3D short-cut grass tufts (UHurlingTurfDetailComponent)
//  2) Live 3D electronic scoreboard (UCanvasRenderTarget2D 512x256 aligned to SM_Stadium_Scoreboard at X=10228)
//  3) 8 warm recessed 3400K non-shadow-casting concourse / vomitory / tunnel practical lights
//  4) Pooled ballistic 3D turf-divot & goal-net dust burst emitter (zero idle CPU cost)
//  5) Extra 3 CC0 woodland species loader (surroundings_extra_layout.json)
UCLASS()
class HURLINGGAME_API AHurlingStadiumLiveProps : public AActor
{
	GENERATED_BODY()

public:
	AHurlingStadiumLiveProps();

	// Updates the 3D electronic scoreboard; re-renders CanvasRenderTarget2D only when score, team info, half, or
	// integer count-up clock second changes (zero per-frame cost).
	UFUNCTION(BlueprintCallable, Category = "Ashfield|Stadium")
	void UpdateScoreboard(
		const FString& InHomeName, const FString& InHomeCode, int32 InHomeGoals, int32 InHomePoints, const FColor& InHomeColor,
		const FString& InAwayName, const FString& InAwayCode, int32 InAwayGoals, int32 InAwayPoints, const FColor& InAwayColor,
		int32 InHalf, float InTimeLeftSec, float InHalfLengthSec = 180.f);

	// Emits a ballistic spray of 3D grass blades & dark Irish loam divots from ground strikes, tackles, or heavy bounces.
	UFUNCTION(BlueprintCallable, Category = "Ashfield|VFX")
	void SpawnTurfBurst(const FVector& InLocation, const FVector& InImpulseDir, int32 InCount = 14);

	// Emits a soft chalk/mist puff when the sliotar ripples the goal net or strikes a painted line/post.
	UFUNCTION(BlueprintCallable, Category = "Ashfield|VFX")
	void SpawnNetDust(const FVector& InLocation, int32 InCount = 14);

	// Forwards focus updates to the camera-ring 3D turf component.
	UFUNCTION(BlueprintCallable, Category = "Ashfield|Turf")
	void UpdateTurfFocus(const FVector& InWorldFocus);

	// Spawns the additional 3 CC0 woodland species from Content/Ashfield/Data/surroundings_extra_layout.json.
	UFUNCTION(BlueprintCallable, Category = "Ashfield|Stadium")
	void SpawnExtraSurroundings();

	UFUNCTION(BlueprintPure, Category = "Ashfield|Turf")
	UHurlingTurfDetailComponent* GetTurfDetail() const { return TurfDetail; }

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

private:
	struct FScoreboardState
	{
		FString HomeName = TEXT("ASHFIELD");
		FString HomeCode = TEXT("ASH");
		int32 HomeGoals = 0;
		int32 HomePoints = 0;
		FColor HomeColor = FColor(33, 99, 123);

		FString AwayName = TEXT("KILROSS");
		FString AwayCode = TEXT("KIL");
		int32 AwayGoals = 0;
		int32 AwayPoints = 0;
		FColor AwayColor = FColor(154, 43, 35);

		int32 Half = 1;
		int32 ElapsedWholeSec = 0;
		int32 AddedMinutes = 0;
		bool bValid = false;

		bool Matches(const FScoreboardState& Other) const;
	};

	struct FBurstParticle
	{
		FVector Position = FVector::ZeroVector;
		FVector Velocity = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		FRotator AngularVel = FRotator::ZeroRotator;
		FVector BaseScale = FVector::OneVector;
		float Age = 0.f;
		float Lifetime = 0.65f;
		bool bActive = false;
	};

	void SetupScoreboard();
	void SetupConcourseLights();
	void SetupBurstPools();
	void RefreshBurstBatch(UInstancedStaticMeshComponent* InBatch, TArray<FBurstParticle>& InPool,
		TArray<FTransform>& InScratch, float InDeltaTime, float InGravityZ, float InDrag, bool bInBounceGround);

	UFUNCTION()
	void HandleScoreboardCanvasUpdate(UCanvas* InCanvas, int32 InWidth, int32 InHeight);

	UPROPERTY(VisibleAnywhere, Category = "Ashfield|Turf")
	TObjectPtr<UHurlingTurfDetailComponent> TurfDetail;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> ScoreboardScreen;

	UPROPERTY()
	TObjectPtr<UCanvasRenderTarget2D> ScoreboardRT;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> ScoreboardMaterial;

	UPROPERTY()
	TObjectPtr<UFont> ScoreboardFont;

	UPROPERTY()
	TObjectPtr<UStaticMesh> FallbackPlaneMesh;

	UPROPERTY()
	TObjectPtr<UStaticMesh> DustSphereMesh;

	UPROPERTY()
	TArray<TObjectPtr<UPointLightComponent>> ConcourseLights;

	UPROPERTY()
	TObjectPtr<UInstancedStaticMeshComponent> TurfBurstBatch;

	UPROPERTY()
	TObjectPtr<UInstancedStaticMeshComponent> NetDustBatch;

	FScoreboardState ScoreState;
	TArray<FBurstParticle> TurfParticles;
	TArray<FBurstParticle> DustParticles;
	TArray<FTransform> TurfScratchTransforms;
	TArray<FTransform> DustScratchTransforms;
	int32 TurfCursor = 0;
	int32 DustCursor = 0;
	int32 ActiveBurstCount = 0;
	FRandomStream BurstRng;
	bool bExtraSurroundingsSpawned = false;

public:
	UPROPERTY(EditAnywhere, Category = "Ashfield|Stadium")
	bool bAutoSpawnExtraSurroundings = true;
};
