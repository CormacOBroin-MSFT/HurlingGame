#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HurlingSidelineCast.generated.h"

class AHurlingSliotar;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class USceneComponent;
class USkeletalMeshComponent;
class UStaticMesh;
class UStaticMeshComponent;
struct FHurlerPoseInput;

/** Recorded transform snapshot for one umpire (root + white/green flags) in a fixed-60Hz replay frame. */
struct FReplayOfficialUmpirePose
{
	FTransform Root = FTransform::Identity;
	FTransform WhiteFlag = FTransform::Identity;
	FTransform GreenFlag = FTransform::Identity;
};

/** Recorded snapshot for all match officials (referee + umpires) in a replay frame (Phase 1.5). */
struct FReplayOfficialsSnapshot
{
	bool bHasReferee = false;
	FTransform RefereeTransform = FTransform::Identity;
	// The referee's locomotion, so replayed legs match the recorded frame.
	float RefereeSpeed = 0.f;
	FVector2D RefereeMoveLocal = FVector2D::ZeroVector;
	float RefereeGaitPhase = 0.f;
	float RefereeIdlePhase = 0.f;
	FVector RefereeLookLocal = FVector::ZeroVector;
	float RefereeLookWeight = 0.f;
	TArray<FReplayOfficialUmpirePose> Umpires;

	/** Blends two snapshots: transforms and speeds lerp, gait and idle phases take the short way around the cycle. */
	static FReplayOfficialsSnapshot Blend(const FReplayOfficialsSnapshot& A, const FReplayOfficialsSnapshot& B, float Alpha);
};

// Spawns and animates Ashfield Park's zero-collision sideline cast from Content/Ashfield/Data/sideline_cast.json:
// four white-coat umpires with articulated white/green score flags, a match referee tracking midfield play outside
// active player collision, home/away dugout managers, bibbed substitutes, fourth officials, and ball-tracking cameras.
UCLASS()
class AHurlingSidelineCast final : public AActor
{
	GENERATED_BODY()

public:
	static constexpr float FlagSignalDuration = 4.5f;

	AHurlingSidelineCast();

	// Animates the two umpires at ScoringEnd (+1 for +X goal, -1 for -X goal) raising and waving their white (point)
	// or green (goal) flag for FlagSignalDuration seconds.
	void SignalScore(bool bGoal, double ScoringEnd);

	// Cancels any active flag signal and returns all umpire flags to rest.
	void ResetSignals();

	// Optionally binds the sliotar for referee and broadcast camera tracking (auto-discovered if unset).
	void SetTrackedBall(AHurlingSliotar* InBall);

	// Updates home/away dugout manager jacket colours to match the active club selection.
	void SetClubColors(const FColor& InHomePrimary, const FColor& InHomeAccent,
		const FColor& InAwayPrimary, const FColor& InAwayAccent);

	bool IsSignalingScore() const { return ActiveSignalRemaining > 0.f; }
	float GetActiveSignalRemaining() const { return ActiveSignalRemaining; }
	FVector GetRefereeLocation() const;
	int32 GetUmpireCount() const { return Umpires.Num(); }

	// The referee's visible body: a skeletal mesh on the hurler locomotion proxy, or the static fallback.
	USceneComponent* GetRefereeBody() const;
	FVector GetRefereeVelocity() const { return RefereeVelocity; }
	// The pose input last sent to the referee's animation; false without an animated body.
	bool GetRefereeAnimInput(FHurlerPoseInput& OutInput) const;

	// Returns world chest/head locations of all 4 umpires, the match referee, and broadcast camera operators.
	void GetCharacterLocations(TArray<FVector>& OutLocations) const;

	// Phase 1.5 replay support: captures, interpolates, and restores official transforms cleanly across replays.
	void CaptureOfficialsSnapshot(FReplayOfficialsSnapshot& OutSnapshot) const;
	void ApplyInterpolatedOfficialsSnapshot(const FReplayOfficialsSnapshot& A, const FReplayOfficialsSnapshot& B, float Alpha);
	void SetReplayControlEnabled(bool bReplayActive);

private:
	struct FUmpireRig
	{
		TObjectPtr<USceneComponent> Root = nullptr;
		TObjectPtr<USceneComponent> WhiteFlagPivot = nullptr;
		TObjectPtr<USceneComponent> GreenFlagPivot = nullptr;
		TObjectPtr<UMaterialInstanceDynamic> WhiteClothMat = nullptr;
		TObjectPtr<UMaterialInstanceDynamic> GreenClothMat = nullptr;
		double ScoringEnd = 1.0;
		double PostSide = 1.0;
		double BaseYaw = 0.0;
		float PhaseOffset = 0.f;
	};

	struct FCameraRig
	{
		TObjectPtr<USceneComponent> OperatorComponent = nullptr;
		TObjectPtr<USceneComponent> HeadPivot = nullptr;
		FVector GimbalLocation = FVector::ZeroVector;
		double BaseYaw = 90.0;
		double CurrentYaw = 90.0;
	};

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	void BuildCastFromData();
	UStaticMesh* LoadCastMesh(const FString& PrimaryFolder, const FString& FallbackFolder,
		const FString& MeshName, const FString& FallbackName) const;
	UMaterialInstanceDynamic* CreateRoleMaterial(const FString& MaterialFolder, const FString& MaterialName,
		const FColor& FallbackColor, float PhaseOffset, UObject* OuterOwner);
	UStaticMeshComponent* AddZeroCollisionMesh(USceneComponent* Parent, const FName& ComponentName,
		UStaticMesh* MeshAsset, UMaterialInterface* MaterialAsset, const FTransform& RelativeTransform);
	UMaterialInstanceDynamic* BuildFlagAssembly(USceneComponent* FlagPivot, const FString& Prefix, bool bGreenFlag,
		float PhaseOffset);

	void UpdateUmpireFlags(float DeltaSeconds);
	void BuildRefereeBody(const FString& MeshFolder, const FString& FallbackMeshFolder, const FString& MaterialFolder,
		const FString& MeshName, const FString& FallbackName, const FString& MaterialName);
	void DressReferee(USkeletalMeshComponent& Body);
	void UpdateReferee(float DeltaSeconds, const FVector* BallLocation);
	void PushRefereeAnimation();
	void UpdateBroadcastCameras(float DeltaSeconds, const FVector* BallLocation);
	const AHurlingSliotar* ResolveTrackedBall();

	UPROPERTY()
	TObjectPtr<UStaticMesh> FallbackCube;

	UPROPERTY()
	TObjectPtr<UStaticMesh> FallbackCylinder;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> FallbackTintMaterial;

	UPROPERTY()
	TObjectPtr<UStaticMesh> FlagPoleMesh;

	UPROPERTY()
	TObjectPtr<UStaticMesh> FlagClothMesh;

	UPROPERTY()
	TObjectPtr<UStaticMesh> TripodMesh;

	UPROPERTY()
	TObjectPtr<UStaticMesh> BroadcastCameraMesh;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> WhiteFlagBaseMaterial;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> GreenFlagBaseMaterial;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> PropBaseMaterial;

	UPROPERTY()
	TObjectPtr<USceneComponent> RefereePivot;

	// The referee's body animates on the hurler locomotion proxy; the static crowd mesh is only a missing-asset fallback.
	UPROPERTY()
	TObjectPtr<USkeletalMeshComponent> RefereeBodyMesh;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> RefereeFallbackMesh;

	UPROPERTY()
	TArray<TObjectPtr<UMaterialInstanceDynamic>> HomeManagerMaterials;

	UPROPERTY()
	TArray<TObjectPtr<UMaterialInstanceDynamic>> AwayManagerMaterials;

	UPROPERTY()
	TArray<TObjectPtr<UMaterialInstanceDynamic>> DynamicMaterials;

	TArray<FUmpireRig> Umpires;
	TArray<FCameraRig> BroadcastCameras;
	TWeakObjectPtr<AHurlingSliotar> TrackedBall;

	FVector RefereePosition = FVector(0.0, -1450.0, 0.0);
	FVector RefereeVelocity = FVector::ZeroVector;
	double RefereeYaw = 90.0;
	float RefereeSpeed = 0.f;
	FVector2D RefereeMoveLocal = FVector2D::ZeroVector;
	float RefereeGaitPhase = 0.f;
	float RefereeIdlePhase = 0.f;
	FVector RefereeLookLocal = FVector::ZeroVector;
	float RefereeLookWeight = 0.f;
	float RefereeMaxSpeed = 470.f;
	double RefereeLaneOffsetY = -1050.0;
	double RefereeLeadXScale = 0.85;
	double RefereePlayerClearance = 340.0;
	FVector2D RefereeBoundsX = FVector2D(-6200.0, 6200.0);
	FVector2D RefereeBoundsY = FVector2D(-3750.0, 3650.0);

	float ActiveSignalRemaining = 0.f;
	float ActiveSignalElapsed = 0.f;
	double ActiveSignalEnd = 0.0;
	bool bActiveSignalGoal = false;
	float BallSearchCooldown = 0.f;
	int32 SpawnedPartCounter = 0;

	bool bReplayControlActive = false;
	bool bSavedActorTickBeforeReplay = true;
	FReplayOfficialsSnapshot SavedLiveOfficials;
};
