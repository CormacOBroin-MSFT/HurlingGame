#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "HurlArchetypeAnimProfile.h"
#include "SkeletalMeshComponentBudgeted.h"
#include "Subsystems/WorldSubsystem.h"
#include "HurlMetaHumanRigComponent.generated.h"

class IAnimationBudgetAllocator;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class USkeletalMeshComponent;
class UStaticMeshComponent;
enum class EHurlerClip : uint8;

/**
 * Runtime MetaHuman UE5 rig component for AHurlingPlayer (Plan Sections 2.2-2.4).
 * Activated only when hurl.Char.UseLegacyMesh == 0; stays dormant when legacy 59-bone mesh is active.
 *
 * Hierarchy when active:
 *   AHurlingPlayer::GetMesh() (hidden SKM_UEFN_Mannequin running ABP_Hurler_MM / ABP_GASP_CMC_Ref)
 *     -> MetaHumanBody (USkeletalMeshComponentBudgeted, m_med_nrw_body running ABP_MetaHuman_Retarget_Ref, archetype-scaled)
 *         -> MetaHumanFace (Kellan_FaceMesh, leader-posed, per-player skin/eye/age/stubble MID variation)
 *         -> KitMesh (SK_HurlerGAAKit + M_HurlerGAAKit, or graceful fallback clothing tinted via M_HurlerTint)
 *         -> HelmetMesh (SM_HurlingHelmet_MH or SM_Helmet + SM_Grille on HelmetMount/head, zero grooms)
 *         -> HurleyMesh (SM_AshfieldHurley scaled to 81-91 cm on HurleyGrip_R/hand_r)
 */
UCLASS(ClassGroup = (Hurling), meta = (BlueprintSpawnableComponent))
class UHurlMetaHumanRigComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UHurlMetaHumanRigComponent();

	/** Activates the MetaHuman rig on the owning AHurlingPlayer (called when hurl.Char.UseLegacyMesh == 0). */
	bool ActivateMetaHumanRig(
		bool bInHomeTeam,
		bool bInKeeper,
		int32 InShirtNumber,
		int32 InMatchClub,
		int32 InArchetypeIndex,
		FColor InHelmetColor);

	/** Refreshes team colours, shirt number, face identity, archetype scale, helmet colour, and hurley length. */
	void RefreshAppearance(
		bool bInHomeTeam,
		bool bInKeeper,
		int32 InShirtNumber,
		int32 InMatchClub,
		int32 InArchetypeIndex,
		FColor InHelmetColor);

	/** Updates live mud, grass stain, and sweat material parameters across kit and face MIDs. */
	void SetMudAndWear(float Mud, float Grass, float Sweat);

	/** Socket world-space transform queries (Plan Section 2.4). */
	bool GetBallCarrySocketTransform(FTransform& OutTransform) const;
	bool GetHurleyGripRSocketTransform(FTransform& OutTransform) const;
	bool GetHurleyBasSocketTransform(FTransform& OutTransform) const;
	bool GetHurleyGripLSocketTransform(FTransform& OutTransform) const;

	/**
	 * The strike's contact point for Clip in MetaHumanBody component space (scaled by the component transform): the bas of
	 * this player's hurley, or the carry hand for a hand pass (per hand-pass skill overlay when one is playing). Measured
	 * from the retargeted pose at release at 60 Hz, so the release never reads evaluated bones. False for clips without a
	 * contact. A hurley strike under a Strike skill overlay uses that overlay's row (standing or running), measured with the
	 * overlay at its own contact, which AHurlingPlayer keeps on the release frame.
	 */
	bool GetStrikeContactLocal(EHurlerClip Clip, FName OverlaySkill, FVector& OutLocal) const;

	/** Applies LOD, post-process AnimBP disablement, tick interval, and Animation Budget significance. */
	void ApplyBudgetState(
		int32 TargetLOD,
		bool bDisablePostProcess,
		float TickIntervalSec,
		bool bFullAnimRate,
		float Significance,
		IAnimationBudgetAllocator* BudgetAllocator);

	/** Resets animation instances on the MetaHuman rig for deterministic match restarts. */
	void ResetAnimState();

	USkeletalMeshComponentBudgeted* GetMetaHumanBody() const { return MetaHumanBody; }
	USkeletalMeshComponent* GetMetaHumanFace() const { return MetaHumanFace; }
	USkeletalMeshComponent* GetKitMesh() const { return KitMesh; }
	UStaticMeshComponent* GetHelmetMesh() const { return HelmetMesh; }
	UStaticMeshComponent* GetHurleyMesh() const { return HurleyMesh; }

	bool IsUsingAuthoredGAAKit() const { return bUsingAuthoredGAAKit; }
	bool IsUsingAuthoredHelmet() const { return bUsingAuthoredHelmet; }
	int32 GetActiveForcedLOD() const { return ActiveForcedLOD; }
	float GetActiveTickInterval() const { return ActiveTickInterval; }
	bool IsFullAnimRate() const { return bActiveFullRate; }
	const FHurlMetaHumanPlayerProfile& GetPlayerProfile() const { return PlayerProfile; }
	const FHurlArchetypeAnimData& GetArchetypeData() const { return ArchetypeData; }

protected:
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	void SetupDriverMesh();
	void SpawnRigComponents();
	void ApplyArchetypeAndGearTransforms();
	void ApplyFaceVariation();
	void ApplyKitMaterials();
	void ApplyHelmetMaterials();
	void ApplyHurleyMaterials();
	void UnregisterFromBudgetSubsystem();

	UPROPERTY(VisibleAnywhere, Transient, Category = "MetaHuman")
	TObjectPtr<USkeletalMeshComponentBudgeted> MetaHumanBody = nullptr;

	UPROPERTY(VisibleAnywhere, Transient, Category = "MetaHuman")
	TObjectPtr<USkeletalMeshComponent> MetaHumanFace = nullptr;

	UPROPERTY(VisibleAnywhere, Transient, Category = "MetaHuman")
	TObjectPtr<USkeletalMeshComponent> KitMesh = nullptr;

	UPROPERTY(VisibleAnywhere, Transient, Category = "MetaHuman")
	TObjectPtr<USkeletalMeshComponent> BodySkinMesh = nullptr;

	UPROPERTY(VisibleAnywhere, Transient, Category = "MetaHuman")
	TObjectPtr<USkeletalMeshComponent> FallbackBottomMesh = nullptr;

	UPROPERTY(VisibleAnywhere, Transient, Category = "MetaHuman")
	TObjectPtr<USkeletalMeshComponent> FallbackShoesMesh = nullptr;

	UPROPERTY(VisibleAnywhere, Transient, Category = "MetaHuman")
	TObjectPtr<UStaticMeshComponent> HelmetMesh = nullptr;

	UPROPERTY(VisibleAnywhere, Transient, Category = "MetaHuman")
	TObjectPtr<UStaticMeshComponent> GrilleMesh = nullptr;

	UPROPERTY(VisibleAnywhere, Transient, Category = "MetaHuman")
	TObjectPtr<UStaticMeshComponent> HurleyMesh = nullptr;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> KitMIDs;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> FaceSkinMIDs;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> FaceEyeMIDs;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> HelmetMIDs;

	FHurlArchetypeAnimData ArchetypeData;
	FHurlMetaHumanPlayerProfile PlayerProfile;

	bool bComponentsSpawned = false;
	bool bUsingAuthoredGAAKit = false;
	bool bUsingAuthoredHelmet = false;
	bool bBudgetAllocatorRegistered = false;
	bool bHomeTeam = true;
	bool bKeeper = false;
	int32 ShirtNumber = 11;
	int32 MatchClub = INDEX_NONE;
	int32 ArchetypeIndex = 0;
	FColor HelmetColor = FColor(235, 236, 232);

	float MudAmount = 0.f;
	float GrassStainAmount = 0.f;
	float SweatAmount = 0.f;

	int32 ActiveForcedLOD = -1;
	float ActiveTickInterval = -1.f;
	bool bActiveFullRate = true;
};

/**
 * Phase 2.3 LOD & Animation Budget Manager for 30 live MetaHuman hurlers.
 * - Elevated broadcast cameras (CamLoc.Z > 450 cm): locks all MetaHumans to LOD 3 (zero zoom LOD pops),
 *   disables heavy face/body post-process AnimBPs, keeps controlled player + ball carrier at full tick rate (0s),
 *   and budgets distant off-ball players to 30 Hz + URO + UE AnimationBudgetAllocator.
 * - Close-up / replay cameras (CamLoc.Z <= 450 cm): permits LOD 0-1 ONLY for the <= hurl.Char.CloseupLODCount
 *   (default 4) nearest players within 10 m; all other players remain at LOD 3.
 */
UCLASS()
class UHurlPerformanceBudgetSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual bool IsTickable() const override;
	virtual TStatId GetStatId() const override;

	void RegisterRig(UHurlMetaHumanRigComponent* Rig);
	void UnregisterRig(UHurlMetaHumanRigComponent* Rig);

	/** Evaluates LOD & tick budgeting immediately using the active player camera. */
	void ForceEvaluateNow();

	/** Evaluates LOD & tick budgeting immediately for an explicit camera world location (useful for tests/replays). */
	void EvaluateForViewPoint(const FVector& CameraWorldLocation);

	int32 GetRegisteredRigCount() const;
	bool IsAnimationBudgetAllocatorEnabled() const { return bAllocatorConfigured; }

private:
	void EnsureAllocatorConfigured();

	TArray<TWeakObjectPtr<UHurlMetaHumanRigComponent>> RegisteredRigs;
	float UpdateAccumulator = 0.f;
	bool bPendingImmediateEval = false;
	bool bAllocatorConfigured = false;
};
