#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimExecutionContext.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimNodeReference.h"
#include "Animation/TrajectoryTypes.h"
#include "HAL/CriticalSection.h"
#include "HurlingBallWarper.h"
#include "HurlingMotionMatcher.h"
#include "PoseSearch/PoseSearchTrajectoryLibrary.h"
#include "HurlerAnim.generated.h"

class UAnimSequence;
class UAnimationAsset;
class UHurlAnimMetricsSubsystem;
class UPoseSearchDatabase;
struct FHurlerAnimProxy;

UENUM(BlueprintType)
enum class EHurlMovementState : uint8
{
	Idle,
	Moving,
	Pivoting,
	Stopping
};

UENUM(BlueprintType)
enum class EHurlAnimContext : uint8
{
	OffBall,
	OnBall,
	Defending,
	Sprinting
};

// Every clip the game can play. The asset for X(Id, "Name") is /Game/Ashfield/Hurler/Animation/A_Name, produced by
// Tools/BuildHurlerMotion.py and Tools/ImportHurlerMotion.py. A missing clip is simply skipped at run time.
#define ASHFIELD_HURLER_CLIPS(X) \
	X(IdleFree, "Idle_Free") X(IdleCarry, "Idle_Carry") \
	X(WalkFree, "Walk_Free") X(WalkCarry, "Walk_Carry") \
	X(JogFree, "Jog_Free") X(JogCarry, "Jog_Carry") \
	X(RunFree, "Run_Free") X(RunCarry, "Run_Carry") \
	X(SprintFree, "Sprint_Free") X(SprintCarry, "Sprint_Carry") \
	X(GuardIdle, "Guard_Idle") X(GuardIdleCarry, "Guard_Idle_Carry") \
	X(GuardFwd, "Guard_Fwd") X(GuardBack, "Guard_Back") X(GuardLeft, "Guard_Left") X(GuardRight, "Guard_Right") \
	X(StrikePointStand, "Strike_Point_Stand") X(StrikePointRun, "Strike_Point_Run") \
	X(StrikeGoalStand, "Strike_Goal_Stand") X(StrikeGoalRun, "Strike_Goal_Run") \
	X(StrikePassStand, "Strike_Pass_Stand") X(StrikePassRun, "Strike_Pass_Run") \
	X(StrikeClearStand, "Strike_Clear_Stand") X(StrikeClearRun, "Strike_Clear_Run") \
	X(ScoopGroundStand, "Scoop_Ground_Stand") X(ScoopGroundRun, "Scoop_Ground_Run") \
	X(ReceiveCatch, "Receive_Catch") X(ReceiveHurley, "Receive_Hurley") X(SoloRun, "Solo_Run") \
	X(PokeTackle, "Poke_Tackle") X(BlockHook, "Block_Hook") X(ShoulderCharge, "Shoulder_Charge") X(Nudge, "Nudge") \
	X(HitReactFront, "Hit_React_Front") X(HitReactSide, "Hit_React_Side") X(StumbleRecover, "Stumble_Recover") \
	X(StopSkid, "Stop_Skid") X(TurnCutSprint, "Turn_Cut_Sprint") \
	X(KeeperSet, "Keeper_Set") X(KeeperSaveHighL, "Keeper_Save_High_L") X(KeeperSaveHighR, "Keeper_Save_High_R") \
	X(KeeperSaveLowL, "Keeper_Save_Low_L") X(KeeperSaveLowR, "Keeper_Save_Low_R") \
	X(KeeperBlockCentre, "Keeper_Block_Centre") X(KeeperGather, "Keeper_Gather") X(KeeperClear, "Keeper_Clear") \
	X(CelebratePoint, "Celebrate_Point") X(CelebrateGoal, "Celebrate_Goal") X(Dejected, "Dejected") \
	X(HandPass, "Hand_Pass") X(StrikeGroundStand, "Strike_Ground_Stand") \
	X(CatchHighField, "Catch_HighField") X(StrikeWeakSideRun, "Strike_WeakSide_Run") \
	X(StrikeAerialPull, "Strike_Aerial_Pull") X(HookBehind, "Hook_Behind") \
	X(RefereeWhistle, "Referee_Whistle") X(UmpireFlagSignal, "Umpire_Flag_Signal")

enum class EHurlerClip : uint8
{
#define ASHFIELD_CLIP_ID(Id, Name) Id,
	ASHFIELD_HURLER_CLIPS(ASHFIELD_CLIP_ID)
#undef ASHFIELD_CLIP_ID
	Count,
	None = 255
};

namespace HurlerAnim
{
	const TCHAR* ClipName(EHurlerClip Clip);
	// Ground speeds (cm/s) the locomotion loops advertise, matching Tools/BuildHurlerMotion.py.
	inline constexpr float WalkSpeed = 150.f;
	inline constexpr float JogSpeed = 320.f;
	inline constexpr float RunSpeed = 560.f;
	inline constexpr float SprintSpeed = 770.f;
	inline constexpr float GuardSpeed = 325.f;
}

// Phase 5 upper-body mesh-space additive hurley carry state (Plan Section 5.2).
UENUM(BlueprintType)
enum class EHurleyCarry : uint8
{
	OneHandRun   UMETA(DisplayName = "One-Hand Run"),
	SprintPump   UMETA(DisplayName = "Sprint Pump"),
	TwoHandReady UMETA(DisplayName = "Two-Hand Ready"),
	BallCarry    UMETA(DisplayName = "Ball Carry"),
	Solo         UMETA(DisplayName = "Solo"),
	DefendHook   UMETA(DisplayName = "Defend Hook")
};

// Everything the animation needs from gameplay. Written on the game thread, copied into the proxy before each update;
// all smoothing happens before it gets here so evaluation is a pure function of this struct.
struct FHurlerPoseInput
{
	float Speed = 0.f;                              // planar ground speed, cm/s
	FVector2D MoveLocal = FVector2D::ZeroVector;    // planar velocity in the actor frame: X right, Y forward
	float GaitPhase = 0.f;                          // shared run/walk cycle phase, left heel contact at 0, right at 0.5
	float GuardPhase = 0.f;                         // phase of the guard shuffle loops
	float IdlePhase = 0.f;
	float CarryAlpha = 0.f;                         // 1 while the sliotar is in the left hand
	float GuardAlpha = 0.f;                         // 1 while in the defensive stance
	bool bKeeper = false;
	/** fix-visual-qa-1 V6: the keeper defending his goal off the ball. Drives the keeper stance (the PSD_Hurling_Keeper crouch
	 *  set and the legacy keeper base) and turns off the carry layer, two-hand IK and foot lock; bKeeper alone is identity. */
	bool bKeeperGoalStance = false;
	/** ... and its blend (1 = fully in the stance), easing the carry layer, foot lock and foot placement in and out. */
	float KeeperStanceAlpha = 0.f;

	EHurlerClip Action = EHurlerClip::None;         // overlay clip, played at ActionTime seconds
	float ActionTime = 0.f;
	float ActionWeight = 0.f;
	float ActionLower = 0.f;                        // share of pelvis and legs taken from the action
	float StrikeForwardCorrection = 0.f;           // mesh-space offset when impact is sampled between movement ticks, cm

	FVector LookLocal = FVector::ZeroVector;        // head look target in mesh space (cm)
	float LookWeight = 0.f;
	float LeanForward = 0.f;                        // extra radians of forward lean
	float LeanRight = 0.f;                          // extra radians of lean toward the character's right
	bool bDisableOffBallCarry = false;              // no off-ball hurley carry on the right arm (the match referee)

	// FIFA-grade Motion Matching locomotion + warping + foot-lock IK inputs (GC-rooted by UHurlerAnimInstance).
	const UAnimSequence* MatchedActiveSeq = nullptr;
	float MatchedActiveTime = 0.f;
	bool bMatchedActiveLoop = true;
	const UAnimSequence* MatchedPrevSeq = nullptr;
	float MatchedPrevTime = 0.f;
	bool bMatchedPrevLoop = true;
	float MatchedBlendAlpha = 1.f;
	bool bMatchedContactL = false;
	bool bMatchedContactR = false;
	float WarpVelocityAngleRad = 0.f;
	float WarpStrideScale = 1.f;
	bool bEnableFootLock = false;
	float GroundZ = 0.f;
	float DeltaSeconds = 0.f;

	// Real-mocap directional skill overlay (31 A_Skill_* clips selected by FHurlingSkillLibrary).
	const UAnimSequence* SkillOverlaySeq = nullptr;
	float SkillOverlayTime = 0.f;
	float SkillOverlayWeight = 0.f;
	float SkillOverlayLower = 0.f;
	/** Overlay weight on the pelvis rotation (at least SkillOverlayLower): full while a hurley Strike overlay is pending. */
	float SkillOverlayPelvisRotWeight = 0.f;
	bool bSkillOverlayLoop = false;

	// FIFA Active-Touch bounded reach warp onto predicted sliotar intercept.
	FHurlingReachWarp BallReachWarp;

	// Phase 3 Pose Search gameplay intent inputs (safe defaults preserve all existing callers).
	FVector DesiredVelocityWS = FVector::ZeroVector; // input direction * max speed (cm/s)
	float StickDeltaAngleDeg = 0.f;                  // angle between desired input direction and current velocity (deg)
	bool bCutFlickActive = false;
	int32 ArchetypeIndex = 0;
	float FloorSlopeDeg = 0.f;
	EHurleyCarry HurleyCarryState = EHurleyCarry::OneHandRun;
};

// Worker-thread safe snapshot copied in NativeThreadSafeUpdateAnimation for FAnimNode_HurlPostProcess / FAnimNode_HurlBallReach.
struct FHurlerAnimEvalSnapshot
{
	FHurlerPoseInput Input;
	const UAnimSequence* UE5ActionSeq = nullptr;
	const UAnimSequence* UE5SkillSeq = nullptr;
	const UAnimSequence* UE5KeeperIdleSeq = nullptr;
	const UAnimSequence* UE5KeeperGuardFwdSeq = nullptr;
	const UAnimSequence* UE5KeeperGuardBackSeq = nullptr;
	const UAnimSequence* UE5KeeperGuardLeftSeq = nullptr;
	const UAnimSequence* UE5KeeperGuardRightSeq = nullptr;
	FVector ActorVelocityWS = FVector::ZeroVector;
	// Exact MetaHuman-minus-Driver foot offsets in component space (0 when MetaHumanRig inactive).
	FVector RetargetFootOffsetL_CS = FVector::ZeroVector;
	FVector RetargetFootOffsetR_CS = FVector::ZeroVector;
	bool bSlopeAllowsFootPlacement = true;
	bool bPivotWindowActive = false;
	float DeltaSeconds = 0.f;
};

// C++ AnimInstance parent for both the legacy 59-bone proxy (UHurlerAnimInstance::StaticClass() when
// hurl.Anim.UseLegacyMM == 1) and the Phase 3 native UE 5.8 Pose Search AnimBlueprint (ABP_Hurler_MM on SK_UEFN_Mannequin).
UCLASS()
class UHurlerAnimInstance : public UAnimInstance
{
	GENERATED_BODY()

public:
	UHurlerAnimInstance();

	void SetInput(const FHurlerPoseInput& NewInput) { Input = NewInput; }
	const FHurlerPoseInput& GetInput() const { return Input; }
	bool HasClips() const { return LoadedClips > 0 || LoadedUE5ActionClips > 0; }
	bool HasClip(EHurlerClip Clip) const;
	// True when the clip, or the fallback the proxy would substitute for it, was imported.
	bool CanPlay(EHurlerClip Clip) const;
	float ClipLength(EHurlerClip Clip) const;
	// Cycles per second that keeps the feet from sliding at this ground speed.
	float GaitRate(float Speed, bool bCarry) const;
	float GuardRate(float Speed) const;

	// True when instantiated via a compiled AnimBlueprint subclass (ABP_Hurler_MM), false on the legacy C++-only proxy path.
	bool IsNativePoseSearchGraph() const { return GetClass() != UHurlerAnimInstance::StaticClass(); }

	// Thread-safe evaluation snapshot populated in NativeThreadSafeUpdateAnimation for custom AnimGraph nodes.
	const FHurlerAnimEvalSnapshot& GetEvalSnapshot() const { return EvalSnapshot; }

	// Thread-safe Pose Search telemetry read for UHurlAnimMetricsSubsystem.
	bool GetPoseSearchTelemetry(FString& OutDatabaseName, FString& OutAnimName, float& OutSearchCost,
		bool& OutPivotWindowActive, bool& OutSelectedPivotDB) const;

	UFUNCTION(BlueprintCallable, Category = "Hurling|Anim", meta = (BlueprintThreadSafe))
	void OnMotionMatchingUpdate(const FAnimUpdateContext& Context, const FAnimNodeReference& Node);

	UFUNCTION(BlueprintCallable, Category = "Hurling|Anim", meta = (BlueprintThreadSafe))
	void OnMotionMatchingStateUpdated(const FAnimUpdateContext& Context, const FAnimNodeReference& Node);

	UFUNCTION(BlueprintPure, Category = "Hurling|Anim")
	FString GetLastSelectedDatabaseName() const;

	UFUNCTION(BlueprintPure, Category = "Hurling|Anim")
	FString GetLastSelectedAnimName() const;

	UFUNCTION(BlueprintPure, Category = "Hurling|Anim")
	float GetLastSearchCost() const;

	UFUNCTION(BlueprintPure, Category = "Hurling|Anim")
	float GetLastWantedPlayRate() const;

	UFUNCTION(BlueprintPure, Category = "Hurling|Anim")
	int32 GetSearchUpdateCount() const;

	UFUNCTION(BlueprintPure, Category = "Hurling|Anim")
	int32 GetLoadedDatabaseCount() const { return AllLoadedDatabases.Num(); }

	UFUNCTION(BlueprintPure, Category = "Hurling|Anim")
	bool GetLastSelectedPivotDB() const;

#if WITH_EDITOR
	// Builds, compiles (BS_UpToDate, 0 warnings/errors), and saves /Game/Ashfield/Anim/ABP_Hurler_MM.uasset headlessly.
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Hurling|Anim")
	static bool BuildAndSaveHurlerMMAnimBP();
#endif

	// Graph-exposed inputs bound in ABP_Hurler_MM.
	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	FTransformTrajectory Trajectory;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	EHurlMovementState MovementState = EHurlMovementState::Idle;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	EHurlAnimContext AnimContext = EHurlAnimContext::OffBall;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	float Speed = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	float DesiredSpeed = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	float StickDeltaAngleDeg = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	FVector LocomotionDirectionWS = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	FVector StrideDirectionCS = FVector::ForwardVector;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	FQuat TargetFacingQuat = FQuat::Identity;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	float FootPlacementAlpha = 1.f;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	TObjectPtr<UAnimationAsset> CurrentAnimAsset = nullptr;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	float CurrentAnimAssetTime = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	bool bCurrentAnimMirrored = false;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	bool bIsPivoting = false;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	bool bLastSelectedPivotDB = false;

	/** fix-visual-qa-1 V6: the goal stance the last Pose Search database selection was made for, and how long ago it changed
	 *  (database changes interrupt for KeeperStanceInterruptSec after it). */
	bool bLastSearchedKeeperGoalStance = false;
	float KeeperStanceChangeAge = 1e6f;
	static constexpr float KeeperStanceInterruptSec = 0.6f;

	UPROPERTY(BlueprintReadOnly, Category = "Hurling|Anim")
	TObjectPtr<UPoseSearchDatabase> DefaultDatabase = nullptr;

protected:
	virtual void NativeInitializeAnimation() override;
	virtual void NativeUninitializeAnimation() override;
	virtual void NativeUpdateAnimation(float DeltaSeconds) override;
	virtual void NativeThreadSafeUpdateAnimation(float DeltaSeconds) override;
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;

private:
	void EnsurePoseSearchDatabasesLoaded();
	void EnsureUE5ClipsLoaded();
	const UAnimSequence* ResolveUE5ActionSequence(EHurlerClip Clip) const;
	const UAnimSequence* ResolveUE5SkillSequence(const UAnimSequence* LegacySkillSeq) const;
	void UpdateInputPredictedTrajectory(float DeltaSeconds);

	UPROPERTY(Transient)
	TArray<TObjectPtr<UAnimSequence>> Sequences;

	// Real optical mocap locomotion loops (Idle, Walk, Jog, Run, Sprint) from /Game/Ashfield/Hurler/Locomotion/.
	UPROPERTY(Transient)
	TArray<TObjectPtr<UAnimSequence>> MocapLoops;

	// GC roots for the 42 Motion-Matching clips (A_MM_*) and 31 directional real-mocap skill clips (A_Skill_*).
	UPROPERTY(Transient)
	TArray<TObjectPtr<UAnimSequence>> ExtraSequences;

	// Retargeted UE5 action clips (/Game/Ashfield/Anim/UE5/Actions/A_UE5_*) & skill clips (/Game/Ashfield/Anim/UE5/Skills/A_UE5_*).
	UPROPERTY(Transient)
	TArray<TObjectPtr<UAnimSequence>> UE5ActionSequences;

	UPROPERTY(Transient)
	TMap<FName, TObjectPtr<UAnimSequence>> UE5SkillSequences;

	// Phase 3 Pose Search databases (with automatic GASP Dense Stand fallback).
	UPROPERTY(Transient)
	TArray<TObjectPtr<UPoseSearchDatabase>> IdleDatabases;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UPoseSearchDatabase>> StartDatabases;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UPoseSearchDatabase>> LoopDatabases;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UPoseSearchDatabase>> PivotDatabases;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UPoseSearchDatabase>> StopDatabases;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UPoseSearchDatabase>> DefensiveDatabases;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UPoseSearchDatabase>> HurlingSoloDatabases;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UPoseSearchDatabase>> AllLoadedDatabases;

	FHurlerPoseInput Input;
	FHurlerAnimEvalSnapshot PendingEvalSnapshot;
	FHurlerAnimEvalSnapshot EvalSnapshot;
	int32 LoadedClips = 0;
	int32 LoadedMocapLoops = 0;
	int32 LoadedUE5ActionClips = 0;
	int32 LoadedUE5SkillClips = 0;

	FPoseSearchTrajectoryData TrajectoryData;
	FVector LastTrajectoryPosWS = FVector::ZeroVector;
	bool bTrajectoryInitialized = false;
	float PivotHoldTimeRemaining = 0.f;
	bool bPivotWindowActive = false;
	float CachedUpdateDeltaSeconds = 0.f;
	TWeakObjectPtr<const USkeletalMeshComponent> CachedMetaHumanBody;

	// Metrics subsystem pointer cached on the game thread ONLY for the tracked pawn.
	TWeakObjectPtr<UHurlAnimMetricsSubsystem> TrackedMetricsSubsystem;
	bool bReportPoseSearchToMetrics = false;

	// Worker-thread updated Pose Search telemetry protected by SearchResultMutex.
	mutable FCriticalSection SearchResultMutex;
	FString LastSelectedDatabaseName;
	FString LastSelectedAnimName;
	float LastSearchCost = MAX_flt;
	float LastWantedPlayRate = 1.f;
	int32 SearchUpdateCount = 0;
	bool bLastResultPivotDB = false;
	bool bLastResultPivotWindow = false;
	bool bHasSearchResult = false;

	friend struct FHurlerAnimProxy;
};
