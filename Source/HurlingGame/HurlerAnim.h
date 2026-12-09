#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimInstance.h"
#include "HurlingBallWarper.h"
#include "HurlingMotionMatcher.h"
#include "HurlerAnim.generated.h"

class UAnimSequence;
struct FHurlerAnimProxy;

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

	EHurlerClip Action = EHurlerClip::None;         // overlay clip, played at ActionTime seconds
	float ActionTime = 0.f;
	float ActionWeight = 0.f;
	float ActionLower = 0.f;                        // share of pelvis and legs taken from the action
	float StrikeForwardCorrection = 0.f;           // mesh-space offset when impact is sampled between movement ticks, cm

	FVector LookLocal = FVector::ZeroVector;        // head look target in mesh space (cm)
	float LookWeight = 0.f;
	float LeanForward = 0.f;                        // extra radians of forward lean
	float LeanRight = 0.f;                          // extra radians of lean toward the character's right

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
	bool bSkillOverlayLoop = false;

	// FIFA Active-Touch bounded reach warp onto predicted sliotar intercept.
	FHurlingReachWarp BallReachWarp;
};

// A C++-only animation instance: no animation blueprint. The proxy samples the imported clips directly, blends the
// locomotion loops by speed with shared phase, layers an action over them (upper body, or the whole body when planted),
// and finishes with a procedural lean and head look.
UCLASS(Transient)
class UHurlerAnimInstance : public UAnimInstance
{
	GENERATED_BODY()

public:
	void SetInput(const FHurlerPoseInput& NewInput) { Input = NewInput; }
	const FHurlerPoseInput& GetInput() const { return Input; }
	bool HasClips() const { return LoadedClips > 0; }
	bool HasClip(EHurlerClip Clip) const;
	// True when the clip, or the fallback the proxy would substitute for it, was imported.
	bool CanPlay(EHurlerClip Clip) const;
	float ClipLength(EHurlerClip Clip) const;
	// Cycles per second that keeps the feet from sliding at this ground speed.
	float GaitRate(float Speed, bool bCarry) const;
	float GuardRate(float Speed) const;

protected:
	virtual void NativeInitializeAnimation() override;
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;

private:
	UPROPERTY(Transient)
	TArray<TObjectPtr<UAnimSequence>> Sequences;

	// Real optical mocap locomotion loops (Idle, Walk, Jog, Run, Sprint) from /Game/Ashfield/Hurler/Locomotion/.
	UPROPERTY(Transient)
	TArray<TObjectPtr<UAnimSequence>> MocapLoops;

	// GC roots for the 42 Motion-Matching clips (A_MM_*) and 31 directional real-mocap skill clips (A_Skill_*).
	UPROPERTY(Transient)
	TArray<TObjectPtr<UAnimSequence>> ExtraSequences;

	FHurlerPoseInput Input;
	int32 LoadedClips = 0;
	int32 LoadedMocapLoops = 0;

	friend struct FHurlerAnimProxy;
};
