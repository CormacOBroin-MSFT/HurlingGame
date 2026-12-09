#pragma once

#include "CoreMinimal.h"
#include "BonePose.h"

class FJsonObject;
class UAnimSequence;

// Single sampled pose + future trajectory frame in the motion-matching database.
// Coordinates match the Ashfield JSON contract: VelLocal / TrajXY are [RightCmS, FwdCmS] in character local space,
// YawRateDegS / TrajYawDeg are positive turning right, and Foot* vectors are in skeletal-mesh space (cm, cm/s).
struct FHurlingMotionFrame
{
	float Time = 0.f;
	float Speed = 0.f;
	FVector2D VelLocal = FVector2D::ZeroVector;
	float YawRateDegS = 0.f;
	FVector2D TrajXY[3] = {FVector2D::ZeroVector, FVector2D::ZeroVector, FVector2D::ZeroVector};
	float TrajYawDeg[3] = {0.f, 0.f, 0.f};
	FVector FootL = FVector::ZeroVector;
	FVector FootR = FVector::ZeroVector;
	FVector FootLVel = FVector::ZeroVector;
	FVector FootRVel = FVector::ZeroVector;
	bool bContactL = false;
	bool bContactR = false;
};

struct FHurlingMotionClip
{
	FName Id = NAME_None;
	FString AssetPath;
	FName Tag = NAME_None;
	bool bLoop = true;
	float Duration = 0.f;
	float AvgSpeedCmS = 0.f;
	float TurnDeg = 0.f;
	TArray<FHurlingMotionFrame> Frames;

	// Resolves and caches the UAnimSequence on the game thread; safe to query cached pointer from worker threads.
	UAnimSequence* GetSequence() const;
	void SampleFrameInterpolated(float SampleTime, FHurlingMotionFrame& OutFrame) const;

private:
	mutable TWeakObjectPtr<UAnimSequence> CachedSequence;
	mutable bool bPackageMissing = false;
};

// Tuning weights for motion-matching feature distance scoring.
struct FHurlingMotionMatchWeights
{
	float TrajPosWeights[3] = {1.35f, 1.15f, 0.85f};
	float TrajYawWeights[3] = {1.00f, 0.90f, 0.70f};
	float VelLocalWeight = 1.40f;
	float SpeedWeight = 0.60f;
	float YawRateWeight = 0.80f;
	float FootPosWeight = 1.10f;
	float FootVelWeight = 0.70f;
	float TagMismatchPenalty = 12.0f;
	float ContinuingPoseBias = 0.82f;
	float NonLoopEndMarginSec = 0.10f;
	float NonLoopEndPenalty = 8.0f;
};

// Shared motion-matching clip database loaded once from Content/Ashfield/Data/motion_matching_db.json.
// Gracefully remains empty if the JSON has not been generated yet.
class FHurlingMotionDatabase
{
public:
	static const FHurlingMotionDatabase& Get();

	bool LoadFromDefaultFile();
	bool LoadFromJsonString(const FString& JsonText);
	bool LoadFromJsonObject(const TSharedRef<FJsonObject>& Root);
	void LoadFromClips(TArray<FHurlingMotionClip> InClips, float InFps = 30.f, int32 InSampleStrideFrames = 1,
		const float* InHorizonsSec = nullptr);
	void Reset();

	// Eagerly resolves all clip assets on the game thread so worker-thread pose evaluation never touches disk.
	void PreloadSequences() const;
	void CollectSequences(TArray<TObjectPtr<UAnimSequence>>& OutSequences) const;

	bool IsValid() const { return !Clips.IsEmpty() && TotalFrameCount > 0; }
	bool HasTag(FName InTag) const;
	float GetFps() const { return Fps; }
	int32 GetSampleStrideFrames() const { return SampleStrideFrames; }
	const float* GetTrajectoryHorizons() const { return TrajectoryHorizonsSec; }
	const TArray<FHurlingMotionClip>& GetClips() const { return Clips; }
	const FHurlingMotionClip* GetClip(int32 ClipIndex) const { return Clips.IsValidIndex(ClipIndex) ? &Clips[ClipIndex] : nullptr; }

private:
	void RebuildIndex();

	float Fps = 30.f;
	int32 SampleStrideFrames = 1;
	float TrajectoryHorizonsSec[3] = {0.15f, 0.35f, 0.60f};
	TArray<FHurlingMotionClip> Clips;
	TSet<FName> PresentTags;
	int32 TotalFrameCount = 0;
};

// Per-frame runtime query fed to FHurlingMotionMatcherState::Advance().
struct FHurlingMotionQuery
{
	FVector2D DesiredVelLocal = FVector2D::ZeroVector; // [RightCmS, FwdCmS]
	float CurrentSpeed = 0.f;
	float DesiredYawRateDegS = 0.f;                    // + = turning right
	FVector2D TrajXY[3] = {FVector2D::ZeroVector, FVector2D::ZeroVector, FVector2D::ZeroVector};
	float TrajYawDeg[3] = {0.f, 0.f, 0.f};
	FName DesiredTag = NAME_None;                      // Idle, Locomotion, Start, Stop, Cut, Feint, Guard
	bool bForceSearch = false;

	// Closed-form exponential-response trajectory predictor at t = 0.15, 0.35, 0.60 s in character local frame.
	static void BuildPredictedTrajectory(
		const FVector2D& CurrentVelLocal,
		const FVector2D& InDesiredVelLocal,
		float CurrentYawRateDegS,
		float InDesiredYawRateDegS,
		float VelResponseHz,
		float YawResponseHz,
		const float HorizonsSec[3],
		FVector2D OutTrajXY[3],
		float OutTrajYawDeg[3]);

	void BuildPredictedTrajectory(
		const FVector2D& CurrentVelLocal,
		const FVector2D& InDesiredVelLocal,
		float CurrentYawRateDegS,
		float InDesiredYawRateDegS,
		float VelResponseHz = 7.5f,
		float YawResponseHz = 9.0f);
};

// Snapshot returned to animation evaluation for sampling and cubic inertialized cross-fading.
struct FHurlingMotionPlayback
{
	int32 ActiveClipIndex = INDEX_NONE;
	UAnimSequence* ActiveSequence = nullptr;
	float ActiveTime = 0.f;
	bool bActiveLoop = true;

	int32 PrevClipIndex = INDEX_NONE;
	UAnimSequence* PrevSequence = nullptr;
	float PrevTime = 0.f;
	bool bPrevLoop = true;

	float BlendAlpha = 1.f; // Smooth cubic 0 -> 1 over BlendDuration (1 = 100% active)
	bool bContactL = false;
	bool bContactR = false;
	float BestCost = 0.f;

	bool IsValid() const { return ActiveClipIndex != INDEX_NONE; }
	bool IsBlending() const { return PrevClipIndex != INDEX_NONE && BlendAlpha < 1.f - UE_KINDA_SMALL_NUMBER; }
};

// Stateful motion matcher with search cooldown, continuing-pose bias, cubic cross-fade, and foot contact tracking.
struct FHurlingMotionMatcherState
{
	int32 ActiveClipIndex = INDEX_NONE;
	float ActiveTime = 0.f;
	int32 PrevClipIndex = INDEX_NONE;
	float PrevTime = 0.f;

	float BlendDuration = 0.18f;
	float BlendElapsed = 0.18f;
	float BlendAlpha = 1.f;

	float SearchCooldown = 0.08f;
	float TimeSinceSearch = 1.0f;

	bool bContactL = false;
	bool bContactR = false;
	float LastMatchCost = 0.f;

	FName LastQueryTag = NAME_None;
	FVector2D LastDesiredVelLocal = FVector2D::ZeroVector;
	float LastDesiredYawRateDegS = 0.f;
	FHurlingMotionFrame CurrentFrame;
	bool bHasCurrentFrame = false;

	void Reset();

	// Advances playback, searches when cooldown expires or sharp change occurs, and returns true when a clip is active.
	bool Advance(float DeltaSeconds, const FHurlingMotionQuery& Query,
		const FHurlingMotionDatabase* Database = nullptr,
		const FHurlingMotionMatchWeights& Weights = FHurlingMotionMatchWeights());

	FHurlingMotionPlayback GetPlayback(const FHurlingMotionDatabase* Database = nullptr) const;
};

// Persistent per-foot world-space lock channels for analytic two-bone foot-lock IK.
struct FHurlerFootLockChannel
{
	bool bLocked = false;
	FVector LockedWorldPos = FVector::ZeroVector;
	float AnkleHeightAboveSole = 9.f;
	float LockAlpha = 0.f;
};

struct FHurlerFootLockState
{
	FHurlerFootLockChannel Left;
	FHurlerFootLockChannel Right;
	float ReleaseBlendDuration = 0.08f;
	float MaxReachClampCm = 22.f;

	void Reset()
	{
		Left = FHurlerFootLockChannel();
		Right = FHurlerFootLockChannel();
	}
};

// Compatibility alias for callers referencing the double-F spelling.
using FFHurlerFootLockState = FHurlerFootLockState;

namespace HurlingMotionWarp
{
	// Smoothly blends previous and active poses with the matcher's cubic inertialized alpha.
	void BlendMatchedPoses(FCompactPose& OutPose, const FCompactPose& PrevPose, const FCompactPose& ActivePose, float BlendAlpha);

	// Softly rotates pelvis/legs toward travel direction (+-38 deg clamp), counter-rotates spine_01..03 so the
	// torso stays aimed forward, and applies subtle stride reach modulation (0.78..1.25) via analytic two-bone IK.
	void ApplyOrientationAndStrideWarping(FCompactPose& Pose, const FBoneContainer& Bones, float VelocityAngleRad, float StrideScale);

	// Analytic two-bone leg IK (thigh -> calf -> foot) locking stance feet to world GroundZ while contact == 1,
	// with smooth 0.08 s release blend and 22 cm max reach clamp so legs never hyperextend or float.
	void ApplyTwoBoneFootLockIK(FCompactPose& Pose, const FBoneContainer& Bones, const FTransform& ComponentToWorld,
		FHurlerFootLockState& State, bool bContactL, bool bContactR, float GroundZ, float DeltaSeconds);

	// Shared component-space analytic two-bone IK helper used by foot locking, stride warping, and arm reach warping.
	bool SolveTwoBoneIKComponentSpace(FCSPose<FCompactPose>& InOutCSPose,
		FCompactPoseBoneIndex RootBone, FCompactPoseBoneIndex MidBone, FCompactPoseBoneIndex EndBone,
		const FVector& TargetPosCS, const FVector& PoleHintDirCS, float Alpha, bool bPreserveEndRotation);
}
