#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "GameFramework/Character.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Subsystems/WorldSubsystem.h"
#include "HurlMetaHumanProtoCharacter.generated.h"

class UMaterialInterface;
class USkeletalMeshComponent;
class UStaticMeshComponent;

UCLASS()
class UHurlMetaHumanProtoLib : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
#if WITH_EDITOR
	// Builds, compiles, and saves /Game/MetaHumans/ABP_MetaHuman_Retarget_Ref.uasset headlessly.
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Hurling|MetaHuman")
	static bool BuildAndSaveMetaHumanRetargetABP();
#endif
};

/**
 * Phase 2.1 MetaHuman Hurler Prototype (Go/No-Go Gate).
 * Follows GASP's exact MetaHuman architecture:
 *   Hidden UEFN_Mannequin driver mesh running ABP_GASP_CMC_Ref (native UE 5.8 Pose Search)
 *   -> Visible MetaHuman Body (m_med_nrw_body) running ABP_MetaHuman_Retarget_Ref (RTG_UEFN_to_Metahuman_nrw)
 *   -> Leader-posed Face (Kellan_FaceMesh), Ashfield/Kilross kit clothing, sculpted helmet/grille & hurley.
 * Enforces broadcast LOD 3-4 (>12m) and close-up LOD 0-1 (<=7.5m) with zero grooms under helmets.
 */
UCLASS()
class AHurlMetaHumanProtoCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	AHurlMetaHumanProtoCharacter();

	void ConfigureTeam(bool bInHomeTeam, int32 InShirtNumber);
	void SetDemoPatrol(bool bEnable, const FVector& InAnchor, float InRadiusCm, float InPhaseRad, bool bInSprint);
	void SetMoveInput(const FVector2D& WorldXY, bool bSprint);
	void ApplyLODForCameraDistance(double DistanceCm, bool bAllowCloseupLOD);

	USkeletalMeshComponent* GetMetaHumanBody() const { return MetaHumanBody; }
	USkeletalMeshComponent* GetMetaHumanFace() const { return MetaHumanFace; }
	int32 GetActiveForcedLOD() const { return CurrentForcedLOD; }

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

private:
	void SetupMetaHumanRig();
	void ApplyKitMaterials();
	void AttachHurlingGear();

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USkeletalMeshComponent> MetaHumanBody = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USkeletalMeshComponent> MetaHumanFace = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USkeletalMeshComponent> MetaHumanTop = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USkeletalMeshComponent> MetaHumanBottom = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USkeletalMeshComponent> MetaHumanShoes = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> HelmetMesh = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> GrilleMesh = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> HurleyMesh = nullptr;

	bool bHomeTeam = true;
	int32 ShirtNumber = 8;
	bool bDemoPatrol = false;
	bool bPatrolSprint = false;
	FVector PatrolAnchor = FVector::ZeroVector;
	float PatrolRadiusCm = 550.f;
	float PatrolPhaseRad = 0.f;
	float PatrolTime = 0.f;
	FVector2D ScriptedInput = FVector2D::ZeroVector;
	int32 CurrentForcedLOD = -1;
	float LodUpdateTimer = 0.f;
};

/**
 * Self-contained Phase 2.1 Go/No-Go visual & 30-MetaHuman RTX GPU benchmark subsystem.
 * Activated only when `-Phase21Capture=<out_dir>` is passed on the command line.
 */
UCLASS()
class UHurlPhase21CaptureSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

private:
	bool Tick(float DeltaSeconds);

	FString OutputDir;
	FString Mode;
	int32 Step = 0;
	double Elapsed = 0.0;
	double StepTimer = 0.0;
	int32 LodChangesDuringZoom = 0;
	TArray<double> FrameMsSamples;
	TArray<double> GameMsSamples;
	TArray<double> GpuMsSamples;
	TWeakObjectPtr<class ACameraActor> OverrideCam;
	FTSTicker::FDelegateHandle TickerHandle;
};
