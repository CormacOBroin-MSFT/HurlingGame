#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimNodeBase.h"
#include "HurlerAnim.h"
#include "HurlingBallWarper.h"

#if WITH_EDITORONLY_DATA
#include "AnimGraphNode_Base.h"
#endif

#include "HurlAnimNodes.generated.h"

/**
 * Worker-thread AnimGraph node wrapping HurlingBallWarper::ApplyBallReachWarp verbatim (Section 3.1.3).
 * Also scopes UHurlAnimMetricsSubsystem::FScopedAnimEvalTimer over upstream graph evaluation so
 * ABP_Hurler_MM's real worker-thread evaluation cost is accurately tracked.
 */
USTRUCT(BlueprintInternalUseOnly)
struct FAnimNode_HurlBallReach : public FAnimNode_Base
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Links)
	FPoseLink Source;

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;

private:
	FHurlingReachWarp CachedReachWarp;
};

/**
 * Worker-thread post-process node for ABP_Hurler_MM (Section 3.1.3 + Phase 3 foot-skate & pop stabilizer):
 *   A. Retargeted UE5 action & directional skill overlays (+ clean UE5 keeper path until Phase 6)
 *   B. Procedural spine_01..05 lean & neck_01/02/head look
 *   C. Analytical 2-bone foot-lock & contact grounding (98.5% max leg extension, 0.09s smooth release)
 *      + continuous inter-frame pose-pop damper (<= 5.5 cm/frame excess over root displacement)
 *   D. Interim additive right-arm off-ball hurley silhouette (never overwrites spine or left arm)
 */
USTRUCT(BlueprintInternalUseOnly)
struct FAnimNode_HurlPostProcess : public FAnimNode_Base
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Links)
	FPoseLink Source;

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;
	virtual bool NeedsDynamicReset() const override { return true; }
	virtual void ResetDynamics(ETeleportType InTeleportType) override;

private:
	struct FFootLockChannel
	{
		bool bLocked = false;
		FVector2D LockedWorldXY = FVector2D::ZeroVector;
		double LockedAnkleWorldZ = 0.0;
		float LockAlpha = 0.f;
		FVector PrevAnimFootWorld = FVector::ZeroVector;
		bool bHasPrevAnimFoot = false;
		FVector PrevRetargetOffsetCS = FVector::ZeroVector;
		bool bHasPrevRetargetOffset = false;

		void Reset()
		{
			bLocked = false;
			LockedWorldXY = FVector2D::ZeroVector;
			LockedAnkleWorldZ = 0.0;
			LockAlpha = 0.f;
			PrevAnimFootWorld = FVector::ZeroVector;
			bHasPrevAnimFoot = false;
			PrevRetargetOffsetCS = FVector::ZeroVector;
			bHasPrevRetargetOffset = false;
		}
	};

	void RefreshBoneCache(const FBoneContainer& Bones);
	void ResetStabilizerState();

	FHurlerAnimEvalSnapshot CachedSnapshot;

	uint16 CachedSerial = 0;
	int32 CachedBoneCount = -1;
	TArray<uint8> UpperBodyMask;

	FCompactPoseBoneIndex Pelvis = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex Spine[5] = {
		FCompactPoseBoneIndex(INDEX_NONE), FCompactPoseBoneIndex(INDEX_NONE),
		FCompactPoseBoneIndex(INDEX_NONE), FCompactPoseBoneIndex(INDEX_NONE),
		FCompactPoseBoneIndex(INDEX_NONE)
	};
	FCompactPoseBoneIndex Neck[2] = {FCompactPoseBoneIndex(INDEX_NONE), FCompactPoseBoneIndex(INDEX_NONE)};
	FCompactPoseBoneIndex Head = FCompactPoseBoneIndex(INDEX_NONE);

	FCompactPoseBoneIndex ThighL = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex CalfL = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex FootL = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex BallL = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex IKFootL = FCompactPoseBoneIndex(INDEX_NONE);

	FCompactPoseBoneIndex ThighR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex CalfR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex FootR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex BallR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex IKFootR = FCompactPoseBoneIndex(INDEX_NONE);

	FCompactPoseBoneIndex UpperArmL = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex LowerArmL = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex HandL = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex UpperArmR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex LowerArmR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex HandR = FCompactPoseBoneIndex(INDEX_NONE);

	FQuat HeadRefRotCS = FQuat::Identity;
	double RefAnkleOffsetLCm = 8.0;
	double RefAnkleOffsetRCm = 8.0;

	FFootLockChannel LeftFootLock;
	FFootLockChannel RightFootLock;

	bool bHasPrevFrame = false;
	FTransform PrevCompToWorld = FTransform::Identity;
	FQuat PrevPelvisWorldRot = FQuat::Identity;
	bool bHasPrevPelvisRot = false;
	FQuat PrevSpineWorldRot = FQuat::Identity;
	bool bHasPrevSpineRot = false;
	// Tracked world positions for inter-frame pop damping: 0=pelvis, 1=foot_l, 2=foot_r, 3=hand_l, 4=hand_r.
	FVector PrevTrackedWorld[5] = {};
	bool bHasPrevTracked[5] = {};

	// Phase 5 smooth 0.2 s inertialized blend weights across the 6 EHurleyCarry states.
	float CarryStateWeights[6] = {1.f, 0.f, 0.f, 0.f, 0.f, 0.f};
};

/**
 * Post-retarget analytical 2-bone foot-pinning and ground-clearance node running directly on
 * MetaHumanBody (m_med_nrw_body) inside ABP_MetaHuman_Retarget_Ref. Eliminates 1-frame retarget
 * offset drift and leg-length mismatch so planted MetaHuman cleats stay pinned at < 3 cm/s with 0 pops.
 */
USTRUCT(BlueprintInternalUseOnly)
struct FAnimNode_HurlMetaHumanFootPin : public FAnimNode_Base
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Links)
	FPoseLink Source;

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;
	virtual bool NeedsDynamicReset() const override { return true; }
	virtual void ResetDynamics(ETeleportType InTeleportType) override;

private:
	struct FPinChannel
	{
		bool bLocked = false;
		FVector2D LockedWorldXY = FVector2D::ZeroVector;
		double LockedAnkleWorldZ = 0.0;
		float LockAlpha = 0.f;
		FVector PrevFootWorld = FVector::ZeroVector;
		bool bHasPrevFoot = false;
		FVector PrevAnimFootWorld = FVector::ZeroVector;
		bool bHasPrevAnimFoot = false;

		void Reset()
		{
			bLocked = false;
			LockedWorldXY = FVector2D::ZeroVector;
			LockedAnkleWorldZ = 0.0;
			LockAlpha = 0.f;
			PrevFootWorld = FVector::ZeroVector;
			bHasPrevFoot = false;
			PrevAnimFootWorld = FVector::ZeroVector;
			bHasPrevAnimFoot = false;
		}
	};

	void RefreshBoneCache(const FBoneContainer& Bones);
	void ResetPinState();

	uint16 CachedSerial = 0;
	int32 CachedBoneCount = -1;

	FCompactPoseBoneIndex Pelvis = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex ThighL = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex CalfL = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex FootL = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex BallL = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex ThighR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex CalfR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex FootR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex BallR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex UpperArmL = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex LowerArmL = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex HandL = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex UpperArmR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex LowerArmR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex HandR = FCompactPoseBoneIndex(INDEX_NONE);

	FVector PrevPelvisWorld = FVector::ZeroVector;
	FVector PrevHandLWorld = FVector::ZeroVector;
	FVector PrevHandRWorld = FVector::ZeroVector;
	bool bHasPrevPelvis = false;
	bool bHasPrevHandL = false;
	bool bHasPrevHandR = false;

	double RefAnkleOffsetLCm = 8.0;
	double RefAnkleOffsetRCm = 8.0;

	FPinChannel PinL;
	FPinChannel PinR;

	float CachedDt = 0.f;
	float CachedSpeed = 0.f;
	float CachedActionLower = 0.f;
	bool bCachedInStrikePlantWindow = false;
	bool bWasStrikePlant = false;
	float CachedStrikeGuideAlpha = 0.f;
	float CachedLeftHandGripIKAlpha = 0.f;
	float SmoothedLeftHandGripIKAlpha = 0.f;
	FVector CachedStrikeGuideTargetWS = FVector::ZeroVector;
	FVector CachedHurleyBasWS = FVector::ZeroVector;
	bool bHasStrikeGuideTarget = false;
	bool bHasHurleyBasWS = false;
	double CachedGroundZ = 0.0;
	bool bCachedEnabled = true;
	bool bHasPrevComp = false;
	FTransform PrevCompToWorld = FTransform::Identity;
};

#if WITH_EDITORONLY_DATA

UCLASS(MinimalAPI)
class UAnimGraphNode_HurlBallReach : public UAnimGraphNode_Base
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = Settings)
	FAnimNode_HurlBallReach Node;

	virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
	virtual FLinearColor GetNodeTitleColor() const override;
	virtual FText GetTooltipText() const override;
	virtual FString GetNodeCategory() const override;
};

UCLASS(MinimalAPI)
class UAnimGraphNode_HurlPostProcess : public UAnimGraphNode_Base
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = Settings)
	FAnimNode_HurlPostProcess Node;

	virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
	virtual FLinearColor GetNodeTitleColor() const override;
	virtual FText GetTooltipText() const override;
	virtual FString GetNodeCategory() const override;
};

UCLASS(MinimalAPI)
class UAnimGraphNode_HurlMetaHumanFootPin : public UAnimGraphNode_Base
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = Settings)
	FAnimNode_HurlMetaHumanFootPin Node;

	virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
	virtual FLinearColor GetNodeTitleColor() const override;
	virtual FText GetTooltipText() const override;
	virtual FString GetNodeCategory() const override;
};

#endif // WITH_EDITORONLY_DATA
