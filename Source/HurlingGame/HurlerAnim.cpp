#include "HurlerAnim.h"

#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimNodeBase.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimationAsset.h"
#include "Animation/AnimationPoseData.h"
#include "Animation/MirrorDataTable.h"
#include "AnimationRuntime.h"
#include "BonePose.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HurlAnimMetrics.h"
#include "HurlInputRecorder.h"
#include "HurlerMotionTable.h"
#include "HurlingBallWarper.h"
#include "HurlingGame.h"
#include "HurlingMotionMatcher.h"
#include "HurlingSkillChooser.h"
#include "Misc/PackageName.h"
#include "PoseSearch/MotionMatchingAnimNodeLibrary.h"
#include "PoseSearch/PoseSearchDatabase.h"
#include "PoseSearch/PoseSearchLibrary.h"
#include "PoseSearch/PoseSearchResult.h"

#if WITH_EDITOR
#include "AnimGraph/AnimGraphNode_FootPlacement.h"
#include "AnimGraph/AnimGraphNode_OrientationWarping.h"
#include "AnimGraph/AnimGraphNode_Steering.h"
#include "AnimGraph/AnimGraphNode_StrideWarping.h"
#include "AnimGraphNode_ComponentToLocalSpace.h"
#include "AnimGraphNode_Inertialization.h"
#include "AnimGraphNode_LocalToComponentSpace.h"
#include "AnimGraphNode_MotionMatching.h"
#include "AnimGraphNode_PoseSearchHistoryCollector.h"
#include "AnimGraphNode_Root.h"
#include "Animation/AnimBlueprint.h"
#include "Animation/Skeleton.h"
#include "AnimationGraph.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraphSchema_K2.h"
#include "Factories/AnimBlueprintFactory.h"
#include "HurlAnimNodes.h"
#include "K2Node_VariableGet.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/SavePackage.h"
#endif

namespace
{
	const TCHAR* const ClipNames[] = {
#define ASHFIELD_CLIP_NAME(Id, Name) TEXT(Name),
		ASHFIELD_HURLER_CLIPS(ASHFIELD_CLIP_NAME)
#undef ASHFIELD_CLIP_NAME
	};
	static_assert(UE_ARRAY_COUNT(ClipNames) == static_cast<size_t>(EHurlerClip::Count));

	// Locomotion knots: idle, walk, jog, run, sprint.
	constexpr float Knots[] = {0.f, HurlerAnim::WalkSpeed, HurlerAnim::JogSpeed, HurlerAnim::RunSpeed, HurlerAnim::SprintSpeed};
	constexpr EHurlerClip FreeLoops[] = {EHurlerClip::IdleFree, EHurlerClip::WalkFree, EHurlerClip::JogFree,
		EHurlerClip::RunFree, EHurlerClip::SprintFree};
	constexpr EHurlerClip CarryLoops[] = {EHurlerClip::IdleCarry, EHurlerClip::WalkCarry, EHurlerClip::JogCarry,
		EHurlerClip::RunCarry, EHurlerClip::SprintCarry};
	const TCHAR* const MocapLoopNames[] = {
		TEXT("Mocap_Idle"), TEXT("Mocap_Walk"), TEXT("Mocap_Jog"), TEXT("Mocap_Run"), TEXT("Mocap_Sprint")
	};
	static_assert(UE_ARRAY_COUNT(MocapLoopNames) == UE_ARRAY_COUNT(Knots));

	void Bracket(float Speed, int32& Low, int32& High, float& Alpha)
	{
		Speed = FMath::Max(Speed, 0.f);
		if (Speed >= Knots[UE_ARRAY_COUNT(Knots) - 1])
		{
			Low = High = UE_ARRAY_COUNT(Knots) - 1;
			Alpha = 0.f;
			return;
		}
		Low = 0;
		while (Low + 1 < static_cast<int32>(UE_ARRAY_COUNT(Knots)) - 1 && Speed >= Knots[Low + 1])
		{
			++Low;
		}
		High = Low + 1;
		Alpha = (Speed - Knots[Low]) / (Knots[High] - Knots[Low]);
	}

	float Ease(float Value)
	{
		Value = FMath::Clamp(Value, 0.f, 1.f);
		return Value * Value * (3.f - 2.f * Value);
	}

	// Walks the fallback chain until a clip that exists is found (None when nothing in the chain exists).
	template <typename HasClip>
	EHurlerClip ResolveClip(EHurlerClip Clip, HasClip Has)
	{
		static const TPair<EHurlerClip, EHurlerClip> Fallbacks[] = {
			{EHurlerClip::IdleCarry, EHurlerClip::IdleFree}, {EHurlerClip::WalkCarry, EHurlerClip::WalkFree},
			{EHurlerClip::JogCarry, EHurlerClip::JogFree}, {EHurlerClip::RunCarry, EHurlerClip::RunFree},
			{EHurlerClip::SprintCarry, EHurlerClip::SprintFree}, {EHurlerClip::GuardIdleCarry, EHurlerClip::GuardIdle},
			{EHurlerClip::GuardIdle, EHurlerClip::IdleFree}, {EHurlerClip::KeeperSet, EHurlerClip::GuardIdle},
			{EHurlerClip::GuardFwd, EHurlerClip::WalkFree}, {EHurlerClip::GuardBack, EHurlerClip::WalkFree},
			{EHurlerClip::GuardLeft, EHurlerClip::WalkFree}, {EHurlerClip::GuardRight, EHurlerClip::WalkFree},
			{EHurlerClip::StrikePointRun, EHurlerClip::StrikePointStand}, {EHurlerClip::StrikeGoalRun, EHurlerClip::StrikeGoalStand},
			{EHurlerClip::StrikePassRun, EHurlerClip::StrikePassStand}, {EHurlerClip::StrikeClearRun, EHurlerClip::StrikeClearStand},
			{EHurlerClip::StrikeGoalStand, EHurlerClip::StrikePointStand}, {EHurlerClip::StrikePassStand, EHurlerClip::StrikePointStand},
			{EHurlerClip::StrikeClearStand, EHurlerClip::StrikePointStand}, {EHurlerClip::WalkFree, EHurlerClip::IdleFree},
			{EHurlerClip::JogFree, EHurlerClip::WalkFree}, {EHurlerClip::RunFree, EHurlerClip::JogFree},
			{EHurlerClip::SprintFree, EHurlerClip::RunFree}, {EHurlerClip::KeeperClear, EHurlerClip::StrikeClearStand},
			{EHurlerClip::KeeperGather, EHurlerClip::ReceiveCatch}, {EHurlerClip::CelebratePoint, EHurlerClip::CelebrateGoal},
			{EHurlerClip::CatchHighField, EHurlerClip::ReceiveCatch}, {EHurlerClip::StrikeWeakSideRun, EHurlerClip::StrikePointRun},
			{EHurlerClip::StrikeAerialPull, EHurlerClip::StrikePointRun}, {EHurlerClip::HookBehind, EHurlerClip::BlockHook},
		};
		for (int32 Step = 0; Step < 8 && Clip != EHurlerClip::None; ++Step)
		{
			if (Has(Clip))
			{
				return Clip;
			}
			EHurlerClip Next = EHurlerClip::None;
			for (const auto& Pair : Fallbacks)
			{
				if (Pair.Key == Clip)
				{
					Next = Pair.Value;
					break;
				}
			}
			Clip = Next;
		}
		return EHurlerClip::None;
	}

	void BlendInto(FCompactPose& Destination, const FCompactPose& Other, float Alpha)
	{
		if (Alpha <= UE_KINDA_SMALL_NUMBER)
		{
			return;
		}
		for (const FCompactPoseBoneIndex Index : Destination.ForEachBoneIndex())
		{
			Destination[Index].BlendWith(Other[Index], Alpha);
		}
	}
}

const TCHAR* HurlerAnim::ClipName(EHurlerClip Clip)
{
	return Clip < EHurlerClip::Count ? ClipNames[static_cast<int32>(Clip)] : TEXT("None");
}

// -------------------------------------------------------------------------------------------------------------------
// Proxy: runs on animation worker threads, so it only touches the data copied for it in PreUpdate.
// -------------------------------------------------------------------------------------------------------------------

struct FHurlerAnimProxy : public FAnimInstanceProxy
{
	explicit FHurlerAnimProxy(UAnimInstance* InInstance) : FAnimInstanceProxy(InInstance) {}

	virtual void PreUpdate(UAnimInstance* InInstance, float DeltaSeconds) override
	{
		FAnimInstanceProxy::PreUpdate(InInstance, DeltaSeconds);
		if (const UHurlerAnimInstance* Instance = Cast<UHurlerAnimInstance>(InInstance))
		{
			Input = Instance->Input;
			if (Clips.Num() != Instance->Sequences.Num())
			{
				Clips.Reset();
				for (const UAnimSequence* Sequence : Instance->Sequences)
				{
					Clips.Add(Sequence);
				}
			}
			if (MocapClips.Num() != Instance->MocapLoops.Num())
			{
				MocapClips.Reset();
				for (const UAnimSequence* Sequence : Instance->MocapLoops)
				{
					MocapClips.Add(Sequence);
				}
			}
		}
	}

	virtual bool Evaluate(FPoseContext& Output) override
	{
		UHurlAnimMetricsSubsystem::FScopedAnimEvalTimer AnimEvalTimer;
		Output.ResetToRefPose();
		if (Clips.IsEmpty())
		{
			return true;
		}
		RefreshBoneCache();

		FPoseContext Base(this);
		const bool bUsedMotionMatcher = BuildMatchedLocomotion(Base);
		if (!bUsedMotionMatcher)
		{
			BuildLocomotion(Base);
		}
		bool bFullLowerAction = false;
		if (Input.SkillOverlaySeq != nullptr && Input.SkillOverlayWeight > UE_KINDA_SMALL_NUMBER)
		{
			FPoseContext Skill(this);
			SampleSequenceAt(Input.SkillOverlaySeq, Input.SkillOverlayTime, Input.bSkillOverlayLoop, Skill);
			const float Weight = FMath::Clamp(Input.SkillOverlayWeight, 0.f, 1.f);
			bFullLowerAction = Weight * Input.SkillOverlayLower > 0.55f;
			const float PelvisRotWeight = FMath::Max(Input.SkillOverlayLower, FMath::Clamp(Input.SkillOverlayPelvisRotWeight, 0.f, 1.f));
			for (const FCompactPoseBoneIndex Index : Base.Pose.ForEachBoneIndex())
			{
				const bool bUpper = UpperBody.IsValidIndex(Index.GetInt()) && UpperBody[Index.GetInt()];
				const bool bPelvisRot = Index == Pelvis && PelvisRotWeight > Input.SkillOverlayLower;
				const FQuat PelvisRotation = bPelvisRot
					? FQuat::Slerp(Base.Pose[Index].GetRotation(), Skill.Pose[Index].GetRotation(), Weight * PelvisRotWeight).GetNormalized()
					: FQuat::Identity;
				Base.Pose[Index].BlendWith(Skill.Pose[Index], Weight * (bUpper ? 1.f : Input.SkillOverlayLower));
				if (bPelvisRot)
				{
					// As in FAnimNode_HurlPostProcess: a pending hurley strike takes the overlay's pelvis rotation.
					Base.Pose[Index].SetRotation(PelvisRotation);
				}
			}
		}
		else if (Input.Action != EHurlerClip::None && Input.ActionWeight > UE_KINDA_SMALL_NUMBER && Resolve(Input.Action) != EHurlerClip::None)
		{
			FPoseContext Action(this);
			Sample(Input.Action, Input.ActionTime, false, Action);
			const float Weight = Input.ActionWeight;
			bFullLowerAction = Weight * Input.ActionLower > 0.55f;
			for (const FCompactPoseBoneIndex Index : Base.Pose.ForEachBoneIndex())
			{
				const bool bUpper = UpperBody.IsValidIndex(Index.GetInt()) && UpperBody[Index.GetInt()];
				Base.Pose[Index].BlendWith(Action.Pose[Index], Weight * (bUpper ? 1.f : Input.ActionLower));
			}
		}
		Base.Pose.NormalizeRotations();
		Output.Pose = Base.Pose;
		Output.Pose[FCompactPoseBoneIndex(0)].AddToTranslation(FVector(0, Input.StrikeForwardCorrection, 0));

		const FBoneContainer& BoneSet = GetRequiredBones();
		if (bUsedMotionMatcher && !bFullLowerAction)
		{
			if (FMath::Abs(Input.WarpVelocityAngleRad) > 0.02f || FMath::Abs(Input.WarpStrideScale - 1.f) > 0.03f)
			{
				HurlingMotionWarp::ApplyOrientationAndStrideWarping(
					Output.Pose, BoneSet, Input.WarpVelocityAngleRad, Input.WarpStrideScale);
			}
			if (Input.bEnableFootLock && Input.DeltaSeconds > 0.f)
			{
				HurlingMotionWarp::ApplyTwoBoneFootLockIK(
					Output.Pose, BoneSet, GetComponentTransform(), FootLockState,
					Input.bMatchedContactL, Input.bMatchedContactR, Input.GroundZ, Input.DeltaSeconds);
			}
			else
			{
				FootLockState.Reset();
			}
		}
		else
		{
			FootLockState.Reset();
		}

		ApplyProcedural(Output.Pose);
		if (Input.BallReachWarp.bActive)
		{
			HurlingBallWarper::ApplyBallReachWarp(Output.Pose, BoneSet, Input.BallReachWarp);
		}
		Output.Pose.NormalizeRotations();
		return true;
	}

	void SampleSequenceAt(const UAnimSequence* Sequence, double Time, bool bLoop, FPoseContext& Out) const
	{
		Out.ResetToRefPose();
		if (!Sequence)
		{
			return;
		}
		const double Length = FMath::Max(static_cast<double>(Sequence->GetPlayLength()), 1e-4);
		const double Clamped = bLoop ? FMath::Fmod(FMath::Max(Time, 0.0), Length) : FMath::Clamp(Time, 0.0, Length);
		FAnimationPoseData Data(Out);
		Sequence->GetAnimationPose(Data, FAnimExtractContext(Clamped, false, FDeltaTimeRecord(), bLoop));
	}

	// Evaluates the Motion-Matching clip (+ cubic inertialized cross-fade from previous clip).
	// When carrying the sliotar in the left hand, layers the authored carry upper-body over the matched lower body
	// so ball_carry_l stays locked cleanly while feet, pelvis, cuts, stops, and starts come from real 120 Hz mocap.
	bool BuildMatchedLocomotion(FPoseContext& Out)
	{
		if (!Input.MatchedActiveSeq || Input.bKeeperGoalStance)
		{
			return false;
		}
		SampleSequenceAt(Input.MatchedActiveSeq, Input.MatchedActiveTime, Input.bMatchedActiveLoop, Out);
		if (Input.MatchedPrevSeq && Input.MatchedBlendAlpha < 1.f - UE_KINDA_SMALL_NUMBER)
		{
			FPoseContext PrevPose(this);
			SampleSequenceAt(Input.MatchedPrevSeq, Input.MatchedPrevTime, Input.bMatchedPrevLoop, PrevPose);
			FPoseContext Blended(this);
			HurlingMotionWarp::BlendMatchedPoses(Blended.Pose, PrevPose.Pose, Out.Pose, Input.MatchedBlendAlpha);
			Out.Pose = Blended.Pose;
		}
		// Section 3.7: legacy synthetic *Carry upper-body overwrite stays ONLY on the legacy CVar path.
		const float Carry = HurlAnimCVars::UseLegacyMotionMatcher() ? FMath::Clamp(Input.CarryAlpha, 0.f, 1.f) : 0.f;
		if (Carry > UE_KINDA_SMALL_NUMBER && !UpperBody.IsEmpty())
		{
			FPoseContext CarryUpper(this);
			BuildGaitSet(CarryUpper, true);
			for (const FCompactPoseBoneIndex Index : Out.Pose.ForEachBoneIndex())
			{
				if (UpperBody.IsValidIndex(Index.GetInt()) && UpperBody[Index.GetInt()])
				{
					Out.Pose[Index].BlendWith(CarryUpper.Pose[Index], Carry);
				}
			}
		}
		return true;
	}

	bool Has(EHurlerClip Clip) const
	{
		const int32 Index = static_cast<int32>(Clip);
		return Clips.IsValidIndex(Index) && Clips[Index] != nullptr;
	}

	// The clip to use when one is missing from the imported set: carry loops fall back to the free ones, run strikes to
	// standing strikes, guard and keeper stances to each other and to idle.
	EHurlerClip Resolve(EHurlerClip Clip) const
	{
		return ResolveClip(Clip, [this](EHurlerClip Candidate) { return Has(Candidate); });
	}

	void Sample(EHurlerClip Clip, double Time, bool bLoop, FPoseContext& Out) const
	{
		Out.ResetToRefPose();
		Clip = Resolve(Clip);
		if (Clip == EHurlerClip::None)
		{
			return;
		}
		const UAnimSequence* Sequence = Clips[static_cast<int32>(Clip)];
		const double Length = Sequence->GetPlayLength();
		const double Clamped = bLoop ? FMath::Fmod(FMath::Max(Time, 0.0), FMath::Max(Length, 1e-4))
			: FMath::Clamp(Time, 0.0, Length);
		FAnimationPoseData Data(Out);
		Sequence->GetAnimationPose(Data, FAnimExtractContext(Clamped, false, FDeltaTimeRecord(), bLoop));
	}

	void SampleLoop(EHurlerClip Clip, float Phase, FPoseContext& Out) const
	{
		Clip = Resolve(Clip);
		const double Length = Clip != EHurlerClip::None ? Clips[static_cast<int32>(Clip)]->GetPlayLength() : 0.0;
		Sample(Clip, Phase * Length, true, Out);
	}

	void SampleSequenceLoop(const UAnimSequence* Sequence, float Phase, FPoseContext& Out) const
	{
		Out.ResetToRefPose();
		if (!Sequence)
		{
			return;
		}
		const double Length = Sequence->GetPlayLength();
		const double Clamped = FMath::Fmod(FMath::Max(Phase * Length, 0.0), FMath::Max(Length, 1e-4));
		FAnimationPoseData Data(Out);
		Sequence->GetAnimationPose(Data, FAnimExtractContext(Clamped, false, FDeltaTimeRecord(), true));
	}

	// Phase-synchronised blend of the loops for one set (free or carrying the sliotar).
	// Uses optical mocap locomotion for free running and for the lower body while carrying the sliotar so every
	// hurler moves with natural human weight transfer while keeping ball_carry_l locked to the authored carry pose.
	void BuildGaitSet(FPoseContext& Out, bool bCarry)
	{
		const EHurlerClip* Loops = bCarry ? CarryLoops : FreeLoops;
		int32 Low, High;
		float Alpha;
		Bracket(Input.Speed, Low, High, Alpha);
		const auto Pick = [&](int32 Knot, FPoseContext& Target)
		{
			const float Phase = Knot == 0 ? Input.IdlePhase : Input.GaitPhase;
			const UAnimSequence* Mocap = MocapClips.IsValidIndex(Knot) ? MocapClips[Knot] : nullptr;
			if (!bCarry && Mocap)
			{
				SampleSequenceLoop(Mocap, Phase, Target);
				return;
			}
			SampleLoop(Loops[Knot], Phase, Target);
			if (bCarry && Mocap && !UpperBody.IsEmpty())
			{
				FPoseContext LowerMocap(this);
				SampleSequenceLoop(Mocap, Phase, LowerMocap);
				for (const FCompactPoseBoneIndex Index : Target.Pose.ForEachBoneIndex())
				{
					if (!UpperBody.IsValidIndex(Index.GetInt()) || !UpperBody[Index.GetInt()])
					{
						Target.Pose[Index] = LowerMocap.Pose[Index];
					}
				}
			}
		};
		Pick(Low, Out);
		if (High != Low && Alpha > UE_KINDA_SMALL_NUMBER)
		{
			FPoseContext Upper(this);
			Pick(High, Upper);
			BlendInto(Out.Pose, Upper.Pose, Alpha);
		}
	}

	void BuildGuardSet(FPoseContext& Out, bool bCarry)
	{
		const EHurlerClip Idle = Input.bKeeperGoalStance ? EHurlerClip::KeeperSet
			: bCarry ? EHurlerClip::GuardIdleCarry : EHurlerClip::GuardIdle;
		SampleLoop(Idle, Input.IdlePhase, Out);
		const float Move = FMath::Clamp(Input.Speed / HurlerAnim::GuardSpeed, 0.f, 1.f);
		if (Move < 0.02f)
		{
			return;
		}
		const float Forward = FMath::Max(Input.MoveLocal.Y, 0.f), Back = FMath::Max(-Input.MoveLocal.Y, 0.f);
		const float Right = FMath::Max(Input.MoveLocal.X, 0.f), Left = FMath::Max(-Input.MoveLocal.X, 0.f);
		const float Total = Forward + Back + Right + Left;
		if (Total < UE_KINDA_SMALL_NUMBER)
		{
			return;
		}
		FPoseContext Moving(this);
		bool bFirst = true;
		float Accumulated = 0.f;
		const auto Add = [&](EHurlerClip Clip, float Weight)
		{
			if (Weight <= UE_KINDA_SMALL_NUMBER || Resolve(Clip) == EHurlerClip::None)
			{
				return;
			}
			if (bFirst)
			{
				SampleLoop(Clip, Input.GuardPhase, Moving);
				bFirst = false;
			}
			else
			{
				FPoseContext Other(this);
				SampleLoop(Clip, Input.GuardPhase, Other);
				BlendInto(Moving.Pose, Other.Pose, Weight / (Accumulated + Weight));
			}
			Accumulated += Weight;
		};
		Add(EHurlerClip::GuardFwd, Forward);
		Add(EHurlerClip::GuardBack, Back);
		Add(EHurlerClip::GuardRight, Right);
		Add(EHurlerClip::GuardLeft, Left);
		if (!bFirst)
		{
			BlendInto(Out.Pose, Moving.Pose, Ease(Move));
		}
	}

	void BuildLocomotion(FPoseContext& Out)
	{
		const float Carry = FMath::Clamp(Input.CarryAlpha, 0.f, 1.f);
		const float Guard = FMath::Clamp(Input.GuardAlpha, 0.f, 1.f);
		const auto BuildStance = [&](FPoseContext& Target, bool bGuard)
		{
			const auto BuildSet = [&](FPoseContext& Set, bool bCarry)
			{
				if (bGuard)
				{
					BuildGuardSet(Set, bCarry);
				}
				else
				{
					BuildGaitSet(Set, bCarry);
				}
			};
			BuildSet(Target, Carry > 0.5f);
			if (Carry > UE_KINDA_SMALL_NUMBER && Carry < 1.f - UE_KINDA_SMALL_NUMBER)
			{
				FPoseContext Other(this);
				BuildSet(Other, Carry <= 0.5f);
				BlendInto(Target.Pose, Other.Pose, Carry > 0.5f ? 1.f - Carry : Carry);
			}
		};
		BuildStance(Out, Guard > 0.5f);
		if (Guard > UE_KINDA_SMALL_NUMBER && Guard < 1.f - UE_KINDA_SMALL_NUMBER)
		{
			FPoseContext Other(this);
			BuildStance(Other, Guard <= 0.5f);
			BlendInto(Out.Pose, Other.Pose, Guard > 0.5f ? 1.f - Guard : Guard);
		}
	}

	// Which compact bones belong to the upper body (spine_01 and everything below it in the hierarchy) and the bones
	// the procedural layer drives. Cached against the bone container, which is shared and regenerated on LOD change.
	void RefreshBoneCache()
	{
		const FBoneContainer& Bones = GetRequiredBones();
		if (CachedSerial == Bones.GetSerialNumber() && CachedCount == Bones.GetCompactPoseNumBones())
		{
			return;
		}
		CachedSerial = Bones.GetSerialNumber();
		CachedCount = Bones.GetCompactPoseNumBones();
		const auto Find = [&Bones](const TCHAR* Name)
		{
			const int32 Mesh = Bones.GetPoseBoneIndexForBoneName(FName(Name));
			return Mesh == INDEX_NONE ? FCompactPoseBoneIndex(INDEX_NONE) : Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(Mesh));
		};
		Spine[0] = Find(TEXT("spine_01"));
		Pelvis = Find(TEXT("pelvis"));
		Spine[1] = Find(TEXT("spine_02"));
		Spine[2] = Find(TEXT("spine_03"));
		Neck = Find(TEXT("neck"));
		Head = Find(TEXT("head"));
		UpperArmR = Find(TEXT("upperarm_r"));
		LowerArmR = Find(TEXT("lowerarm_r"));
		HandR = Find(TEXT("hand_r"));
		HurleyGripR = Find(TEXT("hurley_grip_r"));
		HurleyBasR = Find(TEXT("hurley_bas_r"));
		UpperBody.Init(0, CachedCount);
		for (int32 Index = 0; Index < CachedCount; ++Index)
		{
			for (FCompactPoseBoneIndex Walk(Index); Walk.GetInt() != INDEX_NONE; Walk = Bones.GetParentBoneIndex(Walk))
			{
				if (Walk == Spine[0])
				{
					UpperBody[Index] = 1;
					break;
				}
			}
		}
		HeadReferenceRotation = FQuat::Identity;
		for (FCompactPoseBoneIndex Walk = Head; Walk.GetInt() != INDEX_NONE; Walk = Bones.GetParentBoneIndex(Walk))
		{
			// FQuat multiplication applies the right operand first, so each parent goes on the left.
			HeadReferenceRotation = Bones.GetRefPoseTransform(Walk).GetRotation() * HeadReferenceRotation;
		}
	}

	// Swing the bone's component-space orientation about its own joint, leaving its parent chain alone.
	static void RotateInComponentSpace(FCSPose<FCompactPose>& Pose, FCompactPoseBoneIndex Bone, const FQuat& Delta)
	{
		if (Bone.GetInt() == INDEX_NONE)
		{
			return;
		}
		FTransform Transform = Pose.GetComponentSpaceTransform(Bone);
		Transform.SetRotation((Delta * Transform.GetRotation()).GetNormalized());
		Pose.SetComponentSpaceTransform(Bone, Transform);
	}

	void ApplyProcedural(FCompactPose& Pose)
	{
		const bool bLean = FMath::Abs(Input.LeanForward) > 1e-3f || FMath::Abs(Input.LeanRight) > 1e-3f;
		const bool bLook = Input.LookWeight > 1e-3f && Head.GetInt() != INDEX_NONE;
		const float BusyAlpha = FMath::Max(
			FMath::Max(Input.CarryAlpha, Input.GuardAlpha),
			FMath::Max(Input.ActionWeight, Input.SkillOverlayWeight));
		const float OffBallAlpha = (!Input.bKeeperGoalStance && !Input.bDisableOffBallCarry && BusyAlpha < 0.25f
			&& UpperArmR.GetInt() != INDEX_NONE && LowerArmR.GetInt() != INDEX_NONE
			&& HandR.GetInt() != INDEX_NONE && HurleyGripR.GetInt() != INDEX_NONE && HurleyBasR.GetInt() != INDEX_NONE)
			? Ease(1.f - BusyAlpha / 0.25f)
			: 0.f;
		const bool bOffBallCarry = OffBallAlpha > 1e-3f;
		if (!bLean && !bLook && !bOffBallCarry)
		{
			return;
		}
		FCSPose<FCompactPose> Component;
		Component.InitPose(Pose);
		if (bLean && Spine[0].GetInt() != INDEX_NONE)
		{
			// In mesh space the character faces +Y with its left on +X; tilt the up axis toward the lean.
			const FVector Tilted = FVector(-FMath::Sin(Input.LeanRight), FMath::Sin(Input.LeanForward), 1.0).GetSafeNormal();
			const FQuat Lean = FQuat::FindBetweenNormals(FVector::ZAxisVector, Tilted);
			static constexpr float Share[] = {0.40f, 0.35f, 0.25f};
			for (int32 Index = 0; Index < 3; ++Index)
			{
				RotateInComponentSpace(Component, Spine[Index], FQuat::Slerp(FQuat::Identity, Lean, Share[Index]));
			}
		}
		if (bLook)
		{
			const FTransform HeadSpace = Component.GetComponentSpaceTransform(Head);
			const FQuat Current = HeadSpace.GetRotation() * HeadReferenceRotation.Inverse();
			const FVector Facing = Current.RotateVector(FVector::YAxisVector);
			FVector Wanted = (Input.LookLocal - HeadSpace.GetLocation()).GetSafeNormal();
			if (!Wanted.IsNearlyZero())
			{
				// Keep the head within an anatomical cone around the body's forward direction.
				const double Limit = FMath::DegreesToRadians(75.0);
				const double Angle = FMath::Acos(FMath::Clamp(FVector::DotProduct(Wanted, FVector::YAxisVector), -1.0, 1.0));
				if (Angle > Limit)
				{
					Wanted = FMath::Lerp(FVector::YAxisVector, Wanted, Limit / Angle).GetSafeNormal();
				}
				const FQuat Swing = FQuat::FindBetweenNormals(Facing, Wanted);
				const FQuat Weighted = FQuat::Slerp(FQuat::Identity, Swing, Input.LookWeight);
				RotateInComponentSpace(Component, Neck, FQuat::Slerp(FQuat::Identity, Weighted, 0.35f));
				RotateInComponentSpace(Component, Head, FQuat::Slerp(FQuat::Identity, Weighted, 0.65f));
			}
		}
		if (bOffBallCarry)
		{
			// Natural off-ball hurling carry: adduct right upper arm closer to torso (clamped for zero
			// hip/thigh clipping), relax the elevated mocap shoulder/forearm down to athletic waist height,
			// and distribute downward hurley pitch anatomically across hand_r (wrist ulnar drop) and
			// hurley_grip_r (relaxed diagonal palm carry) so the bas points forward-down ~25 deg below
			// horizontal close to the right leg. Modify strictly parent-before-child so FCSPose propagates
			// every joint cleanly to its descendants.
			const FTransform UpperArmTM = Component.GetComponentSpaceTransform(UpperArmR);
			const FTransform LowerBefore = Pose[LowerArmR] * UpperArmTM;
			const FTransform HandBefore = Pose[HandR] * LowerBefore;

			constexpr double MinSafeHandX = -21.0;
			const double ArmDrop = FMath::Max(15.0, UpperArmTM.GetLocation().Z - HandBefore.GetLocation().Z);
			const double MaxSafeAdductDeg = (HandBefore.GetLocation().X < MinSafeHandX)
				? FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp((MinSafeHandX - HandBefore.GetLocation().X) / ArmDrop, 0.0, 0.5)))
				: 0.0;
			const double AdductDeg = FMath::Min(12.0, MaxSafeAdductDeg) * static_cast<double>(OffBallAlpha);
			const double ShoulderRelaxDeg = -10.0 * static_cast<double>(OffBallAlpha);
			const FQuat UpperDelta = (FQuat(FVector(0.0, -1.0, 0.0), FMath::DegreesToRadians(AdductDeg))
				* FQuat(FVector::XAxisVector, FMath::DegreesToRadians(ShoulderRelaxDeg))).GetNormalized();
			RotateInComponentSpace(Component, UpperArmR, UpperDelta);

			// Relax the elevated mocap forearm downward to hip/waist carry height while keeping a natural elbow bend.
			const double ForearmRelaxDeg = -18.0 * static_cast<double>(OffBallAlpha);
			RotateInComponentSpace(Component, LowerArmR, FQuat(FVector::XAxisVector, FMath::DegreesToRadians(ForearmRelaxDeg)));

			const FTransform HandTM = Component.GetComponentSpaceTransform(HandR);
			const FTransform GripBefore = Pose[HurleyGripR] * HandTM;
			const FTransform BasBefore = Pose[HurleyBasR] * GripBefore;
			const FVector ShaftVec = BasBefore.GetLocation() - GripBefore.GetLocation();
			const double ShaftLen = ShaftVec.Size();
			if (ShaftLen > 10.0)
			{
				const FVector ShaftDir = ShaftVec / ShaftLen;
				const double CurrentPitchDeg = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(ShaftDir.Z, -1.0, 1.0)));
				const double MinGroundPitchDeg = FMath::RadiansToDegrees(FMath::Asin(
					FMath::Clamp((36.0 - GripBefore.GetLocation().Z) / ShaftLen, -0.9, 0.9)));
				const double TargetPitchDeg = FMath::Max(-25.0, MinGroundPitchDeg);
				const double TotalPitchDeg = FMath::Clamp(TargetPitchDeg - CurrentPitchDeg, -72.0, 10.0) * static_cast<double>(OffBallAlpha);
				const double HandPitchDeg = FMath::Clamp(TotalPitchDeg, -28.0, 10.0);
				const double GripPitchDeg = TotalPitchDeg - HandPitchDeg;

				const FVector ShaftHoriz = FVector(ShaftDir.X, ShaftDir.Y, 0.0).GetSafeNormal();
				const FVector PitchAxis = ShaftHoriz.IsNearlyZero()
					? FVector::XAxisVector
					: FVector::CrossProduct(ShaftHoriz, FVector::ZAxisVector).GetSafeNormal();
				const FVector SafePitchAxis = PitchAxis.IsNearlyZero() ? FVector::XAxisVector : PitchAxis;
				const FQuat HandPitchDelta(SafePitchAxis, FMath::DegreesToRadians(HandPitchDeg));

				const FVector PitchedShaft = HandPitchDelta.RotateVector(ShaftDir);
				const double OutwardYawDeg = FMath::RadiansToDegrees(FMath::Atan2(-PitchedShaft.X, FMath::Max(0.1, PitchedShaft.Y)));
				const double YawInDeg = FMath::Clamp(OutwardYawDeg - 5.0, 0.0, 12.0) * static_cast<double>(OffBallAlpha);
				const FQuat YawDelta(FVector(0.0, 0.0, -1.0), FMath::DegreesToRadians(YawInDeg));

				RotateInComponentSpace(Component, HandR, (YawDelta * HandPitchDelta).GetNormalized());

				if (FMath::Abs(GripPitchDeg) > 0.1)
				{
					const FTransform GripTM = Component.GetComponentSpaceTransform(HurleyGripR);
					const FTransform BasAfterHand = Pose[HurleyBasR] * GripTM;
					const FVector PostShaftDir = (BasAfterHand.GetLocation() - GripTM.GetLocation()).GetSafeNormal();
					const FVector PostHoriz = FVector(PostShaftDir.X, PostShaftDir.Y, 0.0).GetSafeNormal();
					const FVector GripAxisRaw = PostHoriz.IsNearlyZero()
						? FVector::XAxisVector
						: FVector::CrossProduct(PostHoriz, FVector::ZAxisVector).GetSafeNormal();
					const FVector GripAxis = GripAxisRaw.IsNearlyZero() ? FVector::XAxisVector : GripAxisRaw;
					RotateInComponentSpace(Component, HurleyGripR, FQuat(GripAxis, FMath::DegreesToRadians(GripPitchDeg)));
				}
			}
		}
		FCSPose<FCompactPose>::ConvertComponentPosesToLocalPosesSafe(Component, Pose);
	}

	FHurlerPoseInput Input;
	TArray<const UAnimSequence*> Clips;
	TArray<const UAnimSequence*> MocapClips;
	FHurlerFootLockState FootLockState;
	TArray<uint8> UpperBody;
	FCompactPoseBoneIndex Spine[3] = {FCompactPoseBoneIndex(INDEX_NONE), FCompactPoseBoneIndex(INDEX_NONE), FCompactPoseBoneIndex(INDEX_NONE)};
	FCompactPoseBoneIndex Pelvis = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex Neck = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex Head = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex UpperArmR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex LowerArmR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex HandR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex HurleyGripR = FCompactPoseBoneIndex(INDEX_NONE);
	FCompactPoseBoneIndex HurleyBasR = FCompactPoseBoneIndex(INDEX_NONE);
	FQuat HeadReferenceRotation = FQuat::Identity;
	uint16 CachedSerial = 0;
	int32 CachedCount = -1;
};

// -------------------------------------------------------------------------------------------------------------------
// Anim instance (game thread + Phase 3 Pose Search runtime)
// -------------------------------------------------------------------------------------------------------------------

namespace
{
	constexpr const TCHAR* HurlerUE5SkeletonPath =
		TEXT("/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Meshes/SK_UEFN_Mannequin.SK_UEFN_Mannequin");
	constexpr const TCHAR* HurlerUE5MirrorTablePkg =
		TEXT("/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Rigs/MDT_UEFN_Mannequin");
	constexpr const TCHAR* HurlerUE5MirrorTablePath =
		TEXT("/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Rigs/MDT_UEFN_Mannequin.MDT_UEFN_Mannequin");
	constexpr const TCHAR* HurlerMMAnimBPPackage =
		TEXT("/Game/Ashfield/Anim/ABP_Hurler_MM");
	constexpr const TCHAR* Phase3DatabaseDir =
		TEXT("/Game/Ashfield/Anim/MM/Databases");
	constexpr const TCHAR* GaspFallbackDatabaseDir =
		TEXT("/Game/ThirdParty/GASP/Characters/UEFN_Mannequin/Animations/MotionMatchingData/Databases/Dense");

	bool IsDatabasePopulated(const UPoseSearchDatabase* DB)
	{
		return DB != nullptr && DB->GetNumAnimationAssets() > 0;
	}

	UPoseSearchDatabase* LoadDatabaseFromDir(const TCHAR* DirPath, const TCHAR* AssetName)
	{
		const FString PkgPath = FString::Printf(TEXT("%s/%s"), DirPath, AssetName);
		if (!FPackageName::DoesPackageExist(PkgPath))
		{
			return nullptr;
		}
		const FString ObjPath = FString::Printf(TEXT("%s.%s"), *PkgPath, AssetName);
		return LoadObject<UPoseSearchDatabase>(nullptr, *ObjPath, nullptr, LOAD_Quiet | LOAD_NoWarn);
	}

	UPoseSearchDatabase* FindPopulatedDatabaseByName(
		const TArray<TObjectPtr<UPoseSearchDatabase>>& Databases, const TCHAR* AssetName)
	{
		for (const TObjectPtr<UPoseSearchDatabase>& DB : Databases)
		{
			if (IsDatabasePopulated(DB.Get()) && DB->GetName().Equals(AssetName, ESearchCase::IgnoreCase))
			{
				return DB.Get();
			}
		}
		return nullptr;
	}
}

UHurlerAnimInstance::UHurlerAnimInstance()
{
	TrajectoryData.RotateTowardsMovementSpeed = 12.f;
	TrajectoryData.MaxControllerYawRate = -1.f;
	TrajectoryData.BendVelocityTowardsAcceleration = 0.25f;
}

FAnimInstanceProxy* UHurlerAnimInstance::CreateAnimInstanceProxy()
{
	// Legacy 59-bone C++-only path runs FHurlerAnimProxy; compiled AnimBP subclasses (ABP_Hurler_MM) use native UE 5.8 AnimGraph.
	if (GetClass() == UHurlerAnimInstance::StaticClass())
	{
		return new FHurlerAnimProxy(this);
	}
	return Super::CreateAnimInstanceProxy();
}

void UHurlerAnimInstance::EnsureUE5ClipsLoaded()
{
	if (!UE5ActionSequences.IsEmpty() || !IsInGameThread())
	{
		return;
	}

	constexpr int32 ClipCount = static_cast<int32>(EHurlerClip::Count);
	static TArray<TWeakObjectPtr<UAnimSequence>> CachedUE5Actions;
	static TArray<bool> CachedUE5ActionPresent;
	static bool bInitializedUE5ActionCache = false;
	if (!bInitializedUE5ActionCache)
	{
		CachedUE5Actions.SetNum(ClipCount);
		CachedUE5ActionPresent.Init(false, ClipCount);
	}

	UE5ActionSequences.Reset(ClipCount);
	LoadedUE5ActionClips = 0;
	for (int32 Index = 0; Index < ClipCount; ++Index)
	{
		UAnimSequence* Seq = CachedUE5Actions[Index].Get();
		if (!Seq && (!bInitializedUE5ActionCache || CachedUE5ActionPresent[Index]))
		{
			const TCHAR* Name = ClipNames[Index];
			const FString Package = FString::Printf(TEXT("/Game/Ashfield/Anim/UE5/Actions/A_UE5_%s"), Name);
			Seq = FPackageName::DoesPackageExist(Package)
				? LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s.A_UE5_%s"), *Package, Name), nullptr, LOAD_Quiet | LOAD_NoWarn)
				: nullptr;
			CachedUE5Actions[Index] = Seq;
			CachedUE5ActionPresent[Index] = Seq != nullptr;
		}
		UE5ActionSequences.Add(Seq);
		LoadedUE5ActionClips += Seq ? 1 : 0;
	}
	if (!bInitializedUE5ActionCache)
	{
		bInitializedUE5ActionCache = true;
		UE_LOG(LogHurlingGame, Log, TEXT("UHurlerAnimInstance: Loaded %d of %d UE5 retargeted action clips."), LoadedUE5ActionClips, ClipCount);
	}

	static TMap<FName, TWeakObjectPtr<UAnimSequence>> CachedUE5Skills;
	static bool bInitializedUE5SkillCache = false;
	UE5SkillSequences.Reset();
	LoadedUE5SkillClips = 0;
	const FHurlingSkillLibrary& SkillLib = FHurlingSkillLibrary::Get();
	if (SkillLib.IsValid())
	{
		for (const FHurlingSkillEntry& Entry : SkillLib.GetEntries())
		{
			if (Entry.Id.IsNone())
			{
				continue;
			}
			UAnimSequence* Seq = nullptr;
			if (const TWeakObjectPtr<UAnimSequence>* Found = CachedUE5Skills.Find(Entry.Id))
			{
				Seq = Found->Get();
			}
			if (!Seq && !bInitializedUE5SkillCache)
			{
				const FString SkillStr = Entry.Id.ToString();
				const FString Package = FString::Printf(TEXT("/Game/Ashfield/Anim/UE5/Skills/A_UE5_%s"), *SkillStr);
				if (FPackageName::DoesPackageExist(Package))
				{
					Seq = LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s.A_UE5_%s"), *Package, *SkillStr), nullptr, LOAD_Quiet | LOAD_NoWarn);
				}
				CachedUE5Skills.Add(Entry.Id, Seq);
			}
			if (Seq)
			{
				UE5SkillSequences.Add(Entry.Id, Seq);
				UE5SkillSequences.Add(FName(*FString::Printf(TEXT("A_%s"), *Entry.Id.ToString())), Seq);
				++LoadedUE5SkillClips;
			}
		}
		if (!bInitializedUE5SkillCache)
		{
			bInitializedUE5SkillCache = true;
			UE_LOG(LogHurlingGame, Log, TEXT("UHurlerAnimInstance: Loaded %d UE5 retargeted skill clips."), LoadedUE5SkillClips);
		}
	}
}

void UHurlerAnimInstance::EnsurePoseSearchDatabasesLoaded()
{
	if (!AllLoadedDatabases.IsEmpty() || !IsInGameThread())
	{
		return;
	}

	auto AddIfPopulated = [this](TArray<TObjectPtr<UPoseSearchDatabase>>& Bucket, UPoseSearchDatabase* DB)
	{
		if (IsDatabasePopulated(DB))
		{
			Bucket.AddUnique(DB);
			AllLoadedDatabases.AddUnique(DB);
			if (!DefaultDatabase)
			{
				DefaultDatabase = DB;
			}
			return true;
		}
		return false;
	};

	// Primary Phase 3 databases under /Game/Ashfield/Anim/MM/Databases/, falling back per category to GASP Dense Stand.
	if (!AddIfPopulated(IdleDatabases, LoadDatabaseFromDir(Phase3DatabaseDir, TEXT("PSD_Idle"))))
	{
		AddIfPopulated(IdleDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Idles")));
		AddIfPopulated(IdleDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_TurnInPlace")));
	}

	if (!AddIfPopulated(StartDatabases, LoadDatabaseFromDir(Phase3DatabaseDir, TEXT("PSD_Starts"))))
	{
		AddIfPopulated(StartDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Walk_Starts")));
		AddIfPopulated(StartDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Run_Starts")));
		AddIfPopulated(StartDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Sprint_Starts")));
	}

	if (!AddIfPopulated(LoopDatabases, LoadDatabaseFromDir(Phase3DatabaseDir, TEXT("PSD_Loops"))))
	{
		AddIfPopulated(LoopDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Walk_Loops")));
		AddIfPopulated(LoopDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Run_Loops")));
		AddIfPopulated(LoopDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Sprint_Loops")));
	}

	if (!AddIfPopulated(PivotDatabases, LoadDatabaseFromDir(Phase3DatabaseDir, TEXT("PSD_Pivots"))))
	{
		AddIfPopulated(PivotDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Walk_Pivots")));
		AddIfPopulated(PivotDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Run_Pivots")));
		AddIfPopulated(PivotDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Sprint_Pivots")));
	}

	if (!AddIfPopulated(StopDatabases, LoadDatabaseFromDir(Phase3DatabaseDir, TEXT("PSD_Stops"))))
	{
		AddIfPopulated(StopDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Walk_Stops")));
		AddIfPopulated(StopDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Run_Stops")));
		AddIfPopulated(StopDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Sprint_Stops")));
	}

	if (!AddIfPopulated(DefensiveDatabases, LoadDatabaseFromDir(Phase3DatabaseDir, TEXT("PSD_DefensiveShuffle"))))
	{
		AddIfPopulated(DefensiveDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Crouch_Walk_Loops")));
		AddIfPopulated(DefensiveDatabases, LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Walk_Loops")));
	}

	// Optional Phase 6 hurling-specific databases (only included when populated with clips).
	AddIfPopulated(HurlingSoloDatabases, LoadDatabaseFromDir(Phase3DatabaseDir, TEXT("PSD_Hurling_Solo")));
	AddIfPopulated(LoopDatabases, LoadDatabaseFromDir(Phase3DatabaseDir, TEXT("PSD_Hurling_ReadyRun")));
	AddIfPopulated(PivotDatabases, LoadDatabaseFromDir(Phase3DatabaseDir, TEXT("PSD_Hurling_SideStep")));
	if (UPoseSearchDatabase* KeeperDB = LoadDatabaseFromDir(Phase3DatabaseDir, TEXT("PSD_Hurling_Keeper")))
	{
		if (IsDatabasePopulated(KeeperDB))
		{
			AllLoadedDatabases.AddUnique(KeeperDB);
		}
	}

	if (!DefaultDatabase && !IdleDatabases.IsEmpty())
	{
		DefaultDatabase = IdleDatabases[0];
	}
}

const UAnimSequence* UHurlerAnimInstance::ResolveUE5ActionSequence(EHurlerClip Clip) const
{
	const EHurlerClip Resolved = ResolveClip(Clip, [this](EHurlerClip Candidate)
	{
		const int32 Idx = static_cast<int32>(Candidate);
		return UE5ActionSequences.IsValidIndex(Idx) && UE5ActionSequences[Idx] != nullptr;
	});
	if (Resolved == EHurlerClip::None)
	{
		return nullptr;
	}
	return UE5ActionSequences[static_cast<int32>(Resolved)].Get();
}

const UAnimSequence* UHurlerAnimInstance::ResolveUE5SkillSequence(const UAnimSequence* LegacySkillSeq) const
{
	if (!LegacySkillSeq)
	{
		return nullptr;
	}
	if (const TObjectPtr<UAnimSequence>* Found = UE5SkillSequences.Find(LegacySkillSeq->GetFName()))
	{
		return Found->Get();
	}
	FString AssetName = LegacySkillSeq->GetName();
	if (AssetName.StartsWith(TEXT("A_UE5_")))
	{
		return LegacySkillSeq;
	}
	if (AssetName.StartsWith(TEXT("A_")))
	{
		AssetName.RightChopInline(2);
		if (const TObjectPtr<UAnimSequence>* FoundById = UE5SkillSequences.Find(FName(*AssetName)))
		{
			return FoundById->Get();
		}
	}
	return nullptr;
}

void UHurlerAnimInstance::NativeInitializeAnimation()
{
	Super::NativeInitializeAnimation();
	constexpr int32 ClipCount = static_cast<int32>(EHurlerClip::Count);
	// Cache the clip table once across all 30 hurlers instead of calling LoadObject 1,530 times on spawn.
	static TArray<TWeakObjectPtr<UAnimSequence>> CachedClips;
	static TArray<bool> CachedPresent;
	static bool bInitializedCache = false;
	if (!bInitializedCache)
	{
		CachedClips.SetNum(ClipCount);
		CachedPresent.Init(false, ClipCount);
	}
	Sequences.Reset(ClipCount);
	LoadedClips = 0;
	for (int32 Index = 0; Index < ClipCount; ++Index)
	{
		UAnimSequence* Sequence = CachedClips[Index].Get();
		if (!Sequence && (!bInitializedCache || CachedPresent[Index]))
		{
			const TCHAR* Name = ClipNames[Index];
			const FString Package = FString::Printf(TEXT("/Game/Ashfield/Hurler/Animation/A_%s"), Name);
			Sequence = FPackageName::DoesPackageExist(Package)
				? LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s.A_%s"), *Package, Name)) : nullptr;
			CachedClips[Index] = Sequence;
			CachedPresent[Index] = Sequence != nullptr;
		}
		Sequences.Add(Sequence);
		LoadedClips += Sequence ? 1 : 0;
	}
	if (!bInitializedCache)
	{
		bInitializedCache = true;
		UE_LOG(LogHurlingGame, Log, TEXT("The hurler animation set loaded %d of %d clips."), LoadedClips, ClipCount);
	}

	// Cache the 5 real optical mocap locomotion loops once across all 30 hurlers.
	constexpr int32 MocapCount = UE_ARRAY_COUNT(MocapLoopNames);
	static TArray<TWeakObjectPtr<UAnimSequence>> CachedMocap;
	static TArray<bool> CachedMocapPresent;
	static bool bInitializedMocapCache = false;
	if (!bInitializedMocapCache)
	{
		CachedMocap.SetNum(MocapCount);
		CachedMocapPresent.Init(false, MocapCount);
	}
	MocapLoops.Reset(MocapCount);
	LoadedMocapLoops = 0;
	for (int32 Index = 0; Index < MocapCount; ++Index)
	{
		UAnimSequence* Sequence = CachedMocap[Index].Get();
		if (!Sequence && (!bInitializedMocapCache || CachedMocapPresent[Index]))
		{
			const TCHAR* Name = MocapLoopNames[Index];
			const FString Package = FString::Printf(TEXT("/Game/Ashfield/Hurler/Locomotion/A_%s"), Name);
			Sequence = FPackageName::DoesPackageExist(Package)
				? LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s.A_%s"), *Package, Name)) : nullptr;
			CachedMocap[Index] = Sequence;
			CachedMocapPresent[Index] = Sequence != nullptr;
		}
		MocapLoops.Add(Sequence);
		LoadedMocapLoops += Sequence ? 1 : 0;
	}
	if (!bInitializedMocapCache)
	{
		bInitializedMocapCache = true;
		UE_LOG(LogHurlingGame, Log, TEXT("Ashfield mocap locomotion loaded %d of %d loops."), LoadedMocapLoops, MocapCount);
	}

	// Preload and GC-root the dense Motion-Matching database (42 A_MM_* clips) and 31 directional hurling skills (A_Skill_*).
	static bool bLoggedExtraLibraries = false;
	ExtraSequences.Reset();
	const FHurlingMotionDatabase& MotionDB = FHurlingMotionDatabase::Get();
	if (MotionDB.IsValid())
	{
		MotionDB.PreloadSequences();
		MotionDB.CollectSequences(ExtraSequences);
	}
	const FHurlingSkillLibrary& SkillLib = FHurlingSkillLibrary::Get();
	if (SkillLib.IsValid())
	{
		SkillLib.PreloadSequences();
		SkillLib.CollectSequences(ExtraSequences);
	}
	if (!bLoggedExtraLibraries)
	{
		bLoggedExtraLibraries = true;
		UE_LOG(LogHurlingGame, Display, TEXT("Ashfield FIFA Kinesthetics libraries ready: %d Motion-Matching clips, %d directional skill clips (%d rooted sequences)."),
			MotionDB.GetClips().Num(), SkillLib.GetEntries().Num(), ExtraSequences.Num());
	}

	bTrajectoryInitialized = false;
	CachedMetaHumanBody.Reset();
	PivotHoldTimeRemaining = 0.f;
	bPivotWindowActive = false;
	bIsPivoting = false;
	bLastSelectedPivotDB = false;
	CurrentAnimAsset = nullptr;
	CurrentAnimAssetTime = 0.f;
	bCurrentAnimMirrored = false;
	TrackedMetricsSubsystem.Reset();
	bReportPoseSearchToMetrics = false;
	{
		FScopeLock Lock(&SearchResultMutex);
		LastSelectedDatabaseName.Reset();
		LastSelectedAnimName.Reset();
		LastSearchCost = MAX_flt;
		LastWantedPlayRate = 1.f;
		SearchUpdateCount = 0;
		bLastResultPivotDB = false;
		bLastResultPivotWindow = false;
		bHasSearchResult = false;
	}

	if (IsNativePoseSearchGraph())
	{
		EnsureUE5ClipsLoaded();
		EnsurePoseSearchDatabasesLoaded();
	}
}

void UHurlerAnimInstance::NativeUninitializeAnimation()
{
	TrackedMetricsSubsystem.Reset();
	bReportPoseSearchToMetrics = false;
	Super::NativeUninitializeAnimation();
}

void UHurlerAnimInstance::UpdateInputPredictedTrajectory(float DeltaSeconds)
{
	const ACharacter* Char = Cast<ACharacter>(TryGetPawnOwner());
	const UCharacterMovementComponent* CMC = Char ? Char->GetCharacterMovement() : nullptr;
	const USkeletalMeshComponent* MeshComp = GetSkelMeshComponent();
	if (!Char || !MeshComp)
	{
		return;
	}

	const float ClampedDt = FMath::Clamp(DeltaSeconds, 1.f / 240.f, 0.1f);
	const FVector MeshPos = MeshComp->GetComponentLocation();
	const FQuat MeshFacing = MeshComp->GetComponentQuat();
	const FVector CurrentVelWS = CMC ? FVector(CMC->Velocity.X, CMC->Velocity.Y, 0.0) : FVector::ZeroVector;
	const FVector DesiredVelWS(Input.DesiredVelocityWS.X, Input.DesiredVelocityWS.Y, 0.0);

	// Past history: -0.4..-0.04s (10 samples @ 0.04s); Future prediction: +0.2..+1.6s (8 samples @ 0.2s, covers +0.2/+0.4/+0.6/+0.8/+1.0s).
	FPoseSearchTrajectoryData::FSampling Sampling;
	Sampling.NumHistorySamples = 10;
	Sampling.SecondsPerHistorySample = 0.04f;
	Sampling.NumPredictionSamples = 8;
	Sampling.SecondsPerPredictionSample = 0.2f;

	const bool bTeleported = bTrajectoryInitialized
		&& FVector::DistSquared(MeshPos, LastTrajectoryPosWS) > FMath::Square(150.0);
	if (!bTrajectoryInitialized || bTeleported)
	{
		Trajectory.Samples.Reset();
		UPoseSearchTrajectoryLibrary::InitTrajectorySamples(Trajectory, MeshPos, MeshFacing, Sampling, ClampedDt);
		bTrajectoryInitialized = true;
	}
	LastTrajectoryPosWS = MeshPos;

	UPoseSearchTrajectoryLibrary::UpdateHistory_TransformHistory(
		Trajectory, MeshPos, CurrentVelWS, Sampling, ClampedDt);

	// Section 3.6: Build FDerived directly from Input.DesiredVelocityWS (NOT lagged capsule rotation)
	// so the predicted future trajectory bends 90/180 deg on the exact frame the stick flicks.
	const float CMCMaxWalkSpeed = CMC ? FMath::Max(CMC->MaxWalkSpeed, 100.f) : 560.f;
	const float CMCMaxAccel = CMC ? FMath::Max(CMC->MaxAcceleration, 600.f) : 2048.f;
	const float DesSpeed = static_cast<float>(DesiredVelWS.Size());
	const bool bWantsMove = DesSpeed >= 10.f;

	FPoseSearchTrajectoryData::FDerived Derived;
	Derived.Position = MeshPos;
	Derived.MeshCompRelativeRotation = MeshComp->GetRelativeRotation().Quaternion();
	Derived.Velocity = CurrentVelWS;
	Derived.ControllerYawRate = 0.f;
	Derived.MaxSpeed = bWantsMove ? FMath::Clamp(DesSpeed, 10.f, FMath::Max(CMCMaxWalkSpeed, DesSpeed)) : CMCMaxWalkSpeed;
	Derived.BrakingDeceleration = CMC ? FMath::Max(0.f, CMC->BrakingDecelerationWalking) : 1800.f;
	Derived.BrakingSubStepTime = CMC ? CMC->BrakingSubStepTime : (1.f / 33.f);
	Derived.bStepGroundPrediction = CMC ? (!CMC->IsFalling() && !CMC->IsFlying()) : true;
	Derived.bOrientRotationToMovement = (Input.GuardAlpha <= 0.35f) && (!CMC || CMC->bOrientRotationToMovement);

	if (bWantsMove)
	{
		const FVector DesiredDir = DesiredVelWS / static_cast<double>(DesSpeed);
		const FVector DeltaVelAccel = (DesiredVelWS - CurrentVelWS) / 0.12;
		const double AccelMag = FMath::Clamp(DeltaVelAccel.Size(), static_cast<double>(CMCMaxAccel) * 0.5, static_cast<double>(CMCMaxAccel));
		// Keep acceleration aligned with DesiredDir so multi-step rollout settles on the exact intended heading.
		Derived.Acceleration = DesiredDir * AccelMag;
		Derived.Friction = CMC ? FMath::Max(CMC->GroundFriction, 3.0f) : 5.0f;

		// Aim initial facing slightly toward desired direction on sharp cuts so Pose Search sees immediate turn intent.
		if (Derived.bOrientRotationToMovement && bPivotWindowActive)
		{
			const FQuat DesiredMeshFacing = Derived.MeshCompRelativeRotation.RotateVector(DesiredDir).ToOrientationQuat();
			Derived.Facing = FQuat::Slerp(MeshFacing, DesiredMeshFacing, 0.35f).GetNormalized();
		}
		else
		{
			Derived.Facing = MeshFacing;
		}
	}
	else
	{
		Derived.Acceleration = FVector::ZeroVector;
		const float RawBrakingFriction = CMC
			? (CMC->bUseSeparateBrakingFriction ? CMC->BrakingFriction : CMC->GroundFriction) * FMath::Max(0.f, CMC->BrakingFrictionFactor)
			: 6.0f;
		Derived.Friction = FMath::Max(0.f, RawBrakingFriction);
		Derived.Facing = MeshFacing;
	}

	TrajectoryData.BendVelocityTowardsAcceleration = bPivotWindowActive ? 0.45f : 0.20f;
	TrajectoryData.RotateTowardsMovementSpeed = bPivotWindowActive ? 14.f : 10.f;

	UPoseSearchTrajectoryLibrary::UpdatePrediction_SimulateCharacterMovement(
		Trajectory, TrajectoryData, Derived, Sampling, ClampedDt);
}

void UHurlerAnimInstance::NativeUpdateAnimation(float DeltaSeconds)
{
	Super::NativeUpdateAnimation(DeltaSeconds);
	if (!IsNativePoseSearchGraph())
	{
		return;
	}

	EnsureUE5ClipsLoaded();
	EnsurePoseSearchDatabasesLoaded();

	const float ClampedDt = FMath::Max(DeltaSeconds, 0.f);
	CachedUpdateDeltaSeconds = ClampedDt;

	const ACharacter* Char = Cast<ACharacter>(TryGetPawnOwner());
	const UCharacterMovementComponent* CMC = Char ? Char->GetCharacterMovement() : nullptr;
	const USkeletalMeshComponent* MeshComp = GetSkelMeshComponent();

	const FVector VelWS = CMC ? FVector(CMC->Velocity.X, CMC->Velocity.Y, 0.0) : FVector::ZeroVector;
	const FVector DesiredVelWS(Input.DesiredVelocityWS.X, Input.DesiredVelocityWS.Y, 0.0);

	Speed = CMC ? static_cast<float>(VelWS.Size()) : Input.Speed;
	DesiredSpeed = static_cast<float>(DesiredVelWS.Size());
	StickDeltaAngleDeg = Input.StickDeltaAngleDeg;

	// If gameplay didn't populate StickDeltaAngleDeg directly, derive it from VelWS vs DesiredVelWS.
	if (StickDeltaAngleDeg <= UE_KINDA_SMALL_NUMBER && Speed > 25.f && DesiredSpeed > 25.f)
	{
		const double Dot = FMath::Clamp(FVector::DotProduct(VelWS.GetSafeNormal(), DesiredVelWS.GetSafeNormal()), -1.0, 1.0);
		StickDeltaAngleDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(Dot)));
	}

	const bool bDefending = Input.GuardAlpha > 0.35f;
	const bool bFreshPivotTrigger = !bDefending
		&& (Input.bCutFlickActive || (StickDeltaAngleDeg > 45.f && Speed > 140.f && DesiredSpeed > 40.f));
	if (bFreshPivotTrigger)
	{
		PivotHoldTimeRemaining = 0.22f;
	}
	else if (bDefending || DesiredSpeed < 25.f || Speed < 40.f)
	{
		PivotHoldTimeRemaining = 0.f;
	}
	else
	{
		PivotHoldTimeRemaining = FMath::Max(0.f, PivotHoldTimeRemaining - ClampedDt);
	}
	bPivotWindowActive = bFreshPivotTrigger || (PivotHoldTimeRemaining > 0.f);
	bIsPivoting = bPivotWindowActive;

	if (bDefending)
	{
		AnimContext = EHurlAnimContext::Defending;
	}
	else if (Speed > 600.f)
	{
		AnimContext = EHurlAnimContext::Sprinting;
	}
	else if (Input.CarryAlpha > 0.35f)
	{
		AnimContext = EHurlAnimContext::OnBall;
	}
	else
	{
		AnimContext = EHurlAnimContext::OffBall;
	}

	if (bPivotWindowActive && !bDefending)
	{
		MovementState = EHurlMovementState::Pivoting;
	}
	else if (Speed < 22.f && DesiredSpeed < 25.f)
	{
		MovementState = EHurlMovementState::Idle;
	}
	else if (Speed >= 22.f && DesiredSpeed < 25.f)
	{
		MovementState = EHurlMovementState::Stopping;
	}
	else
	{
		MovementState = EHurlMovementState::Moving;
	}

	// Graph warping inputs: LocomotionDirectionWS, StrideDirectionCS, TargetFacingQuat, FootPlacementAlpha.
	LocomotionDirectionWS = Speed > 10.f
		? VelWS.GetSafeNormal()
		: (DesiredSpeed > 10.f ? DesiredVelWS.GetSafeNormal() : (Char ? Char->GetActorForwardVector() : FVector::ForwardVector));

	if (MeshComp)
	{
		const FVector LocalDir = MeshComp->GetComponentTransform().InverseTransformVectorNoScale(LocomotionDirectionWS);
		StrideDirectionCS = LocalDir.IsNearlyZero() ? FVector::YAxisVector : LocalDir.GetSafeNormal();
		if (DesiredSpeed > 15.f && !bDefending)
		{
			const FQuat MeshRelRot = MeshComp->GetRelativeRotation().Quaternion();
			TargetFacingQuat = (DesiredVelWS.GetSafeNormal().ToOrientationQuat() * MeshRelRot).GetNormalized();
		}
		else
		{
			TargetFacingQuat = MeshComp->GetComponentQuat();
		}
	}
	else
	{
		StrideDirectionCS = FVector::YAxisVector;
		TargetFacingQuat = FQuat::Identity;
	}

	const bool bKeeperDatabaseLoaded = FindPopulatedDatabaseByName(AllLoadedDatabases, TEXT("PSD_Hurling_Keeper")) != nullptr;
	const bool bKeeperOnPoseSearch = Input.bKeeperGoalStance && bKeeperDatabaseLoaded;
	const bool bSlopeAllowsFootPlacement = Input.FloorSlopeDeg <= 25.f;
	// fix-visual-qa-1 V6: the legacy keeper base has no foot placement; it fades with the goal stance's blend.
	FootPlacementAlpha = (bSlopeAllowsFootPlacement && Input.ActionLower < 0.5f && Input.SkillOverlayLower < 0.5f)
		? (bKeeperDatabaseLoaded ? 1.f : 1.f - FMath::Clamp(Input.KeeperStanceAlpha, 0.f, 1.f))
		: 0.f;

	UpdateInputPredictedTrajectory(ClampedDt);

	// Measure exact MetaHuman-minus-Driver foot offset in DriverMesh component space so Foot-Lock IK
	// pins the actual rendered MetaHuman cleats to < 2 cm/s across all archetypes and LODs (FK & IK retargeting).
	FVector RetargetOffsetL_CS = FVector::ZeroVector;
	FVector RetargetOffsetR_CS = FVector::ZeroVector;
	if (MeshComp)
	{
		const USkeletalMeshComponent* MHBody = CachedMetaHumanBody.Get();
		if (!MHBody)
		{
			TArray<USceneComponent*> AttachedChildren;
			MeshComp->GetChildrenComponents(false, AttachedChildren);
			for (USceneComponent* Child : AttachedChildren)
			{
				if (const USkeletalMeshComponent* Candidate = Cast<USkeletalMeshComponent>(Child))
				{
					if (Candidate->GetFName() == TEXT("MetaHumanBody") && Candidate->GetSkeletalMeshAsset())
					{
						CachedMetaHumanBody = Candidate;
						MHBody = Candidate;
						break;
					}
				}
			}
		}

		if (MHBody && MHBody->GetSkeletalMeshAsset())
		{
			const FTransform DriverToWorld = MeshComp->GetComponentTransform();
			static const FName FootLName(TEXT("foot_l"));
			static const FName FootRName(TEXT("foot_r"));
			if (MeshComp->GetBoneIndex(FootLName) != INDEX_NONE && MHBody->GetBoneIndex(FootLName) != INDEX_NONE)
			{
				const FVector DriverL = DriverToWorld.InverseTransformPosition(MeshComp->GetSocketLocation(FootLName));
				const FVector MHL = DriverToWorld.InverseTransformPosition(MHBody->GetSocketLocation(FootLName));
				RetargetOffsetL_CS = (MHL - DriverL).GetClampedToMaxSize(18.0);
			}
			if (MeshComp->GetBoneIndex(FootRName) != INDEX_NONE && MHBody->GetBoneIndex(FootRName) != INDEX_NONE)
			{
				const FVector DriverR = DriverToWorld.InverseTransformPosition(MeshComp->GetSocketLocation(FootRName));
				const FVector MHR = DriverToWorld.InverseTransformPosition(MHBody->GetSocketLocation(FootRName));
				RetargetOffsetR_CS = (MHR - DriverR).GetClampedToMaxSize(18.0);
			}
		}
	}

	// Prepare worker-thread snapshot on GT (all UObject lookups stay strictly on GT).
	// When PSD_Hurling_Keeper is populated, keepers run directly on Pose Search (no legacy KeeperSet base overwrite),
	// while save/block/gather/clear overlays (UE5ActionSeq / UE5SkillSeq) layer seamlessly on top.
	PendingEvalSnapshot.Input = Input;
	PendingEvalSnapshot.UE5ActionSeq = (Input.Action != EHurlerClip::None && Input.ActionWeight > 0.01f)
		? ResolveUE5ActionSequence(Input.Action) : nullptr;
	PendingEvalSnapshot.UE5SkillSeq = (Input.SkillOverlaySeq != nullptr && Input.SkillOverlayWeight > 0.01f)
		? ResolveUE5SkillSequence(Input.SkillOverlaySeq) : nullptr;
	const bool bUseLegacyKeeperBase = Input.bKeeperGoalStance && !bKeeperOnPoseSearch;
	PendingEvalSnapshot.UE5KeeperIdleSeq = bUseLegacyKeeperBase ? ResolveUE5ActionSequence(EHurlerClip::KeeperSet) : nullptr;
	PendingEvalSnapshot.UE5KeeperGuardFwdSeq = bUseLegacyKeeperBase ? ResolveUE5ActionSequence(EHurlerClip::GuardFwd) : nullptr;
	PendingEvalSnapshot.UE5KeeperGuardBackSeq = bUseLegacyKeeperBase ? ResolveUE5ActionSequence(EHurlerClip::GuardBack) : nullptr;
	PendingEvalSnapshot.UE5KeeperGuardLeftSeq = bUseLegacyKeeperBase ? ResolveUE5ActionSequence(EHurlerClip::GuardLeft) : nullptr;
	PendingEvalSnapshot.UE5KeeperGuardRightSeq = bUseLegacyKeeperBase ? ResolveUE5ActionSequence(EHurlerClip::GuardRight) : nullptr;
	PendingEvalSnapshot.ActorVelocityWS = VelWS;
	PendingEvalSnapshot.RetargetFootOffsetL_CS = RetargetOffsetL_CS;
	PendingEvalSnapshot.RetargetFootOffsetR_CS = RetargetOffsetR_CS;
	PendingEvalSnapshot.bSlopeAllowsFootPlacement = bSlopeAllowsFootPlacement;
	PendingEvalSnapshot.bPivotWindowActive = bPivotWindowActive;
	PendingEvalSnapshot.DeltaSeconds = ClampedDt > 0.f ? ClampedDt : Input.DeltaSeconds;

	// Cache metrics subsystem pointer ONLY for the active metrics subject so 29 AI hurlers never pollute telemetry.
	bReportPoseSearchToMetrics = false;
	TrackedMetricsSubsystem.Reset();
	if (Char)
	{
		if (UWorld* World = Char->GetWorld())
		{
			if (UHurlAnimMetricsSubsystem* Metrics = World->GetSubsystem<UHurlAnimMetricsSubsystem>())
			{
				if (Metrics->IsTrackedSubject(Char))
				{
					TrackedMetricsSubsystem = Metrics;
					bReportPoseSearchToMetrics = true;
				}
			}
		}
	}
}

void UHurlerAnimInstance::NativeThreadSafeUpdateAnimation(float DeltaSeconds)
{
	Super::NativeThreadSafeUpdateAnimation(DeltaSeconds);
	if (!IsNativePoseSearchGraph())
	{
		return;
	}
	EvalSnapshot = PendingEvalSnapshot;
	if (DeltaSeconds > 0.f)
	{
		EvalSnapshot.DeltaSeconds = DeltaSeconds;
	}
}

void UHurlerAnimInstance::OnMotionMatchingUpdate(const FAnimUpdateContext& Context, const FAnimNodeReference& Node)
{
	(void)Context;
	FMotionMatchingAnimNodeReference MMNode;
	bool bValid = false;
	UMotionMatchingAnimNodeLibrary::ConvertToMotionMatchingNodePure(Node, MMNode, bValid);
	if (!bValid)
	{
		return;
	}

	TArray<UPoseSearchDatabase*> Selected;
	const auto AppendBucket = [&Selected](const TArray<TObjectPtr<UPoseSearchDatabase>>& Bucket)
	{
		for (const TObjectPtr<UPoseSearchDatabase>& DB : Bucket)
		{
			if (IsDatabasePopulated(DB.Get()))
			{
				Selected.AddUnique(DB.Get());
			}
		}
	};

	EPoseSearchInterruptMode InterruptMode = EPoseSearchInterruptMode::DoNotInterrupt;

	if (EvalSnapshot.Input.bKeeperGoalStance)
	{
		if (UPoseSearchDatabase* KeeperDB = FindPopulatedDatabaseByName(AllLoadedDatabases, TEXT("PSD_Hurling_Keeper")))
		{
			Selected.AddUnique(KeeperDB);
			AppendBucket(IdleDatabases);
			InterruptMode = EPoseSearchInterruptMode::InterruptOnDatabaseChange;
		}
	}

	if (!Selected.IsEmpty())
	{
		// Keeper Pose Search routed to PSD_Hurling_Keeper (+ PSD_Idle).
	}
	else if (AnimContext == EHurlAnimContext::Defending)
	{
		AppendBucket(DefensiveDatabases);
		AppendBucket(IdleDatabases);
		InterruptMode = EPoseSearchInterruptMode::InterruptOnDatabaseChange;
	}
	else if (MovementState == EHurlMovementState::Pivoting)
	{
		// Section 3.4: exclusive PSD_Pivots + InterruptOnDatabaseChange guarantees >= 80% pivot DB selection on flicks.
		AppendBucket(PivotDatabases);
		InterruptMode = EPoseSearchInterruptMode::InterruptOnDatabaseChange;
	}
	else if (MovementState == EHurlMovementState::Idle)
	{
		AppendBucket(IdleDatabases);
	}
	else if (MovementState == EHurlMovementState::Stopping)
	{
		AppendBucket(StopDatabases);
		AppendBucket(IdleDatabases);
	}
	else if (Speed < 160.f && DesiredSpeed >= 40.f)
	{
		AppendBucket(StartDatabases);
		AppendBucket(LoopDatabases);
	}
	else if (Speed > 600.f)
	{
		AppendBucket(LoopDatabases);
		AppendBucket(PivotDatabases);
		AppendBucket(StopDatabases);
		if (EvalSnapshot.Input.CarryAlpha > 0.35f)
		{
			AppendBucket(HurlingSoloDatabases);
		}
	}
	else
	{
		AppendBucket(LoopDatabases);
		AppendBucket(PivotDatabases);
		AppendBucket(StopDatabases);
		AppendBucket(StartDatabases);
	}

	if (Selected.IsEmpty())
	{
		AppendBucket(AllLoadedDatabases);
	}

	// fix-visual-qa-1 V6: entering or leaving the keeper's goal stance (he takes the ball, a puck-out) switches databases at
	// once rather than finishing the crouch loop, and keeps doing so while his other layers (a guard) settle after it.
	if (EvalSnapshot.Input.bKeeperGoalStance != bLastSearchedKeeperGoalStance)
	{
		bLastSearchedKeeperGoalStance = EvalSnapshot.Input.bKeeperGoalStance;
		KeeperStanceChangeAge = 0.f;
	}
	if (KeeperStanceChangeAge < KeeperStanceInterruptSec)
	{
		InterruptMode = EPoseSearchInterruptMode::InterruptOnDatabaseChange;
		KeeperStanceChangeAge += FMath::Max(EvalSnapshot.DeltaSeconds, 0.f);
	}

	if (!Selected.IsEmpty())
	{
		UMotionMatchingAnimNodeLibrary::SetDatabasesToSearch(MMNode, Selected, InterruptMode);
	}
}

void UHurlerAnimInstance::OnMotionMatchingStateUpdated(const FAnimUpdateContext& Context, const FAnimNodeReference& Node)
{
	(void)Context;
	FMotionMatchingAnimNodeReference MMNode;
	bool bValid = false;
	UMotionMatchingAnimNodeLibrary::ConvertToMotionMatchingNodePure(Node, MMNode, bValid);
	if (!bValid)
	{
		return;
	}

	FPoseSearchBlueprintResult Result;
	bool bResultValid = false;
	UMotionMatchingAnimNodeLibrary::GetMotionMatchingSearchResult(MMNode, Result, bResultValid);

	FString DbName;
	FString AnimName;
	float Cost = MAX_flt;
	float PlayRate = 1.f;
	bool bPivotHit = false;
	const bool bPivotWindow = EvalSnapshot.bPivotWindowActive;

	if (bResultValid)
	{
		DbName = Result.SelectedDatabase ? Result.SelectedDatabase->GetName() : FString();
		AnimName = Result.SelectedAnim ? Result.SelectedAnim->GetName() : FString();
		Cost = Result.SearchCost;
		PlayRate = Result.WantedPlayRate;
		bPivotHit = DbName.Contains(TEXT("Pivot"), ESearchCase::IgnoreCase);

		CurrentAnimAsset = Cast<UAnimationAsset>(Result.SelectedAnim);
		CurrentAnimAssetTime = Result.SelectedTime;
		bCurrentAnimMirrored = Result.bIsMirrored;
		bLastSelectedPivotDB = bPivotHit;
	}

	{
		FScopeLock Lock(&SearchResultMutex);
		++SearchUpdateCount;
		if (bResultValid)
		{
			LastSelectedDatabaseName = DbName;
			LastSelectedAnimName = AnimName;
			LastSearchCost = Cost;
			LastWantedPlayRate = PlayRate;
			bLastResultPivotDB = bPivotHit;
			bLastResultPivotWindow = bPivotWindow;
			bHasSearchResult = true;
		}
	}

	if (bResultValid && bReportPoseSearchToMetrics)
	{
		if (UHurlAnimMetricsSubsystem* Metrics = TrackedMetricsSubsystem.Get())
		{
			Metrics->RecordPoseSearchResult(DbName, AnimName, Cost, bPivotWindow);
		}
	}
}

bool UHurlerAnimInstance::GetPoseSearchTelemetry(FString& OutDatabaseName, FString& OutAnimName, float& OutSearchCost,
	bool& OutPivotWindowActive, bool& OutSelectedPivotDB) const
{
	FScopeLock Lock(&SearchResultMutex);
	OutDatabaseName = LastSelectedDatabaseName;
	OutAnimName = LastSelectedAnimName;
	OutSearchCost = LastSearchCost;
	OutPivotWindowActive = bPivotWindowActive;
	OutSelectedPivotDB = bLastResultPivotDB;
	return bHasSearchResult;
}

FString UHurlerAnimInstance::GetLastSelectedDatabaseName() const
{
	FScopeLock Lock(&SearchResultMutex);
	return LastSelectedDatabaseName;
}

FString UHurlerAnimInstance::GetLastSelectedAnimName() const
{
	FScopeLock Lock(&SearchResultMutex);
	return LastSelectedAnimName;
}

float UHurlerAnimInstance::GetLastSearchCost() const
{
	FScopeLock Lock(&SearchResultMutex);
	return LastSearchCost;
}

float UHurlerAnimInstance::GetLastWantedPlayRate() const
{
	FScopeLock Lock(&SearchResultMutex);
	return LastWantedPlayRate;
}

int32 UHurlerAnimInstance::GetSearchUpdateCount() const
{
	FScopeLock Lock(&SearchResultMutex);
	return SearchUpdateCount;
}

bool UHurlerAnimInstance::GetLastSelectedPivotDB() const
{
	FScopeLock Lock(&SearchResultMutex);
	return bLastResultPivotDB;
}

bool UHurlerAnimInstance::HasClip(EHurlerClip Clip) const
{
	const int32 Index = static_cast<int32>(Clip);
	if (IsNativePoseSearchGraph() && UE5ActionSequences.IsValidIndex(Index) && UE5ActionSequences[Index] != nullptr)
	{
		return true;
	}
	return Sequences.IsValidIndex(Index) && Sequences[Index] != nullptr;
}

bool UHurlerAnimInstance::CanPlay(EHurlerClip Clip) const
{
	return ResolveClip(Clip, [this](EHurlerClip Candidate) { return HasClip(Candidate); }) != EHurlerClip::None;
}

float UHurlerAnimInstance::ClipLength(EHurlerClip Clip) const
{
	if (IsNativePoseSearchGraph())
	{
		if (const UAnimSequence* UE5Seq = ResolveUE5ActionSequence(Clip))
		{
			return UE5Seq->GetPlayLength();
		}
	}
	const EHurlerClip Resolved = ResolveClip(Clip, [this](EHurlerClip Candidate) { return HasClip(Candidate); });
	return (Resolved != EHurlerClip::None && Sequences.IsValidIndex(static_cast<int32>(Resolved)) && Sequences[static_cast<int32>(Resolved)])
		? Sequences[static_cast<int32>(Resolved)]->GetPlayLength() : 0.f;
}

float UHurlerAnimInstance::GaitRate(float InSpeed, bool bCarry) const
{
	int32 Low, High;
	float Alpha;
	Bracket(InSpeed, Low, High, Alpha);
	const EHurlerClip* Loops = bCarry ? CarryLoops : FreeLoops;
	float Rate = 0.f, Weight = 0.f;
	for (const auto& [Knot, Share] : {TPair<int32, float>(Low, 1.f - Alpha), TPair<int32, float>(High, Alpha)})
	{
		const float Length = Knot > 0 ? ClipLength(Loops[Knot]) : 0.f;
		if (Share > 0.f && Length > 0.f)
		{
			const float Advertised = HurlerMotion::LoopSpeed(Loops[Knot]);
			Rate += Share * InSpeed / ((Advertised > 0.f ? Advertised : Knots[Knot]) * Length);
			Weight += Share;
		}
	}
	return Weight > 0.f ? Rate / Weight : 0.f;
}

float UHurlerAnimInstance::GuardRate(float InSpeed) const
{
	const float Length = ClipLength(EHurlerClip::GuardFwd);
	const float Advertised = HurlerMotion::LoopSpeed(EHurlerClip::GuardFwd);
	return Length > 0.f ? InSpeed / ((Advertised > 0.f ? Advertised : HurlerAnim::GuardSpeed) * Length) : 0.f;
}

#if WITH_EDITOR
namespace
{
	template <typename TValue>
	void SetAnimNodeStructProperty(const UScriptStruct* StructType, void* StructPtr, const TCHAR* PropName, const TValue& Value)
	{
		if (FProperty* Prop = StructType->FindPropertyByName(PropName))
		{
			if (TValue* Dest = Prop->ContainerPtrToValuePtr<TValue>(StructPtr))
			{
				*Dest = Value;
			}
		}
	}

	UEdGraphPin* FindAnimPosePin(UEdGraphNode* Node, EEdGraphPinDirection Dir)
	{
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin && Pin->Direction == Dir && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Struct)
			{
				const UScriptStruct* PinStruct = Cast<UScriptStruct>(Pin->PinType.PinSubCategoryObject.Get());
				if (PinStruct && PinStruct->GetName().Contains(TEXT("PoseLink")))
				{
					return Pin;
				}
			}
		}
		return nullptr;
	}

	UK2Node_VariableGet* SpawnAnimVarGet(UEdGraph& Graph, FName MemberName, int32 PosX, int32 PosY)
	{
		FGraphNodeCreator<UK2Node_VariableGet> Creator(Graph);
		UK2Node_VariableGet* VarNode = Creator.CreateNode(false);
		VarNode->VariableReference.SetSelfMember(MemberName);
		VarNode->NodePosX = PosX;
		VarNode->NodePosY = PosY;
		Creator.Finalize();
		return VarNode;
	}

	bool WirePinIfVisible(UEdGraphPin* FromPin, UEdGraphNode* ToNode, const TCHAR* ToPinName, bool bRequired)
	{
		UEdGraphPin* DestPin = ToNode ? ToNode->FindPin(ToPinName, EGPD_Input) : nullptr;
		if (!FromPin || !DestPin)
		{
			if (bRequired)
			{
				UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveHurlerMMAnimBP: Missing pin '%s' on node '%s'."),
					ToPinName, ToNode ? *ToNode->GetName() : TEXT("null"));
			}
			return !bRequired;
		}
		if (DestPin->bHidden)
		{
			if (bRequired)
			{
				UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveHurlerMMAnimBP: Required pin '%s' is hidden on node '%s'."),
					ToPinName, *ToNode->GetName());
				return false;
			}
			return true;
		}
		FromPin->MakeLinkTo(DestPin);
		return true;
	}
}

bool UHurlerAnimInstance::BuildAndSaveHurlerMMAnimBP()
{
	USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, HurlerUE5SkeletonPath);
	if (!Skeleton)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveHurlerMMAnimBP: Missing skeleton %s"), HurlerUE5SkeletonPath);
		return false;
	}

	UPoseSearchDatabase* DefaultDB = LoadDatabaseFromDir(Phase3DatabaseDir, TEXT("PSD_Idle"));
	if (!IsDatabasePopulated(DefaultDB))
	{
		DefaultDB = LoadDatabaseFromDir(GaspFallbackDatabaseDir, TEXT("PSD_Dense_Stand_Idles"));
	}
	if (!DefaultDB)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveHurlerMMAnimBP: Missing default PoseSearchDatabase (PSD_Idle or PSD_Dense_Stand_Idles)."));
		return false;
	}

	UMirrorDataTable* MirrorTable = FPackageName::DoesPackageExist(HurlerUE5MirrorTablePkg)
		? LoadObject<UMirrorDataTable>(nullptr, HurlerUE5MirrorTablePath, nullptr, LOAD_Quiet | LOAD_NoWarn)
		: nullptr;

	UPackage* Pkg = CreatePackage(HurlerMMAnimBPPackage);
	if (!Pkg)
	{
		return false;
	}
	Pkg->FullyLoad();

	if (UObject* Existing = StaticFindObjectFast(UObject::StaticClass(), Pkg, TEXT("ABP_Hurler_MM")))
	{
		Existing->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional);
		Existing->MarkAsGarbage();
	}

	UAnimBlueprintFactory* Factory = NewObject<UAnimBlueprintFactory>();
	Factory->BlueprintType = BPTYPE_Normal;
	Factory->ParentClass = UHurlerAnimInstance::StaticClass();
	Factory->TargetSkeleton = Skeleton;

	UAnimBlueprint* AnimBP = Cast<UAnimBlueprint>(Factory->FactoryCreateNew(
		UAnimBlueprint::StaticClass(),
		Pkg,
		TEXT("ABP_Hurler_MM"),
		RF_Public | RF_Standalone,
		nullptr,
		GWarn));
	if (!AnimBP)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveHurlerMMAnimBP: Failed to create UAnimBlueprint."));
		return false;
	}

	UAnimationGraph* AnimGraph = nullptr;
	for (UEdGraph* Graph : AnimBP->FunctionGraphs)
	{
		if (UAnimationGraph* AG = Cast<UAnimationGraph>(Graph))
		{
			AnimGraph = AG;
			break;
		}
	}
	if (!AnimGraph)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveHurlerMMAnimBP: Missing AnimGraph."));
		return false;
	}

	UAnimGraphNode_Root* RootNode = nullptr;
	for (UEdGraphNode* GraphNode : AnimGraph->Nodes)
	{
		if (UAnimGraphNode_Root* Candidate = Cast<UAnimGraphNode_Root>(GraphNode))
		{
			RootNode = Candidate;
			break;
		}
	}
	if (!RootNode)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveHurlerMMAnimBP: Missing Root node."));
		return false;
	}
	RootNode->NodePosX = 1100;
	RootNode->NodePosY = 0;

	// 1. Motion Matching node (Section 3.5)
	FGraphNodeCreator<UAnimGraphNode_MotionMatching> MMCreator(*AnimGraph);
	UAnimGraphNode_MotionMatching* MMNode = MMCreator.CreateNode(false);
	MMNode->NodePosX = -2200;
	MMNode->NodePosY = 0;
	if (FProperty* NodeProp = UAnimGraphNode_MotionMatching::StaticClass()->FindPropertyByName(TEXT("Node")))
	{
		void* MMPtr = NodeProp->ContainerPtrToValuePtr<void>(MMNode);
		const UScriptStruct* MMStruct = FAnimNode_MotionMatching::StaticStruct();
		SetAnimNodeStructProperty<TObjectPtr<const UPoseSearchDatabase>>(MMStruct, MMPtr, TEXT("Database"), DefaultDB);
		SetAnimNodeStructProperty<float>(MMStruct, MMPtr, TEXT("BlendTime"), 0.25f);
		SetAnimNodeStructProperty<FFloatInterval>(MMStruct, MMPtr, TEXT("PoseJumpThresholdTime"), FFloatInterval(0.f, 0.4f));
		SetAnimNodeStructProperty<float>(MMStruct, MMPtr, TEXT("SearchThrottleTime"), 0.05f);
		SetAnimNodeStructProperty<FFloatInterval>(MMStruct, MMPtr, TEXT("PlayRate"), FFloatInterval(0.85f, 1.25f));
		SetAnimNodeStructProperty<bool>(MMStruct, MMPtr, TEXT("bUseInertialBlend"), true);
	}
	if (FProperty* UpdProp = UAnimGraphNode_Base::StaticClass()->FindPropertyByName(TEXT("UpdateFunction")))
	{
		if (FMemberReference* Ref = UpdProp->ContainerPtrToValuePtr<FMemberReference>(MMNode))
		{
			Ref->SetSelfMember(GET_FUNCTION_NAME_CHECKED(UHurlerAnimInstance, OnMotionMatchingUpdate));
		}
	}
	if (FProperty* StateUpdProp = UAnimGraphNode_MotionMatching::StaticClass()->FindPropertyByName(TEXT("OnMotionMatchingStateUpdatedFunction")))
	{
		if (FMemberReference* Ref = StateUpdProp->ContainerPtrToValuePtr<FMemberReference>(MMNode))
		{
			Ref->SetSelfMember(GET_FUNCTION_NAME_CHECKED(UHurlerAnimInstance, OnMotionMatchingStateUpdated));
		}
	}
	MMCreator.Finalize();

	// 2. Inertialization
	FGraphNodeCreator<UAnimGraphNode_Inertialization> InertCreator(*AnimGraph);
	UAnimGraphNode_Inertialization* InertNode = InertCreator.CreateNode(false);
	InertNode->NodePosX = -1900;
	InertNode->NodePosY = 0;
	InertCreator.Finalize();

	// 3. Local -> Component Space
	FGraphNodeCreator<UAnimGraphNode_LocalToComponentSpace> L2CCreator(*AnimGraph);
	UAnimGraphNode_LocalToComponentSpace* L2CNode = L2CCreator.CreateNode(false);
	L2CNode->NodePosX = -1650;
	L2CNode->NodePosY = 0;
	L2CCreator.Finalize();

	// 4. Steering (bound to TargetFacingQuat, CurrentAnimAsset, CurrentAnimAssetTime, bCurrentAnimMirrored)
	FGraphNodeCreator<UAnimGraphNode_Steering> SteerCreator(*AnimGraph);
	UAnimGraphNode_Steering* SteerNode = SteerCreator.CreateNode(false);
	SteerNode->NodePosX = -1400;
	SteerNode->NodePosY = 0;
	SteerNode->Node.ProceduralTargetTime = 0.2f;
	SteerNode->Node.AnimatedTargetTime = 1.0f;
	SteerNode->Node.DisableSteeringBelowSpeed = 10.f;
	SteerNode->Node.MinScaleRatio = 0.5f;
	SteerNode->Node.MaxScaleRatio = 1.5f;
	SteerNode->Node.MirrorDataTable = MirrorTable;
	SteerCreator.Finalize();

	// 5. Orientation Warping (max 60 deg, spine_01..05, ik_foot_root, ik_foot_l/r, bound to LocomotionDirectionWS)
	FGraphNodeCreator<UAnimGraphNode_OrientationWarping> OrientCreator(*AnimGraph);
	UAnimGraphNode_OrientationWarping* OrientNode = OrientCreator.CreateNode(false);
	OrientNode->NodePosX = -1080;
	OrientNode->NodePosY = 0;
	OrientNode->Node.Mode = EWarpingEvaluationMode::Graph;
	OrientNode->Node.RotationAxis = EAxis::Z;
	OrientNode->Node.MaxCorrectionDegrees = 60.f;
	OrientNode->Node.LocomotionAngleDeltaThreshold = 90.f;
	OrientNode->Node.MinRootMotionSpeedThreshold = 10.f;
	OrientNode->Node.RotationInterpSpeed = 10.f;
	OrientNode->Node.DistributedBoneOrientationAlpha = 0.5f;
	OrientNode->Node.SpineBones = {
		FBoneReference(TEXT("spine_01")),
		FBoneReference(TEXT("spine_02")),
		FBoneReference(TEXT("spine_03")),
		FBoneReference(TEXT("spine_04")),
		FBoneReference(TEXT("spine_05"))
	};
	OrientNode->Node.IKFootRootBone = FBoneReference(TEXT("ik_foot_root"));
	OrientNode->Node.IKFootBones = {
		FBoneReference(TEXT("ik_foot_l")),
		FBoneReference(TEXT("ik_foot_r"))
	};
	OrientCreator.Finalize();

	// 6. Stride Warping (clamp 0.85..1.20, pelvis, ik_foot_root, foot_l/r, thigh_l/r, bound to Speed)
	FGraphNodeCreator<UAnimGraphNode_StrideWarping> StrideCreator(*AnimGraph);
	UAnimGraphNode_StrideWarping* StrideNode = StrideCreator.CreateNode(false);
	StrideNode->NodePosX = -760;
	StrideNode->NodePosY = 0;
	StrideNode->Node.Mode = EWarpingEvaluationMode::Graph;
	StrideNode->Node.PelvisBone = FBoneReference(TEXT("pelvis"));
	StrideNode->Node.IKFootRootBone = FBoneReference(TEXT("ik_foot_root"));
	{
		FStrideWarpingFootDefinition LeftDef;
		LeftDef.IKFootBone = FBoneReference(TEXT("ik_foot_l"));
		LeftDef.FKFootBone = FBoneReference(TEXT("foot_l"));
		LeftDef.ThighBone = FBoneReference(TEXT("thigh_l"));

		FStrideWarpingFootDefinition RightDef;
		RightDef.IKFootBone = FBoneReference(TEXT("ik_foot_r"));
		RightDef.FKFootBone = FBoneReference(TEXT("foot_r"));
		RightDef.ThighBone = FBoneReference(TEXT("thigh_r"));

		StrideNode->Node.FootDefinitions = {LeftDef, RightDef};
	}
	StrideNode->Node.StrideScaleModifier.bClampResult = true;
	StrideNode->Node.StrideScaleModifier.ClampMin = 0.85f;
	StrideNode->Node.StrideScaleModifier.ClampMax = 1.20f;
	StrideNode->Node.StrideScaleModifier.bInterpResult = true;
	StrideNode->Node.StrideScaleModifier.InterpSpeedIncreasing = 10.f;
	StrideNode->Node.StrideScaleModifier.InterpSpeedDecreasing = 10.f;
	StrideNode->Node.bCompensateIKUsingFKThighRotation = true;
	StrideNode->Node.bClampIKUsingFKLimits = true;
	StrideCreator.Finalize();

	// 7. Foot Placement (pelvis, foot_l/r, ball_l/r, ik_foot_l/r, alpha bound to FootPlacementAlpha = 0 on slopes > 25 deg)
	FGraphNodeCreator<UAnimGraphNode_FootPlacement> FootPlaceCreator(*AnimGraph);
	UAnimGraphNode_FootPlacement* FootPlaceNode = FootPlaceCreator.CreateNode(false);
	FootPlaceNode->NodePosX = -440;
	FootPlaceNode->NodePosY = 0;
	FootPlaceNode->Node.PlantSpeedMode = EWarpingEvaluationMode::Graph;
	FootPlaceNode->Node.PelvisBone = FBoneReference(TEXT("pelvis"));
	FootPlaceNode->Node.IKFootRootBone = FBoneReference(TEXT("ik_foot_root"));
	{
		FFootPlacemenLegDefinition LeftLeg;
		LeftLeg.FKFootBone = FBoneReference(TEXT("foot_l"));
		LeftLeg.IKFootBone = FBoneReference(TEXT("ik_foot_l"));
		LeftLeg.BallBone = FBoneReference(TEXT("ball_l"));
		LeftLeg.NumBonesInLimb = 2;

		FFootPlacemenLegDefinition RightLeg;
		RightLeg.FKFootBone = FBoneReference(TEXT("foot_r"));
		RightLeg.IKFootBone = FBoneReference(TEXT("ik_foot_r"));
		RightLeg.BallBone = FBoneReference(TEXT("ball_r"));
		RightLeg.NumBonesInLimb = 2;

		FootPlaceNode->Node.LegDefinitions = {LeftLeg, RightLeg};
	}
	FootPlaceNode->Node.PlantSettings.LockType = EFootPlacementLockType::PivotAroundBall;
	FootPlaceNode->Node.PlantSettings.SpeedThreshold = 60.f;
	FootPlaceNode->Node.PlantSettings.DistanceToGround = 10.f;
	FootPlaceNode->Node.PlantSettings.UnplantRadius = 35.f;
	FootPlaceNode->Node.TraceSettings.bEnabled = true;
	FootPlaceNode->Node.AlphaInputType = EAnimAlphaInputType::Float;
	FootPlaceCreator.Finalize();

	// 8. Component -> Local Space
	FGraphNodeCreator<UAnimGraphNode_ComponentToLocalSpace> C2LCreator(*AnimGraph);
	UAnimGraphNode_ComponentToLocalSpace* C2LNode = C2LCreator.CreateNode(false);
	C2LNode->NodePosX = -140;
	C2LNode->NodePosY = 0;
	C2LCreator.Finalize();

	const auto SpawnEditorAnimNode = [AnimGraph](const TCHAR* ClassPath, int32 PosX, int32 PosY) -> UEdGraphNode*
	{
		UClass* NodeClass = StaticLoadClass(UEdGraphNode::StaticClass(), nullptr, ClassPath);
		if (!NodeClass)
		{
			UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveHurlerMMAnimBP: Missing node class %s"), ClassPath);
			return nullptr;
		}
		UEdGraphNode* NewNode = NewObject<UEdGraphNode>(AnimGraph, NodeClass, NAME_None, RF_Transactional);
		AnimGraph->AddNode(NewNode, false, false);
		NewNode->CreateNewGuid();
		NewNode->PostPlacedNewNode();
		NewNode->AllocateDefaultPins();
		NewNode->NodePosX = PosX;
		NewNode->NodePosY = PosY;
		return NewNode;
	};

	// 9. Hurl Post Process (UE5 overlays, Phase 5 EHurleyCarry, Phase 7 archetype signatures, lean/look, pop damper)
	UEdGraphNode* PostProcNode = SpawnEditorAnimNode(TEXT("/Script/HurlingGameEditor.AnimGraphNode_HurlPostProcess"), 120, 0);
	// 10. Hurl Ball Reach Warp (wraps HurlingBallWarper::ApplyBallReachWarp verbatim)
	UEdGraphNode* BallReachNode = SpawnEditorAnimNode(TEXT("/Script/HurlingGameEditor.AnimGraphNode_HurlBallReach"), 400, 0);
	if (!PostProcNode || !BallReachNode)
	{
		return false;
	}

	// 11. Pose Search History Collector (bound to Trajectory, PoseCount=4, SamplingInterval=0.04)
	FGraphNodeCreator<UAnimGraphNode_PoseSearchHistoryCollector> HistoryCreator(*AnimGraph);
	UAnimGraphNode_PoseSearchHistoryCollector* HistoryNode = HistoryCreator.CreateNode(false);
	HistoryNode->NodePosX = 720;
	HistoryNode->NodePosY = 0;
	if (FProperty* HistNodeProp = UAnimGraphNode_PoseSearchHistoryCollector::StaticClass()->FindPropertyByName(TEXT("Node")))
	{
		void* HistPtr = HistNodeProp->ContainerPtrToValuePtr<void>(HistoryNode);
		const UScriptStruct* HistStruct = FAnimNode_PoseSearchHistoryCollector::StaticStruct();
		SetAnimNodeStructProperty<int32>(HistStruct, HistPtr, TEXT("PoseCount"), 4);
		SetAnimNodeStructProperty<float>(HistStruct, HistPtr, TEXT("SamplingInterval"), 0.04f);
		SetAnimNodeStructProperty<bool>(HistStruct, HistPtr, TEXT("bGenerateTrajectory"), false);
	}
	HistoryCreator.Finalize();

	// Wire PoseLink chain: MM -> Inert -> L2C -> Steering -> Orient -> Stride -> FootPlace -> C2L -> PostProc -> BallReach -> History -> Root
	UEdGraphNode* Chain[] = {
		MMNode, InertNode, L2CNode, SteerNode, OrientNode, StrideNode,
		FootPlaceNode, C2LNode, PostProcNode, BallReachNode, HistoryNode, RootNode
	};
	for (int32 Idx = 0; Idx + 1 < static_cast<int32>(UE_ARRAY_COUNT(Chain)); ++Idx)
	{
		UEdGraphPin* OutPin = FindAnimPosePin(Chain[Idx], EGPD_Output);
		UEdGraphPin* InPin = FindAnimPosePin(Chain[Idx + 1], EGPD_Input);
		if (!OutPin || !InPin)
		{
			UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveHurlerMMAnimBP: Failed to wire pose link between step %d and %d."), Idx, Idx + 1);
			return false;
		}
		OutPin->MakeLinkTo(InPin);
	}

	// Variable Get nodes for data pins
	UK2Node_VariableGet* FacingVar = SpawnAnimVarGet(*AnimGraph, GET_MEMBER_NAME_CHECKED(UHurlerAnimInstance, TargetFacingQuat), -1620, 220);
	UK2Node_VariableGet* AnimAssetVar = SpawnAnimVarGet(*AnimGraph, GET_MEMBER_NAME_CHECKED(UHurlerAnimInstance, CurrentAnimAsset), -1620, 300);
	UK2Node_VariableGet* AnimTimeVar = SpawnAnimVarGet(*AnimGraph, GET_MEMBER_NAME_CHECKED(UHurlerAnimInstance, CurrentAnimAssetTime), -1620, 380);
	UK2Node_VariableGet* MirroredVar = SpawnAnimVarGet(*AnimGraph, GET_MEMBER_NAME_CHECKED(UHurlerAnimInstance, bCurrentAnimMirrored), -1620, 460);
	UK2Node_VariableGet* LocoDirVar = SpawnAnimVarGet(*AnimGraph, GET_MEMBER_NAME_CHECKED(UHurlerAnimInstance, LocomotionDirectionWS), -1280, 240);
	UK2Node_VariableGet* SpeedVar = SpawnAnimVarGet(*AnimGraph, GET_MEMBER_NAME_CHECKED(UHurlerAnimInstance, Speed), -960, 240);
	UK2Node_VariableGet* FootAlphaVar = SpawnAnimVarGet(*AnimGraph, GET_MEMBER_NAME_CHECKED(UHurlerAnimInstance, FootPlacementAlpha), -640, 240);
	UK2Node_VariableGet* TrajVar = SpawnAnimVarGet(*AnimGraph, GET_MEMBER_NAME_CHECKED(UHurlerAnimInstance, Trajectory), 500, 240);

	bool bAllWired = true;
	bAllWired &= WirePinIfVisible(FacingVar->GetValuePin(), SteerNode, TEXT("TargetOrientation"), true);
	bAllWired &= WirePinIfVisible(AnimAssetVar->GetValuePin(), SteerNode, TEXT("CurrentAnimAsset"), true);
	bAllWired &= WirePinIfVisible(AnimTimeVar->GetValuePin(), SteerNode, TEXT("CurrentAnimAssetTime"), true);
	bAllWired &= WirePinIfVisible(MirroredVar->GetValuePin(), SteerNode, TEXT("bMirrored"), true);

	bAllWired &= WirePinIfVisible(LocoDirVar->GetValuePin(), OrientNode, TEXT("LocomotionDirection"), true);
	bAllWired &= WirePinIfVisible(AnimAssetVar->GetValuePin(), OrientNode, TEXT("CurrentAnimAsset"), false);
	bAllWired &= WirePinIfVisible(AnimTimeVar->GetValuePin(), OrientNode, TEXT("CurrentAnimAssetTime"), false);

	bAllWired &= WirePinIfVisible(SpeedVar->GetValuePin(), StrideNode, TEXT("LocomotionSpeed"), true);
	bAllWired &= WirePinIfVisible(FootAlphaVar->GetValuePin(), FootPlaceNode, TEXT("Alpha"), true);
	bAllWired &= WirePinIfVisible(TrajVar->GetValuePin(), HistoryNode, TEXT("TransformTrajectory"), true);
	if (!bAllWired)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveHurlerMMAnimBP: Required data pin wiring failed."));
		return false;
	}

	// Compile & verify clean BS_UpToDate status (0 errors, 0 warnings).
	FKismetEditorUtilities::CompileBlueprint(AnimBP, EBlueprintCompileOptions::SkipGarbageCollection);
	if (AnimBP->Status != BS_UpToDate || !AnimBP->GeneratedClass)
	{
		UE_LOG(LogHurlingGame, Error, TEXT("BuildAndSaveHurlerMMAnimBP: AnimBlueprint compilation did not reach BS_UpToDate (Status=%d)."),
			static_cast<int32>(AnimBP->Status));
		return false;
	}

	AnimBP->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(AnimBP);

	const FString Filename = FPackageName::LongPackageNameToFilename(HurlerMMAnimBPPackage, FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.Error = GWarn;
	const bool bSaved = UPackage::SavePackage(Pkg, AnimBP, *Filename, SaveArgs);
	UE_LOG(LogHurlingGame, Display, TEXT("BuildAndSaveHurlerMMAnimBP: Saved %s (success=%d, status=%d, defaultDB=%s)"),
		*Filename, bSaved ? 1 : 0, static_cast<int32>(AnimBP->Status), *DefaultDB->GetName());
	return bSaved;
}
#endif
