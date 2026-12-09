#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimExecutionContext.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimNodeReference.h"
#include "Animation/TrajectoryTypes.h"
#include "GameFramework/Character.h"
#include "PoseSearch/PoseSearchTrajectoryLibrary.h"
#include "HurlGASPRefCharacter.generated.h"

class UPoseSearchDatabase;

namespace HurlingChar
{
	// Console variable hurl.Char.UseLegacyMesh (1 = legacy 59-bone hurler, 0 = MetaHuman UE5 rig).
	bool UseLegacyMesh();
}

/**
 * C++ AnimInstance parent for /Game/ThirdParty/GASP/ABP_GASP_CMC_Ref.
 * Drives UE 5.8 native Pose Search Motion Matching + Trajectory directly from UCharacterMovementComponent
 * (zero Mover, zero Traversal dependencies) using GASP's migrated Dense Stand databases.
 */
UCLASS()
class UHurlGASPAnimInstance : public UAnimInstance
{
	GENERATED_BODY()

public:
	UHurlGASPAnimInstance();

	virtual void NativeInitializeAnimation() override;
	virtual void NativeUpdateAnimation(float DeltaSeconds) override;

	UFUNCTION(BlueprintCallable, Category = "Hurling|GASP", meta = (BlueprintThreadSafe))
	void OnMotionMatchingUpdate(const FAnimUpdateContext& Context, const FAnimNodeReference& Node);

	UFUNCTION(BlueprintCallable, Category = "Hurling|GASP", meta = (BlueprintThreadSafe))
	void OnMotionMatchingStateUpdated(const FAnimUpdateContext& Context, const FAnimNodeReference& Node);

	UFUNCTION(BlueprintPure, Category = "Hurling|GASP")
	FString GetLastSelectedDatabaseName() const { return LastSelectedDatabaseName; }

	UFUNCTION(BlueprintPure, Category = "Hurling|GASP")
	FString GetLastSelectedAnimName() const { return LastSelectedAnimName; }

	UFUNCTION(BlueprintPure, Category = "Hurling|GASP")
	float GetLastSearchCost() const { return LastSearchCost; }

	UFUNCTION(BlueprintPure, Category = "Hurling|GASP")
	float GetLastPlayRate() const { return LastPlayRate; }

	UFUNCTION(BlueprintPure, Category = "Hurling|GASP")
	int32 GetSearchUpdateCount() const { return SearchUpdateCount; }

	UFUNCTION(BlueprintPure, Category = "Hurling|GASP")
	int32 GetLoadedDatabaseCount() const { return AllLoadedDatabases.Num(); }

#if WITH_EDITOR
	// Builds, compiles, and saves /Game/ThirdParty/GASP/ABP_GASP_CMC_Ref.uasset headlessly.
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Hurling|GASP")
	static bool BuildAndSaveGASPRefAnimBP();
#endif

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|GASP")
	FTransformTrajectory Trajectory;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|GASP")
	float GroundSpeed = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|GASP")
	bool bHasAcceleration = false;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|GASP")
	bool bIsPivoting = false;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|GASP")
	TObjectPtr<UPoseSearchDatabase> DefaultDatabase = nullptr;

private:
	void EnsureDatabasesLoaded();

	UPROPERTY(Transient)
	TArray<TObjectPtr<UPoseSearchDatabase>> IdleDatabases;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UPoseSearchDatabase>> WalkDatabases;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UPoseSearchDatabase>> RunDatabases;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UPoseSearchDatabase>> SprintDatabases;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UPoseSearchDatabase>> StopDatabases;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UPoseSearchDatabase>> AllLoadedDatabases;

	FPoseSearchTrajectoryData TrajectoryData;
	float DesiredControllerYawLastUpdate = 0.f;
	bool bTrajectoryInitialized = false;

	FString LastSelectedDatabaseName;
	FString LastSelectedAnimName;
	float LastSearchCost = MAX_flt;
	float LastPlayRate = 1.f;
	int32 SearchUpdateCount = 0;
};

/**
 * Clean CharacterMovementComponent reference pawn running GASP's UEFN Mannequin and native UE 5.8
 * Pose Search Motion Matching on TestPitch (spawned via `hurl.Debug.SpawnGASPRef`).
 */
UCLASS()
class AHurlGASPRefCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	AHurlGASPRefCharacter();

	void SetSprint(bool bSprint);
	void SetMoveInput(const FVector2D& WorldXY);

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

private:
	bool bWantsSprint = false;
	FVector2D ScriptedWorldInput = FVector2D::ZeroVector;
};
